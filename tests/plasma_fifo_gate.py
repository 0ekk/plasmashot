"""Read the public v1 wire from the installed CLI on two synthetic KWin outputs."""

import array
import contextlib
import fcntl
import json
import os
from pathlib import Path
import select
import stat
import subprocess
import tempfile
import termios
import time

import dbus


MAGIC = b"HYPRCAP_PIPE_V1\n"
NOTICE = "Share one full-resolution screenshot of all displays"
# name: logical rectangle, native mode, scale, wl_output.transform
OUTPUTS = {"Virtual-0": ((480, 96, 960, 720), (960, 720), 1, 0),
           "Virtual-1": ((0, 0, 480, 640), (960, 720), 1.5, 1)}
MAX_BYTES = 65536 + sum(w*h*4 for _, (w, h), _, _ in OUTPUTS.values())


def frame(data):
    magic, length, rest = data.split(b"\n", 2)
    if magic + b"\n" != MAGIC or not length.isdigit() or not 0 < int(length) <= min(65536, len(rest)):
        raise RuntimeError("Invalid v1 magic or JSON byte length")
    header = json.loads(rest[:int(length)])
    if type(header.get("version")) is not int or header["version"] != 1:
        raise RuntimeError("Invalid FIFO response version")
    return header, rest[int(length):]


