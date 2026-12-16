"""Which DNS questions does RETAIL Firefox 159 put on the wire, to the DoH and to the system's resolver, on a Windows machine that has only IPv4, with DoH on in mode 3 and in mode 2?

usage:
  retail_ipv4_only_doh.py run      --wrapper DIR --out DIR [--budget-seconds N] [--confirmation-ns NAME]
  retail_ipv4_only_doh.py cleanup  --wrapper DIR --out DIR
  retail_ipv4_only_doh.py selftest [--wrapper DIR]
exit of ``run``: 0 the measurement is valid; 1 it is NOT valid (a state is not what it claims, or the control S3 does not hold in a mode); 2 it could not be made (a reading is missing, the log is empty).

THE QUESTION. For three gestures of a page (a navigation to a name with A and AAAA; a ``<link rel=preconnect>`` to another name with A and AAAA; a navigation to a name with AAAA only), in each of two DoH modes
(``network.trr.mode`` 3, TRR only, and 2, TRR first), which types of DNS question (A, AAAA, HTTPS) reach the DoH and which reach the system's resolver, what the navigation ends in (the page, or the code of the error
page), and which connections the browser tries (address and result, from the log of nsSocketTransport), in three states of the machine:
  S1  IPv4 only: no IPv6 address but the link-local ones (fe80::), which stay on.
  S2  IPv6 taken off the adapters (Disable-NetAdapterBinding ms_tcpip6 on all of them): only ::1 is left.
  S3  THE CONTROL: one global IPv6 address on the lab adapter, with a default route, and the site listening on its IPv6 address too. In both modes the page of the AAAA-only name MUST load and the AAAA question about the
      name with A and AAAA MUST reach the DoH; if not, the instrument does not measure and the verdict is "not valid".
Firefox hands the name to the system with AF_UNSPEC and AI_ADDRCONFIG (netwerk/dns/GetAddrInfo.cpp:236) and does not drop the AAAA itself (network.dns.skip_ipv6_when_no_addresses is false in 159), so Windows decides;
no pref of this file touches the family (no ``network.dns.disableIPv6``, no skipping of the AAAA).

THE SETUP. Retail Firefox 159.0 (the file named by INVPW_RETAIL_FIREFOX, the prefs the lab's retail executor puts in, no proxy), the lab of the dual-stack matrix (tests/_dualstack_lab.py: one KM-TEST loopback adapter
made with devcon and a name-resolution policy rule that sends ``.test`` to the lab's DNS), but only IPv4 addresses on the adapter until S3. Two servers in this process, both on an IPv4 address, both writing every question
(name, type, time, TRANSPORT ``udp``/``tcp`` for the system's resolver and ``doh`` for the DoH, which reading and which actor, the browser or Python, was current) in one record:
  * the lab's DNS (tests/_dualstack_dns.py), the zone of the lab; the system's resolver reaches it through the policy rule;
  * the lab's DoH (tests/_dualstack_services.py LabDoh over _doh_servers.FakeDoh: RFC 8484 over h2, a certificate of the lab's CA for ``doh.gateway.test``), the same zone, and ``example.com`` more (see CONFIRMATION).
The retail browser trusts the lab's CA from the profile before it starts (``_dualstack_cells.prepare_trust_model`` and ``trust_model=``, as the matrix and the e2e tests do for retail with DoH), and has these prefs
beyond its defaults: those of the matrix's retail side (``side_prefs``: the HTTP/3 pref of the lab's third-party root, the connectivity service and the captive-portal service on), ``network.trr.mode`` (3 or 2),
``network.trr.uri`` (``https://doh.gateway.test:<port>/dns-query``) and ``network.trr.bootstrapAddr`` (the IPv4 address of the DoH).
CONFIRMATION. In mode 2 Firefox uses the DoH only after it has confirmed it with a question about ``network.trr.confirmationNS`` (``example.com``, modules/libpref/init/all.js:3274), type NS; the confirmation is a success
when the answer is a DNS message with rcode 0 (netwerk/dns/DNSPacket.cpp:1085-1087, ``aType == TRRTYPE_NS && rcode != 0`` is the only failure for that type), so the DoH answers NOERROR for ``example.com`` (a name added
to its zone, and only to its zone). Each mode-2 reading waits, with a limit, until that question has reached the DoH, then opens the gesture. A mode-2 reading in which the browser asked the DoH nothing about the gesture's
name is marked ``TRR not used`` and is never counted as a reading of the DoH. ``--confirmation-ns skip`` (not used by the workflow) sets ``network.trr.confirmationNS`` to ``skip``, which the summary then writes as a deviation.
Before every reading: ``ipconfig /flushdns`` and a new profile of the browser. 2 rounds; in each the three states, the order rotated, and in each state both modes (the order of the modes rotated), each with the three
gestures. After every change of state the proof of the state is written: the IPv6 addresses of the adapters, the routes, the bindings, and what getaddrinfo(AF_UNSPEC, AI_ADDRCONFIG) gives from Python for the three names
(its questions are marked as Python's). MOZ_LOG of every reading: ``timestamp,sync,nsHostResolver:5,TRR:5,nsSocketTransport:5``.

The first half of this file is pure (no lab, no PowerShell): it reads a DNS log, the proofs and the browser's logs and writes the table and the verdict; ``selftest`` proves it on invented logs.
"""
from __future__ import annotations

import argparse
import gzip
import ipaddress
import json
import os
import re
import socket
import socketserver
import sys
import tempfile
import threading
import time
import urllib.parse
from pathlib import Path
from typing import Any, Dict, List, Optional, Sequence, Tuple

# ---------------------------------------------------------------------------------------------------------------------------------------------- what is measured

STATES = ("S1", "S2", "S3")
STATE_TEXT = {"S1": "IPv4 only, link-local fe80:: on", "S2": "IPv6 taken off the adapters", "S3": "a global IPv6 address and a default route"}
#: gesture -> the name whose questions are read (the lab's names; ``check_lab_names`` proves they are the lab's).
GESTURE_HOST = {"navigate": "dual.test", "preconnect": "pre.test", "aaaa-only": "v6only.test"}
GESTURES = tuple(GESTURE_HOST)
GESTURE_TEXT = {"navigate": "navigation to a name with A and AAAA", "preconnect": "<link rel=preconnect> to another name with A and AAAA", "aaaa-only": "navigation to a name with AAAA only"}
#: The gestures whose connection attempts the table shows (the preconnect has none the table is about).
ATTEMPT_GESTURES = ("navigate", "aaaa-only")
#: The two DoH modes: ``network.trr.mode`` 3 (TRR only) and 2 (TRR first).
MODES = (3, 2)
MODE_TEXT = {3: "mode 3 (TRR only)", 2: "mode 2 (TRR first)"}
ROUNDS = 2
TYPE_ORDER = {"A": 0, "AAAA": 1, "HTTPS": 2, "NS": 3}
NOT_MEASURED = "n/m"
NONE_ASKED = "none"
TRR_NOT_USED = "TRR not used"
LOADED = "loaded"
EXIT_VALID, EXIT_INVALID, EXIT_UNMEASURED = 0, 1, 2
#: The actors of a question: the browser of a reading, or Python's own getaddrinfo (the proof of a state).
FIREFOX, PYTHON = "firefox", "python"
#: The two roads of a question: the DoH (``transport`` ``doh``) and the system's resolver (``udp`` or ``tcp`` to the lab's DNS).
DOH, SYSTEM = "doh", "system"
#: The name Firefox 159 asks to confirm the DoH (``network.trr.confirmationNS``, modules/libpref/init/all.js:3274), type NS.
CONFIRMATION_NAME = "example.com"
CONFIRMATION_TYPE = "NS"
MOZ_LOG_MODULES = "timestamp,sync,nsHostResolver:5,TRR:5,nsSocketTransport:5"


def state_order(round_number: int) -> Tuple[str, ...]:
    """The states of round ``round_number`` (1-based), the order rotated: round 1 S1 S2 S3, round 2 S2 S3 S1 (each state in a different place)."""
    k = (round_number - 1) % len(STATES)
    return STATES[k:] + STATES[:k]


def mode_order(round_number: int) -> Tuple[int, ...]:
    """The modes of a state in round ``round_number``, the order rotated: round 1 mode 3 then 2, round 2 mode 2 then 3."""
    k = (round_number - 1) % len(MODES)
    return MODES[k:] + MODES[:k]


def plan() -> List[Tuple[int, int, str, str]]:
    """Every reading, in the order they are made: ``(round, mode, state, gesture)``; the machine changes state once for the six readings of a state."""
    return [(r, m, s, g) for r in range(1, ROUNDS + 1) for s in state_order(r) for m in mode_order(r) for g in GESTURES]


def reading_label(round_number: int, mode: int, state: str, gesture: str) -> str:
    return "r%d-m%d-%s-%s" % (round_number, mode, state, gesture)


def host_of(name: str) -> str:
    """The host a question is about: lower case, no final dot, and the leading ``_port._https.`` labels of the HTTPS question of a name on a port that is not the default taken off."""
    labels = [part for part in str(name).lower().rstrip(".").split(".") if part != ""]
    while labels and labels[0].startswith("_"):
        labels.pop(0)
    return ".".join(labels)


def sort_types(types: Sequence[str]) -> List[str]:
    return sorted(set(types), key=lambda t: (TYPE_ORDER.get(t, 99), t))


def channel_of(record: Dict[str, Any]) -> str:
    """The road a recorded question took: the DoH, or the system's resolver (the lab's DNS over UDP or TCP)."""
    return DOH if record.get("transport") == "doh" else SYSTEM


# ---------------------------------------------------------------------------------------------------------------------------------------------- the proof of a state

def classify_address(text: str) -> str:
    """``loopback`` (::1, ::), ``link-local`` (fe80::/10) or ``global``: anything else, ULA and documentation range included, because an address that is neither of the two is what makes a system call itself IPv6-capable."""
    plain = str(text).split("%", 1)[0]
    address = ipaddress.ip_address(plain)
    if address.version != 6:
        raise ValueError("%r is not an IPv6 address" % text)
    if address.is_loopback or address.is_unspecified:
        return "loopback"
    if address.is_link_local:
        return "link-local"
    return "global"


def check_proof(state: str, proof: Dict[str, Any]) -> List[str]:
    """The reasons why ``proof`` (``addresses``: rows of Get-NetIPAddress -AddressFamily IPv6 of EVERY interface, ``routes``: rows of Get-NetRoute -AddressFamily IPv6, ``site6_error``: why the site could not listen on its IPv6
    address in S3) does not show ``state``; none: it does."""
    rows = proof.get("addresses")
    if not isinstance(rows, list):
        return ["the proof has no list of IPv6 addresses"]
    kinds: Dict[str, List[Dict[str, Any]]] = {"loopback": [], "link-local": [], "global": []}
    reasons: List[str] = []
    for row in rows:
        try:
            kinds[classify_address(str(row.get("IPAddress")))].append(row)
        except (ValueError, AttributeError) as failure:
            reasons.append("an IPv6 address of the proof cannot be read: %s" % failure)

    def show(items: Sequence[Dict[str, Any]]) -> str:
        return ", ".join("%s on %s (%s)" % (r.get("IPAddress"), r.get("InterfaceAlias"), r.get("AddressState")) for r in items)

    if state == "S1":
        if kinds["global"]:
            reasons.append("S1 is not IPv4 only: a global IPv6 address is on an adapter: %s" % show(kinds["global"]))
        if not kinds["link-local"]:
            reasons.append("S1 has no link-local IPv6 address (it must still have them)")
    elif state == "S2":
        if kinds["global"]:
            reasons.append("S2 has a global IPv6 address on an adapter: %s" % show(kinds["global"]))
        if kinds["link-local"]:
            reasons.append("S2 still has link-local IPv6 addresses: %s" % show(kinds["link-local"]))
    elif state == "S3":
        preferred = [r for r in kinds["global"] if str(r.get("AddressState")).lower() == "preferred"]
        if not preferred:
            reasons.append("S3 has no global IPv6 address in the Preferred state (global: %s)" % (show(kinds["global"]) or "none"))
        routes = proof.get("routes")
        if not isinstance(routes, list) or not any(str(r.get("DestinationPrefix")) == "::/0" for r in routes):
            reasons.append("S3 has no IPv6 default route (::/0)")
        if proof.get("site6_error"):
            reasons.append("S3: the site does not listen on its IPv6 address: %s" % proof["site6_error"])
    else:
        reasons.append("unknown state %r" % state)
    return reasons


