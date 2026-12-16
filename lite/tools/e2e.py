#!/usr/bin/env python3
"""End-to-end smoke tests + footprint gate for SnapRack Lite.

Runs on a private Xvfb display and a private D-Bus session. Every test prints
PASS/FAIL; the exit code is non-zero if anything failed.

Usage: python3 lite/tools/e2e.py [--bin target/release/snaprack-lite]
"""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile
import time

try:
    from Xlib import X, XK, display
    from Xlib.ext import xtest
    HAVE_XLIB = True
except ImportError:
    HAVE_XLIB = False

FAILS = []


def check(name, cond, detail=""):
    print(f"{'PASS' if cond else 'FAIL'}: {name}" + (f"  ({detail})" if detail else ""))
    if not cond:
        FAILS.append(name)


def smaps(pid):
    out = {}
    try:
        with open(f"/proc/{pid}/smaps_rollup") as f:
            for line in f:
                p = line.split()
                if len(p) >= 2 and p[0] in ("Rss:", "Pss:"):
                    out[p[0][:-1]] = int(p[1])
    except OSError:
        pass
    return out


def png_size(path):
    with open(path, "rb") as f:
        data = f.read(33)
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        return None
    w = int.from_bytes(data[16:20], "big")
    h = int.from_bytes(data[20:24], "big")
    return (w, h)


def wait_file(path, timeout=5.0):
    end = time.time() + timeout
    while time.time() < end:
        if os.path.exists(path):
            return True
        time.sleep(0.05)
    return False


