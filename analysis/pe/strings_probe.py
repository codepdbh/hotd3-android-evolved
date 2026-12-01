"""Strings of interest in hod3pc.exe (registry, files, shaders), and the first bytes of the data formats."""
import os
import re
import sys

game = sys.argv[1]
d = open(os.path.join(game, "hod3pc.exe"), "rb").read()
strings = sorted(set(m.group().decode() for m in re.finditer(rb"[\x20-\x7e]{5,}", d)))
pattern = re.compile(r"(?i)software|^sega|\.afs|\.sfd|mvi|\.ini|rank|resol|vs\.1|ps\.1|D3DX|\.bin$|keymask|"
                     r"cdrom|savedata|appdata|registry|\.txt$|hod3|\.bmp|fs\\|fs/|adx|sofdec|mpeg")
print("== strings")
for s in strings:
    if pattern.search(s) and "media" not in s:
        print(repr(s))
print("== headers")
for rel in ("fs/BGM.AFS", "fs/MDL.AFS", "fs/EVTBL.BIN", "mvi/TITLE_US_CS.SFD", "media/AHH01.aif"):
    p = os.path.join(game, rel)
    with open(p, "rb") as f:
        head = f.read(32)
    print(rel, os.path.getsize(p), head[:16].hex(" "), repr(head[:16]))
afs = open(os.path.join(game, "fs/BGM.AFS"), "rb").read(16)
print("BGM.AFS entries:", int.from_bytes(afs[4:8], "little"))
wav = open(os.path.join(game, "media/AHH01.aif"), "rb").read(64)
i = wav.find(b"fmt ")
fmt, ch, rate = int.from_bytes(wav[i + 8:i + 10], "little"), int.from_bytes(wav[i + 10:i + 12], "little"), int.from_bytes(wav[i + 12:i + 16], "little")
bits = int.from_bytes(wav[i + 22:i + 24], "little")
print(f"media .aif = WAVE format {fmt} channels {ch} rate {rate} bits {bits}")