def servers_on_ipv4(servers: Dict[str, Any]) -> List[str]:
    """The reasons why the DNS, the DoH or the site is not on an IPv4 address (``servers``: ``dns`` and ``doh`` lists of bound addresses, ``site`` one address)."""
    reasons = []
    for address in list(servers.get("dns") or []) + list(servers.get("doh") or []) + ([servers["site"]] if servers.get("site") else []):
        try:
            if ipaddress.ip_address(str(address)).version != 4:
                reasons.append("the lab's DNS, DoH or site is on %s, not on an IPv4 address" % address)
        except ValueError:
            reasons.append("the lab's DNS, DoH or site address %r cannot be read" % (address,))
    return reasons


# ---------------------------------------------------------------------------------------------------------------------------------------------- the outcome and the log of the browser

def error_page_code(text: Optional[str]) -> Optional[str]:
    """The code of Firefox's error page in an ``about:neterror`` or ``about:certerror`` address (or in a message that holds one), None when there is none."""
    match = re.search(r"about:(?:net|cert)error\S*", text or "")
    if match is None:
        return None
    found = urllib.parse.parse_qs(urllib.parse.urlsplit(match.group(0).rstrip('"\'.,;)')).query).get("e")
    return found[0] if found else "unknown"


def outcome_of(loaded: bool, detail: Optional[str]) -> str:
    """``loaded``, or ``error page <code>`` (the code of the page Firefox shows), or the name of the error in the message (``NS_ERROR_...``), or the first words of the message."""
    if loaded:
        return LOADED
    code = error_page_code(detail)
    if code:
        return "error page %s" % code
    name = re.search(r"\bNS_ERROR_[A-Z0-9_]+", detail or "")
    return name.group(0) if name else "error: %s" % ((detail or "no message").strip()[:80])


#: The errors of a connection, by the XPCOM code the log prints (netwerk module 0x804B0000 + the number of xpcom/base/ErrorList.py) and by the NSPR code of ``ErrorAccordingToNSPR`` (nsprpub/pr/include/prerr.h).
XPCOM_ERRORS = {0x804B000D: "NS_ERROR_CONNECTION_REFUSED", 0x804B000E: "NS_ERROR_NET_TIMEOUT", 0x804B0010: "NS_ERROR_OFFLINE", 0x804B0014: "NS_ERROR_NET_RESET", 0x804B001E: "NS_ERROR_UNKNOWN_HOST",
                0x804B0035: "NS_ERROR_SOCKET_ADDRESS_NOT_SUPPORTED", 0x804B0047: "NS_ERROR_NET_INTERRUPT", 0x804B0048: "NS_ERROR_PROXY_CONNECTION_REFUSED"}
NSPR_ERRORS = {-5990: "PR_IO_TIMEOUT_ERROR", -5986: "PR_ADDRESS_NOT_AVAILABLE_ERROR", -5985: "PR_ADDRESS_NOT_SUPPORTED_ERROR", -5981: "PR_CONNECT_REFUSED_ERROR", -5980: "PR_NETWORK_UNREACHABLE_ERROR",
               -5979: "PR_CONNECT_TIMEOUT_ERROR", -5966: "PR_NO_ACCESS_RIGHTS_ERROR", -5961: "PR_CONNECT_RESET_ERROR", -5927: "PR_HOST_UNREACHABLE_ERROR"}
#: STATE_CONNECTING of nsSocketTransport (netwerk/base/nsSocketTransport2.h:133-137: CLOSED 0, IDLE 1, RESOLVING 2, CONNECTING 3, TRANSFERRING 4).
STATE_CONNECTING = 3
#: The result of a connection that stood: ``OnSocketConnected`` logs ``advancing to STATE_TRANSFERRING`` (netwerk/base/nsSocketTransport2.cpp:1978).
CONNECTED = "connected"
RE_TRYING = re.compile(r"/nsSocketTransport\s+trying address: (\S+)")
RE_CONNECTED = re.compile(r"/nsSocketTransport\s+advancing to STATE_TRANSFERRING")
RE_FAILED = re.compile(r"/nsSocketTransport\s+connection failed! \[reason=([0-9A-Fa-f]+)\]")
RE_RECOVER = re.compile(r"/nsSocketTransport\s+nsSocketTransport::RecoverFromError \[this=\S+ state=([0-9A-Fa-f]+) cond=([0-9A-Fa-f]+)\]")
RE_NSPR = re.compile(r"/nsSocketTransport\s+ErrorAccordingToNSPR \[in=(-?\d+) out=([0-9A-Fa-f]+)\]")
RE_CONFIRMATION = re.compile(r"TRRService finishing confirmation test \S+ (\d+) ([0-9A-Fa-f]+)")


def error_text(reason: str, nspr: Optional[int] = None) -> str:
    """``804b000d NS_ERROR_CONNECTION_REFUSED (PR_NETWORK_UNREACHABLE_ERROR)``: the code the log prints, its name, and the NSPR error under it when the log shows it."""
    number = int(reason, 16)
    text = "%08x %s" % (number, XPCOM_ERRORS.get(number, "unknown"))
    return text + (" (%s)" % NSPR_ERRORS.get(nspr, "NSPR %d" % nspr) if nspr is not None else "")


def parse_moz_log(text: str, addresses: Sequence[str]) -> Dict[str, Any]:
    """What the log of a reading says (``MOZ_LOG`` ``nsSocketTransport:5,nsHostResolver:5``): ``attempts``, the connections tried to one of ``addresses`` (the lab's site addresses) in the order they were started, each
    ``{address, result}`` with ``result`` ``connected``, or the error the log gives for it, or None (nothing was logged for it); and ``confirmations``, the ends of the confirmation of the DoH (``{state, status}``, status
    ``0`` a success).

    The socket thread logs the lines of every transport one after the other and a line does not name its transport, so an end (a connection that stood, or a failure) is given to the OLDEST attempt that has no result,
    whatever its address: the browser's other connections (the DoH's own) are in the sequence and are dropped at the end, not before. When several connections are tried at once the address that goes with a result is the
    order of the log; the log itself is kept with the run (``moz-<label>.log.gz``). A connection that fails on the spot is logged by ``RecoverFromError`` in the state CONNECTING alone; one that fails after the poll is
    logged by ``connection failed!`` and then by ``RecoverFromError`` with the same error, which is not a second failure."""
    wanted = set()
    for address in addresses:
        try:
            wanted.add(str(ipaddress.ip_address(address)))
        except ValueError:
            continue
    attempts: List[Dict[str, Any]] = []
    confirmations: List[Dict[str, Any]] = []
    last_nspr: Optional[Tuple[int, int]] = None
    just_failed: Optional[int] = None

    def settle(result: str) -> None:
        for attempt in attempts:
            if attempt["result"] is None:
                attempt["result"] = result
                return

    def fail(reason: str) -> None:
        number = int(reason, 16)
        settle(error_text(reason, last_nspr[0] if last_nspr is not None and last_nspr[1] == number else None))

    for line in text.splitlines():
        found = RE_TRYING.search(line)
        if found:
            attempts.append({"address": found.group(1), "result": None})
            just_failed = None
            continue
        if RE_CONNECTED.search(line):
            settle(CONNECTED)
            just_failed = None
            continue
        found = RE_NSPR.search(line)
        if found:
            last_nspr = (int(found.group(1)), int(found.group(2), 16))
            continue
        found = RE_FAILED.search(line)
        if found:
            fail(found.group(1))
            just_failed = int(found.group(1), 16)
            continue
        found = RE_RECOVER.search(line)
        if found:
            number = int(found.group(2), 16)
            if int(found.group(1), 16) == STATE_CONNECTING and number != 0 and just_failed != number:
                fail(found.group(2))
            just_failed = None
            continue
        found = RE_CONFIRMATION.search(line)
        if found:
            confirmations.append({"state": int(found.group(1)), "status": found.group(2).upper()})
    kept = []
    for attempt in attempts:
        try:
            if str(ipaddress.ip_address(attempt["address"])) in wanted:
                kept.append(attempt)
        except ValueError:
            continue
    return {"attempts": kept, "confirmations": confirmations, "lines": len(text.splitlines())}


def attempts_text(attempts: Optional[Sequence[Dict[str, Any]]]) -> str:
    if attempts is None:
        return "no log"
    if not attempts:
        return "none tried"
    return "; ".join("%s %s" % (a["address"], "no result logged" if a.get("result") is None else CONNECTED if a["result"] == CONNECTED else "failed " + str(a["result"])) for a in attempts)


# ---------------------------------------------------------------------------------------------------------------------------------------------- the verdict and the table

def types_of(records: Sequence[Dict[str, Any]], label: str, host: str, channel: Optional[str] = None) -> List[str]:
    """The types of the questions about ``host`` the BROWSER asked during the reading ``label``, by ``channel`` (``doh`` or ``system``) or all."""
    return sort_types(str(r.get("type")) for r in records
                      if r.get("label") == label and r.get("actor") == FIREFOX and host_of(str(r.get("name"))) == host and (channel is None or channel_of(r) == channel))


def confirmation_asked(records: Sequence[Dict[str, Any]], label: str) -> bool:
    """True when the DoH received, during the reading, the question that confirms it (type NS, the name of ``network.trr.confirmationNS``) from the browser."""
    return any(r.get("label") == label and r.get("actor") == FIREFOX and channel_of(r) == DOH and str(r.get("type")) == CONFIRMATION_TYPE and host_of(str(r.get("name"))) == CONFIRMATION_NAME for r in records)


def judge(readings: Sequence[Dict[str, Any]], records: Sequence[Dict[str, Any]], proofs: Sequence[Dict[str, Any]], servers: Dict[str, Any], notes: Optional[Sequence[str]] = None,
          logs: Optional[Dict[str, Dict[str, Any]]] = None) -> Dict[str, Any]:
    """The verdict. ``readings``: one per ``(round, mode, state, gesture)`` of the plan, each ``{round, mode, state, gesture, label, ran, outcome, error}``; ``records``: the whole DNS and DoH log; ``proofs``: ``{round, state,
    when, addresses, routes, ...}``; ``notes``: facts that make the measurement not valid (a proxy on the machine, ...); ``logs``: ``{label: parse_moz_log(...)}``. Never an empty answer as a result: a reading with no
    question about its name is NOT MEASURED, and an empty log measures nothing. A mode-2 reading in which the DoH was asked nothing about the name is marked ``trr_used`` false and never counted as a reading of the DoH."""
    invalid: List[str] = list(notes or []) + servers_on_ipv4(servers)
    unmeasured: List[str] = []
    if not servers.get("dns") or not servers.get("doh") or not servers.get("site"):
        unmeasured.append("the DNS, the DoH or the site of the lab was not started")
    if not records:
        unmeasured.append("the DNS log is empty: nothing was measured (this is not 'no question')")
    cells: Dict[Tuple[int, int, str, str], Dict[str, Any]] = {}
    for reading in readings:
        round_number, mode, state, gesture, label = reading["round"], reading["mode"], reading["state"], reading["gesture"], reading["label"]
        host = GESTURE_HOST[gesture]
        mine = [p for p in proofs if p.get("round") == round_number and p.get("state") == state]
        log = (logs or {}).get(label)
        cell: Dict[str, Any] = {"label": label, "mode": mode, "gesture": gesture, "host": host, "doh": [], "system": [], "trr_used": False, "confirmation_asked": False, "outcome": reading.get("outcome"),
                                "attempts": (log or {}).get("attempts"), "status": "measured", "why": []}
        if not reading.get("ran"):
            cell["status"] = "not measured"
            cell["why"].append("the reading did not run: %s" % (reading.get("error") or "no reason recorded"))
        else:
            cell["doh"], cell["system"] = types_of(records, label, host, DOH), types_of(records, label, host, SYSTEM)
            cell["trr_used"] = bool(cell["doh"])
            cell["confirmation_asked"] = confirmation_asked(records, label)
            if not cell["doh"] and not cell["system"]:
                cell["status"] = "not measured"
                others = sorted({"%s %s (%s)" % (r.get("name"), r.get("type"), channel_of(r)) for r in records if r.get("label") == label and r.get("actor") == FIREFOX})
                cell["why"].append("no question about %s reached the DoH or the system's resolver during the reading (outcome: %s; the browser's other questions: %s)" % (host, reading.get("outcome"), ", ".join(others) or "none"))
            elif mode == 3 and not cell["doh"]:
                cell["status"] = "not measured"
                cell["why"].append("mode 3: no question about %s reached the DoH, only the system's resolver was asked (%s): the DoH was not used" % (host, "+".join(cell["system"])))
        if not mine:
            cell["status"] = "not measured"
            cell["why"].append("no proof of the state was made")
        wrong = [reason for proof in mine for reason in check_proof(state, proof)]
        if wrong:
            cell["status"] = "invalid"
            cell["why"] += sorted(set(wrong))
        if cell["status"] == "measured" and state == "S3":
            if gesture == "navigate" and "AAAA" not in cell["doh"]:
                cell["status"] = "invalid"
                cell["why"].append("the control failed (%s): no AAAA question about %s reached the DoH with a global IPv6 address and a default route (DoH: %s; system: %s%s)"
                                   % (MODE_TEXT[mode], host, "+".join(cell["doh"]) or NONE_ASKED, "+".join(cell["system"]) or NONE_ASKED, "; " + TRR_NOT_USED if not cell["trr_used"] else ""))
            if gesture == "aaaa-only" and reading.get("outcome") != LOADED:
                cell["status"] = "invalid"
                cell["why"].append("the control failed (%s): the page of %s did not load with a global IPv6 address and a default route (outcome: %s)" % (MODE_TEXT[mode], host, reading.get("outcome")))
        cells[(round_number, mode, state, gesture)] = cell
        for why in cell["why"]:
            (invalid if cell["status"] == "invalid" else unmeasured).append("%s: %s" % (label, why))
    invalid_unique = list(dict.fromkeys(invalid))
    unmeasured_unique = list(dict.fromkeys(unmeasured))
    code = EXIT_INVALID if invalid_unique else EXIT_UNMEASURED if unmeasured_unique else EXIT_VALID
    return {"exit": code, "valid": code == EXIT_VALID, "invalid": invalid_unique, "unmeasured": unmeasured_unique, "cells": {"%d/%d/%s/%s" % key: value for key, value in cells.items()},
            "rows": build_rows(cells), "mode2": mode2_facts(cells),
            "no_log": sorted(c["label"] for c in cells.values() if c["status"] != "not measured" and c["gesture"] in ATTEMPT_GESTURES and c["attempts"] is None)}


