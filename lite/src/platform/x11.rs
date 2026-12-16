// X11 backend: monitor enumeration (RandR), Xft.dpi, root-window capture.
// Extracted from main.rs as the M4-0 platform boundary (docs/RFC/0002).

use x11rb::connection::Connection;
use x11rb::protocol::randr::ConnectionExt as RandrConnectionExt;
use x11rb::protocol::xproto::{
    AtomEnum, ChangeGCAux, ConnectionExt, CreateWindowAux, EventMask, ImageFormat, Screen,
    WindowClass,
};
use x11rb::rust_connection::RustConnection;

#[derive(Clone)]
pub struct Monitor {
    pub index: usize,
    pub name: String,
    pub x: i16,
    pub y: i16,
    pub width: u16,
    pub height: u16,
    pub primary: bool,
}

/// Enumerate monitors through RandR 1.5, falling back to the X screen when
/// the server cannot report monitors.
pub fn monitors(conn: &RustConnection, screen: &Screen) -> Vec<Monitor> {
    let mut out = Vec::new();
    if let Ok(cookie) = conn.randr_get_monitors(screen.root, true) {
        if let Ok(reply) = cookie.reply() {
            for (i, m) in reply.monitors.iter().enumerate() {
                let name = conn
                    .get_atom_name(m.name)
                    .ok()
                    .and_then(|c| c.reply().ok())
                    .map(|r| String::from_utf8_lossy(&r.name).into_owned())
                    .unwrap_or_else(|| format!("monitor-{i}"));
                out.push(Monitor {
                    index: i,
                    name,
                    x: m.x,
                    y: m.y,
                    width: m.width,
                    height: m.height,
                    primary: m.primary,
                });
            }
        }
    }
    if out.is_empty() {
        out.push(Monitor {
            index: 0,
            name: String::from("screen-0"),
            x: 0,
            y: 0,
            width: screen.width_in_pixels,
            height: screen.height_in_pixels,
            primary: true,
        });
    }
    out
}

/// Xft.dpi from the root window's RESOURCE_MANAGER property, if present.
pub fn xft_dpi(conn: &RustConnection, root: u32) -> Option<f64> {
    let atom = conn
        .intern_atom(false, b"RESOURCE_MANAGER")
        .ok()?
        .reply()
        .ok()?
        .atom;
    let reply = conn
        .get_property(false, root, atom, AtomEnum::STRING, 0, 1024)
        .ok()?
        .reply()
        .ok()?;
    let text = String::from_utf8_lossy(&reply.value);
    for line in text.lines() {
        if let Some(v) = line.strip_prefix("Xft.dpi:") {
            if let Ok(dpi) = v.trim().parse::<f64>() {
                return Some(dpi);
            }
        }
    }
    None
}

pub fn connect_with_monitors() -> Result<(RustConnection, Screen, Vec<Monitor>), String> {
    let (conn, screen_num) =
        x11rb::connect(None).map_err(|e| format!("cannot connect to the X server: {e}"))?;
    let screen = conn
        .setup()
        .roots
        .get(screen_num)
        .cloned()
        .ok_or_else(|| format!("no such screen: {screen_num}"))?;
    let ms = monitors(&conn, &screen);
    Ok((conn, screen, ms))
}

/// Grab a rectangle of the root window and convert the ZPixmap reply
/// (32-bit BGRX) to RGBA.
pub fn grab(conn: &RustConnection, x: i16, y: i16, width: u16, height: u16) -> Result<Vec<u8>, String> {
    if width == 0 || height == 0 {
        return Err("empty region".into());
    }
    let image = conn
        .get_image(
            ImageFormat::Z_PIXMAP,
            conn.setup().roots[0].root,
            x,
            y,
            width,
            height,
            !0,
        )
        .map_err(|e| format!("get_image failed: {e}"))?
        .reply()
        .map_err(|e| format!("get_image reply failed: {e}"))?;
    let stride = (width as usize) * 4;
    if image.data.len() < stride * height as usize {
        return Err(format!(
            "short image reply: {} < {}",
            image.data.len(),
            stride * height as usize
        ));
    }
    let mut rgba = Vec::with_capacity(stride * height as usize);
    for row in image.data.chunks_exact(stride) {
        for px in row.chunks_exact(4) {
            rgba.extend_from_slice(&[px[2], px[1], px[0], 0xff]);
        }
    }
    Ok(rgba)
}


/// Shared X11 boilerplate: override-redirect window + GC.
pub struct SimpleWindow {
    pub win: u32,
    pub gc: u32,
}

pub fn create_window(
    conn: &RustConnection,
    screen: &Screen,
    x: i16,
    y: i16,
    w: u16,
    h: u16,
    background: u32,
    events: EventMask,
) -> Result<SimpleWindow, String> {
    let win = conn.generate_id().map_err(|e| format!("id: {e}"))?;
    let gc = conn.generate_id().map_err(|e| format!("id: {e}"))?;
    conn.create_window(
        screen.root_depth,
        win,
        screen.root,
        x,
        y,
        w,
        h,
        0,
        WindowClass::INPUT_OUTPUT,
        screen.root_visual,
        &CreateWindowAux::new()
            .background_pixel(background)
            .override_redirect(1)
            .event_mask(events),
    )
    .map_err(|e| format!("create_window: {e}"))?;
    conn.create_gc(gc, win, &Default::default())
        .map_err(|e| format!("create_gc: {e}"))?;
    Ok(SimpleWindow { win, gc })
}

/// Attach X11's built-in core "fixed" font to a GC (server-side text).
pub fn open_core_font(conn: &RustConnection, gc: u32) -> Result<u32, String> {
    let font = conn.generate_id().map_err(|e| format!("id: {e}"))?;
    conn.open_font(font, b"fixed")
        .map_err(|e| format!("open_font: {e}"))?;
    conn.change_gc(gc, &ChangeGCAux::new().font(font)).ok();
    Ok(font)
}
