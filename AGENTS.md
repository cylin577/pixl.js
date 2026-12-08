# AGENTS.md

Embedded firmware (nRF52 C) + Vue 2 web app repo for Pixl.js — a fork of the original Espruino Pixl.js focused on Amiibo emulation. No JS/C test runner exists — verification is building the firmware.

## Layout

- `fw/` — firmware (nRF52 SDK Makefile build).
- `web/` — Vue 2 + Element UI browser app (BLE file transfer companion).
- `hw/` — hardware (KiCad). `hw/RevA|RevB/RevC` = LCD PCB revisions; `hw/OLED/` = separate OLED board by @xiaohai (gitlab.com/xiaohai/pixl.js). Two independent board designs share one firmware via `BOARD=` define.
- `assets/` — README/device photos (referenced by README.md).
- `gh-pages/` — prebuilt static bundle for the GitHub Pages site (build artifacts, not source).
- `pixl.js.code-workspace`, `.vscode/` — VS Code workspace: `tasks.json` runs `make all flash_openocd -j8`.
- `docs/{en,zh,it}/` — user/build docs; `docs/en/03-Build-Firmware.md` is the build reference.

## Device & emulation stack (bottom-up)

nRF52832 SoC (BLE radio + NFC-A Type 2 tag peripheral) + SPI display (LCD ST7789 / OLED SSD1306 per board) + SPI flash.