def cell_texts(cell: Optional[Dict[str, Any]], gesture: str) -> Dict[str, str]:
    """The four texts of a cell: ``doh``, ``system``, ``outcome``, ``attempts``; ``n/m`` where it was not measured or its state was not what it claims."""
    if cell is None or cell["status"] != "measured":
        return {key: NOT_MEASURED for key in ("doh", "system", "outcome", "attempts")}
    doh = "+".join(cell["doh"]) or NONE_ASKED
    if cell["mode"] == 2 and not cell["trr_used"]:
        doh = TRR_NOT_USED
    return {"doh": doh, "system": "+".join(cell["system"]) or NONE_ASKED, "outcome": str(cell["outcome"]), "attempts": attempts_text(cell["attempts"]) if gesture in ATTEMPT_GESTURES else "-"}


def build_rows(cells: Dict[Tuple[int, int, str, str], Dict[str, Any]]) -> List[Dict[str, Any]]:
    """One row per (mode, gesture, state), each text of it one entry per round, in order."""
    rows = []
    for mode in MODES:
        for gesture in GESTURES:
            for state in STATES:
                texts = [cell_texts(cells.get((r, mode, state, gesture)), gesture) for r in range(1, ROUNDS + 1)]
                rows.append({"mode": mode, "gesture": gesture, "state": state, **{key: [t[key] for t in texts] for key in ("doh", "system", "outcome", "attempts")}})
    return rows


def mode2_facts(cells: Dict[Tuple[int, int, str, str], Dict[str, Any]]) -> Dict[str, Any]:
    """What the summary says of the confirmation in mode 2: the readings that ran, those in which the DoH received the confirmation question, and those marked ``TRR not used``."""
    ran = [c for c in cells.values() if c["mode"] == 2 and c["status"] != "not measured"]
    return {"readings": len(ran), "confirmation_asked": sum(1 for c in ran if c["confirmation_asked"]), "trr_not_used": sorted(c["label"] for c in ran if not c["trr_used"])}


def render_table(rows: Sequence[Dict[str, Any]]) -> str:
    lines = ["| mode | gesture | state | asked the DoH | asked the system's resolver | ends in | connections tried (address, result) |", "|---|---|---|---|---|---|---|"]
    for row in rows:
        lines.append("| %s | %s | %s: %s | %s |" % (MODE_TEXT[row["mode"]], "%s (%s)" % (row["gesture"], GESTURE_TEXT[row["gesture"]]), row["state"], STATE_TEXT[row["state"]],
                                                    " | ".join(" / ".join(row[key]) for key in ("doh", "system", "outcome", "attempts"))))
    return "\n".join(lines)


def describe_proof(proof: Dict[str, Any]) -> str:
    rows = proof.get("addresses") or []
    shown = ", ".join("%s%%%s (%s)" % (r.get("IPAddress", "?").split("%", 1)[0], r.get("InterfaceAlias"), r.get("AddressState")) for r in rows) or "no IPv6 address"
    default = [r for r in (proof.get("routes") or []) if str(r.get("DestinationPrefix")) == "::/0"]
    python = proof.get("python") or {}
    py = "; ".join("%s -> %s" % (name, ", ".join(value) if isinstance(value, list) else value) for name, value in python.items())
    return "%s | IPv6 default route: %s | getaddrinfo(AF_UNSPEC, AI_ADDRCONFIG) from Python: %s" % (shown, ", ".join("via %s on %s" % (r.get("NextHop"), r.get("InterfaceAlias")) for r in default) or "none", py or "not made")


def render_summary(verdict: Dict[str, Any], proofs: Sequence[Dict[str, Any]], info: Dict[str, Any], other_names: Dict[str, int]) -> str:
    text = ["## Retail Firefox 159: the DNS questions on a Windows machine with only IPv4, DoH in mode 3 and in mode 2", ""]
    if verdict["exit"] == EXIT_VALID:
        text.append("Verdict: **valid** (the three states were what they claim and the control S3 held in both modes: the page of the AAAA-only name loaded and the AAAA question reached the DoH).")
    elif verdict["exit"] == EXIT_INVALID:
        text.append("Verdict: **NOT VALID** (exit 1): the measurement does not count.")
    else:
        text.append("Verdict: **NOT MEASURED** (exit 2): part of it could not be made; a cell `n/m` is not 'no question'.")
    for reason in verdict["invalid"]:
        text.append("- NOT VALID: %s" % reason)
    for reason in verdict["unmeasured"]:
        text.append("- NOT MEASURED: %s" % reason)
    mode2 = verdict.get("mode2") or {}
    text += ["", "Each cell: what the browser asked about the gesture's name in the 2 rounds, in order, separated by ` / ` (`n/m`: not measured, or the state was not what it claims; `none`: nothing of that kind was asked; "
             "`%s`: mode 2, nothing about the name reached the DoH, so the reading is not a reading of the DoH). Types are A, AAAA, HTTPS. `ends in`: `loaded`, or the code of the error page. "
             "Connections: the addresses of the lab's site the browser tried, from the log of nsSocketTransport, with what the log says of each (`connected`, `failed` and the error, `no result logged`); a result is given to "
             "the oldest connection that had none, in the order of the log (the note of `parse_moz_log`)." % TRR_NOT_USED, "",
             render_table(verdict["rows"]), ""]
    if info.get("confirmation_ns"):
        text += ["Deviation: `network.trr.confirmationNS` was set to `%s` (the DoH was not confirmed by the NS question of the retail default, `%s`)." % (info["confirmation_ns"], CONFIRMATION_NAME), ""]
    else:
        text += ["Confirmation of the DoH in mode 2 (NS question about `%s`, answered NOERROR by the lab's DoH, a name added to the DoH's zone only): the DoH received it in %d of the %d mode-2 readings that ran; readings marked `%s`: %s." %
                 (CONFIRMATION_NAME, mode2.get("confirmation_asked", 0), mode2.get("readings", 0), TRR_NOT_USED, ", ".join(mode2.get("trr_not_used") or []) or "none"), ""]
    if verdict.get("no_log"):
        text += ["Readings with no log of the browser (the connections are `no log`): %s." % ", ".join(verdict["no_log"]), ""]
    text.append("Windows: %s. Firefox: %s." % (info.get("windows", {}).get("caption") or info.get("windows", {}).get("platform") or "?", info.get("firefox") or "?"))
    if other_names:
        text.append("Other names the browser asked (start-up and connectivity checks, not read): %s." % ", ".join("%s x%d" % item for item in sorted(other_names.items())))
    text += ["", "<details><summary>Proof of each state (addresses, routes, getaddrinfo from Python)</summary>", ""]
    for proof in proofs:
        text.append("- round %s %s %s: %s" % (proof.get("round"), proof.get("state"), proof.get("when"), describe_proof(proof)))
    text += ["", "</details>", ""]
    return "\n".join(text)


# ---------------------------------------------------------------------------------------------------------------------------------------------- self test

def _rec(label: str, name: str, kind: str, actor: str = FIREFOX, transport: str = "udp") -> Dict[str, Any]:
    return {"label": label, "name": name, "type": kind, "actor": actor, "t": 0.0, "transport": transport}


def _addr(address: str, interface: str = "ds-lab", state: str = "Preferred") -> Dict[str, Any]:
    return {"IPAddress": address, "InterfaceAlias": interface, "AddressState": state, "PrefixLength": 64}


LOOPBACK6 = _addr("::1", "Loopback Pseudo-Interface 1")
LINK_LOCAL6 = _addr("fe80::1%12", "Ethernet")
GLOBAL6 = _addr("3000:651:c::2")
DEFAULT_ROUTE = {"DestinationPrefix": "::/0", "NextHop": "3000:651:c::1", "InterfaceAlias": "ds-lab"}
PROOF_OF = {"S1": {"addresses": [LOOPBACK6, LINK_LOCAL6], "routes": []},
            "S2": {"addresses": [LOOPBACK6], "routes": []},
            "S3": {"addresses": [LOOPBACK6, LINK_LOCAL6, GLOBAL6], "routes": [DEFAULT_ROUTE]}}
SERVERS_OK = {"dns": ["198.51.100.53"], "doh": ["198.51.100.53"], "site": "198.51.100.65"}


def _plan() -> List[Dict[str, Any]]:
    return [{"round": r, "mode": m, "state": s, "gesture": g, "label": reading_label(r, m, s, g), "ran": True, "outcome": LOADED if (s == "S3" or g != "aaaa-only") else "error page connectionFailure", "error": None}
            for r, m, s, g in plan()]


def _proofs(override: Optional[Dict[Tuple[int, str], Dict[str, Any]]] = None) -> List[Dict[str, Any]]:
    out = []
    for r in range(1, ROUNDS + 1):
        for s in STATES:
            body = (override or {}).get((r, s), PROOF_OF[s])
            out.append(dict(body, round=r, state=s, when="after-change"))
    return out


def _log(skip_aaaa_in: Sequence[Tuple[int, str]] = (), trr_unused_in_mode2: bool = False) -> List[Dict[str, Any]]:
    """A healthy log. The name with A and AAAA is asked A (and the HTTPS question for the navigations) and, in S3, AAAA; the AAAA-only name is asked AAAA (and HTTPS). Mode 3: all of it to the DoH. Mode 2: the same
    after the confirmation question, to the DoH, or (``trr_unused_in_mode2``) to the system's resolver, the DoH being asked the confirmation alone. ``skip_aaaa_in``: (mode, state) pairs whose AAAA of the name with A and AAAA
    is left out."""
    records: List[Dict[str, Any]] = []
    for reading in _plan():
        mode, state, gesture, label, host = reading["mode"], reading["state"], reading["gesture"], reading["label"], GESTURE_HOST[reading["gesture"]]
        transport = "udp" if (mode == 2 and trr_unused_in_mode2) else "doh"
        if mode == 2:
            records.append(_rec(label, CONFIRMATION_NAME, CONFIRMATION_TYPE, transport="doh"))
        if gesture != "aaaa-only":
            records.append(_rec(label, host, "A", transport=transport))
        if gesture == "aaaa-only" or (state == "S3" and (mode, state) not in skip_aaaa_in):
            records.append(_rec(label, host, "AAAA", transport=transport))
        if gesture != "preconnect":
            records.append(_rec(label, "_8080._https." + host, "HTTPS", transport=transport))
        records.append(_rec(label, "example.org", "A", transport=transport))      # a question of the connectivity check, never read
        records.append(_rec(label, host, "AAAA", PYTHON))                          # Python's own question: never counted for the browser
    return records


