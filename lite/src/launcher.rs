// Launcher window: a small keyboard/mouse-driven menu (Capture, Screen,
// Full, Settings). Same minimalist core-font drawing as the settings window.

use x11rb::connection::Connection;
use x11rb::protocol::xproto::{
    ChangeGCAux, ConnectionExt, CreateWindowAux, EventMask, ImageFormat, WindowClass,
};
use x11rb::protocol::Event;
use x11rb::rust_connection::RustConnection;

const W: u16 = 420;
const H: u16 = 260;
const ROW_H: usize = 44;
const TOP: i16 = 70;

struct Entry {
    label: &'static str,
    cmd: &'static str,
}

const ENTRIES: &[Entry] = &[
    Entry { label: "Capture screenshot", cmd: "gui" },
    Entry { label: "Capture screen", cmd: "screen" },
    Entry { label: "Capture full screen", cmd: "full" },
    Entry { label: "Settings", cmd: "config" },
];

pub fn run() -> Result<(), String> {
    let (conn, screen_num) =
        x11rb::connect(None).map_err(|e| format!("cannot connect to the X server: {e}"))?;
    let screen = conn.setup().roots[screen_num].clone();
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
            .event_mask(EventMask::EXPOSURE | EventMask::KEY_PRESS | EventMask::BUTTON_PRESS),
    )
    .map_err(|e| format!("create_window: {e}"))?;
    conn.create_gc(gc, win, &Default::default())
        .map_err(|e| format!("create_gc: {e}"))?;
    let font = conn.generate_id().map_err(|e| format!("id: {e}"))?;
    conn.open_font(font, b"fixed").map_err(|e| format!("open_font: {e}"))?;
    conn.change_gc(gc, &ChangeGCAux::new().font(font)).ok();
    conn.map_window(win).map_err(|e| format!("map: {e}"))?;
    conn.grab_keyboard(false, win, x11rb::CURRENT_TIME,
                       x11rb::protocol::xproto::GrabMode::ASYNC,
                       x11rb::protocol::xproto::GrabMode::ASYNC)
        .map_err(|e| format!("grab_keyboard: {e}"))?;
    conn.flush().ok();

    let mut selected = 0usize;
    let mut frame = vec![0u8; W as usize * H as usize * 4];
    draw(&conn, win, gc, screen.root_depth, &mut frame, selected);

    loop {
        let ev = conn.wait_for_event().map_err(|e| format!("event: {e}"))?;
        match ev {
            Event::Expose(_) => draw(&conn, win, gc, screen.root_depth, &mut frame, selected),
            Event::ButtonPress(bp) => {
                let y0 = TOP as i32;
                let idx = ((bp.event_y as i32 - y0) / ROW_H as i32).max(0) as usize;
                if idx < ENTRIES.len() {
                    selected = idx;
                    run_entry(&conn, win, &ENTRIES[idx]);
                    break;
                }
            }
            Event::KeyPress(kp) => {
                let sym = key_sym(&conn, kp.detail);
                match sym {
                    Some(0xff1b) => break,
                    Some(0xff52) => selected = selected.saturating_sub(1),
                    Some(0xff54) => {
                        if selected + 1 < ENTRIES.len() {
                            selected += 1;
                        }
                    }
                    Some(0xff0d) => {
                        run_entry(&conn, win, &ENTRIES[selected]);
                        break;
                    }
                    _ => {}
                }
                draw(&conn, win, gc, screen.root_depth, &mut frame, selected);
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
    conn.get_keyboard_mapping(keycode, 1)
        .ok()?
        .reply()
        .ok()?
        .keysyms
        .first()
        .copied()
}

fn run_entry(conn: &RustConnection, win: u32, e: &Entry) {
    let _ = conn.ungrab_keyboard(x11rb::CURRENT_TIME);
    let _ = conn.destroy_window(win);
    conn.flush().ok();
    if let Ok(exe) = std::env::current_exe() {
        let _ = std::process::Command::new(exe).arg(e.cmd).spawn();
    }
}

fn draw(conn: &RustConnection, win: u32, gc: u32, depth: u8, frame: &mut [u8], selected: usize) {
    let w = W as usize;
    let h = H as usize;
    for px in frame.chunks_exact_mut(4) {
        px[0] = 0x18;
        px[1] = 0x18;
        px[2] = 0x18;
        px[3] = 0;
    }
    let top = TOP as usize;
    for (i, _e) in ENTRIES.iter().enumerate() {
        let y0 = top + i * ROW_H;
        if i == selected {
            fill(frame, w, 16, y0, w - 32, ROW_H - 8, 0x2e);
        }
    }
    conn.put_image(ImageFormat::Z_PIXMAP, win, gc, W, H, 0, 0, 0, depth, frame).ok();
    conn.change_gc(gc, &ChangeGCAux::new().foreground(0xf0f0f0)).ok();
    conn.image_text8(win, gc, 24, 40, b"SnapRack Lite").ok();
    conn.change_gc(gc, &ChangeGCAux::new().foreground(0x9a9a9a)).ok();
    conn.image_text8(win, gc, 24, 60, b"Up/Down select   Enter run   Esc close").ok();
    conn.change_gc(gc, &ChangeGCAux::new().foreground(0xe0e0e0)).ok();
    for (i, e) in ENTRIES.iter().enumerate() {
        let y = top + i * ROW_H + 24;
        conn.image_text8(win, gc, 28, y as i16, e.label.as_bytes()).ok();
    }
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
