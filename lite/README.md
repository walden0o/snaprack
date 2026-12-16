# SnapRack Lite

No-Qt rewrite of SnapRack. See `docs/RFC/0001-lite-rewrite.md` for the design
and the footprint budget.

Status: M0 (workspace, measurement harness) and the first slice of M1 (X11
screen capture to PNG).

```
cargo build --release
cargo run --release -- screens           # RandR monitor list + Xft.dpi scale
cargo run --release -- full --path /tmp/shot.png
cargo run --release -- screen --screen 0 --path /tmp/shot.png
cargo run --release -- region --region 10,20,300,200 --path /tmp/shot.png
cargo run --release -- gui --path /tmp/shot.png   # select + annotate (Esc cancels)
cargo run --release -- daemon                     # resident: XFixes clipboard history
```

Annotation keys: `p` pencil, `l` line, `a` arrow, `r` rect, `e` ellipse,
`b` pixelate, `i` invert, `t` text, `n` counter, `1`-`6` palette color,
`[`/`]` thickness, Ctrl+Z undo, Ctrl+C copy to clipboard, Enter confirm,
Esc cancel. A text hint strip at the top-left shows the current tool (the
toolbar is keyboard-driven for now). Text is rendered with fontdue using a
system font (DejaVu Sans / Noto).

## Measured (first M1 slice, Xvfb 1280x900)

| | SnapRack Lite | current Qt overlay |
|---|---:|---:|
| binary | 0.52 MB | 1.86 MB + Qt |
| `full` capture peak RSS | 8.1 MB | 67.8 MB |
| `full` capture peak PSS | 6.5 MB | 24.9 MB |
| `gui` selection overlay RSS | 11.4 MB | 67.8 MB |
| `gui` selection overlay PSS | 9.7 MB | 24.9 MB |
| `gui` annotate phase RSS | 12.0 MB | 67.8 MB |
| `gui` annotate phase PSS | 10.0 MB | 24.9 MB |

## M3-a: clipboard history daemon

`snaprack-lite daemon` watches the CLIPBOARD selection with XFixes
selection-notify events (event-driven, no polling) and stores text and
image/png entries under `<data>/snaprack/snaprack/rack/clipboard/`
(`<id>.txt` / `<id>.png`). Measured: RSS 2.8 MB, PSS 0.87 MB idle.

## M3-e: global hotkey + config reader

`lite/src/config.rs` reads the same `snaprack.ini` (XDG_CONFIG_HOME) as the Qt
build. If `[Shortcuts] TAKE_SCREENSHOT` is set, `daemon` parses it
(`Ctrl+Shift+X` etc.), `XGrabKey`s it on the root window (with CapsLock/NumLock
variants) and spawns `snaprack-lite gui` on press.

## M3-d: rack window (top-edge hover)

`daemon` also owns the rack: a 660x260 override-redirect window at the top
centre. XInput2 raw-motion events (no polling) feed a hot-zone test; after a
400 ms dwell the rack unfolds, leaving starts a 200 ms hide timer. It lists
`rack/screenshots/*.png` as thumbnails and clicking a card puts the PNG on the
CLIPBOARD (xclip). Text uses the X11 core "fixed" font so the daemon never
loads a font rasteriser. `gui` now also appends every capture to
`rack/screenshots/`. Measured with the rack shown: RSS 3.8 MB / PSS 1.8 MB.

## M3-b: tray icon (StatusNotifierItem)

`daemon` registers `org.kde.StatusNotifierItem-<pid>-1` on the session bus and
registers with `org.kde.StatusNotifierWatcher`. Left click (Activate) and
ContextMenu launch `snaprack-lite gui`. A minimal `com.canonical.dbusmenu`
object at `/MenuBar` offers Capture and Quit. Measured: daemon RSS 4.1 MB, idle CPU
0 ticks over 10 s.

## M3-c: settings window

`snaprack-lite config` opens a 560x400 keyboard-driven settings window
(Up/Down select, Space/Enter toggle, S save, Esc close). It reads and rewrites
`snaprack.ini` in place (only the touched keys change; everything else is
preserved). Measured: RSS 4.7 MB / PSS 2.7 MB.

The tray menu now offers Capture / Settings / Quit.

## M5-c: Wayland portal screenshot

`snaprack-lite portal-screenshot [--path FILE]` calls
`org.freedesktop.portal.Screenshot.Screenshot` over D-Bus (zbus), pre-subscribes
to the predicted Request path (handle_token) and reads `results["uri"]`.
`__mock-portal` is a tiny mock Screenshot service used by e2e.

`snaprack-lite portal-shortcut [ID [DESC]]` creates a GlobalShortcuts portal
session, binds the shortcut and spawns `gui` on the Activated signal.
`__mock-global-shortcuts` is the matching test service.

## Packaging / switching the default

`./package.sh [release-binary]` builds `dist/snaprack-lite_<ver>_amd64.deb`
(~0.8 MB, 2.1 MB installed; deps: libc6 only — no Qt). The Qt build stays as
the `snaprack` package; the two do not conflict. To make Lite the default,
install its .deb and point the desktop/global shortcut at `snaprack-lite gui`
(or remove the Qt package). The .desktop entry and a 128 px icon ship in the
package.