#: An invented log in the format of MOZ_LOG with ``timestamp,sync``: an attempt to the site's IPv6 address that fails on the spot, one to its IPv4 address that stands, one to the DoH that stands, a failure that is not a
#: connection's (state 2, resolving), and the end of a confirmation.
SAMPLE_MOZ_LOG = """\
2026-12-16 10:00:00.100000 UTC - [Socket 1000: Socket Thread]: D/nsSocketTransport nsSocketTransport 000001 origin dual.test doing dns for dual.test
2026-12-16 10:00:00.200000 UTC - [Socket 1000: Socket Thread]: D/nsSocketTransport   trying address: 2001:db8:651::65
2026-12-16 10:00:00.200100 UTC - [Socket 1000: Socket Thread]: D/nsSocketTransport ErrorAccordingToNSPR [in=-5980 out=804b000d]
2026-12-16 10:00:00.200200 UTC - [Socket 1000: Socket Thread]: D/nsSocketTransport nsSocketTransport::RecoverFromError [this=000001 state=3 cond=804b000d]
2026-12-16 10:00:00.300000 UTC - [Socket 1000: Socket Thread]: D/nsSocketTransport   trying address: 198.51.100.65
2026-12-16 10:00:00.310000 UTC - [Socket 1000: Socket Thread]: D/nsSocketTransport   trying address: 198.51.100.53
2026-12-16 10:00:00.400000 UTC - [Socket 1000: Socket Thread]: D/nsSocketTransport   advancing to STATE_TRANSFERRING
2026-12-16 10:00:00.410000 UTC - [Socket 1000: Socket Thread]: D/nsSocketTransport   advancing to STATE_TRANSFERRING
2026-12-16 10:00:00.500000 UTC - [Socket 1000: Socket Thread]: D/nsSocketTransport nsSocketTransport::RecoverFromError [this=000003 state=2 cond=804b001e]
2026-12-16 10:00:00.600000 UTC - [Parent 900: Main Thread]: D/nsHostResolver TRRService finishing confirmation test https://doh.gateway.test:4433/dns-query 3 0
"""


def selftest() -> int:
    checks = 0

    def check(condition: bool, what: str) -> None:
        nonlocal checks
        checks += 1
        if not condition:
            raise AssertionError("selftest: " + what)

    check([state_order(r) for r in (1, 2)] == [("S1", "S2", "S3"), ("S2", "S3", "S1")], "the order of the states rotates")
    check([mode_order(r) for r in (1, 2)] == [(3, 2), (2, 3)], "the order of the modes rotates")
    check(len(plan()) == 36 and len(set(plan())) == 36 and all(plan()[i][2] == plan()[i + 5][2] for i in range(0, 36, 6)), "36 readings, six of a state in a row")
    check(reading_label(2, 3, "S1", "navigate") == "r2-m3-S1-navigate", "the label of a reading")
    check(host_of("_8080._https.Dual.Test.") == "dual.test" and host_of("pre.test") == "pre.test", "the HTTPS prefix is taken off the name")
    check(sort_types(["HTTPS", "AAAA", "A", "A"]) == ["A", "AAAA", "HTTPS"], "types are sorted A, AAAA, HTTPS")
    check(classify_address("fe80::1%12") == "link-local" and classify_address("::1") == "loopback" and classify_address("fd00::1") == "global" and classify_address("2001:db8::1") == "global", "addresses are classified")
    check(channel_of({"transport": "doh"}) == DOH and channel_of({"transport": "udp"}) == SYSTEM and channel_of({"transport": "tcp"}) == SYSTEM and channel_of({}) == SYSTEM, "the road of a question")

    # the outcome of a navigation
    check(outcome_of(True, None) == LOADED, "a loaded page is loaded")
    check(outcome_of(False, "Reached error page: about:neterror?e=dnsNotFound&u=http%3A//v6only.test%3A8080/family&c=UTF-8") == "error page dnsNotFound", "the code of an error page")
    check(outcome_of(False, "Reached error page: about:neterror?e=connectionFailure&u=x.") == "error page connectionFailure", "the code stops at the end of the address")
    check(outcome_of(False, "NS_ERROR_UNKNOWN_HOST while loading") == "NS_ERROR_UNKNOWN_HOST" and outcome_of(False, "boom").startswith("error: boom"), "an error with no page is named")

    # the log of the browser: the result of an attempt, the confirmation, the connections that are not the site's
    log = parse_moz_log(SAMPLE_MOZ_LOG, ["198.51.100.65", "2001:db8:651::65"])
    check([a["address"] for a in log["attempts"]] == ["2001:db8:651::65", "198.51.100.65"], "only the site's addresses, in the order of the log: %s" % log["attempts"])
    check(log["attempts"][0]["result"] == "804b000d NS_ERROR_CONNECTION_REFUSED (PR_NETWORK_UNREACHABLE_ERROR)", "a failure on the spot (RecoverFromError in the state CONNECTING) with its NSPR error: %s" % log["attempts"][0])
    check(log["attempts"][1]["result"] == CONNECTED, "a connection that stood: %s" % log["attempts"])
    check(log["confirmations"] == [{"state": 3, "status": "0"}] and log["lines"] == len(SAMPLE_MOZ_LOG.splitlines()), "the end of the confirmation is read")
    text = attempts_text(log["attempts"])
    check("2001:db8:651::65 failed 804b000d NS_ERROR_CONNECTION_REFUSED" in text and "198.51.100.65 connected" in text, "the attempts read in a cell: %s" % text)
    # a failure after the poll is logged twice (connection failed, then RecoverFromError) and counts once; a failure outside the state CONNECTING is not a connection's; an attempt with no end says so
    twice = parse_moz_log("/nsSocketTransport   trying address: 198.51.100.65\n/nsSocketTransport   trying address: 198.51.100.65\n/nsSocketTransport   connection failed! [reason=804b000e]\n"
                          "/nsSocketTransport nsSocketTransport::RecoverFromError [this=1 state=3 cond=804b000e]\n/nsSocketTransport nsSocketTransport::RecoverFromError [this=2 state=4 cond=804b0014]\n", ["198.51.100.65"])
    check([a["result"] and a["result"].split()[1] for a in twice["attempts"]] == ["NS_ERROR_NET_TIMEOUT", None] and "no result logged" in attempts_text(twice["attempts"]), "one failure counts once: %s" % twice["attempts"])
    check(attempts_text([]) == "none tried" and attempts_text(None) == "no log", "an empty list is 'none tried', no log is 'no log'")

    # 1. a healthy run: S3 shows the AAAA at the DoH and the AAAA-only page loads, the table says what each reading asked
    verdict = judge(_plan(), _log(), _proofs(), SERVERS_OK)
    check(verdict["exit"] == EXIT_VALID and verdict["valid"], "a healthy run is valid: %s %s" % (verdict["invalid"], verdict["unmeasured"]))
    rows = {(r["mode"], r["gesture"], r["state"]): r for r in verdict["rows"]}
    check(len(verdict["rows"]) == 18 and len(verdict["cells"]) == 36 and all(c["status"] == "measured" for c in verdict["cells"].values()), "18 rows, 36 cells, all measured")
    check(rows[(3, "navigate", "S1")]["doh"] == ["A+HTTPS"] * 2 and rows[(3, "navigate", "S3")]["doh"] == ["A+AAAA+HTTPS"] * 2 and rows[(3, "navigate", "S3")]["system"] == [NONE_ASKED] * 2, "mode 3 asks the DoH, not the system")
    check(rows[(2, "preconnect", "S2")]["doh"] == ["A"] * 2 and rows[(2, "aaaa-only", "S1")]["doh"] == ["AAAA+HTTPS"] * 2, "the cells hold the types")
    check(rows[(2, "aaaa-only", "S1")]["outcome"] == ["error page connectionFailure"] * 2 and rows[(3, "aaaa-only", "S3")]["outcome"] == [LOADED] * 2, "the cells hold the outcomes")
    check(rows[(3, "preconnect", "S1")]["attempts"] == ["-", "-"], "the attempts are shown for the two navigations only")
    check(verdict["mode2"]["readings"] == 18 and verdict["mode2"]["confirmation_asked"] == 18 and verdict["mode2"]["trr_not_used"] == [], "every mode-2 reading saw the confirmation")
    table = render_table(verdict["rows"])
    check(len(table.splitlines()) == 20 and "A+AAAA+HTTPS / A+AAAA+HTTPS" in table and "mode 2 (TRR first)" in table, "the table renders")

    # 2. the control: S3 without the AAAA at the DoH in one mode; the page of the AAAA-only name that does not load in S3
    verdict = judge(_plan(), _log(skip_aaaa_in=[(3, "S3")]), _proofs(), SERVERS_OK)
    check(verdict["exit"] == EXIT_INVALID and any("the control failed (mode 3 (TRR only))" in r and "no AAAA question about dual.test reached the DoH" in r for r in verdict["invalid"]), "S3 without the AAAA at the DoH is not valid")
    rows = {(r["mode"], r["gesture"], r["state"]): r for r in verdict["rows"]}
    check(rows[(3, "navigate", "S3")]["doh"] == [NOT_MEASURED] * 2 and rows[(2, "navigate", "S3")]["doh"] == ["A+AAAA+HTTPS"] * 2 and rows[(3, "navigate", "S1")]["doh"] == ["A+HTTPS"] * 2, "the other cells keep their text")
    failing = [dict(r, outcome="error page connectionFailure") if (r["state"] == "S3" and r["gesture"] == "aaaa-only" and r["mode"] == 2) else r for r in _plan()]
    verdict = judge(failing, _log(), _proofs(), SERVERS_OK)
    check(verdict["exit"] == EXIT_INVALID and any("(mode 2 (TRR first)): the page of v6only.test did not load" in r for r in verdict["invalid"]), "an AAAA-only page that does not load in S3 is not valid")
    check(judge([dict(r, outcome="error page connectionFailure") if (r["state"] != "S3" and r["gesture"] == "aaaa-only") else r for r in _plan()], _log(), _proofs(), SERVERS_OK)["exit"] == EXIT_VALID,
          "an AAAA-only page that does not load in S1 or S2 is a result, not a failure")

    # 3. mode 2 where the DoH is not used: marked, never counted as a reading of the DoH, and the control catches it in S3
    verdict = judge(_plan(), _log(trr_unused_in_mode2=True), _proofs(), SERVERS_OK)
    rows = {(r["mode"], r["gesture"], r["state"]): r for r in verdict["rows"]}
    check(verdict["exit"] == EXIT_INVALID and any("TRR not used" in r and "mode 2" in r for r in verdict["invalid"]), "mode 2 with no DoH in S3 fails the control")
    check(rows[(2, "navigate", "S1")]["doh"] == [TRR_NOT_USED] * 2 and rows[(2, "navigate", "S1")]["system"] == ["A+HTTPS"] * 2 and verdict["mode2"]["trr_not_used"] != [], "a mode-2 reading with no DoH is marked and the system's questions are kept")
    check(verdict["mode2"]["confirmation_asked"] == 18, "the confirmation question is counted apart from the use")

    # 4. mode 3 where only the system's resolver is asked is not measured (the DoH was not used)
    only_system = [dict(r, transport="udp") if str(r.get("label")).startswith("r1-m3-S1") else r for r in _log()]
    verdict = judge(_plan(), only_system, _proofs(), SERVERS_OK)
    check(verdict["exit"] == EXIT_UNMEASURED and any("mode 3: no question about" in r for r in verdict["unmeasured"]), "mode 3 with the system's questions only is not measured")

    # 5. S1 with a global address: not valid, and the cells of that round are n/m
    wrong = {(2, "S1"): {"addresses": [LOOPBACK6, LINK_LOCAL6, GLOBAL6], "routes": [DEFAULT_ROUTE]}}
    verdict = judge(_plan(), _log(), _proofs(wrong), SERVERS_OK)
    rows = {(r["mode"], r["gesture"], r["state"]): r for r in verdict["rows"]}
    check(verdict["exit"] == EXIT_INVALID and any("S1 is not IPv4 only" in r for r in verdict["invalid"]), "S1 with a global address is not valid")
    check(rows[(3, "navigate", "S1")]["doh"] == ["A+HTTPS", NOT_MEASURED] and rows[(2, "navigate", "S1")]["doh"] == ["A+HTTPS", NOT_MEASURED], "only the cells of that round are n/m")

    # 6. S2 with a link-local address left, S1 with none, S3 with no route or a Tentative address, S3 with a site that does not listen on IPv6
    check(any("S2 still has link-local" in r for r in judge(_plan(), _log(), _proofs({(1, "S2"): PROOF_OF["S1"]}), SERVERS_OK)["invalid"]), "S2 with a link-local address is not valid")
    check(any("S1 has no link-local" in r for r in judge(_plan(), _log(), _proofs({(2, "S1"): PROOF_OF["S2"]}), SERVERS_OK)["invalid"]), "S1 with no link-local address is not valid")
    no_route = {(1, "S3"): {"addresses": PROOF_OF["S3"]["addresses"], "routes": []}}
    check(any("no IPv6 default route" in r for r in judge(_plan(), _log(), _proofs(no_route), SERVERS_OK)["invalid"]), "S3 without a default route is not valid")
    tentative = {(1, "S3"): {"addresses": [LOOPBACK6, _addr("3000:651:c::2", state="Tentative")], "routes": [DEFAULT_ROUTE]}}
    check(any("Preferred" in r for r in judge(_plan(), _log(), _proofs(tentative), SERVERS_OK)["invalid"]), "S3 with a Tentative address is not valid")
    no_site6 = {(1, "S3"): dict(PROOF_OF["S3"], site6_error="OSError: the address is not available")}
    check(any("the site does not listen on its IPv6 address" in r for r in judge(_plan(), _log(), _proofs(no_site6), SERVERS_OK)["invalid"]), "S3 with a site that does not listen is not valid")

    # 7. an empty log is NOT MEASURED, never 'no question'
    verdict = judge(_plan(), [], _proofs(), SERVERS_OK)
    check(verdict["exit"] == EXIT_UNMEASURED and any("log is empty" in r for r in verdict["unmeasured"]), "an empty log is not measured")
    check(all(text == [NOT_MEASURED] * 2 for row in verdict["rows"] for text in (row["doh"], row["system"], row["outcome"])), "every cell of an empty log is n/m")

    # 8. a reading with only Python's questions or only the connectivity names is not measured; one that did not run is not measured
    log = [r for r in _log() if not (r["label"] == reading_label(1, 3, "S1", "navigate") and r["actor"] == FIREFOX and host_of(r["name"]) == "dual.test")]
    verdict = judge(_plan(), log, _proofs(), SERVERS_OK)
    rows = {(r["mode"], r["gesture"], r["state"]): r for r in verdict["rows"]}
    check(verdict["exit"] == EXIT_UNMEASURED and rows[(3, "navigate", "S1")]["doh"][0] == NOT_MEASURED and rows[(3, "navigate", "S1")]["doh"][1] == "A+HTTPS", "a reading with no question about its name is n/m")
    ran_not = _plan()
    ran_not[0]["ran"], ran_not[0]["error"] = False, "the browser did not start"
    verdict = judge(ran_not, _log(), _proofs(), SERVERS_OK)
    check(verdict["exit"] == EXIT_UNMEASURED and any("did not start" in r for r in verdict["unmeasured"]), "a reading that did not run is not measured")

    # 9. no proof of a state; a DNS, a DoH or a site on IPv6; a note that invalidates; servers that did not start
    verdict = judge(_plan(), _log(), [p for p in _proofs() if not (p["round"] == 1 and p["state"] == "S2")], SERVERS_OK)
    check(verdict["exit"] == EXIT_UNMEASURED and any("no proof of the state" in r for r in verdict["unmeasured"]), "no proof means not measured")
    check(judge(_plan(), _log(), _proofs(), dict(SERVERS_OK, doh=["198.51.100.53", "2001:db8::53"]))["exit"] == EXIT_INVALID, "a DoH on IPv6 is not valid")
    check(judge(_plan(), _log(), _proofs(), dict(SERVERS_OK, dns=["2001:db8::53"]))["exit"] == EXIT_INVALID, "a DNS on IPv6 is not valid")
    check(judge(_plan(), _log(), _proofs(), SERVERS_OK, ["the machine has a proxy"])["exit"] == EXIT_INVALID, "a note invalidates")
    verdict = judge(_plan(), _log(), _proofs(), {"dns": [], "doh": [], "site": None})
    check(verdict["exit"] == EXIT_UNMEASURED and any("was not started" in r for r in verdict["unmeasured"]), "servers that did not start are not measured, not invalid")
    check(judge(_plan(), _log(), _proofs(), dict(SERVERS_OK, doh=[]))["exit"] == EXIT_UNMEASURED, "a DoH that did not start is not measured")

    # 10. the Python queries are never the browser's: a log with only Python's questions measures nothing
    only_python = [dict(r, actor=PYTHON) for r in _log()]
    check(judge(_plan(), only_python, _proofs(), SERVERS_OK)["exit"] == EXIT_UNMEASURED, "only Python's questions are not a measurement")

    # 11. the connections of the log are in the cell of a navigation; a reading with no log is said so and does not fail the verdict
    labelled = {reading_label(1, 3, "S1", "navigate"): parse_moz_log(SAMPLE_MOZ_LOG, ["198.51.100.65", "2001:db8:651::65"])}
    verdict = judge(_plan(), _log(), _proofs(), SERVERS_OK, logs=labelled)
    rows = {(r["mode"], r["gesture"], r["state"]): r for r in verdict["rows"]}
    check("2001:db8:651::65 failed 804b000d" in rows[(3, "navigate", "S1")]["attempts"][0] and rows[(3, "navigate", "S1")]["attempts"][1] == "no log" and verdict["exit"] == EXIT_VALID, "the connections are in the cell, a missing log says so")
    check(reading_label(1, 3, "S1", "navigate") not in verdict["no_log"] and len(verdict["no_log"]) == 24 - 1, "the readings with no log are listed (the two navigations only)")

    # 12. the summary names the verdict, the reasons, the confirmation and the deviation
    summary = render_summary(judge(_plan(), _log(skip_aaaa_in=[(3, "S3")]), _proofs(), SERVERS_OK), _proofs(), {"windows": {"caption": "W"}, "firefox": "159.0"}, {"example.org x3 via doh": 3})
    check("NOT VALID" in summary and "the control failed" in summary and "| mode 3 (TRR only)" in summary and "received it in 18 of the 18 mode-2 readings" in summary, "the summary says why")
    summary = render_summary(judge(_plan(), _log(), _proofs(), SERVERS_OK), _proofs(), {"windows": {"caption": "W"}, "firefox": "159.0", "confirmation_ns": "skip"}, {})
    check("Deviation: `network.trr.confirmationNS` was set to `skip`" in summary and "**valid**" in summary, "the deviation is in the summary")
    print("selftest: %d checks passed" % checks)
    return 0


