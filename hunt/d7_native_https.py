"""Does RETAIL Firefox 159 ask the HTTPS record (type 65) of a site on Windows, and what do the page and the site's server see of it?

usage:
  d7_native_https.py run        --wrapper DIR --out DIR [--budget-seconds N] [--expected-build N]
  d7_native_https.py cleanup    --wrapper DIR --out DIR
  d7_native_https.py build-info --out FILE [--expected-build N]
  d7_native_https.py selftest   [--wrapper DIR]
exit of ``run``: 0 the measurement is valid; 1 it is NOT valid (the DNS log is empty, the DoH of a mode-3 arm never received a question about a name of the arm, the build is not the image's);
2 it could not be made (a reading is missing or could not be read, a control failed to run).

THE QUESTION. Retail Firefox 159.0 on two images, ``windows-2022`` (build 20348) and ``windows-2025`` (build 26100): with ``network.trr.mode`` 0 (no ``network.trr.*`` pref at all, the retail default; the system's resolver)
and, as the comparison arm, with mode 3 and the DoH of the lab, does the browser ask the HTTPS record of the name it navigates to, and what does it do with the answer? The native question is
``DnsQuery_A(name, 65, DNS_QUERY_STANDARD, ...)`` (netwerk/dns/PlatformDNSWin.cpp:47-49); the browser makes it only when ``sNativeHTTPSSupported`` is true, which on Windows is ``IsWin11OrLater()`` (netwerk/dns/nsHostResolver.cpp,
``nsHostResolver::Init``; ``network.dns.native_https_query_win10`` lets Windows 10 and Server 2022 through; the pref is read in ``IsNativeHTTPSEnabled``), and not in automation unless ``network.dns.native_https_query_in_automation``
is set (PlatformDNSWin.cpp:40-43). The two images are on either side of that line (Server 2022 is the Windows 10 code base, build 20348; 2025 is Windows 11 24H2, build 26100): the table says which side each is on, it does not assume it.

THE ARMS. ``network.trr.mode`` in {0, 3} x Happy Eyeballs in {off: ``network.http.happy_eyeballs_enabled`` false, on: true}; the prefs of the lab's retail side (``side_prefs``: the HTTP/3 pref of the lab's third-party root, the
connectivity service and the captive-portal service on, ``RETAIL_RESTORED_PREFS``) in every arm. Mode 0 has no ``network.trr.*`` pref; its proof is the mode really in use: the ``TRR Mode changed`` lines of MOZ_LOG and, when
Marionette has the chrome context, ``Services.dns.currentTrrMode``. A reading whose mode is not the arm's is ``n/m``. Mode 3 has ``network.trr.mode`` 3, ``network.trr.uri`` (the lab's DoH, a certificate of the lab's CA for
``doh.gateway.test``) and ``network.trr.bootstrapAddr`` (the IPv4 address of the DoH), as the lab's retail DoH tests do.

THE GESTURES. A navigation to ``https://<name>/family`` for a name of its own in each reading (``r<round>-m<mode>-he<0|1>.<gesture>.test``, all in the zone from the start; one reading never reuses a name). The machine is IPv4 only
(the lab's adapter has IPv4 addresses; no state is changed). The site is the lab's ``SiteServer`` on port 443, TCP (h2) and UDP (h3, QUIC), a certificate of the lab's CA for every name of the run and for ``public.ech.test``.
  h3rr       zone: A = the site, HTTPS = ``1 . alpn=h3,h2 ipv4hint=<the site>``. The first visit can be HTTP/3 only through the record.
  h3rr-slow  as h3rr, but the lab's DNS and the lab's DoH answer the type-65 question of that name after 500 ms (A and AAAA at once): the browser may start without the record.
  ech        zone: A = the site, HTTPS = ``1 . alpn=h2 ech=<ECHConfigList>`` (version 0xfe0d, config_id 0x42, KEM X25519, a fixed 32-byte public key, HKDF-SHA256 / AES-128-GCM, maximum_name_length 0, public_name
             ``public.ech.test``). The site reads the ClientHello with MSG_PEEK BEFORE the handshake and records the outer SNI, whether the extension 0xfe0d is there, its type (outer / inner), its config_id and whether that is the one of the
             record (``record``) or not (``GREASE``); then the handshake goes on with a certificate valid for the name and for ``public.ech.test``. The site cannot decrypt an ECH: the browser may retry without it, and every ClientHello of
             the reading is in the record.
THE SITE SENDS NO Alt-Svc. ``SiteServer._answer`` (tests/_dualstack_services.py) puts ``Alt-Svc: h3=":<port>"`` on the answers of ``/family`` and ``/preconnect``; the hunt's subclass takes that header out of every answer, so the protocol of
the FIRST visit can come only from the record. ``selftest`` proves both (the header is in the lab's answer, and not in the hunt's).

WHAT IS READ in a reading. The types the browser asked for the name (A, AAAA, HTTPS) with their time after the start of the navigation and the road (the lab's DNS, ``dns``, or the DoH, ``doh``); from the site: the transport (tcp/quic),
ALPN, port and time of the first handshake and the transport of the first request; from the page (Marionette, Navigation Timing): ``nextHopProtocol`` and ``domainLookupStart/End``, ``connectStart/End``, ``secureConnectionStart``,
``requestStart``, ``responseStart`` relative to ``fetchStart``; the outcome (the page, or the code of the error page) and the total time; for ``ech`` the ClientHellos. From MOZ_LOG
(``timestamp,sync,nsHttp:5,nsHostResolver:5,TRR:5,nsSocketTransport:5,GetAddrInfo:5``, every process's file): for the transaction of the navigation, the ``caps`` of ``nsHttpTransaction::Init`` and whether the bit
``NS_HTTP_FORCE_WAIT_HTTP_RR`` (1 << 22, netwerk/protocol/http/nsHttp.h:156) and ``NS_HTTP_USE_HAPPY_EYEBALLS`` (1 << 30) are on, ``nsHttpTransaction::OnHTTPSRRAvailable ... mActivated=``, and the ``NameLookup: <name>
effectiveTRRmode`` line of the type-65 lookup of the name (the lookup is attributed by the ``Resolving host [<name>] ... type 65`` line before it, on the same thread). The transaction of the navigation is the one whose lines
(``trans=<pointer>`` of the connection manager) name the host; it is looked for in every process's file, because the transactions live in the socket process.
CONTROLS, once per job before the readings. C1: ``DnsQuery_A(<own name>, 65, DNS_QUERY_STANDARD, NULL, &result, NULL)`` of dnsapi.dll through ctypes (the call Firefox makes), then the same with type 1: status, the number of records
and their ``wType``, and whether the lab's DNS saw the question (actor python). A type-65 question that does not arrive is written as a fact of the image, not as an error. C2: from the first reading of each arm, the global facts of
MOZ_LOG (``Native HTTPS records supported=``, ``TRR Mode changed``, the connectivity check of ``cloudflare-dns.com`` type 65, ``DnsQuery_A failed with error``) and, when the chrome context exists, the default-branch value and
``prefHasUserValue`` of the prefs that decide it. Marionette writes its recommended prefs on the default branch: the default column is what the process had, not Mozilla's file.

Before every reading ``ipconfig /flushdns`` and a new profile; the browser starts, waits (with a limit) until the lab has seen the question of the connectivity service about ``example.org`` (a user's browser has done its checks
long before the first page), then navigates. 3 rounds; in each the four arms in a rotated order and, in each arm, the three gestures in a rotated order: 4 x 3 x 3 = 36 readings per job.

The first half of this file is pure (it reads logs and writes the table and the verdict); ``selftest`` proves it on invented logs, proves the ECH record end to end through the lab's DNS answer, and (with ``--wrapper``) proves every
name taken from the lab and the absence of Alt-Svc.
"""
from __future__ import annotations

import argparse
import base64
import gzip
import ipaddress
import json
import os
import re
import socket
import statistics
import struct
import sys
import tempfile
import threading
import time
import urllib.parse
from pathlib import Path
from typing import Any, Callable, Dict, List, Optional, Sequence, Tuple

# ---------------------------------------------------------------------------------------------------------------------------------------------- what is measured

GESTURES = ("h3rr", "h3rr-slow", "ech")
GESTURE_TEXT = {"h3rr": "navigation, HTTPS record with alpn=h3,h2", "h3rr-slow": "same, the type-65 answer after 500 ms", "ech": "navigation, HTTPS record with alpn=h2 and ech"}
MODES = (0, 3)
HES = (0, 1)
#: The four arms: ``(network.trr.mode, happy eyeballs)``.
ARMS = tuple((mode, he) for mode in MODES for he in HES)
ROUNDS = 3
SLOW_DELAY_S = 0.5
NOT_MEASURED = "n/m"
NONE_ASKED = "none"
LOADED = "loaded"
EXIT_VALID, EXIT_INVALID, EXIT_UNMEASURED = 0, 1, 2
#: The actors of a question: the browser of a reading, or Python (the controls).
FIREFOX, PYTHON = "firefox", "python"
#: The two roads of a question: the DoH (``transport`` ``doh``) and the lab's DNS (``udp`` or ``tcp``: the system's resolver, through the policy rule).
DOH, SYSTEM = "doh", "system"
ROAD_TEXT = {DOH: "doh", SYSTEM: "dns"}
TYPE_ORDER = {"A": 0, "AAAA": 1, "HTTPS": 2}
HTTPS_TYPE = 65
MOZ_LOG_MODULES = "timestamp,sync,nsHttp:5,nsHostResolver:5,TRR:5,nsSocketTransport:5,GetAddrInfo:5"
#: The bits of ``caps`` (netwerk/protocol/http/nsHttp.h:156 and :182).
CAP_FORCE_WAIT_HTTP_RR = 1 << 22
CAP_USE_HAPPY_EYEBALLS = 1 << 30
SITE_PORT = 443
PUBLIC_NAME = "public.ech.test"
CONNECTIVITY_CHECK_NAME = "cloudflare-dns.com"
IMAGE_BUILDS = {"windows-2022": 20348, "windows-2025": 26100}
#: The prefs C2 reads in the browser (default branch, user value).
C2_PREFS = ("network.dns.native_https_query", "network.dns.native_https_query_win10", "network.dns.native_https_query_in_automation", "network.http.happy_eyeballs_enabled", "network.trr.mode",
            "network.dns.use_https_rr_as_altsvc", "network.dns.echconfig.enabled", "network.dns.http3_echconfig.enabled", "network.connectivity-service.enabled", "network.dns.force_use_https_rr",
            "security.tls.ech.grease_probability")

# the HPKE ECHConfig of the ``ech`` gesture (draft-ietf-tls-esni / RFC 9460 section 9): every value written here, none generated
ECH_VERSION = 0xFE0D
ECH_CONFIG_ID = 0x42
ECH_KEM_X25519 = 0x0020
ECH_KDF_HKDF_SHA256 = 0x0001
ECH_AEAD_AES_128_GCM = 0x0001
ECH_PUBLIC_KEY = bytes.fromhex("8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a")
ECH_MAXIMUM_NAME_LENGTH = 0
#: The SvcParamKeys the hunt's encoder writes: the lab's (alpn, no-default-alpn, port, ipv4hint, ipv6hint) and ``ech`` (key 5).
SVC_PARAM_KEYS = {1: "alpn", 2: "no-default-alpn", 3: "port", 4: "ipv4hint", 5: "ech", 6: "ipv6hint"}
TLS_EXTENSION_SNI = 0
TLS_EXTENSION_ECH = ECH_VERSION


def arm_order(round_number: int) -> Tuple[Tuple[int, int], ...]:
    """The arms of round ``round_number`` (1-based), rotated by one each round."""
    k = (round_number - 1) % len(ARMS)
    return ARMS[k:] + ARMS[:k]


def gesture_order(round_number: int) -> Tuple[str, ...]:
    """The gestures of an arm in round ``round_number``, rotated by one each round."""
    k = (round_number - 1) % len(GESTURES)
    return GESTURES[k:] + GESTURES[:k]


def plan() -> List[Tuple[int, int, int, str]]:
    """Every reading, in the order they are made: ``(round, mode, happy eyeballs, gesture)``."""
    return [(r, mode, he, g) for r in range(1, ROUNDS + 1) for (mode, he) in arm_order(r) for g in gesture_order(r)]


def reading_label(round_number: int, mode: int, he: int, gesture: str) -> str:
    return "r%d-m%d-he%d-%s" % (round_number, mode, he, gesture)


def reading_host(round_number: int, mode: int, he: int, gesture: str) -> str:
    """The name of a reading, in the zone from the start: unique to the reading."""
    return "r%d-m%d-he%d.%s.test" % (round_number, mode, he, gesture)


def arm_text(mode: int, he: int) -> str:
    return "mode %d%s, HE %s" % (mode, " (no network.trr.*)" if mode == 0 else " (lab DoH)", "on" if he else "off")


def host_of(name: str) -> str:
    """The host a question is about: lower case, no final dot, the leading ``_port._https.`` labels of the HTTPS question of a name on a port that is not the default taken off."""
    labels = [part for part in str(name).lower().rstrip(".").split(".") if part != ""]
    while labels and labels[0].startswith("_"):
        labels.pop(0)
    return ".".join(labels)


def sort_types(types: Sequence[str]) -> List[str]:
    return sorted(set(types), key=lambda t: (TYPE_ORDER.get(t, 99), t))


def channel_of(record: Dict[str, Any]) -> str:
    return DOH if record.get("transport") == "doh" else SYSTEM


def https_record_text(gesture: str, site: str) -> str:
    """The HTTPS record of the zone for ``gesture`` (the presentation form ``encode_https_with_ech`` reads)."""
    if gesture in ("h3rr", "h3rr-slow"):
        return "1 . alpn=h3,h2 ipv4hint=%s" % site
    if gesture == "ech":
        return "1 . alpn=h2 ech=%s" % base64.b64encode(build_ech_config_list()).decode("ascii")
    raise ValueError("unknown gesture %r" % gesture)


# ---------------------------------------------------------------------------------------------------------------------------------------------- the ECH record and the ClientHello

def build_ech_config_list() -> bytes:
    """The ECHConfigList of the ``ech`` gesture: one ECHConfig, version 0xfe0d, ``config_id`` 0x42, KEM X25519 with ``ECH_PUBLIC_KEY``, the suite HKDF-SHA256 / AES-128-GCM, ``maximum_name_length`` 0, ``public_name``
    ``PUBLIC_NAME``, no extensions (all lengths are the prefixes of draft-ietf-tls-esni section 4)."""
    suites = struct.pack(">HH", ECH_KDF_HKDF_SHA256, ECH_AEAD_AES_128_GCM)
    name = PUBLIC_NAME.encode("ascii")
    contents = (struct.pack(">BH", ECH_CONFIG_ID, ECH_KEM_X25519) + struct.pack(">H", len(ECH_PUBLIC_KEY)) + ECH_PUBLIC_KEY + struct.pack(">H", len(suites)) + suites
                + struct.pack(">B", ECH_MAXIMUM_NAME_LENGTH) + struct.pack(">B", len(name)) + name + struct.pack(">H", 0))
    config = struct.pack(">HH", ECH_VERSION, len(contents)) + contents
    return struct.pack(">H", len(config)) + config


def parse_ech_config_list(data: bytes) -> Dict[str, Any]:
    """The fields of the first ECHConfig of an ECHConfigList (raises ``ValueError`` on anything else)."""
    try:
        (total,) = struct.unpack(">H", data[:2])
        if total != len(data) - 2:
            raise ValueError("the list says %d bytes, it has %d" % (total, len(data) - 2))
        version, length = struct.unpack(">HH", data[2:6])
        body = data[6:6 + length]
        if len(body) != length or length != total - 4:
            raise ValueError("the config says %d bytes" % length)
        config_id, kem = struct.unpack(">BH", body[:3])
        (key_length,) = struct.unpack(">H", body[3:5])
        key = body[5:5 + key_length]
        at = 5 + key_length
        (suites_length,) = struct.unpack(">H", body[at:at + 2])
        suites = [struct.unpack(">HH", body[at + 2 + i:at + 6 + i]) for i in range(0, suites_length, 4)]
        at += 2 + suites_length
        maximum, name_length = struct.unpack(">BB", body[at:at + 2])
        name = body[at + 2:at + 2 + name_length].decode("ascii")
        at += 2 + name_length
        (extensions,) = struct.unpack(">H", body[at:at + 2])
        if at + 2 != len(body):
            raise ValueError("bytes are left after the extensions")
    except (struct.error, UnicodeDecodeError) as failure:
        raise ValueError("not an ECHConfigList: %s" % failure) from failure
    return {"version": version, "config_id": config_id, "kem": kem, "public_key": key, "suites": suites, "maximum_name_length": maximum, "public_name": name, "extensions_length": extensions}


