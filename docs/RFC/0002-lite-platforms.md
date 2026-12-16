# SnapRack Lite: platform layer (macOS / Windows)

### Status: Draft — design for M4

M4 needs a platform boundary before any macOS/Windows code can land. This
note fixes the boundary and the per-OS mapping.

## Current coupling (x11rb call sites, 2026-12)

| file | lines | x11rb refs |
|---|---:|---:|
| `lite/src/overlay.rs` | 963 | 24 |
| `lite/src/daemon.rs` | 342 | 11 |
| `lite/src/settings.rs` | 174 | 8 |
| `lite/src/main.rs` | 485 | 5 |
| `lite/src/hotkey.rs` | 88 | 5 |
| `lite/src/rack.rs` | 228 | 4 |
| `lite/src/portal.rs` | 336 | 0 (zbus only) |
| `lite/src/tray.rs` | 196 | 0 (zbus only) |
| `lite/src/config.rs` | 109 | 0 |

Everything portable should stay out of the platform layer: config, storage
layout, annotation tools (`draw_line`, `draw_rect`, ... in `overlay.rs`),
screenshot history, CLI parsing, portal D-Bus calls.

## Target layout

```
lite/src/platform/
  mod.rs        common types: Rect, Monitor { x,y,w,h,scale,primary,name },
                InputEvent { ButtonDown(x,y) | ButtonUp | Motion(x,y) | Key(u32) }
  x11.rs        existing x11rb implementation (moved, unchanged behaviour)
  wayland.rs    portal transport (Screenshot, GlobalShortcuts) + wl_window
  macos.rs      CoreGraphics / AppKit
  windows.rs    GDI / Win32
```

`platform::current()` is a compile-time re-export (`#[cfg]`), no trait objects:
same free-function signatures per backend, so the compiler checks each target
separately.

## Backend contract (free functions)

- `monitors() -> Vec<Monitor>`                     — X11: RandR1.5; mac: CGGetActiveDisplayList; win: EnumDisplayMonitors
- `grab(rect: Rect) -> Result<Vec<u8>, String>`   — RGBA8, top-down (same as today)
- `overlay_create()/show_frame(&[u8])/next_event() -> InputEvent`
  — X11: override-redirect window + put_image; mac: borderless NSWindow + CALayer; win: layered window + UpdateLayeredWindow
- `watch_clipboard(cb: Fn(ClipboardData))`        — X11: XFixes; mac: NSPasteboard changeCount poll (250 ms); win: AddClipboardFormatListener
- `set_clipboard_png(bytes)`
- `watch_pointer()` -> events for the top-edge hot zone — X11: XI2 raw motion; mac: CGEventTap; win: WH_MOUSE_LL
- `grab_hotkey(accel)`                            — X11: XGrabKey; mac: Carbon RegisterEventHotKey; win: RegisterHotKey
- `tray()`                                        — X11/Wayland: SNI (zbus, already portable-ish); mac: NSStatusItem; win: Shell_NotifyIcon
- `portal` (Wayland only)                         — already in `portal.rs` (zbus)

## Per-OS notes

### macOS — M4a (first, it is closer to the current design)

- Capture: `CGDisplayCreateImage` (per display) or ScreenCaptureKit; needs
  Screen Recording permission: `CGPreflightScreenCaptureAccess()` +
  `CGRequestScreenCaptureAccess()` first run.
- Window: borderless NSWindow (`NSWindowStyleMaskBorderless`), content view,
  draw into a CGBitmapContext and set `layer.contents`.
- Input: `NSEvent` local monitor (mouse drag/keys) — no grab needed.
- Hover: `CGEventTap` (requires Accessibility permission) or a NSEvent global
  monitor; fall back to a 250 ms timer once.
- Clipboard: `NSPasteboard.changeCount` (poll 250 ms is fine; <0.05 % CPU).
- Tray: `NSStatusItem` (NSStatusBar).
- Hotkey: Carbon `RegisterEventHotKey` (still the standard).
- Crates: `objc2`, `objc2-app-kit`, `objc2-core-graphics`, `objc2-foundation`.

### Windows — M4b

- Capture: GDI `BitBlt` from the screen DC into a DIB section (simple, no
  DXGI needed for v1); per-monitor DPI awareness via
  `SetProcessDpiAwarenessContext(PER_MONITOR_AWARE_V2)`.
- Window: WS_EX_LAYERED + `UpdateLayeredWindow` (premultiplied BGRA).
- Hover: `SetWindowsHookEx(WH_MOUSE_LL)` (global, no focus requirement).
- Clipboard: `AddClipboardFormatListener` + `WM_CLIPBOARDUPDATE`.
- Tray: `Shell_NotifyIconW` + `WM_CONTEXTMENU` menu.
- Hotkey: `RegisterHotKey`.
- Crates: `windows` (Win32 APIs), `windows-sys`.

## Port order + definition of done

1. M4-0: mechanical `platform` module extraction on Linux (no behaviour change;
   `e2e.py` still green).
2. M4a: macOS backend — capture, overlay, clipboard, tray, hotkey, then e2e
   runs on a macOS runner.
3. M4b: Windows backend — same order.
4. CI: `cargo check --target aarch64-apple-darwin` / `x86_64-pc-windows-msvc`
   on native runners (this container has no std for those targets, so the
   cross-check must live in CI).

## Risks

- Screen Recording / Accessibility TCC prompts on macOS (first-run UX).
- Wayland overlays need xdg-desktop-portal (no direct positioning).
- Windows DWM scaling / per-monitor DPI.
- Platform code cannot be compiled in this environment (no Rust std for the
  targets) — real CI runners required before claiming parity.
