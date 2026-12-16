// M3-c: settings window (no toolkit, core-font text).
//
// Keyboard driven: Up/Down select a row, Space/Enter toggles, S writes the
// snaprack.ini file, Esc closes.

use x11rb::connection::Connection;
use x11rb::protocol::xproto::{
    ChangeGCAux, ConnectionExt, CreateWindowAux, EventMask, ImageFormat, WindowClass,
};
use x11rb::protocol::Event;
use x11rb::rust_connection::RustConnection;

struct Item {
    section: &'static str,
    key: &'static str,
    label: &'static str,
    default: bool,
    value: bool,
}

const W: u16 = 560;
const H: u16 = 400;
const ROW_H: usize = 44;
const TOP: i16 = 96;

pub fn run() -> Result<(), String> {
    let (conn, screen_num) =
        x11rb::connect(None).map_err(|e| format!("cannot connect to the X server: {e}"))?;
    let screen = conn.setup().roots[screen_num].clone();
    let cfg = crate::config::Config::load();

    let mut items = vec![
        Item { section: "General", key: "rackEnabled", label: "Rack (top-edge window)", default: true, value: false },
        Item { section: "General", key: "rackClipboardHistory", label: "Clipboard history", default: true, value: false },
        Item { section: "General", key: "checkForUpdates", label: "Check for updates", default: true, value: false },
        Item { section: "General", key: "autoCloseIdleDaemon", label: "Auto-close idle daemon", default: false, value: false },
    ];
    for it in items.iter_mut() {
        it.value = cfg.bool_value(it.section, it.key, it.default);
    }

    let x = ((screen.width_in_pixels as i16) - W as i16) / 2;
    let y = ((screen.height_in_pixels as i16) - H as i16) / 2;
    let win = conn.generate_id().map_err(|e| format!("id: {e}"))?;
    let gc = conn.generate_id().map_err(|e| format!("id: {e}"))?;
    conn.create_window(
        screen.root_depth,
        win,
        screen.root,
        x,
        y,
        W,
        H,
        0,
        WindowClass::INPUT_OUTPUT,
        screen.root_visual,
        &CreateWindowAux::new()
            .background_pixel(0x181818)
            .override_redirect(1)
            .event_mask(EventMask::EXPOSURE | EventMask::KEY_PRESS),
    )
    .map_err(|e| format!("create_window: {e}"))?;
    conn.create_gc(gc, win, &Default::default())
        .map_err(|e| format!("create_gc: {e}"))?;
    let font = conn.generate_id().map_err(|e| format!("id: {e}"))?;
    conn.open_font(font, b"fixed").map_err(|e| format!("open_font: {e}"))?;
    conn.change_gc(gc, &ChangeGCAux::new().font(font)).ok();
    conn.map_window(win).map_err(|e| format!("map: {e}"))?;
    conn.grab_keyboard(false, win, x11rb::CURRENT_TIME, x11rb::protocol::xproto::GrabMode::ASYNC,
                       x11rb::protocol::xproto::GrabMode::ASYNC)
        .map_err(|e| format!("grab_keyboard: {e}"))?;
    conn.flush().ok();

    let mut selected = 0usize;
    let mut frame = vec![0u8; W as usize * H as usize * 4];
    draw(&conn, win, gc, screen.root_depth, &mut frame, &items, selected);

    loop {
        let ev = conn.wait_for_event().map_err(|e| format!("event: {e}"))?;
        match ev {
            Event::Expose(_) => {
                draw(&conn, win, gc, screen.root_depth, &mut frame, &items, selected);
            }
            Event::KeyPress(kp) => {
                let sym = key_sym(&conn, kp.detail);
                match sym {
                    Some(0xff1b) | Some(0x71) => break, // Esc / q
                    Some(0xff52) | Some(0x6b) => {
                        if selected > 0 {
                            selected -= 1;
                        }
                    }
                    Some(0xff54) | Some(0x6a) => {
                        if selected + 1 < items.len() {
                            selected += 1;
                        }
                    }
                    Some(0x20) | Some(0xff0d) => items[selected].value = !items[selected].value,
                    Some(0x73) => {
                        for it in &items {
                            crate::config::set_bool(it.section, it.key, it.value);
                        }
                    }
                    _ => {}
                }
                draw(&conn, win, gc, screen.root_depth, &mut frame, &items, selected);
            }
            _ => {}
        }
    }

    let _ = conn.ungrab_keyboard(x11rb::CURRENT_TIME);
    let _ = conn.destroy_window(win);
    conn.flush().ok();
    Ok(())
}

fn key_sym(conn: &RustConnection, keycode: u8) -> Option<u32> {
    let reply = conn.get_keyboard_mapping(keycode, 1).ok()?.reply().ok()?;
    reply.keysyms.first().copied()
}

fn draw(
    conn: &RustConnection,
    win: u32,
    gc: u32,
    depth: u8,
    frame: &mut [u8],
    items: &[Item],
    selected: usize,
) {
    let w = W as usize;
    let h = H as usize;
    for px in frame.chunks_exact_mut(4) {
        px[0] = 0x18;
        px[1] = 0x18;
        px[2] = 0x18;
        px[3] = 0;
    }
    let top = TOP as usize;
    for (i, _it) in items.iter().enumerate() {
        let y0 = top + i * ROW_H;
        if i == selected {
            fill(frame, w, 16, y0, w - 32, ROW_H - 8, 0x2e);
        }
    }
    conn.put_image(ImageFormat::Z_PIXMAP, win, gc, W, H, 0, 0, 0, depth, frame).ok();
    conn.change_gc(gc, &ChangeGCAux::new().foreground(0xf0f0f0)).ok();
    conn.image_text8(win, gc, 24, 44, b"SnapRack Lite - Settings").ok();
    conn.change_gc(gc, &ChangeGCAux::new().foreground(0x9a9a9a)).ok();
    conn.image_text8(win, gc, 24, 68, b"Up/Down select   Space/Enter toggle   S save   Esc close").ok();
    for (i, it) in items.iter().enumerate() {
        let y = top + i * ROW_H + 24;
        let mark = if it.value { "[x]" } else { "[ ]" };
        let line = format!("{} {}", mark, it.label);
        conn.change_gc(gc, &ChangeGCAux::new().foreground(0xe0e0e0)).ok();
        conn.image_text8(win, gc, 28, y as i16, line.as_bytes()).ok();
    }
    conn.change_gc(gc, &ChangeGCAux::new().foreground(0x8a8a8a)).ok();
    conn.image_text8(win, gc, 24, (h - 20) as i16, b"S returns to the start").ok();
    conn.flush().ok();
}

fn fill(buf: &mut [u8], w: usize, x0: usize, y0: usize, rw: usize, rh: usize, v: u8) {
    for y in y0..y0 + rh {
        for x in x0..x0 + rw {
            let i = (y * w + x) * 4;
            buf[i] = v;
            buf[i + 1] = v;
            buf[i + 2] = v;
            buf[i + 3] = 0;
        }
    }
}
