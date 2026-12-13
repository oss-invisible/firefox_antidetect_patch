"""Which DNS questions does RETAIL Firefox 159 put on the wire on a Windows machine that has only IPv4?

usage:
  retail_ipv4_only_dns.py run      --wrapper DIR --out DIR [--budget-seconds N]
  retail_ipv4_only_dns.py cleanup  --wrapper DIR --out DIR
  retail_ipv4_only_dns.py selftest [--wrapper DIR]
exit of ``run``: 0 the measurement is valid; 1 it is NOT valid (a state is not what it claims, or the control S3 shows no AAAA question); 2 it could not be made (a reading is missing, the log is empty).

THE QUESTION. For three gestures of a page (a navigation to a name with A and AAAA; a ``<link rel=preconnect>`` to another name with A and AAAA; a navigation to a name with AAAA only), which types of
DNS question (A, AAAA, HTTPS) reach the DNS, in three states of the machine:
  S1  IPv4 only: no IPv6 address but the link-local ones (fe80::), which stay on.
  S2  IPv6 taken off the adapters (Disable-NetAdapterBinding ms_tcpip6 on all of them): only ::1 is left.
  S3  THE CONTROL: one global IPv6 address on the lab adapter, with a default route. Here the AAAA question MUST appear; if it does not, the instrument does not measure and the verdict is "not valid".
Firefox hands the name to the system with AF_UNSPEC and AI_ADDRCONFIG (netwerk/dns/GetAddrInfo.cpp:236) and does not drop the AAAA itself (network.dns.skip_ipv6_when_no_addresses is false in 159), so Windows decides.

THE SETUP. Retail Firefox 159.0 (the file named by INVPW_RETAIL_FIREFOX, the prefs the lab's retail executor puts in, DoH off by ``network.trr.mode`` 5, no proxy), the lab of the dual-stack matrix
(tests/_dualstack_lab.py: one KM-TEST loopback adapter made with devcon and a name-resolution policy rule that sends ``.test`` to the lab's DNS), but only IPv4 addresses on the adapter until S3. The DNS
(tests/_dualstack_dns.py, in this process, on an IPv4 address) records EVERY question: name, type, time, transport, and which reading (and which actor, the browser or Python) was current. The site answers
on an IPv4 address. Before every reading: ``ipconfig /flushdns`` and a new profile of the browser. 3 rounds; in each the three states, the order rotated. After every change of state the proof of the state is written:
the IPv6 addresses of the adapters, the routes, the bindings, and what getaddrinfo(AF_UNSPEC, AI_ADDRCONFIG) gives from Python for the three names (its questions are marked as Python's).

The first half of this file is pure (no lab, no PowerShell): it reads a DNS log and the proofs and writes the table and the verdict; ``selftest`` proves it on invented logs.
"""
from __future__ import annotations

import argparse
import ipaddress
import json
import os
import socket
import sys
import threading
import time
from pathlib import Path
from typing import Any, Dict, List, Optional, Sequence, Tuple

# ---------------------------------------------------------------------------------------------------------------------------------------------- what is measured

STATES = ("S1", "S2", "S3")
STATE_TEXT = {"S1": "IPv4 only, link-local fe80:: on", "S2": "IPv6 taken off the adapters", "S3": "a global IPv6 address and a default route"}
#: gesture -> the name whose questions are read (the lab's names; ``check_lab_names`` proves they are the lab's).
GESTURE_HOST = {"navigate": "dual.test", "preconnect": "pre.test", "aaaa-only": "v6only.test"}
GESTURES = tuple(GESTURE_HOST)
GESTURE_TEXT = {"navigate": "navigation to a name with A and AAAA", "preconnect": "<link rel=preconnect> to another name with A and AAAA", "aaaa-only": "navigation to a name with AAAA only"}
ROUNDS = 3
TYPE_ORDER = {"A": 0, "AAAA": 1, "HTTPS": 2}
NOT_MEASURED = "n/m"
EXIT_VALID, EXIT_INVALID, EXIT_UNMEASURED = 0, 1, 2
#: The actors of a question: the browser of a reading, or Python's own getaddrinfo (the proof of a state).
FIREFOX, PYTHON = "firefox", "python"


def state_order(round_number: int) -> Tuple[str, ...]:
    """The states of round ``round_number`` (1-based), the order rotated: round 1 S1 S2 S3, round 2 S2 S3 S1, round 3 S3 S1 S2 (each state in each place once)."""
    k = (round_number - 1) % len(STATES)
    return STATES[k:] + STATES[:k]


def reading_label(round_number: int, state: str, gesture: str) -> str:
    return "r%d-%s-%s" % (round_number, state, gesture)


def host_of(name: str) -> str:
    """The host a question is about: lower case, no final dot, and the leading ``_port._https.`` labels of the HTTPS question of a name on a port that is not the default taken off."""
    labels = [part for part in str(name).lower().rstrip(".").split(".") if part != ""]
    while labels and labels[0].startswith("_"):
        labels.pop(0)
    return ".".join(labels)