# ---------------------------------------------------------------------------------------------------------------------------------------------- the lab (needs the wrapper's tests and a Windows runner)

#: What this file takes from the lab of the dual-stack matrix and the DoH tests; ``check_lab_names`` proves every one exists.
LAB_NAMES = {
    "_dualstack_lab": ("WindowsLab", "LabError", "powershell", "run", "find_devcon", "SITE4", "SITE6", "DNS4", "DNS_PORT", "NAMES", "ZONE_SUFFIX", "ADAPTER_ALIAS", "DUAL_STACK", "client", "connectivity_host_names",
                       "LOOPBACK_HARDWARE_ID", "ADAPTER_DESCRIPTION", "kill_tree"),
    "_dualstack_dns": ("ZoneServer", "build_zone"),
    "_dualstack_services": ("PRE_HOST", "page_zone_records", "connectivity_zone", "LabAuthority", "LabDoh", "_TcpService", "EXAMPLE4", "EXAMPLE6"),
    "_dualstack_cells": ("CellRetailSession", "side_prefs", "RETAIL_RESTORED_PREFS", "prepare_trust_model"),
    "_doh_servers": ("DOH_HOST", "DOH_PATH"),
    "_retail_reference": ("RetailDriver", "retail_executable"),
    "_waits": ("wait_until",),
}
WINDOWS_LAB_METHODS = ("check_online", "_wait_for_adapter", "teardown")
MODULES: Dict[str, Any] = {}


def load_lab(wrapper: Path) -> None:
    """Imports the lab's modules from ``<wrapper>/tests`` into ``MODULES``."""
    import importlib

    tests = str((wrapper / "tests").resolve())
    if tests not in sys.path:
        sys.path.insert(0, tests)
    for name in LAB_NAMES:
        MODULES[name] = importlib.import_module(name)


def check_lab_names(wrapper: Path) -> List[str]:
    """The names of ``LAB_NAMES`` the lab does not have (and the values the gestures rely on that differ from the lab's): empty when all is as this file expects."""
    import inspect

    load_lab(wrapper)
    missing = ["%s.%s" % (module, attr) for module, attrs in LAB_NAMES.items() for attr in attrs if not hasattr(MODULES[module], attr)]
    missing += ["WindowsLab.%s" % m for m in WINDOWS_LAB_METHODS if not hasattr(MODULES["_dualstack_lab"].WindowsLab, m)]
    lab, services = MODULES["_dualstack_lab"], MODULES["_dualstack_services"]
    if not missing:
        if "trust_model" not in inspect.signature(MODULES["_dualstack_cells"].CellRetailSession.__init__).parameters:
            missing.append("_dualstack_cells.CellRetailSession takes no trust_model (the roots of the lab cannot be in the profile before the start)")
        if len(inspect.signature(services.LabDoh.__init__).parameters) != 3:
            missing.append("_dualstack_services.LabDoh is not LabDoh(zone, record)")
        if (lab.NAMES["dual"], lab.NAMES["v6only"], services.PRE_HOST) != (GESTURE_HOST["navigate"], GESTURE_HOST["aaaa-only"], GESTURE_HOST["preconnect"]):
            missing.append("the names of the gestures differ from the lab's (%s, %s, %s)" % (lab.NAMES["dual"], lab.NAMES["v6only"], services.PRE_HOST))
        zone = MODULES["_dualstack_dns"].build_zone({services.PRE_HOST: services.page_zone_records()[services.PRE_HOST], **services.connectivity_zone()})
        for host in GESTURE_HOST.values():
            if not {"A", "AAAA"} <= set(zone.get(host, {})) and host != GESTURE_HOST["aaaa-only"]:
                missing.append("the zone has no A and AAAA for %s" % host)
        if set(zone.get(GESTURE_HOST["aaaa-only"], {})) != {"AAAA"}:
            missing.append("the zone of %s is not AAAA only" % GESTURE_HOST["aaaa-only"])
        if CONFIRMATION_NAME in zone:
            missing.append("the zone of the lab already has %s: the DoH's zone adds it, one owner" % CONFIRMATION_NAME)
    return missing


# ---------------------------------------------------------------------------------------------------------------------------------------------- the machine

PAGELOAD_MS = 30000
PRECONNECT_LIMIT_S = 20.0
#: The most a mode-2 reading waits for the confirmation question to reach the DoH before it opens the gesture (it waits for the question, this is the guard).
CONFIRMATION_LIMIT_S = 20.0
STATE_LIMIT_S = 90.0
DEFAULT_BUDGET_S = 900.0
#: AI_ADDRCONFIG (the flag Firefox passes to the system, and Python's own call below), by its Windows value when the module does not name it.
SOCKET_FLAG_ADDRCONFIG = getattr(socket, "AI_ADDRCONFIG", 0x0400)


def q(text: str) -> str:
    """A PowerShell single-quoted string."""
    return "'" + str(text).replace("'", "''") + "'"


def ps(script: str, check: bool = True, timeout: float = 180.0) -> Any:
    return MODULES["_dualstack_lab"].powershell(script, check=check, timeout=timeout)


def ps_json(script: str, timeout: float = 180.0) -> Any:
    done = ps(script, timeout=timeout)
    text = done.stdout.strip()
    return json.loads(text) if text else None