def encode_https_with_ech(text: str) -> bytes:
    """The RDATA of an HTTPS record (RFC 9460) from ``PRIORITY TARGET [key=value ...]``, as ``_dualstack_dns.encode_https`` writes it (same words, same order of the keys: increasing) plus ``ech=<base64 of an ECHConfigList>``
    (SvcParamKey 5). The lab's encoder has no such key; the hunt replaces the lab's function with this one in its own process (``install_ech_encoder``), the wrapper is not changed."""
    words = text.split()
    if len(words) < 2 or not words[0].isdigit():
        raise ValueError("an HTTPS record is 'PRIORITY TARGET [key=value ...]', got %r" % text)
    params: Dict[int, bytes] = {}
    for word in words[2:]:
        key, _, value = word.partition("=")
        numbers = [n for n, name in SVC_PARAM_KEYS.items() if name == key]
        if not numbers:
            raise ValueError("HTTPS record %r: %r is not one of %s" % (text, key, ", ".join(sorted(SVC_PARAM_KEYS.values()))))
        number = numbers[0]
        if number in params:
            raise ValueError("HTTPS record %r: %s is given twice" % (text, key))
        if key == "alpn":
            params[number] = b"".join(bytes([len(i)]) + i.encode("ascii") for i in value.split(","))
        elif key == "no-default-alpn":
            params[number] = b""
        elif key == "port":
            params[number] = struct.pack(">H", int(value))
        elif key == "ech":
            params[number] = base64.b64decode(value, validate=True)
        else:
            family = socket.AF_INET if key == "ipv4hint" else socket.AF_INET6
            params[number] = b"".join(socket.inet_pton(family, a) for a in value.split(","))
    target = b"".join(bytes([len(label)]) + label.encode("ascii") for label in words[1].rstrip(".").split(".") if label) + b"\x00"
    out = struct.pack(">H", int(words[0])) + target
    for number in sorted(params):
        out += struct.pack(">HH", number, len(params[number])) + params[number]
    return out


def needed_length(data: bytes) -> Optional[int]:
    """The length of the whole TLS record that starts ``data`` (its header says), None while the header is not complete or when it is not a handshake record."""
    if len(data) < 5 or data[0] != 0x16:
        return None
    return 5 + struct.unpack(">H", data[3:5])[0]


def parse_client_hello(data: bytes) -> Optional[Dict[str, Any]]:
    """What the ClientHello at the start of ``data`` says: ``{complete, sni, extensions, ech}``; ``ech`` is None when the extension 0xfe0d is not there, else ``{type: outer|inner, config_id, kdf, aead, enc_length,
    payload_length}``. None when ``data`` does not start a ClientHello (not a handshake record, or another handshake type)."""
    need = needed_length(data)
    if need is None or len(data) < 9 or data[5] != 0x01:
        return None
    complete = len(data) >= need
    out: Dict[str, Any] = {"complete": complete, "sni": None, "extensions": [], "ech": None}
    try:
        at = 5 + 4 + 2 + 32                      # record header, handshake header, legacy_version, random
        at += 1 + data[at]                       # session id
        at += 2 + struct.unpack(">H", data[at:at + 2])[0]      # cipher suites
        at += 1 + data[at]                       # compression methods
        end = min(need, len(data))
        (extensions_length,) = struct.unpack(">H", data[at:at + 2])
        at += 2
        stop = min(at + extensions_length, end)
        while at + 4 <= stop:
            kind, length = struct.unpack(">HH", data[at:at + 4])
            body = data[at + 4:at + 4 + length]
            at += 4 + length
            out["extensions"].append(kind)
            if kind == TLS_EXTENSION_SNI and len(body) >= 5:
                (name_length,) = struct.unpack(">H", body[3:5])
                out["sni"] = body[5:5 + name_length].decode("ascii", "replace").lower()
            elif kind == TLS_EXTENSION_ECH and body:
                if body[0] == 1:
                    out["ech"] = {"type": "inner", "config_id": None, "kdf": None, "aead": None, "enc_length": None, "payload_length": None}
                elif body[0] == 0 and len(body) >= 8:
                    kdf, aead, config_id, enc_length = struct.unpack(">HHBH", body[1:8])
                    rest = body[8 + enc_length:]
                    payload_length = struct.unpack(">H", rest[:2])[0] if len(rest) >= 2 else None
                    out["ech"] = {"type": "outer", "config_id": config_id, "kdf": kdf, "aead": aead, "enc_length": enc_length, "payload_length": payload_length}
                else:
                    out["ech"] = {"type": "unreadable", "config_id": None, "kdf": None, "aead": None, "enc_length": None, "payload_length": None}
    except (IndexError, struct.error):
        out["complete"] = False
    return out


def ech_class(hello: Optional[Dict[str, Any]]) -> str:
    """``record`` (the extension is there and its config_id is the record's), ``GREASE`` (there, any other config_id), ``inner`` (an inner hello), ``absent`` (no extension), ``unreadable`` (not a ClientHello)."""
    if hello is None:
        return "unreadable"
    ech = hello.get("ech")
    if ech is None:
        return "absent"
    if ech.get("type") == "inner":
        return "inner"
    return "record" if ech.get("config_id") == ECH_CONFIG_ID else "GREASE"


# ---------------------------------------------------------------------------------------------------------------------------------------------- the log of the browser

RE_LOG_LINE = re.compile(r"\[(?P<thread>[^\]]*)\]: (?P<level>[A-Z])/(?P<module>[A-Za-z0-9_]+)\s+(?P<msg>.*)$")
RE_RESOLVING = re.compile(r"Resolving host \[([^\]]+)\]<[^>]*>.*? type (\d+)\.")
RE_NAMELOOKUP = re.compile(r"NameLookup: (\S+) effectiveTRRmode: (\d+) flags: ([0-9A-Fa-f]+)")
RE_TRR_MODE = re.compile(r"TRR Mode changed from (\d+) to (\d+)")
RE_NATIVE = re.compile(r"Native HTTPS records supported=(\d+)")
RE_DNSQUERY_FAILED = re.compile(r"DnsQuery_A failed with error: (-?\d+)")
RE_TX_INIT = re.compile(r"nsHttpTransaction::Init \[this=(\S+) caps=([0-9A-Fa-f]+)\]")
RE_RR_AVAILABLE = re.compile(r"nsHttpTransaction::OnHTTPSRRAvailable \[this=(\S+)\] mActivated=(\d+)")
RE_TRANS_POINTER = re.compile(r"\btrans=([0-9A-Fa-fx]+)")


def parse_moz_log(text: str, host: str) -> Dict[str, Any]:
    """The facts of ONE process's MOZ_LOG file about the name ``host`` and the global ones: ``native_supported`` (``Native HTTPS records supported=``), ``trr_mode_changes`` (``{from, to}``), ``dnsquery_failed`` (the error
    numbers), ``resolving`` (``Resolving host [<name>] ... type N`` of ``host`` and of the connectivity check, with the thread), ``lookups`` (``NameLookup: <name> effectiveTRRmode: M flags: F``, each with the ``type`` of the
    ``Resolving host`` line that came before it on the same thread for the same name, None when there is none), ``lookup65`` (the first lookup of ``host`` of type 65), ``connectivity`` (the first lookup of type 65 of the
    connectivity check name and the first lines that name it), and ``transaction``: the first ``nsHttpTransaction::Init`` whose pointer is named (``trans=<pointer>``) by a line that also names ``host`` (the connection manager's
    lines carry the connection info with the host), with ``caps``, the two bits, the ``mActivated`` of its ``OnHTTPSRRAvailable`` lines and the number of transactions of the host."""
    host = host.lower()
    interesting = {host, CONNECTIVITY_CHECK_NAME}
    out: Dict[str, Any] = {"lines": 0, "native_supported": [], "trr_mode_changes": [], "dnsquery_failed": [], "resolving": [], "lookups": [], "lookup65": None,
                           "connectivity": {"lookup65": None, "lines": []}, "transaction": None}
    last_type: Dict[Tuple[str, str], int] = {}
    inits: List[Tuple[str, int]] = []
    named: Dict[str, bool] = {}
    available: Dict[str, List[int]] = {}
    for raw in text.splitlines():
        out["lines"] += 1
        found = RE_LOG_LINE.search(raw)
        thread, msg = (found.group("thread"), found.group("msg")) if found else ("", raw)
        low = msg.lower()
        if "native https records supported=" in low:
            match = RE_NATIVE.search(msg)
            if match:
                out["native_supported"].append(int(match.group(1)))
            continue
        match = RE_TRR_MODE.search(msg)
        if match:
            out["trr_mode_changes"].append({"from": int(match.group(1)), "to": int(match.group(2))})
            continue
        match = RE_DNSQUERY_FAILED.search(msg)
        if match:
            out["dnsquery_failed"].append(int(match.group(1)))
            continue
        match = RE_RESOLVING.search(msg)
        if match:
            name, kind = match.group(1).lower(), int(match.group(2))
            last_type[(thread, name)] = kind
            if name in interesting:
                out["resolving"].append({"host": name, "type": kind, "thread": thread})
            continue
        match = RE_NAMELOOKUP.search(msg)
        if match:
            name = match.group(1).lower()
            lookup = {"host": name, "mode": int(match.group(2)), "flags": match.group(3).upper(), "type": last_type.get((thread, name)), "thread": thread}
            if name in interesting:
                out["lookups"].append(lookup)
                if lookup["type"] == HTTPS_TYPE:
                    if name == host and out["lookup65"] is None:
                        out["lookup65"] = lookup
                    if name == CONNECTIVITY_CHECK_NAME and out["connectivity"]["lookup65"] is None:
                        out["connectivity"]["lookup65"] = lookup
            continue
        match = RE_TX_INIT.search(msg)
        if match:
            inits.append((match.group(1), int(match.group(2), 16)))
            continue
        match = RE_RR_AVAILABLE.search(msg)
        if match:
            available.setdefault(match.group(1), []).append(int(match.group(2)))
            continue
        if CONNECTIVITY_CHECK_NAME in low and len(out["connectivity"]["lines"]) < 12:
            out["connectivity"]["lines"].append(msg.strip()[:240])
        if host in low:
            pointer = RE_TRANS_POINTER.search(msg)
            if pointer:
                named[pointer.group(1)] = True
    mine = [(pointer, caps) for pointer, caps in inits if named.get(pointer)]
    if mine:
        pointer, caps = mine[0]
        out["transaction"] = {"pointer": pointer, "caps": caps, "caps_hex": "%x" % caps, "force_wait_http_rr": bool(caps & CAP_FORCE_WAIT_HTTP_RR), "happy_eyeballs": bool(caps & CAP_USE_HAPPY_EYEBALLS),
                              "https_rr_available": available.get(pointer, []), "transactions_for_host": len(mine)}
    return out


def parse_moz_files(files: Dict[str, str], host: str) -> Dict[str, Any]:
    """The facts of every process's file together: the lists joined (each item tagged with its file where that matters), the transaction, the type-65 lookups and the connectivity check from the first file that has them
    (files in sorted order, the one without ``child`` in its name first). ``files``: file name -> text."""
    names = sorted(files, key=lambda n: ("child" in n, n))
    per_file = {name: parse_moz_log(files[name], host) for name in names}
    out: Dict[str, Any] = {"files": {name: facts["lines"] for name, facts in per_file.items()}, "native_supported": [], "trr_mode_changes": [], "dnsquery_failed": [], "lookups": [], "resolving": [],
                           "lookup65": None, "connectivity": {"lookup65": None, "lines": []}, "transaction": None, "transaction_file": None}
    for name in names:
        facts = per_file[name]
        out["native_supported"] += facts["native_supported"]
        out["trr_mode_changes"] += facts["trr_mode_changes"]
        out["dnsquery_failed"] += facts["dnsquery_failed"]
        out["lookups"] += facts["lookups"]
        out["resolving"] += facts["resolving"]
        out["connectivity"]["lines"] += facts["connectivity"]["lines"]
        if out["lookup65"] is None:
            out["lookup65"] = facts["lookup65"]
        if out["connectivity"]["lookup65"] is None:
            out["connectivity"]["lookup65"] = facts["connectivity"]["lookup65"]
        if out["transaction"] is None and facts["transaction"] is not None:
            out["transaction"], out["transaction_file"] = facts["transaction"], name
    out["connectivity"]["lines"] = out["connectivity"]["lines"][:12]
    return out


def prove_mode(changes: Sequence[Dict[str, Any]], chrome: Optional[Dict[str, Any]], log_present: bool) -> Dict[str, Any]:
    """The mode the resolver really had in a reading: ``currentTrrMode`` from chrome when there is one, else the last ``TRR Mode changed ... to N`` of the log, else (a log with no such line) 0, the mode the service starts in
    (netwerk/dns/TRRServiceBase.h ``mMode{MODE_NATIVEONLY}``); None when there is neither a chrome value nor a log."""
    value = (chrome or {}).get("mode") if isinstance((chrome or {}).get("mode"), int) else None
    if value is not None:
        return {"value": value, "source": "chrome Services.dns.currentTrrMode", "log_changes": list(changes)}
    if changes:
        return {"value": changes[-1]["to"], "source": "log: the last 'TRR Mode changed' line", "log_changes": list(changes)}
    if log_present:
        return {"value": 0, "source": "log: no 'TRR Mode changed' line (the service starts in mode 0)", "log_changes": []}
    return {"value": None, "source": "no chrome value and no log", "log_changes": []}


# ---------------------------------------------------------------------------------------------------------------------------------------------- what the lab saw

def questions_of(records: Sequence[Dict[str, Any]], label: str, host: str, actor: str = FIREFOX) -> List[Dict[str, Any]]:
    """The questions ``actor`` asked about ``host`` in the reading ``label``, in the order of their arrival: ``{type, channel, t, answered_ms}``."""
    out = []
    for r in records:
        if r.get("label") == label and r.get("actor") == actor and host_of(str(r.get("name"))) == host and r.get("type") in TYPE_ORDER:
            answered = None
            if r.get("arrived_wall") is not None and r.get("sent_wall") is not None:
                answered = round((float(r["sent_wall"]) - float(r["arrived_wall"])) * 1000.0, 1)
            out.append({"type": str(r["type"]), "channel": channel_of(r), "t": float(r.get("t") or 0.0), "answered_ms": answered})
    return sorted(out, key=lambda q: q["t"])


def asked_summary(questions: Sequence[Dict[str, Any]], t0: float) -> List[Dict[str, Any]]:
    """One entry per type, in the order A, AAAA, HTTPS: the roads it was asked by and the time of its first question after ``t0`` (ms), with how long the answer took when the lab's DNS knows it."""
    out = []
    for kind in sort_types([q["type"] for q in questions]):
        mine = [q for q in questions if q["type"] == kind]
        first = mine[0]
        out.append({"type": kind, "channels": sorted({q["channel"] for q in mine}), "at_ms": round((first["t"] - t0) * 1000.0, 1), "answered_ms": first["answered_ms"], "count": len(mine)})
    return out


def site_summary(events: Sequence[Dict[str, Any]], label: str, t0: float) -> Dict[str, Any]:
    """What the lab's site saw in the reading ``label``: the handshakes in order (``transport``, ``alpn``, ``port``, ``sni``, ``at_ms`` after ``t0``), the first request of ``/family``, the number of connections accepted
    and of QUIC attempts, and the ClientHellos (with their class)."""
    mine = [e for e in events if e.get("label") == label]

    def at(e: Dict[str, Any]) -> float:
        return round((float(e["t"]) - t0) * 1000.0, 1)

    handshakes = [{"transport": e.get("transport"), "alpn": e.get("alpn"), "port": e.get("port"), "sni": e.get("host"), "at_ms": at(e)} for e in sorted((e for e in mine if e.get("event") == "handshake"), key=lambda e: e["t"])]
    requests = [{"transport": e.get("transport"), "alpn": e.get("alpn"), "port": e.get("port"), "host": e.get("host"), "at_ms": at(e)} for e in sorted((e for e in mine if e.get("event") == "request" and e.get("path") == "/family"), key=lambda e: e["t"])]
    hellos = [{"sni": e.get("sni"), "ech_present": e.get("ech") is not None, "ech_type": (e.get("ech") or {}).get("type"), "config_id": (e.get("ech") or {}).get("config_id"), "class": ech_class(e if e.get("parsed", True) else None),
               "complete": e.get("complete"), "at_ms": at(e)} for e in sorted((e for e in mine if e.get("event") == "hello"), key=lambda e: e["t"])]
    return {"first_handshake": handshakes[0] if handshakes else None, "handshakes": handshakes, "first_request": requests[0] if requests else None, "requests": len(requests),
            "accepts": sum(1 for e in mine if e.get("event") == "accept"), "quic_attempts": sum(1 for e in mine if e.get("event") == "attempt"), "hellos": hellos}