def sort_types(types: Sequence[str]) -> List[str]:
    return sorted(set(types), key=lambda t: (TYPE_ORDER.get(t, 99), t))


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
    """The reasons why ``proof`` (``addresses``: rows of Get-NetIPAddress -AddressFamily IPv6 of EVERY interface, ``routes``: rows of Get-NetRoute -AddressFamily IPv6) does not show ``state``; none: it does."""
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
    else:
        reasons.append("unknown state %r" % state)
    return reasons


def servers_on_ipv4(servers: Dict[str, Any]) -> List[str]:
    """The reasons why the DNS or the site is not on an IPv4 address (``servers``: ``dns`` a list of bound addresses, ``site`` one address)."""
    reasons = []
    for address in list(servers.get("dns") or []) + ([servers["site"]] if servers.get("site") else []):
        try:
            if ipaddress.ip_address(str(address)).version != 4:
                reasons.append("the lab's DNS or site is on %s, not on an IPv4 address" % address)
        except ValueError:
            reasons.append("the lab's DNS or site address %r cannot be read" % (address,))
    return reasons


# ---------------------------------------------------------------------------------------------------------------------------------------------- the verdict and the table

def types_of(records: Sequence[Dict[str, Any]], label: str, host: str) -> List[str]:
    """The types of the questions about ``host`` the BROWSER asked during the reading ``label``."""
    return sort_types(str(r.get("type")) for r in records if r.get("label") == label and r.get("actor") == FIREFOX and host_of(str(r.get("name"))) == host)


def judge(readings: Sequence[Dict[str, Any]], records: Sequence[Dict[str, Any]], proofs: Sequence[Dict[str, Any]], servers: Dict[str, Any], notes: Optional[Sequence[str]] = None) -> Dict[str, Any]:
    """The verdict. ``readings``: one per (round, state, gesture) of the plan, each ``{round, state, gesture, label, ran, outcome, error}``; ``records``: the whole DNS log; ``proofs``: ``{round, state, when, addresses, routes, ...}``;
    ``notes``: facts that make the measurement not valid (a proxy on the machine, ...). Never an empty answer as a result: a reading with no question about its name is NOT MEASURED, and an empty log measures nothing."""
    invalid: List[str] = list(notes or []) + servers_on_ipv4(servers)
    unmeasured: List[str] = []
    if not servers.get("dns") or not servers.get("site"):
        unmeasured.append("the DNS or the site of the lab was not started")
    if not records:
        unmeasured.append("the DNS log is empty: nothing was measured (this is not 'no question')")
    cells: Dict[Tuple[int, str, str], Dict[str, Any]] = {}
    for reading in readings:
        round_number, state, gesture, label = reading["round"], reading["state"], reading["gesture"], reading["label"]
        host = GESTURE_HOST[gesture]
        mine = [p for p in proofs if p.get("round") == round_number and p.get("state") == state]
        cell: Dict[str, Any] = {"label": label, "host": host, "types": [], "status": "measured", "why": []}
        if not reading.get("ran"):
            cell["status"] = "not measured"
            cell["why"].append("the reading did not run: %s" % (reading.get("error") or "no reason recorded"))
        else:
            cell["types"] = types_of(records, label, host)
            if not cell["types"]:
                cell["status"] = "not measured"
                others = sorted({"%s %s" % (r.get("name"), r.get("type")) for r in records if r.get("label") == label and r.get("actor") == FIREFOX})
                cell["why"].append("no question about %s reached the DNS during the reading (outcome: %s; the browser's other questions: %s)" % (host, reading.get("outcome"), ", ".join(others) or "none"))
        if not mine:
            cell["status"] = "not measured"
            cell["why"].append("no proof of the state was made")
        wrong = [reason for proof in mine for reason in check_proof(state, proof)]
        if wrong:
            cell["status"] = "invalid"
            cell["why"] += sorted(set(wrong))
        if cell["status"] == "measured" and state == "S3" and "AAAA" not in cell["types"]:
            cell["status"] = "invalid"
            cell["why"].append("the control failed: no AAAA question about %s with a global IPv6 address and a default route (saw: %s)" % (host, "+".join(cell["types"])))
        cells[(round_number, state, gesture)] = cell
        for why in cell["why"]:
            (invalid if cell["status"] == "invalid" else unmeasured).append("%s: %s" % (label, why))
    invalid_unique = list(dict.fromkeys(invalid))
    unmeasured_unique = list(dict.fromkeys(unmeasured))
    code = EXIT_INVALID if invalid_unique else EXIT_UNMEASURED if unmeasured_unique else EXIT_VALID
    return {"exit": code, "valid": code == EXIT_VALID, "invalid": invalid_unique, "unmeasured": unmeasured_unique,
            "cells": {"%d/%s/%s" % key: value for key, value in cells.items()}, "table": build_table(cells)}


