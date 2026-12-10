"""Exercise the installed Pin action in a private mixed-scale KWin desktop."""
import hashlib
import json
import os
import re
import select
import subprocess
from pathlib import Path


def run(launch, button, click, until, log, bus, source, shots, editor):
    import dbus
    from gi.repository import Atspi, GdkPixbuf

    request = Path(os.environ["XDG_RUNTIME_DIR"]) / "hc-pin-input"
    sequence = 0

    def command(op, x=0, y=0):
        nonlocal sequence
        sequence += 1
        tmp = request.with_suffix(".tmp")
        tmp.write_text(f"{sequence} {op} {x} {y}\n")
        tmp.rename(request)
        reply = re.compile(rf"^HC_PIN_REPLY {sequence} (.+)$", re.MULTILINE)
        return json.loads(until(lambda: reply.search(log.read_text()), f"private KWin pin {op} reply", 3)[1])

    def snapshot(count):
        rows = command("inspect")
        if len(rows) != count * 2 or not all(row['excluded'] for row in rows):
            return None
        pins = {}
        for row in rows:
            # Exactly one surface on each output per installed independent helper.
            if Path(f"/proc/{row['pid']}/exe").resolve() != editor:
                raise RuntimeError("Pin surface belongs to an unexpected executable")
            images = pins.setdefault(row['pid'], {})
            if row['output'] in images:
                raise RuntimeError("Duplicate pin surface on one output")
            image = GdkPixbuf.Pixbuf.new_from_file(row['image']) if row['image'] else None
            images[row['output']] = (row['x'], row['y'], image) if image else None
        return pins if len(pins) == count and all(set(p) == {'Virtual-0', 'Virtual-1'} and any(p.values()) for p in pins.values()) else None

    def bounds(pin):
        parts = [(x, y, im.get_width(), im.get_height()) for x, y, im in filter(None, pin.values())]
        left = min(p[0] for p in parts)
        top = min(p[1] for p in parts)
        return left, top, max(x + w for x, y, w, h in parts) - left, max(y + h for x, y, w, h in parts) - top

    def digest(pin):
        return {output: (part[0], part[1], part[2].get_width(), part[2].get_height(), hashlib.sha256(part[2].get_pixels()).digest())
                if part else None for output, part in pin.items()}

    def check_pixels(pin, monitor):
        # Independent native source rectangle and tile periods from our two physical drags.
        portrait = monitor == 'portrait'
        nx, ny, nw, nh = (577, 829, 143, 131) if portrait else (0, 0, 131, 141)
        tw, th = (24, 18) if portrait else (16, 12)
        left, top, width, height = bounds(pin)
        for output, part in pin.items():
            if not part:
                continue
            x0, y0, image = part
            pixels = image.get_pixels()
            checked = 0
            for y in range(2, image.get_height() - 2, 3):
                for x in range(2, image.get_width() - 2, 3):
                    lx, ly = x + x0 - left, y + y0 - top
                    if lx >= width - 36 and ly < 36:  # The interactive close control overlays these pixels.
                        continue
                    sx, sy = nx + (lx + .5) * nw / width, ny + (ly + .5) * nh / height
                    if not (3 < sx % tw < tw - 3 and 3 < sy % th < th - 3):
                        continue  # Move/zoom can interpolate pixels along tile boundaries.
                    expected = (255 if int(sx // tw) % 5 in (0, 2) else 0,
                                255 if int(sy // th) % 7 in (0, 3, 4) else 0, 255 if portrait else 0, 255)
                    at = y * image.get_rowstride() + x * 4
                    actual = tuple(pixels[at:at + 4])
                    if any(abs(a - b) > 5 for a, b in zip(actual, expected)):
                        raise RuntimeError(f"{monitor} pin on {output} at {lx},{ly}: expected {expected}, got {actual}; bounds {bounds(pin)}")
                    checked += 1
            if checked < 10:
                raise RuntimeError(f"Insufficient visible {monitor} pin pattern on {output}: {checked} samples")

    def publish(monitor):
        launch()
        if monitor == 'full':
            hit = until(lambda: button('Display (F)', picker='plasmaScreen-Virtual-0'), 'wide display pin source')
            if not hit.get_action_iface().do_action(0):
                raise RuntimeError('Could not select the wide display')
        else:
            until(lambda: f"HC_GEOMETRY_HELD {monitor} " in log.read_text(), f"{monitor} native crop")
        action = until(lambda: button("Pin"), "Pin on the installed editor's toolbar", 3)
        pid = action.get_process_id()
        if not action.get_state_set().contains(Atspi.StateType.ENABLED) or not action.get_action_iface().do_action(0):
            raise RuntimeError("Installed editor has no enabled Pin action")
        until(lambda: not Path(f"/proc/{pid}/exe").exists(), f"{monitor} capture editor exit after Pin")

    publish("portrait")
    first = until(lambda: snapshot(1), "one pinned image on the private desktop")
    a, = first
    check_pixels(first[a], 'portrait')
    original = digest(first[a])
    publish("wide")
    two = until(lambda: snapshot(2), "two separate, mapped and excluded desktop pins")
    b, = set(two) - {a}
    check_pixels(two[b], 'wide')
    if digest(two[a]) != original:
        raise RuntimeError("Publishing a second pin changed the first")
    unchanged = digest(two[b])

    x, y, width, height = bounds(two[a])
    # Drag the first pin so half its image is painted on each side of the (x=480) seam.
    command("press", x + width // 2, y + height // 2)
    command("move", 480, 324)
    command("release", 480, 324)

    def changed(zoomed):
        pins = snapshot(2)
        if not pins or not all(pins[a].values()):
            return None
        if digest(pins[b]) != unchanged:
            raise RuntimeError("Moving or zooming the first pin changed the second pin")
        bx, by, w, h = bounds(pins[a])
        if zoomed:
            return pins if w > width + 3 and h > height + 3 else None
        return pins if abs(w - width) <= 1 and abs(h - height) <= 1 and abs(bx + w // 2 - 480) <= 1 and abs(by + h // 2 - 324) <= 1 else None

    moved = until(lambda: changed(False), "drag to straddle both outputs")
    check_pixels(moved[a], 'portrait')
    command("zoom", 488, 324)
    zoomed = until(lambda: changed(True), "wheel enlargement across the output seam")
    check_pixels(zoomed[a], 'portrait')
    if list(shots.glob('*')):
        raise RuntimeError("Pin published a screenshot file")

    # The pin workers must still be mapped when the next capture freezes the outputs.
    launch()
    for name in ('Options', 'All displays'):
        action = until(lambda name=name: button(name, picker='plasmaScreen-Virtual-0'), name)
        if not action.get_action_iface().do_action(0):
            raise RuntimeError(f"Could not activate {name}")
    click("Save")
    [image] = until(lambda: list(shots.glob('*.png')), "fresh composite with both pin overlays excluded")
    subprocess.run([source, '--verify-composite', image], check=True, timeout=5)
    # Prove that each pin actually occluded different pixels. An export matching
    # a pin at the same position as its source is not evidence of exclusion.
    desktop = GdkPixbuf.Pixbuf.new_from_file(str(image))
    data, stride, channels = desktop.get_pixels(), desktop.get_rowstride(), desktop.get_n_channels()
    for pin in zoomed.values():
        different = 0
        for x0, y0, part in filter(None, pin.values()):
            pixels = part.get_pixels()
            for y in range(0, part.get_height(), 4):
                for x in range(0, part.get_width(), 4):
                    original = int((y0 + y + .5) * 1.5) * stride + int((x0 + x + .5) * 1.5) * channels
                    overlay = y * part.get_rowstride() + x * 4
                    if pixels[overlay + 3] == 255 and any(abs(data[original+c] - pixels[overlay+c]) > 100 for c in range(3)):
                        different += 1
        if different < 20:
            raise RuntimeError(f"Only {different} independent exclusion witness pixels under this pin")
    final = until(lambda: snapshot(2), "both pins still present after another capture")
    if digest(final[b]) != unchanged or bounds(final[a]) != bounds(zoomed[a]):
        raise RuntimeError("A later capture changed the pins")

    # Place a half-alpha black mark wholly inside a yellow tile on the native landscape display.
    # The independent Wayland surface must show gray-yellow at its center and bright yellow beside it.
    config = Path(os.environ['XDG_CONFIG_HOME'])
    stamp = config / 'pin-mark.png'
    pixel = GdkPixbuf.Pixbuf.new(GdkPixbuf.Colorspace.RGB, True, 8, 1, 1)
    pixel.fill(0x00000080)
    pixel.savev(str(stamp), 'png', [], [])
    (config / 'hyprcapture-plasma.ini').write_text(
        f'[Capture]\nwatermark={stamp}\nwatermark_position=up-left\nwatermark_width=8px\nwatermark_offset=82 86\n')
    publish('full')
    three = until(lambda: snapshot(3), 'temporary third pin')
    c, = set(three) - set(final)
    cx, cy, cw, ch = bounds(three[c])
    for native_x, expected in [(86, (127, 127, 0, 255)), (93, (255, 255, 0, 255))]:
        x, y = cx + int((native_x + .5) * cw / 960), cy + int(90.5 * ch / 720)
        samples = []
        for x0, y0, image in filter(None, three[c].values()):
            if x0 <= x < x0 + image.get_width() and y0 <= y < y0 + image.get_height():
                i = (y - y0) * image.get_rowstride() + (x - x0) * 4
                samples.append(tuple(image.get_pixels()[i:i + 4]))
        if len(samples) != 1 or any(abs(a - b) > 3 for a, b in zip(samples[0], expected)):
            raise RuntimeError(f'Committed pin sample for native ({native_x},90): expected {expected}, got {samples}; bounds {cw}x{ch}')
    # Physically close this marked pin while leaving the other two intact.
    for op in ('press', 'release'):
        command(op, cx + cw - 18, cy + 18)
    remaining = until(lambda: snapshot(2), 'close control to dismiss only the third pin')
    if set(remaining) != set(final) or any(digest(remaining[pid]) != digest(final[pid]) for pid in final):
        raise RuntimeError('Closing a pin changed another pin')

    locker_name = 'org.freedesktop.ScreenSaver'
    if bus.get_name_owner(locker_name) != bus.get_name_owner('org.kde.KWin'):
        raise RuntimeError("Screen locker is not owned by the private virtual KWin")
    locker = dbus.Interface(bus.get_object(locker_name, '/ScreenSaver'), locker_name)
    if locker.GetActive():
        raise RuntimeError("Expected the isolated desktop to be unlocked")
    fds = [os.pidfd_open(pid) for pid in final]
    try:
        poll = select.poll()
        for fd in fds:
            poll.register(fd, select.POLLIN)
        if poll.poll(0):
            raise RuntimeError("A pin helper exited before lock")
        locker.Lock(timeout=8)
        until(locker.GetActive, "actual private KWin lock")
        until(lambda: len(poll.poll(0)) == 2, "both persistent pin helpers to exit on lock")
    finally:
        for fd in fds:
            os.close(fd)
    print(f"PASS: two independent desktop pins; scaled portrait pin moved to {bounds(moved[a])} and zoomed to {bounds(zoomed[a])}; second pin unchanged; composite excludes both; lock closed both helpers")
