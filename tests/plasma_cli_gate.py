"""Drive the installed blocking screenshot client on the private KWin output."""

import contextlib
import re
import select
import struct
import subprocess
import time
from pathlib import Path

import dbus
from gi.repository import GdkPixbuf


def verify_png(data, size, pattern_at):
    # Some PNG decoders silently ignore another image or diagnostic text after IEND.
    if not data.startswith(b"\x89PNG\r\n\x1a\n"):
        raise RuntimeError("Missing PNG signature")
    offset = 8
    while offset + 12 <= len(data):
        length, chunk = struct.unpack_from(">I4s", data, offset)
        offset += 12 + length
        if chunk == b"IEND":
            break
    else:
        raise RuntimeError("Missing PNG end chunk")
    if length or offset != len(data):
        raise RuntimeError("Truncated PNG or trailing output")
    loader = GdkPixbuf.PixbufLoader.new_with_type("png")
    loader.write(data)
    loader.close()
    image = loader.get_pixbuf()
    if (image.get_width(), image.get_height()) != size:
        raise RuntimeError(f"Expected {size}, got {image.get_width()}x{image.get_height()}")
    pixels = image.get_pixels()
    for dx in range(12):
        x, y = pattern_at
        i = (y + 16) * image.get_rowstride() + (x + dx + 16) * image.get_n_channels()
        expected = (255 * ((dx // 4) % 2), 255, 0)  # middle window's green/yellow tiles
        if any(abs(a - b) > 2 for a, b in zip(pixels[i:i+3], expected)):
            raise RuntimeError(f"Wrong synthetic window pixels in {size} at {x+dx+16},{y+16}")


def run(app, binary, log, pictures, bus, kwin_pid, pattern_pid, button, click, until, panel_input, clipboard):
    ready = re.compile(rf"^HC_WINDOW_READY {pattern_pid} middle ([-\d,]+) ", re.MULTILINE)
    match = until(lambda: ready.search(log.read_text()), "mapped checkerboard window")
    left, top, width, height = map(int, match[1].split(","))
    dest = pictures / "requested.png"
    previous = b"previous contents"
    dest.write_bytes(previous)
    sentinel = b"CLI must not change this selection"
    subprocess.run(["wl-copy", "--type", "text/plain"], env=app, input=sentinel, check=True, timeout=4)

    def unchanged(expected=previous):
        files = {p for p in pictures.rglob("*") if p.is_file()}
        if files != {dest} or dest.read_bytes() != expected or clipboard("text/plain") != sentinel:
            raise RuntimeError("CLI changed the clipboard, destination or an unrelated screenshot file")

    @contextlib.contextmanager
    def shot(*args, env=app):
        with subprocess.Popen([binary, "--shot", *args], env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE) as p:
            try:
                yield p
            finally:
                if p.poll() is None:
                    p.kill()

    def finish(p, code, timeout=8):
        out, err = p.communicate(timeout=timeout)
        if p.returncode != code or (code and out):
            raise RuntimeError(f"{p.args[1:]}: exit={p.returncode} expected={code}, stdout={len(out)} bytes, stderr={err[:400]!r}")
        return out

    def pending(p):
        if p.poll() is not None or select.select([p.stdout], [], [], 0)[0]:
            raise RuntimeError("CLI exited or wrote stdout before user confirmation")
        unchanged()

    def editors():
        children = Path(f"/proc/{kwin_pid}/task/{kwin_pid}/children").read_text().split()
        return [int(pid) for pid in children if Path(f"/proc/{pid}/exe").resolve() == binary]

    def picker(p):
        def opened():
            if p.poll() is not None:
                raise RuntimeError(f"CLI exited before selection: {p.returncode}, {p.stderr.read(400)!r}")
            return editors()
        pid, = until(opened, "installed editor process")
        pointer = panel_input(log, pid)
        pointer.sample((0, 0, 1280, 720))
        notice = ("Select to edit before sending PNG to the requesting script" if "--editor" in p.args
                  else "Select to send PNG to the requesting script")
        until(lambda: button(None, notice), "visible disclosure of the requesting script")
        pending(p)
        return pointer

    def closed():
        until(lambda: not editors(), "KWin to reap the picker")

    def region(pointer):
        pointer.send("press", left, top)
        pointer.send("move", left + 64, top + 48)
        pointer.send("release", left + 64, top + 48)

    for args in (("bad-scope",), ("--timeout", "no"), ("-o",)):
        with shot(*args) as p:
            finish(p, 64)
        unchanged()
    with shot("window", env=dict(app, DBUS_SESSION_BUS_ADDRESS="unix:path=/no-such-session-bus")) as p:
        finish(p, 2)
    unchanged()

    # A second caller must not steal the picker, obtain its result, or cancel its owner on exit.
    with shot("region", "-o", "-") as owner:
        pointer = picker(owner)
        with shot("window", "--timeout", "1", "-o", dest) as other:
            finish(other, 2)
        pending(owner)
        region(pointer)
        verify_png(finish(owner, 0), (64, 48), (0, 0))
    closed()
    unchanged()

    with dest.open("rb") as original, shot("window", "-o", dest) as p:
        pointer = picker(p)
        pointer.send("press", left + 32, top + 32)
        pointer.send("release", left + 32, top + 32)
        if finish(p, 0):
            raise RuntimeError("File output also wrote to stdout")
        if original.read() != previous:
            raise RuntimeError("CLI overwrote the old inode instead of replacing the destination")
    closed()
    output = dest.read_bytes()
    if dest.stat().st_mode & 0o077:
        raise RuntimeError("Named screenshot is accessible to other users")
    verify_png(output, (width, height), (0, 0))
    unchanged(output)
    dest.write_bytes(previous)

    with shot("fullscreen") as p:
        picker(p)
        click("Display (F)")
        verify_png(finish(p, 0), (1280, 720), (left, top))
    closed()
    unchanged()

    with shot("--editor") as p:
        region(picker(p))
        until(lambda: button("Send"), "explicit editor publication action")
        pending(p)
        click("Send")
        verify_png(finish(p, 0), (64, 48), (0, 0))
    closed()
    unchanged()

    blocked = pictures / "blocked.png"
    with shot("region", "-o", blocked) as p:
        pointer = picker(p)
        blocked.mkdir()  # The destination becomes unusable after the request started.
        region(pointer)
        finish(p, 2)
    blocked.rmdir()
    closed()
    unchanged()
    with shot("region", "-o", dest) as p:
        picker(p).send("escape")
        finish(p, 1)
    closed()
    unchanged()
    start = time.monotonic()
    with shot("region", "--timeout", "3", "-o", "-") as p:
        picker(p)
        finish(p, 124, timeout=5)
    if time.monotonic() - start < 2:
        raise RuntimeError("CLI timed out before the requested interval")
    closed()
    unchanged()

    with shot("region", "-o", dest) as p:
        picker(p)
        p.kill()
        finish(p, -9)
    closed()
    unchanged()
    with shot("region", "--editor", "-o", dest) as p:
        region(picker(p))
        until(lambda: button("Send"), "selected crop awaiting publication before lock")
        pending(p)
        name = "org.freedesktop.ScreenSaver"
        daemon = dbus.Interface(bus.get_object("org.freedesktop.DBus", "/org/freedesktop/DBus"), "org.freedesktop.DBus")
        if int(daemon.GetConnectionUnixProcessID(name)) != kwin_pid:
            raise RuntimeError("Private compositor does not own the fixture locker")
        locker = dbus.Interface(bus.get_object(name, "/ScreenSaver"), name)
        locker.Lock(timeout=8)
        until(locker.GetActive, "real private compositor lock")
        finish(p, 1)
    closed()
    with shot("fullscreen", "-o", dest) as p:
        finish(p, 2)
    if editors() or not locker.GetActive():
        raise RuntimeError("Locked request unlocked the session or opened a picker")
    unchanged()
    print("PASS: installed CLI returned single independently decoded region, window, display and editor PNGs; "
          "usage, service, busy, Escape, timeout, caller disconnect and lock left no collateral output")
