# SnapRack Lite — status report (end of round 24)

Snapshot of the no-Qt rewrite against RFC 0001.

## Delivered

- **Linux X11: feature parity core** — capture (`full`/`screen`/`region`),
  interactive `gui` overlay with all annotation tools (pencil, line, arrow,
  rect, ellipse, pixelate, invert, text, counter, undo, palette), clipboard
  copy, `--path/-c/-d/-n/--region`, launcher, settings window.
- **Resident daemon**: XFixes clipboard history, top-edge rack (XInput2 hover,
  thumbnails, click-to-copy), StatusNotifierItem tray + DBusMenu
  (Capture/Settings/Quit), XGrabKey hotkey from snaprack.ini.
- **Wayland (portal)**: `portal-screenshot` (xdg-desktop-portal.Screenshot),
  `portal-shortcut` (GlobalShortcuts).
- **Packaging**: `lite/package.sh` → `snaprack-lite_0.1.0_amd64.deb` (805 KB,
  Installed-Size 2072 KB, Depends: libc6 only) — coexists with the Qt build.
- **Tests**: `lite/tools/e2e.py` (28 checks, all pass) + `parity.md` ledger.

## Footprint vs the RFC budget (e2e.py on Xvfb 1280x900)

| metric | Qt build | target | Lite |
|---|---:|---:|---:|
| daemon PSS / RSS | 17.5 / 56.4 MB | 8 / 15 MB | **2.1 / 4.2 MB** |
| overlay annotate PSS / RSS | 24.9 / 67.8 MB | 12 / 30 MB | **10.0 / 12.0 MB** |
| settings PSS | 18.3 MB | 8 MB | **2.7 MB** |
| idle CPU | ~0.2 % | <0.05 % | **0 ticks / 3 s** |
| binary | 1.86 MB + Qt | 2–4 MB | **2.00 MB** |
| .deb | 1.28 MB | — | **0.81 MB** |

All budget numbers are met on Linux/X11.

## Not done (blocked)

- **M4a macOS** and **M4b Windows** backends (RFC 0002 design only).
  This environment has no Rust std target for `aarch64-apple-darwin` /
  `x86_64-pc-windows-msvc`, no macOS SDK, no Win32 headers — backend code
  cannot be compiled or verified here. Unblock: a CI runner per OS, then
  `cargo check --target ...` (see RFC 0002 port order).
- Full Wayland overlay (only portal capture + shortcuts), pin windows,
  text-cursor editing, IME/CJK.
- Full settings page (4 boolean toggles for now).

## How to reproduce

```
cargo build --release            # in lite/
python3 lite/tools/e2e.py --bin target/release/snaprack-lite
./lite/package.sh target/release/snaprack-lite
```