class Env:
    def __init__(self, binary, tmp):
        self.binary = os.path.abspath(binary)
        self.tmp = tmp
        self.display = None
        self.xvfb = None
        self.dbus = None
        self.env = dict(os.environ)
        self.env["HOME"] = os.path.join(tmp, "home")
        os.makedirs(self.env["HOME"], exist_ok=True)

    def start(self):
        # Xvfb refuses to create the socket directory as a non-root user.
        try:
            os.makedirs("/tmp/.X11-unix", exist_ok=True)
        except OSError:
            pass
        # pick a free display
        for n in range(160, 220):
            sock = f"/tmp/.X11-unix/X{n}"
            if os.path.exists(sock):
                continue
            p = subprocess.Popen(
                ["Xvfb", f":{n}", "-screen", "0", "1280x900x24", "-nolisten", "tcp", "-extension", "GLX"],
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            deadline = time.time() + 3.0
            while time.time() < deadline:
                if os.path.exists(sock) and p.poll() is None:
                    break
                time.sleep(0.1)
            if p.poll() is None and os.path.exists(sock):
                self.xvfb = p
                self.display = f":{n}"
                break
            p.terminate()
        if not self.display:
            print("FATAL: could not start Xvfb")
            sys.exit(2)
        self.env["DISPLAY"] = self.display

        # private session bus
        if shutil.which("dbus-daemon"):
            addr = os.path.join(self.tmp, "bus")
            p = subprocess.Popen(
                ["dbus-daemon", "--session", "--fork", "--print-address=1",
                 f"--address=unix:path={addr}"],
                stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
            out, _ = p.communicate(timeout=5)
            if out:
                self.env["DBUS_SESSION_BUS_ADDRESS"] = out.decode().strip()
                self.dbus = self.env["DBUS_SESSION_BUS_ADDRESS"]

        self.env["XDG_CONFIG_HOME"] = os.path.join(self.tmp, "config")
        self.env["XDG_DATA_HOME"] = os.path.join(self.tmp, "data")
        os.makedirs(os.path.join(self.env["XDG_CONFIG_HOME"], "snaprack"), exist_ok=True)
        self.write_config("[General]\nrackEnabled=true\nrackDisplayMode=hover\n")

    def write_config(self, text):
        path = os.path.join(self.env["XDG_CONFIG_HOME"], "snaprack", "snaprack.ini")
        with open(path, "w") as f:
            f.write(text)

    def x(self):
        return display.Display(self.display)

    def run(self, args, **kw):
        return subprocess.run([self.binary] + args, env=self.env, **kw)

    def popen(self, args, **kw):
        return subprocess.Popen([self.binary] + args, env=self.env, **kw)

    def stop(self):
        for p in (self.xvfb,):
            if p:
                p.terminate()


def key(d, name):
    kc = d.keysym_to_keycode(XK.string_to_keysym(name))
    xtest.fake_input(d, X.KeyPress, kc)
    d.sync()
    time.sleep(0.04)
    xtest.fake_input(d, X.KeyRelease, kc)
    d.sync()
    time.sleep(0.10)


def move(d, x, y):
    xtest.fake_input(d, X.MotionNotify, x=x, y=y)
    d.sync()
    time.sleep(0.03)


def button(d, down):
    xtest.fake_input(d, X.ButtonPress if down else X.ButtonRelease, 1)
    d.sync()
    time.sleep(0.05)


def rack_window(env):
    d = env.x()
    root = d.screen().root
    for w in root.query_tree().children:
        try:
            a = w.get_attributes()
            g = w.get_geometry()
            if a.map_state == X.IsViewable and g.width == 660 and g.height == 260:
                return (g.x, g.y, g.width, g.height)
        except Exception:
            pass
    return None


def children(pid):
    try:
        with open(f"/proc/{pid}/task/{pid}/children") as f:
            return [int(x) for x in f.read().split()]
    except OSError:
        return []


def test_cli(env, tmp):
    r = env.run(["--version"], capture_output=True, text=True)
    check("CLI --version", r.returncode == 0 and "snaprack-lite" in r.stdout)

    r = env.run(["screens"], capture_output=True, text=True)
    ok = r.returncode == 0 and "\t" in r.stdout
    check("CLI screens lists a monitor", ok, r.stdout.strip().splitlines()[0] if r.stdout.strip() else "")

    out = os.path.join(tmp, "full.png")
    r = env.run(["full", "--path", out], capture_output=True, text=True)
    check("CLI full captures", r.returncode == 0 and png_size(out) == (1280, 900), str(png_size(out)))

    out2 = os.path.join(tmp, "region.png")
    r = env.run(["region", "--region", "100,100,300,200", "--path", out2], capture_output=True)
    check("CLI region captures", r.returncode == 0 and png_size(out2) == (300, 200), str(png_size(out2)))

    out3 = os.path.join(tmp, "full-clip.png")
    r = env.run(["full", "-p", out3, "-c"])
    time.sleep(0.3)
    cp = subprocess.run(["xclip", "-selection", "clipboard", "-t", "image/png", "-o"],
                        env=env.env, capture_output=True, timeout=5)
    check("CLI -c copies to clipboard", cp.stdout[:8] == b"\x89PNG\r\n\x1a\n", str(len(cp.stdout)))

    out4 = os.path.join(tmp, "delay.png")
    t0 = time.time()
    env.run(["full", "-p", out4, "-d", "300"], capture_output=True)
    check("CLI -d delay", time.time() - t0 >= 0.28)

    out5 = os.path.join(tmp, "screen0.png")
    r = env.run(["screen", "-n", "0", "-p", out5], capture_output=True)
    check("CLI screen -n 0", r.returncode == 0 and png_size(out5) == (1280, 900), str(png_size(out5)))


def test_gui(env, tmp):
    if not HAVE_XLIB:
        check("gui (skipped: python-xlib missing)", True)
        return
    out = os.path.join(tmp, "gui.png")
    p = env.popen(["gui", "--path", out], stdout=subprocess.DEVNULL)
    time.sleep(1.0)
    d = env.x()
    move(d, 100, 100)
    button(d, True)
    move(d, 250, 200)
    move(d, 400, 300)
    button(d, False)
    time.sleep(0.5)
    key(d, "r")
    move(d, 150, 150)
    button(d, True)
    move(d, 250, 250)
    button(d, False)
    key(d, "Return")
    try:
        p.wait(timeout=5)
    except subprocess.TimeoutExpired:
        p.kill()
    check("gui select+annotate saves", p.returncode == 0 and png_size(out) == (300, 200), str(png_size(out)))

    # Esc cancels
    out2 = os.path.join(tmp, "gui-esc.png")
    p = env.popen(["gui", "--path", out2], stdout=subprocess.DEVNULL)
    time.sleep(1.0)
    d = env.x()
    key(d, "Escape")
    try:
        p.wait(timeout=5)
    except subprocess.TimeoutExpired:
        p.kill()
    check("gui Esc cancels", p.returncode == 0 and not os.path.exists(out2))

    # gui --region: pre-selected rectangle, Enter accepts it (then Enter saves)
    out3 = os.path.join(tmp, "gui-region.png")
    p = env.popen(["gui", "--region", "100,100,300,200", "--path", out3], stdout=subprocess.DEVNULL)
    time.sleep(1.0)
    d = env.x()
    key(d, "Return")
    time.sleep(0.5)
    key(d, "Return")
    try:
        p.wait(timeout=5)
    except subprocess.TimeoutExpired:
        p.kill()
    check("gui --region preselected", p.returncode == 0 and png_size(out3) == (300, 200), str(png_size(out3)))


def test_daemon(env, tmp):
    log = open(os.path.join(tmp, "daemon.log"), "w")
    p = env.popen(["daemon"], stderr=log, stdout=subprocess.DEVNULL)
    time.sleep(1.2)
    check("daemon starts", p.poll() is None)

    clipdir = os.path.join(env.env["XDG_DATA_HOME"], "snaprack", "snaprack", "rack", "clipboard")
    if shutil.which("xclip"):
        subprocess.run(["xclip", "-selection", "clipboard", "-i"], input=b"lite e2e",
                       env=env.env, timeout=5)
        time.sleep(0.8)
        texts = [f for f in os.listdir(clipdir)] if os.path.isdir(clipdir) else []
        texts = [f for f in texts if f.endswith(".txt")]
        ok = False
        if texts:
            with open(os.path.join(clipdir, texts[0]), "rb") as f:
                ok = f.read() == b"lite e2e"
        check("daemon clipboard text", ok)

        shot = os.path.join(tmp, "clip.png")
        env.run(["region", "--region", "0,0,64,64", "--path", shot], capture_output=True)
        if os.path.exists(shot):
            subprocess.run(["xclip", "-selection", "clipboard", "-t", "image/png", "-i", shot],
                           env=env.env, timeout=5)
            time.sleep(0.8)
            pngs = [f for f in os.listdir(clipdir) if f.endswith(".png")] if os.path.isdir(clipdir) else []
            check("daemon clipboard image", bool(pngs), str(len(pngs)))

    # memory budget
    m = smaps(p.pid)
    if m:
        check("daemon RSS <= 15 MB", m.get("Rss", 0) <= 15 * 1024, f"{m.get('Rss',0)/1024:.1f} MB")
        check("daemon PSS <= 8 MB", m.get("Pss", 0) <= 8 * 1024, f"{m.get('Pss',0)/1024:.1f} MB")

    # idle cpu
    def ticks():
        with open(f"/proc/{p.pid}/stat") as f:
            parts = f.read().split()
        return int(parts[13]) + int(parts[14])

    t0 = ticks()
    time.sleep(3.0)
    dt = ticks() - t0
    check("daemon idle CPU ~ 0", dt <= 1, f"{dt} ticks/3s")

    # rack hover
    if HAVE_XLIB:
        d = env.x()
        move(d, 640, 3)
        time.sleep(0.9)
        rw = rack_window(env)
        check("rack unfolds on hover", rw is not None, str(rw))
        move(d, 500, 500)
        time.sleep(0.5)
        check("rack hides after leaving", rack_window(env) is None)
        move(d, 10, 10)

    # tray (needs a session bus)
    if env.dbus and shutil.which("gdbus"):
        service = f"org.kde.StatusNotifierItem-{p.pid}-1"
        r = subprocess.run(["gdbus", "introspect", "--session", "--dest", service,
                            "--object-path", "/StatusNotifierItem"],
                           env=env.env, capture_output=True, text=True, timeout=10)
        check("tray SNI registered", "org.kde.StatusNotifierItem" in r.stdout)
        r = subprocess.run(["gdbus", "call", "--session", "--dest", service,
                            "--object-path", "/MenuBar",
                            "--method", "com.canonical.dbusmenu.GetLayout", "--", "0", "-1", "[]"],
                           env=env.env, capture_output=True, text=True, timeout=10)
        ok = "Capture" in r.stdout and "Settings" in r.stdout and "Quit" in r.stdout
        check("tray menu items", ok)

    p.terminate()
    try:
        p.wait(timeout=3)
    except subprocess.TimeoutExpired:
        p.kill()
    log.close()


def test_hotkey(env, tmp):
    if not HAVE_XLIB:
        return
    env.write_config("[General]\nrackEnabled=false\n[Shortcuts]\nTAKE_SCREENSHOT=Ctrl+Shift+X\n")
    log = open(os.path.join(tmp, "hotkey.log"), "w")
    p = env.popen(["daemon"], stderr=log, stdout=subprocess.DEVNULL)
    time.sleep(1.2)
    d = env.x()
    ctrl = d.keysym_to_keycode(XK.string_to_keysym("Control_L"))
    shift = d.keysym_to_keycode(XK.string_to_keysym("Shift_L"))
    xk = d.keysym_to_keycode(XK.string_to_keysym("x"))
    xtest.fake_input(d, X.KeyPress, ctrl)
    xtest.fake_input(d, X.KeyPress, shift)
    xtest.fake_input(d, X.KeyPress, xk)
    xtest.fake_input(d, X.KeyRelease, xk)
    xtest.fake_input(d, X.KeyRelease, shift)
    xtest.fake_input(d, X.KeyRelease, ctrl)
    d.sync()
    time.sleep(0.8)
    kids = children(p.pid)
    check("hotkey launches gui", len(kids) > 0, str(len(kids)))
    for k in kids:
        try:
            os.kill(k, 15)
        except OSError:
            pass
    p.terminate()
    try:
        p.wait(timeout=3)
    except subprocess.TimeoutExpired:
        p.kill()
    log.close()


def test_launcher(env, tmp):
    if not HAVE_XLIB:
        return
    p = env.popen(["launcher"], stdout=subprocess.DEVNULL)
    time.sleep(0.9)
    d = env.x()
    found = False
    for w in d.screen().root.query_tree().children:
        try:
            g = w.get_geometry()
            if w.get_attributes().map_state == X.IsViewable and g.width == 420 and g.height == 260:
                found = True
        except Exception:
            pass
    check("launcher window shows", found)
    key(d, "Escape")
    try:
        p.wait(timeout=5)
    except subprocess.TimeoutExpired:
        p.kill()
    check("launcher Esc closes", p.returncode == 0)


def test_portal(env, tmp):
    """Wayland path: drive a mock xdg-desktop-portal over the private bus."""
    if not env.dbus:
        return
    shot = os.path.join(tmp, "portal-src.png")
    env.run(["full", "--path", shot], capture_output=True)
    if not os.path.exists(shot):
        check("portal screenshot (skipped: no source png)", True)
        return
    menv = dict(env.env)
    menv["MOCK_PORTAL_FILE"] = shot
    mp = subprocess.Popen([env.binary, "__mock-portal"], env=menv,
                          stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(0.8)
    out = os.path.join(tmp, "portal-out.png")
    r = env.run(["portal-screenshot", "--path", out], capture_output=True, text=True, timeout=15)
    ok = r.returncode == 0 and os.path.exists(out) and png_size(out) == (1280, 900)
    check("portal screenshot via mock portal", ok, r.stderr.strip()[:80])
    mp.terminate()

    # GlobalShortcuts portal (Wayland global hotkey) via the mock
    mg = subprocess.Popen([env.binary, "__mock-global-shortcuts"], env=env.env,
                          stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(0.8)
    ps = subprocess.Popen([env.binary, "portal-shortcut", "test-capture"], env=env.env,
                          stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(2.0)
    kids = children(ps.pid)
    check("portal global shortcut activates gui", len(kids) > 0, str(len(kids)))
    for k in kids:
        try:
            os.kill(k, 15)
        except OSError:
            pass
    ps.terminate()
    mg.terminate()


def test_settings(env, tmp):
    if not HAVE_XLIB:
        return
    env.write_config("[General]\nrackEnabled=true\nrackClipboardHistory=false\n")
    p = env.popen(["config"])
    time.sleep(1.0)
    d = env.x()
    m = smaps(p.pid)
    if m:
        check("settings PSS <= 8 MB", m.get("Pss", 0) <= 8 * 1024, f"{m.get('Pss',0)/1024:.1f} MB")
    key(d, "Down")
    key(d, "space")
    key(d, "s")
    time.sleep(0.3)
    key(d, "Escape")
    try:
        p.wait(timeout=5)
    except subprocess.TimeoutExpired:
        p.kill()
    path = os.path.join(env.env["XDG_CONFIG_HOME"], "snaprack", "snaprack.ini")
    text = open(path).read()
    check("settings saves toggle", "rackClipboardHistory=true" in text)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--bin", default=os.path.join(os.path.dirname(__file__), "..", "target", "release", "snaprack-lite"))
    a = ap.parse_args()
    binary = os.path.abspath(a.bin)
    if not os.path.exists(binary):
        sys.exit(f"missing binary: {binary}")
    size_mb = os.path.getsize(binary) / 1048576.0
    check("binary <= 4 MB", size_mb <= 4.0, f"{size_mb:.2f} MB")

    tmp = tempfile.mkdtemp(prefix="snaprack-lite-e2e-")
    env = Env(binary, tmp)
    try:
        env.start()
        test_cli(env, tmp)
        test_gui(env, tmp)
        test_settings(env, tmp)
        test_launcher(env, tmp)
        test_daemon(env, tmp)
        test_hotkey(env, tmp)
        test_portal(env, tmp)
    finally:
        env.stop()
        shutil.rmtree(tmp, ignore_errors=True)

    print()
    if FAILS:
        print(f"{len(FAILS)} test(s) failed: {', '.join(FAILS)}")
        return 1
    print("all tests passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