def timing_of(entry: Optional[Dict[str, Any]]) -> Optional[Dict[str, Any]]:
    """The Navigation Timing entry as the table reads it: ``nextHopProtocol`` and each point relative to ``fetchStart`` (ms, None where the browser gives 0 for a point that does not exist)."""
    if not entry or entry.get("fetchStart") is None:
        return None
    base = float(entry["fetchStart"])
    out: Dict[str, Any] = {"nextHopProtocol": entry.get("nextHopProtocol")}
    for key in ("domainLookupStart", "domainLookupEnd", "connectStart", "connectEnd", "secureConnectionStart", "requestStart", "responseStart", "responseEnd"):
        value = entry.get(key)
        out[key] = None if value in (None, 0) else round(float(value) - base, 1)
    return out


def error_page_code(text: Optional[str]) -> Optional[str]:
    """The code of Firefox's error page in an ``about:neterror`` or ``about:certerror`` address (or in a message that holds one), None when there is none."""
    match = re.search(r"about:(?:net|cert)error\S*", text or "")
    if match is None:
        return None
    found = urllib.parse.parse_qs(urllib.parse.urlsplit(match.group(0).rstrip('"\'.,;)')).query).get("e")
    return found[0] if found else "unknown"


def outcome_of(loaded: bool, detail: Optional[str]) -> str:
    """``loaded``, or ``error page <code>``, or the name of the error in the message (``NS_ERROR_...``), or the first words of the message."""
    if loaded:
        return LOADED
    code = error_page_code(detail)
    if code:
        return "error page %s" % code
    name = re.search(r"\bNS_ERROR_[A-Z0-9_]+", detail or "")
    return name.group(0) if name else "error: %s" % ((detail or "no message").strip()[:80])


# ---------------------------------------------------------------------------------------------------------------------------------------------- the build of the machine

def check_build(info: Optional[Dict[str, Any]], expected: Optional[int]) -> List[str]:
    """The reasons why the machine is not the image it is said to be: the build number of the registry and of ``RtlGetVersion`` must be ``expected`` (and agree with each other)."""
    if expected is None:
        return []
    if not info:
        return ["the build of the machine could not be read (expected %d)" % expected]
    reasons = []
    registry, kernel = info.get("registry", {}).get("CurrentBuildNumber"), info.get("RtlGetVersion", {}).get("build")
    if str(registry) != str(expected):
        reasons.append("the registry says build %s, the image is expected to be build %d" % (registry, expected))
    if kernel is None or str(kernel) != str(expected):
        reasons.append("RtlGetVersion says build %s, the image is expected to be build %d" % (kernel, expected))
    return reasons


# ---------------------------------------------------------------------------------------------------------------------------------------------- the verdict and the table

def servers_on_ipv4(servers: Dict[str, Any]) -> List[str]:
    reasons = []
    for address in list(servers.get("dns") or []) + list(servers.get("doh") or []) + ([servers["site"]] if servers.get("site") else []):
        try:
            if ipaddress.ip_address(str(address)).version != 4:
                reasons.append("the lab's DNS, DoH or site is on %s, not on an IPv4 address" % address)
        except ValueError:
            reasons.append("the lab's DNS, DoH or site address %r cannot be read" % (address,))
    return reasons


def median_text(values: Sequence[Optional[float]], digits: int = 0) -> str:
    numbers = [float(v) for v in values if v is not None]
    if not numbers:
        return "-"
    median = statistics.median(numbers)
    return ("%.*f" % (digits, median)) if digits else "%d" % round(median)


def merge_rounds(values: Sequence[str]) -> str:
    """The texts of a row's rounds: one when they are all the same, else all of them separated by `` / ``."""
    values = list(values)
    return values[0] if values and all(v == values[0] for v in values) else " / ".join(values)


def make_cell(reading: Dict[str, Any], records: Sequence[Dict[str, Any]]) -> Dict[str, Any]:
    """The cell of one reading: what was asked, what the page, the site and the log say; ``status`` ``measured`` or ``not measured`` with ``why``. Nothing here is guessed: a missing part is ``n/m``."""
    label, mode, he, gesture, host = reading["label"], reading["mode"], reading["he"], reading["gesture"], reading["host"]
    cell: Dict[str, Any] = {"label": label, "round": reading["round"], "mode": mode, "he": he, "gesture": gesture, "host": host, "status": "measured", "why": [], "notes": [], "asked": [], "doh_asked_name": False,
                            "outcome": reading.get("outcome"), "seconds": reading.get("seconds"), "page": reading.get("page"), "site": reading.get("site"), "log": reading.get("log"), "mode_in_use": reading.get("mode_in_use")}
    if not reading.get("ran"):
        cell["status"] = "not measured"
        cell["why"].append("the reading did not run: %s" % (reading.get("error") or "no reason recorded"))
        return cell
    questions = questions_of(records, label, host)
    cell["asked"] = asked_summary(questions, float(reading.get("t0") or 0.0))
    cell["doh_asked_name"] = any(q["channel"] == DOH for q in questions)
    proof = reading.get("mode_in_use") or {"value": None, "source": "no proof"}
    if not questions:
        cell["status"] = "not measured"
        cell["why"].append("no question about %s reached the lab's DNS or the DoH during the reading (outcome: %s)" % (host, reading.get("outcome")))
    if proof.get("value") is None:
        cell["status"] = "not measured"
        cell["why"].append("the mode in use could not be proved (%s)" % proof.get("source"))
    elif proof["value"] != mode:
        cell["status"] = "not measured"
        cell["why"].append("the mode in use was %s (%s), not the arm's %d" % (proof["value"], proof.get("source"), mode))
    if mode == 3 and questions and not cell["doh_asked_name"]:
        cell["status"] = "not measured"
        cell["why"].append("mode 3: no question about %s reached the DoH (only %s)" % (host, "+".join(sorted({ROAD_TEXT[q["channel"]] for q in questions}))))
    if reading.get("log") is None:
        cell["notes"].append("no log of the browser: the facts of the log are n/m")
    elif reading["log"].get("transaction") is None:
        cell["notes"].append("no transaction of the navigation was found in the log (the facts of the transaction are n/m)")
    return cell


def judge(readings: Sequence[Dict[str, Any]], records: Sequence[Dict[str, Any]], build: Optional[Dict[str, Any]], expected_build: Optional[int], servers: Dict[str, Any],
          c1: Optional[Dict[str, Any]], notes: Optional[Sequence[str]] = None) -> Dict[str, Any]:
    """The verdict. ``readings``: one per reading of the plan; ``records``: the whole DNS and DoH log. Exit 1 (not valid): a note, the build is not the image's, a server on IPv6, the DNS log is empty, the DoH of a mode-3 arm
    never received a question about a name of the arm. Exit 2: a reading is missing (did not run, no question about its name, a mode that is not the arm's, no DoH question in mode 3), or the control C1 could not run."""
    invalid: List[str] = list(notes or []) + check_build(build, expected_build) + servers_on_ipv4(servers)
    unmeasured: List[str] = []
    if not servers.get("dns") or not servers.get("doh") or not servers.get("site"):
        unmeasured.append("the DNS, the DoH or the site of the lab was not started")
    if not records:
        invalid.append("the DNS log is empty: nothing was measured (this is not 'no question')")
    if c1 is None or c1.get("error"):
        unmeasured.append("the control C1 (DnsQuery_A from Python) could not be made: %s" % ((c1 or {}).get("error") or "it did not run"))
    cells: Dict[str, Dict[str, Any]] = {}
    for reading in readings:
        cell = make_cell(reading, records)
        cells[reading["label"]] = cell
        for why in cell["why"]:
            unmeasured.append("%s: %s" % (cell["label"], why))
    for mode, he in ARMS:
        if mode != 3:
            continue
        ran = [c for c in cells.values() if c["mode"] == mode and c["he"] == he and c["asked"]]
        if ran and not any(c["doh_asked_name"] for c in ran):
            invalid.append("%s: the DoH never received a question about the name of any of its %d readings: the DoH was not used" % (arm_text(mode, he), len(ran)))
    invalid_unique, unmeasured_unique = list(dict.fromkeys(invalid)), list(dict.fromkeys(unmeasured))
    code = EXIT_INVALID if invalid_unique else EXIT_UNMEASURED if unmeasured_unique else EXIT_VALID
    return {"exit": code, "valid": code == EXIT_VALID, "invalid": invalid_unique, "unmeasured": unmeasured_unique, "cells": cells, "rows": build_rows(cells),
            "no_log": sorted(c["label"] for c in cells.values() if c["status"] == "measured" and c["log"] is None), "log_notes": sorted("%s: %s" % (c["label"], n) for c in cells.values() for n in c["notes"] if c["status"] == "measured")}


def _measured(cells: Sequence[Optional[Dict[str, Any]]]) -> List[Dict[str, Any]]:
    return [c for c in cells if c is not None and c["status"] == "measured"]


def column_asked(cell: Optional[Dict[str, Any]]) -> str:
    if cell is None or cell["status"] != "measured":
        return NOT_MEASURED
    return " ".join("%s(%s)" % (a["type"], "+".join(ROAD_TEXT[c] for c in a["channels"])) for a in cell["asked"]) or NONE_ASKED


def column_next_hop(cell: Optional[Dict[str, Any]]) -> str:
    if cell is None or cell["status"] != "measured":
        return NOT_MEASURED
    page = cell.get("page")
    if page is None:
        return NOT_MEASURED
    return str((page.get("timing") or {}).get("nextHopProtocol") or "no entry")


def column_site(cell: Optional[Dict[str, Any]]) -> str:
    if cell is None or cell["status"] != "measured":
        return NOT_MEASURED
    site = cell.get("site")
    if site is None:
        return NOT_MEASURED
    first, request = site.get("first_handshake"), site.get("first_request")
    if first is None:
        return "no handshake (accepts %d, quic attempts %d)" % (site.get("accepts", 0), site.get("quic_attempts", 0))
    text = "%s/%s:%s" % (first["transport"], first["alpn"], first["port"])
    if request is not None and (request["transport"], request["alpn"]) != (first["transport"], first["alpn"]):
        text += "; request %s/%s" % (request["transport"], request["alpn"])
    elif request is None:
        text += "; no request"
    return text


def column_ech(cell: Optional[Dict[str, Any]]) -> str:
    if cell is None or cell["status"] != "measured":
        return NOT_MEASURED
    site = cell.get("site")
    if site is None:
        return NOT_MEASURED
    return "+".join(h["class"] for h in site.get("hellos") or []) or "no ClientHello"


def column_outcome(cell: Optional[Dict[str, Any]]) -> str:
    return NOT_MEASURED if cell is None or cell["status"] != "measured" else str(cell.get("outcome"))


def column_force_wait(cell: Optional[Dict[str, Any]]) -> str:
    if cell is None or cell["status"] != "measured" or (cell.get("log") or {}).get("transaction") is None:
        return NOT_MEASURED
    transaction = cell["log"]["transaction"]
    return "%s (caps %s; HE bit %s)" % ("yes" if transaction["force_wait_http_rr"] else "no", transaction["caps_hex"], "on" if transaction["happy_eyeballs"] else "off")


def column_activated(cell: Optional[Dict[str, Any]]) -> str:
    if cell is None or cell["status"] != "measured" or (cell.get("log") or {}).get("transaction") is None:
        return NOT_MEASURED
    seen = cell["log"]["transaction"]["https_rr_available"]
    return "/".join(str(v) for v in seen) if seen else "no OnHTTPSRRAvailable line"


def column_lookup65(cell: Optional[Dict[str, Any]]) -> str:
    if cell is None or cell["status"] != "measured" or cell.get("log") is None:
        return NOT_MEASURED
    lookup = cell["log"].get("lookup65")
    return str(lookup["mode"]) if lookup else "no type-65 lookup in the log"


def when_text(cells: Sequence[Optional[Dict[str, Any]]]) -> str:
    """Per type, the median over the rounds of the time of its first question after the start of the navigation (ms), and of the time the lab's DNS took to answer it when that is known."""
    good = _measured(cells)
    if not good:
        return NOT_MEASURED
    parts = []
    for kind in sort_types([a["type"] for c in good for a in c["asked"]]):
        entries = [a for c in good for a in c["asked"] if a["type"] == kind]
        text = "%s %sms" % (kind, median_text([e["at_ms"] for e in entries]))
        answered = [e["answered_ms"] for e in entries if e["answered_ms"] is not None]
        if answered:
            text += " (answered in %sms)" % median_text(answered)
        if len(entries) != len(good):
            text += " [%d/%d]" % (len(entries), len(good))
        parts.append(text)
    return ", ".join(parts) or NONE_ASKED


def times_text(cells: Sequence[Optional[Dict[str, Any]]]) -> str:
    """The Navigation Timing points of the row (ms after fetchStart) and the total time of the navigation, medians over the rounds."""
    good = [c for c in _measured(cells) if c.get("page") is not None]
    if not good:
        return NOT_MEASURED
    timings = [(c["page"] or {}).get("timing") for c in good]
    timings = [t for t in timings if t]

    def med(key: str) -> str:
        return median_text([t.get(key) for t in timings])

    parts = []
    if timings:
        parts = ["dns %s-%s" % (med("domainLookupStart"), med("domainLookupEnd")), "connect %s-%s" % (med("connectStart"), med("connectEnd")), "tls %s" % med("secureConnectionStart"),
                 "request %s" % med("requestStart"), "response %s" % med("responseStart")]
    parts.append("total %s" % median_text([None if c.get("seconds") is None else c["seconds"] * 1000.0 for c in good]))
    return "; ".join(parts)


COLUMNS = (("asked", "asked (type, road)"), ("when", "first question after the start (ms, median)"), ("next_hop", "nextHopProtocol"), ("site", "the site saw (first handshake; request)"), ("ech", "ECH of the ClientHellos"),
           ("outcome", "ends in"), ("times", "times (ms after fetchStart, median)"), ("force_wait", "FORCE_WAIT_HTTP_RR (caps; HE bit)"), ("activated", "mActivated"), ("lookup65", "NameLookup type 65 effectiveTRRmode"))


def build_rows(cells: Dict[str, Dict[str, Any]]) -> List[Dict[str, Any]]:
    """One row per (arm, gesture): each text of it per round (merged where the rounds agree), the times and the questions' times as medians over the rounds."""
    rows = []
    for mode, he in ARMS:
        for gesture in GESTURES:
            mine = [cells.get(reading_label(r, mode, he, gesture)) for r in range(1, ROUNDS + 1)]
            row: Dict[str, Any] = {"mode": mode, "he": he, "gesture": gesture, "rounds": sum(1 for c in mine if c is not None and c["status"] == "measured")}
            for key, function in (("asked", column_asked), ("next_hop", column_next_hop), ("site", column_site), ("ech", column_ech), ("outcome", column_outcome), ("force_wait", column_force_wait),
                                  ("activated", column_activated), ("lookup65", column_lookup65)):
                row[key] = merge_rounds([function(c) for c in mine])
            row["when"], row["times"] = when_text(mine), times_text(mine)
            rows.append(row)
    return rows


def render_table(rows: Sequence[Dict[str, Any]]) -> str:
    lines = ["| arm | gesture | rounds measured | " + " | ".join(header for _key, header in COLUMNS) + " |", "|---|---|---|" + "---|" * len(COLUMNS)]
    for row in rows:
        lines.append("| %s | %s | %d/%d | %s |" % (arm_text(row["mode"], row["he"]), row["gesture"], row["rounds"], ROUNDS, " | ".join(str(row[key]).replace("|", "/") for key, _header in COLUMNS)))
    return "\n".join(lines)


