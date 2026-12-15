// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 flameshot-rack contributors

#include "rackplatform.h"

#include <QGuiApplication>
#include <QThread>

#if defined(Q_OS_MACOS)
#include <objc/message.h>
#include <objc/runtime.h>
#elif defined(Q_OS_WIN)
#include <windows.h>
#else
#include <cstdlib>
#include <xcb/xcb.h>
#endif

namespace rackplatform {

bool rackSupported()
{
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    return true;
#else
    // Wayland compositors do not expose the global pointer position, which
    // the edge-hover detection relies on.
    return QGuiApplication::platformName() == QLatin1String("xcb");
#endif
}

bool hotkeysSelfRegistered()
{
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    return true;
#else
    return false;
#endif
}

bool mouseButtonsPressed()
{
#if defined(Q_OS_MACOS)
    // NSEvent.pressedMouseButtons reads the global button state and, unlike
    // keyboard event monitors, requires no accessibility permission.
    return reinterpret_cast<unsigned long (*)(Class, SEL)>(objc_msgSend)(
             objc_getClass("NSEvent"),
             sel_registerName("pressedMouseButtons")) != 0;
#elif defined(Q_OS_WIN)
    const auto down = [](int key) {
        return (GetAsyncKeyState(key) & 0x8000) != 0;
    };
    return down(VK_LBUTTON) || down(VK_RBUTTON) || down(VK_MBUTTON) ||
           down(VK_XBUTTON1) || down(VK_XBUTTON2);
#else
    if (!qGuiApp) {
        return false;
    }
    auto* x11 = qGuiApp->nativeInterface<QNativeInterface::QX11Application>();
    if (!x11 || !x11->connection()) {
        return false;
    }
    xcb_connection_t* connection = x11->connection();
    xcb_screen_t* screen =
      xcb_setup_roots_iterator(xcb_get_setup(connection)).data;
    if (!screen) {
        return false;
    }
    const xcb_query_pointer_cookie_t cookie =
      xcb_query_pointer(connection, screen->root);
    xcb_query_pointer_reply_t* reply =
      xcb_query_pointer_reply(connection, cookie, nullptr);
    if (!reply) {
        return false;
    }
    const bool pressed =
      (reply->mask & (XCB_KEY_BUT_MASK_BUTTON_1 | XCB_KEY_BUT_MASK_BUTTON_2 |
                      XCB_KEY_BUT_MASK_BUTTON_3 | XCB_KEY_BUT_MASK_BUTTON_4 |
                      XCB_KEY_BUT_MASK_BUTTON_5)) != 0;
    free(reply);
    return pressed;
#endif
}

void settleAfterHide()
{
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    // These platforms handle the settle in the daemon's capture path.
#else
    if (qGuiApp) {
        auto* x11 =
          qGuiApp->nativeInterface<QNativeInterface::QX11Application>();
        if (x11 && x11->connection()) {
            // Any round trip flushes the request buffer and returns once the
            // server has executed everything queued before it, the hide
            // included.
            xcb_connection_t* connection = x11->connection();
            free(xcb_get_input_focus_reply(
              connection, xcb_get_input_focus(connection), nullptr));
        }
    }
    QThread::msleep(CompositorSettleMs);
#endif
}

} // namespace rackplatform
