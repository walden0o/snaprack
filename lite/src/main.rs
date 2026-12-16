// SnapRack Lite — no-Qt, minimal-footprint screenshot tool.
//
// M1: X11 screen capture. Enumerates monitors through RandR 1.5, reads the
// Xft.dpi X resource for the scale, and writes PNG files.

use std::env;
use std::fs::File;
use std::io::BufWriter;
use std::process::ExitCode;

use x11rb::connection::Connection;
use x11rb::protocol::randr::ConnectionExt as RandrConnectionExt;
use x11rb::protocol::xproto::{AtomEnum, ConnectionExt, ImageFormat, Screen};
use x11rb::rust_connection::RustConnection;

mod config;
mod daemon;
mod hotkey;
mod overlay;
mod rack;
mod settings;
mod tray;

const VERSION: &str = env!("CARGO_PKG_VERSION");

fn main() -> ExitCode {
    let args: Vec<String> = env::args().skip(1).collect();
    match args.first().map(String::as_str) {
        Some("--version") | Some("-v") => {
            println!("snaprack-lite {VERSION}");
            ExitCode::SUCCESS
        }
        Some("config") => match settings::run() {
            Ok(()) => ExitCode::SUCCESS,
            Err(err) => fail(&err),
        },
        Some("daemon") => match daemon::run_daemon() {
            Ok(()) => ExitCode::SUCCESS,
            Err(err) => fail(&err),
        },
        Some("screens") => match list_screens() {
            Ok(()) => ExitCode::SUCCESS,
            Err(err) => fail(&err),
        },
        Some("full") => match capture_full(&args[1..]) {
            Ok(path) => done(&path),
            Err(err) => fail(&err),
        },
        Some("screen") => match capture_screen(&args[1..]) {
            Ok(path) => done(&path),
            Err(err) => fail(&err),
        },
        Some("region") => match capture_region_cmd(&args[1..]) {
            Ok(path) => done(&path),
            Err(err) => fail(&err),
        },
        Some("gui") => match capture_gui(&args[1..]) {
            Ok(Some(path)) => done(&path),
            Ok(None) => ExitCode::SUCCESS,
            Err(err) => fail(&err),
        },
        _ => {
            print_usage();
            ExitCode::FAILURE
        }
    }
}

fn fail(err: &str) -> ExitCode {
    eprintln!("snaprack-lite: {err}");
    ExitCode::FAILURE
}

fn done(path: &str) -> ExitCode {
    println!("{path}");
    ExitCode::SUCCESS
}

fn print_usage() {
    eprintln!(
        "snaprack-lite {VERSION}
usage:
  snaprack-lite screens                         list monitors (RandR)
  snaprack-lite full [--path FILE]              capture the whole desktop
  snaprack-lite screen [--screen N] [--path FILE]
  snaprack-lite region --region X,Y,W,H|WxH+X+Y [--path FILE]
  snaprack-lite gui [--path FILE]              select a region interactively
  snaprack-lite daemon                         run the background daemon (clipboard history)
  snaprack-lite config                         open the settings window
  snaprack-lite --version
"
    );
}

#[derive(Clone)]
struct Monitor {
    index: usize,
    name: String,
    x: i16,
    y: i16,
    width: u16,
    height: u16,
    primary: bool,
}