def as_rows(value: Any) -> List[Dict[str, Any]]:
    if value is None:
        return []
    return [value] if isinstance(value, dict) else list(value)


def online() -> Tuple[bool, str]:
    import urllib.error
    import urllib.request

    try:
        with urllib.request.urlopen("https://api.github.com/", timeout=30) as reply:
            return True, "HTTP %d" % reply.status
    except urllib.error.HTTPError as failure:
        return True, "HTTP %d" % failure.code
    except Exception as failure:      # noqa: BLE001  any other failure is "not online", with its words
        return False, "%s: %s" % (type(failure).__name__, failure)


class Recorder:
    """The ``log`` of the DNS server and of the DoH: every question gets the time, the label of the reading that is current and who is asking; one line of ``dns-log.jsonl`` each, written at once."""

    def __init__(self, path: Path) -> None:
        path.parent.mkdir(parents=True, exist_ok=True)
        self._file = open(path, "w", encoding="utf-8")
        self._lock = threading.Lock()
        self.records: List[Dict[str, Any]] = []
        self.current: Dict[str, Any] = {}

    def __call__(self, record: Dict[str, Any]) -> None:
        with self._lock:
            now = time.time()
            stamped = dict(record, t=round(now, 3), iso=time.strftime("%H:%M:%S", time.gmtime(now)) + ".%03d" % int((now % 1) * 1000),
                           label=self.current.get("label"), actor=self.current.get("actor"), round=self.current.get("round"), mode=self.current.get("mode"), state=self.current.get("state"),
                           gesture=self.current.get("gesture"))
            self.records.append(stamped)
            self._file.write(json.dumps(stamped, sort_keys=True) + "\n")
            self._file.flush()

    def doh(self, record: Dict[str, Any]) -> None:
        """The ``record`` callback of the lab's DoH: its question, with the transport ``doh``."""
        self({"name": record.get("name"), "type": record.get("type"), "transport": "doh", "family": record.get("family"), "method": record.get("method")})

    def scope(self, label: str, actor: str, round_number: int, mode: Optional[int], state: str, gesture: Optional[str]) -> "_Scope":
        return _Scope(self, {"label": label, "actor": actor, "round": round_number, "mode": mode, "state": state, "gesture": gesture})

    def snapshot(self) -> List[Dict[str, Any]]:
        with self._lock:
            return list(self.records)

    def close(self) -> None:
        self._file.close()


class _Scope:
    def __init__(self, recorder: Recorder, current: Dict[str, Any]) -> None:
        self.recorder, self.current = recorder, current

    def __enter__(self) -> "_Scope":
        self.recorder.current = self.current
        return self

    def __exit__(self, *exc: Any) -> None:
        self.recorder.current = {}


class Site:
    """The site, on one IPv4 address (and, in S3 only, on its IPv6 address at the same port): ``/family`` (a line of text), ``/preconnect`` (a page whose only link is ``rel=preconnect`` to the other name), every connection and
    request recorded with the label of the reading that is current."""

    def __init__(self, recorder: Recorder, address: str, preconnect_host: str) -> None:
        from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

        site = self
        self.recorder, self.preconnect_host = recorder, preconnect_host
        self.connections: List[Dict[str, Any]] = []
        self.requests: List[Dict[str, Any]] = []
        self.lock = threading.Lock()

        class Handler(BaseHTTPRequestHandler):
            protocol_version = "HTTP/1.1"

            def do_GET(self) -> None:  # noqa: N802
                path = self.path.split("?", 1)[0]
                if path == "/preconnect":
                    body = ('<!doctype html><title>preconnect</title><link rel="preconnect" href="http://%s:%d/"><p>page</p>' % (site.preconnect_host, site.port)).encode("utf-8")
                elif path == "/family":
                    body = b"ok\n"
                else:
                    body = b""
                with site.lock:
                    site.requests.append({"t": round(time.time(), 3), "label": site.recorder.current.get("label"), "path": path, "host": self.headers.get("Host"), "to": self.connection.getsockname()[0]})
                self.send_response(200 if body else 404)
                self.send_header("Content-Type", "text/html; charset=utf-8" if path == "/preconnect" else "text/plain; charset=utf-8")
                self.send_header("Content-Length", str(len(body)))
                self.send_header("Cache-Control", "no-store")
                self.send_header("Connection", "close")
                self.end_headers()
                self.wfile.write(body)

            def log_message(self, format: str, *args: object) -> None:  # noqa: A002
                return

        class Server(ThreadingHTTPServer):
            daemon_threads = True
            allow_reuse_address = True

            def server_bind(self) -> None:
                socketserver.TCPServer.server_bind(self)      # not HTTPServer's: it asks the system's resolver for the name of the address, a question that is no one's reading
                self.server_name, self.server_port = str(self.server_address[0]), self.server_address[1]

            def get_request(self) -> Any:
                connection, peer = super().get_request()
                with site.lock:
                    site.connections.append({"t": round(time.time(), 3), "label": site.recorder.current.get("label"), "to": connection.getsockname()[0]})
                return connection, peer

        class Server6(Server):
            address_family = socket.AF_INET6

        self._handler, self._server6_class = Handler, Server6
        self.server = Server((address, 0), Handler)
        self.address = address
        self.port = self.server.server_address[1]
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)
        self.thread.start()
        self.server6: Optional[Any] = None
        self.thread6: Optional[threading.Thread] = None

    def open_v6(self, address: str) -> None:
        """Listens on ``address`` (an IPv6 address of the adapter, S3) at the port of the IPv4 listener."""
        self.close_v6()
        self.server6 = self._server6_class((address, self.port), self._handler)
        self.thread6 = threading.Thread(target=self.server6.serve_forever, daemon=True)
        self.thread6.start()

    def close_v6(self) -> None:
        server, self.server6 = self.server6, None
        if server is not None:
            server.shutdown()
            server.server_close()
        if self.thread6 is not None:
            self.thread6.join(20.0)
            self.thread6 = None

    def connections_of(self, label: str) -> int:
        with self.lock:
            return sum(1 for c in self.connections if c["label"] == label)

    def stop(self) -> None:
        self.close_v6()
        self.server.shutdown()
        self.server.server_close()


class Doh:
    """The lab's DoH on an IPv4 address of the adapter: ``LabDoh`` (RFC 8484 over h2) answering from ``zone``, with a certificate of the lab's CA for ``doh.gateway.test`` and the address, every question recorded with the
    transport ``doh``."""

    def __init__(self, authority: Any, zone: Dict[str, Dict[str, List[str]]], recorder: Recorder, address: str) -> None:
        services, doh_servers = MODULES["_dualstack_services"], MODULES["_doh_servers"]
        self.address, self.host, self.path = address, doh_servers.DOH_HOST, doh_servers.DOH_PATH
        self.failures: List[Tuple[str, BaseException]] = []
        self.server = services.LabDoh(zone, recorder.doh)
        self.server.use_certificate(*authority.issue("doh", [self.host], [address]))
        listener = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        listener.bind((address, 0))
        listener.listen(32)
        self.port = listener.getsockname()[1]
        self.service = services._TcpService("doh", listener, lambda connection, _peer, _track, _token: self.server.serve(connection, "4"), lambda name, failure: self.failures.append((name, failure)))
        self.service.start()

    @property
    def uri(self) -> str:
        return "https://%s:%d%s" % (self.host, self.port, self.path)

    def stop(self) -> None:
        self.service.stop()
        self.server.close()


