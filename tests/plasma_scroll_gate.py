"""Drive the installed scrolling editor and compare its exports with an independent Wayland document."""
import contextlib
import json
import re
import subprocess
from pathlib import Path


def run(app, home, config, shots, log, bus, source, program, launch, button, click, until, alive, clipboard):
    import dbus
    from gi.repository import Atspi, GdkPixbuf

    (config / 'hyprcapture-plasma.ini').write_text(
        '[Capture]\nscreenshot_mode=sdr\nshow_thumbnail=false\nscreenshot_notification=false\ninclude_cursor=false\n')
    request = Path(app['XDG_RUNTIME_DIR']) / 'hc-scroll-input'
    sequence = 0
    screens = {'wide': ('Virtual-0', 480, 96, 960, 720, 1), 'portrait': ('Virtual-1', 0, 0, 480, 640, 1.5)}
    until(lambda: 'HC_GEOMETRY_LAYOUT=' in log.read_text(), 'known 1x wide and rotated 1.5x portrait outputs')

    def command(op, x=0, y=0):
        nonlocal sequence
        sequence += 1
        tmp = request.with_suffix('.tmp')
        tmp.write_text(f'{sequence} {op} {x} {y}\n')
        tmp.rename(request)
        reply = re.compile(rf'^HC_SCROLL_REPLY {sequence} (.+)$', re.MULTILINE)
        return json.loads(until(lambda: reply.search(log.read_text()), f'private compositor {op} at {(x, y)}', 3)[1])

    @contextlib.contextmanager
    def document(monitor, name):
        output, left, top, width, height, _ = screens[monitor]
        ledger = home / f'{name}-{monitor}.log'
        with program([source, monitor], app, ledger) as client:
            def mapped():
                if client.poll() is not None:
                    raise RuntimeError(f'Scrollable client exited: {ledger.read_text()}')
                return any(w['page'] and w['pid'] == client.pid and w['output'] == output and
                           (w['x'], w['y'], w['width'], w['height']) == (left, top, width, height)
                           for w in command('place', left + width // 2, top + height // 2))
            until(mapped, f'ordinary fullscreen scrollable client on {monitor}')
            until(lambda: 'events=0 offset=192' in ledger.read_text(), 'first patterned page paint')
            yield ledger

    def select_crop(monitor):
        output, left, top, width, height, _ = screens[monitor]
        launch()
        action = until(lambda: button('Display (F)', picker='plasmaScreen-' + output), f'installed picker on {output}')
        pid = action.get_process_id()
        def frame(compact):
            return next((w for w in command('inspect') if w['pid'] == pid and w['output'] == output and
                         ((w['width'], w['height']) != (width, height)) == compact), None)
        until(lambda: frame(False), 'full-output picker mapped')
        command('press', left + 80, top + 80)
        command('move', left + 400, top + 320)
        command('release', left + 400, top + 320)
        panel = until(lambda: frame(True), 'physical 320x240 selection and compact editor')
        until(lambda: button('Save'), 'editable native selection')
        return panel

    def wheel(monitor, ledger, direction, n, offset):
        _, left, top, _, _, _ = screens[monitor]
        command(direction, left + 240, top + 200)
        until(lambda: f'events={n} offset={offset}\n' in ledger.read_text(),
              f'independent {monitor} client to paint offset {offset} after wheel {n}', 4)

    def size_status(monitor, height):
        scale = screens[monitor][-1]
        text = f'{int(320 * scale)} × {int(height * scale)}'
        until(lambda: button('Finish', text), f'visible stitched dimensions {text}')

    def start_scroll(monitor):
        click('More')
        click('Scroll')
        until(lambda: button('Cancel', 'Scrolling preview'), 'visible scrolling controls')
        size_status(monitor, 240)

    def save():
        before = set(shots.glob('*'))
        click('Save')
        until(lambda: not alive(), 'installed editor exit after Save')
        [path] = set(shots.glob('*')) - before
        if path.suffix != '.png' or path.stat().st_mode & 0o077:
            raise RuntimeError(f'Expected one private native PNG, received {path.name}')
        return path

    def verify(monitor, low, high, path):
        subprocess.run([source, '--verify', monitor, str(low), str(high), path], check=True, timeout=5)

    def stroke_center(panel):
        return panel['x'] + panel['width'] // 2, panel['y'] + panel['height'] // 2 - 30

    def ink(panel):
        bounds = button('Pen').get_extents(Atspi.CoordType.WINDOW)
        tool = (panel['x'] + bounds.x + bounds.width // 2, panel['y'] + bounds.y + bounds.height // 2)
        command('press', *tool)
        command('release', *tool)
        until(lambda: button('Highlighter'), 'physical pen activated')
        x, y = stroke_center(panel)
        command('press', x - 12, y)
        command('move', x + 12, y)
        command('release', x + 12, y)

    def cancel_pixels(path):
        image = GdkPixbuf.Pixbuf.new_from_file(str(path))
        if (image.get_width(), image.get_height()) != (320, 240):
            raise RuntimeError('Expected the original 320x240 native crop for the Cancel control')
        return image.get_pixels()

    # Calibrate wheel direction, screen placement, picker edges and every native pixel before stitching.
    for monitor in screens:
        with document(monitor, 'calibrate') as ledger:
            wheel(monitor, ledger, 'down', 1, 224)
            panel = select_crop(monitor)
            if monitor == 'wide':
                x, y = stroke_center(panel)
                def preview_strip(pid=panel['pid'], x=x, y=y):
                    return next((w['ink'] for w in command('ink-sample', x + 24, y) if w['pid'] == pid and 'ink' in w), None)
                original = until(preview_strip, 'original preview pixels')
                command('up', x, y)
                until(lambda original=original: (strip := preview_strip()) and strip != original, 'plain wheel magnified the preview')
                command('down', x, y)
                until(lambda original=original: preview_strip() == original, 'reverse wheel restored the preview pixels')
            verify(monitor, 224, 224, save())
    previous = b'clipboard before scrolling'
    subprocess.run(['wl-copy', '--type', 'text/plain'], env=app, input=previous, check=True, timeout=4)
    until(lambda: clipboard('text/plain') == previous, 'independent clipboard source')

    def pan_stitched_preview(panel):
        x, y = stroke_center(panel)
        def pixels(at_y):
            row = next(w for w in command('ink-sample', x, at_y) if w['pid'] == panel['pid'])
            if (row['x'], row['y']) != (panel['x'], panel['y']):
                raise RuntimeError('Left drag moved the panel instead of the enlarged stitched image')
            return row['ink']
        for _ in range(4):
            command('up', x, y)
        lower = until(lambda: (strip := pixels(y + 42)) != pixels(y) and strip, 'distinct zoomed document rows')
        command('press', x, y + 42)
        command('move', x, y)
        command('release', x, y)
        until(lambda: pixels(y) == lower, 'left drag brought a lower document row under the pointer')

    for monitor in screens:
        with document(monitor, 'stitch') as ledger:
            before = set(shots.iterdir())
            select_crop(monitor)
            start_scroll(monitor)
            for n, (direction, offset, height) in enumerate((('down', 224, 272), ('down', 256, 304), ('up', 224, 304),
                                                            ('up', 192, 304), ('up', 160, 336)), 1):
                wheel(monitor, ledger, direction, n, offset)
                size_status(monitor, height)
            click('Finish')
            until(lambda: button('Save'), 'stitched result restored to the editor')
            if monitor == 'wide':
                pid = button('Save').get_process_id()
                panel = next(w for w in command('inspect') if w['pid'] == pid)
                pan_stitched_preview(panel)
            if set(shots.iterdir()) != before or clipboard('text/plain') != previous:
                raise RuntimeError('Finishing scrolling published an output before explicit Save')
            verify(monitor, 160, 256, save())

    with document('wide', 'cancel') as ledger:
        select_crop('wide')
        clean = save()
        verify('wide', 192, 192, clean)
        ink(select_crop('wide'))
        reference = cancel_pixels(save())
        plain = cancel_pixels(clean)
        changed = [i for i in range(0, len(plain), len(plain) // (320 * 240)) if plain[i:i + 3] != reference[i:i + 3]]
        if not 20 <= len(changed) <= 700 or not any(reference[i] > max(reference[i + 1:i + 3]) + 50 for i in changed):
            raise RuntimeError(f'Physical pen reference had {len(changed)} changed pixels without a bounded red stroke')
        before = set(shots.iterdir())
        panel = select_crop('wide')

        def stroke_pixels():
            # Observe the committed editor surface without publishing or closing the editor.
            return next((w['ink'] for w in command('ink-sample', *stroke_center(panel)) if w['pid'] == panel['pid'] and 'ink' in w), None)

        clean_strip = until(stroke_pixels, 'clean crop surface before drawing')
        ink(panel)
        def drawn():
            strip = stroke_pixels()
            return strip if strip != clean_strip else None
        ink_strip = until(drawn, 'physical pen changed the sampled pixels on the editor surface')
        start_scroll('wide')
        wheel('wide', ledger, 'down', 1, 224)
        size_status('wide', 272)
        click('Cancel')
        restored = until(lambda: button('Save'), 'original annotated editor after scroll cancellation')
        if set(shots.iterdir()) != before or clipboard('text/plain') != previous:
            raise RuntimeError('Cancelling scrolling published a file or replaced the clipboard')
        if restored.get_process_id() != panel['pid']:
            raise RuntimeError('Cancelling scrolling replaced the original editor')
        until(lambda: stroke_pixels() == ink_strip, 'original ink visible immediately after Cancel')
        for action, expected in [('Undo', clean_strip), ('Redo', ink_strip)]:
            click('More')
            control = until(lambda action=action: button(action), f'{action} after scrolling Cancel')
            if control.get_process_id() != panel['pid'] or not control.get_state_set().contains(Atspi.StateType.ENABLED):
                raise RuntimeError(f'{action} unavailable in the original editor after Cancel')
            click(action)
            until(lambda expected=expected: stroke_pixels() == expected, f'{action} restored the expected committed pixels')
        if cancel_pixels(save()) != reference:
            raise RuntimeError('The native export after Cancel, Undo and Redo differs from the original annotated crop')
        print('Cancel retained the same editor: Undo restored its clean pixels, Redo restored ink, and the full native export matched')

    with document('portrait', 'revoke') as ledger:
        select_crop('portrait')
        start_scroll('portrait')
        wheel('portrait', ledger, 'up', 1, 160)
        size_status('portrait', 272)
        before = set(shots.iterdir())
        name = 'org.freedesktop.ScreenSaver'
        if bus.get_name_owner(name) != bus.get_name_owner('org.kde.KWin'):
            raise RuntimeError('Unexpected private locker owner')
        locker = dbus.Interface(bus.get_object(name, '/ScreenSaver'), name)
        locker.Lock(timeout=8)
        until(locker.GetActive, 'private KWin lock during live scrolling')
        until(lambda: not alive(), 'lock revokes the active scroll editor')
        if set(shots.iterdir()) != before or clipboard('text/plain') != previous:
            raise RuntimeError('Locking a live scrolling session published a file or changed the clipboard')
    print('Native bidirectional scroll, one sticky header, rotated 1.5x output, exact cancel/ink restore and lock revocation passed')