def cell_text(cell: Optional[Dict[str, Any]]) -> str:
    if cell is None or cell["status"] != "measured":
        return NOT_MEASURED
    return "+".join(cell["types"])


def build_table(cells: Dict[Tuple[int, str, str], Dict[str, Any]]) -> Dict[str, Dict[str, List[str]]]:
    """gesture -> state -> the text of the cell of each round (``A``, ``A+AAAA``, ``A+AAAA+HTTPS``; ``n/m`` where it was not measured or its state was not what it claims)."""
    return {g: {s: [cell_text(cells.get((r, s, g))) for r in range(1, ROUNDS + 1)] for s in STATES} for g in GESTURES}


def render_table(table: Dict[str, Dict[str, List[str]]]) -> str:
    lines = ["| gesture | S1: " + STATE_TEXT["S1"] + " | S2: " + STATE_TEXT["S2"] + " | S3 (control): " + STATE_TEXT["S3"] + " |", "|---|---|---|---|"]
    for gesture in GESTURES:
        lines.append("| %s (%s) | %s |" % (gesture, GESTURE_TEXT[gesture], " | ".join(" / ".join(table[gesture][state]) for state in STATES)))
    return "\n".join(lines)


def describe_proof(proof: Dict[str, Any]) -> str:
    rows = proof.get("addresses") or []
    shown = ", ".join("%s%%%s (%s)" % (r.get("IPAddress", "?").split("%", 1)[0], r.get("InterfaceAlias"), r.get("AddressState")) for r in rows) or "no IPv6 address"
    default = [r for r in (proof.get("routes") or []) if str(r.get("DestinationPrefix")) == "::/0"]
    python = proof.get("python") or {}
    py = "; ".join("%s -> %s" % (name, ", ".join(value) if isinstance(value, list) else value) for name, value in python.items())
    return "%s | IPv6 default route: %s | getaddrinfo(AF_UNSPEC, AI_ADDRCONFIG) from Python: %s" % (shown, ", ".join("via %s on %s" % (r.get("NextHop"), r.get("InterfaceAlias")) for r in default) or "none", py or "not made")


def render_summary(verdict: Dict[str, Any], proofs: Sequence[Dict[str, Any]], info: Dict[str, Any], other_names: Dict[str, int]) -> str:
    text = ["## Retail Firefox 159: the DNS questions on a Windows machine with only IPv4", ""]
    if verdict["exit"] == EXIT_VALID:
        text.append("Verdict: **valid** (the three states were what they claim and the control S3 showed the AAAA question).")
    elif verdict["exit"] == EXIT_INVALID:
        text.append("Verdict: **NOT VALID** (exit 1): the measurement does not count.")
    else:
        text.append("Verdict: **NOT MEASURED** (exit 2): part of it could not be made; a cell `n/m` is not 'no question'.")
    for reason in verdict["invalid"]:
        text.append("- NOT VALID: %s" % reason)
    for reason in verdict["unmeasured"]:
        text.append("- NOT MEASURED: %s" % reason)
    text += ["", "Each cell: the types the browser asked about the gesture's name in the 3 rounds, in order, separated by ` / ` (`n/m`: not measured, or the state was not what it claims).", "", render_table(verdict["table"]), ""]
    text.append("Windows: %s. Firefox: %s." % (info.get("windows", {}).get("caption") or info.get("windows", {}).get("platform") or "?", info.get("firefox") or "?"))
    if other_names:
        text.append("Other names the browser asked (start-up and connectivity checks, not read): %s." % ", ".join("%s x%d" % item for item in sorted(other_names.items())))
    text += ["", "<details><summary>Proof of each state (addresses, routes, getaddrinfo from Python)</summary>", ""]
    for proof in proofs:
        text.append("- round %s %s %s: %s" % (proof.get("round"), proof.get("state"), proof.get("when"), describe_proof(proof)))
    text += ["", "</details>", ""]
    return "\n".join(text)


# ---------------------------------------------------------------------------------------------------------------------------------------------- self test

def _rec(label: str, name: str, kind: str, actor: str = FIREFOX) -> Dict[str, Any]:
    return {"label": label, "name": name, "type": kind, "actor": actor, "t": 0.0, "transport": "udp"}


def _addr(address: str, interface: str = "ds-lab", state: str = "Preferred") -> Dict[str, Any]:
    return {"IPAddress": address, "InterfaceAlias": interface, "AddressState": state, "PrefixLength": 64}


LOOPBACK6 = _addr("::1", "Loopback Pseudo-Interface 1")
LINK_LOCAL6 = _addr("fe80::1%12", "Ethernet")
GLOBAL6 = _addr("3000:651:c::2")
DEFAULT_ROUTE = {"DestinationPrefix": "::/0", "NextHop": "3000:651:c::1", "InterfaceAlias": "ds-lab"}
PROOF_OF = {"S1": {"addresses": [LOOPBACK6, LINK_LOCAL6], "routes": []},
            "S2": {"addresses": [LOOPBACK6], "routes": []},
            "S3": {"addresses": [LOOPBACK6, LINK_LOCAL6, GLOBAL6], "routes": [DEFAULT_ROUTE]}}
