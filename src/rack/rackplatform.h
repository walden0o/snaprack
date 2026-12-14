// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 flameshot-rack contributors

#pragma once

namespace rackplatform {

// Whether the rack (edge-hover window + global pointer polling) can work on
// the current platform session. This is a runtime decision: on Linux it
// depends on the windowing system (X11 yes, Wayland no), on macOS and
// Windows it is a compile-time yes.
bool rackSupported();

// Whether this platform can register application-defined global hotkeys
// itself (macOS: Carbon, Windows: RegisterHotKey). On X11 hotkeys are owned
// by the desktop environment, so flameshot does not register them.
bool hotkeysSelfRegistered();

// Global mouse button state, polled alongside the cursor position. Used to
// suppress rack expansion while the user clicks through menus, window
// buttons and other UI sharing the screen edge with the hot zone.
bool mouseButtonsPressed();

// How long a compositing manager may take to drop a window that was just
// hidden: until it paints its next frame, the window is still on screen.
inline constexpr int CompositorSettleMs = 100;

// Call right after hiding a window that must not show up in a screen grab.
// Makes the window system apply the queued requests, then waits out the
// compositor. X11 only, a no-op elsewhere.
void settleAfterHide();

} // namespace rackplatform