/// Enumerate monitors through RandR 1.5, falling back to the X screen when
/// the server cannot report monitors.
fn monitors(conn: &RustConnection, screen: &Screen) -> Vec<Monitor> {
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
fn xft_dpi(conn: &RustConnection, root: u32) -> Option<f64> {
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

fn connect_with_monitors() -> Result<(RustConnection, Screen, Vec<Monitor>), String> {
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

fn list_screens() -> Result<(), String> {
    let (conn, screen, ms) = connect_with_monitors()?;
    let dpi = xft_dpi(&conn, screen.root);
    let scale = dpi.map(|d| d / 96.0).unwrap_or(1.0);
    for m in &ms {
        println!(
            "{}\t{}\t{}x{}+{}+{}\tprimary={}\tscale={:.2}",
            m.index, m.name, m.width, m.height, m.x, m.y, m.primary, scale
        );
    }
    Ok(())
}

fn arg_value<'a>(args: &'a [String], names: &[&str]) -> Option<&'a str> {
    let mut it = args.iter();
    while let Some(a) = it.next() {
        if names.iter().any(|n| a == n) {
            return it.next().map(String::as_str);
        }
    }
    None
}

fn default_path(name_hint: &str) -> String {
    let stamps = std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .map(|d| d.as_secs())
        .unwrap_or(0);
    format!("SnapRack-{name_hint}-{stamps}.png")
}

fn save_png(path: &str, width: u16, height: u16, rgba: &[u8]) -> Result<(), String> {
    let file = File::create(path).map_err(|e| format!("cannot write {path}: {e}"))?;
    let mut encoder = png::Encoder::new(BufWriter::new(file), width as u32, height as u32);
    encoder.set_color(png::ColorType::Rgba);
    encoder.set_depth(png::BitDepth::Eight);
    let mut writer = encoder
        .write_header()
        .map_err(|e| format!("png header: {e}"))?;
    writer
        .write_image_data(rgba)
        .map_err(|e| format!("png data: {e}"))?;
    Ok(())
}

/// Grab a rectangle of the root window and convert the ZPixmap reply
/// (32-bit BGRX) to RGBA.
fn grab(conn: &RustConnection, x: i16, y: i16, width: u16, height: u16) -> Result<Vec<u8>, String> {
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

fn capture_full(args: &[String]) -> Result<String, String> {
    let (conn, screen, _) = connect_with_monitors()?;
    let path = arg_value(args, &["--path", "-p"])
        .map(String::from)
        .unwrap_or_else(|| default_path("full"));
    let rgba = grab(&conn, 0, 0, screen.width_in_pixels, screen.height_in_pixels)?;
    save_png(&path, screen.width_in_pixels, screen.height_in_pixels, &rgba)?;
    Ok(path)
}

fn capture_screen(args: &[String]) -> Result<String, String> {
    let (conn, _, ms) = connect_with_monitors()?;
    let index: usize = arg_value(args, &["--screen"])
        .and_then(|v| v.parse().ok())
        .unwrap_or(0);
    let m = ms
        .get(index)
        .ok_or_else(|| format!("no such screen: {index}"))?;
    let path = arg_value(args, &["--path", "-p"])
        .map(String::from)
        .unwrap_or_else(|| default_path("screen"));
    let rgba = grab(&conn, m.x, m.y, m.width, m.height)?;
    save_png(&path, m.width, m.height, &rgba)?;
    Ok(path)
}

/// Parse either `X,Y,W,H` or the ImageMagick-style `WxH+X+Y`.
fn parse_region(s: &str) -> Result<(i16, i16, u16, u16), String> {
    if let Some((size, offset)) = s.split_once('+') {
        let (w, h) = size
            .split_once('x')
            .ok_or_else(|| format!("bad region: {s}"))?;
        let (x, y) = offset
            .split_once('+')
            .ok_or_else(|| format!("bad region: {s}"))?;
        let w: u16 = w.parse().map_err(|_| format!("bad width: {w}"))?;
        let h: u16 = h.parse().map_err(|_| format!("bad height: {h}"))?;
        let x: i16 = x.parse().map_err(|_| format!("bad x: {x}"))?;
        let y: i16 = y.parse().map_err(|_| format!("bad y: {y}"))?;
        return Ok((x, y, w, h));
    }
    let parts: Vec<&str> = s.split(',').collect();
    if parts.len() != 4 {
        return Err(format!("bad region: {s}"));
    }
    let x: i16 = parts[0].trim().parse().map_err(|_| "bad x".to_string())?;
    let y: i16 = parts[1].trim().parse().map_err(|_| "bad y".to_string())?;
    let w: u16 = parts[2].trim().parse().map_err(|_| "bad width".to_string())?;
    let h: u16 = parts[3].trim().parse().map_err(|_| "bad height".to_string())?;
    Ok((x, y, w, h))
}

fn capture_region_cmd(args: &[String]) -> Result<String, String> {
    let spec = arg_value(args, &["--region", "-r"]).ok_or_else(|| "missing --region".to_string())?;
    let (x, y, w, h) = parse_region(spec)?;
    let (conn, _, _) = connect_with_monitors()?;
    let path = arg_value(args, &["--path", "-p"])
        .map(String::from)
        .unwrap_or_else(|| default_path("region"));
    let rgba = grab(&conn, x, y, w, h)?;
    save_png(&path, w, h, &rgba)?;
    Ok(path)
}

#[cfg(test)]
mod tests {
    use super::parse_region;

    #[test]
    fn parses_comma_form() {
        assert_eq!(parse_region("10,20,300,200").unwrap(), (10, 20, 300, 200));
    }

    #[test]
    fn parses_imagemagick_form() {
        assert_eq!(parse_region("300x200+10+20").unwrap(), (10, 20, 300, 200));
    }

    #[test]
    fn rejects_bad_region() {
        assert!(parse_region("nope").is_err());
        assert!(parse_region("1,2,3").is_err());
    }
}

fn capture_gui(args: &[String]) -> Result<Option<String>, String> {
    let (conn, screen, _ms) = connect_with_monitors()?;
    let width = screen.width_in_pixels;
    let height = screen.height_in_pixels;
    let orig = grab(&conn, 0, 0, width, height)?;
    let Some(sel) = overlay::select_region(&conn, &screen, &orig, width, height)? else {
        return Ok(None);
    };
    let Some(rgba) = overlay::annotate(&conn, &screen, orig, width, height, sel)? else {
        return Ok(None);
    };
    let path = arg_value(args, &["--path", "-p"])
        .map(String::from)
        .unwrap_or_else(|| default_path("gui"));
    save_png(&path, sel.w, sel.h, &rgba)?;
    let _ = crate::rack::store_screenshot(sel.w, sel.h, &rgba);
    Ok(Some(path))
}