SERVERS_OK = {"dns": ["198.51.100.53"], "site": "198.51.100.65"}


def _plan() -> List[Dict[str, Any]]:
    return [{"round": r, "state": s, "gesture": g, "label": reading_label(r, s, g), "ran": True, "outcome": "x", "error": None} for r in range(1, ROUNDS + 1) for s in state_order(r) for g in GESTURES]


def _proofs(override: Optional[Dict[Tuple[int, str], Dict[str, Any]]] = None) -> List[Dict[str, Any]]:
    out = []
    for r in range(1, ROUNDS + 1):
        for s in STATES:
            body = (override or {}).get((r, s), PROOF_OF[s])
            out.append(dict(body, round=r, state=s, when="after-change"))
    return out


def _log(skip_aaaa_in: Sequence[str] = ()) -> List[Dict[str, Any]]:
    """A healthy log: S1 and S2 ask A (and an HTTPS question for the navigations), S3 asks A and AAAA; ``skip_aaaa_in``: states whose AAAA is left out."""
    records: List[Dict[str, Any]] = []
    for reading in _plan():
        state, label, host = reading["state"], reading["label"], GESTURE_HOST[reading["gesture"]]
        records.append(_rec(label, host, "A"))
        if state == "S3" and state not in skip_aaaa_in:
            records.append(_rec(label, host, "AAAA"))
        if reading["gesture"] != "preconnect":
            records.append(_rec(label, "_8080._https." + host, "HTTPS"))
        records.append(_rec(label, "example.org", "A"))      # a question of the connectivity check, never read
        records.append(_rec(label, host, "AAAA", PYTHON))      # Python's own question: never counted for the browser
    return records


