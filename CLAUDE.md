# CLAUDE.md — zve10菜单插件 Repository Instructions

Before running any command or guiding a user to flash, update, or restore a Sony ZV-E10 camera, **read [`AGENTS.md`](AGENTS.md) in full**.

## Critical Summary (Always Enforce)

1. **Default Workflow = Pure USB (`astra_usb.py`)**:
   - No RP2040 Pico hardware and no `ziglang` compiler are needed (`prebuilt/armv7/` provides all 8 open-source ARMv7 binaries).
   - Standard 4 steps:
     1. `uv run python astra_usb.py doctor --offline`
     2. `uv run python astra_usb.py import-gen5 --from "<ZV1M2_UNPACKED_ROOT>"`
     3. `uv run python astra_usb.py doctor` (attach an **E-mount lens** before flashing, switch camera to Gen 4 **Still Image / Photo mode**, ensure `FW 2.03` `30110_06.2026060501`, battery >= 50%, USB = Mass Storage, **`Fn`/`C1` NOT pressed after power-on** so `MAPS_V4_HITS=0`, and on Windows bind Zadig `WinUSB` to **both** `054C:0D95` and `054C:0336`)
     4. `uv run python astra_usb.py install --confirm` (or `update-ramlive --c1-idx 63` / `restore --confirm [--purge-g5]`)
2. **Long-Task Timeout & Single USB Handle**:
   - `astra_usb.py backup / install / restore` performs full-partition `O_DIRECT` dumps and 300 MiB SHA-256 readbacks (taking **4–8 minutes**). Always set command timeout **>= 900,000 ms (15 min)** or run in background and wait cleanly. Never run two USB commands concurrently.
3. **Anti-Brick Redlines**:
   - Never touch `nflasha5` (`WBI1`), `nflasha2` (`/setting`), `nflasha3`, or `nflasha7`.
   - **`WBI_DROPPED` (`upm_bootmode=NORM`) compatibility (H16) & `F_PRELOAD_CONFLICT` guard**: If `doctor` reports `WBI_DROPPED | upm_bootmode=NORM` (first 512 B of `nflasha5` zeroed by prior `WBI_DROP` while the `0x200` snapshot stream is intact), it is **natively supported with zero writes to `/dev/nflasha5`** — never attempt to restore the `WBI1` header or edit scripts to bypass gates (if an old checkout hits `F02_WBI1_MAGIC`, run `git pull` first). Hard-stop immediately if `WBI_MODE=INVALID`, `WBI_DROPPED` with `upm_bootmode != NORM`, or **`F_PRELOAD_CONFLICT`** (active `/setting/mode/preload` or `dmode=3p` third-party plugin such as `ZVE10-Plugin` — cannot coexist in `im.elf` and causes `C1` black-screen; uninstall it first, e.g. via SD root `ZVP_UNINSTALL` or `--uninstall` + `--restore-warmboot`, until `doctor` reports empty `preload`).
   - Never run `mount -o remount,rw /usr`, non-`O_DIRECT` `dd`, or any hard-locked legacy script (`solidify_deploy.py`, `emergency_restore_usr.py`, `usb_safe_deploy.py` write modes, `cam.py backup/restore/patch`).
   - Never delete `.astra_local/vault/` or reuse `v4_usb_tx.bundle` across different cameras.
4. **Mandatory Post-Flash Exit & Photo-Mode `C1` Entry**:
   - Turn camera **`OFF` and wait 3 seconds** for the access LED to turn off → **unplug USB cable** → ensure **lens is attached** and turn **`ON`** → bind Gen 4 Still Image Custom Key `C1` to **［阶段曝光中自拍定时］ (Self-timer during Bracket)** (`--c1-idx 63`), ensure the camera is in **Still Image (Photo) mode**, and cycle `OFF -> ON` once.
   - Always boot in Gen 4 **Still Image (Photo) mode** with a lens attached before pressing `C1` to enter Gen 5 ASTRA (do **not** press `C1` in Gen 4 Movie or S&Q mode, which deadlocks GPE init and trips the `fail_v2` fuse; switch to video/S&Q after entering Gen 5).
