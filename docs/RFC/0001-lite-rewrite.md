# SnapRack Lite: a no-Qt rewrite for minimal footprint

### Status: Draft

### Summary

Replace the Qt Widgets implementation with a small native stack (Rust, no Qt
dependency) so the resident cost drops to the floor of what the problem
actually needs: an event-driven background process, a software-rendered
overlay and a tiny settings window.

"One step" means: this is the end-state architecture, not another round of Qt
tuning. The old Qt build stays in-tree as `snaprack-qt` until parity is
reached.

## Why the Qt path stops where it does (measured)

| Metric (this machine) | Now | Qt floor (empty window) |
|---|---:|---:|
| QCoreApplication only | — | 9.1 MB RSS |
| QGuiApplication + QWindow | — | 21.3 MB RSS |
| QApplication + QWidget | 25.4 MB RSS | 6.9 MB PSS |
| daemon, user config | 56.4 MB RSS / 17.5 MB PSS | |
| capture overlay | 67.8 MB RSS / 24.9 MB PSS | |
| settings window | 59.6 MB RSS / 18.3 MB PSS | |

A Qt Widgets process cannot go below ~25 MB RSS / ~6.9 MB PSS before doing
any work; a `QGuiApplication` window is 21.3 MB RSS. So "half of current"
(≈28 MB RSS / 8.8 MB PSS for the daemon) is not reachable by further Qt
trimming — only by not loading Qt.

## Target budget

| | Target | Now |
|---|---:|---:|
| resident daemon (tray + clipboard + hover watch) | **≤ 8 MB PSS / ≤ 15 MB RSS** | 17.5 / 56.4 |
| capture overlay | **≤ 12 MB PSS / ≤ 30 MB RSS** | 24.9 / 67.8 |
| settings window | **≤ 8 MB PSS** | 18.3 |
| idle cpu / wakeups | < 0.05 % / < 5 per s | ~0.2 % / ~29 per s |
| binary (stripped, static-ish) | 2–4 MB, no Qt | 1.86 MB + Qt6 |

## Architecture

- Single executable, subcommands as today (`snaprack`, `gui`, `screen`,
  `full`, `launcher`, `config`). One process unless `gui` is spawned from a
  CLI (like today).
- **No toolkit**. The overlay, rack and settings window are drawn with a CPU
  rasterizer on a raw window (X11 / Win32 / AppKit).
- Event-driven, no polling timers: XInput2 raw motion (only the top-edge band
  is watched), XFixes selection notifications for clipboard, portal for
  Wayland, `WM_CLIPBOARDUPDATE` / `NSPasteboard` change count on win/mac.

### Stack (Linux first)

| Concern | Choice |
|---|---|
| language | Rust 2021, `panic=abort`, LTO, strip |
| X11 | `x11rb` (pure Rust XCB bindings), `x11rb-protocol`, XInput2, XFixes, XShm, XRandR |
| Wayland | `ashpd` (xdg-desktop-portal Screenshot + GlobalShortcuts), `wayland-client` |
| 2D canvas / annotation | `tiny-skia` (CPU, small) |
| text | `cosmic-text` + `swash`; IME via a small native input window (XIM/ibus on X11) |
| tray | `zbus` StatusNotifierItem + DBusMenu (with XEmbed fallback) |
| clipboard | XFixes on X11; portal/wl_data_device on Wayland; Win32 / AppKit native |
| global hotkey | XGrabKey; Win RegisterHotKey; Carbon hotkey (as today) |
| config / storage | same `snaprack.ini` keys and `rack/{screenshots,clipboard}` layout (read-compatible) |

### Modules

1. `core`: config (INI-compatible), storage (same meta/thumb files), logging.
2. `capture`: XShm grab → RGBA; multi-monitor / HiDPI; save/copy.
3. `annotate`: tools (pencil, line, arrow, rect, ellipse, text, counter,
   pixelate, invert, move, undo/redo), color palette & wheel, drag out (pin).
4. `rack`: top-edge window + cards + search/clipboard tabs (same UX).
5. `clipboard`: history of text/images with the same limits and exclusions.
6. `settings`: single-window settings (same options, tabs, helpers).
7. `platform`: x11/wayland/macos/windows backends.

## Milestones

- **M0** workspace + CI (linux x64, then win/mac targets) + measurement
  harness (RSS/PSS/binary size gates in CI).
- **M1** capture core (X11): grab → PNG/save, CLI `screen/full` (no annotate).
- **M2** annotation overlay: all tools + save/copy + pin + launcher.
- **M3** rack + clipboard history + tray + hotkeys + settings + single instance.
- **M4** macOS (objc2/AppKit) and Windows (windows crate) backends.
- **M5** parity tests, switch default on Linux, keep `snaprack-qt` one release.

Rough effort: Linux feature parity 4–6 weeks (1–2 devs); three platforms
2–4 months.

## Risks

- IME (Chinese text input) in the text tool on X11 — needs a native input
  window; prototype in M2.
- Wayland: portal screenshot and GlobalShortcuts are only as good as the
  desktop portal; same as today.
- Tray: SNI not available everywhere → XEmbed fallback.
- Font/rendering quality deltas → parity screenshot tests.
- Two implementations during migration → gate on the feature-parity list.

## Alternatives rejected

- More Qt trimming: ceiling measured above (~−40 % at best). Not enough.
- QtGui-only custom-drawn UI: floor 21.3 MB RSS vs 25.4 (Widgets) — saves
  ~4 MB only.
- GTK4/libadwaita: runtime 25–40 MB, RSS 30–50 MB; not "extreme".
- Tauri/Electron/WebView: 80–200 MB RSS; opposite direction.
- Frame-dropping tricks (poll less, lazy windows): done / bounded, already
  measured; this RFC is the alternative.
