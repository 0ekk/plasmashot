"""Check configured output actions and native composition through the installed desktop entry."""
import html
import json
import re
import stat
import subprocess
import sys
from pathlib import Path
from time import strftime


def configure(config, **values):
    prefs = {'show_thumbnail': False, 'screenshot_notification': False, 'include_cursor': False}
    prefs.update(values)
    (config / 'hyprcapture-plasma.ini').write_text('[Capture]\n' + ''.join(
        f'{key}={str(value).lower() if isinstance(value, bool) else value}\n' for key, value in prefs.items()))


def private(path, mode):
    if stat.S_IMODE(path.lstat().st_mode) != mode or path.is_symlink():
        raise RuntimeError(f'Expected private {mode:o} permissions on {path}, got {path.lstat().st_mode:o}')


def new_entry(directory, previous):
    current = set(directory.iterdir()) if directory.is_dir() else set()
    added = current - previous
    if len(added) != 1 or previous - current:
        raise RuntimeError(f'Expected one new entry in {directory}, added {added}, removed {previous - current}')
    return added.pop()


def actions(stack, app, config, home, shots, log, launch, click, button, panel_button, until, alive, screenshot, clipboard, bus, program, panel_input):
    import dbus
    from gi.repository import Atspi
    destination = home / 'Private & exports'
    year = strftime('%Y')
    base = destination / f'Fixture-{year}-region.png'
    ledger = home / 'notifications'
    ledger.touch()
    observer = Path(__file__).with_name('plasma_feedback_gate.py')
    stack.enter_context(program([sys.executable, '-I', observer, '--services', ledger], app, home / 'notify.log'))
    service = 'org.freedesktop.Notifications'
    until(lambda: bus.name_has_owner(service), 'private notification observer')
    ni = dbus.Interface(bus.get_object(service, '/org/freedesktop/Notifications'), service)
    ni.Notify('calibrate', 0, '', 'calibrate', '', [], {}, -1)
    if json.loads(ledger.read_text())['summary'] != 'calibrate':
        raise RuntimeError('Private notification observer failed calibration')
    ledger.write_text('')
    previous = b'independent selection before Finish'

    def settings(save, copy, feedback=False):
        configure(config, save=save, clipboard=copy, save_dir=destination, filename_template='../Fixture-%Y-{window_title}.png',
                  show_thumbnail=feedback, thumbnail_timeout_ms=30000, screenshot_notification=feedback,
                  notification_title_template='Export %Y {mode}',
                  notification_body_template='{window_class} | {window_title} | {filename} | {path}')

    def seed():
        subprocess.run(['wl-copy', '--type', 'text/plain;charset=utf-8'], input=previous, env=app, timeout=4, check=True)
        until(lambda: clipboard('text/plain') == previous, 'prior clipboard offered by independent Wayland client')

    def capture(action):
        launch()
        if action == 'Finish':
            click('More', panel=True)
        if action == 'Enter':
            pid = panel_button('More').get_process_id()
            panel_input(log, pid).send('enter')
        else:
            click(action, panel=True)
        until(lambda: not alive(), f'editor exit after {action}')

    settings(False, True)
    seed()
    capture('Save')
    first = new_entry(destination, set())
    if first != base or clipboard('text/plain') != previous or clipboard():
        raise RuntimeError(f'Explicit Save did not preserve the clipboard and use the configured basename {base}; got {first}')
    private(base, 0o600)
    private(destination, 0o700)
    reference = screenshot(base.read_bytes()).get_pixels()
    base.write_bytes(b'Keep this file through name collisions')
    original = base.stat()

    settings(True, False)
    capture('Copy')
    if screenshot(clipboard()).get_pixels() != reference or set(destination.iterdir()) != {base}:
        raise RuntimeError('Explicit Copy failed to publish the full native crop independently of Save')

    seed()
    capture('Enter')
    second = new_entry(destination, {base})
    if (not second.stem.startswith(base.stem) or second.suffix != '.png' or screenshot(second.read_bytes()).get_pixels() != reference
            or clipboard('text/plain') != previous or clipboard()):
        raise RuntimeError(f'Enter with only Save enabled did not publish a separate private PNG: {second}')
    private(second, 0o600)

    settings(False, True)
    capture('Finish')
    if screenshot(clipboard()).get_pixels() != reference or set(destination.iterdir()) != {base, second}:
        raise RuntimeError('Finish with only Copy enabled changed the files or failed to copy the native crop')

    settings(False, False)
    seed()
    capture('Enter')
    if set(destination.iterdir()) != {base, second} or clipboard('text/plain') != previous or clipboard():
        raise RuntimeError('Enter with both outputs disabled changed a file or the clipboard')

    settings(True, True, feedback=True)
    moved = destination.rename(home / 'Original private exports')
    destination.write_bytes(b'occupied')
    launch()
    owner = panel_button('More').get_process_id()
    pointer = panel_input(log, owner)
    (left, top, _, _), _ = pointer.send('sample')
    crop = re.search(rf'HC_APP_ALPHA={owner} .*cropX=(\d+)\.\.\d+ cropTop=(\d+)', log.read_text())
    ink_x, ink_y = left + int(crop[1]) + 152, top + int(crop[2]) + 32
    pen = panel_button('Pen').get_extents(Atspi.CoordType.WINDOW)
    pen_x, pen_y = left + pen.x + pen.width // 2, top + pen.y + pen.height // 2
    pointer.send('press', pen_x, pen_y)
    pointer.send('release', pen_x, pen_y)
    until(lambda: button('Highlighter'), 'physical Pen activation')
    pointer.send('press', ink_x - 12, ink_y)
    pointer.send('move', ink_x + 12, ink_y)
    pointer.send('release', ink_x + 12, ink_y)
    click('More', panel=True)
    click('Finish', panel=True)
    error = until(lambda: button('More', 'Could not create'), 'recoverable error after combined Finish')
    if (error.get_process_id() != owner or destination.read_bytes() != b'occupied' or clipboard('text/plain') != previous or clipboard()
            or ledger.read_text() or 'HC_APP_RESULT=' in log.read_text()):
        raise RuntimeError('Failed combined Finish changed the file, clipboard or feedback, or reopened the editor')
    destination.unlink()
    moved.rename(destination)
    panel_input(log, owner).send('enter')
    until(lambda: not alive(), 'combined retry accepted by the same editor')
    combined = new_entry(destination, {base, second})
    private(combined, 0o600)
    if not combined.stem.startswith(base.stem) or combined.suffix != '.png':
        raise RuntimeError(f'Combined Finish did not honor the configured filename template: {combined}')
    image = screenshot(combined.read_bytes())
    pixels = image.get_pixels()
    at = 32 * image.get_rowstride() + 152 * image.get_n_channels()
    red, green, blue = pixels[at:at + 3]
    if pixels != screenshot(clipboard()).get_pixels() or pixels[at:at + 3] == reference[at:at + 3] or red < max(green, blue) + 40:
        raise RuntimeError('Combined retry did not preserve the red pen stroke in equal native file and clipboard images')
    until(lambda: ledger.read_text(), 'notification for the combined publication')
    event = json.loads(ledger.read_text())
    body = f'region | region | {combined.name} | {html.escape(str(combined))}'
    if event['summary'] != f'Export {year} region' or event['body'] != body:
        raise RuntimeError(f'Expected formatted notification title and body, got {event}')
    [pid] = until(lambda: re.findall(r'^HC_APP_RESULT=(\d+)$', log.read_text(), re.MULTILINE), 'combined result surface')
    pointer = panel_input(log, int(pid))
    (x, y, w, h), _ = pointer.send('sample')
    pointer.send('swipe-down', x + w // 2, y + h // 2)
    until(lambda: not Path(f'/proc/{pid}/exe').exists(), 'combined receipt deletion and clipboard undo')
    if (set(destination.iterdir()) != {base, second} or clipboard('text/plain') != previous or clipboard()
            or len(ledger.read_text().splitlines()) != 1 or log.read_text().count('HC_APP_RESULT=') != 1):
        raise RuntimeError('Combined Finish must produce one notification and one receipt that undoes both owned outputs')
    if (base.read_bytes() != b'Keep this file through name collisions' or base.stat().st_ino != original.st_ino
            or (home / base.name).exists() or shots.exists()):
        raise RuntimeError('A collision overwrote the first entry or the template wrote outside the configured directory')
    configure(config, save=False, clipboard=False, show_thumbnail=True, thumbnail_timeout_ms=30000, save_dir=destination)
    capture('Finish')
    [preview] = until(lambda: set(re.findall(r'^HC_APP_RESULT=(\d+)$', log.read_text(), re.MULTILINE)) - {pid}, 'thumbnail-only Finish')
    pointer = panel_input(log, int(preview))
    (x, y, w, h), _ = pointer.send('sample')
    pointer.send('swipe-right', x + w // 2, y + h // 2)
    until(lambda: not Path(f'/proc/{preview}/exe').exists(), 'thumbnail-only dismissal')
    if set(destination.iterdir()) != {base, second} or clipboard('text/plain') != previous or clipboard() or len(ledger.read_text().splitlines()) != 1:
        raise RuntimeError('Thumbnail-only Finish changed the files, clipboard or notifications')
    configure(config, save=False, clipboard=False, screenshot_notification=True, save_dir=destination,
              notification_title_template='Preview %Y {mode}', notification_body_template='{window_title} & {filename}')
    capture('Enter')
    until(lambda: len(ledger.read_text().splitlines()) >= 2, 'notification-only Finish')
    [_, notice] = map(json.loads, ledger.read_text().splitlines())
    if (notice['summary'] != f'Preview {year} region' or notice['body'] != 'region &amp; unknown'
            or set(destination.iterdir()) != {base, second} or clipboard('text/plain') != previous or clipboard()
            or log.read_text().count('HC_APP_RESULT=') != 2):
        raise RuntimeError(f'Notification-only Finish changed output state or formatted the wrong message: {notice}')
    print('Verified private filenames, collisions, explicit Save/Copy, configured Finish/Enter, combined retry/undo and independent feedback')


def composition(config, home, launch, select_scope, click, until, alive, clipboard, source):
    from gi.repository import GdkPixbuf, GLib

    # Transparent, partially transparent, and opaque asymmetric pixels expose mirroring and double application.
    colors = [(0, 0, 0, 0), (255, 0, 255, 64), (0, 255, 0, 128), (255, 255, 0, 192), (0, 255, 255, 255)]
    mark = bytes(channel for y in range(6) for x in range(8) for channel in colors[(x + 2 * y + (x > y)) % len(colors)])
    stamp = config / 'marker.png'
    GdkPixbuf.Pixbuf.new_from_bytes(GLib.Bytes.new(mark), GdkPixbuf.Colorspace.RGB, True, 8, 8, 6, 32).savev(str(stamp), 'png', [], [])
    destination = home / 'Pictures/Screenshots'
    destination.mkdir(mode=0o700)

    def settings(enabled):
        configure(config, save=True, clipboard=True, save_dir=destination, filename_template='Mixed.png', watermark=stamp if enabled else 'none',
                  watermark_width='8px', watermark_position='up-right', watermark_offset='-22 18')

    def save(action='Save'):
        before = set(destination.iterdir())
        if action == 'Finish':
            click('More')
        click(action)
        until(lambda: not alive(), 'editor exit after ' + action)
        path = new_entry(destination, before)
        private(path, 0o700 if path.is_dir() else 0o600)
        return path

    def displays(action='Save'):
        select_scope('Each display', 'plasmaScreen-Virtual-1')
        folder = save(action)
        files = list(folder.iterdir())
        if len(files) != 2:
            raise RuntimeError(f'Expected two native PNGs in {folder}, got {files}')
        result = {}
        for monitor, output in [('portrait', 'Virtual-1'), ('wide', 'Virtual-0')]:
            [result[monitor]] = [p for p in files if output in p.stem and p.suffix == '.png']
            private(result[monitor], 0o600)
        return result

    def rgba(path):
        return GdkPixbuf.Pixbuf.new_from_file(str(path)).add_alpha(False, 0, 0, 0)

    def marked(reference, actual_path):
        actual = rgba(actual_path)
        size = reference.get_width(), reference.get_height()
        if size != (actual.get_width(), actual.get_height()):
            raise RuntimeError(f'Native output size changed from {size} to {(actual.get_width(), actual.get_height())}')
        # A cropped reference still has the full display's rowstride.
        pixels = memoryview(reference.get_pixels())
        stride = reference.get_rowstride()
        expected = bytearray().join(pixels[y * stride:y * stride + size[0] * 4] for y in range(size[1]))
        for y in range(6):
            for x in range(8):
                i = 4 * ((y + 18) * size[0] + size[0] - 8 - 22 + x)
                j = 4 * (y * 8 + x)
                color = mark[j:j + 4]
                background = expected[i:i + 4]
                if not background[3]:
                    expected[i:i + 4] = color
                elif background[3] == 255:
                    for k in range(3):
                        expected[i + k] = (color[k] * color[3] + background[k] * (255 - color[3]) + 127) // 255
                else:
                    raise RuntimeError(f'Unexpected partially transparent source pixel {background}')
        data = actual.get_pixels()
        if data != expected:
            i = next(i for i, (a, b) in enumerate(zip(data, expected)) if a != b) // 4
            raise RuntimeError(f'{actual_path.name} at ({i % size[0]},{i // size[0]}), expected RGBA {list(expected[4*i:4*i+4])}, got {list(data[4*i:4*i+4])}')

    settings(True)
    crops = {}
    for monitor in ('portrait', 'wide'):
        launch()  # The existing geometry probe drives these first two selections with physical corner drags.
        crops[monitor] = save()
    settings(False)
    clean = displays()
    for monitor, path in clean.items():
        subprocess.run([source, '--verify-fullscreen', monitor, path], check=True, timeout=5)
    marked(rgba(clean['portrait']).new_subpixbuf(577, 829, 143, 131), crops['portrait'])
    marked(rgba(clean['wide']).new_subpixbuf(0, 0, 131, 141), crops['wide'])
    select_scope('All displays', 'plasmaScreen-Virtual-0')
    composite = save()
    subprocess.run([source, '--verify-composite', composite], check=True, timeout=5)
    settings(True)
    files = displays('Finish')
    for monitor, image in files.items():
        marked(rgba(clean[monitor]), image)
    copied = home / 'selected.png'
    copied.write_bytes(clipboard())
    marked(rgba(clean['portrait']), copied)
    select_scope('All displays', 'plasmaScreen-Virtual-0')
    marked(rgba(composite), save())
    print('Verified every pixel of both cropped outputs, selected clipboard, native display-set peers and transparent composite')