- `fw/application/src/hal/` — HAL: `hal_nfc_t2t.c` (NFC Type 2 tag on nRF's NFCT peripheral), `hal_{internal,spi}_flash.c`, `hal_spi_bus.c`. errata workarounds live in `hal_nfc_t2t.c` per `nfc_fixes.h`.
- `fw/application/src/ntag/` — NTAG21x tag emulation core (`ntag_emu_v2.c`: emulated tag state machine over HAL NFC; `ntag_store.c`: tag dump persistence). Amiibo emulation = writing an Amiibo dump into this emulated NTAG.
- `fw/application/src/amiidb/` — Amiibo database (generated via `amiibo_db_gen.py`): lookup by character/game/series (`db_amiibo.c`, `db_game.c`, `db_link.c`, `db_search.c`).
- `fw/components/` submodules: mlib (containers), tlsf (allocator), cwalk (paths), spiffs + littlefs (filesystems), ChameleonUltra (forked for card-emulation protocol compat).
- `fw/application/src/mod/` — device modules: `vfs/` (VFS layer over spiffs/littlefs drivers; device storage browsed over BLE by `web/`), `ble/` (`ble_main.c` BLE stack glue, `ble_amiibolink.c` AmiiboLink service, `ble_df_driver.c` DFU-style driver service), `df/` (data-transfer protocol core: `df_core.c` + per-protocol handlers `df_proto_vfs.c`, `df_proto_info.c`), `settings.c`, `cache.c`.
- `fw/application/src/mui/` — mini UI framework (`mui_core.c`, `mui_canvas.c`, `mui_element.c`, `mui_anim.c`) drawn to the SPI display; locale strings from `src/i18n/`.
- `fw/application/src/core/` — mini-app registry + launcher (`mini_app_registry.c`, `mini_app_launcher.c`). Apps in `src/app/`: `amiibo` (emulator), `amiibolink`, `amiidb`, `ble` (file transfer, pairs with `web/`), `chameleon` (card emulator, port layer adapts ChameleonUltra), `desktop`, `game`, `player`, `settings`, `status_bar`.
- `fw/application/src/main.c` — C entrypoint; `src/boards/board_{oled,lcd}.h` hold per-board pin maps.

BLE protocols documented in `docs/en/05+1-ble_protocol.md` (file transfer), `docs/en/05+2-ble_protocol_extra.md` (PixLink always-on control plane) and `05+2-amiibolink_ble.md` (AmiiboLink) — keep web/ and firmware in sync with these when changing either side.

## Firmware build

Requires nRF52 SDK via env var `NRF52_SDK_ROOT` (Makefile: `SDK_ROOT := $(NRF52_SDK_ROOT)`). Easiest stock path: Docker image `solosky/nrf52-sdk:latest` (`fw/docker/Dockerfile`).

**Native arm64 builds work on this host — no Docker/qemu.** Use locally; CI stays canonical for public releases. From `fw/`:

```bash
SDK=/home/user/pixl/toolchain/nRF5_SDK_17.1.0_ddde560
V=<release tag, e.g. v2.27.12>   # pass explicitly (HEAD is not an exact tag; default → main_<sha>)
OPT='-Os -ffunction-sections -fdata-sections -fno-unwind-tables -fno-asynchronous-unwind-tables'
LDFLAGS="$OPT -mthumb -mabi=aapcs -L$SDK/modules/nrfx/mdk -T../ld/application.ld -mcpu=cortex-m4 -mfloat-abi=hard -mfpu=fpv4-sp-d16 -Wl,--gc-sections --specs=nano.specs"
# app-only compile check: exit 0 + _build/pixljs.hex = success; LCD adds OUTPUT_DIRECTORY=../_build_lcd
env NRF52_SDK_ROOT=$SDK make app BOARD=OLED RELEASE=1 APP_VERSION=$V -j5 PASS_LINKER_INPUT_VIA_FILE=0 OPT="$OPT" LDFLAGS="$LDFLAGS"
```

Full release build — three targets per board, in order; **never `make all -j5`** (ota races `pixljs.hex`):

```bash
for B in OLED LCD; do
  OUT=""; [ "$B" = LCD ] && OUT="OUTPUT_DIRECTORY=../_build_lcd"
  env NRF52_SDK_ROOT=$SDK make bl  BOARD=$B RELEASE=1 APP_VERSION=$V -j5 $OUT PASS_LINKER_INPUT_VIA_FILE=0 OPT="$OPT"
  env NRF52_SDK_ROOT=$SDK make app BOARD=$B RELEASE=1 APP_VERSION=$V -j5 $OUT PASS_LINKER_INPUT_VIA_FILE=0 OPT="$OPT" LDFLAGS="$LDFLAGS"
  env NRF52_SDK_ROOT=$SDK make ota BOARD=$B RELEASE=1 APP_VERSION=$V -j5 $OUT PASS_LINKER_INPUT_VIA_FILE=0
done
```

Outputs: `_build/pixljs_all.hex`, `_build/pixljs_ota_$V-OLED.zip`, same under `_build_lcd` for LCD.

Native env prerequisites — live in `/home/user/pixl/toolchain/` (persistent; the old `/tmp/opencode` location was lost to a reboot, do not put toolchain back in `/tmp`): SDK extracted at the path above (`components/toolchain/gcc/Makefile.posix` → `/usr/bin/`, native arm64 GCC 13.2.1; `GNU_VERSION ?= 9.3.1` is just a label); micro-ecc object: previously built by a GCC 9 toolchain (now lost) with `uECC_OPTIMIZATION_LEVEL=0` because the bootloader only fits FLASH that way — on the next build, first try system GCC 13 + `uECC_OPTIMIZATION_LEVEL=0` and only fetch GCC 9 (`gcc-arm-none-eabi 9-2020-q2`) if the bootloader overflows (GCC 9 can't build the firmware itself — C99 label bug in `ntag_emu_v2.c`); `/home/user/pixl/toolchain/bin/nrfutil6` = pc-nrfutil 6.1.7 venv (system nrfutil is v8, lacks `pkg`; PyPI has no 6.1.7 — install via `pip install --ignore-requires-python --no-deps git+https://github.com/NordicSemiconductor/pc-nrfutil@v6.1.7` plus `click cryptography pyserial pyyaml protobuf==3.20.3 ecdsa intelhex crcmod tqdm pyspinel piccata pc-ble-driver-py==0.11.4`, and the wrapper script must export `PROTOCOL_BUFFERS_PYTHON_IMPLEMENTATION=python` because python 3.12 + old pb2 need the pure-python decoder); `/home/user/pixl/toolchain/bin/mergehex` = intelhex-based shim replacing Nordic mergehex (`-m a.hex [b.hex ...] -o out.hex`, overlap-checked); `fw/bootloader/priv.pem` present. Zips contain `manifest.json`, `.bin`, signed `.dat`.

- `PASS_LINKER_INPUT_VIA_FILE=0` mandatory with `-j5` (SDK `dump.mk` writes make banners into linker input); `-fno-unwind-tables` + dropping `-u _printf_float` needed to fit FLASH — local artifacts valid but not byte-identical to CI (no float formatting in NRF_LOG).
- Stale root-owned `.d` files from Docker era break builds: `sudo rm -rf fw/_build fw/_build_lcd` (`make clean` alone insufficient).
- Toolchain now survives reboots (persistent `/home/user/pixl/toolchain/`); only the micro-ecc object needs rebuilding after an SDK refresh (see prerequisites above — try GCC 13 first). The old `/tmp/opencode` copy is gone; anything still pointing there is stale.

CI (canonical public-release path):

```
gh workflow run pixl.js-fw.yml --ref main    # manual build of main
gh run watch                                 # then fetch artifacts:
gh run download <run-id> -n pixljs_fw_OLED -D out/
```

Pushes to `develop`/tags and PRs to `develop` also trigger it; a `main` push does not, so use `workflow_dispatch` after committing to `main`. Publishing a release on the fork triggers CI, which uploads six zips and overwrites the release body — apply custom notes AFTER CI finishes. If Actions is disabled on the fork, **ask the user to re-enable it**, never work around by uploading local artifacts. On x86-64 Docker is fine (pass `git config --global --add safe.directory "*"` inside container — mounted repo trips git ownership check).

```
git submodule update --init --recursive   # required: fw/components/* are submodules
cd fw && make all BOARD=OLED RELEASE=1    # or BOARD=LCD
```

- `BOARD ?= OLED` by default (fw/application/Makefile:13); selected via `BOARD_$(BOARD)` define.
- Build order is fixed: bootloader → app → ota (`make all`). Clean with `make clean` (removes `fw/_build/`).
- Outputs: `fw/_build/pixjs_all.hex` (firmware), `fw/_build/pixjs_ota_vXXXX.zip` (OTA package).
- `APP_VERSION` defaults to GitHub run number in CI; set manually when building locally.
- Flash targets (fw/application/Makefile): `make flash` (binary via nrfjprog), `make flash_softdevice`, `make flash_ocd` (openocd, configs in `fw/application/openocd/`).
- SDK config: `fw/application/config/sdk_config.h`; linker scripts in `fw/ld/`.

## Bootloader + DFU

- `fw/bootloader/` — secure DFU bootloader. `make privgen` generates `priv.pem` (keep safe — OTA packages are signed with it); `make settingsgen` after building app+bl.
- OTA package via nrfutil: `--hw-version 52`, `--sd-req 0x0103` (softdevice s112), `--application-version` must increment each release (see `fw/bootloader/readme.md`).
- Local flashable packs for the user's OLED units (currently bluecyber's App88, S112 7.2.0) live in `/home/user/pixl/dfu-ota/` with a README flash order; served to the phone via `miniserve /home/user/pixl/dfu-ota`.
- SD+BL migration packages (`ota_sd_bl`) built by CI ship `--bootloader-version 1`, which fails the device-side version check — the init packet `fw_version` must be strictly greater than the installed counter (App88-era units: 88). `/home/user/pixl/flash-test/resign.py <zip> <fw_version> <out.zip>` patches `fw_version` inside the init packet and re-signs with `priv.pem` (protobuf edited in place, ECDSA r||s signature over the command message).
- DFU update flow: hold button while installing battery → BLE device "pixl dfu" → nrf Connect → DFU tab → transfer zip. Unstable battery voltage causes mysterious interrupts.

## Codegen (do not hand-edit generated data)

`fw/application/Makefile` invokes `fw/scripts/*.py` during build (Python 3, deps in `fw/scripts/requirements.txt`):
- `amiibo_db_gen.py` — Amiibo database → generated C sources. Source data: `fw/data/amiidb_{amiibo,game,link}.csv` (character/game/series names, EN+ZH).
- `i18n_gen.py` — translations → `fw/application/src/i18n/` (`*.c` per locale, e.g. `zh_Hans.c`) plus generated `string_id.h` / `language_list.h`; only the languages listed in `fw/data/i18n_languages.txt` are compiled (currently EN + ZH). Edit source translation files (`fw/data/i18n.csv`) and `i18n_languages.txt`, not generated output.
- `font_data_gen.py` — CJK/font data; glyphs = every non-ASCII char found in `application/src/i18n/` (`*.c` and `*.h` — `language_list.h` holds the language-menu descriptions) + `application/src/amiidb/` + `fw/data/chinese3.txt`; runs `bdfconv` binaries shipped in `fw/scripts/` (per-OS: `bdfconv.exe`, `bdfconv_linux`, `bdfconv_macos_universal`) over `fw/data/*.bdf`. **Not run by `make all`** — after changing any translatable/UI/DB strings, re-run `python3 scripts/font_data_gen.py` (on non-x86 hosts, run it inside the `solosky/nrf52-sdk` docker image since `bdfconv_linux` is x86-64) or the new characters will silently render blank.
- `resource_gen.py`, `version_gen.py` — app icons/resources/version. Icons source: `fw/resources/{aseprite,bmp}/app_*_32x32.{aseprite,bmp}`.
- Standalone (not invoked by build): `amiibo_tree_gen.py`, `key_data_gen.py`, `video_clip_gen.py`.

## Web app

`cd web && npm install && npm run dev` (webpack-dev-server, old toolchain: webpack 2, babel 6 — needs old Node; don't "modernize" casually). `npm run build` → `web/dist/`. `web/Makefile` wraps install/dev/build.

- `web/src/lib/` — BLE protocol implementation: `pixl.ble.js` (BLE transport), `pixl.proto.js` (pixl data-transfer protocol); mirrors the firmware `mod/df/` protocol.
- `web/src/i18n/` — web translations (`*_js` per locale), separate files from firmware i18n.
- `web/src/router/` — vue-router routes; `RealApp.vue`/`App.vue` app shells.

## Conventions

- This repo is a fork: **do not open pull requests to the upstream repository.** Work directly on `main` (commit and push there; CI runs via `workflow_dispatch` when needed). Do **not** create feature branches unless the user explicitly says they will open a PR. Tag a release only when asked.
- Firmware follows `.clang-format` at repo root / `fw/.clang-format`.
- Docs exist in en/zh/it — update all three (or at least en) when changing user-facing docs. Docs are trilingual; firmware data (CSVs, i18n) is bilingual EN+ZH.
- GPL 2.0: no Nintendo-licensed assets (keys, raw Amiibo data) in source. `key_retail.bin` is user-supplied at runtime (uploaded to device storage root), never committed.
- CI: `.github/workflows/pixl.js-fw.yml` builds both boards on `solosky/nrf52-sdk:latest` with `APP_VERSION=$GITHUB_RUN_NUMBER`.
- `fw/docs/` — internal firmware notes (`fw_readme.txt`, `notes.txt`), not user docs.
