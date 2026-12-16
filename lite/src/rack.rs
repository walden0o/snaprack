// M3-d: the rack — a top-edge clothesline window that unfolds on hover.
//
// The daemon owns it: an override-redirect window at the top centre, hidden
// in hover mode until the pointer dwells in the top band (XInput2 raw motion
// events, no polling). Shows screenshot cards from rack/screenshots.

use std::fs;
use std::path::PathBuf;

use x11rb::connection::Connection;
use x11rb::protocol::xproto::{
    ChangeGCAux, ConnectionExt, CreateWindowAux, EventMask, ImageFormat, WindowClass,
};
use x11rb::rust_connection::RustConnection;

pub const DWELL_MS: u64 = 400;
pub const HIDE_DELAY_MS: u64 = 200;

pub struct Rack {
    pub win: u32,
    pub gc: u32,
    pub x: i16,
    pub y: i16,
    pub w: u16,
    pub h: u16,
    pub expanded: bool,
    pub font: u32,
    pub frame: Vec<u8>,
}

pub fn screenshots_dir() -> PathBuf {
    let base = std::env::var_os("XDG_DATA_HOME")
        .map(PathBuf::from)
        .unwrap_or_else(|| {
            PathBuf::from(std::env::var_os("HOME").unwrap_or_default()).join(".local/share")
        });
    base.join("snaprack").join("snaprack").join("rack").join("screenshots")
}

pub fn screenshot_files() -> Vec<PathBuf> {
    let mut files: Vec<PathBuf> = fs::read_dir(screenshots_dir())
        .ok()
        .map(|it| {
            it.filter_map(|e| e.ok())
                .map(|e| e.path())
                .filter(|p| {
                    p.extension().map(|x| x == "png").unwrap_or(false)
                        && !p.to_string_lossy().ends_with(".thumb.png")
                })
                .collect()
        })
        .unwrap_or_default();
    files.sort();
    files.reverse(); // newest last written = first
    files
}

pub fn new(conn: &RustConnection, screen: &x11rb::protocol::xproto::Screen) -> Result<Rack, String> {
    let w = 660u16.min(screen.width_in_pixels.saturating_sub(24));
    let h = 260u16;
    let x = ((screen.width_in_pixels as i32 - w as i32) / 2) as i16;
    let win = conn.generate_id().map_err(|e| format!("id: {e}"))?;
    let gc = conn.generate_id().map_err(|e| format!("id: {e}"))?;
    conn.create_window(
        screen.root_depth,
        win,
        screen.root,
        x,
        0,
        w,
        h,
        0,
        WindowClass::INPUT_OUTPUT,
        screen.root_visual,
        &CreateWindowAux::new()
            .background_pixel(0x101010)
            .override_redirect(1)
            .event_mask(EventMask::EXPOSURE | EventMask::BUTTON_PRESS),
    )
    .map_err(|e| format!("rack create_window: {e}"))?;
    conn.create_gc(gc, win, &Default::default())
        .map_err(|e| format!("rack create_gc: {e}"))?;
    // X11's built-in "fixed" core font: text is rendered by the server, so
    // the daemon does not need a font rasteriser (fontdue alone costs ~18 MB).
    let font = conn.generate_id().map_err(|e| format!("id: {e}"))?;
    conn.open_font(font, b"fixed")
        .map_err(|e| format!("open_font: {e}"))?;
    conn.change_gc(gc, &ChangeGCAux::new().font(font)).ok();
    Ok(Rack {
        win,
        gc,
        x,
        y: 0,
        w,
        h,
        expanded: false,
        font,
        frame: vec![0u8; w as usize * h as usize * 4],
    })
}

pub fn show(conn: &RustConnection, rack: &mut Rack) {
    draw(conn, rack);
    conn.map_window(rack.win).ok();
    conn.flush().ok();
    rack.expanded = true;
}

pub fn hide(conn: &RustConnection, rack: &mut Rack) {
    conn.unmap_window(rack.win).ok();
    conn.flush().ok();
    rack.expanded = false;
}

