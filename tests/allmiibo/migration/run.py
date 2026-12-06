"""Compile and exercise the checkout's SPIFFS -> LFS migration with fake drivers."""
import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile


HERE = Path(__file__).resolve().parent


def definition(source, name):
    # These firmware files put the terminating brace of a function in column 1.
    # Exclude declarations and refuse ambiguous definitions after a source change.
    pattern = rf"^(?:static\s+)?(?:int|int32_t|void|bool)\s+{name}\s*\([^;{{}}]*\)\s*\{{.*?^\}}"
    matches = re.findall(pattern, source, flags=re.MULTILINE | re.DOTALL)
    if len(matches) != 1:
        raise ValueError(f"Expected one definition of {name}, found {len(matches)}")
    return matches[0]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, default=HERE.parents[2],
                        help="pixl.js checkout containing fw/")
    args = parser.parse_args()
    source = args.source.resolve()
    migrate_c = source / "fw/application/src/mod/vfs/vfs_migrate.c"
    if not migrate_c.is_file():
        parser.exit(2, "Missing fw/application/src/mod/vfs/vfs_migrate.c")

    migrate = migrate_c.read_text(encoding="utf-8")
    with tempfile.TemporaryDirectory(prefix="pixl-migration-") as tmp:
        work = Path(tmp)
        (work / "boards.h").write_text("/* stubbed for the host build */\n")
        (work / "mui_mem.h").write_text(
            "#ifndef MUI_MEM_H\n#define MUI_MEM_H\n#include <stdlib.h>\n"
            "static inline void *mui_mem_malloc(size_t size) { return malloc(size); }\n"
            "static inline void mui_mem_free(void *p) { free(p); }\n#endif\n")
        (work / "cwalk2.h").write_text(
            "#ifndef CWALK2_H\n#define CWALK2_H\n#include <stddef.h>\n#include <stdbool.h>\n"
            "void cwalk_append_segment(char *out_path, const char *path, const char *segment);\n#endif\n")
        (work / "nrf_log.h").write_text("/* stubbed: bodies are extracted without firmware logging */\n")
        defines = "\n".join(re.findall(r"^#define VFS_MIGRATE_[A-Z_]+ .*$", migrate, re.MULTILINE))
        typedef = re.search(r"typedef struct \{.*?\} vfs_migrate_item_t;", migrate, re.DOTALL).group(0)
        (work / "migrate_functions.inc").write_text(
            defines + "\n\n" + typedef + "\n\n" + "\n".join(
                definition(migrate, name) for name in (
                    "_meta_empty", "_migrate_walk", "_migrate_mkdirs", "_migrate_verify_item",
                    "_migrate_rollback", "vfs_migrate_spiffs_to_lfs")), encoding="utf-8")
        exe = work / ("migration_test" if os.name != "nt" else "migration_test.exe")
        cc = os.environ.get("CC") or "gcc"
        subprocess.run([cc, "-std=c11", "-O1", "-Wall",
                        "-I", str(work), "-I", str(source / "fw/application/src/mod/vfs"),
                        "-I", str(source / "fw/components/cwalk/include"),
                        str(HERE / "migration_test.c"),
                        str(source / "fw/application/src/mod/cwalk2.c"),
                        str(source / "fw/components/cwalk/src/cwalk.c"),
                        "-o", str(exe)], check=True)
        return subprocess.run([str(exe)]).returncode


if __name__ == "__main__":
    raise SystemExit(main())