def build_c2(readings: Sequence[Dict[str, Any]]) -> Dict[str, Any]:
    """C2, per arm: from the first reading of the arm that ran, the global facts of its log and the prefs read from chrome (``n/m`` with the reason where the browser did not give them)."""
    out: Dict[str, Any] = {}
    for mode, he in ARMS:
        first = next((r for r in readings if r["mode"] == mode and r["he"] == he and r.get("ran")), None)
        key = "m%d-he%d" % (mode, he)
        if first is None:
            out[key] = {"reading": None, "why": "no reading of the arm ran"}
            continue
        log, chrome = first.get("log"), first.get("chrome")
        entry: Dict[str, Any] = {"reading": first["label"]}
        if log is None:
            entry["log"] = "%s: no log of the browser" % NOT_MEASURED
        else:
            connectivity = log.get("connectivity") or {}
            entry["log"] = {"native_supported": log.get("native_supported"), "trr_mode_changes": log.get("trr_mode_changes"), "dnsquery_failed": log.get("dnsquery_failed"),
                            "connectivity_lookup65": connectivity.get("lookup65"), "connectivity_lines": connectivity.get("lines"), "files": log.get("files")}
        if not chrome or chrome.get("error"):
            entry["chrome"] = "%s: %s" % (NOT_MEASURED, (chrome or {}).get("error") or "the chrome context was not read")
        else:
            entry["chrome"] = {"prefs": chrome.get("prefs"), "trr": chrome.get("trr")}
        out[key] = entry
    return out


def describe_c1(c1: Optional[Dict[str, Any]]) -> List[str]:
    if c1 is None:
        return ["C1: %s (it did not run)" % NOT_MEASURED]
    if c1.get("error"):
        return ["C1: %s: %s" % (NOT_MEASURED, c1["error"])]
    lines = []
    for q in c1["queries"]:
        lines.append("DnsQuery_A(%s, %d, DNS_QUERY_STANDARD): status %s (%s), %d records, wType %s" % (c1["name"], q["wType"], q["status"], q["status_text"], q["count"], ", ".join(str(r["wType"]) for r in q["records"]) or "none"))
    lines.append("the lab's DNS saw the questions of Python: %s. %s" % (", ".join("%s x%d" % (k, v) for k, v in sorted(c1["lab_saw"].items())) or "none", c1["fact"]))
    return lines


def describe_c2_entry(entry: Dict[str, Any]) -> List[str]:
    if entry.get("reading") is None:
        return ["%s" % entry.get("why")]
    lines = ["reading %s" % entry["reading"]]
    log = entry["log"]
    if isinstance(log, str):
        lines.append("log: " + log)
    else:
        lines.append("Native HTTPS records supported=%s; TRR Mode changed: %s; DnsQuery_A failed with error: %s" % (
            "/".join(str(v) for v in log["native_supported"]) or "no line",
            "; ".join("%d -> %d" % (c["from"], c["to"]) for c in log["trr_mode_changes"]) or "no line",
            ", ".join(str(v) for v in log["dnsquery_failed"]) or "no line"))
        look = log.get("connectivity_lookup65")
        lines.append("connectivity check %s type 65: %s" % (CONNECTIVITY_CHECK_NAME, "NameLookup effectiveTRRmode %d flags %s" % (look["mode"], look["flags"]) if look else "no type-65 NameLookup in the log"))
        for text in (log.get("connectivity_lines") or [])[:6]:
            lines.append("  " + text)
    chrome = entry["chrome"]
    if isinstance(chrome, str):
        lines.append("prefs: " + chrome)
    else:
        lines.append("Services.dns: %s" % json.dumps(chrome.get("trr"), sort_keys=True))
        for name in C2_PREFS:
            value = (chrome.get("prefs") or {}).get(name)
            lines.append("  %s: %s" % (name, json.dumps(value, sort_keys=True) if value is not None else NOT_MEASURED))
    return lines


def render_summary(verdict: Dict[str, Any], build: Optional[Dict[str, Any]], c1: Optional[Dict[str, Any]], c2: Dict[str, Any], info: Dict[str, Any]) -> str:
    text = ["## Retail Firefox 159: the HTTPS record (type 65) of a site on Windows, with network.trr.mode 0 and 3", ""]
    if verdict["exit"] == EXIT_VALID:
        text.append("Verdict: **valid** (the build is the image's, the DNS log is not empty, the DoH of both mode-3 arms was used, every reading was measured).")
    elif verdict["exit"] == EXIT_INVALID:
        text.append("Verdict: **NOT VALID** (exit 1): the measurement does not count.")
    else:
        text.append("Verdict: **NOT MEASURED** (exit 2): part of it could not be made; a cell `n/m` is not 'no question'.")
    for reason in verdict["invalid"]:
        text.append("- NOT VALID: %s" % reason)
    for reason in verdict["unmeasured"]:
        text.append("- NOT MEASURED: %s" % reason)
    if build:
        registry, kernel = build.get("registry", {}), build.get("RtlGetVersion", {})
        text += ["", "Machine: %s %s, build %s.%s (registry), RtlGetVersion %s.%s.%s; Firefox: %s." % (registry.get("ProductName"), registry.get("DisplayVersion"), registry.get("CurrentBuildNumber"), registry.get("UBR"),
                                                                                                         kernel.get("major"), kernel.get("minor"), kernel.get("build"), info.get("firefox") or "?")]
    text += ["", "The site sends no Alt-Svc (the hunt's subclass of the lab's SiteServer takes the header out), so the protocol of the first visit can come only from the record. Each cell is the text of the 3 rounds, merged where they agree "
             "and separated by ` / ` where they differ; `n/m`: not measured; `none`: nothing of that kind; the times are medians over the rounds that were measured. `asked`: the types the browser asked the lab for the name (`dns`: the "
             "system's resolver, through the policy rule to the lab's DNS; `doh`: the lab's DoH). `ECH`: `record` when the ClientHello's extension 0xfe0d has the config_id of the record (0x%02x), `GREASE` when it has another, `absent` "
             "when it has none." % ECH_CONFIG_ID, "", render_table(verdict["rows"]), ""]
    if verdict.get("no_log"):
        text += ["Readings with no log of the browser (their log facts are n/m): %s." % ", ".join(verdict["no_log"]), ""]
    if verdict.get("log_notes"):
        text += ["Notes on the logs:"] + ["- %s" % n for n in verdict["log_notes"]] + [""]
    text += ["<details><summary>C1: DnsQuery_A of dnsapi.dll from Python</summary>", ""] + ["- %s" % line for line in describe_c1(c1)] + ["", "</details>", ""]
    text += ["<details><summary>C2: the global facts of the log and the prefs, from the first reading of each arm</summary>", ""]
    for mode, he in ARMS:
        entry = c2.get("m%d-he%d" % (mode, he)) or {"reading": None, "why": "not read"}
        text.append("- **%s**" % arm_text(mode, he))
        text += ["  - " + line for line in describe_c2_entry(entry)]
    text += ["", "</details>", ""]
    return "\n".join(text)


# ---------------------------------------------------------------------------------------------------------------------------------------------- self test

def _record(label: str, name: str, kind: str, channel: str = SYSTEM, actor: str = FIREFOX, t: float = 100.0, answered: Optional[float] = None) -> Dict[str, Any]:
    out = {"label": label, "name": name, "type": kind, "actor": actor, "t": t, "transport": "doh" if channel == DOH else "udp"}
    if answered is not None and channel == SYSTEM:
        out.update(arrived_wall=t, sent_wall=t + answered / 1000.0)
    return out


def _entry(next_hop: str = "h2") -> Dict[str, Any]:
    return {"nextHopProtocol": next_hop, "fetchStart": 10.0, "domainLookupStart": 12.0, "domainLookupEnd": 15.0, "connectStart": 15.0, "connectEnd": 20.0, "secureConnectionStart": 17.0, "requestStart": 22.0, "responseStart": 30.0,
            "responseEnd": 31.0}


def _log_facts(host: str, caps: int = 0x400000, available: Sequence[int] = (0,), lookup_mode: int = 0) -> Dict[str, Any]:
    transaction = {"pointer": "AA", "caps": caps, "caps_hex": "%x" % caps, "force_wait_http_rr": bool(caps & CAP_FORCE_WAIT_HTTP_RR), "happy_eyeballs": bool(caps & CAP_USE_HAPPY_EYEBALLS), "https_rr_available": list(available),
                   "transactions_for_host": 1}
    return {"files": {"moz.log": 100}, "native_supported": [0], "trr_mode_changes": [], "dnsquery_failed": [], "lookups": [], "resolving": [], "lookup65": {"host": host, "mode": lookup_mode, "flags": "0", "type": 65, "thread": "t"},
            "connectivity": {"lookup65": None, "lines": []}, "transaction": transaction, "transaction_file": "moz.log"}


def _readings(ran: bool = True, mode_value: Optional[int] = None, log: bool = True, hellos: Optional[List[Dict[str, Any]]] = None) -> List[Dict[str, Any]]:
    out = []
    for r, mode, he, g in plan():
        label, host = reading_label(r, mode, he, g), reading_host(r, mode, he, g)
        site = {"first_handshake": {"transport": "tcp", "alpn": "h2", "port": 443, "sni": host, "at_ms": 400.0}, "handshakes": [], "first_request": {"transport": "tcp", "alpn": "h2", "port": 443, "host": host, "at_ms": 420.0},
                "requests": 1, "accepts": 1, "quic_attempts": 0, "hellos": hellos if hellos is not None else [{"sni": host, "ech_present": True, "ech_type": "outer", "config_id": 7, "class": "GREASE", "complete": True, "at_ms": 399.0}]}
        out.append({"round": r, "mode": mode, "he": he, "gesture": g, "label": label, "host": host, "ran": ran, "error": None if ran else "the browser did not start", "outcome": LOADED, "seconds": 0.5, "t0": 100.0,
                    "mode_in_use": {"value": mode if mode_value is None else mode_value, "source": "chrome Services.dns.currentTrrMode", "log_changes": []},
                    "page": {"timing": timing_of(_entry()), "body": "{}"}, "site": site, "log": _log_facts(host, lookup_mode=mode) if log else None, "chrome": {"prefs": {}, "trr": {"mode": mode}}})
    return out


def _records(skip_doh_in_arm: Optional[Tuple[int, int]] = None) -> List[Dict[str, Any]]:
    out = []
    for r, mode, he, g in plan():
        label, host = reading_label(r, mode, he, g), reading_host(r, mode, he, g)
        channel = DOH if mode == 3 else SYSTEM
        if (mode, he) == skip_doh_in_arm:
            channel = SYSTEM
        out += [_record(label, host, "A", channel, t=100.01), _record(label, host, "AAAA", channel, t=100.01), _record(label, host, "HTTPS", channel, t=100.02, answered=500.0 if g == "h3rr-slow" else 1.0)]
        out.append(_record(label, host, "AAAA", SYSTEM, PYTHON, t=99.0))
        out.append(_record(label, "example.org", "A", channel, t=99.5))
    return out


BUILD_2022 = {"registry": {"CurrentBuildNumber": "20348", "UBR": 4000, "ProductName": "Windows Server 2022 Datacenter", "DisplayVersion": "21H2"}, "RtlGetVersion": {"major": 10, "minor": 0, "build": 20348}}
SERVERS_OK = {"dns": ["198.51.100.53"], "doh": ["198.51.100.53"], "site": "198.51.100.65"}
C1_OK = {"name": "c1.h3rr.test", "queries": [{"wType": 65, "status": 0, "status_text": "ok", "count": 1, "records": [{"wType": 65, "name": "c1.h3rr.test", "dataLength": 30}]},
                                              {"wType": 1, "status": 0, "status_text": "ok", "count": 1, "records": [{"wType": 1, "name": "c1.h3rr.test", "dataLength": 4}]}],
         "lab_saw": {"HTTPS": 1, "A": 1}, "fact": "the question of type 65 reached the lab's DNS"}

#: An invented MOZ_LOG of the socket process (``timestamp,sync``), with the lines the parser reads, for the name ``r1-m3-he0.h3rr.test``.
SAMPLE_LOG = """\
2026-12-16 10:00:00.100000 UTC - [Parent 900: Main Thread]: D/nsHostResolver Native HTTPS records supported=1
2026-12-16 10:00:00.110000 UTC - [Parent 900: Main Thread]: D/nsHostResolver TRR Mode changed from 0 to 3
2026-12-16 10:00:00.120000 UTC - [Parent 900: Main Thread]: D/nsHostResolver Resolving host [cloudflare-dns.com]<> type 65. [this=0000AA]
2026-12-16 10:00:00.121000 UTC - [Parent 900: Main Thread]: D/nsHostResolver NameLookup host:cloudflare-dns.com af:0
2026-12-16 10:00:00.122000 UTC - [Parent 900: Main Thread]: D/nsHostResolver NameLookup: cloudflare-dns.com effectiveTRRmode: 3 flags: 20
2026-12-16 10:00:00.123000 UTC - [Parent 900: Main Thread]: D/nsHostResolver Resolving host [r1-m3-he0.h3rr.test]<> type 1. [this=0000AA]
2026-12-16 10:00:00.124000 UTC - [Parent 900: Main Thread]: D/nsHostResolver NameLookup: r1-m3-he0.h3rr.test effectiveTRRmode: 3 flags: 0
2026-12-16 10:00:00.130000 UTC - [Parent 900: Main Thread]: D/nsHostResolver Resolving host [r1-m3-he0.h3rr.test]<> type 65. [this=0000AA]
2026-12-16 10:00:00.131000 UTC - [Parent 900: Main Thread]: D/nsHostResolver NameLookup: r1-m3-he0.h3rr.test effectiveTRRmode: 3 flags: 100
2026-12-16 10:00:00.140000 UTC - [Socket Thread (pid: 901)]: D/nsHttp nsHttpTransaction::Init [this=0000B1 caps=0]
2026-12-16 10:00:00.141000 UTC - [Socket Thread (pid: 901)]: D/nsHttp nsHttpTransaction::Init [this=0000B2 caps=40400000]
2026-12-16 10:00:00.142000 UTC - [Socket Thread (pid: 901)]: D/nsHttp nsHttpConnectionMgr::TryDispatchTransaction without conn [trans=0000B2 ci=0000C1 ci=.S.[tlsflags0x00000000]r1-m3-he0.h3rr.test:443 caps=40400000 onlyreused=0 active=0 idle=0]
2026-12-16 10:00:00.143000 UTC - [Socket Thread (pid: 901)]: D/nsHttp nsHttpConnectionMgr::TryDispatchTransaction without conn [trans=0000B1 ci=0000C2 ci=.S.[tlsflags0x00000000]firefox-portal-detection.com:80 caps=0 onlyreused=0 active=0 idle=0]
2026-12-16 10:00:00.150000 UTC - [Socket Thread (pid: 901)]: D/nsHttp nsHttpTransaction::OnHTTPSRRAvailable [this=0000B2] mActivated=1
2026-12-16 10:00:00.160000 UTC - [Parent 900: Main Thread]: D/GetAddrInfo DnsQuery_A failed with error: 9501
2026-12-16 10:00:00.170000 UTC - [Parent 900: Main Thread]: D/nsHostResolver lookup of cloudflare-dns.com ended
"""


def build_client_hello(sni: str, ech_config_id: Optional[int] = None, inner: bool = False, pieces: int = 1) -> bytes:
    """A ClientHello record (TLS 1.3 shape, enough for the parser) with the SNI and, when asked, the extension 0xfe0d (outer with ``ech_config_id``, or inner)."""
    name = sni.encode("ascii")
    extensions = struct.pack(">HH", TLS_EXTENSION_SNI, len(name) + 5) + struct.pack(">HBH", len(name) + 3, 0, len(name)) + name
    extensions += struct.pack(">HH", 0x002B, 3) + b"\x02\x03\x04"
    if inner:
        extensions += struct.pack(">HH", TLS_EXTENSION_ECH, 1) + b"\x01"
    elif ech_config_id is not None:
        body = b"\x00" + struct.pack(">HHBH", ECH_KDF_HKDF_SHA256, ECH_AEAD_AES_128_GCM, ech_config_id, 32) + b"\x11" * 32 + struct.pack(">H", 4) + b"\x22" * 4
        extensions += struct.pack(">HH", TLS_EXTENSION_ECH, len(body)) + body
    body = b"\x03\x03" + b"\x01" * 32 + b"\x00" + struct.pack(">H", 2) + b"\x13\x01" + b"\x01\x00" + struct.pack(">H", len(extensions)) + extensions
    handshake = b"\x01" + struct.pack(">I", len(body))[1:] + body
    return b"\x16\x03\x01" + struct.pack(">H", len(handshake)) + handshake


