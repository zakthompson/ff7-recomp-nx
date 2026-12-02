"""#111: the second screen's FF7 text to UTF-8 (src/ffnx_port/ff7_text_utf8.h).

Reads the header's 0x60.. table, checks it matches GameFont.HIGH (the glyphs the panels draw),
and runs the same conversion on Spanish words as the game stores them."""
import re, sys, pathlib

root = pathlib.Path(__file__).resolve().parents[2]
hdr = (root / "src/ffnx_port/ff7_text_utf8.h").read_text(encoding="utf-8")
body = hdr[hdr.index("t[0x60] = {"):hdr.index("};")]
table = re.findall(r'"([^"]*)"', body)
assert len(table) == 0x60, len(table)

java = (root / "android/app/src/main/java/com/ff7recomp/GameFont.java").read_text(encoding="utf-8")
jb = java[java.index("String HIGH ="):java.index(";", java.index("String HIGH ="))]
high = "".join(re.findall(r'"([^"]*)"', jb)).replace(chr(92) + "0", chr(0))

fails = 0
for i, ch in enumerate(high):
    want = "" if ch == "\0" else ch
    if table[i] != want:
        print(f"FAIL code {0x60 + i:#x}: header {table[i]!r} GameFont {want!r}"); fails += 1

def to_utf8(b, json=True):
    out = ""
    for c in b:
        if c == 0xFF: break
        if c <= 0x5E:
            a = chr(c + 0x20)
            if json and a in ('"', chr(92)): continue
            out += a
        else:
            out += table[c - 0x60] if 0x60 <= c < 0xC0 else ""
    return out

def enc(s):
    out = []
    for ch in s:
        out.append(ord(ch) - 0x20 if " " <= ch <= "~" else 0x60 + table.index(ch))
    return bytes(out) + b"\xff"

for word in ["Poción", "Éter", "¡Ánimo!", "Señor", "Corazón", "Pingüino", "¿Qué?"]:
    got = to_utf8(enc(word))
    print(("ok  " if got == word else "FAIL"), word, "->", got)
    fails += got != word
assert to_utf8(bytes([0x30, 0x77, 0xEA, 0xE7, 0x4E, 0xFF, 0x21])) == "Pón"
sys.exit(1 if fails else 0)
