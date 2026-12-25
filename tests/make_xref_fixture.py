"""Rewrites a simple PDF with object streams and a cross-reference stream, the
compact layout most real forms use (PDF 1.5 and later)."""
import re
import struct
import zlib


def build(source, target):
    data = open(source, "rb").read()
    objects = {int(m[1]): m[2] for m in re.finditer(rb"(?ms)^(\d+) 0 obj\n(.*?)\nendobj\n", data)}
    out = bytearray(b"%PDF-1.7\n%\xe2\xe3\xcf\xd3\n")
    entries = {0: (0, 0, 65535)}
    packed = {n: b for n, b in objects.items() if b"\nstream\n" not in b}
    for n, body in objects.items():
        if n not in packed:
            entries[n] = (1, len(out), 0)
            out += b"%d 0 obj\n" % n + body + b"\nendobj\n"
    holder = max(objects) + 1
    head, body = b"", b""
    for i, (n, b) in enumerate(packed.items()):
        head += b"%d %d " % (n, len(body))
        body += b + b"\n"
        entries[n] = (2, holder, i)
    packed_stream = zlib.compress(head + body)
    entries[holder] = (1, len(out), 0)
    out += b"%d 0 obj\n<</Type/ObjStm/N %d/First %d/Filter/FlateDecode/Length %d>>\nstream\n" % (
        holder, len(packed), len(head), len(packed_stream)) + packed_stream + b"\nendstream\nendobj\n"
    xref, start = holder + 1, len(out)
    entries[xref] = (1, start, 0)
    table = zlib.compress(b"".join(struct.pack(">BIH", *entries[i]) for i in range(xref + 1)))
    out += b"%d 0 obj\n<</Type/XRef/Size %d/W[1 4 2]/Root 1 0 R/Filter/FlateDecode/Length %d>>\nstream\n" % (
        xref, xref + 1, len(table)) + table + b"\nendstream\nendobj\nstartxref\n%d\n%%%%EOF\n" % start
    open(target, "wb").write(out)