def selftest() -> int:
    checks = 0

    def check(condition: bool, what: str) -> None:
        nonlocal checks
        checks += 1
        if not condition:
            raise AssertionError("selftest: " + what)

    # the plan: 36 readings, every name and label unique, each arm and gesture 3 times, the order rotated
    readings = plan()
    check(len(readings) == 36 and len(set(readings)) == 36, "36 readings, no one twice")
    check(len({reading_host(*r) for r in readings}) == 36 and len({reading_label(*r) for r in readings}) == 36, "a name and a label of its own for each reading")
    check(all(reading_host(*r).endswith(".test") and reading_host(*r).count(".") == 2 for r in readings), "every name is under .test, two dots (the name, its gesture, .test)")
    check([arm_order(r)[0] for r in (1, 2, 3)] == [(0, 0), (0, 1), (3, 0)] and [gesture_order(r)[0] for r in (1, 2, 3)] == ["h3rr", "h3rr-slow", "ech"], "the order of arms and gestures rotates")
    check(all(sum(1 for r in readings if (r[1], r[2], r[3]) == (m, h, g)) == 3 for m, h in ARMS for g in GESTURES), "each arm and gesture is read 3 times")
    check(all(readings[i][:1] == readings[i + 2][:1] for i in range(0, 36, 3)) and {r[1:3] for r in readings[:3]} == {readings[0][1:3]}, "the three gestures of an arm are in a row")
    check(host_of("_8443._https.Name.Test.") == "name.test" and sort_types(["HTTPS", "A", "AAAA", "A"]) == ["A", "AAAA", "HTTPS"], "names and types")
    check(outcome_of(True, None) == LOADED and outcome_of(False, "Reached error page: about:neterror?e=nssFailure2&u=x.") == "error page nssFailure2" and outcome_of(False, "boom").startswith("error: boom"), "outcomes")

    # the ECH record: the config list, its parse, the encoder
    config = build_ech_config_list()
    parsed = parse_ech_config_list(config)
    check(len(ECH_PUBLIC_KEY) == 32 and parsed["version"] == 0xFE0D and parsed["config_id"] == 0x42 and parsed["kem"] == 0x0020 and parsed["public_key"] == ECH_PUBLIC_KEY and parsed["suites"] == [(1, 1)]
          and parsed["maximum_name_length"] == 0 and parsed["public_name"] == PUBLIC_NAME and parsed["extensions_length"] == 0, "the ECHConfigList says what the task says: %s" % parsed)
    check(config[:2] == struct.pack(">H", len(config) - 2) and config[2:4] == b"\xfe\x0d", "the length prefixes and the version")
    rdata = encode_https_with_ech(https_record_text("ech", "198.51.100.65"))
    key = struct.unpack(">H", rdata[:2])[0], rdata[2:3]
    check(key == (1, b"\x00") and rdata[3:] == struct.pack(">HH", 1, 3) + b"\x02h2" + struct.pack(">HH", 5, len(config)) + config, "the HTTPS record of the ech gesture: priority 1, target '.', alpn=h2, then ech (key 5): %s" % rdata.hex())
    h3 = encode_https_with_ech(https_record_text("h3rr", "198.51.100.65"))
    check(h3[3:] == struct.pack(">HH", 1, 6) + b"\x02h3\x02h2" + struct.pack(">HH", 4, 4) + socket.inet_pton(socket.AF_INET, "198.51.100.65"), "the record of h3rr: alpn then ipv4hint, in increasing order of the key")
    check(https_record_text("h3rr", "198.51.100.65") == https_record_text("h3rr-slow", "198.51.100.65"), "h3rr-slow has the record of h3rr")
    try:
        encode_https_with_ech("1 . ech=!!!")
        check(False, "a bad base64 is refused")
    except ValueError:
        check(True, "a bad base64 is refused")
    except Exception as failure:      # noqa: BLE001  binascii.Error is a ValueError subclass; any other is wrong
        check(False, "a bad base64 raised %r" % failure)

    # the ClientHello: the three classes, a hello that is not whole, a record that is not a hello
    record = parse_client_hello(build_client_hello("public.ech.test", ECH_CONFIG_ID))
    grease = parse_client_hello(build_client_hello("name.test", 0x9A))
    plain = parse_client_hello(build_client_hello("name.test"))
    inner = parse_client_hello(build_client_hello("name.test", inner=True))
    check(record is not None and record["sni"] == PUBLIC_NAME and record["ech"]["type"] == "outer" and record["ech"]["config_id"] == 0x42 and record["ech"]["enc_length"] == 32 and record["complete"], "the hello with the record's config: %s" % record)
    check(ech_class(record) == "record" and ech_class(grease) == "GREASE" and ech_class(plain) == "absent" and ech_class(inner) == "inner" and ech_class(None) == "unreadable", "the class of a hello")
    check(grease["sni"] == "name.test" and plain["ech"] is None and TLS_EXTENSION_ECH in grease["extensions"] and TLS_EXTENSION_ECH not in plain["extensions"], "the SNI and the extensions of a hello")
    whole = build_client_hello("name.test", 0x9A)
    cut = parse_client_hello(whole[:40])
    check(needed_length(whole) == len(whole) and needed_length(whole[:3]) is None and cut is not None and not cut["complete"], "a hello that is not whole says so")
    check(parse_client_hello(b"GET / HTTP/1.1\r\n") is None and needed_length(b"GET / HTTP/1.1\r\n") is None, "a request that is not TLS is not a hello")

    # the log of the browser: the global facts, the type-65 lookup, the connectivity check, the transaction of the navigation
    facts = parse_moz_files({"moz-x.log.moz_log": SAMPLE_LOG, "moz-x.log.child-1.moz_log": "2026-12-16 10:00:00.1 UTC - [Content 5]: D/nsHttp nothing here\n"}, "r1-m3-he0.h3rr.test")
    check(facts["native_supported"] == [1] and facts["trr_mode_changes"] == [{"from": 0, "to": 3}] and facts["dnsquery_failed"] == [9501], "the global facts of the log: %s" % facts)
    check(facts["lookup65"] is not None and facts["lookup65"]["mode"] == 3 and facts["lookup65"]["flags"] == "100", "the type-65 lookup of the name (the type is the one of the Resolving line before it): %s" % facts["lookup65"])
    check([lk["type"] for lk in facts["lookups"] if lk["host"] == "r1-m3-he0.h3rr.test"] == [1, 65], "the A lookup is not taken for the type-65 one: %s" % facts["lookups"])
    check(facts["connectivity"]["lookup65"]["mode"] == 3 and any("ended" in line for line in facts["connectivity"]["lines"]), "the connectivity check of cloudflare-dns.com: %s" % facts["connectivity"])
    transaction = facts["transaction"]
    check(transaction is not None and transaction["pointer"] == "0000B2" and transaction["caps"] == 0x40400000 and transaction["force_wait_http_rr"] and transaction["happy_eyeballs"] and transaction["https_rr_available"] == [1], "the transaction of the navigation, not the other one: %s" % transaction)
    check(facts["transaction_file"] == "moz-x.log.moz_log" and facts["files"]["moz-x.log.moz_log"] == len(SAMPLE_LOG.splitlines()), "the file the transaction came from")
    none = parse_moz_files({"a.log": SAMPLE_LOG}, "other.test")
    check(none["transaction"] is None and none["lookup65"] is None, "another name has no transaction and no lookup")
    check(prove_mode([{"from": 0, "to": 3}], None, True)["value"] == 3 and prove_mode([], None, True)["value"] == 0 and prove_mode([], None, False)["value"] is None and prove_mode([{"from": 0, "to": 3}], {"mode": 0}, True)["value"] == 0,
          "the mode in use: chrome first, then the last line of the log, then the starting mode, else unproven")

    # what the lab saw
    questions = questions_of(_records(), reading_label(1, 0, 0, "h3rr"), reading_host(1, 0, 0, "h3rr"))
    check([q["type"] for q in questions] == ["A", "AAAA", "HTTPS"] and all(q["channel"] == SYSTEM for q in questions), "the browser's questions about the name, not Python's and not example.org's")
    summary = asked_summary(questions, 100.0)
    check([a["type"] for a in summary] == ["A", "AAAA", "HTTPS"] and summary[0]["at_ms"] == 10.0 and summary[2]["answered_ms"] == 1.0, "the types with their time: %s" % summary)
    timing = timing_of(_entry("h3"))
    check(timing["nextHopProtocol"] == "h3" and timing["domainLookupStart"] == 2.0 and timing["responseStart"] == 20.0 and timing_of(None) is None and timing_of({"fetchStart": 5.0, "connectStart": 0})["connectStart"] is None,
          "the timings are relative to fetchStart, a 0 is not a time: %s" % timing)
    events = [{"label": "L", "event": "accept", "t": 10.0, "transport": "tcp"}, {"label": "L", "event": "attempt", "t": 10.1, "transport": "quic"},
              {"label": "L", "event": "handshake", "t": 10.5, "transport": "quic", "alpn": "h3", "host": "n.test", "port": 443}, {"label": "L", "event": "handshake", "t": 10.7, "transport": "tcp", "alpn": "h2", "host": "n.test", "port": 443},
              {"label": "L", "event": "request", "t": 10.6, "transport": "quic", "alpn": "h3", "host": "n.test", "path": "/family", "port": 443},
              {"label": "L", "event": "hello", "t": 10.05, "sni": PUBLIC_NAME, "ech": record["ech"], "complete": True}, {"label": "L", "event": "hello", "t": 10.4, "sni": "n.test", "ech": None, "complete": True},
              {"label": "other", "event": "handshake", "t": 9.0, "transport": "tcp", "alpn": "h2", "host": "x", "port": 443}]
    seen = site_summary(events, "L", 10.0)
    check(seen["first_handshake"]["transport"] == "quic" and seen["first_handshake"]["at_ms"] == 500.0 and seen["first_request"]["alpn"] == "h3" and seen["accepts"] == 1 and seen["quic_attempts"] == 1
          and [h["class"] for h in seen["hellos"]] == ["record", "absent"], "the site's summary: %s" % seen)

    # the verdict on a healthy run, and the table
    verdict = judge(_readings(), _records(), BUILD_2022, 20348, SERVERS_OK, C1_OK)
    check(verdict["exit"] == EXIT_VALID and verdict["valid"], "a healthy run is valid: %s %s" % (verdict["invalid"], verdict["unmeasured"]))
    check(len(verdict["rows"]) == 12 and len(verdict["cells"]) == 36 and all(c["status"] == "measured" for c in verdict["cells"].values()), "12 rows, 36 cells, all measured")
    rows = {(r["mode"], r["he"], r["gesture"]): r for r in verdict["rows"]}
    row = rows[(3, 1, "h3rr-slow")]
    check(row["asked"] == "A(doh) AAAA(doh) HTTPS(doh)" and row["next_hop"] == "h2" and row["site"] == "tcp/h2:443" and row["outcome"] == LOADED and row["force_wait"] == "yes (caps 400000; HE bit off)" and row["activated"] == "0" and row["lookup65"] == "3",
          "a row holds the texts of its rounds: %s" % row)
    check(rows[(0, 0, "h3rr-slow")]["when"] == "A 10ms, AAAA 10ms, HTTPS 20ms (answered in 500ms)" and rows[(0, 0, "h3rr")]["when"].endswith("(answered in 1ms)"), "the answer of the slow name took 500 ms, the others 1: %s" % rows[(0, 0, "h3rr-slow")]["when"])
    check(rows[(0, 0, "ech")]["ech"] == "GREASE" and rows[(0, 0, "h3rr")]["times"] == "dns 2-5; connect 5-10; tls 7; request 12; response 20; total 500", "ECH class and times: %s" % rows[(0, 0, "h3rr")]["times"])
    table = render_table(verdict["rows"])
    check(len(table.splitlines()) == 14 and "| mode 3 (lab DoH), HE on | h3rr-slow | 3/3 |" in table, "the table renders: 12 rows and a header")
    check(merge_rounds(["h2", "h2", "h2"]) == "h2" and merge_rounds(["h2", "h3", "h2"]) == "h2 / h3 / h2" and median_text([1, None, 3]) == "2" and median_text([None]) == "-", "merging and medians")
    differing = _readings()
    for entry in differing:
        if entry["round"] == 2 and entry["gesture"] == "h3rr" and (entry["mode"], entry["he"]) == (0, 0):
            entry["page"] = {"timing": timing_of(_entry("h3")), "body": "{}"}
    rows2 = {(r["mode"], r["he"], r["gesture"]): r for r in judge(differing, _records(), BUILD_2022, 20348, SERVERS_OK, C1_OK)["rows"]}
    check(rows2[(0, 0, "h3rr")]["next_hop"] in ("h2 / h3 / h2", "h2 / h2 / h3", "h3 / h2 / h2"), "rounds that differ are all shown: %s" % rows2[(0, 0, "h3rr")]["next_hop"])

    # exit 1: empty DNS log, the DoH of a mode-3 arm never asked, the build is not the image's, a server on IPv6, a note
    verdict = judge(_readings(), [], BUILD_2022, 20348, SERVERS_OK, C1_OK)
    check(verdict["exit"] == EXIT_INVALID and any("DNS log is empty" in r for r in verdict["invalid"]), "an empty DNS log is not valid")
    check(all(row[key] == NOT_MEASURED for row in verdict["rows"] for key in ("asked", "next_hop", "outcome")), "the cells of an empty log are n/m, never 'none'")
    verdict = judge(_readings(), _records(skip_doh_in_arm=(3, 1)), BUILD_2022, 20348, SERVERS_OK, C1_OK)
    check(verdict["exit"] == EXIT_INVALID and any("mode 3 (lab DoH), HE on: the DoH never received a question" in r for r in verdict["invalid"]), "a mode-3 arm whose DoH was never asked is not valid: %s" % verdict["invalid"])
    check(not any("HE off" in r and "never received" in r for r in verdict["invalid"]), "the other mode-3 arm is not blamed")
    verdict = judge(_readings(), _records(), dict(BUILD_2022, RtlGetVersion={"major": 10, "minor": 0, "build": 26100}), 20348, SERVERS_OK, C1_OK)
    check(verdict["exit"] == EXIT_INVALID and any("RtlGetVersion says build 26100" in r for r in verdict["invalid"]), "a kernel that is not the image's is not valid")
    check(judge(_readings(), _records(), None, 20348, SERVERS_OK, C1_OK)["exit"] == EXIT_INVALID and judge(_readings(), _records(), BUILD_2022, 26100, SERVERS_OK, C1_OK)["exit"] == EXIT_INVALID, "no build, or the other image's build, is not valid")
    check(judge(_readings(), _records(), BUILD_2022, 20348, dict(SERVERS_OK, doh=["2001:db8::53"]), C1_OK)["exit"] == EXIT_INVALID and judge(_readings(), _records(), BUILD_2022, 20348, SERVERS_OK, C1_OK, ["a proxy"])["exit"] == EXIT_INVALID,
          "a DoH on IPv6 and a note are not valid")

    # exit 2: a reading that did not run, a mode that is not the arm's, no question about the name, mode 3 with no DoH question, no C1, servers that did not start
    verdict = judge(_readings(ran=False), _records(), BUILD_2022, 20348, SERVERS_OK, C1_OK)
    check(verdict["exit"] == EXIT_UNMEASURED and any("did not start" in r for r in verdict["unmeasured"]) and all(row["asked"] == NOT_MEASURED for row in verdict["rows"]), "readings that did not run are not measured")
    wrong_mode = _readings()
    wrong_mode[0]["mode_in_use"] = {"value": 3 if wrong_mode[0]["mode"] == 0 else 0, "source": "chrome Services.dns.currentTrrMode", "log_changes": []}
    verdict = judge(wrong_mode, _records(), BUILD_2022, 20348, SERVERS_OK, C1_OK)
    check(verdict["exit"] == EXIT_UNMEASURED and any("not the arm's" in r for r in verdict["unmeasured"]) and verdict["cells"][wrong_mode[0]["label"]]["status"] == "not measured", "a reading whose mode is not the arm's is n/m")
    check(column_asked(verdict["cells"][wrong_mode[0]["label"]]) == NOT_MEASURED, "its cell says n/m")
    unproved = _readings()
    unproved[0]["mode_in_use"] = {"value": None, "source": "no chrome value and no log", "log_changes": []}
    check(judge(unproved, _records(), BUILD_2022, 20348, SERVERS_OK, C1_OK)["exit"] == EXIT_UNMEASURED, "a mode that could not be proved is n/m")
    one_label = _readings()[0]["label"]
    fewer = [r for r in _records() if not (r["label"] == one_label and r["actor"] == FIREFOX and host_of(r["name"]) == _readings()[0]["host"])]
    verdict = judge(_readings(), fewer, BUILD_2022, 20348, SERVERS_OK, C1_OK)
    check(verdict["exit"] == EXIT_UNMEASURED and any("no question about" in r for r in verdict["unmeasured"]), "a reading with no question about its name is n/m")
    only_system = [dict(r, transport="udp") if r["label"] == reading_label(1, 3, 0, "h3rr") or r["label"] == reading_label(1, 3, 0, "h3rr-slow") else r for r in _records()]
    verdict = judge(_readings(), only_system, BUILD_2022, 20348, SERVERS_OK, C1_OK)
    check(verdict["exit"] == EXIT_UNMEASURED and any("mode 3: no question about" in r for r in verdict["unmeasured"]), "a mode-3 reading with no DoH question is n/m (the arm itself is not blamed)")
    check(judge(_readings(), _records(), BUILD_2022, 20348, SERVERS_OK, None)["exit"] == EXIT_UNMEASURED and judge(_readings(), _records(), BUILD_2022, 20348, SERVERS_OK, {"error": "boom"})["exit"] == EXIT_UNMEASURED, "no C1 is n/m")
    check(judge(_readings(), _records(), BUILD_2022, 20348, {"dns": [], "doh": [], "site": None}, C1_OK)["exit"] == EXIT_UNMEASURED, "servers that did not start are not measured")
    check(judge(_readings(), _records(), None, None, SERVERS_OK, C1_OK)["exit"] == EXIT_VALID, "without an expected build the build is not judged")

    # a reading with no log is valid, its log facts are n/m and it is listed; with the log but no transaction the facts of the transaction are n/m
    verdict = judge(_readings(log=False), _records(), BUILD_2022, 20348, SERVERS_OK, C1_OK)
    rows = {(r["mode"], r["he"], r["gesture"]): r for r in verdict["rows"]}
    check(verdict["exit"] == EXIT_VALID and rows[(0, 0, "h3rr")]["force_wait"] == NOT_MEASURED and rows[(0, 0, "h3rr")]["lookup65"] == NOT_MEASURED and len(verdict["no_log"]) == 36 and rows[(0, 0, "h3rr")]["asked"] != NOT_MEASURED,
          "no log: the log facts are n/m, the rest is read")
    without = _readings()
    without[0]["log"] = dict(without[0]["log"], transaction=None, lookup65=None)
    verdict = judge(without, _records(), BUILD_2022, 20348, SERVERS_OK, C1_OK)
    check(verdict["exit"] == EXIT_VALID and column_force_wait(verdict["cells"][without[0]["label"]]) == NOT_MEASURED and column_lookup65(verdict["cells"][without[0]["label"]]) == "no type-65 lookup in the log"
          and any("no transaction" in n for n in verdict["log_notes"]), "a log with no transaction: n/m and a note")

    # the summary: verdict, build, C1, C2, notes
    c2 = build_c2(_readings())
    check(set(c2) == {"m0-he0", "m0-he1", "m3-he0", "m3-he1"} and c2["m0-he0"]["reading"] == reading_label(1, 0, 0, "h3rr") and isinstance(c2["m0-he0"]["chrome"], dict), "C2 is read from the first reading of each arm: %s" % list(c2["m0-he0"]))
    nochrome = _readings()
    for entry in nochrome:
        entry["chrome"] = {"error": "the chrome context is not allowed"}
    check("n/m: the chrome context is not allowed" in build_c2(nochrome)["m3-he1"]["chrome"], "no chrome: n/m with the reason")
    text = render_summary(judge(_readings(), _records(), BUILD_2022, 20348, SERVERS_OK, C1_OK), BUILD_2022, C1_OK, c2, {"firefox": "159.0"})
    check("**valid**" in text and "build 20348.4000 (registry)" in text and "RtlGetVersion 10.0.20348" in text and "C1: DnsQuery_A" in text and "C2:" in text and "sends no Alt-Svc" in text and text.count("**mode ") == 4, "the summary says it all")
    text = render_summary(judge(_readings(), [], BUILD_2022, 20348, SERVERS_OK, None), BUILD_2022, None, build_c2(_readings()), {})
    check("NOT VALID" in text and "C1: n/m (it did not run)" in text, "the summary of a measurement that is not valid")
    print("selftest: %d checks passed" % checks)
    return 0


