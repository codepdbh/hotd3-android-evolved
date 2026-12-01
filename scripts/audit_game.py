"""Reads a Windows PE file (read only) and writes its structure as JSON: header, sections with entropy,
imports, exports, resources, and signs of known protections. Usage:
    python -I scripts/audit_game.py <file.exe> <out.json>
"""
import hashlib
import json
import math
import sys

import pefile

PROTECTION_MARKERS = {
    b"BoG_ *90.0&!!  Yy>": "SafeDisc (BoG marker)",
    b"stxt774": "SafeDisc section stxt774",
    b"stxt371": "SafeDisc section stxt371",
    b"~DF394B.tmp": "SafeDisc temp file name",
    b"drvmgt.dll": "SafeDisc driver manager",
    b"secdrv.sys": "SafeDisc driver",
    b"SecuROM": "SecuROM",
    b"StarForce": "StarForce",
}


def entropy(data: bytes) -> float:
    if not data:
        return 0.0
    counts = [0] * 256
    for b in data:
        counts[b] += 1
    n = len(data)
    return -sum(c / n * math.log2(c / n) for c in counts if c)


def main(path: str, out: str) -> None:
    raw = open(path, "rb").read()
    pe = pefile.PE(data=raw)
    oh, fh = pe.OPTIONAL_HEADER, pe.FILE_HEADER
    info = {
        "file": path.replace("\\", "/").split("/")[-1],
        "size": len(raw),
        "sha256": hashlib.sha256(raw).hexdigest(),
        "machine": hex(fh.Machine),
        "pe32_plus": oh.Magic == 0x20B,
        "timestamp": fh.TimeDateStamp,
        "image_base": hex(oh.ImageBase),
        "entry_point_rva": hex(oh.AddressOfEntryPoint),
        "subsystem": oh.Subsystem,
        "linker": f"{oh.MajorLinkerVersion}.{oh.MinorLinkerVersion}",
        "size_of_image": hex(oh.SizeOfImage),
        "dll_characteristics": hex(oh.DllCharacteristics),
        "has_relocations": hasattr(pe, "DIRECTORY_ENTRY_BASERELOC"),
        "sections": [],
        "imports": {},
        "exports": [],
        "resources": [],
        "protection_markers": [],
    }
    ep = oh.AddressOfEntryPoint
    for s in pe.sections:
        data = s.get_data()
        info["sections"].append({
            "name": s.Name.rstrip(b"\0").decode("latin1"),
            "rva": hex(s.VirtualAddress),
            "vsize": hex(s.Misc_VirtualSize),
            "raw_size": hex(s.SizeOfRawData),
            "characteristics": hex(s.Characteristics),
            "entropy": round(entropy(data), 3),
            "contains_entry_point": s.VirtualAddress <= ep < s.VirtualAddress + max(s.Misc_VirtualSize, s.SizeOfRawData),
        })
    for imp in getattr(pe, "DIRECTORY_ENTRY_IMPORT", []):
        dll = imp.dll.decode("latin1")
        info["imports"][dll] = [
            (i.name.decode("latin1") if i.name else f"ordinal_{i.ordinal}") for i in imp.imports
        ]
    for e in getattr(getattr(pe, "DIRECTORY_ENTRY_EXPORT", None), "symbols", []) or []:
        info["exports"].append(e.name.decode("latin1") if e.name else f"ordinal_{e.ordinal}")
    for rt in getattr(getattr(pe, "DIRECTORY_ENTRY_RESOURCE", None), "entries", []) or []:
        name = pefile.RESOURCE_TYPE.get(rt.id, str(rt.name) if rt.name else str(rt.id))
        count = len(rt.directory.entries) if hasattr(rt, "directory") else 0
        info["resources"].append({"type": name, "entries": count})
    for marker, label in PROTECTION_MARKERS.items():
        if marker in raw:
            info["protection_markers"].append(label)
    with open(out, "w", encoding="utf-8") as f:
        json.dump(info, f, indent=1)
    print(json.dumps({k: info[k] for k in ("file", "sha256", "machine", "image_base", "entry_point_rva", "linker",
                                           "has_relocations", "protection_markers")}, indent=1))
    for s in info["sections"]:
        print(f"  {s['name']:10} rva={s['rva']:>9} vsize={s['vsize']:>9} raw={s['raw_size']:>9} "
              f"ent={s['entropy']:.2f} {'<EP' if s['contains_entry_point'] else ''}")
    for dll, names in info["imports"].items():
        print(f"  import {dll}: {len(names)}")


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
