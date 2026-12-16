// M2-a: interactive selection overlay for the lite build.
//
// A fullscreen override-redirect window shows the frozen screenshot dimmed;
// dragging selects a rectangle (shown undimmed with a border); releasing
// returns the selection, Escape cancels. Draws by uploading one RGBA frame
// with put_image (no toolkit).

use std::sync::OnceLock;

use x11rb::connection::Connection;
use x11rb::protocol::xproto::{
    ChangeGCAux, ConnectionExt, CreateWindowAux, EventMask, GrabMode, ImageFormat, Screen,
    WindowClass,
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
    initial: Option<Selection>,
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
    let mut sel = initial;

    draw(conn, win, gc, screen.root_depth, orig, &mut frame, width, height, sel);
    conn.flush().ok();

    loop {
        let ev = conn
            .wait_for_event()
            .map_err(|e| format!("wait_for_event: {e}"))?;
        match ev {
            Event::Expose(_) => {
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
                    sel = Some(norm(start, cur));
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
                    sel = Some(s);
                }
            }
            Event::KeyPress(kp) => {
                if is_enter(conn, kp.detail) {
                    if let Some(s) = sel {
                        if s.w >= 2 && s.h >= 2 {
                            let _ = conn.ungrab_pointer(x11rb::CURRENT_TIME);
                            let _ = conn.ungrab_keyboard(x11rb::CURRENT_TIME);
                            let _ = conn.destroy_window(win);
                            conn.flush().ok();
                            return Ok(Some(s));
                        }
                    }
                }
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

fn is_enter(conn: &RustConnection, keycode: u8) -> bool {
    // XK_Return = 0xff0d, XK_KP_Enter = 0xff8d.
    if let Ok(cookie) = conn.get_keyboard_mapping(keycode, 1) {
        if let Ok(reply) = cookie.reply() {
            if let Some(sym) = reply.keysyms.first() {
                return *sym == 0xff0d || *sym == 0xff8d;
            }
        }
    }
    keycode == 36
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

// ---------------------------------------------------------------------------
// M2-b: annotation editor over the selected region.
// ---------------------------------------------------------------------------

#[derive(Clone, Copy, PartialEq)]
enum Tool {
    Pencil,
    Line,
    Arrow,
    Rect,
    Ellipse,
    Pixelate,
    Invert,
    Text,
    Counter,
}

const TEXT_SIZE: f32 = 24.0;

struct TextEdit {
    x: i32,
    y: i32,
    text: String,
}

struct Undo {
    x: u32,
    y: u32,
    w: u32,
    h: u32,
    data: Vec<u8>,
}

pub fn annotate(
    conn: &RustConnection,
    screen: &Screen,
    mut canvas: Vec<u8>,
    width: u16,
    height: u16,
    sel: Selection,
) -> Result<Option<Vec<u8>>, String> {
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
    // Core "fixed" font for the hint strip: the server renders it, so no
    // font rasteriser is loaded until the text tool is actually used.
    let font = conn.generate_id().map_err(|e| format!("id: {e}"))?;
    conn.open_font(font, b"fixed")
        .map_err(|e| format!("open_font: {e}"))?;
    conn.change_gc(gc, &ChangeGCAux::new().font(font)).ok();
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

    let w = width as usize;
    let h = height as usize;
    let mut frame = vec![0u8; canvas.len()];
    let mut undo: Vec<Undo> = Vec::new();
    let mut tool = Tool::Pencil;
    let palette: [[u8; 4]; 6] = [
        [255, 0, 0, 255],
        [0, 180, 0, 255],
        [0, 90, 255, 255],
        [255, 215, 0, 255],
        [255, 140, 0, 255],
        [255, 255, 255, 255],
    ];
    let mut color = palette[0];
    let mut thickness: i32 = 4;

    let mut dragging = false;
    let mut drag_start: (i32, i32) = (0, 0);
    let mut cur: (i32, i32) = (0, 0);
    let mut stroke: Vec<(i32, i32)> = Vec::new();
    let mut text_edit: Option<TextEdit> = None;
    let mut counter_next: i32 = 1;

    // Preview is drawn straight onto the frame (BGRX) instead of a second
    // full-screen copy: that keeps the overlay ~4.6 MB smaller.
    let paint = |tool: Tool, canvas: &Vec<u8>, frame: &mut Vec<u8>,
                  dragging: bool, drag_start: (i32, i32), cur: (i32, i32), stroke: &Vec<(i32, i32)>,
                  text_edit: Option<&TextEdit>, color: [u8; 4], thickness: i32| {
        render(frame, canvas, w, h, sel);
        let bc = [color[2], color[1], color[0], 255];
        if dragging {
            match tool {
                Tool::Pencil => {
                    for i in 1..stroke.len() {
                        draw_line(frame, w, h, stroke[i - 1], stroke[i], bc, thickness);
                    }
                }
                Tool::Line => draw_line(frame, w, h, drag_start, cur, bc, thickness),
                Tool::Arrow => draw_arrow(frame, w, h, drag_start, cur, bc, thickness),
                Tool::Rect => draw_rect(frame, w, h, drag_start, cur, bc, thickness),
                Tool::Ellipse => draw_ellipse(frame, w, h, drag_start, cur, bc, thickness),
                Tool::Pixelate => draw_pixelate(frame, w, h, drag_start, cur),
                Tool::Invert => draw_invert(frame, w, h, drag_start, cur),
                _ => {}
            }
        }
        if let Some(te) = text_edit {
            draw_text(frame, w, h, te.x, te.y, &te.text, TEXT_SIZE, bc);
        }
        if dragging || text_edit.is_some() {
            draw_border(frame, w, h, sel);
        }
        draw_toolbar(frame, w, h);
    };

    paint(tool, &canvas, &mut frame, false, drag_start, cur, &stroke, text_edit.as_ref(), color, thickness);
    put(conn, win, gc, screen.root_depth, width, height, &frame, tool);

    loop {
        let ev = conn.wait_for_event().map_err(|e| format!("wait_for_event: {e}"))?;
        match ev {
            Event::Expose(_) => {
                paint(tool, &canvas, &mut frame, dragging, drag_start, cur, &stroke, text_edit.as_ref(), color, thickness);
                put(conn, win, gc, screen.root_depth, width, height, &frame, tool);
            }
            Event::ButtonPress(bp) if bp.detail == 1 => {
                let (px, py) = (bp.event_x as i32, bp.event_y as i32);
                if tool == Tool::Counter {
                    let r = 18i32;
                    let (bx, by, bw, bh) = clip_bbox(px - r, py - r, 2 * r + 1, 2 * r + 1, w, h);
                    if bw > 0 && bh > 0 {
                        let prev = extract(&canvas, w, bx, by, bw, bh);
                        draw_counter(&mut canvas, w, h, px, py, counter_next, color);
                        undo.push(Undo { x: bx as u32, y: by as u32, w: bw as u32, h: bh as u32, data: prev });
                        counter_next += 1;
                    }
                } else if tool == Tool::Text {
                    text_edit = Some(TextEdit { x: px, y: py, text: String::new() });
                } else {
                    dragging = true;
                    drag_start = (px, py);
                    cur = drag_start;
                    stroke.clear();
                    stroke.push(drag_start);
                }
                paint(tool, &canvas, &mut frame, dragging, drag_start, cur, &stroke, text_edit.as_ref(), color, thickness);
                put(conn, win, gc, screen.root_depth, width, height, &frame, tool);
            }
            Event::MotionNotify(m) => {
                if dragging {
                    cur = (m.event_x as i32, m.event_y as i32);
                    if tool == Tool::Pencil {
                        stroke.push(cur);
                    }
                    paint(tool, &canvas, &mut frame, dragging, drag_start, cur, &stroke, text_edit.as_ref(), color, thickness);
                    put(conn, win, gc, screen.root_depth, width, height, &frame, tool);
                }
            }
            Event::ButtonRelease(br) if br.detail == 1 && dragging => {
                dragging = false;
                cur = (br.event_x as i32, br.event_y as i32);
                if tool == Tool::Pencil {
                    stroke.push(cur);
                }
                let (bx, by, bw, bh) = if tool == Tool::Pencil {
                    bbox_of_points(&stroke, thickness)
                } else {
                    bbox_of_points(&[drag_start, cur], thickness)
                };
                let (bx, by, bw, bh) = clip_bbox(bx, by, bw, bh, w, h);
                if bw > 0 && bh > 0 {
                    let prev = extract(&canvas, w, bx, by, bw, bh);
                    if tool == Tool::Pencil {
                        for i in 1..stroke.len() {
                            draw_line(&mut canvas, w, h, stroke[i - 1], stroke[i], color, thickness);
                        }
                    } else {
                        match tool {
                            Tool::Line => draw_line(&mut canvas, w, h, drag_start, cur, color, thickness),
                            Tool::Arrow => draw_arrow(&mut canvas, w, h, drag_start, cur, color, thickness),
                            Tool::Rect => draw_rect(&mut canvas, w, h, drag_start, cur, color, thickness),
                            Tool::Ellipse => draw_ellipse(&mut canvas, w, h, drag_start, cur, color, thickness),
                            Tool::Pixelate => draw_pixelate(&mut canvas, w, h, drag_start, cur),
                            Tool::Invert => draw_invert(&mut canvas, w, h, drag_start, cur),
                            _ => {}
                        }
                    }
                    undo.push(Undo { x: bx as u32, y: by as u32, w: bw as u32, h: bh as u32, data: prev });
                }
                paint(tool, &canvas, &mut frame, false, drag_start, cur, &stroke, text_edit.as_ref(), color, thickness);
                put(conn, win, gc, screen.root_depth, width, height, &frame, tool);
            }
            Event::KeyPress(kp) => {
                if text_edit.is_some() {
                    let sym = key_sym(conn, kp.detail);
                    if sym == Some(0xff1b) {
                        text_edit = None;
                    } else if sym == Some(0xff08) {
                        if let Some(te) = text_edit.as_mut() { te.text.pop(); }
                    } else if sym == Some(0xff0d) || sym == Some(0xff8d) {
                        if let Some(te) = text_edit.take() {
                            if !te.text.is_empty() {
                                let (tx, ty, tw, th) = text_bbox(te.x, te.y, &te.text, TEXT_SIZE);
                                let (bx, by, bw, bh) = clip_bbox(tx, ty, tw, th, w, h);
                                if bw > 0 && bh > 0 {
                                    let prev = extract(&canvas, w, bx, by, bw, bh);
                                    draw_text(&mut canvas, w, h, te.x, te.y, &te.text, TEXT_SIZE, color);
                                    undo.push(Undo { x: bx as u32, y: by as u32, w: bw as u32, h: bh as u32, data: prev });
                                }
                            }
                        }
                    } else if let Some(c) = key_printable(conn, kp.detail, kp.state) {
                        if let Some(te) = text_edit.as_mut() { te.text.push(c); }
                    }
                    paint(tool, &canvas, &mut frame, false, drag_start, cur, &stroke, text_edit.as_ref(), color, thickness);
                    put(conn, win, gc, screen.root_depth, width, height, &frame, tool);
                    continue;
                }
                if let Some(c) = key_char(conn, kp.detail) {
                    match c {
                        'p' => tool = Tool::Pencil,
                        'l' => tool = Tool::Line,
                        'a' => tool = Tool::Arrow,
                        'r' => tool = Tool::Rect,
                        'e' => tool = Tool::Ellipse,
                        'b' => tool = Tool::Pixelate,
                        'i' => tool = Tool::Invert,
                        't' => tool = Tool::Text,
                        'n' => tool = Tool::Counter,
                        '1'..='6' => color = palette[(c as u8 - b'1') as usize],
                        '[' => thickness = (thickness - 1).max(1),
                        ']' => thickness = (thickness + 1).min(20),
                        'c' if kp.state.contains(x11rb::protocol::xproto::KeyButMask::CONTROL) => {
                            let out = crop_region(&canvas, w, sel);
                            copy_to_clipboard(&out, sel.w, sel.h);
                            cleanup(conn, win);
                            return Ok(Some(out));
                        }
                        'z' => {
                            if kp.state.contains(x11rb::protocol::xproto::KeyButMask::CONTROL) {
                                if let Some(u) = undo.pop() {
                                    put_region(&mut canvas, w, u.x as usize, u.y as usize, u.w as usize, u.h as usize, &u.data);
                                    paint(tool, &canvas, &mut frame, false, drag_start, cur, &stroke, text_edit.as_ref(), color, thickness);
                                    put(conn, win, gc, screen.root_depth, width, height, &frame, tool);
                                }
                            }
                        }
                        '\r' | '\n' => {
                            let out = crop_region(&canvas, w, sel);
                            cleanup(conn, win);
                            return Ok(Some(out));
                        }
                        _ => {}
                    }
                }
                if is_escape(conn, kp.detail) {
                    cleanup(conn, win);
                    return Ok(None);
                }
            }
            _ => {}
        }
    }
}

fn cleanup(conn: &RustConnection, win: u32) {
    let _ = conn.ungrab_pointer(x11rb::CURRENT_TIME);
    let _ = conn.ungrab_keyboard(x11rb::CURRENT_TIME);
    let _ = conn.destroy_window(win);
    conn.flush().ok();
}

fn put(
    conn: &RustConnection,
    win: u32,
    gc: u32,
    depth: u8,
    width: u16,
    height: u16,
    frame: &[u8],
    tool: Tool,
) {
    conn.put_image(ImageFormat::Z_PIXMAP, win, gc, width, height, 0, 0, 0, depth, frame).ok();
    let text = format!(
        "tool: {}   p pen  l line  a arrow  r rect  e ellipse  b pixel  i invert  t text  n counter   1-6 color  [ ] size  Ctrl+Z undo  Ctrl+C copy  Enter save  Esc cancel",
        tool_label(tool)
    );
    let max_chars = ((width as usize).saturating_sub(32)) / 6;
    let text: String = text.chars().take(max_chars).collect();
    conn.change_gc(gc, &ChangeGCAux::new().foreground(0xdedede)).ok();
    conn.image_text8(win, gc, 12, 24, text.as_bytes()).ok();
    conn.flush().ok();
}

fn key_char(conn: &RustConnection, keycode: u8) -> Option<char> {
    if let Ok(cookie) = conn.get_keyboard_mapping(keycode, 1) {
        if let Ok(reply) = cookie.reply() {
            if let Some(sym) = reply.keysyms.first() {
                let s = *sym;
                if s >= 0x20 && s <= 0x7e {
                    let c = s as u8 as char;
                    return Some(c.to_ascii_lowercase());
                }
                if s == 0xff0d || s == 0xff8d {
                    return Some('\r');
                }
                if s == 0xff1b {
                    return Some('\x1b');
                }
            }
        }
    }
    None
}

/// Dim everything outside the selection, keep the selection bright, draw border.
fn render(frame: &mut [u8], src: &[u8], w: usize, h: usize, sel: Selection) {
    for y in 0..h {
        for x in 0..w {
            let i = (y * w + x) * 4;
            let xi = x as i32;
            let yi = y as i32;
            let inside = xi >= sel.x as i32
                && xi < sel.x as i32 + sel.w as i32
                && yi >= sel.y as i32
                && yi < sel.y as i32 + sel.h as i32;
            let (r, g, b) = (src[i], src[i + 1], src[i + 2]);
            let (nr, ng, nb) = if inside {
                (r, g, b)
            } else {
                ((r as u16 * 55 / 100) as u8, (g as u16 * 55 / 100) as u8, (b as u16 * 55 / 100) as u8)
            };
            frame[i] = nb;
            frame[i + 1] = ng;
            frame[i + 2] = nr;
            frame[i + 3] = 0;
        }
    }
    draw_border(frame, w, h, sel);
}

fn draw_border(frame: &mut [u8], w: usize, h: usize, sel: Selection) {
    let x0 = sel.x as i32;
    let y0 = sel.y as i32;
    let x1 = (x0 + sel.w as i32).min(w as i32);
    let y1 = (y0 + sel.h as i32).min(h as i32);
    for x in x0.max(0)..x1 {
        for y in [y0, y1 - 1] {
            if y >= 0 && (y as usize) < h && (x as usize) < w {
                let i = (y as usize * w + x as usize) * 4;
                frame[i] = 0xe4;
                frame[i + 1] = 0x84;
                frame[i + 2] = 0x35;
            }
        }
    }
    for y in y0.max(0)..y1 {
        for x in [x0, x1 - 1] {
            if x >= 0 && (x as usize) < w && (y as usize) < h {
                let i = (y as usize * w + x as usize) * 4;
                frame[i] = 0xe4;
                frame[i + 1] = 0x84;
                frame[i + 2] = 0x35;
            }
        }
    }
}

fn extract(buf: &[u8], w: usize, x: i32, y: i32, bw: i32, bh: i32) -> Vec<u8> {
    let mut out = Vec::with_capacity(bw as usize * bh as usize * 4);
    for row in 0..bh as usize {
        let start = ((y as usize + row) * w + x as usize) * 4;
        out.extend_from_slice(&buf[start..start + bw as usize * 4]);
    }
    out
}

fn put_region(buf: &mut [u8], w: usize, x: usize, y: usize, bw: usize, bh: usize, data: &[u8]) {
    for row in 0..bh {
        let start = (y + row) * w * 4 + x * 4;
        buf[start..start + bw * 4].copy_from_slice(&data[row * bw * 4..(row + 1) * bw * 4]);
    }
}

fn bbox_of_points(pts: &[(i32, i32)], t: i32) -> (i32, i32, i32, i32) {
    if pts.is_empty() { return (0, 0, 0, 0); }
    let mut minx = i32::MAX; let mut miny = i32::MAX; let mut maxx = i32::MIN; let mut maxy = i32::MIN;
    for &(x, y) in pts {
        minx = minx.min(x - t); miny = miny.min(y - t);
        maxx = maxx.max(x + t); maxy = maxy.max(y + t);
    }
    (minx, miny, maxx - minx, maxy - miny)
}

fn clip_bbox(x: i32, y: i32, w: i32, h: i32, fw: usize, fh: usize) -> (i32, i32, i32, i32) {
    let x0 = x.max(0);
    let y0 = y.max(0);
    let x1 = (x + w).min(fw as i32);
    let y1 = (y + h).min(fh as i32);
    (x0, y0, (x1 - x0).max(0), (y1 - y0).max(0))
}

fn setp(buf: &mut [u8], w: usize, h: usize, x: i32, y: i32, c: [u8; 4]) {
    if x < 0 || y < 0 || x as usize >= w || y as usize >= h { return; }
    let i = (y as usize * w + x as usize) * 4;
    buf[i] = c[0]; buf[i + 1] = c[1]; buf[i + 2] = c[2]; buf[i + 3] = c[3];
}

fn draw_line(buf: &mut [u8], w: usize, h: usize, a: (i32, i32), b: (i32, i32), c: [u8; 4], t: i32) {
    let minx = a.0.min(b.0) - t; let miny = a.1.min(b.1) - t;
    let maxx = a.0.max(b.0) + t; let maxy = a.1.max(b.1) + t;
    let dx = (b.0 - a.0) as f64; let dy = (b.1 - a.1) as f64;
    let len2 = dx * dx + dy * dy;
    let r = (t as f64 / 2.0).max(0.5);
    for y in miny..=maxy {
        for x in minx..=maxx {
            let px = (x - a.0) as f64; let py = (y - a.1) as f64;
            let d = if len2 == 0.0 { (px * px + py * py).sqrt() } else {
                let u = ((px * dx + py * dy) / len2).clamp(0.0, 1.0);
                let qx = px - u * dx; let qy = py - u * dy;
                (qx * qx + qy * qy).sqrt()
            };
            if d <= r { setp(buf, w, h, x, y, c); }
        }
    }
}

fn draw_arrow(buf: &mut [u8], w: usize, h: usize, a: (i32, i32), b: (i32, i32), c: [u8; 4], t: i32) {
    draw_line(buf, w, h, a, b, c, t);
    let ang = ((b.1 - a.1) as f64).atan2((b.0 - a.0) as f64);
    let len = 12f64.max(t as f64 * 3.0);
    for s in [-1.0f64, 1.0] {
        let x = b.0 as f64 + len * (ang + s * std::f64::consts::PI / 7.0).cos();
        let y = b.1 as f64 + len * (ang + s * std::f64::consts::PI / 7.0).sin();
        draw_line(buf, w, h, b, (x as i32, y as i32), c, t);
    }
}

fn draw_rect(buf: &mut [u8], w: usize, h: usize, a: (i32, i32), b: (i32, i32), c: [u8; 4], t: i32) {
    let (x0, y0) = (a.0.min(b.0), a.1.min(b.1));
    let (x1, y1) = (a.0.max(b.0), a.1.max(b.1));
    for x in x0..=x1 {
        for k in 0..t { setp(buf, w, h, x, y0 + k, c); setp(buf, w, h, x, y1 - k, c); }
    }
    for y in y0..=y1 {
        for k in 0..t { setp(buf, w, h, x0 + k, y, c); setp(buf, w, h, x1 - k, y, c); }
    }
}

fn draw_ellipse(buf: &mut [u8], w: usize, h: usize, a: (i32, i32), b: (i32, i32), c: [u8; 4], t: i32) {
    let cx = (a.0 + b.0) as f64 / 2.0; let cy = (a.1 + b.1) as f64 / 2.0;
    let rx = ((b.0 - a.0).abs() as f64 / 2.0).max(1.0); let ry = ((b.1 - a.1).abs() as f64 / 2.0).max(1.0);
    let minx = (cx - rx - t as f64) as i32; let maxx = (cx + rx + t as f64) as i32;
    let miny = (cy - ry - t as f64) as i32; let maxy = (cy + ry + t as f64) as i32;
    let eps = 1.5 / rx.min(ry);
    for y in miny..=maxy {
        for x in minx..=maxx {
            let v = ((x as f64 - cx) / rx).powi(2) + ((y as f64 - cy) / ry).powi(2);
            if (v - 1.0).abs() <= eps { setp(buf, w, h, x, y, c); }
        }
    }
}

fn draw_pixelate(buf: &mut [u8], w: usize, h: usize, a: (i32, i32), b: (i32, i32)) {
    let (x0, y0) = (a.0.min(b.0), a.1.min(b.1));
    let (x1, y1) = (a.0.max(b.0), a.1.max(b.1));
    let block = 16i32;
    let mut by = y0;
    while by <= y1 {
        let mut bx = x0;
        while bx <= x1 {
            let bw = block.min(x1 - bx + 1);
            let bh = block.min(y1 - by + 1);
            let mut r = 0u64; let mut g = 0u64; let mut bl = 0u64; let mut n = 0u64;
            for y in by..by + bh { for x in bx..bx + bw {
                if x >= 0 && y >= 0 && (x as usize) < w && (y as usize) < h {
                    let i = (y as usize * w + x as usize) * 4;
                    r += buf[i] as u64; g += buf[i + 1] as u64; bl += buf[i + 2] as u64; n += 1;
                }
            }}
            if n > 0 {
                let c = [(r / n) as u8, (g / n) as u8, (bl / n) as u8, 255];
                for y in by..by + bh { for x in bx..bx + bw { setp(buf, w, h, x, y, c); } }
            }
            bx += block;
        }
        by += block;
    }
}

fn draw_invert(buf: &mut [u8], w: usize, h: usize, a: (i32, i32), b: (i32, i32)) {
    let (x0, y0) = (a.0.min(b.0), a.1.min(b.1));
    let (x1, y1) = (a.0.max(b.0), a.1.max(b.1));
    for y in y0..=y1 { for x in x0..=x1 {
        if x >= 0 && y >= 0 && (x as usize) < w && (y as usize) < h {
            let i = (y as usize * w + x as usize) * 4;
            buf[i] = 255 - buf[i]; buf[i + 1] = 255 - buf[i + 1]; buf[i + 2] = 255 - buf[i + 2];
        }
    }}
}


fn key_sym(conn: &RustConnection, keycode: u8) -> Option<u32> {
    let cookie = conn.get_keyboard_mapping(keycode, 1).ok()?;
    let reply = cookie.reply().ok()?;
    reply.keysyms.first().copied()
}

fn key_printable(conn: &RustConnection, keycode: u8, state: x11rb::protocol::xproto::KeyButMask) -> Option<char> {
    use x11rb::protocol::xproto::KeyButMask as K;
    let cookie = conn.get_keyboard_mapping(keycode, 1).ok()?;
    let reply = cookie.reply().ok()?;
    let shift = state.contains(K::SHIFT) ^ state.contains(K::LOCK);
    let sym = if shift && reply.keysyms.len() > 1 {
        reply.keysyms[1]
    } else {
        *reply.keysyms.first()?
    };
    if sym == 0 { return None; }
    if (0x20..=0x7e).contains(&sym) { return Some(sym as u8 as char); }
    if sym >= 0x0100_0000 { return char::from_u32(sym - 0x0100_0000); }
    None
}

static FONT: OnceLock<Option<fontdue::Font>> = OnceLock::new();

fn font() -> Option<&'static fontdue::Font> {
    FONT.get_or_init(|| {
        let candidates = [
            "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
            "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
            "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
            "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
            "/System/Library/Fonts/Supplemental/Arial.ttf",
            "C:\\Windows\\Fonts\\arial.ttf",
        ];
        for path in candidates {
            if let Ok(data) = std::fs::read(path) {
                if let Ok(f) = fontdue::Font::from_bytes(
                    data,
                    fontdue::FontSettings { load_substitutions: false, ..Default::default() },
                ) {
                    return Some(f);
                }
            }
        }
        None
    })
    .as_ref()
}

pub(crate) fn text_bbox(x: i32, y: i32, text: &str, size: f32) -> (i32, i32, i32, i32) {
    let wpx = match font() {
        Some(f) => {
            let mut w = 0.0f32;
            for ch in text.chars() { w += f.metrics(ch, size).advance_width; }
            w
        }
        None => text.chars().count() as f32 * size * 0.6,
    };
    (x, y, wpx.ceil() as i32 + 2, (size * 1.4).ceil() as i32)
}

pub(crate) fn draw_text(buf: &mut [u8], w: usize, h: usize, x: i32, y: i32, text: &str, size: f32, color: [u8; 4]) -> i32 {
    let Some(f) = font() else { return 0; };
    let baseline = y + (size as i32);
    let mut pen = x as f32;
    for ch in text.chars() {
        let (metrics, bitmap) = f.rasterize(ch, size);
        let gx = pen.round() as i32 + metrics.xmin;
        let gy = baseline - metrics.ymin - metrics.height as i32;
        for row in 0..metrics.height {
            for col in 0..metrics.width {
                let a = bitmap[row * metrics.width + col];
                if a == 0 { continue; }
                let px = gx + col as i32;
                let py = gy + row as i32;
                if px < 0 || py < 0 || px as usize >= w || py as usize >= h { continue; }
                let i = (py as usize * w + px as usize) * 4;
                let af = a as u32;
                for k in 0..3 {
                    let old = buf[i + k] as u32;
                    buf[i + k] = ((old * (255 - af) + color[k] as u32 * af) / 255) as u8;
                }
                buf[i + 3] = 255;
            }
        }
        pen += metrics.advance_width;
    }
    (pen.round() as i32) - x
}

fn draw_counter(buf: &mut [u8], w: usize, h: usize, cx: i32, cy: i32, n: i32, color: [u8; 4]) {
    let r = 18i32;
    for y in (cy - r)..=(cy + r) {
        for x in (cx - r)..=(cx + r) {
            let dx = (x - cx) as i32; let dy = (y - cy) as i32;
            if dx * dx + dy * dy <= r * r { setp(buf, w, h, x, y, color); }
        }
    }
    let s = n.to_string();
    let (_, _, tw, th) = text_bbox(0, 0, &s, 20.0);
    draw_text(buf, w, h, cx - tw / 2, cy - th / 2, &s, 20.0, [255, 255, 255, 255]);
}


fn draw_toolbar(frame: &mut [u8], w: usize, _h: usize) {
    // Background strip only; the text is drawn with the X11 core font by
    // `put()` so the daemon/overlay needs no font rasteriser for it.
    let x0 = 8usize;
    let y0 = 8usize;
    let x1 = (w - 8).min(w);
    let y1 = 30usize;
    for y in y0..y1 {
        for x in x0..x1 {
            let i = (y * w + x) * 4;
            frame[i] = 30;
            frame[i + 1] = 30;
            frame[i + 2] = 30;
            frame[i + 3] = 0;
        }
    }
}

fn tool_label(t: Tool) -> &'static str {
    match t {
        Tool::Pencil => "pencil",
        Tool::Line => "line",
        Tool::Arrow => "arrow",
        Tool::Rect => "rect",
        Tool::Ellipse => "ellipse",
        Tool::Pixelate => "pixelate",
        Tool::Invert => "invert",
        Tool::Text => "text",
        Tool::Counter => "counter",
    }
}


fn crop_region(canvas: &[u8], w: usize, sel: Selection) -> Vec<u8> {
    let mut out = Vec::with_capacity(sel.w as usize * sel.h as usize * 4);
    for y in 0..sel.h as usize {
        let row = (sel.y as usize + y) * w * 4 + sel.x as usize * 4;
        out.extend_from_slice(&canvas[row..row + sel.w as usize * 4]);
    }
    out
}

fn encode_png(width: u16, height: u16, rgba: &[u8]) -> Option<Vec<u8>> {
    let mut out = Vec::new();
    {
        let mut enc = png::Encoder::new(&mut out, width as u32, height as u32);
        enc.set_color(png::ColorType::Rgba);
        enc.set_depth(png::BitDepth::Eight);
        let mut w = enc.write_header().ok()?;
        w.write_image_data(rgba).ok()?;
    }
    Some(out)
}

fn copy_to_clipboard(rgba: &[u8], width: u16, height: u16) {
    // Spawn the system xclip helper (optional; present on most X11 desktops)
    // with the PNG on the CLIPBOARD selection. A missing helper only warns.
    let Some(png) = encode_png(width, height, rgba) else { return; };
    let path = std::env::temp_dir().join(format!("snaprack-lite-clip-{}.png", std::process::id()));
    if std::fs::write(&path, png).is_err() {
        return;
    }
    let _ = std::process::Command::new("xclip")
        .args(["-selection", "clipboard", "-t", "image/png", "-i"])
        .arg(&path)
        .stdin(std::process::Stdio::null()).stdout(std::process::Stdio::null()).stderr(std::process::Stdio::null()).spawn();
}
