"""Function entries the catalog misses that are only ever reached through a pointer (CRT static initializers and
atexit handlers, callbacks): a dword in .rdata/.data pointing into the code, at an address that follows padding
(nop / int3) or a ret, that decodes as code, and that is not already an entry. Merges them with the seeds of a
run's log (pcrecomp seed_from_log: "ICALL: unresolved VA ...") into analysis/functions/seeds.json.

    python -I scripts/find_seeds.py <hod3pc.exe> [run stderr log ...]
"""
import json
import os
import re
import struct
import sys

import capstone
import pefile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def main() -> int:
    exe, logs = sys.argv[1], sys.argv[2:]
    pe = pefile.PE(exe)
    base = pe.OPTIONAL_HEADER.ImageBase
    image = pe.get_memory_mapped_image()
    code = [(base + s.VirtualAddress, base + s.VirtualAddress + s.Misc_VirtualSize)
            for s in pe.sections if s.Characteristics & 0x20000000]
    data = [s for s in pe.sections if not s.Characteristics & 0x20000000]
    catalog = json.load(open(os.path.join(ROOT, "analysis", "functions", "catalog.json")))
    known = {f["address"] for f in catalog["functions"]}
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)

    def in_code(va):
        return any(lo <= va < hi for lo, hi in code)

    def plausible(va):
        prev = image[va - base - 1]
        if prev not in (0x90, 0xCC, 0xC3) and image[va - base - 3] != 0xC2:
            return False
        insns = list(md.disasm(image[va - base: va - base + 32], va))
        return len(insns) >= 2 and insns[0].mnemonic not in ("add", "nop", "int3") and \
            sum(i.size for i in insns) >= 6

    found = set()
    for s in data:
        blob = s.get_data()
        for off in range(0, len(blob) - 3, 4):
            va = struct.unpack_from("<I", blob, off)[0]
            if in_code(va) and va not in known and plausible(va):
                found.add(va)
    from_logs = set()
    for log in logs:
        for m in re.finditer(r"unresolved VA 0x([0-9A-Fa-f]{8})", open(log, errors="replace").read()):
            from_logs.add(int(m.group(1), 16))
    out = os.path.join(ROOT, "analysis", "functions", "seeds.json")
    old = set(json.load(open(out))) if os.path.exists(out) else set()
    seeds = sorted(old | found | from_logs)
    json.dump(seeds, open(out, "w"))
    print(f"seeds: {len(found)} from data pointers, {len(from_logs)} from logs, {len(seeds)} total -> {out}")
    for va in sorted(from_logs):
        print(f"  log 0x{va:08X} {'(also found by the scan)' if va in found else ''}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
