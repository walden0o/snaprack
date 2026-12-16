// SnapRack Lite — no-Qt, minimal-footprint screenshot tool.
//
// M1 slice: capture the X11 root window and write it as a PNG.

use std::env;
use std::fs::File;
use std::io::BufWriter;
use std::process::ExitCode;

use x11rb::connection::Connection;
use x11rb::protocol::xproto::{ConnectionExt, ImageFormat, Screen};

const VERSION: &str = env!("CARGO_PKG_VERSION");

fn print_usage() {
    eprintln!(
        "snaprack-lite {VERSION}
usage:
  snaprack-lite full [--path FILE]   capture the whole screen to a PNG
  snaprack-lite screen [--screen N] [--path FILE]
  snaprack-lite --version
"
    );
}

fn main() -> ExitCode {
    let args: Vec<String> = env::args().skip(1).collect();
    match args.first().map(String::as_str) {
        Some("--version") | Some("-v") => {
            println!("snaprack-lite {VERSION}");
            ExitCode::SUCCESS
        }
        Some("full") => match capture(&args[1..], None) {
            Ok(path) => {
                println!("{path}");
                ExitCode::SUCCESS
            }
            Err(err) => {
                eprintln!("snaprack-lite: {err}");
                ExitCode::FAILURE
            }
        },
        Some("screen") => match screen_arg(&args[1..]).and_then(|n| capture(&args[1..], Some(n))) {
            Ok(path) => {
                println!("{path}");
                ExitCode::SUCCESS
            }
            Err(err) => {
                eprintln!("snaprack-lite: {err}");
                ExitCode::FAILURE
            }
        },
        _ => {
            print_usage();
            ExitCode::FAILURE
        }
    }
}

fn screen_arg(args: &[String]) -> Result<usize, String> {
    let mut it = args.iter();
    while let Some(a) = it.next() {
        if a == "--screen" {
            return it
                .next()
                .and_then(|v| v.parse().ok())
                .ok_or_else(|| "bad --screen value".to_string());
        }
    }
    Ok(0)
}

fn capture(args: &[String], screen: Option<usize>) -> Result<String, String> {
    let mut path: Option<String> = None;
    let mut it = args.iter();
    while let Some(a) = it.next() {
        if a == "--path" || a == "-p" {
            path = it.next().cloned();
        }
    }

    let (conn, screen_num) = x11rb::connect(None)
        .map_err(|e| format!("cannot connect to the X server: {e}"))?;
    let screen_num = screen.unwrap_or(screen_num);
    let screen: &Screen = conn
        .setup()
        .roots
        .get(screen_num)
        .ok_or_else(|| format!("no such screen: {screen_num}"))?;

    let root = screen.root;
    let width = screen.width_in_pixels as u16;
    let height = screen.height_in_pixels as u16;
    let image = conn
        .get_image(ImageFormat::Z_PIXMAP, root, 0, 0, width, height, !0)
        .map_err(|e| format!("get_image failed: {e}"))?
        .reply()
        .map_err(|e| format!("get_image reply failed: {e}"))?;

    // ZPixmap at depth 24 is padded to 32 bits per pixel, little-endian BGRX.
    let stride = (width as usize) * 4;
    let mut rgba = Vec::with_capacity(stride * height as usize);
    for row in image.data.chunks_exact(stride) {
        for px in row.chunks_exact(4) {
            rgba.extend_from_slice(&[px[2], px[1], px[0], 0xff]);
        }
    }

    let path = path.unwrap_or_else(|| {
        let stamps = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .map(|d| d.as_secs())
            .unwrap_or(0);
        format!("SnapRack-{stamps}.png")
    });
    let file = File::create(&path).map_err(|e| format!("cannot write {path}: {e}"))?;
    let mut encoder = png::Encoder::new(BufWriter::new(file), width as u32, height as u32);
    encoder.set_color(png::ColorType::Rgba);
    encoder.set_depth(png::BitDepth::Eight);
    let mut writer = encoder
        .write_header()
        .map_err(|e| format!("png header: {e}"))?;
    writer
        .write_image_data(&rgba)
        .map_err(|e| format!("png data: {e}"))?;
    Ok(path)
}