def selftest() -> int:
    checks = 0

    def check(condition: bool, what: str) -> None:
        nonlocal checks
        checks += 1
        if not condition:
            raise AssertionError("selftest: " + what)

    check([state_order(r) for r in (1, 2, 3)] == [("S1", "S2", "S3"), ("S2", "S3", "S1"), ("S3", "S1", "S2")], "the order of the states rotates")
    check(all(sorted(state_order(r)) == list(STATES) for r in (1, 2, 3)) and len({state_order(r)[0] for r in (1, 2, 3)}) == 3, "each state is first once")
    check(host_of("_8080._https.Dual.Test.") == "dual.test" and host_of("pre.test") == "pre.test", "the HTTPS prefix is taken off the name")
    check(sort_types(["HTTPS", "AAAA", "A", "A"]) == ["A", "AAAA", "HTTPS"], "types are sorted A, AAAA, HTTPS")
    check(classify_address("fe80::1%12") == "link-local" and classify_address("::1") == "loopback" and classify_address("fd00::1") == "global" and classify_address("2001:db8::1") == "global", "addresses are classified")

    # 1. a healthy run: S3 shows the AAAA, S1 and S2 do not, and the table says so
    verdict = judge(_plan(), _log(), _proofs(), SERVERS_OK)
    check(verdict["exit"] == EXIT_VALID and verdict["valid"], "a healthy run is valid: %s %s" % (verdict["invalid"], verdict["unmeasured"]))
    check(verdict["table"]["navigate"]["S1"] == ["A+HTTPS"] * 3 and verdict["table"]["navigate"]["S3"] == ["A+AAAA+HTTPS"] * 3, "the table has the types of each cell")
    check(verdict["table"]["preconnect"]["S2"] == ["A"] * 3, "the preconnect reads A only")
    check(all(c["status"] == "measured" for c in verdict["cells"].values()) and len(verdict["cells"]) == 27, "27 cells, all measured")
    check(len(render_table(verdict["table"]).splitlines()) == 5 and "A+AAAA+HTTPS / A+AAAA+HTTPS / A+AAAA+HTTPS" in render_table(verdict["table"]), "the table renders")

    # 2. S3 without AAAA: the control failed, the measurement is not valid
    verdict = judge(_plan(), _log(skip_aaaa_in=("S3",)), _proofs(), SERVERS_OK)
    check(verdict["exit"] == EXIT_INVALID and not verdict["valid"], "S3 without AAAA is not valid")
    check(any("the control failed" in r for r in verdict["invalid"]) and verdict["table"]["navigate"]["S3"] == [NOT_MEASURED] * 3, "the S3 cells are n/m and the reason says control")
    check(verdict["table"]["navigate"]["S1"] == ["A+HTTPS"] * 3, "the other states keep their cells")

    # 3. S1 with a global address: not valid, and the cells of that round are n/m
    wrong = {(2, "S1"): {"addresses": [LOOPBACK6, LINK_LOCAL6, GLOBAL6], "routes": [DEFAULT_ROUTE]}}
    verdict = judge(_plan(), _log(), _proofs(wrong), SERVERS_OK)
    check(verdict["exit"] == EXIT_INVALID and any("S1 is not IPv4 only" in r for r in verdict["invalid"]), "S1 with a global address is not valid")
    check(verdict["table"]["navigate"]["S1"] == ["A+HTTPS", NOT_MEASURED, "A+HTTPS"], "only the cells of that round are n/m")

    # 4. S2 with a link-local address left, and S1 with none
    verdict = judge(_plan(), _log(), _proofs({(1, "S2"): PROOF_OF["S1"]}), SERVERS_OK)
    check(verdict["exit"] == EXIT_INVALID and any("S2 still has link-local" in r for r in verdict["invalid"]), "S2 with a link-local address is not valid")
    verdict = judge(_plan(), _log(), _proofs({(3, "S1"): PROOF_OF["S2"]}), SERVERS_OK)
    check(verdict["exit"] == EXIT_INVALID and any("S1 has no link-local" in r for r in verdict["invalid"]), "S1 with no link-local address is not valid")

    # 5. S3 with an address and no default route, and with an address that is not Preferred
    no_route = {(1, "S3"): {"addresses": PROOF_OF["S3"]["addresses"], "routes": []}}
    check(any("no IPv6 default route" in r for r in judge(_plan(), _log(), _proofs(no_route), SERVERS_OK)["invalid"]), "S3 without a default route is not valid")
    tentative = {(1, "S3"): {"addresses": [LOOPBACK6, _addr("3000:651:c::2", state="Tentative")], "routes": [DEFAULT_ROUTE]}}
    check(any("Preferred" in r for r in judge(_plan(), _log(), _proofs(tentative), SERVERS_OK)["invalid"]), "S3 with a Tentative address is not valid")

    # 6. an empty log is NOT MEASURED, never 'no question'
    verdict = judge(_plan(), [], _proofs(), SERVERS_OK)
    check(verdict["exit"] == EXIT_UNMEASURED and any("log is empty" in r for r in verdict["unmeasured"]), "an empty log is not measured")
    check(all(verdict["table"][g][s] == [NOT_MEASURED] * 3 for g in GESTURES for s in STATES), "every cell of an empty log is n/m")

    # 7. a reading with only Python's questions or only the connectivity names is not measured; one that did not run is not measured
    log = [r for r in _log() if not (r["label"] == reading_label(1, "S1", "navigate") and r["actor"] == FIREFOX and host_of(r["name"]) == "dual.test")]
    verdict = judge(_plan(), log, _proofs(), SERVERS_OK)
    check(verdict["exit"] == EXIT_UNMEASURED and verdict["table"]["navigate"]["S1"][0] == NOT_MEASURED and verdict["table"]["navigate"]["S1"][1] == "A+HTTPS", "a reading with no question about its name is n/m")
    plan = _plan()
    plan[0]["ran"], plan[0]["error"] = False, "the browser did not start"
    verdict = judge(plan, _log(), _proofs(), SERVERS_OK)
    check(verdict["exit"] == EXIT_UNMEASURED and any("did not start" in r for r in verdict["unmeasured"]), "a reading that did not run is not measured")

    # 8. no proof of a state; a DNS or a site on IPv6; a note that invalidates
    verdict = judge(_plan(), _log(), [p for p in _proofs() if not (p["round"] == 1 and p["state"] == "S2")], SERVERS_OK)
    check(verdict["exit"] == EXIT_UNMEASURED and verdict["table"]["navigate"]["S2"][0] == NOT_MEASURED, "no proof means not measured")
    verdict = judge(_plan(), _log(), _proofs(), {"dns": ["198.51.100.53", "2001:db8::53"], "site": "198.51.100.65"})
    check(verdict["exit"] == EXIT_INVALID and any("not on an IPv4 address" in r for r in verdict["invalid"]), "a DNS on IPv6 is not valid")
    verdict = judge(_plan(), _log(), _proofs(), SERVERS_OK, ["the machine has a proxy"])
    check(verdict["exit"] == EXIT_INVALID, "a note invalidates")
    verdict = judge(_plan(), _log(), _proofs(), {"dns": [], "site": None})
    check(verdict["exit"] == EXIT_UNMEASURED and any("was not started" in r for r in verdict["unmeasured"]), "servers that did not start are not measured, not invalid")

    # 9. the Python queries are never the browser's: a log with only Python's questions measures nothing
    only_python = [dict(r, actor=PYTHON) for r in _log()]
    check(judge(_plan(), only_python, _proofs(), SERVERS_OK)["exit"] == EXIT_UNMEASURED, "only Python's questions are not a measurement")

    # 10. the summary names the verdict and the reasons
    text = render_summary(judge(_plan(), _log(skip_aaaa_in=("S3",)), _proofs(), SERVERS_OK), _proofs(), {"windows": {"caption": "W"}, "firefox": "159.0"}, {"example.org": 3})
    check("NOT VALID" in text and "the control failed" in text and "| navigate" in text, "the summary says why")
    print("selftest: %d checks passed" % checks)
    return 0


