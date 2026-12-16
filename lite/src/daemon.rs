// M3-a: resident daemon — starts with XFixes clipboard history (no polling).
//
// Watches the CLIPBOARD selection through XFixes selection-notify events,
// reads the new contents (text or image/png) and stores entries in the same
// layout the Qt build uses: <data>/snaprack/snaprack/rack/clipboard/.

use std::env;
use std::fs;
use std::time::{Duration, Instant};
use std::path::PathBuf;

use x11rb::connection::Connection;
use x11rb::protocol::xfixes::{ConnectionExt as XfixesConnectionExt, SelectionEventMask};
use x11rb::protocol::xproto::{
    Atom, AtomEnum, ChangeWindowAttributesAux, ConnectionExt, CreateWindowAux, EventMask,
    WindowClass,
};
use x11rb::protocol::Event;
use x11rb::rust_connection::RustConnection;

enum Pending {
    Idle,
    Targets,
    Text,
    Image,
}

pub fn run_daemon() -> Result<(), String> {
    let (conn, screen_num) =
        x11rb::connect(None).map_err(|e| format!("cannot connect to the X server: {e}"))?;
    let screen = conn.setup().roots[screen_num].clone();

    let win = conn.generate_id().map_err(|e| format!("id: {e}"))?;
    conn.create_window(
        screen.root_depth,
        win,
        screen.root,
        0,
        0,
        1,
        1,
        0,
        WindowClass::INPUT_OUTPUT,
        screen.root_visual,
        &CreateWindowAux::new().event_mask(EventMask::NO_EVENT),
    )
    .map_err(|e| format!("create_window: {e}"))?;

    let clipboard = intern(&conn, b"CLIPBOARD")?;
    conn.xfixes_query_version(5, 0)
        .map_err(|e| format!("xfixes query: {e}"))?
        .reply()
        .map_err(|e| format!("xfixes reply: {e}"))?;
    conn.xfixes_select_selection_input(
        win,
        clipboard,
        SelectionEventMask::SET_SELECTION_OWNER,
    )
    .map_err(|e| format!("xfixes select: {e}"))?
    .check()
    .map_err(|e| format!("xfixes select check: {e}"))?;
    conn.flush().map_err(|e| format!("flush: {e}"))?;

    // Optional global hotkey from the same snaprack.ini the Qt build reads.
    let cfg = crate::config::Config::load();
    if let Some(spec) = cfg.value("Shortcuts", "TAKE_SCREENSHOT") {
        if let Some(hk) = crate::hotkey::parse(&conn, spec) {
            if crate::hotkey::grab(&conn, screen.root, &hk) {
                conn.change_window_attributes(
                    screen.root,
                    &ChangeWindowAttributesAux::new().event_mask(EventMask::KEY_PRESS),
                )
                .ok();
                conn.flush().ok();
                eprintln!("hotkey: grabbed {spec}");
            }
        }
    }

    eprintln!("snaprack-lite daemon: watching CLIPBOARD");
    let prop = intern(&conn, b"_SNAPRACK_CLIP")?;
    let targets_atom = intern(&conn, b"TARGETS")?;
    let image_png = intern(&conn, b"image/png")?;
    let utf8 = intern(&conn, b"UTF8_STRING")?;
    let string_atom = AtomEnum::STRING.into();
    let mut pending = Pending::Idle;
    let mut seq: u64 = 0;
    let mut last_hotkey: Option<Instant> = None;

    loop {
        let ev = conn.wait_for_event().map_err(|e| format!("event: {e}"))?;
        match ev {
            Event::XfixesSelectionNotify(e) if e.selection == clipboard => {
                // Ask what targets the new owner offers, then pick one.
                conn.convert_selection(win, clipboard, targets_atom, prop, x11rb::CURRENT_TIME)
                    .map_err(|e| format!("convert_selection: {e}"))?;
                conn.flush().ok();
                pending = Pending::Targets;
            }
            Event::KeyPress(_) => {
                // A grab can surface more than one event for one press; only
                // one launch per press.
                let now = Instant::now();
                if last_hotkey
                    .map(|t| now.duration_since(t) < Duration::from_millis(600))
                    .unwrap_or(false)
                {
                    continue;
                }
                last_hotkey = Some(now);
                eprintln!("hotkey: launching gui");
                if let Ok(exe) = std::env::current_exe() {
                    let _ = std::process::Command::new(exe).arg("gui").spawn();
                }
            }
            Event::SelectionNotify(e) => {
                if e.property == x11rb::NONE {
                    pending = Pending::Idle;
                    continue;
                }
                let prop = e.property;
                let reply = conn
                    .get_property(true, win, prop, AtomEnum::ANY, 0, u32::MAX / 4)
                    .map_err(|e| format!("get_property: {e}"))?
                    .reply()
                    .map_err(|e| format!("get_property reply: {e}"))?;
                match pending {
                    Pending::Targets => {
                        let atoms: Vec<u32> = reply
                            .value
                            .chunks_exact(4)
                            .map(|c| u32::from_le_bytes([c[0], c[1], c[2], c[3]]))
                            .collect();
                        if atoms.contains(&image_png) {
                            conn.convert_selection(win, clipboard, image_png, prop, x11rb::CURRENT_TIME)
                                .map_err(|e| format!("convert image: {e}"))?;
                            conn.flush().ok();
                            pending = Pending::Image;
                        } else if atoms.contains(&utf8) || atoms.contains(&string_atom) {
                            let target = if atoms.contains(&utf8) { utf8 } else { string_atom };
                            conn.convert_selection(win, clipboard, target, prop, x11rb::CURRENT_TIME)
                                .map_err(|e| format!("convert text: {e}"))?;
                            conn.flush().ok();
                            pending = Pending::Text;
                        } else {
                            pending = Pending::Idle;
                        }
                    }
                    Pending::Text => {
                        if let Ok(text) = String::from_utf8(reply.value) {
                            if !text.is_empty() && text.len() <= 1024 * 1024 {
                                seq += 1;
                                let id = new_id(seq);
                                let dir = clipboard_dir();
                                let _ = fs::create_dir_all(&dir);
                                let path = dir.join(format!("{id}.txt"));
                                if fs::write(&path, text.as_bytes()).is_ok() {
                                    restrict(&dir);
                                    eprintln!("clipboard text {} bytes -> {}", text.len(), id);
                                }
                            }
                        }
                        pending = Pending::Idle;
                    }
                    Pending::Image => {
                        let data = reply.value;
                        if !data.is_empty() && data.len() <= 32 * 1024 * 1024 {
                            seq += 1;
                            let id = new_id(seq);
                            let dir = clipboard_dir();
                            let _ = fs::create_dir_all(&dir);
                            let path = dir.join(format!("{id}.png"));
                            if fs::write(&path, &data).is_ok() {
                                restrict(&dir);
                                eprintln!("clipboard image {} bytes -> {}", data.len(), id);
                            }
                        }
                        pending = Pending::Idle;
                    }
                    Pending::Idle => {}
                }
            }
            _ => {}
        }
    }
}

fn intern(conn: &RustConnection, name: &[u8]) -> Result<Atom, String> {
    conn.intern_atom(false, name)
        .map_err(|e| format!("intern: {e}"))?
        .reply()
        .map(|r| r.atom)
        .map_err(|e| format!("intern reply: {e}"))
}

fn clipboard_dir() -> PathBuf {
    let base = env::var_os("XDG_DATA_HOME")
        .map(PathBuf::from)
        .unwrap_or_else(|| {
            PathBuf::from(env::var_os("HOME").unwrap_or_default()).join(".local/share")
        });
    base.join("snaprack").join("snaprack").join("rack").join("clipboard")
}

fn new_id(seq: u64) -> String {
    let ms = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .map(|d| d.as_millis() as u64)
        .unwrap_or(0);
    format!("lite-{ms:x}-{seq:x}")
}

#[cfg(unix)]
fn restrict(dir: &PathBuf) {
    use std::os::unix::fs::PermissionsExt;
    let _ = fs::set_permissions(dir, fs::Permissions::from_mode(0o700));
}
#[cfg(not(unix))]
fn restrict(_dir: &PathBuf) {}
