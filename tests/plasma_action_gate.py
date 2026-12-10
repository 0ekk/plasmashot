"""Drive --direct and --quick configured-output actions on the private KWin output."""

import re
import subprocess
from pathlib import Path

from gi.repository import GdkPixbuf


def verify_png(data, size, pattern_at):
    if not data.startswith(b"\x89PNG\r\n\x1a\n"):
        raise RuntimeError("Missing PNG signature")
    loader = GdkPixbuf.PixbufLoader.new_with_type("png")
    loader.write(data)
    loader.close()
    image = loader.get_pixbuf()
    if (image.get_width(), image.get_height()) != size:
        raise RuntimeError(f"Expected {size}, got {image.get_width()}x{image.get_height()}")
    pixels = image.get_pixels()
    x, y = pattern_at
    for dx in range(12):
        i = (y + 16) * image.get_rowstride() + (x + dx + 16) * image.get_n_channels()
        expected = (255 * ((dx // 4) % 2), 255, 0)
        if any(abs(a - b) > 2 for a, b in zip(pixels[i:i + 3], expected)):
            raise RuntimeError(f"Wrong synthetic window pixels in {size} at {x + dx + 16},{y + 16}")
    return pixels


def run(app, binary, log, pictures, bus, kwin_pid, pattern_pid, button, click, until, panel_input, clipboard):
    ready = re.compile(rf"^HC_WINDOW_READY {pattern_pid} middle ([-\d,]+) ", re.MULTILINE)
    match = until(lambda: ready.search(log.read_text()), "mapped checkerboard window")
    left, top, width, height = map(int, match[1].split(","))
    config_file = Path(app["XDG_CONFIG_HOME"]) / "hyprcapture-plasma.ini"
    shots = pictures / "Screenshots"
    sentinel = b"Configured action sentinel"

    def reset_sentinel():
        subprocess.run(["wl-copy", "--type", "text/plain"], env=app, input=sentinel, check=True, timeout=4)

    def invoke(*args):
        return subprocess.run([binary, *args], env=app, text=True, capture_output=True, timeout=10, check=False)

    def editors():
        children = Path(f"/proc/{kwin_pid}/task/{kwin_pid}/children").read_text().split()
        return [int(pid) for pid in children if Path(f"/proc/{pid}/exe").resolve() == binary]

    def wait_picker(notice="Select to apply the configured output actions"):
        pid, = until(editors, "configured action picker")
        pointer = panel_input(log, pid)
        pointer.sample((0, 0, 1280, 720))
        until(lambda: button(None, notice), f"picker notice {notice!r}")
        return pointer

    def closed():
        until(lambda: not editors(), "KWin to reap picker")

    def png_files():
        return sorted(shots.glob("*.png")) if shots.exists() else []

    # 1. Invalid mode arguments fail with exit code 2 without opening a session.
    for bad in (["--direct", "bad-mode"], ["--quick", "bad-mode"], ["--direct", "region", "extra"]):
        r = invoke(*bad)
        if r.returncode != 2 or editors():
            raise RuntimeError(f"Expected exit 2 for {bad}, got {r.returncode} stderr={r.stderr!r}")

    # 2. --quick is disabled by default until Capture/allow_quick=true is set.
    reset_sentinel()
    r = invoke("--quick", "region")
    if r.returncode != 1 or "allow_quick" not in r.stderr or editors() or png_files() or clipboard("text/plain") != sentinel:
        raise RuntimeError(f"Expected default --quick refusal, got rc={r.returncode} stderr={r.stderr!r}")

    # 3. --direct region with confirm_before_capture=true requires Capture; Escape cancels cleanly.
    config_file.write_text(
        "[Capture]\n"
        "save=true\n"
        "clipboard=true\n"
        "confirm_before_capture=true\n"
        "show_thumbnail=false\n"
        "screenshot_notification=false\n"
    )
    r = invoke("--direct", "region")
    if r.returncode != 0:
        raise RuntimeError(f"--direct region failed to start: rc={r.returncode} stderr={r.stderr!r}")
    pointer = wait_picker()
    # A second concurrent request while active must be rejected without disturbing the open picker.
    busy = invoke("--direct", "fullscreen")
    if busy.returncode != 1 or "already active" not in busy.stderr:
        raise RuntimeError(f"Expected busy refusal during active --direct, got rc={busy.returncode} stderr={busy.stderr!r}")
    pointer.send("press", left + 8, top + 8)
    pointer.send("move", left + 88, top + 56)
    pointer.send("release", left + 88, top + 56)
    until(lambda: button("Capture"), "Capture button for --direct")
    if png_files() or clipboard("text/plain") != sentinel:
        raise RuntimeError("--direct exported before Capture was clicked")
    pointer.send("escape")
    closed()
    if png_files() or clipboard("text/plain") != sentinel:
        raise RuntimeError("Escape before Capture produced output")

    # 4. --direct region confirmed saves a private PNG and copies the same PNG to clipboard.
    r = invoke("--direct", "region")
    if r.returncode != 0:
        raise RuntimeError(f"--direct region retry failed: rc={r.returncode} stderr={r.stderr!r}")
    pointer = wait_picker()
    pointer.send("press", left + 8, top + 8)
    pointer.send("move", left + 88, top + 56)
    pointer.send("release", left + 88, top + 56)
    click("Capture")
    closed()
    files = until(png_files, "saved PNG from confirmed --direct region")
    if len(files) != 1 or files[0].stat().st_mode & 0o077:
        raise RuntimeError(f"Expected one private PNG from --direct region, got {files}")
    saved = files[0].read_bytes()
    copied = until(clipboard, "clipboard PNG from confirmed --direct region")
    if verify_png(saved, (80, 48), (0, 0)) != verify_png(copied, (80, 48), (0, 0)):
        raise RuntimeError("Saved and copied PNG pixels differ for --direct region")

    # 5. --direct fullscreen with confirm_before_capture=false finishes immediately on display click.
    reset_sentinel()
    config_file.write_text(
        "[Capture]\n"
        "save=true\n"
        "clipboard=true\n"
        "confirm_before_capture=false\n"
        "show_thumbnail=false\n"
        "screenshot_notification=false\n"
    )
    before = set(png_files())
    r = invoke("--direct", "fullscreen")
    if r.returncode != 0:
        raise RuntimeError(f"--direct fullscreen failed: rc={r.returncode} stderr={r.stderr!r}")
    pointer = wait_picker()
    until(lambda: button(None, "Click this display or press F"), "fullscreen action prompt")
    pointer.send("press", 24, 24)
    pointer.send("release", 24, 24)
    closed()
    created = set(png_files()) - before
    if len(created) != 1:
        raise RuntimeError(f"Expected one PNG from --direct fullscreen, got {created}")
    full_path = created.pop()
    if full_path.stat().st_mode & 0o077:
        raise RuntimeError("Fullscreen --direct PNG was not private")
    full_bytes = full_path.read_bytes()
    copied_full = until(clipboard, "clipboard PNG from --direct fullscreen")
    if verify_png(full_bytes, (1280, 720), (left, top)) != verify_png(copied_full, (1280, 720), (left, top)):
        raise RuntimeError("Fullscreen --direct clipboard pixel mismatch")

    # 6. --quick window with allow_quick=true skips Capture even when confirm_before_capture=true.
    reset_sentinel()
    config_file.write_text(
        "[Capture]\n"
        "save=true\n"
        "clipboard=true\n"
        "confirm_before_capture=true\n"
        "allow_quick=true\n"
        "show_thumbnail=false\n"
        "screenshot_notification=false\n"
    )
    before = set(png_files())
    r = invoke("--quick", "window")
    if r.returncode != 0:
        raise RuntimeError(f"--quick window failed: rc={r.returncode} stderr={r.stderr!r}")
    pointer = wait_picker()
    pointer.send("move", left + width // 2, top + height // 2)
    pointer.send("press", left + width // 2, top + height // 2)
    pointer.send("release", left + width // 2, top + height // 2)
    closed()
    created = set(png_files()) - before
    if len(created) != 1:
        raise RuntimeError(f"Expected one PNG from --quick window, got {created}")
    win_path = created.pop()
    if win_path.stat().st_mode & 0o077:
        raise RuntimeError("--quick window PNG was not private")
    win_bytes = win_path.read_bytes()
    copied_win = until(clipboard, "clipboard PNG from --quick window")
    if verify_png(win_bytes, (width, height), (0, 0)) != verify_png(copied_win, (width, height), (0, 0)):
        raise RuntimeError("--quick window clipboard pixel mismatch")

    print("PASS: --direct/--quick validation, allow_quick gate, Capture + Escape, --direct fullscreen, and --quick window verified")