# ---------------------------------------------------------------------------------------------------------------------------------------------- the lab (needs the wrapper's tests and a Windows runner)

#: What this file takes from the lab of the dual-stack matrix; ``check_lab_names`` proves every one exists.
LAB_NAMES = {
    "_dualstack_lab": ("WindowsLab", "LabError", "powershell", "run", "find_devcon", "SITE4", "SITE6", "DNS4", "DNS_PORT", "NAMES", "ZONE_SUFFIX", "ADAPTER_ALIAS", "DUAL_STACK", "client", "connectivity_host_names",
                       "LOOPBACK_HARDWARE_ID", "ADAPTER_DESCRIPTION", "kill_tree"),
    "_dualstack_dns": ("ZoneServer", "build_zone"),
    "_dualstack_services": ("PRE_HOST", "page_zone_records", "connectivity_zone"),
    "_dualstack_cells": ("CellRetailSession", "side_prefs", "RETAIL_RESTORED_PREFS"),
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
    load_lab(wrapper)
    missing = ["%s.%s" % (module, attr) for module, attrs in LAB_NAMES.items() for attr in attrs if not hasattr(MODULES[module], attr)]
    missing += ["WindowsLab.%s" % m for m in WINDOWS_LAB_METHODS if not hasattr(MODULES["_dualstack_lab"].WindowsLab, m)]
    lab, services = MODULES["_dualstack_lab"], MODULES["_dualstack_services"]
    if not missing:
        if (lab.NAMES["dual"], lab.NAMES["v6only"], services.PRE_HOST) != (GESTURE_HOST["navigate"], GESTURE_HOST["aaaa-only"], GESTURE_HOST["preconnect"]):
            missing.append("the names of the gestures differ from the lab's (%s, %s, %s)" % (lab.NAMES["dual"], lab.NAMES["v6only"], services.PRE_HOST))
        zone = MODULES["_dualstack_dns"].build_zone({services.PRE_HOST: services.page_zone_records()[services.PRE_HOST], **services.connectivity_zone()})
        for host in GESTURE_HOST.values():
            if not {"A", "AAAA"} <= set(zone.get(host, {})) and host != GESTURE_HOST["aaaa-only"]:
                missing.append("the zone has no A and AAAA for %s" % host)
        if set(zone.get(GESTURE_HOST["aaaa-only"], {})) != {"AAAA"}:
            missing.append("the zone of %s is not AAAA only" % GESTURE_HOST["aaaa-only"])
    return missing


# ---------------------------------------------------------------------------------------------------------------------------------------------- the machine

PAGELOAD_MS = 30000
PRECONNECT_LIMIT_S = 20.0
STATE_LIMIT_S = 90.0
DEFAULT_BUDGET_S = 480.0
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
    """The DNS server's ``log``: every question gets the time, the label of the reading that is current and who is asking; one line of ``dns-log.jsonl`` each, written at once."""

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
                           label=self.current.get("label"), actor=self.current.get("actor"), round=self.current.get("round"), state=self.current.get("state"), gesture=self.current.get("gesture"))
            self.records.append(stamped)
            self._file.write(json.dumps(stamped, sort_keys=True) + "\n")
            self._file.flush()

    def scope(self, label: str, actor: str, round_number: int, state: str, gesture: Optional[str]) -> "_Scope":
        return _Scope(self, {"label": label, "actor": actor, "round": round_number, "state": state, "gesture": gesture})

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
    """The site, on one IPv4 address: ``/family`` (a line of text), ``/preconnect`` (a page whose only link is ``rel=preconnect`` to the other name), every connection and request recorded with the label of the reading that is current."""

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
                    site.requests.append({"t": round(time.time(), 3), "label": site.recorder.current.get("label"), "path": path, "host": self.headers.get("Host")})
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

            def get_request(self) -> Any:
                connection, peer = super().get_request()
                with site.lock:
                    site.connections.append({"t": round(time.time(), 3), "label": site.recorder.current.get("label")})
                return connection, peer

        self.server = Server((address, 0), Handler)
        self.address = address
        self.port = self.server.server_address[1]
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)
        self.thread.start()

    def connections_of(self, label: str) -> int:
        with self.lock:
            return sum(1 for c in self.connections if c["label"] == label)

    def stop(self) -> None:
        self.server.shutdown()
        self.server.server_close()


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

def gesture_navigate(ctx: "Run", driver: Any, label: str, host: str, path: str) -> str:
    url = "http://%s:%d%s" % (host, ctx.site.port, path)
    try:
        driver.goto(url)
        return "loaded"
    except (RuntimeError, OSError) as failure:      # Marionette answers a navigation that ended on an error page with an error that names it
        return "error page: %s" % str(failure)[:200]


