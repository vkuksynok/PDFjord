"""Reads the files written by engine_test with pypdf, a second PDF library.
python check_saved.py <scratch folder>..."""
import os
import sys

from pypdf import PdfReader

import windows_aes  # noqa: F401  (gives pypdf the AES of Windows)

files = {f: os.path.join(d, f) for d in sys.argv[1:] for f in os.listdir(d) if f.endswith(".pdf")}
bad = 0


def expect(file, password=None, **values):
    global bad
    r = PdfReader(files[file], strict=False)
    if r.is_encrypted:
        r.decrypt(password)
    fields = {k: v.get("/V") for k, v in r.get_fields().items()}
    fields = {k: v.replace("\r\n", "\r") if isinstance(v, str) else v for k, v in fields.items()}
    for key, want in values.items():
        ok = fields.get(key) == want
        bad += not ok
        print("ok    " if ok else "WRONG ", file, key, repr(fields.get(key)), "" if ok else "expected %r" % want)
    return r


expect("filled.pdf", name="Anna Smith-Jones", notes="Line one\rПривіт, Україно", agree="/Yes", color="Green",
       locked="fixed", city="Kyiv")
expect("inplace.pdf", name="One Two")
expect("inplace_big.pdf", name="One Two")
expect("inplace_locked.pdf", password="secret", name="One Two")
for file in "inplace_aes128.pdf", "inplace_aes256.pdf":
    expect(file, password="secret", name="One Two")
for file in "inplace_shifted.pdf", "inplace_shifted_xref.pdf":
    expect(file, name="One Two")
expect("kinds_filled.pdf", twice="Both pages", prefilled="", short="123", list="Two", size="/L")
for file in "inplace_xfa.pdf", "inplace_xfa_xref.pdf":
    r = expect(file, name="One Two")
    if "/XFA" in r.trailer["/Root"]["/AcroForm"]:
        bad += 1
        print("WRONG  the stale XFA copy is still in", file)
expect("inplace_xref.pdf", name="One Two")
expect("held.pdf", name="keep me")
sys.exit(bool(bad))
