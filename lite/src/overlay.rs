// M2-a: interactive selection overlay for the lite build.
//
// A fullscreen override-redirect window shows the frozen screenshot dimmed;
// dragging selects a rectangle (shown undimmed with a border); releasing
// returns the selection, Escape cancels. Draws by uploading one RGBA frame
// with put_image (no toolkit).

use x11rb::connection::Connection;
use x11rb::protocol::xproto::{
    ConnectionExt, CreateWindowAux, EventMask, GrabMode, ImageFormat, Screen, WindowClass,
};
use x11rb::protocol::Event;
use x11rb::rust_connection::RustConnection;

#[derive(Clone, Copy)]
pub struct Selection {
    pub x: i16,
    pub y: i16,
    pub w: u16,
    pub h: u16,
}

pub fn select_region(
    conn: &RustConnection,
    screen: &Screen,
    orig: &[u8],
    width: u16,
    height: u16,
) -> Result<Option<Selection>, String> {
    let win = conn.generate_id().map_err(|e| format!("id: {e}"))?;
    let gc = conn.generate_id().map_err(|e| format!("id: {e}"))?;

    let event_mask = EventMask::EXPOSURE
        | EventMask::BUTTON_PRESS
        | EventMask::BUTTON_RELEASE
        | EventMask::POINTER_MOTION
        | EventMask::KEY_PRESS;

    conn.create_window(
        screen.root_depth,
        win,
        screen.root,
        0,
        0,
        width,
        height,
        0,
        WindowClass::INPUT_OUTPUT,
        screen.root_visual,
        &CreateWindowAux::new()
            .background_pixel(0)
            .override_redirect(1)
            .event_mask(event_mask),
    )
    .map_err(|e| format!("create_window: {e}"))?;
    conn.create_gc(gc, win, &Default::default())
        .map_err(|e| format!("create_gc: {e}"))?;
    conn.map_window(win).map_err(|e| format!("map: {e}"))?;

    conn.grab_pointer(
        false,
        win,
        event_mask,
        GrabMode::ASYNC,
        GrabMode::ASYNC,
        x11rb::NONE,
        x11rb::NONE,
        x11rb::CURRENT_TIME,
    )
    .map_err(|e| format!("grab_pointer: {e}"))?;
    conn.grab_keyboard(false, win, x11rb::CURRENT_TIME, GrabMode::ASYNC, GrabMode::ASYNC)
        .map_err(|e| format!("grab_keyboard: {e}"))?;
    conn.flush().map_err(|e| format!("flush: {e}"))?;

    let mut frame = vec![0u8; orig.len()];
    let mut start: Option<(i16, i16)> = None;
    let mut cur: (i16, i16) = (0, 0);
    let mut dragging = false;

    draw(conn, win, gc, screen.root_depth, orig, &mut frame, width, height, None);
    conn.flush().ok();

    loop {
        let ev = conn
            .wait_for_event()
            .map_err(|e| format!("wait_for_event: {e}"))?;
        match ev {
            Event::Expose(_) => {
                let sel = if dragging { Some(norm(start, cur)) } else { None };
                draw(conn, win, gc, screen.root_depth, orig, &mut frame, width, height, sel);
                conn.flush().ok();
            }
            Event::ButtonPress(bp) => {
                if bp.detail == 1 {
                    start = Some((bp.event_x, bp.event_y));
                    cur = (bp.event_x, bp.event_y);
                    dragging = true;
                }
            }
            Event::MotionNotify(m) => {
                if dragging {
                    cur = (m.event_x, m.event_y);
                    let sel = Some(norm(start, cur));
                    draw(conn, win, gc, screen.root_depth, orig, &mut frame, width, height, sel);
                    conn.flush().ok();
                }
            }
            Event::ButtonRelease(br) => {
                if dragging && br.detail == 1 {
                    dragging = false;
                    cur = (br.event_x, br.event_y);
                    let s = norm(start, cur);
                    if s.w >= 2 && s.h >= 2 {
                        let _ = conn.ungrab_pointer(x11rb::CURRENT_TIME);
                        let _ = conn.ungrab_keyboard(x11rb::CURRENT_TIME);
                        let _ = conn.destroy_window(win);
                        conn.flush().ok();
                        return Ok(Some(s));
                    }
                }
            }
            Event::KeyPress(kp) => {
                if is_escape(conn, kp.detail) {
                    let _ = conn.ungrab_pointer(x11rb::CURRENT_TIME);
                    let _ = conn.ungrab_keyboard(x11rb::CURRENT_TIME);
                    let _ = conn.destroy_window(win);
                    conn.flush().ok();
                    return Ok(None);
                }
            }
            _ => {}
        }
    }
}