def gesture_preconnect(ctx: "Run", driver: Any, label: str, host: str) -> str:
    """The page comes from the IPv4 literal of the site (no question of its own); its link names ``host``. The reading ends when the browser has asked for ``host`` (A) AND the site has accepted a second connection (the preconnect), with a limit."""
    page = gesture_navigate(ctx, driver, label, ctx.site.address, "/preconnect")
    seen_name = lambda: any(r.get("label") == label and r.get("actor") == FIREFOX and r.get("type") == "A" and host_of(str(r.get("name"))) == host for r in ctx.recorder.snapshot())
    done = MODULES["_waits"].wait_until(lambda: seen_name() and ctx.site.connections_of(label) >= 2, PRECONNECT_LIMIT_S, lambda: time.sleep(0.2))
    return "%s; %s" % (page, "the browser asked for %s and the site saw its connection" % host if done else "limit %.0f s: name asked=%s, connections of the site=%d" % (PRECONNECT_LIMIT_S, seen_name(), ctx.site.connections_of(label)))


GESTURE_RUN = {"navigate": lambda ctx, d, label, host: gesture_navigate(ctx, d, label, host, "/family"),
               "aaaa-only": lambda ctx, d, label, host: gesture_navigate(ctx, d, label, host, "/family"),
               "preconnect": gesture_preconnect}


