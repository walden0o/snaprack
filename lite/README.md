# SnapRack Lite

No-Qt rewrite of SnapRack. See `docs/RFC/0001-lite-rewrite.md` for the design
and the footprint budget.

Status: M0 (workspace, measurement harness) and the first slice of M1 (X11
screen capture to PNG).

```
cargo build --release
cargo run --release -- screens           # RandR monitor list + Xft.dpi scale
cargo run --release -- full --path /tmp/shot.png
cargo run --release -- screen --screen 0 --path /tmp/shot.png
cargo run --release -- region --region 10,20,300,200 --path /tmp/shot.png
cargo run --release -- gui --path /tmp/shot.png   # interactive selection (Esc cancels)
```

## Measured (first M1 slice, Xvfb 1280x900)

| | SnapRack Lite | current Qt overlay |
|---|---:|---:|
| binary | 0.52 MB | 1.86 MB + Qt |
| `full` capture peak RSS | 8.1 MB | 67.8 MB |
| `full` capture peak PSS | 6.5 MB | 24.9 MB |
| `gui` overlay peak RSS | 11.4 MB | 67.8 MB |
| `gui` overlay peak PSS | 9.7 MB | 24.9 MB |