fn norm(a: Option<(i16, i16)>, b: (i16, i16)) -> Selection {
    let (x0, y0) = a.unwrap_or(b);
    let (x1, y1) = b;
    let x = x0.min(x1);
    let y = y0.min(y1);
    let w = (x0.max(x1) - x).max(0) as u16;
    let h = (y0.max(y1) - y).max(0) as u16;
    Selection { x, y, w, h }
}

fn is_escape(conn: &RustConnection, keycode: u8) -> bool {
    // XK_Escape = 0xff1b; look it up in the current keyboard mapping.
    if let Ok(cookie) = conn.get_keyboard_mapping(keycode, 1) {
        if let Ok(reply) = cookie.reply() {
            if let Some(sym) = reply.keysyms.first() {
                return *sym == 0xff1b;
            }
        }
    }
    keycode == 9
}

fn draw(
    conn: &RustConnection,
    win: u32,
    gc: u32,
    depth: u8,
    orig: &[u8],
    frame: &mut [u8],
    width: u16,
    height: u16,
    sel: Option<Selection>,
) {
    let w = width as usize;
    let h = height as usize;
    for y in 0..h {
        for x in 0..w {
            let i = (y * w + x) * 4;
            let (r, g, b) = (orig[i], orig[i + 1], orig[i + 2]);
            let (nr, ng, nb) = if inside(sel, x, y, w, h) {
                (r, g, b)
            } else {
                ((r as u16 * 55 / 100) as u8, (g as u16 * 55 / 100) as u8, (b as u16 * 55 / 100) as u8)
            };
            // ZPixmap 24-bit depth wants BGRX, little endian.
            frame[i] = nb;
            frame[i + 1] = ng;
            frame[i + 2] = nr;
            frame[i + 3] = 0;
        }
    }
    if let Some(s) = sel {
        let (x0, y0) = (s.x.max(0) as usize, s.y.max(0) as usize);
        let x1 = ((s.x as i32 + s.w as i32).min(width as i32).max(0)) as usize;
        let y1 = ((s.y as i32 + s.h as i32).min(height as i32).max(0)) as usize;
        for y in y0..y1.min(h) {
            for x in x0..x1.min(w) {
                if x == x0 || y == y0 || x + 1 == x1 || y + 1 == y1 {
                    let i = (y * w + x) * 4;
                    frame[i] = 0xe4;
                    frame[i + 1] = 0x84;
                    frame[i + 2] = 0x35;
                    frame[i + 3] = 0;
                }
            }
        }
    }
    conn.put_image(
        ImageFormat::Z_PIXMAP,
        win,
        gc,
        width,
        height,
        0,
        0,
        0,
        depth,
        frame,
    )
    .ok();
}

fn inside(sel: Option<Selection>, x: usize, y: usize, w: usize, h: usize) -> bool {
    let _ = (w, h);
    match sel {
        None => false,
        Some(s) => {
            let sx = s.x as i32;
            let sy = s.y as i32;
            let sw = s.w as i32;
            let sh = s.h as i32;
            let x = x as i32;
            let y = y as i32;
            x >= sx && x < sx + sw && y >= sy && y < sy + sh
        }
    }
}
