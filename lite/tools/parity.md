# SnapRack Lite — feature parity ledger

Status of the no-Qt build against the Qt build. Updated as milestones land.
`e2e.py` covers the rows marked **tested**.

| Area | Qt build | Lite | Notes |
|---|---|---|---|
| `full` / `screen` / `region` capture | yes | **yes (tested)** | RandR monitor enumeration, Xft.dpi reported |
| CLI `-p/--path`, `-c/--clipboard`, `-d/--delay`, `-n/--number`, `--region` | yes | **yes (tested)** | `--region` = initial selection in `gui` |
| `gui` interactive selection | yes | **yes (tested)** | drag, Esc cancels |
| Annotation: pencil/line/arrow/rect/ellipse | yes | **yes (tested)** | |
| Annotation: pixelate/invert | yes | **yes** | |
| Annotation: text | yes | **yes, ASCII** | fontdue on demand; IME/CJK missing |
| Annotation: circle counter | yes | **yes (tested)** | |
| Undo/redo | yes | undo only | Ctrl+Z |
| Colour palette / thickness | yes | **yes** | 1-6, `[` `]` |
| Save to file | yes | **yes (tested)** | `--path` |
| Copy to clipboard | yes | **yes, via xclip** | owner is xclip, not the GUI process |
| Pin/anchor windows | yes | no | |
| Launcher window | yes | **yes** | keyboard/mouse menu: Capture/Screen/Full/Settings |
| Delayed capture | yes | no | |
| Daemon (resident) | yes | **yes (tested)** | 4.1 MB RSS / 2.0 MB PSS |
| Clipboard history (text/image) | yes | **yes (tested)** | XFixes, same storage layout |
| Rack window (top edge hover) | yes | **yes (tested)** | thumbnails, click to copy; no search/tabs |
| Tray icon (StatusNotifierItem) | yes | **yes (tested)** | zbus |
| Tray menu | yes | **partial (tested)** | Capture / Settings / Quit |
| Global hotkey | yes (desktop env driven) | **yes (tested)** | XGrabKey from `[Shortcuts]` |
| Settings window | yes | **partial (tested)** | 4 boolean toggles |
| Single instance / D-Bus control | yes | no | |
| Wayland | yes (portal) | **partial: portal screenshot + GlobalShortcuts** | `portal-screenshot` via xdg-desktop-portal.Screenshot; `portal-shortcut` via GlobalShortcuts; verified against mock portals |
| macOS / Windows | yes | no | |
| Config file compatibility | yes | **yes** | same `snaprack.ini`, in-place edits |
| Storage layout compatibility | yes | **yes** | `rack/screenshots`, `rack/clipboard` |

## Budget ledger (RFC targets)

| Metric | Target | Lite now |
|---|---:|---:|
| daemon PSS / RSS | 8 / 15 MB | **2.0 / 4.1 MB** |
| overlay PSS / RSS | 12 / 30 MB | **10.0 / 12.0 MB** |
| settings PSS | 8 MB | **2.6 MB** |
| idle CPU | <0.05 % | **0 ticks/3 s** |
| binary | 2–4 MB | **1.85 MB** |

## Next gaps, in order

1. Wayland backend (portal Screenshot + GlobalShortcuts, wl_pointer for hover).
2. macOS (AppKit/objc2) and Windows (windows crate) backends.
3. Pin windows, launcher, delayed capture, single instance.
4. Text tool IME (CJK) and full annotation shortcut set.
5. Full settings page; more tray menu items.