class Machine:
    """The Windows machine of the run: the lab adapter, the DNS rule, the three states and the proof of each."""

    def __init__(self, wrapper: Path, out: Path) -> None:
        self.wrapper, self.out = wrapper, out
        self.lab = MODULES["_dualstack_lab"]
        self.leg = self.lab.client(self.lab.DUAL_STACK).v6      # the global IPv6 address of S3 (and its gateway)
        self.alias = self.lab.ADAPTER_ALIAS
        self.windows = self.lab.WindowsLab(online)
        self.notes: List[str] = []

    # -- the lab: an adapter with IPv4 addresses only
    def build(self) -> None:
        lab = self.lab
        import ctypes

        if not ctypes.windll.shell32.IsUserAnAdmin():
            raise lab.LabError("the lab needs an administrator (devcon installs a device, the policy rule is machine-wide)")
        devcon = lab.find_devcon()
        if devcon is None:
            raise lab.LabError("devcon.exe not found")
        self.windows.check_online("start")
        inf = os.path.join(os.environ.get("windir", r"C:\Windows"), "inf", "netloop.inf")
        lab.WindowsLab.teardown()
        done = lab.run([devcon, "install", inf, lab.LOOPBACK_HARDWARE_ID], check=False, timeout=300)
        if done.returncode not in (0, 1):      # 1 is "installed, a reboot is wanted": the adapter works without one
            raise lab.LabError("devcon install exited %d: %s %s" % (done.returncode, done.stdout.strip(), done.stderr.strip()))
        self.windows.adapter_made = True
        self.windows._wait_for_adapter()
        self.windows.check_online("the adapter was made")
        wanted = [lab.SITE4, lab.DNS4]
        lines = ["Set-NetIPInterface -InterfaceAlias %s -AddressFamily IPv4 -Dhcp Disabled -DadTransmits 0" % q(self.alias), self.interface_v6_settings()]
        lines += ["New-NetIPAddress -InterfaceAlias %s -IPAddress %s -PrefixLength 32 | Out-Null" % (q(self.alias), q(a)) for a in wanted]
        ps("; ".join(lines))
        state: List[str] = []

        def preferred() -> bool:
            state.append(ps("Get-NetIPAddress -AddressFamily IPv4 -InterfaceAlias %s | ForEach-Object { '{0} {1}' -f $_.IPAddress, [string]$_.AddressState }" % q(self.alias), check=False).stdout)
            held = {row.split()[0] for row in state[-1].splitlines() if len(row.split()) == 2 and row.split()[1] == "Preferred"}
            return all(a in held for a in wanted)

        if not MODULES["_waits"].wait_until(preferred, 120.0, lambda: time.sleep(1.0)):
            raise lab.LabError("the IPv4 addresses of the adapter were not all preferred in 120 s (last: %s)" % (state[-1] if state else ""))
        self.windows.check_online("the addresses were added")
        namespaces = ",".join(q(n) for n in [lab.ZONE_SUFFIX] + lab.connectivity_host_names())
        out = ps("(Add-DnsClientNrptRule -Namespace %s -NameServers %s -PassThru).Name" % (namespaces, q(lab.DNS4))).stdout.strip()
        if not out:
            raise lab.LabError("Add-DnsClientNrptRule returned no rule name")
        self.windows.nrpt_rule = out.splitlines()[-1].strip()
        ps("Clear-DnsClientCache")
        self.windows.check_online("the name-resolution rule was added")

    def interface_v6_settings(self) -> str:
        return "Set-NetIPInterface -InterfaceAlias %s -AddressFamily IPv6 -DadTransmits 0 -RouterDiscovery Disabled -ErrorAction SilentlyContinue" % q(self.alias)

    # -- the bindings of the adapters, as they were
    def save_bindings(self) -> List[Dict[str, Any]]:
        rows = as_rows(ps_json("ConvertTo-Json -Compress @(Get-NetAdapterBinding -ComponentID ms_tcpip6 | ForEach-Object { @{Name=[string]$_.Name; Enabled=[bool]$_.Enabled} })"))
        (self.out / "adapter-bindings-before.json").write_text(json.dumps(rows, indent=2) + "\n", encoding="utf-8")
        return rows

    def system_facts(self) -> Dict[str, Any]:
        facts = ps_json("ConvertTo-Json -Compress @{caption=[string](Get-CimInstance Win32_OperatingSystem).Caption; version=[string](Get-CimInstance Win32_OperatingSystem).Version; build=[string](Get-CimInstance Win32_OperatingSystem).BuildNumber; "
                        "proxyEnable=[string](Get-ItemProperty 'HKCU:\\Software\\Microsoft\\Windows\\CurrentVersion\\Internet Settings' -ErrorAction SilentlyContinue).ProxyEnable; "
                        "winhttp=(netsh winhttp show proxy | Out-String).Trim()}") or {}
        facts["platform"] = sys.platform
        if str(facts.get("proxyEnable") or "0") not in ("", "0"):
            self.notes.append("the machine has a system proxy (ProxyEnable=%s): the run is not 'no proxy'" % facts.get("proxyEnable"))
        return facts

    # -- the three states
    def remove_global(self) -> None:
        ps("Remove-NetRoute -DestinationPrefix '::/0' -InterfaceAlias %s -Confirm:$false -ErrorAction SilentlyContinue; Remove-NetIPAddress -IPAddress %s,%s -Confirm:$false -ErrorAction SilentlyContinue"
           % (q(self.alias), q(self.leg.client), q(self.lab.SITE6)), check=False)

    def go(self, state: str) -> Dict[str, Any]:
        """Brings the machine to ``state`` from any other, waits until the system SHOWS it (the proof is read again until ``check_proof`` is satisfied, with a limit), and returns the proof. The proof is written whatever it shows."""
        step_notes: List[str] = []
        self.remove_global()
        changed = ps("%s-NetAdapterBinding -Name '*' -ComponentID ms_tcpip6" % ("Disable" if state == "S2" else "Enable"), check=False)
        if changed.returncode != 0:
            step_notes.append("the change of the IPv6 binding of the adapters failed: %s" % (changed.stderr or changed.stdout).strip()[:300])
        if state != "S2":
            if state == "S3":
                self.windows_wait_interface()
                ps(self.interface_v6_settings(), check=False)
                for address, prefix in ((self.leg.client, self.leg.prefix), (self.lab.SITE6, 128)):
                    done = ps("New-NetIPAddress -InterfaceAlias %s -IPAddress %s -PrefixLength %d -PolicyStore ActiveStore | Out-Null" % (q(self.alias), q(address), prefix), check=False)
                    if done.returncode != 0:
                        step_notes.append("New-NetIPAddress %s/%d failed: %s" % (address, prefix, (done.stderr or done.stdout).strip()[:300]))
                added = ps("New-NetRoute -DestinationPrefix '::/0' -InterfaceAlias %s -NextHop %s -PolicyStore ActiveStore | Out-Null" % (q(self.alias), q(self.leg.gateway)), check=False)
                if added.returncode != 0:
                    step_notes.append("New-NetRoute with the gateway %s failed (%s); tried the on-link next hop ::" % (self.leg.gateway, (added.stderr or added.stdout).strip()[:300]))
                    on_link = ps("New-NetRoute -DestinationPrefix '::/0' -InterfaceAlias %s -NextHop '::' -PolicyStore ActiveStore | Out-Null" % q(self.alias), check=False)
                    if on_link.returncode != 0:
                        step_notes.append("New-NetRoute with the next hop :: failed too: %s" % (on_link.stderr or on_link.stdout).strip()[:300])
        seen: List[Dict[str, Any]] = []

        def shown() -> bool:
            seen.append(self.read_proof())
            return not check_proof(state, seen[-1])

        MODULES["_waits"].wait_until(shown, STATE_LIMIT_S, lambda: time.sleep(1.0))
        proof = seen[-1]
        proof["notes"] = step_notes
        return proof

    def windows_wait_interface(self) -> None:
        """After Enable-NetAdapterBinding: until the adapter has its IPv6 interface again (a link-local address), the event the next commands need."""
        MODULES["_waits"].wait_until(lambda: any(r.get("InterfaceAlias") == self.alias for r in self.read_proof()["addresses"]), STATE_LIMIT_S, lambda: time.sleep(1.0))

    def read_proof(self) -> Dict[str, Any]:
        script = ("$r = [ordered]@{}; "
                  "$r['addresses'] = @(Get-NetIPAddress -AddressFamily IPv6 -ErrorAction SilentlyContinue | ForEach-Object { [ordered]@{IPAddress=[string]$_.IPAddress; InterfaceAlias=[string]$_.InterfaceAlias; PrefixLength=[int]$_.PrefixLength; AddressState=[string]$_.AddressState; PrefixOrigin=[string]$_.PrefixOrigin} }); "
                  "$r['routes'] = @(Get-NetRoute -AddressFamily IPv6 -ErrorAction SilentlyContinue | ForEach-Object { [ordered]@{DestinationPrefix=[string]$_.DestinationPrefix; NextHop=[string]$_.NextHop; InterfaceAlias=[string]$_.InterfaceAlias; RouteMetric=[int]$_.RouteMetric} }); "
                  "$r['bindings'] = @(Get-NetAdapterBinding -ComponentID ms_tcpip6 -ErrorAction SilentlyContinue | ForEach-Object { [ordered]@{Name=[string]$_.Name; Enabled=[bool]$_.Enabled} }); "
                  "$r['adapters'] = @(Get-NetAdapter -ErrorAction SilentlyContinue | ForEach-Object { [ordered]@{Name=[string]$_.Name; Status=[string]$_.Status; InterfaceDescription=[string]$_.InterfaceDescription} }); "
                  "$r | ConvertTo-Json -Depth 5 -Compress")
        raw = ps_json(script) or {}
        return {key: as_rows(raw.get(key)) for key in ("addresses", "routes", "bindings", "adapters")}

    def python_getaddrinfo(self, port: int) -> Dict[str, Any]:
        """What getaddrinfo(AF_UNSPEC, AI_ADDRCONFIG) gives from Python for the three names, the cache flushed before each; its questions are marked ``python`` by the caller's scope."""
        out: Dict[str, Any] = {}
        for host in GESTURE_HOST.values():
            flush_dns()
            try:
                found = socket.getaddrinfo(host, port, socket.AF_UNSPEC, socket.SOCK_STREAM, 0, SOCKET_FLAG_ADDRCONFIG)
                out[host] = sorted({info[4][0] for info in found})
            except OSError as failure:
                out[host] = "error: %s" % failure
        return out


def flush_dns() -> None:
    MODULES["_dualstack_lab"].run(["ipconfig", "/flushdns"], check=False, timeout=60)


def firefox_facts(executable: str) -> str:
    import configparser

    ini = Path(executable).with_name("application.ini")
    parser = configparser.ConfigParser(interpolation=None)
    try:
        parser.read(ini, encoding="utf-8")
        return "%s (build %s, %s)" % (parser.get("App", "Version"), parser.get("App", "BuildID"), Path(executable).name)
    except (OSError, configparser.Error):
        return "unknown (%s)" % executable


# ---------------------------------------------------------------------------------------------------------------------------------------------- the gestures

def gesture_navigate(ctx: "Run", driver: Any, label: str, host: str, path: str) -> Tuple[bool, str]:
    """``(loaded, detail)``: the page, or the message of the navigation that ended on an error page."""
    url = "http://%s:%d%s" % (host, ctx.site.port, path)
    try:
        driver.goto(url)
        return True, ""
    except (RuntimeError, OSError) as failure:      # Marionette answers a navigation that ended on an error page with an error that names it
        return False, str(failure)[:400]


def gesture_preconnect(ctx: "Run", driver: Any, label: str, host: str) -> Tuple[bool, str]:
    """The page comes from the IPv4 literal of the site (no question of its own); its link names ``host``. The reading ends when the browser has asked for ``host`` (A) AND the site has accepted a second connection (the preconnect), with a limit."""
    loaded, detail = gesture_navigate(ctx, driver, label, ctx.site.address, "/preconnect")
    seen_name = lambda: any(r.get("label") == label and r.get("actor") == FIREFOX and r.get("type") == "A" and host_of(str(r.get("name"))) == host for r in ctx.recorder.snapshot())
    done = MODULES["_waits"].wait_until(lambda: seen_name() and ctx.site.connections_of(label) >= 2, PRECONNECT_LIMIT_S, lambda: time.sleep(0.2))
    note = "the browser asked for %s and the site saw its connection" % host if done else "limit %.0f s: name asked=%s, connections of the site=%d" % (PRECONNECT_LIMIT_S, seen_name(), ctx.site.connections_of(label))
    return loaded, (detail + " " if detail else "") + note


GESTURE_RUN = {"navigate": lambda ctx, d, label, host: gesture_navigate(ctx, d, label, host, "/family"),
               "aaaa-only": lambda ctx, d, label, host: gesture_navigate(ctx, d, label, host, "/family"),
               "preconnect": gesture_preconnect}


def read_and_pack_log(out: Path, label: str, addresses: Sequence[str]) -> Optional[Dict[str, Any]]:
    """The parse of the log of a reading (the file MOZ_LOG_FILE made: the name given with ``.moz_log`` added by Firefox, and the files of the other processes if it splits them); the log is then compressed (``.gz``) to keep
    the artifact small. None when there is no log."""
    files = [f for f in sorted(out.glob("moz-%s.log*" % label)) if f.suffix != ".gz"]
    if not files:
        return None
    text = "".join(f.read_text(encoding="utf-8", errors="replace") for f in files)
    for f in files:
        with open(f, "rb") as source, gzip.open(str(f) + ".gz", "wb") as target:
            target.write(source.read())
        f.unlink()
    return parse_moz_log(text, addresses)


class Run:
    def __init__(self, wrapper: Path, out: Path, budget: float, confirmation_ns: str = "") -> None:
        self.wrapper, self.out, self.budget, self.confirmation_ns = wrapper, out, budget, confirmation_ns
        self.started = time.monotonic()
        self.recorder = Recorder(out / "dns-log.jsonl")
        self.machine: Optional[Machine] = None
        self.dns: Any = None
        self.doh: Optional[Doh] = None
        self.site: Optional[Site] = None
        self.trust_model: Optional[Path] = None
        self.readings: List[Dict[str, Any]] = []
        self.proofs: List[Dict[str, Any]] = []
        self.logs: Dict[str, Dict[str, Any]] = {}
        self.info: Dict[str, Any] = {}

    def prefs(self, mode: int) -> Dict[str, Any]:
        """The prefs of the retail side of the matrix (``side_prefs``) with the DoH: ``network.trr.mode``, ``network.trr.uri``, ``network.trr.bootstrapAddr``. Nothing that touches the family of an address."""
        cells, lab = MODULES["_dualstack_cells"], MODULES["_dualstack_lab"]
        trr: Dict[str, Any] = {"network.trr.mode": mode, "network.trr.uri": self.doh.uri if self.doh is not None else None, "network.trr.bootstrapAddr": lab.DNS4}
        if self.confirmation_ns:
            trr["network.trr.confirmationNS"] = self.confirmation_ns
        return cells.side_prefs("retail", {"prefs": trr, "webrtc": None})

    def reading(self, round_number: int, mode: int, state: str, gesture: str) -> Dict[str, Any]:
        label = reading_label(round_number, mode, state, gesture)
        reading: Dict[str, Any] = {"round": round_number, "mode": mode, "state": state, "gesture": gesture, "label": label, "host": GESTURE_HOST[gesture], "ran": False, "outcome": None, "detail": None, "error": None}
        if time.monotonic() - self.started > self.budget:
            reading["error"] = "the time budget of %.0f s was spent before this reading" % self.budget
            return reading
        flush_dns()
        for variable, value in (("MOZ_LOG", MOZ_LOG_MODULES), ("MOZ_LOG_FILE", str(self.out / ("moz-%s.log" % label)))):
            os.environ[variable] = value
        began = time.monotonic()
        try:
            with self.recorder.scope(label, FIREFOX, round_number, mode, state, gesture):
                with MODULES["_dualstack_cells"].CellRetailSession(self.info["executable"], self.prefs(mode), {}, trust_model=self.trust_model) as session:
                    driver = MODULES["_retail_reference"].RetailDriver(session)
                    session.call("content", "WebDriver:SetTimeouts", {"pageLoad": PAGELOAD_MS})
                    if mode == 2:
                        reading["confirmation_waited"] = MODULES["_waits"].wait_until(lambda: confirmation_asked(self.recorder.snapshot(), label), CONFIRMATION_LIMIT_S, lambda: time.sleep(0.2))
                    loaded, detail = GESTURE_RUN[gesture](self, driver, label, GESTURE_HOST[gesture])
                    reading["outcome"], reading["detail"], reading["ran"] = outcome_of(loaded, detail), detail, True
        except Exception as failure:      # noqa: BLE001  a browser that did not start or a session that broke: this reading is not measured, and says why
            reading["error"] = "%s: %s" % (type(failure).__name__, str(failure)[:300])
        reading["seconds"] = round(time.monotonic() - began, 1)
        for variable in ("MOZ_LOG", "MOZ_LOG_FILE"):
            os.environ.pop(variable, None)
        lab = MODULES["_dualstack_lab"]
        parsed = read_and_pack_log(self.out, label, [lab.SITE4, lab.SITE6])
        if parsed is not None:
            self.logs[label] = parsed
        return reading


