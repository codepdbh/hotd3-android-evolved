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
    stats, entries = lift_image(exe, catalog, out)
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