/// Draw the rack panel: title, up to 4 screenshot thumbnails, hint line.
pub fn draw(conn: &RustConnection, rack: &mut Rack) {
    let w = rack.w as usize;
    let h = rack.h as usize;
    // background (BGRX)
    for px in rack.frame.chunks_exact_mut(4) {
        px[0] = 0x18;
        px[1] = 0x18;
        px[2] = 0x18;
        px[3] = 0;
    }
    let files = screenshot_files();
    let (tw, th) = (144usize, 100usize);
    for (i, path) in files.iter().take(4).enumerate() {
        let x0 = 12 + i * (tw + 12);
        let y0 = 44usize;
        if x0 + tw > w {
            break;
        }
        fill_rect(&mut rack.frame, w, h, x0, y0, tw, th, 0x2a);
        if let Some((iw, ih, rgba)) = load_png_rgba(path) {
            blit_scaled(&mut rack.frame, w, h, x0, y0, tw, th, &rgba, iw, ih);
        }
    }
    let hint = if files.is_empty() {
        "no screenshots yet"
    } else {
        "click a card to copy"
    };
    conn.put_image(
        ImageFormat::Z_PIXMAP,
        rack.win,
        rack.gc,
        rack.w,
        rack.h,
        0,
        0,
        0,
        conn.setup().roots[0].root_depth,
        &rack.frame,
    )
    .ok();
    let title = format!("SnapRack  {} screenshots", files.len());
    conn.change_gc(rack.gc, &ChangeGCAux::new().foreground(0xeeeeee)).ok();
    conn.image_text8(rack.win, rack.gc, 12, 22, title.as_bytes()).ok();
    conn.change_gc(rack.gc, &ChangeGCAux::new().foreground(0x999999)).ok();
    conn.image_text8(rack.win, rack.gc, 12, (h as i16) - 10, hint.as_bytes()).ok();
    conn.flush().ok();
}

fn fill_rect(buf: &mut [u8], w: usize, h: usize, x0: usize, y0: usize, rw: usize, rh: usize, v: u8) {
    for y in y0..(y0 + rh).min(h) {
        for x in x0..(x0 + rw).min(w) {
            let i = (y * w + x) * 4;
            buf[i] = v; buf[i + 1] = v; buf[i + 2] = v; buf[i + 3] = 0;
        }
    }
}

fn load_png_rgba(path: &PathBuf) -> Option<(usize, usize, Vec<u8>)> {
    let file = fs::File::open(path).ok()?;
    let decoder = png::Decoder::new(std::io::BufReader::new(file));
    let mut reader = decoder.read_info().ok()?;
    let mut buf = vec![0u8; reader.output_buffer_size()];
    let info = reader.next_frame(&mut buf).ok()?;
    let bytes = &buf[..info.buffer_size()];
    let (w, h) = (info.width as usize, info.height as usize);
    let rgba = match info.color_type {
        png::ColorType::Rgba => bytes.to_vec(),
        png::ColorType::Rgb => {
            let mut out = Vec::with_capacity(w * h * 4);
            for c in bytes.chunks_exact(3) { out.extend_from_slice(&[c[0], c[1], c[2], 255]); }
            out
        }
        _ => return None,
    };
    Some((w, h, rgba))
}

fn blit_scaled(dst: &mut [u8], dw: usize, dh: usize, x0: usize, y0: usize,
               tw: usize, th: usize, src: &[u8], sw: usize, sh: usize) {
    if sw == 0 || sh == 0 { return; }
    let scale = (tw as f64 / sw as f64).min(th as f64 / sh as f64);
    let out_w = ((sw as f64 * scale) as usize).max(1);
    let out_h = ((sh as f64 * scale) as usize).max(1);
    for y in 0..out_h {
        for x in 0..out_w {
            let sx = (x as f64 / scale) as usize;
            let sy = (y as f64 / scale) as usize;
            let si = (sy.min(sh - 1) * sw + sx.min(sw - 1)) * 4;
            let di = ((y0 + y).min(dh - 1) * dw + (x0 + x).min(dw - 1)) * 4;
            dst[di] = src[si + 2]; dst[di + 1] = src[si + 1]; dst[di + 2] = src[si]; dst[di + 3] = 0;
        }
    }
}

/// Persist a capture into the rack's screenshot history (same layout as the
/// Qt build). Returns the written path.
pub fn store_screenshot(width: u16, height: u16, rgba: &[u8]) -> Option<PathBuf> {
    let dir = screenshots_dir();
    fs::create_dir_all(&dir).ok()?;
    let ms = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .map(|d| d.as_millis())
        .unwrap_or(0);
    let path = dir.join(format!("lite-{ms:x}.png"));
    let file = fs::File::create(&path).ok()?;
    let mut enc = png::Encoder::new(std::io::BufWriter::new(file), width as u32, height as u32);
    enc.set_color(png::ColorType::Rgba);
    enc.set_depth(png::BitDepth::Eight);
    let mut w = enc.write_header().ok()?;
    w.write_image_data(rgba).ok()?;
    Some(path)
}