def environment_for_browser() -> List[str]:
    """No proxy: the variables a browser would read are taken out of this process's environment; returns the names taken out."""
    gone = [name for name in list(os.environ) if name.lower() in ("http_proxy", "https_proxy", "all_proxy", "ftp_proxy")]
    for name in gone:
        os.environ.pop(name, None)
    return gone


def write_result(run: Run, verdict: Dict[str, Any], extra: Dict[str, Any]) -> None:
    records = run.recorder.snapshot()
    readings = []
    for reading in run.readings:
        cell = verdict["cells"].get("%d/%d/%s/%s" % (reading["round"], reading["mode"], reading["state"], reading["gesture"]), {})
        queries = [{k: r.get(k) for k in ("name", "type", "t", "iso", "transport", "family")} for r in records if r.get("label") == reading["label"] and r.get("actor") == FIREFOX]
        readings.append(dict(reading, status=cell.get("status"), why=cell.get("why"), doh_types=cell.get("doh"), system_types=cell.get("system"), trr_used=cell.get("trr_used"),
                             confirmation_asked=cell.get("confirmation_asked"), attempts=cell.get("attempts"), confirmations=(run.logs.get(reading["label"]) or {}).get("confirmations"), queries=queries))
    other: Dict[str, int] = {}
    for r in records:
        if r.get("actor") == FIREFOX and host_of(str(r.get("name"))) not in list(GESTURE_HOST.values()) + [CONFIRMATION_NAME]:
            key = "%s %s via %s" % (host_of(str(r.get("name"))), r.get("type"), channel_of(r))
            other[key] = other.get(key, 0) + 1
    result = {"verdict": {k: verdict[k] for k in ("exit", "valid", "invalid", "unmeasured")}, "rows": verdict["rows"], "mode2": verdict["mode2"], "environment": run.info.get("facts"), "firefox": run.info.get("firefox"),
              "prefs": {str(mode): run.prefs(mode) for mode in MODES} if "_dualstack_cells" in MODULES else None, "confirmation_ns": run.confirmation_ns or None, "readings": readings, "state_proofs": run.proofs,
              "site_requests": run.site.requests if run.site else [], "site_connections": run.site.connections if run.site else [], "doh_failures": [(n, repr(f)) for n, f in (run.doh.failures if run.doh else [])],
              "unattributed_questions": sum(1 for r in records if not r.get("label")), "other_names_of_the_browser": other, **extra}
    (run.out / "result.json").write_text(json.dumps(result, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    summary = render_summary(verdict, run.proofs, {"windows": run.info.get("facts") or {}, "firefox": run.info.get("firefox"), "confirmation_ns": run.confirmation_ns}, other)
    (run.out / "summary.md").write_text(summary, encoding="utf-8")
    print(summary, flush=True)
    target = os.environ.get("GITHUB_STEP_SUMMARY")
    if target:
        with open(target, "a", encoding="utf-8") as handle:
            handle.write(summary + "\n")


def enter_state(run: Run, machine: Machine, round_number: int, state: str) -> Dict[str, Any]:
    """The machine in ``state`` (the site's IPv6 listener closed first and, in S3, opened once the system shows the address), and its proof, written."""
    lab = MODULES["_dualstack_lab"]
    assert run.site is not None
    run.site.close_v6()
    proof = machine.go(state)
    if state == "S3" and not check_proof(state, proof):
        try:
            run.site.open_v6(lab.SITE6)
        except OSError as failure:
            proof["site6_error"] = "%s: %s" % (type(failure).__name__, failure)
    with run.recorder.scope("proof-r%d-%s" % (round_number, state), PYTHON, round_number, None, state, None):
        proof["python"] = machine.python_getaddrinfo(run.site.port)
    proof.update(round=round_number, state=state, when="after-change", online=online())
    return proof


def run_measurement(wrapper: Path, out: Path, budget: float, confirmation_ns: str = "") -> int:
    out.mkdir(parents=True, exist_ok=True)
    missing = check_lab_names(wrapper)
    if missing:
        print("the lab of the wrapper is not what this file expects: %s" % "; ".join(missing), file=sys.stderr)
        return EXIT_UNMEASURED
    lab, dns, services, cells = MODULES["_dualstack_lab"], MODULES["_dualstack_dns"], MODULES["_dualstack_services"], MODULES["_dualstack_cells"]
    run = Run(wrapper, out, budget, confirmation_ns)
    fatal: Optional[str] = None
    run.readings = [{"round": r, "mode": m, "state": s, "gesture": g, "label": reading_label(r, m, s, g), "host": GESTURE_HOST[g], "ran": False, "outcome": None, "error": "not started"} for r, m, s, g in plan()]
    taken_out = environment_for_browser()
    work = Path(tempfile.mkdtemp(prefix="invpw-hunt-doh-"))
    try:
        executable = MODULES["_retail_reference"].retail_executable()
        run.info["executable"], run.info["firefox"] = executable, firefox_facts(executable)
        # the roots of the lab are in the profile before the browser starts (a browser with DoH connects to the lab's DoH at the start)
        authority = services.LabAuthority(work / "ca")
        run.trust_model = cells.prepare_trust_model(executable, str(authority.bundle), work / "retail-trust-model")
        machine = run.machine = Machine(wrapper, out)
        run.info["facts"] = machine.system_facts()
        run.info["facts"]["proxy_environment_variables_removed"] = taken_out
        before = machine.save_bindings()
        run.info["facts"]["bindings_before"] = before
        machine.build()
        zone = dns.build_zone({services.PRE_HOST: services.page_zone_records()[services.PRE_HOST], **services.connectivity_zone()})
        run.dns = dns.ZoneServer([lab.DNS4], lab.DNS_PORT, zone, run.recorder, "retail-ipv4-only-doh")
        run.dns.start()
        # the DoH answers from the same zone and, for the name that confirms it, ``example.com`` more, in its zone only (its NS question is answered NOERROR, NODATA)
        doh_zone = dict(zone, **{CONFIRMATION_NAME: {"A": [services.EXAMPLE4], "AAAA": [services.EXAMPLE6]}})
        run.doh = Doh(authority, doh_zone, run.recorder, lab.DNS4)
        run.site = Site(run.recorder, lab.SITE4, services.PRE_HOST)
        index = 0
        unreachable: Dict[str, str] = {}
        for round_number in range(1, ROUNDS + 1):
            for state in state_order(round_number):
                if state in unreachable:
                    for _mode in mode_order(round_number):
                        for _gesture in GESTURES:
                            run.readings[index]["error"] = "the state %s was not reached in an earlier round: %s" % (state, unreachable[state])
                            index += 1
                    continue
                proof = enter_state(run, machine, round_number, state)
                run.proofs.append(proof)
                print("round %d %s: %s" % (round_number, state, describe_proof(proof)), flush=True)
                wrong = check_proof(state, proof)
                if wrong:
                    unreachable[state] = "; ".join(wrong + list(proof.get("notes") or []))
                    for _mode in mode_order(round_number):
                        for _gesture in GESTURES:
                            run.readings[index]["error"] = "the state %s was not reached (no reading was made): %s" % (state, unreachable[state])
                            index += 1
                    continue
                for mode in mode_order(round_number):
                    for gesture in GESTURES:
                        reading = run.reading(round_number, mode, state, gesture)
                        run.readings[index] = reading
                        index += 1
                        snapshot = run.recorder.snapshot()
                        print("  %s: %s | DoH %s | system %s" % (reading["label"], reading.get("outcome") or reading.get("error"), "+".join(types_of(snapshot, reading["label"], reading["host"], DOH)) or NONE_ASKED,
                                                                "+".join(types_of(snapshot, reading["label"], reading["host"], SYSTEM)) or NONE_ASKED), flush=True)
                again = machine.read_proof()
                again.update(round=round_number, state=state, when="after-the-readings")
                run.proofs.append(again)
    except Exception as failure:      # noqa: BLE001  whatever breaks, the record and the cleanup still run
        fatal = "%s: %s" % (type(failure).__name__, failure)
        print("the run stopped: %s" % fatal, file=sys.stderr, flush=True)
    finally:
        restore(run, out)
    servers = {"dns": [lab.DNS4] if run.dns is not None else [], "doh": [run.doh.address] if run.doh is not None else [], "site": run.site.address if run.site else None}
    verdict = judge(run.readings, run.recorder.snapshot(), run.proofs, servers, run.machine.notes if run.machine else [], run.logs)
    if fatal:
        verdict["unmeasured"].insert(0, "the run stopped: %s" % fatal)
        if verdict["exit"] == EXIT_VALID:
            verdict["exit"], verdict["valid"] = EXIT_UNMEASURED, False
    write_result(run, verdict, {"fatal": fatal})
    run.recorder.close()
    return verdict["exit"]


def restore(run: Run, out: Path) -> None:
    """The servers stopped, the bindings as they were, the rule and the adapter removed."""
    for name, server in (("DNS", run.dns), ("DoH", run.doh), ("site", run.site)):
        if server is None:
            continue
        # a thread of its own with a limit: a server whose loop does not end is left to the end of the process (its threads are daemons), the restoring below must not wait for it
        thread = threading.Thread(target=server.stop, daemon=True)
        thread.start()
        thread.join(20.0)
        if thread.is_alive():
            print("the %s of the lab did not stop in 20 s: left to the end of the process" % name, file=sys.stderr, flush=True)
    restore_machine(out)


def restore_machine(out: Path) -> None:
    lab = MODULES["_dualstack_lab"]
    saved = out / "adapter-bindings-before.json"
    script = "Enable-NetAdapterBinding -Name '*' -ComponentID ms_tcpip6 -ErrorAction SilentlyContinue"
    if saved.is_file():
        try:
            rows = json.loads(saved.read_text(encoding="utf-8"))
            lines = ["%s-NetAdapterBinding -Name %s -ComponentID ms_tcpip6 -ErrorAction SilentlyContinue" % ("Enable" if row.get("Enabled") else "Disable", q(row.get("Name"))) for row in as_rows(rows)]
            script = "; ".join(lines) or script
        except ValueError:
            pass
    lab.powershell(script, check=False)
    lab.WindowsLab.teardown()


def cleanup(wrapper: Path, out: Path) -> int:
    """For the step that always runs: the leftover browsers (profile ``invpw-retail-``) closed with their trees, the bindings as they were, the rule and the adapter removed. Safe to call twice."""
    load_lab(wrapper)
    lab = MODULES["_dualstack_lab"]
    try:
        import psutil

        me = os.getpid()
        for process in psutil.process_iter(["pid", "cmdline"]):
            if process.info["pid"] != me and "invpw-retail-" in " ".join(process.info["cmdline"] or []):
                lab.kill_tree(process.info["pid"])
    except ImportError:
        pass
    restore_machine(out)
    return 0


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)
    for name in ("run", "cleanup"):
        p = sub.add_parser(name)
        p.add_argument("--wrapper", type=Path, required=True, help="the checkout of the wrapper (its tests/ hold the lab)")
        p.add_argument("--out", type=Path, required=True)
        if name == "run":
            p.add_argument("--budget-seconds", type=float, default=DEFAULT_BUDGET_S, help="no reading starts after this many seconds (it is then not measured)")
            p.add_argument("--confirmation-ns", default="", help="set network.trr.confirmationNS to this (``skip``): a deviation the summary writes; empty: the retail default")
    p = sub.add_parser("selftest")
    p.add_argument("--wrapper", type=Path, default=None, help="also prove that every name taken from the lab exists there")
    args = parser.parse_args(argv)
    if args.command == "selftest":
        code = selftest()
        if args.wrapper is not None:
            missing = check_lab_names(args.wrapper)
            print("lab names: %s" % ("all %d exist" % (sum(len(v) for v in LAB_NAMES.values()) + len(WINDOWS_LAB_METHODS)) if not missing else "MISSING " + "; ".join(missing)))
            code = code or (EXIT_UNMEASURED if missing else 0)
        return code
    if args.command == "cleanup":
        return cleanup(args.wrapper, args.out)
    return run_measurement(args.wrapper, args.out, args.budget_seconds, args.confirmation_ns)


if __name__ == "__main__":
    raise SystemExit(main())
