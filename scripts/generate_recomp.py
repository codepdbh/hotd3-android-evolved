"""Lifts the user's own hod3pc.exe to C with PCRecomp (drive32 + lift32, the global-register model that
runtime/recomp32 and runtime/win32hle run). The output is derived from the game's code: it stays on the user's
machine (recomp/generated/ is git-ignored) and is never published.

    python scripts/generate_recomp.py <hod3pc.exe> [catalog.json] [out_dir]

Writes out_dir/recomp_*.c chunks, recomp_funcs.h, recomp_dispatch.c and lift_stats.json.
"""
import hashlib
import json
import os
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PCRECOMP = os.path.join(ROOT, "upstream", "pcrecomp", "tools")
for sub in ("lift", "pe", "disasm"):
    sys.path.insert(0, os.path.join(PCRECOMP, sub))

from drive32 import lift_image  # noqa: E402

# The revision this project is built against: "REVELATION No-CD" in Hotd3pc ArcadeMod's table (MD5
# b8af47f16d5e43cddad8df0a6fdb46f5), already without SafeDisc's wrapper. Another revision has other addresses.
KNOWN_SHA256 = {"31d11e6edf8096677ce85b4527cb17d830839f5aad66f1bb4ad39588314b869b": "EU, REVELATION No-CD"}
# The CRT's setjmp is linked into the exe (not msvcrt's): 4 direct calls to _setjmp3 at 0x535018 (and 6 to longjmp at
# 0x534F9C, replaced at run time by the host). Its callers get a resume point after the call
# (patches/pcrecomp-hotd3.patch).
STATIC_SETJMPS = (0x00535018,)
# Lifted bodies the host answers itself: the lifted code calls them DIRECTLY as C functions (a dispatch-table
# replacement would miss those calls), so each lifted definition is renamed sub_XXXXXXXX_lifted and the host defines
# sub_XXXXXXXX. _setjmp3 / longjmp: they must save and restore the guest's registers and resume the lifted body
# after its setjmp call, which only the runtime can do (native/desktop/host_native32.c, runtime for Android).
HOST_REPLACED = (0x00535018, 0x00534F9C)
# Code addresses the lifter cannot find by itself: functions only ever loaded as a constant (mov eax, imm32) and
# called later through a pointer, as callbacks or task bodies. 0x4A6D90 runs after the opening movie; 0x46A380 ends
# the route map after a game over (without it the map stayed forever, its call failing 60 times a second); the rest
# are of the same kind (scripts/find_seeds.py style scan: an imm32 at a function start right after padding).
REQUIRED_ENTRIES = {0x004A6D90, 0x0046A380, 0x0040FD90, 0x0041F940, 0x0049D250, 0x0049D310, 0x0049E100, 0x0049FDE0}


def rename_host_replaced(out: str) -> int:
    renamed = 0
    for name in os.listdir(out):
        if not (name.startswith("recomp_") and name.endswith(".c")) or name in ("recomp_dispatch.c", "recomp_part.c"):
            continue
        path = os.path.join(out, name)
        text = open(path, encoding="latin1").read()
        new = text
        for va in HOST_REPLACED:
            new = new.replace("void sub_%08X(void) {" % va, "void sub_%08X_lifted(void) {" % va)
        if new != text:
            renamed += sum(new.count("void sub_%08X_lifted(void) {" % va) for va in HOST_REPLACED)
            open(path, "w", encoding="latin1", newline="\n").write(new)
    return renamed


def main() -> int:
    exe = sys.argv[1]
    catalog = sys.argv[2] if len(sys.argv) > 2 else os.path.join(ROOT, "analysis", "functions", "catalog.json")
    out = sys.argv[3] if len(sys.argv) > 3 else os.path.join(ROOT, "recomp", "generated")
    digest = hashlib.sha256(open(exe, "rb").read()).hexdigest()
    if digest not in KNOWN_SHA256:
        print(f"generate: unknown hod3pc.exe (sha256 {digest}); this project targets "
              f"{', '.join(KNOWN_SHA256.values())}")
        return 2
    os.makedirs(out, exist_ok=True)
    start = time.time()
    seeds_file = os.path.join(ROOT, "analysis", "functions", "seeds.json")
    seeds = set(json.load(open(seeds_file))) if os.path.exists(seeds_file) else set()
    seeds.update(REQUIRED_ENTRIES)
    stats, entries = lift_image(exe, catalog, out, seeds=seeds, static_setjmps=STATIC_SETJMPS)
    missing_entries = REQUIRED_ENTRIES.difference(entries)
    if missing_entries:
        print("generate: missing required entries " + ", ".join(f"0x{va:08X}" for va in sorted(missing_entries)))
        return 4
    stats["host_replaced"] = rename_host_replaced(out)
    if stats["host_replaced"] != len(HOST_REPLACED):
        print(f"generate: expected {len(HOST_REPLACED)} host-replaced bodies, renamed {stats['host_replaced']}")
        return 3
    with open(os.path.join(out, "recomp_funcs.h"), "w", newline="\n") as f:
        f.write("#pragma once\n#include <stdint.h>\n\n/* %d lifted entries */\n" % len(entries))
        for a in entries:
            f.write("void sub_%08X(void);\n" % a)
    with open(os.path.join(out, "recomp_dispatch.c"), "w", newline="\n") as f:
        f.write('#include "recomp_types.h"\n#include "recomp_funcs.h"\n\n'
                "const recomp_dispatch_entry_t recomp_dispatch_table[] = {\n")
        f.writelines("    { 0x%08Xu, sub_%08X },\n" % (a, a) for a in entries)
        f.write("};\nconst uint32_t recomp_dispatch_count = %d;\n" % len(entries))
    stats = {k: (v if not isinstance(v, set) else len(v)) for k, v in stats.items()}
    stats.update(entries=len(entries), seconds=round(time.time() - start, 1), exe_sha256=digest)
    with open(os.path.join(out, "lift_stats.json"), "w") as f:
        json.dump(stats, f, indent=1, default=str)
    print(json.dumps(stats, indent=1, default=str))
    return 0


if __name__ == "__main__":
    sys.exit(main())
