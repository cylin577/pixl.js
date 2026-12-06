"""Materialize one patched translation unit while keeping the upstream checkout clean."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def prepare(source, patch, destination):
    destination.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=destination.parent) as tmp:
        work = Path(tmp)
        unit = work / "tag_emulation.c"
        unit.write_bytes(source.read_bytes().replace(b"\r\n", b"\n"))
        apply = ["git", "-c", "core.autocrlf=false", "apply", "--no-index"]
        patch_path = str(patch.resolve())
        # An upstream checkout can already contain the exact same change.
        if subprocess.run(apply + ["--reverse", "--check", patch_path],
                          cwd=work, capture_output=True).returncode:
            subprocess.run(apply + [patch_path], cwd=work, check=True)
        os.replace(unit, destination)


if __name__ == "__main__":
    prepare(*(Path(name) for name in sys.argv[1:]))
