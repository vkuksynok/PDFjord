"""Checks i18n/*.ts: complete, up to date with the sources, same placeholders and line breaks.
python tests/check_translations.py [Qt folder]"""
import glob
import os
import re
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
qt = sys.argv[1] if len(sys.argv) > 1 else r"C:\Qt\6.12.0\msvc2022_64"
failed = 0


def check(ok, what):
    global failed
    failed += not ok
    print("ok    " if ok else "FAILED", "translations:", what)


def read(path):
    return {(c.findtext("name"), m.findtext("source")): m.find("translation")
            for c in ET.parse(path).getroot().iter("context") for m in c.iter("message")}


with tempfile.TemporaryDirectory() as d:
    now = os.path.join(d, "now.ts")
    subprocess.run([qt + r"\bin\lupdate.exe", os.path.join(root, "src"), "-ts", now], check=True, capture_output=True)
    wanted = set(read(now))
files = sorted(glob.glob(os.path.join(root, "i18n", "*.ts")))
names = {os.path.basename(f) for f in files}
with open(os.path.join(root, "CMakeLists.txt"), encoding="utf-8") as f:
    built = set(re.findall(r"i18n/(\w+\.ts)", f.read()))
with open(os.path.join(root, "src", "Language.cpp"), encoding="utf-8") as f:
    offered = {"pdfjord_%s.ts" % c for c in re.findall(r'\{QStringLiteral\("(\w\w)"\), QString', f.read())}
check(names and names == built == offered - {"pdfjord_en.ts"} and len(wanted) > 100,
      "%d languages in every list, %d texts" % (len(files), len(wanted)))
for path in files:
    lang, texts, wrong = os.path.basename(path)[8:-3], read(path), []
    wrong += ["missing: " + s for _, s in wanted - set(texts)] + ["not used: " + s for _, s in set(texts) - wanted]
    for (_, source), node in texts.items():
        text = node.text or ""
        marks = [sorted(re.findall(r"%\d|\n|<[^>]+>|\*\.pdf|;;|Ctrl\+\S+|F\d+|…", t)) 
                 for t in (source, text.replace("Strg+", "Ctrl+") if lang == "de" else text)]
        if not text.strip() or node.get("type") or marks[0] != marks[1] or source.count("&") != text.count("&"):
            wrong.append("%r -> %r" % (source, text))
        if lang == "fr" and re.search(r"[^\u00a0;][:;?!](?!;)(\s|$)", re.sub(r"\*\.\w+", "", text)):
            wrong.append("no-break space: %r" % text)
    for w in wrong:
        print("   ", ascii(w))
    check(not wrong, lang)
sys.exit(failed > 0)