def verify(data):
    from gi.repository import GdkPixbuf, GLib

    header, pixels = frame(data)
    if header.get("ok") is not True or header.get("topDown") is not True or header.get("format") != "rgba8888":
        raise RuntimeError(f"Not a top-down RGBA success frame: {header}")
    monitors = header["monitors"]
    if len(monitors) != len(OUTPUTS) or {m["name"] for m in monitors} != set(OUTPUTS):
        raise RuntimeError(f"Missing, duplicate or foreign monitors: {monitors}")
    for m in monitors:
        rect, (w, h), scale, transform = OUTPUTS[m["name"]]
        size = w*h*4
        if ((m["artifactWidth"], m["artifactHeight"], m["byteLength"], m["scale"], m["transform"]) !=
                (w, h, size, scale, transform) or m["geometry"] != dict(zip(("x", "y", "width", "height"), rect)) or len(pixels) < size):
            raise RuntimeError(f"Wrong independent output layout or truncated pixels: {m}")
        image = GdkPixbuf.Pixbuf.new_from_bytes(GLib.Bytes.new(pixels[:size]), GdkPixbuf.Colorspace.RGB, True, 8, w, h, w*4)
        pixels = pixels[size:]
        if transform == 1:
            image = image.rotate_simple(GdkPixbuf.PixbufRotation.CLOCKWISE)
        # The fixture renders opaque 16x12 logical tiles; compare every channel on every native row.
        tile_w, tile_h = int(scale*16), int(scale*12)
        screen = image.get_pixels()
        for y in range(image.get_height()):
            g = 255 if y//tile_h % 7 in (0, 3, 4) else 0
            row = b"".join(bytes((255 if col % 5 in (0, 2) else 0, g, 255 if transform else 0, 255))*tile_w
                           for col in range((image.get_width()+tile_w-1)//tile_w))[:image.get_width()*4]
            start = y*image.get_rowstride()
            actual = screen[start:start+len(row)]
            if actual != row:
                i = next(i for i, (a, b) in enumerate(zip(actual, row)) if a != b)
                raise RuntimeError(f"Wrong {m['name']} pixel at ({i//4},{y}), channel {i%4}: {actual[i]} != {row[i]}")
    if pixels:
        raise RuntimeError(f"FIFO contains {len(pixels)} trailing bytes")


def available(fd):
    count = array.array('i', [0])
    fcntl.ioctl(fd, termios.FIONREAD, count, True)
    return count[0]


def run(app, binary, config, pictures, bus, kwin_pid, log, button, until, clipboard, remove_output):
    from gi.repository import Atspi
    runtime = Path(app["XDG_RUNTIME_DIR"])
    settings = config / "hyprcapture-plasma.ini"
    root = Path("/tmp") / f"hyprcapture-{os.geteuid()}"
    root.mkdir(mode=0o700, exist_ok=True)
    info = root.lstat()
    if not stat.S_ISDIR(info.st_mode) or info.st_uid != os.geteuid() or info.st_mode & 0o077:
        raise RuntimeError("No safe private test FIFO root")
    sentinel = b"FIFO export must not change this selection"
    subprocess.run(["wl-copy", "--type", "text/plain"], env=app, input=sentinel, check=True, timeout=4)

    @contextlib.contextmanager
    def request(*, modify=None, env=app, **fields):
        with tempfile.TemporaryDirectory(dir=root) as d, contextlib.ExitStack() as stack:
            d = Path(d)
            req, res = d/"request.fifo", d/"response.fifo"
            os.mkfifo(req, 0o600)
            os.mkfifo(res, 0o600)
            read = stack.enter_context(os.fdopen(os.open(res, os.O_RDONLY | os.O_NONBLOCK), 'rb', buffering=0))
            # Queue the single atomic request before launch, also works when a disabled client never opens it.
            queue = stack.enter_context(os.fdopen(os.open(req, os.O_RDWR | os.O_NONBLOCK), 'r+b', buffering=0))
            if modify:
                req, res = modify(req, res)
            queue.write(json.dumps(dict(version=1, responseFifo=str(res), mode='fullscreen', fullscreenScope='all') | fields).encode() + b'\n')
            p = stack.enter_context(subprocess.Popen([binary, '--export-pipe', req], env=env,
                                                     stdout=subprocess.PIPE, stderr=subprocess.PIPE))
            try:
                yield p, read, res
            finally:
                if p.poll() is None:
                    p.kill()

    def finish(p, code):
        stdout, stderr = p.communicate(timeout=6)
        if p.returncode != code or stdout:
            raise RuntimeError(f"FIFO exit={p.returncode} expected={code} stdout={len(stdout)} bytes stderr={stderr[:400]!r}")

    def no_bytes(read, phase):
        if available(read.fileno()):
            raise RuntimeError("FIFO data leaked " + phase)

    def consent(p, read, dest):
        def shown():
            if p.poll() is not None:
                raise RuntimeError(f"FIFO exited before consent: status={p.returncode}, stderr={p.stderr.read(400)!r}")
            return button(None, NOTICE)
        until(shown, 'visible explicit all-display consent')
        for label in [*OUTPUTS, str(dest)]:
            until(lambda: button(None, label), f'visible disclosure: {label}')
        no_bytes(read, 'before explicit consent')

    sequence = 0

    def physical(name, read):
        nonlocal sequence
        widget = until(lambda: button(name), f'mapped consent button: {name}')
        bounds = widget.get_extents(Atspi.CoordType.WINDOW)
        x, y = bounds.x + bounds.width//2, bounds.y + bounds.height//2
        cmd = runtime / 'hc-fifo-input'
        for op in ('press', 'release'):
            sequence += 1
            tmp = cmd.with_suffix('.tmp')
            tmp.write_text(f'{sequence} {widget.get_process_id()} {op} {x} {y}\n')
            tmp.rename(cmd)
            until(lambda: f'HC_FIFO_INPUT={sequence}\n' in log.read_text(), f'private KWin {op} on {name}')
            if op == 'press':
                no_bytes(read, 'on press before release')

    def blocked(p, read, dest):
        fcntl.fcntl(read.fileno(), fcntl.F_SETPIPE_SZ, 4096)
        consent(p, read, dest)
        physical(NOTICE, read)
        until(lambda: available(read.fileno()) > 0, 'published bytes before reader stalls')
        if p.poll() is not None:
            raise RuntimeError('Writer did not remain live with backpressure')

    def drain(read, p):
        data = bytearray()
        deadline = time.monotonic() + 8
        while time.monotonic() < deadline and len(data) <= MAX_BYTES:
            block = read.read(262144)
            if block:
                data.extend(block)
            elif block == b'' and p.poll() is not None:
                return bytes(data)
            else:
                select.select([read], [], [], 0.05)
        raise RuntimeError(f"Timed out or oversized FIFO stream after {len(data)} bytes")

    # A disabled request cannot receive data. The next enabled request must actually reach disclosure.
    with request() as (p, read, _):
        finish(p, 2)
        no_bytes(read, 'with default opt-out')
    settings.write_text('[Capture]\nallow_external_stream=true\n')
    if remove_output:
        with request() as (p, read, dest):
            consent(p, read, dest)
            (runtime / 'unplug-portrait').touch()
            until(lambda: 'HC_GEOMETRY_PORTRAIT_REMOVED' in log.read_text(), 'fixture output removal')
            finish(p, 1)
            no_bytes(read, 'when an advertised monitor disappeared before consent')
        print('PASS: removing a disclosed display revoked the unaccepted all-display export')
        return
    with request() as (p, read, dest):
        consent(p, read, dest)
        # Accessibility may discover Share, but invoking a synthetic action must not publish pixels.
        button(NOTICE).get_action_iface().do_action(0)
        physical('Cancel', read)
        finish(p, 1)
        no_bytes(read, 'on cancel')

    def denied_frame(p, read):
        finish(p, 2)
        header, payload = frame(read.read() or b'')
        if header.get('ok') is not False or not header.get('error') or payload or header.get('monitors'):
            raise RuntimeError(f"Invalid or pixel-bearing denial: {header}")

    for fields in ({'mode': 'window'}, {'fullscreenScope': 'current'}, {'version': 2}):
        with request(**fields) as (p, read, _):
            denied_frame(p, read)

    def bad_path(req, res, key, kind):
        target = (req, res)[key]
        if kind == 'regular':
            target.unlink()
            target.write_bytes(b'untouched')
        elif kind == 'symlink':
            link = target.with_suffix('.link')
            link.symlink_to(target)
            target = link
        else:
            target.chmod(0o666)
        return (req, target) if key else (target, res)

    for key in (0, 1):
        for kind in ('regular', 'symlink', 'writable'):
            with request(modify=lambda q, r: bad_path(q, r, key, kind)) as (p, read, dest):
                finish(p, 2)
                no_bytes(read, f'for bad endpoint {key} {kind}')
                if kind == 'regular' and Path(p.args[-1] if key == 0 else dest).read_bytes() != b'untouched':
                    raise RuntimeError('Invalid regular file was modified')

    # Reject an export while a different kind of capture owns the desktop. The CLI's exit
    # must not tear down that unrelated picker, and no screenshot may escape either channel.
    with subprocess.Popen([binary, '--shot', 'fullscreen'], env=app, stdout=subprocess.PIPE, stderr=subprocess.PIPE) as shot:
        try:
            label = 'Select to send PNG to the requesting script'
            pid = until(lambda: button(None, label), 'unrelated screenshot picker').get_process_id()
            with request() as (p, read, _):
                denied_frame(p, read)
            if until(lambda: button(None, label), 'same surviving screenshot picker').get_process_id() != pid or shot.poll() is not None:
                raise RuntimeError('Rejected FIFO displaced an unrelated shot')
        finally:
            if shot.poll() is None:
                shot.kill()
            out, _ = shot.communicate(timeout=5)
        if out:
            raise RuntimeError('Unrelated shot received bytes from FIFO')
    until(lambda: not button(None, label), 'unrelated picker cleanup')

    with request() as (p, read, dest):
        consent(p, read, dest)
        with request() as (other, other_read, _):
            denied_frame(other, other_read)
        with request(env=dict(app, DBUS_SESSION_BUS_ADDRESS='unix:path=' + str(runtime/'no-session-bus'))) as (other, other_read, _):
            finish(other, 2)
            no_bytes(other_read, 'to a caller on an unrelated bus')
        # A second caller must neither cancel the owner nor receive any of its pixels.
        consent(p, read, dest)
        physical(NOTICE, read)
        data = drain(read, p)
        finish(p, 0)
        verify(data)

    with request() as (p, read, dest):
        blocked(p, read, dest)
        read.close()
        finish(p, 2)

    with request() as (p, read, dest):
        blocked(p, read, dest)
        locker_name = 'org.freedesktop.ScreenSaver'
        daemon = dbus.Interface(bus.get_object('org.freedesktop.DBus', '/org/freedesktop/DBus'), 'org.freedesktop.DBus')
        if int(daemon.GetConnectionUnixProcessID(locker_name)) != kwin_pid:
            raise RuntimeError('Refusing to lock a non-fixture session')
        locker = dbus.Interface(bus.get_object(locker_name, '/ScreenSaver'), locker_name)
        locker.Lock(timeout=5)
        until(locker.GetActive, 'private compositor lock')
        finish(p, 1)  # No draining to help the blocked writer finish.
        partial = read.read() or b''
        if not partial.startswith(MAGIC) or len(partial) > 4096 or read.read() != b'':
            raise RuntimeError('Blocked writer did not close after lock')
    with request() as (p, read, _):
        finish(p, 2)
        # A transport error header is allowed; a successful response or any pixels are not.
        data = read.read() or b''
        if data:
            header, payload = frame(data)
            if header.get('ok') is not False or payload:
                raise RuntimeError('Locked request returned capture data')
    if not locker.GetActive() or list(pictures.rglob('*')) or clipboard('text/plain') != sentinel:
        raise RuntimeError('Export changed lock state, clipboard, or screenshot files')
    print('PASS: installed FIFO v1; verified both complete native RGBA monitors, consent, cancel, '
          'opt-out, malformed endpoints, busy isolation, reader disconnect and lock under backpressure')