# ---------------------------------------------------------------------------------------------------------------------------------------------- the lab (needs the wrapper's tests and a Windows runner)

#: What this file takes from the lab of the dual-stack matrix and the DoH tests; ``check_lab_names`` proves every one exists.
LAB_NAMES = {
    "_dualstack_lab": ("WindowsLab", "LabError", "powershell", "run", "find_devcon", "SITE4", "DNS4", "DNS_PORT", "ZONE_SUFFIX", "ADAPTER_ALIAS", "connectivity_host_names", "LOOPBACK_HARDWARE_ID", "kill_tree",
                       "client_of_source"),
    "_dualstack_dns": ("ZoneServer", "build_zone", "parse", "answer", "encode_https", "SVC_PARAM_NAMES", "Query"),
    "_dualstack_services": ("connectivity_zone", "LabAuthority", "LabDoh", "SiteServer", "open_sockets", "_TcpService", "_message_of", "EXAMPLE_HOST", "HTTPS_CHECK_HOST", "FAMILY_PATH"),
    "_dualstack_cells": ("CellRetailSession", "side_prefs", "RETAIL_RESTORED_PREFS", "prepare_trust_model"),
    "_doh_servers": ("DOH_HOST", "DOH_PATH", "encode_query"),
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
    """The names of ``LAB_NAMES`` the lab does not have, and the facts the hunt relies on that are not true of it: empty when all is as this file expects."""
    import inspect

    load_lab(wrapper)
    missing = ["%s.%s" % (module, attr) for module, attrs in LAB_NAMES.items() for attr in attrs if not hasattr(MODULES[module], attr)]
    missing += ["WindowsLab.%s" % m for m in WINDOWS_LAB_METHODS if not hasattr(MODULES["_dualstack_lab"].WindowsLab, m)]
    if missing:
        return missing
    lab, dns, services, cells = MODULES["_dualstack_lab"], MODULES["_dualstack_dns"], MODULES["_dualstack_services"], MODULES["_dualstack_cells"]
    if "trust_model" not in inspect.signature(cells.CellRetailSession.__init__).parameters:
        missing.append("_dualstack_cells.CellRetailSession takes no trust_model (the roots of the lab cannot be in the profile before the start)")
    if len(inspect.signature(services.LabDoh.__init__).parameters) != 3:
        missing.append("_dualstack_services.LabDoh is not LabDoh(zone, record)")
    if list(inspect.signature(dns.ZoneServer.__init__).parameters)[1:] != ["binds", "port", "zone", "log", "namespace"]:
        missing.append("_dualstack_dns.ZoneServer is not ZoneServer(binds, port, zone, log, namespace)")
    for method in ("_serve", "_tag", "_udp_loop", "_begin", "_serve_nothing", "_send_datagram"):
        if not hasattr(dns.ZoneServer, method):
            missing.append("_dualstack_dns.ZoneServer has no %s (the hunt's slow DNS overrides the way it serves)" % method)
    if services.SiteServer.__init__.__code__.co_varnames[:8] != ("self", "name", "sockets", "certificate", "key", "record", "failed", "quic_idle_timeout"):
        missing.append("_dualstack_services.SiteServer is not SiteServer(name, sockets, certificate, key, record, failed, quic_idle_timeout)")
    if "\"alt-svc\"" not in inspect.getsource(services.SiteServer._answer):
        missing.append("_dualstack_services.SiteServer._answer no longer sends an alt-svc header: the hunt's subclass that takes it out is not needed any more, look again")
    if set(services.connectivity_zone().get(services.HTTPS_CHECK_HOST, {})) < {"A", "HTTPS"} or services.HTTPS_CHECK_HOST != CONNECTIVITY_CHECK_NAME:
        missing.append("the connectivity check name is not %s with an HTTPS record" % CONNECTIVITY_CHECK_NAME)
    if lab.ZONE_SUFFIX != ".test":
        missing.append("the policy rule's suffix is %s, not .test" % lab.ZONE_SUFFIX)
    return missing


def install_ech_encoder() -> None:
    """Puts ``encode_https_with_ech`` in the place of the lab's ``encode_https`` (the zone server and the DoH both call it through ``_dualstack_dns._rdata``), in this process only; the wrapper's file is not changed."""
    dns = MODULES["_dualstack_dns"]
    MODULES.setdefault("_original_encode_https", dns.encode_https)
    dns.encode_https = encode_https_with_ech


def make_slow_zone_class() -> Any:
    """``ZoneServer`` that stamps each question with the reading that is current when it ARRIVES, and answers the type-65 question of the names in ``slow_names`` after ``delay`` seconds without holding up the others (the lab's
    UDP loop answers one packet at a time, so the wait goes in a thread of its own; the lab's loop also lets a late answer go to the next packet's peer, so the loop is the hunt's own)."""
    dns = MODULES["_dualstack_dns"]

    class SlowZone(dns.ZoneServer):
        def __init__(self, binds: Sequence[str], port: int, zone: Dict[str, Dict[str, List[str]]], recorder: "Recorder", namespace: str, slow_names: Sequence[str], delay: float) -> None:
            super().__init__(binds, port, zone, recorder, namespace)
            self.recorder, self.slow_names, self.delay = recorder, frozenset(slow_names), delay

        def _wait_of(self, packet: bytes) -> float:
            query = dns.parse(packet)
            return self.delay if query is not None and query.qtype == HTTPS_TYPE and query.name in self.slow_names else 0.0

        def _tag(self, query: Any) -> Dict[str, object]:
            return {"scope": getattr(self._local, "scope", None)}

        def _serve(self, exchange: Any, packet: bytes, source: str, over_tcp: bool, send: Callable[[bytes], None]) -> bool:
            scope, wait = dict(self.recorder.current), self._wait_of(packet)

            def go() -> bool:
                self._local.scope = scope
                return dns.ZoneServer._serve(self, exchange, packet, source, over_tcp, send)

            if wait <= 0:
                return go()
            if over_tcp:
                time.sleep(wait)
                return go()
            threading.Thread(target=lambda: (time.sleep(wait), go()), daemon=True).start()
            return True

        def _udp_loop(self, sock: socket.socket) -> None:
            while not self._closing.is_set():
                try:
                    packet, peer = sock.recvfrom(4096)
                except ConnectionResetError:
                    continue
                except OSError:
                    return
                exchange = self._begin()
                if self._closing.is_set() or peer is None:
                    self._serve_nothing(exchange)
                    return
                self._serve(exchange, packet, peer[0], False, (lambda to, via: lambda response: self._send_datagram(via, response, to))(peer, sock))

    return SlowZone


def make_doh_class() -> Any:
    """``LabDoh`` that holds the answer to the type-65 question of the names in ``slow_names`` for ``delay`` seconds (the lab's DoH over h2 holds each answer on its own, so the A and AAAA of the name are not held)."""
    dns, services = MODULES["_dualstack_dns"], MODULES["_dualstack_services"]

    class HuntDoh(services.LabDoh):
        slow_names: frozenset = frozenset()
        delay: float = 0.0

        def _answer(self, via: str, method: str, target: str, content_type: str, body: bytes) -> Any:
            reply = super()._answer(via, method, target, content_type, body)
            if reply.status != 200:
                return reply
            query = dns.parse(services._message_of(method, target, body))
            if query is not None and query.qtype == HTTPS_TYPE and query.name in self.slow_names:
                return reply._replace(delay=self.delay)
            return reply

    return HuntDoh


def peek_client_hello(connection: socket.socket, limit: float = 5.0) -> Optional[Dict[str, Any]]:
    """The ClientHello a connection has sent, read with MSG_PEEK (nothing is taken off the socket: the TLS handshake that follows sees all of it); waits until the whole record is there, with a limit."""
    deadline = time.monotonic() + limit
    data = b""
    while True:
        try:
            data = connection.recv(16384 + 5, socket.MSG_PEEK)
        except OSError:
            return None
        need = needed_length(data)
        if (need is not None and len(data) >= need) or time.monotonic() > deadline or (data and need is None and len(data) >= 5):
            break
        time.sleep(0.01)
    return parse_client_hello(data)


def make_site_class() -> Any:
    """The lab's ``SiteServer`` with two changes: it sends NO Alt-Svc (the header is taken out of every answer), and every TCP connection's ClientHello is read with MSG_PEEK before the handshake and recorded (``hello``)."""
    services = MODULES["_dualstack_services"]

    class HuntSite(services.SiteServer):
        def _answer(self, target: str, family: int, protocol: str, peer: str, transport: str, alpn: str, host: str, conn: Optional[int] = None) -> Any:
            status, body, headers = super()._answer(target, family, protocol, peer, transport, alpn, host, conn)
            return status, body, [(k, v) for k, v in headers if k.lower() != "alt-svc"]

        def _serve_tcp(self, connection: socket.socket, peer: Tuple[Any, ...], track: Callable[[socket.socket], None], conn: int) -> None:
            try:
                hello = peek_client_hello(connection)
            except Exception as failure:      # noqa: BLE001  a hello that cannot be read is recorded, the connection goes on
                self._record({"service": self.name, "event": "hello", "transport": "tcp", "conn": conn, "port": self.port, "parsed": False, "error": "%s: %s" % (type(failure).__name__, failure)})
                hello = None
            else:
                self._record({"service": self.name, "event": "hello", "transport": "tcp", "conn": conn, "port": self.port, "parsed": hello is not None, **(hello or {})})
            super()._serve_tcp(connection, peer, track, conn)

    return HuntSite


def lab_selftest(wrapper: Path) -> int:
    """What ``selftest --wrapper`` adds: every name of the lab exists; the lab's own answer carries Alt-Svc and the hunt's does not; the zone encodes the ech record through the lab's DNS answer; the slow DNS holds only type 65 of its names."""
    checks = 0

    def check(condition: bool, what: str) -> None:
        nonlocal checks
        checks += 1
        if not condition:
            raise AssertionError("selftest (lab): " + what)

    missing = check_lab_names(wrapper)
    check(not missing, "the lab is not what this file expects: %s" % "; ".join(missing))
    dns, services, doh_servers = MODULES["_dualstack_dns"], MODULES["_dualstack_services"], MODULES["_doh_servers"]

    # Alt-Svc: the lab's SiteServer sends it on /family, the hunt's subclass does not, and the rest of the answer is the same
    site_class = make_site_class()
    stub = object.__new__(site_class)
    stub.name, stub.port, stub.alt_svc, stub._record = "hunt", SITE_PORT, 'h3=":%d"' % SITE_PORT, lambda record: None
    lab_answer = services.SiteServer._answer(stub, services.FAMILY_PATH, 4, "h2", "198.51.100.1", "tcp", "h2", "n.test")
    hunt_answer = site_class._answer(stub, services.FAMILY_PATH, 4, "h2", "198.51.100.1", "tcp", "h2", "n.test")
    check(any(k.lower() == "alt-svc" for k, _v in lab_answer[2]), "the lab's SiteServer sends Alt-Svc on /family (so the subclass takes away something real)")
    check(not any(k.lower() == "alt-svc" for k, _v in hunt_answer[2]) and hunt_answer[:2] == lab_answer[:2] and len(hunt_answer[2]) == len(lab_answer[2]) - 1, "the hunt's site sends no Alt-Svc and nothing else changes: %s" % hunt_answer[2])
    page = site_class._answer(stub, services.PRECONNECT_PATH, 4, "h2", "198.51.100.1", "tcp", "h2", "n.test")
    check(not any(k.lower() == "alt-svc" for k, _v in page[2]), "no Alt-Svc on /preconnect either")

    # the zone: the ech record through the lab's own DNS answer (the encoder is the hunt's)
    original = dns.encode_https
    try:
        install_ech_encoder()
        zone = dns.build_zone({reading_host(1, 0, 0, "ech"): {"A": ["198.51.100.65"], "HTTPS": [https_record_text("ech", "198.51.100.65")]}, reading_host(1, 0, 0, "h3rr"): {"A": ["198.51.100.65"], "HTTPS": [https_record_text("h3rr", "198.51.100.65")]}})
        query = dns.parse(doh_servers.encode_query(reading_host(1, 0, 0, "ech"), HTTPS_TYPE))
        message = dns.answer(query, zone)
        counts = struct.unpack(">HHHHHH", message[:12])
        at = 12 + len(query.question)
        _pointer, kind, _class, _ttl, length = struct.unpack(">HHHIH", message[at:at + 12])
        data = message[at + 12:at + 12 + length]
        check(counts[3] == 1 and kind == HTTPS_TYPE, "the DNS answer to the type-65 question has one HTTPS record: %s" % (counts,))
        check(data == encode_https_with_ech(https_record_text("ech", "198.51.100.65")) and struct.pack(">HH", 5, len(build_ech_config_list())) + build_ech_config_list() in data, "the answer holds the ech parameter, key 5, with the ECHConfigList")
        plain = "1 . alpn=h3,h2 ipv4hint=198.51.100.65"
        check(encode_https_with_ech(plain) == MODULES.get("_original_encode_https", original)(plain), "for a record with no ech the hunt's encoder writes what the lab's writes")
        check(dns.encode_https is encode_https_with_ech, "the lab's function is replaced in this process")
    finally:
        dns.encode_https = original

    # the slow DNS holds the type 65 of its names only (the pure part of the decision)
    slow_class = make_slow_zone_class()
    server = object.__new__(slow_class)
    server.slow_names, server.delay = frozenset({"a.h3rr-slow.test"}), SLOW_DELAY_S
    check(server._wait_of(doh_servers.encode_query("a.h3rr-slow.test", HTTPS_TYPE)) == SLOW_DELAY_S and server._wait_of(doh_servers.encode_query("a.h3rr-slow.test", 1)) == 0.0
          and server._wait_of(doh_servers.encode_query("b.h3rr.test", HTTPS_TYPE)) == 0.0 and server._wait_of(b"garbage") == 0.0, "only the type-65 question of a slow name waits")
    print("selftest (lab): %d checks passed" % checks)
    return 0


# ---------------------------------------------------------------------------------------------------------------------------------------------- the machine

PAGELOAD_MS = 30000
CONNECTIVITY_LIMIT_S = 15.0
SETTLE_S = 1.0
DEFAULT_BUDGET_S = 2400.0


def q(text: str) -> str:
    """A PowerShell single-quoted string."""
    return "'" + str(text).replace("'", "''") + "'"


def ps(script: str, check: bool = True, timeout: float = 180.0) -> Any:
    return MODULES["_dualstack_lab"].powershell(script, check=check, timeout=timeout)


def ps_json(script: str, timeout: float = 180.0) -> Any:
    done = ps(script, timeout=timeout)
    text = done.stdout.strip()
    return json.loads(text) if text else None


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


def build_info() -> Dict[str, Any]:
    """The build of the machine: from the registry (``CurrentBuildNumber``, ``UBR``, ``ProductName``, ``DisplayVersion``) and from ``RtlGetVersion`` through ctypes (the kernel's own answer)."""
    import ctypes
    import winreg

    out: Dict[str, Any] = {"registry": {}, "RtlGetVersion": {}}
    with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r"SOFTWARE\Microsoft\Windows NT\CurrentVersion") as key:
        for name in ("CurrentBuildNumber", "UBR", "ProductName", "DisplayVersion"):
            try:
                out["registry"][name] = winreg.QueryValueEx(key, name)[0]
            except OSError:
                out["registry"][name] = None

    class VersionInfo(ctypes.Structure):
        _fields_ = [("dwOSVersionInfoSize", ctypes.c_ulong), ("dwMajorVersion", ctypes.c_ulong), ("dwMinorVersion", ctypes.c_ulong), ("dwBuildNumber", ctypes.c_ulong), ("dwPlatformId", ctypes.c_ulong),
                    ("szCSDVersion", ctypes.c_wchar * 128)]

    info = VersionInfo()
    info.dwOSVersionInfoSize = ctypes.sizeof(VersionInfo)
    status = ctypes.WinDLL("ntdll").RtlGetVersion(ctypes.byref(info))
    out["RtlGetVersion"] = {"status": int(status), "major": int(info.dwMajorVersion), "minor": int(info.dwMinorVersion), "build": int(info.dwBuildNumber)}
    return out