class Run:
    def __init__(self, wrapper: Path, out: Path, budget: float) -> None:
        self.wrapper, self.out, self.budget = wrapper, out, budget
        self.started = time.monotonic()
        self.recorder = Recorder(out / "dns-log.jsonl")
        self.machine: Optional[Machine] = None
        self.dns: Any = None
        self.site: Optional[Site] = None
        self.readings: List[Dict[str, Any]] = []
        self.proofs: List[Dict[str, Any]] = []
        self.info: Dict[str, Any] = {}

    def prefs(self) -> Dict[str, Any]:
        cells = MODULES["_dualstack_cells"]
        return cells.side_prefs("retail", {"prefs": {"network.trr.mode": 5}, "webrtc": None})

    def reading(self, round_number: int, state: str, gesture: str) -> Dict[str, Any]:
        label = reading_label(round_number, state, gesture)
        reading: Dict[str, Any] = {"round": round_number, "state": state, "gesture": gesture, "label": label, "host": GESTURE_HOST[gesture], "ran": False, "outcome": None, "error": None}
        if time.monotonic() - self.started > self.budget:
            reading["error"] = "the time budget of %.0f s was spent before this reading" % self.budget
            return reading
        flush_dns()
        for variable, value in (("MOZ_LOG", "timestamp,sync,nsHostResolver:5"), ("MOZ_LOG_FILE", str(self.out / ("moz-%s.log" % label)))):
            os.environ[variable] = value
        began = time.monotonic()
        try:
            with self.recorder.scope(label, FIREFOX, round_number, state, gesture):
                with MODULES["_dualstack_cells"].CellRetailSession(self.info["executable"], self.prefs(), {}) as session:
                    driver = MODULES["_retail_reference"].RetailDriver(session)
                    session.call("content", "WebDriver:SetTimeouts", {"pageLoad": PAGELOAD_MS})
                    reading["outcome"] = GESTURE_RUN[gesture](self, driver, label, GESTURE_HOST[gesture])
                    reading["ran"] = True
        except Exception as failure:      # noqa: BLE001  a browser that did not start or a session that broke: this reading is not measured, and says why
            reading["error"] = "%s: %s" % (type(failure).__name__, str(failure)[:300])
        reading["seconds"] = round(time.monotonic() - began, 1)
        for variable in ("MOZ_LOG", "MOZ_LOG_FILE"):
            os.environ.pop(variable, None)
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
        cell = verdict["cells"].get("%d/%s/%s" % (reading["round"], reading["state"], reading["gesture"]), {})
        queries = [{k: r.get(k) for k in ("name", "type", "t", "iso", "transport", "family")} for r in records if r.get("label") == reading["label"] and r.get("actor") == FIREFOX]
        readings.append(dict(reading, status=cell.get("status"), why=cell.get("why"), types=cell.get("types"), queries=queries))
    other: Dict[str, int] = {}
    for r in records:
        if r.get("actor") == FIREFOX and host_of(str(r.get("name"))) not in GESTURE_HOST.values():
            key = "%s %s" % (host_of(str(r.get("name"))), r.get("type"))
            other[key] = other.get(key, 0) + 1
    result = {"verdict": {k: verdict[k] for k in ("exit", "valid", "invalid", "unmeasured")}, "table": verdict["table"], "environment": run.info.get("facts"), "firefox": run.info.get("firefox"),
              "prefs": run.prefs() if "_dualstack_cells" in MODULES else None, "readings": readings, "state_proofs": run.proofs, "site_requests": run.site.requests if run.site else [],
              "site_connections": run.site.connections if run.site else [], "unattributed_questions": sum(1 for r in records if not r.get("label")), "other_names_of_the_browser": other, **extra}
    (run.out / "result.json").write_text(json.dumps(result, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    summary = render_summary(verdict, run.proofs, {"windows": run.info.get("facts") or {}, "firefox": run.info.get("firefox")}, other)
    (run.out / "summary.md").write_text(summary, encoding="utf-8")
    print(summary, flush=True)
    target = os.environ.get("GITHUB_STEP_SUMMARY")
    if target:
        with open(target, "a", encoding="utf-8") as handle:
            handle.write(summary + "\n")


def run_measurement(wrapper: Path, out: Path, budget: float) -> int:
    out.mkdir(parents=True, exist_ok=True)
    missing = check_lab_names(wrapper)
    if missing:
        print("the lab of the wrapper is not what this file expects: %s" % "; ".join(missing), file=sys.stderr)
        return EXIT_UNMEASURED
    lab, dns, services = MODULES["_dualstack_lab"], MODULES["_dualstack_dns"], MODULES["_dualstack_services"]
    run = Run(wrapper, out, budget)
    fatal: Optional[str] = None
    plan = [(r, s, g) for r in range(1, ROUNDS + 1) for s in state_order(r) for g in GESTURES]
    run.readings = [{"round": r, "state": s, "gesture": g, "label": reading_label(r, s, g), "host": GESTURE_HOST[g], "ran": False, "outcome": None, "error": "not started"} for r, s, g in plan]
    taken_out = environment_for_browser()
    try:
        executable = MODULES["_retail_reference"].retail_executable()
        run.info["executable"], run.info["firefox"] = executable, firefox_facts(executable)
        machine = run.machine = Machine(wrapper, out)
        run.info["facts"] = machine.system_facts()
        run.info["facts"]["proxy_environment_variables_removed"] = taken_out
        before = machine.save_bindings()
        run.info["facts"]["bindings_before"] = before
        machine.build()
        zone = dns.build_zone({services.PRE_HOST: services.page_zone_records()[services.PRE_HOST], **services.connectivity_zone()})
        run.dns = dns.ZoneServer([lab.DNS4], lab.DNS_PORT, zone, run.recorder, "retail-ipv4-only")
        run.dns.start()
        run.site = Site(run.recorder, lab.SITE4, services.PRE_HOST)
        index = 0
        unreachable: Dict[str, str] = {}
        for round_number in range(1, ROUNDS + 1):
            for state in state_order(round_number):
                if state in unreachable:
                    for gesture in GESTURES:
                        run.readings[index]["error"] = "the state %s was not reached in an earlier round: %s" % (state, unreachable[state])
                        index += 1
                    continue
                proof = machine.go(state)
                with run.recorder.scope("proof-r%d-%s" % (round_number, state), PYTHON, round_number, state, None):
                    proof["python"] = machine.python_getaddrinfo(run.site.port)
                proof.update(round=round_number, state=state, when="after-change", online=online())
                run.proofs.append(proof)
                print("round %d %s: %s" % (round_number, state, describe_proof(proof)), flush=True)
                wrong = check_proof(state, proof)
                if wrong:
                    unreachable[state] = "; ".join(wrong + list(proof.get("notes") or []))
                    for gesture in GESTURES:
                        run.readings[index]["error"] = "the state %s was not reached (no reading was made): %s" % (state, unreachable[state])
                        index += 1
                    continue
                for gesture in GESTURES:
                    reading = run.reading(round_number, state, gesture)
                    run.readings[index] = reading
                    index += 1
                    print("  %s: %s %s" % (reading["label"], reading.get("outcome") or reading.get("error"), "+".join(types_of(run.recorder.snapshot(), reading["label"], reading["host"])) or "no question about the name"), flush=True)
                again = machine.read_proof()
                again.update(round=round_number, state=state, when="after-the-readings")
                run.proofs.append(again)
    except Exception as failure:      # noqa: BLE001  whatever breaks, the record and the cleanup still run
        fatal = "%s: %s" % (type(failure).__name__, failure)
        print("the run stopped: %s" % fatal, file=sys.stderr, flush=True)
    finally:
        restore(run, out)
    servers = {"dns": [lab.DNS4] if run.dns is not None else [], "site": run.site.address if run.site else None}
    verdict = judge(run.readings, run.recorder.snapshot(), run.proofs, servers, run.machine.notes if run.machine else [])
    if fatal:
        verdict["unmeasured"].insert(0, "the run stopped: %s" % fatal)
        if verdict["exit"] == EXIT_VALID:
            verdict["exit"], verdict["valid"] = EXIT_UNMEASURED, False
    write_result(run, verdict, {"fatal": fatal})
    run.recorder.close()
    return verdict["exit"]


def restore(run: Run, out: Path) -> None:
    """The servers stopped, the bindings as they were, the rule and the adapter removed."""
    for name, server in (("DNS", run.dns), ("site", run.site)):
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
    return run_measurement(args.wrapper, args.out, args.budget_seconds)


if __name__ == "__main__":
    raise SystemExit(main())
