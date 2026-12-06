"""Compile and exercise the checkout's card-save transaction with an in-memory FDS."""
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
    parser.add_argument("--upstream", action="store_true", help="exercise the unpatched submodule translation unit")
    args = parser.parse_args()
    rfid = args.source.resolve() / "fw/components/chameleon-ultra/firmware/application/src/rfid"
    tag = rfid / "nfctag"
    if not (tag / "tag_emulation.c").is_file():
        parser.exit(2, "Missing Chameleon sources. From the selected checkout run:\n"
                    "  git submodule update --init -- fw/components/chameleon-ultra\n")
    mf1 = (tag / "hf/nfc_mf1.c").read_text(encoding="utf-8")
    source = args.source.resolve()
    with tempfile.TemporaryDirectory(prefix="pixl-card-save-") as tmp:
        work = Path(tmp)
        card_source = tag / "tag_emulation.c"
        if not args.upstream:
            patch = source / "fw/application/src/app/chameleon/port/card-save-retry.patch"
            prepared = work / "card_emulation.inc"
            subprocess.run([sys.executable, str(source / "fw/scripts/prepare_card_source.py"),
                            str(card_source), str(patch), str(prepared)], check=True)
            card_source = prepared
        save = card_source.read_text(encoding="utf-8")
        for header in ("netdata.h", "utils.h"):
            (work / header).write_text("/* No radio/SDK calls in these functions. */\n")
        (work / "app_util.h").write_text(
            "#define PACKED __attribute__((packed))\n"
            "#define STATIC_ASSERT(expr) _Static_assert(expr, #expr)\n")
        (work / "mf1_functions.inc").write_text("\n".join(definition(mf1, name) for name in (
            "get_block_max_by_tag_type", "get_information_size_by_tag_type",
            "nfc_tag_mf1_data_savecb", "nfc_tag_mf1_set_write_mode")), encoding="utf-8")
        (work / "save_function.inc").write_text("\n".join(definition(save, name) for name in (
            "save_data_by_tag_type", "tag_emulation_save_data", "tag_emulation_change_slot", "tag_emulation_init")), encoding="utf-8")
        port = source / "fw/application/src/app/chameleon/port/fds_utils.c"
        (work / "fds_function.inc").write_text(definition(port.read_text(encoding="utf-8"), "fds_write_sync"), encoding="utf-8")
        drivers = source / "fw/application/src/mod/vfs"
        (work / "driver_functions.inc").write_text("\n".join(
            definition((drivers / name).read_text(encoding="utf-8"), function) for name, function in (
                ("vfs_driver_lfs.c", "vfs_lfs_write_file_data"), ("vfs_driver_spiffs.c", "vfs_spiffs_write_file_data"))),
            encoding="utf-8")
        menu = source / "fw/application/src/app/chameleon/scene/chameleon_scene_menu_card_write_mode_select.c"
        (work / "menu_function.inc").write_text(definition(menu.read_text(encoding="utf-8"),
            "chameleon_scene_menu_card_write_mode_select_on_event"), encoding="utf-8")
        exe = work / ("card_save.exe" if os.name == "nt" else "card_save")
        cc = os.environ.get("CC") or "gcc"
        flags = ["-std=c11", "-O1", "-fshort-enums"]
        if "mingw" in subprocess.check_output([cc, "-dumpmachine"], text=True).lower():
            flags.append("-mno-ms-bitfields")
        subprocess.run([cc, *flags, "-I", str(work), "-I", str(tag), "-I", str(rfid),
                        str(HERE / "card_save.c"), str(rfid / "crc_utils.c"), "-o", str(exe)], check=True)
        return subprocess.run([str(exe)]).returncode


if __name__ == "__main__":
    raise SystemExit(main())
