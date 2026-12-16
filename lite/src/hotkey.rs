// X11 global hotkey helpers: parse a QKeySequence-style string
// ("Ctrl+Shift+X") and resolve it to a (modifiers, keycode) grab.

use x11rb::connection::Connection;
use x11rb::protocol::xproto::{ConnectionExt, ModMask};
use x11rb::rust_connection::RustConnection;

pub struct Hotkey {
    pub mods: ModMask,
    pub keycode: u8,
}

pub fn parse(conn: &RustConnection, spec: &str) -> Option<Hotkey> {
    let mut mods = ModMask::from(0u16);
    let mut key: Option<&str> = None;
    for part in spec.split('+') {
        let p = part.trim();
        if p.is_empty() {
            continue;
        }
        match p.to_ascii_lowercase().as_str() {
            "ctrl" | "control" => mods |= ModMask::CONTROL,
            "shift" => mods |= ModMask::SHIFT,
            "alt" => mods |= ModMask::M1,
            "meta" | "super" | "win" => mods |= ModMask::M4,
            _ => key = Some(p),
        }
    }
    let keysym = keysym_from_name(key?)?;
    let setup = conn.setup();
    for kc in setup.min_keycode..=setup.max_keycode {
        if let Ok(cookie) = conn.get_keyboard_mapping(kc, 1) {
            if let Ok(reply) = cookie.reply() {
                if reply.keysyms.iter().any(|s| *s == keysym) {
                    return Some(Hotkey { mods, keycode: kc });
                }
            }
        }
    }
    None
}

fn keysym_from_name(name: &str) -> Option<u32> {
    let lower = name.to_ascii_lowercase();
    if lower.len() == 1 {
        let c = lower.as_bytes()[0];
        if c.is_ascii_alphanumeric() {
            return Some(c as u32);
        }
    }
    let named = match lower.as_str() {
        "f1" => 0xffbe, "f2" => 0xffbf, "f3" => 0xffc0, "f4" => 0xffc1,
        "f5" => 0xffc2, "f6" => 0xffc3, "f7" => 0xffc4, "f8" => 0xffc5,
        "f9" => 0xffc6, "f10" => 0xffc7, "f11" => 0xffc8, "f12" => 0xffc9,
        "print" => 0xff61, "pause" => 0xff13, "insert" => 0xff63,
        "delete" => 0xffff, "home" => 0xff50, "end" => 0xff57,
        "pageup" | "prior" => 0xff55, "pagedown" | "next" => 0xff56,
        "escape" | "esc" => 0xff1b, "space" => 0x20, "tab" => 0xff09,
        "return" | "enter" => 0xff0d, "backspace" => 0xff08,
        "left" => 0xff51, "up" => 0xff52, "right" => 0xff53, "down" => 0xff54,
        _ => return None,
    };
    Some(named)
}

/// Grab the hotkey on the root window, including the usual lock-modifier
/// variants so CapsLock/NumLock do not hide it. Returns the event mask that
/// must be selected on the root window for KeyPress delivery.
pub fn grab(conn: &RustConnection, root: u32, hk: &Hotkey) -> bool {
    let lock = ModMask::LOCK;
    let num = ModMask::M2;
    let combos = [
        hk.mods,
        hk.mods | lock,
        hk.mods | num,
        hk.mods | lock | num,
    ];
    for m in combos {
        if conn
            .grab_key(false, root, m, hk.keycode, x11rb::protocol::xproto::GrabMode::ASYNC,
                      x11rb::protocol::xproto::GrabMode::ASYNC)
            .is_err()
        {
            return false;
        }
    }
    conn.flush().is_ok()
}