class Recorder:
    """The ``log`` of the lab's DNS and of the DoH: every question gets the time (when it ARRIVED, for the DNS), the reading that was current when it arrived and who asked; one line of ``dns-log.jsonl`` each, written at once."""

    def __init__(self, path: Path) -> None:
        path.parent.mkdir(parents=True, exist_ok=True)
        self._file = open(path, "w", encoding="utf-8")
        self._lock = threading.Lock()
        self.records: List[Dict[str, Any]] = []
        self.current: Dict[str, Any] = {}

    def __call__(self, record: Dict[str, Any]) -> None:
        with self._lock:
            now = time.time()
            scope = record.pop("scope", None) or self.current
            stamped = dict(record, t=round(float(record.get("arrived_wall") or now), 3), label=scope.get("label"), actor=scope.get("actor"), round=scope.get("round"), mode=scope.get("mode"), he=scope.get("he"),
                           gesture=scope.get("gesture"))
            self.records.append(stamped)
            self._file.write(json.dumps(stamped, sort_keys=True) + "\n")
            self._file.flush()

    def doh(self, record: Dict[str, Any]) -> None:
        """The ``record`` callback of the lab's DoH: its question, with the transport ``doh``."""
        self({"name": record.get("name"), "type": record.get("type"), "transport": "doh", "family": record.get("family"), "method": record.get("method")})

    def scope(self, label: str, actor: str, **extra: Any) -> "_Scope":
        return _Scope(self, dict({"label": label, "actor": actor}, **extra))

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


class SiteLog:
    """The record of the site (``SiteServer``'s events and the hunt's ``hello``): each event with its time and the reading that is current; one line of ``site-log.jsonl`` each."""

    def __init__(self, path: Path, recorder: Recorder) -> None:
        self._file = open(path, "w", encoding="utf-8")
        self._lock = threading.Lock()
        self.events: List[Dict[str, Any]] = []
        self.failures: List[str] = []
        self._recorder = recorder

    def __call__(self, record: Dict[str, Any]) -> None:
        with self._lock:
            stamped = dict(record, t=round(time.time(), 3), label=self._recorder.current.get("label"))
            self.events.append(stamped)
            self._file.write(json.dumps(stamped, sort_keys=True, default=str) + "\n")
            self._file.flush()

    def failed(self, service: str, failure: BaseException) -> None:
        with self._lock:
            self.failures.append("%s: %s: %s" % (service, type(failure).__name__, failure))

    def snapshot(self) -> List[Dict[str, Any]]:
        with self._lock:
            return list(self.events)

    def close(self) -> None:
        self._file.close()


class Doh:
    """The lab's DoH on an IPv4 address of the adapter: ``HuntDoh`` (RFC 8484 over h2) answering from ``zone``, with a certificate of the lab's CA for ``doh.gateway.test``, every question recorded with the transport ``doh``."""

    def __init__(self, authority: Any, zone: Dict[str, Dict[str, List[str]]], recorder: Recorder, address: str, slow_names: Sequence[str], delay: float) -> None:
        services, doh_servers = MODULES["_dualstack_services"], MODULES["_doh_servers"]
        self.address, self.host, self.path = address, doh_servers.DOH_HOST, doh_servers.DOH_PATH
        self.failures: List[Tuple[str, BaseException]] = []
        self.server = make_doh_class()(zone, recorder.doh)
        self.server.slow_names, self.server.delay = frozenset(slow_names), delay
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
    """The Windows machine of the run: the lab adapter with IPv4 addresses only and the policy rule that sends ``.test`` and the connectivity names to the lab's DNS. No state is changed afterwards."""

    def __init__(self) -> None:
        self.lab = MODULES["_dualstack_lab"]
        self.windows = self.lab.WindowsLab(online)
        self.notes: List[str] = []

    def build(self) -> None:
        lab = self.lab
        import ctypes

        if not ctypes.windll.shell32.IsUserAnAdmin():
            raise lab.LabError("the lab needs an administrator (devcon installs a device, the policy rule is machine-wide)")
        devcon = lab.find_devcon()
        if devcon is None:
            raise lab.LabError("devcon.exe not found on this image (the lab's loopback adapter cannot be made)")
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
        lines = ["Set-NetIPInterface -InterfaceAlias %s -AddressFamily IPv4 -Dhcp Disabled -DadTransmits 0" % q(lab.ADAPTER_ALIAS)]
        lines += ["New-NetIPAddress -InterfaceAlias %s -IPAddress %s -PrefixLength 32 | Out-Null" % (q(lab.ADAPTER_ALIAS), q(a)) for a in wanted]
        ps("; ".join(lines))
        state: List[str] = []

        def preferred() -> bool:
            state.append(ps("Get-NetIPAddress -AddressFamily IPv4 -InterfaceAlias %s | ForEach-Object { '{0} {1}' -f $_.IPAddress, [string]$_.AddressState }" % q(lab.ADAPTER_ALIAS), check=False).stdout)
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

    def system_facts(self) -> Dict[str, Any]:
        facts = ps_json("ConvertTo-Json -Compress @{caption=[string](Get-CimInstance Win32_OperatingSystem).Caption; version=[string](Get-CimInstance Win32_OperatingSystem).Version; build=[string](Get-CimInstance Win32_OperatingSystem).BuildNumber; "
                        "proxyEnable=[string](Get-ItemProperty 'HKCU:\\Software\\Microsoft\\Windows\\CurrentVersion\\Internet Settings' -ErrorAction SilentlyContinue).ProxyEnable; "
                        "winhttp=(netsh winhttp show proxy | Out-String).Trim()}") or {}
        facts["platform"] = sys.platform
        if str(facts.get("proxyEnable") or "0") not in ("", "0"):
            self.notes.append("the machine has a system proxy (ProxyEnable=%s): the run is not 'no proxy'" % facts.get("proxyEnable"))
        return facts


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


# ---------------------------------------------------------------------------------------------------------------------------------------------- the controls

def dnsquery(name: str, wtype: int) -> Dict[str, Any]:
    """``DnsQuery_A(name, wtype, DNS_QUERY_STANDARD, NULL, &result, NULL)`` of dnsapi.dll, the call Firefox makes (netwerk/dns/PlatformDNSWin.cpp:47-49): the status, and the records it returned (name, ``wType``, data length)."""
    import ctypes

    class DnsRecord(ctypes.Structure):
        _fields_ = [("pNext", ctypes.c_void_p), ("pName", ctypes.c_char_p), ("wType", ctypes.c_uint16), ("wDataLength", ctypes.c_uint16), ("Flags", ctypes.c_uint32), ("dwTtl", ctypes.c_uint32), ("dwReserved", ctypes.c_uint32)]

    api = ctypes.WinDLL("dnsapi")
    api.DnsQuery_A.argtypes = [ctypes.c_char_p, ctypes.c_uint16, ctypes.c_uint32, ctypes.c_void_p, ctypes.POINTER(ctypes.c_void_p), ctypes.c_void_p]
    api.DnsQuery_A.restype = ctypes.c_long
    api.DnsRecordListFree.argtypes = [ctypes.c_void_p, ctypes.c_int]
    api.DnsRecordListFree.restype = None
    result = ctypes.c_void_p()
    status = int(api.DnsQuery_A(name.encode("ascii"), wtype, 0, None, ctypes.byref(result), None))
    records: List[Dict[str, Any]] = []
    pointer = result.value
    try:
        while pointer:
            record = DnsRecord.from_address(pointer)
            records.append({"wType": int(record.wType), "name": (record.pName or b"").decode("ascii", "replace"), "dataLength": int(record.wDataLength)})
            pointer = record.pNext
    finally:
        if result.value:
            api.DnsRecordListFree(result, 1)      # DnsFreeRecordList
    try:
        text = ctypes.FormatError(status) if status else "ok"
    except OSError:
        text = "error %d" % status
    return {"wType": wtype, "status": status, "status_text": text.strip(), "count": len(records), "records": records}


def run_c1(run: "Run", name: str) -> Dict[str, Any]:
    """C1: ``DnsQuery_A`` for ``name`` with type 65 then type 1 from Python, and whether the lab's DNS saw the questions (actor python)."""
    try:
        flush_dns()
        with run.recorder.scope("c1", PYTHON):
            queries = [dnsquery(name, HTTPS_TYPE), dnsquery(name, 1)]
        if run.dns is not None:
            run.dns.flush()
    except Exception as failure:      # noqa: BLE001  a control that cannot run is n/m, with its words
        return {"error": "%s: %s" % (type(failure).__name__, str(failure)[:300])}
    saw: Dict[str, int] = {}
    for r in run.recorder.snapshot():
        if r.get("label") == "c1" and r.get("actor") == PYTHON and host_of(str(r.get("name"))) == name:
            saw[str(r.get("type"))] = saw.get(str(r.get("type")), 0) + 1
    first = queries[0]
    if saw.get("HTTPS"):
        fact = "the question of type 65 reached the lab's DNS (DnsQuery_A status %d, %d records)" % (first["status"], first["count"])
    else:
        fact = "the question of type 65 did NOT reach the lab's DNS (DnsQuery_A status %d, %d records): a fact of this image, not an error of the job" % (first["status"], first["count"])
    return {"name": name, "queries": queries, "lab_saw": saw, "fact": fact}


# ---------------------------------------------------------------------------------------------------------------------------------------------- the readings

NAV_EXPRESSION = ("(function () { const n = performance.getEntriesByType('navigation')[0]; return {url: document.documentURI, body: document.body ? document.body.innerText.slice(0, 200) : null, "
                  "entry: n ? {nextHopProtocol: n.nextHopProtocol, fetchStart: n.fetchStart, domainLookupStart: n.domainLookupStart, domainLookupEnd: n.domainLookupEnd, connectStart: n.connectStart, "
                  "connectEnd: n.connectEnd, secureConnectionStart: n.secureConnectionStart, requestStart: n.requestStart, responseStart: n.responseStart, responseEnd: n.responseEnd} : null}; })()")

#: Run in the chrome scope (Marionette): the default-branch value, the effective value and ``prefHasUserValue`` of the prefs asked, and the DNS service's current TRR mode and URI. The type constants are those of nsIPrefBranch.
CHROME_FACTS_JS = """
const [names] = arguments;
const out = {};
const branch = Services.prefs.getDefaultBranch("");
for (const name of names) {
  const type = Services.prefs.getPrefType(name);
  if (type === Services.prefs.PREF_INVALID) { out[name] = {type: "absent"}; continue; }
  try {
    let d = null;
    let e = null;
    if (type === Services.prefs.PREF_BOOL) {
      try { d = branch.getBoolPref(name); } catch (x) { d = null; }
      e = Services.prefs.getBoolPref(name);
    } else if (type === Services.prefs.PREF_INT) {
      try { d = branch.getIntPref(name); } catch (x) { d = null; }
      e = Services.prefs.getIntPref(name);
    } else {
      try { d = branch.getCharPref(name); } catch (x) { d = null; }
      e = Services.prefs.getCharPref(name);
    }
    out[name] = {type: type, default: d, effective: e, hasUserValue: Services.prefs.prefHasUserValue(name)};
  } catch (x) { out[name] = {error: String(x)}; }
}
let trr = null;
try { trr = {mode: Services.dns.currentTrrMode, uri: Services.dns.currentTrrURI}; } catch (x) { trr = {error: String(x)}; }
return JSON.stringify({prefs: out, trr: trr});
"""


def read_and_pack_logs(out: Path, label: str) -> Optional[Dict[str, str]]:
    """The texts of the logs of a reading (the file MOZ_LOG_FILE made, ``.moz_log`` added by Firefox, and the files of the other processes), keyed by file name; each file is then compressed (``.gz``) to keep the artifact
    small. None when there is no log."""
    files = [f for f in sorted(out.glob("moz-%s.log*" % label)) if f.suffix != ".gz"]
    if not files:
        return None
    texts: Dict[str, str] = {}
    for f in files:
        texts[f.name] = f.read_text(encoding="utf-8", errors="replace")
        with open(f, "rb") as source, gzip.open(str(f) + ".gz", "wb") as target:
            target.write(source.read())
        f.unlink()
    return texts


