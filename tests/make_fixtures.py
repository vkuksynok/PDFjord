"""Writes the PDFs used by engine_test: python make_fixtures.py <dir>"""
import os
import sys
import zlib

out = sys.argv[1]
os.makedirs(out, exist_ok=True)


def write(name, objects, extra=b""):
    data = bytearray(b"%PDF-1.7\n%\xe2\xe3\xcf\xd3\n")
    offsets = []
    for i, body in enumerate(objects, 1):
        offsets.append(len(data))
        data += b"%d 0 obj\n" % i + body + b"\nendobj\n"
    start = len(data)
    data += b"xref\n0 %d\n0000000000 65535 f \n" % (len(objects) + 1)
    data += b"".join(b"%010d 00000 n \n" % o for o in offsets)
    data += b"trailer\n<</Size %d/Root 1 0 R%s>>\nstartxref\n%d\n%%%%EOF\n" % (len(objects) + 1, extra, start)
    with open(os.path.join(out, name), "wb") as f:
        f.write(data)


def stream(content, extra=b""):
    return b"<<%s/Length %d>>\nstream\n" % (extra, len(content)) + content + b"\nendstream"


def form(name, xfa=False, padding=0):
    text1 = b"BT /F1 18 Tf 72 740 Td (Application form) Tj ET BT /F1 12 Tf 72 700 Td (Name:) Tj 0 -40 Td (Notes:) Tj ET"
    text2 = b"BT /F1 18 Tf 72 740 Td (Second page needle) Tj ET"
    da = b"/DA(/Helv 12 Tf 0 g)"
    w = b"/Type/Annot/Subtype/Widget/F 4/MK<</BC[0 0 0]>>/P "
    acro = b"<</Fields[8 0 R 9 0 R 10 0 R 11 0 R 12 0 R 13 0 R]/DR<</Font<</Helv 7 0 R>>>>/DA(/Helv 12 Tf 0 g)/NeedAppearances false"
    if xfa:
        acro += b"/XFA 16 0 R"
    acro += b">>"
    on = stream(b"q 0 0 1 rg 3 3 10 10 re f Q", b"/Type/XObject/Subtype/Form/BBox[0 0 16 16]")
    off = stream(b"", b"/Type/XObject/Subtype/Form/BBox[0 0 16 16]")
    objects = [
        b"<</Type/Catalog/Pages 2 0 R/AcroForm " + acro + b">>",
        b"<</Type/Pages/Kids[3 0 R 4 0 R]/Count 2>>",
        b"<</Type/Page/Parent 2 0 R/MediaBox[0 0 612 792]/Contents 5 0 R/Resources<</Font<</F1 7 0 R>>>>"
        b"/Annots[8 0 R 9 0 R 10 0 R 11 0 R 12 0 R 17 0 R]>>",
        b"<</Type/Page/Parent 2 0 R/MediaBox[0 0 612 792]/Contents 6 0 R/Resources<</Font<</F1 7 0 R>>>>/Annots[13 0 R]>>",
        stream(text1),
        stream(text2),
        b"<</Type/Font/Subtype/Type1/BaseFont/Helvetica/Encoding/WinAnsiEncoding>>",
        b"<<" + w + b"3 0 R/FT/Tx/T(name)/Rect[130 690 430 712]" + da + b">>",
        b"<<" + w + b"3 0 R/FT/Tx/Ff 4096/T(notes)/Rect[130 560 430 672]" + da + b">>",
        b"<<" + w + b"3 0 R/FT/Btn/T(agree)/Rect[130 520 146 536]/AS/Off/AP<</N<</Yes 14 0 R/Off 15 0 R>>>>>>",
        b"<<" + w + b"3 0 R/FT/Ch/Ff 131072/T(color)/Opt[(Red)(Green)(Blue)]/Rect[130 480 260 500]" + da + b">>",
        b"<<" + w + b"3 0 R/FT/Tx/Ff 1/T(locked)/V(fixed)/Rect[130 440 260 460]" + da + b">>",
        b"<<" + w + b"4 0 R/FT/Tx/T(city)/Rect[130 690 430 712]" + da + b">>",
        on,
        off,
        stream(b"<xdp:xdp xmlns:xdp='http://ns.adobe.com/xdp/'></xdp:xdp>"),
        b"<</Type/Annot/Subtype/Link/Rect[72 380 200 400]/Border[0 0 0]/Dest[4 0 R/XYZ 0 400 0]>>",
    ]
    if padding:
        objects.append(stream(os.urandom(padding)))
    write(name, objects)


