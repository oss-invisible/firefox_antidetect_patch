"""Rewrite juggler/content/FrameTree.js inside the omni.ja of an unpacked build, in place: same length, same offsets, new CRC.

    a: the landing and click listeners are not registered
    b: the same listeners, registered in the system group (they run after the listeners of the page)
    d: c without the look at the first frame; e: c with the frame and without its hit test
    h: c with the record made after the ack is sent; i: h without the run that records before anyone asks
    c: the file FrameTree.c.js beside this one, padded with blank space to the length of the one it takes the place of

    python patch_omni.py <directory of the build> <a|b|c|d|e|h|i> <where to write the new FrameTree.js>
"""
import hashlib
import pathlib
import re
import struct
import sys
import zlib

ENTRY = "modules/juggler/content/FrameTree.js"
LISTENERS = re.compile(
    rb"\.\.\.\['pointerdown', 'mousemove', 'mousedown', 'mouseup'\]\.map\(\s*"
    rb"type => helper\.addEventListener\(chromeEventHandler, type, recordLanding, beforeThePage\)\),\s*"
    rb"\.\.\.\['click', 'auxclick', 'contextmenu'\]\.map\(\s*"
    rb"type => helper\.addEventListener\(chromeEventHandler, type, recordClick, beforeThePage\)\),")
DEFAULT_GROUP = b"const beforeThePage = {capture: true};"
SYSTEM_GROUP = b"const beforeThePage = {capture: true, mozSystemGroup: true};"
COMMENT = b"// Drag events are dispatched from content process, so these we don't see in the"


def locate(data):
    """(offset of the data, size, offset of the CRC of the local header, offset of the CRC of the central one), or None."""
    end = data.rfind(b"PK\x05\x06")
    count, _size, at = struct.unpack_from("<HII", data, end + 10)
    for _ in range(count):
        assert data[at:at + 4] == b"PK\x01\x02", "central entry expected at %d" % at
        flags, method = struct.unpack_from("<HH", data, at + 8)
        csize, usize, nlen, elen, clen = struct.unpack_from("<IIHHH", data, at + 20)
        local, = struct.unpack_from("<I", data, at + 42)
        if data[at + 46:at + 46 + nlen] == ENTRY.encode():
            assert method == 0 and csize == usize and not flags & 8, "a stored entry without data descriptor was expected"
            assert data[local:local + 4] == b"PK\x03\x04"
            lnlen, lelen = struct.unpack_from("<HH", data, local + 26)
            return local + 30 + lnlen + lelen, usize, local + 14, at + 16
        at += 46 + nlen + elen + clen
    return None


def rewrite(source, variant):
    if variant in ("c", "d", "e", "h", "i"):
        new = pathlib.Path(__file__).with_name("FrameTree.%s.js" % variant).read_bytes()
        assert len(new) < len(source), "the new file does not fit: %d bytes in %d" % (len(new), len(source))
        new += b"\n" + b" " * (len(source) - len(new) - 1)
    elif variant == "a":
        new, n = LISTENERS.subn(lambda m: b" " * len(m.group(0)), source)
        assert n == 1, "the two listener groups: %d matches" % n
    else:
        assert source.count(DEFAULT_GROUP) == 1 and source.count(COMMENT) == 1
        grow = len(SYSTEM_GROUP) - len(DEFAULT_GROUP)
        new = source.replace(DEFAULT_GROUP, SYSTEM_GROUP).replace(COMMENT, COMMENT[:-grow])
    assert new != source and len(new) == len(source)
    return new


def main():
    root, variant, copy = pathlib.Path(sys.argv[1]), sys.argv[2], pathlib.Path(sys.argv[3])
    assert variant in ("a", "b", "c", "d", "e", "h", "i")
    patched = []
    for jar in sorted(root.rglob("omni.ja")):
        data = bytearray(jar.read_bytes())
        found = locate(data)
        if found is None:
            continue
        start, size, local_crc, central_crc = found
        source = bytes(data[start:start + size])
        assert zlib.crc32(source) == struct.unpack_from("<I", data, central_crc)[0]
        new = rewrite(source, variant)
        data[start:start + size] = new
        for where in (local_crc, central_crc):
            struct.pack_into("<I", data, where, zlib.crc32(new))
        jar.write_bytes(bytes(data))
        copy.write_bytes(new)
        patched.append(jar)
        print("variant %s: %s FrameTree.js %s -> %s" % (
            variant, jar, hashlib.sha256(source).hexdigest()[:12], hashlib.sha256(new).hexdigest()[:12]))
    assert len(patched) == 1, "omni.ja files holding %s: %s" % (ENTRY, patched)


if __name__ == "__main__":
    main()