class Run:
    def __init__(self, wrapper: Path, out: Path, budget: float) -> None:
        self.wrapper, self.out, self.budget = wrapper, out, budget
        self.started = time.monotonic()
        self.recorder = Recorder(out / "dns-log.jsonl")
        self.site_log = SiteLog(out / "site-log.jsonl", self.recorder)
        self.machine: Optional[Machine] = None
        self.dns: Any = None
        self.doh: Optional[Doh] = None
        self.site: Any = None
        self.trust_model: Optional[Path] = None
        self.readings: List[Dict[str, Any]] = []
        self.info: Dict[str, Any] = {}

    def prefs(self, mode: int, he: int) -> Dict[str, Any]:
        """The prefs of the retail side of the lab (``side_prefs``), Happy Eyeballs as the arm says, and in mode 3 the DoH of the lab: ``network.trr.mode``, ``network.trr.uri``, ``network.trr.bootstrapAddr``. In mode 0 no
        ``network.trr.*`` pref."""
        cells, lab = MODULES["_dualstack_cells"], MODULES["_dualstack_lab"]
        extra: Dict[str, Any] = {"network.http.happy_eyeballs_enabled": bool(he)}
        if mode == 3:
            extra.update({"network.trr.mode": 3, "network.trr.uri": self.doh.uri if self.doh is not None else None, "network.trr.bootstrapAddr": lab.DNS4})
        return cells.side_prefs("retail", {"prefs": extra, "webrtc": None})

    def reading(self, round_number: int, mode: int, he: int, gesture: str) -> Dict[str, Any]:
        label, host = reading_label(round_number, mode, he, gesture), reading_host(round_number, mode, he, gesture)
        reading: Dict[str, Any] = {"round": round_number, "mode": mode, "he": he, "gesture": gesture, "label": label, "host": host, "ran": False, "outcome": None, "detail": None, "error": None, "seconds": None,
                                   "t0": None, "mode_in_use": None, "page": None, "site": None, "log": None, "chrome": None, "connectivity_seen": None}
        if time.monotonic() - self.started > self.budget:
            reading["error"] = "the time budget of %.0f s was spent before this reading" % self.budget
            return reading
        flush_dns()
        for variable, value in (("MOZ_LOG", MOZ_LOG_MODULES), ("MOZ_LOG_FILE", str(self.out / ("moz-%s.log" % label)))):
            os.environ[variable] = value
        began = time.monotonic()
        recorder = self.recorder
        try:
            with recorder.scope(label, FIREFOX, round=round_number, mode=mode, he=he, gesture=gesture):
                with MODULES["_dualstack_cells"].CellRetailSession(self.info["executable"], self.prefs(mode, he), {}, trust_model=self.trust_model) as session:
                    driver = MODULES["_retail_reference"].RetailDriver(session)
                    session.call("content", "WebDriver:SetTimeouts", {"pageLoad": PAGELOAD_MS})
                    example = MODULES["_dualstack_services"].EXAMPLE_HOST
                    reading["connectivity_seen"] = MODULES["_waits"].wait_until(
                        lambda: any(r.get("label") == label and r.get("actor") == FIREFOX and host_of(str(r.get("name"))) == example for r in recorder.snapshot()), CONNECTIVITY_LIMIT_S, lambda: time.sleep(0.2))
                    time.sleep(SETTLE_S)
                    reading["t0"] = time.time()
                    gesture_began = time.monotonic()
                    try:
                        driver.goto("https://%s/family" % host)
                        loaded, detail = True, ""
                    except (RuntimeError, OSError) as failure:      # Marionette answers a navigation that ended on an error page with an error that names it
                        loaded, detail = False, str(failure)[:400]
                    reading["seconds"] = round(time.monotonic() - gesture_began, 3)
                    reading["outcome"], reading["detail"], reading["ran"] = outcome_of(loaded, detail), detail, True
                    time.sleep(SETTLE_S)
                    try:
                        page = driver.eval(NAV_EXPRESSION)
                        reading["page"] = {"url": page.get("url"), "body": page.get("body"), "timing": timing_of(page.get("entry"))}
                    except Exception as failure:      # noqa: BLE001  the page could not be read (an error page): n/m with the reason
                        reading["page"] = None
                        reading["page_error"] = "%s: %s" % (type(failure).__name__, str(failure)[:200])
                    try:
                        reading["chrome"] = driver.chrome.script(CHROME_FACTS_JS, (list(C2_PREFS),))
                    except Exception as failure:      # noqa: BLE001  no chrome context: the facts that need it are n/m, with the reason
                        reading["chrome"] = {"error": "%s: %s" % (type(failure).__name__, str(failure)[:300])}
        except Exception as failure:      # noqa: BLE001  a browser that did not start or a session that broke: this reading is not measured, and says why
            reading["error"] = "%s: %s" % (type(failure).__name__, str(failure)[:300])
        reading["total_seconds"] = round(time.monotonic() - began, 1)
        for variable in ("MOZ_LOG", "MOZ_LOG_FILE"):
            os.environ.pop(variable, None)
        if self.dns is not None:
            try:
                self.dns.flush()
            except Exception as failure:      # noqa: BLE001  the questions that are not in the log yet are missing from this reading, which says so
                reading["dns_flush_error"] = "%s: %s" % (type(failure).__name__, str(failure)[:200])
        texts = read_and_pack_logs(self.out, label)
        if texts is not None:
            reading["log"] = parse_moz_files(texts, host)
            reading["mode_in_use"] = prove_mode(reading["log"]["trr_mode_changes"], (reading.get("chrome") or {}).get("trr") if not (reading.get("chrome") or {}).get("error") else None, True)
        elif reading["ran"]:
            reading["mode_in_use"] = prove_mode([], (reading.get("chrome") or {}).get("trr") if not (reading.get("chrome") or {}).get("error") else None, False)
        if reading["t0"] is not None:
            reading["site"] = site_summary(self.site_log.snapshot(), label, float(reading["t0"]))
        return reading


def environment_for_browser() -> List[str]:
    """No proxy: the variables a browser would read are taken out of this process's environment; returns the names taken out."""
    gone = [name for name in list(os.environ) if name.lower() in ("http_proxy", "https_proxy", "all_proxy", "ftp_proxy")]
    for name in gone:
        os.environ.pop(name, None)
    return gone


def write_result(run: Run, verdict: Dict[str, Any], build: Optional[Dict[str, Any]], c1: Optional[Dict[str, Any]], extra: Dict[str, Any]) -> None:
    records = run.recorder.snapshot()
    c2 = build_c2(run.readings)
    readings = []
    for reading in run.readings:
        cell = verdict["cells"].get(reading["label"], {})
        queries = [{k: r.get(k) for k in ("name", "type", "t", "transport", "answered_ms")} for r in records if r.get("label") == reading["label"] and r.get("actor") == FIREFOX]
        readings.append(dict(reading, status=cell.get("status"), why=cell.get("why"), notes=cell.get("notes"), asked=cell.get("asked"), queries=queries))
    other: Dict[str, int] = {}
    wanted = {r["host"] for r in run.readings} | {MODULES["_dualstack_services"].EXAMPLE_HOST, CONNECTIVITY_CHECK_NAME} if "_dualstack_services" in MODULES else set()
    for r in records:
        if r.get("actor") == FIREFOX and host_of(str(r.get("name"))) not in wanted:
            key = "%s %s via %s" % (host_of(str(r.get("name"))), r.get("type"), channel_of(r))
            other[key] = other.get(key, 0) + 1
    result = {"verdict": {k: verdict[k] for k in ("exit", "valid", "invalid", "unmeasured")}, "rows": verdict["rows"], "build": build, "c1": c1, "c2": c2, "environment": run.info.get("facts"), "firefox": run.info.get("firefox"),
              "prefs": {"%d-%d" % arm: run.prefs(*arm) for arm in ARMS} if "_dualstack_cells" in MODULES and run.doh is not None else None, "readings": readings,
              "site_failures": run.site_log.failures, "doh_failures": [(n, repr(f)) for n, f in (run.doh.failures if run.doh else [])], "unattributed_questions": sum(1 for r in records if not r.get("label")),
              "other_names_of_the_browser": other, "log_notes": verdict["log_notes"], "no_log": verdict["no_log"], **extra}
    (run.out / "result.json").write_text(json.dumps(result, indent=2, sort_keys=True, default=str) + "\n", encoding="utf-8")
    summary = render_summary(verdict, build, c1, c2, {"firefox": run.info.get("firefox")})
    if other:
        summary += "\nOther names the browser asked (start-up and connectivity checks, not read): %s.\n" % ", ".join("%s x%d" % item for item in sorted(other.items()))
    (run.out / "summary.md").write_text(summary, encoding="utf-8")
    print(summary, flush=True)
    target = os.environ.get("GITHUB_STEP_SUMMARY")
    if target:
        with open(target, "a", encoding="utf-8") as handle:
            handle.write(summary + "\n")


def write_early(out: Path, reasons: Sequence[str], build: Optional[Dict[str, Any]]) -> None:
    """result.json and summary.md of a run that stopped before the readings (the build is not the image's)."""
    (out / "result.json").write_text(json.dumps({"verdict": {"exit": EXIT_INVALID, "valid": False, "invalid": list(reasons), "unmeasured": []}, "build": build}, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    text = "## Retail Firefox 159: the HTTPS record of a site on Windows\n\nVerdict: **NOT VALID** (exit 1), no reading was made.\n\n" + "\n".join("- NOT VALID: %s" % r for r in reasons) + "\n"
    (out / "summary.md").write_text(text, encoding="utf-8")
    print(text, flush=True)
    target = os.environ.get("GITHUB_STEP_SUMMARY")
    if target:
        with open(target, "a", encoding="utf-8") as handle:
            handle.write(text + "\n")


def run_measurement(wrapper: Path, out: Path, budget: float, expected_build: Optional[int]) -> int:
    out.mkdir(parents=True, exist_ok=True)
    try:
        build: Optional[Dict[str, Any]] = build_info()
    except Exception as failure:      # noqa: BLE001  a machine whose build cannot be read is not the image
        build = None
        print("the build could not be read: %s: %s" % (type(failure).__name__, failure), file=sys.stderr)
    (out / "build.json").write_text(json.dumps(build, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    wrong = check_build(build, expected_build)
    if wrong:
        write_early(out, wrong, build)
        return EXIT_INVALID
    missing = check_lab_names(wrapper)
    if missing:
        print("the lab of the wrapper is not what this file expects: %s" % "; ".join(missing), file=sys.stderr)
        return EXIT_UNMEASURED
    install_ech_encoder()
    lab, dns, services, cells = MODULES["_dualstack_lab"], MODULES["_dualstack_dns"], MODULES["_dualstack_services"], MODULES["_dualstack_cells"]
    run = Run(wrapper, out, budget)
    fatal: Optional[str] = None
    c1: Optional[Dict[str, Any]] = None
    run.readings = [{"round": r, "mode": m, "he": h, "gesture": g, "label": reading_label(r, m, h, g), "host": reading_host(r, m, h, g), "ran": False, "outcome": None, "error": "not started"} for r, m, h, g in plan()]
    taken_out = environment_for_browser()
    work = Path(tempfile.mkdtemp(prefix="invpw-hunt-d7-"))
    try:
        executable = MODULES["_retail_reference"].retail_executable()
        run.info["executable"], run.info["firefox"] = executable, firefox_facts(executable)
        authority = services.LabAuthority(work / "ca")
        run.trust_model = cells.prepare_trust_model(executable, str(authority.bundle), work / "retail-trust-model")
        machine = run.machine = Machine()
        run.info["facts"] = machine.system_facts()
        run.info["facts"]["proxy_environment_variables_removed"] = taken_out
        machine.build()
        hosts = [r["host"] for r in run.readings]
        c1_name = "c1-probe.h3rr.test"
        extra: Dict[str, Dict[str, List[str]]] = {PUBLIC_NAME: {"A": [lab.SITE4]}, c1_name: {"A": [lab.SITE4], "HTTPS": [https_record_text("h3rr", lab.SITE4)]}, **services.connectivity_zone()}
        for r in run.readings:
            extra[r["host"]] = {"A": [lab.SITE4], "HTTPS": [https_record_text(r["gesture"], lab.SITE4)]}
        zone = dns.build_zone(extra)
        slow = [r["host"] for r in run.readings if r["gesture"] == "h3rr-slow"]
        run.dns = make_slow_zone_class()([lab.DNS4], lab.DNS_PORT, zone, run.recorder, "d7-native-https", slow, SLOW_DELAY_S)
        run.dns.start()
        run.doh = Doh(authority, zone, run.recorder, lab.DNS4, slow, SLOW_DELAY_S)
        certificate = authority.issue("site", hosts + [PUBLIC_NAME], [lab.SITE4])
        run.site = make_site_class()("hunt", services.open_sockets([lab.SITE4], ("tcp", "udp"), SITE_PORT), *certificate, run.site_log, run.site_log.failed)
        run.site.start()
        c1 = run_c1(run, c1_name)
        print("C1: %s" % " | ".join(describe_c1(c1)), flush=True)
        index = 0
        for round_number in range(1, ROUNDS + 1):
            for mode, he in arm_order(round_number):
                for gesture in gesture_order(round_number):
                    reading = run.reading(round_number, mode, he, gesture)
                    run.readings[index] = reading
                    index += 1
                    snapshot = run.recorder.snapshot()
                    asked = asked_summary(questions_of(snapshot, reading["label"], reading["host"]), float(reading.get("t0") or 0.0))
                    print("  %s: %s | asked %s | page %s" % (reading["label"], reading.get("outcome") or reading.get("error"), " ".join("%s(%s)" % (a["type"], "+".join(ROAD_TEXT[c] for c in a["channels"])) for a in asked) or NONE_ASKED,
                                                         ((reading.get("page") or {}).get("timing") or {}).get("nextHopProtocol")), flush=True)
    except Exception as failure:      # noqa: BLE001  whatever breaks, the record and the cleanup still run
        fatal = "%s: %s" % (type(failure).__name__, failure)
        print("the run stopped: %s" % fatal, file=sys.stderr, flush=True)
    finally:
        restore(run)
    servers = {"dns": [lab.DNS4] if run.dns is not None else [], "doh": [run.doh.address] if run.doh is not None else [], "site": lab.SITE4 if run.site is not None else None}
    verdict = judge(run.readings, run.recorder.snapshot(), build, expected_build, servers, c1, run.machine.notes if run.machine else [])
    if fatal:
        verdict["unmeasured"].insert(0, "the run stopped: %s" % fatal)
        if verdict["exit"] == EXIT_VALID:
            verdict["exit"], verdict["valid"] = EXIT_UNMEASURED, False
    write_result(run, verdict, build, c1, {"fatal": fatal})
    run.recorder.close()
    run.site_log.close()
    return verdict["exit"]


def restore(run: Run) -> None:
    """The servers stopped, the rule and the adapter removed."""
    for name, server in (("DNS", run.dns), ("DoH", run.doh), ("site", run.site)):
        if server is None:
            continue
        # a thread of its own with a limit: a server whose loop does not end is left to the end of the process (its threads are daemons), the restoring below must not wait for it
        thread = threading.Thread(target=server.stop, daemon=True)
        thread.start()
        thread.join(20.0)
        if thread.is_alive():
            print("the %s of the lab did not stop in 20 s: left to the end of the process" % name, file=sys.stderr, flush=True)
    MODULES["_dualstack_lab"].WindowsLab.teardown()


def cleanup(wrapper: Path, out: Path) -> int:
    """For the step that always runs: the leftover browsers (profile ``invpw-retail-``) closed with their trees, the rule and the adapter removed. Safe to call twice."""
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
    lab.WindowsLab.teardown()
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
            p.add_argument("--expected-build", type=int, default=None, help="the build number of the image (20348 for windows-2022, 26100 for windows-2025); another build is not valid")
    p = sub.add_parser("build-info")
    p.add_argument("--out", type=Path, required=True)
    p.add_argument("--expected-build", type=int, default=None)
    p = sub.add_parser("selftest")
    p.add_argument("--wrapper", type=Path, default=None, help="also prove that every name taken from the lab exists there, that the site sends no Alt-Svc and that the zone encodes the ech record")
    args = parser.parse_args(argv)
    if args.command == "selftest":
        code = selftest()
        if args.wrapper is not None:
            code = code or lab_selftest(args.wrapper)
        return code
    if args.command == "build-info":
        info = build_info()
        args.out.parent.mkdir(parents=True, exist_ok=True)
        args.out.write_text(json.dumps(info, indent=2, sort_keys=True) + "\n", encoding="utf-8")
        wrong = check_build(info, args.expected_build)
        print("build.json: %s%s" % (json.dumps(info, sort_keys=True), "; NOT the expected build: " + "; ".join(wrong) if wrong else ""))
        return 0
    if args.command == "cleanup":
        return cleanup(args.wrapper, args.out)
    return run_measurement(args.wrapper, args.out, args.budget_seconds, args.expected_build)


if __name__ == "__main__":
    raise SystemExit(main())