def many_pages(name, count):
    kids = b" ".join(b"%d 0 R" % (5 + 2 * i) for i in range(count))
    objects = [
        b"<</Type/Catalog/Pages 2 0 R/Outlines 4 0 R>>",
        b"<</Type/Pages/Kids[" + kids + b"]/Count %d>>" % count,
        b"<</Type/Font/Subtype/Type1/BaseFont/Helvetica>>",
    ]
    last = 5 + 2 * count
    objects.append(b"<</Type/Outlines/First %d 0 R/Last %d 0 R/Count 1>>" % (last, last))
    for i in range(count):
        lines = b"".join(b"0 -14 Td (Line %d of page %d, lorem ipsum dolor sit amet) Tj " % (n, i + 1) for n in range(45))
        body = zlib.compress(b"BT /F1 11 Tf 72 740 Td (Page number %d) Tj " % (i + 1) + lines + b"ET")
        size = b"842 595" if i == 3 else b"612 792"
        objects.append(b"<</Type/Page/Parent 2 0 R/MediaBox[0 0 %s]/Contents %d 0 R/Resources<</Font<</F1 3 0 R>>>>>>"
                       % (size, 6 + 2 * i))
        objects.append(stream(body, b"/Filter/FlateDecode"))
    objects.append(b"<</Title(Middle)/Parent 4 0 R/Dest[%d 0 R/XYZ 0 700 0]>>" % (5 + 2 * (count // 2)))
    write(name, objects)


def letters(name):
    """Words in several cases, one of them in Cyrillic, a phrase and a word that go on in the next line."""
    cyrillic = "СтежкаТЕЖКАс"
    code = lambda word: "".join("%02X" % (65 + cyrillic.index(c)) for c in word).encode()
    pairs = b"".join(b"<%02X> <%04X>\n" % (65 + i, ord(c)) for i, c in enumerate(cyrillic))
    cmap = (b"/CIDInit /ProcSet findresource begin 12 dict begin begincmap /CMapName /X def /CMapType 2 def\n"
            b"1 begincodespacerange <00> <FF> endcodespacerange\n%d beginbfchar\n%sendbfchar\nendcmap end end" % (len(cyrillic), pairs))
    text = (b"BT /F1 12 Tf 72 740 Td 14 TL (\311t\351 \351t\351 \311T\311 \334ber \374ber) Tj T* (Needle needle first) Tj T* (second, exam-) Tj T* (ple) Tj T* "
            b"/F2 12 Tf <" + code("Стежка") + b"> Tj T* <" + code("стежка") + b"> Tj T* <" + code("СТЕЖКА") + b"> Tj ET")
    write(name, [
        b"<</Type/Catalog/Pages 2 0 R>>",
        b"<</Type/Pages/Kids[3 0 R]/Count 1>>",
        b"<</Type/Page/Parent 2 0 R/MediaBox[0 0 612 792]/Contents 4 0 R/Resources<</Font<</F1 5 0 R/F2 6 0 R>>>>>>",
        stream(text),
        b"<</Type/Font/Subtype/Type1/BaseFont/Helvetica/Encoding/WinAnsiEncoding>>",
        b"<</Type/Font/Subtype/Type1/BaseFont/Helvetica/Encoding/WinAnsiEncoding/ToUnicode 7 0 R>>",
        stream(cmap),
    ])


def heavy(name, paths):
    """One page that takes long to draw, to test cancelling and typing."""
    import random
    rnd = random.Random(1)
    ops = []
    for _ in range(paths):
        c = [rnd.uniform(0, 600) for _ in range(8)]
        ops.append("%.2f %.2f %.2f rg %.1f %.1f m %.1f %.1f %.1f %.1f %.1f %.1f c f"
                   % (rnd.random(), rnd.random(), rnd.random(), *c))
    write(name, [
        b"<</Type/Catalog/Pages 2 0 R/AcroForm<</Fields[6 0 R]/DR<</Font<</Helv 5 0 R>>>>/DA(/Helv 12 Tf 0 g)>>>>",
        b"<</Type/Pages/Kids[3 0 R]/Count 1>>",
        b"<</Type/Page/Parent 2 0 R/MediaBox[0 0 612 792]/Contents 4 0 R/Resources<<>>/Annots[6 0 R]>>",
        stream(zlib.compress("\n".join(ops).encode()), b"/Filter/FlateDecode"),
        b"<</Type/Font/Subtype/Type1/BaseFont/Helvetica/Encoding/WinAnsiEncoding>>",
        b"<</Type/Annot/Subtype/Widget/F 4/P 3 0 R/FT/Tx/T(name)/Rect[130 690 430 712]/DA(/Helv 12 Tf 0 g)>>",
    ])


def kinds(name):
    """The other kinds of fields, and one field that appears on two pages."""
    da = b"/DA(/Helv 12 Tf 0 g)"
    w = b"/Type/Annot/Subtype/Widget/F 4/MK<</BC[0 0 0]>>"
    page = b"<</Type/Page/Parent 2 0 R/MediaBox[0 0 612 792]/Resources<<>>/Annots[%s]>>"
    dot = stream(b"0 0 0 rg 3 3 10 10 re f", b"/Type/XObject/Subtype/Form/BBox[0 0 16 16]")
    no = stream(b"", b"/Type/XObject/Subtype/Form/BBox[0 0 16 16]")
    john = stream(b"/Tx BMC q BT /Helv 12 Tf 2 6 Td (John) Tj ET Q EMC",
                  b"/Type/XObject/Subtype/Form/BBox[0 0 300 22]/Resources<</Font<</Helv 5 0 R>>>>")
    write(name, [
        b"<</Type/Catalog/Pages 2 0 R/AcroForm<</Fields[6 0 R 9 0 R 10 0 R 11 0 R 12 0 R 13 0 R]"
        b"/DR<</Font<</Helv 5 0 R>>>>/DA(/Helv 12 Tf 0 g)>>>>",
        b"<</Type/Pages/Kids[3 0 R 4 0 R]/Count 2>>",
        page % b"7 0 R 9 0 R 10 0 R 11 0 R 12 0 R 14 0 R 15 0 R",
        page % b"8 0 R",
        b"<</Type/Font/Subtype/Type1/BaseFont/Helvetica/Encoding/WinAnsiEncoding>>",
        b"<</FT/Tx/T(twice)" + da + b"/Kids[7 0 R 8 0 R]>>",
        b"<<" + w + b"/Parent 6 0 R/P 3 0 R/Rect[130 690 430 712]>>",
        b"<<" + w + b"/Parent 6 0 R/Rect[130 690 430 712]>>",
        b"<<" + w + b"/P 3 0 R/FT/Tx/T(prefilled)/V(John)/Rect[130 650 430 672]/AP<</N 16 0 R>>" + da + b">>",
        b"<<" + w + b"/P 3 0 R/FT/Tx/T(short)/MaxLen 3/Rect[130 610 230 632]" + da + b">>",
        b"<<" + w + b"/P 3 0 R/FT/Ch/T(list)/Opt[(One)(Two)(Three)]/Rect[130 540 260 600]" + da + b">>",
        b"<<" + w + b"/P 3 0 R/FT/Ch/Ff 2097152/T(multi)/Opt[(A)(B)(C)]/Rect[300 540 430 600]" + da + b">>",
        b"<</FT/Btn/Ff 49152/T(size)/Kids[14 0 R 15 0 R]/V/Off>>",
        b"<<" + w + b"/Parent 13 0 R/P 3 0 R/Rect[130 500 146 516]/AS/Off/AP<</N<</S 17 0 R/Off 18 0 R>>>>>>",
        b"<<" + w + b"/Parent 13 0 R/P 3 0 R/Rect[170 500 186 516]/AS/Off/AP<</N<</L 17 0 R/Off 18 0 R>>>>>>",
        john, dot, no,
    ])


def links(name):
    """An address with markup in it, and jumps into pages that are cropped or turned."""
    font = b"<</Type/Font/Subtype/Type1/BaseFont/Helvetica>>"
    link = b"<</Type/Annot/Subtype/Link/Border[0 0 0]/Rect[%s]%s>>"
    mark = stream(b"0 0 0 rg 150 380 40 20 re f")
    write(name, [
        b"<</Type/Catalog/Pages 2 0 R/Outlines 13 0 R>>",
        b"<</Type/Pages/Kids[3 0 R 4 0 R 5 0 R]/Count 3>>",
        b"<</Type/Page/Parent 2 0 R/MediaBox[0 0 612 792]/Resources<<>>/Annots[7 0 R 8 0 R 9 0 R 10 0 R 11 0 R]>>",
        b"<</Type/Page/Parent 2 0 R/MediaBox[100 100 512 692]/Resources<<>>/Contents 12 0 R>>",
        b"<</Type/Page/Parent 2 0 R/MediaBox[0 0 612 792]/Rotate 90/Resources<<>>/Contents 12 0 R>>",
        font,
        link % (b"72 690 300 712", b"/A<</S/URI/URI(http://evil.test/<img src=x.png>)>>"),
        link % (b"72 640 300 662", b"/Dest[4 0 R/XYZ 150 400 0]"),
        link % (b"72 590 300 612", b"/Dest[5 0 R/XYZ 150 400 0]"),
        link % (b"72 540 300 562", b"/A<</S/URI/URI(www.example.com/a)>>"),
        link % (b"72 490 300 512", b"/Dest[4 0 R/Fit]"),
        mark,
        b"<</Type/Outlines/First 14 0 R/Last 14 0 R/Count 1>>",
        b"<</Title(Cropped)/Parent 13 0 R/Dest[4 0 R/FitH 400]>>",
    ])


def plain_pages(name, count, width, height, content=b""):
    objects = [b"<</Type/Catalog/Pages 2 0 R>>",
               b"<</Type/Pages/Kids[" + b" ".join(b"%d 0 R" % (3 + i) for i in range(count)) + b"]/Count %d>>" % count]
    objects += [b"<</Type/Page/Parent 2 0 R/MediaBox[0 0 %d %d]/Resources<<>>/Contents %d 0 R>>" % (width, height, 3 + count)
                for _ in range(count)]
    write(name, objects + [stream(content)])


def shifted(source, name):
    """Some programs put a few bytes before the PDF header; positions then count from the header."""
    data = open(os.path.join(out, source), "rb").read()
    with open(os.path.join(out, name), "wb") as f:
        f.write(b"X-Mail-Header: junk before the document\r\n\r\n" + data)


form("form.pdf")
kinds("kinds.pdf")
letters("letters.pdf")
links("links.pdf")
plain_pages("small_pages.pdf", 12, 400, 120)
plain_pages("square.pdf", 1, 400, 400, b"0 0 0 rg 20 320 60 60 re f")
plain_pages("empty.pdf", 0, 1, 1)
form("form_xfa.pdf", xfa=True)
form("form_big.pdf", padding=20 * 1024 * 1024)
many_pages("pages.pdf", 1000)
heavy("heavy.pdf", 2500)
with open(os.path.join(out, "broken.pdf"), "wb") as f:
    f.write(b"this is not a pdf file at all\n" * 50)

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from make_xref_fixture import build  # noqa: E402

build(os.path.join(out, "form.pdf"), os.path.join(out, "form_xref.pdf"))
build(os.path.join(out, "form_xfa.pdf"), os.path.join(out, "form_xfa_xref.pdf"))
shifted("form.pdf", "shifted.pdf")
shifted("form_xref.pdf", "shifted_xref.pdf")

from pypdf import PdfWriter  # noqa: E402

import windows_aes  # noqa: E402,F401  (gives pypdf the AES of Windows)

for name, algorithm in ("locked.pdf", "RC4-128"), ("locked_aes128.pdf", "AES-128"), ("locked_aes256.pdf", "AES-256"):
    w = PdfWriter(clone_from=os.path.join(out, "form.pdf"))
    w.encrypt("secret", algorithm=algorithm)
    w.write(os.path.join(out, name))
print("fixtures:", ", ".join(sorted(os.listdir(out))))
