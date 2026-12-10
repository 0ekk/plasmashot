"""Verify native HDR files, clipboard and thumbnail drops from the installed Plasma editor."""
import json
import os
import re
import stat
import subprocess
import sys
from pathlib import Path


def run(mode, config, home, shots, log, launch, click, button, until, alive, screenshot, clipboard, app, inspector,
        program, panel_input, set_sentinel, check_sentinel):
    from gi.repository import Atspi, Gio

    def configure(*, copy='heic', drag='heic', pair=True, thumbnail=False, destination=shots):
        (config / 'hyprcapture-plasma.ini').write_text(
            f'[Capture]\nscreenshot_mode=hdr\nsave=true\nclipboard=true\nshow_thumbnail={str(thumbnail).lower()}\n'
            f'screenshot_notification=false\nthumbnail_timeout_ms=30000\nfilename_template=Pair.heic\nsave_dir={destination}\n'
            f'hdr_clipboard_format={copy}\nhdr_drag_format={drag}\nhdr_save_sdr={str(pair).lower()}\n')

    def mime_types():
        return subprocess.check_output(['wl-paste', '--list-types'], env=app, timeout=4).decode().splitlines()

    def open_editor():
        launch()
        action = until(lambda: button('Save'), 'editable HDR region in the installed app')
        pid = action.get_process_id()
        until(lambda: f'HC_APP_PANEL={pid} ' in log.read_text(), 'mapped HDR editor on the private output')
        return panel_input(log, pid)

    def closed(description):
        try:
            until(lambda: not alive(), description)
        except RuntimeError:
            button('')  # Collect any visible error from the still-open editor for the harness diagnostic.
            raise

    def finish():
        click('More')
        click('Finish')

    def inspect(path, sample=None):
        args = [inspector, '--inspect-file', path, '--reference-patches']
        if sample:
            args.extend(map(str, sample))
        result = subprocess.run(args, text=True, capture_output=True, timeout=10, check=False)
        if result.returncode:
            raise RuntimeError(f'HEIC inspection failed for {path.name}: {result.stdout} {result.stderr}')
        data = json.loads(result.stdout)
        if (data['width'], data['height'], data['gain_map_width'], data['gain_map_height']) != (383, 127, 383, 127):
            raise RuntimeError(f'Unexpected native HEIC dimensions: {data}')
        return data

    def png(data):
        return screenshot(data, size=(383, 127))

    if mode == 'hdr-write-error':
        volume = home / 'capacity'
        fs = os.statvfs(volume)
        if not volume.is_mount() or fs.f_blocks * fs.f_frsize != 65536:
            raise RuntimeError('The isolated 64 KiB test filesystem is missing')
        configure(destination=volume)
        set_sentinel()
        filler = volume / 'occupied'
        filler.write_bytes(bytes(fs.f_bavail * fs.f_frsize))
        if os.statvfs(volume).f_bavail:
            raise RuntimeError('Private test volume still has free blocks')
        pointer = open_editor()
        finish()
        error = until(lambda: button('More', 'No space left'), 'visible encoder write error in original editor')
        if error.get_process_id() != pointer.pid or set(volume.iterdir()) != {filler}:
            raise RuntimeError('Full-volume HEIC failure left an output or staging file, or replaced the editor')
        check_sentinel()
        filler.unlink()
        finish()
        closed('same-editor retry after restoring free space')
        primary, companion = volume / 'Pair.heic', volume / 'Pair.png'
        if set(volume.iterdir()) != {primary, companion} or 'image/heic' not in mime_types():
            raise RuntimeError('Retry did not publish exactly the HEIC/PNG pair and requested clipboard')
        inspect(primary)
        png(companion.read_bytes())
        print('Real ENOSPC preserved clipboard and removed staging; the original editor retried and published a native HDR pair')
        return

    def stroke(pointer):
        # The 336x112 panel on the fixture's 384x128 output scales its 383x127 preview.
        # These points lie in the bottom of the first white band, outside the HDR measurement ROIs.
        (left, top, width, height), _ = pointer.send('sample')
        pen = button('Pen').get_extents(Atspi.CoordType.WINDOW)
        tool = left + pen.x + pen.width // 2, top + pen.y + pen.height // 2
        for op in ('press', 'release'):
            pointer.send(op, *tool)
        until(lambda: button('Highlighter'), 'physical HDR Pen activation')
        y = top + height * 58 // 100
        pointer.send('press', left + width * 37 // 100, y)
        pointer.send('move', left + width * 40 // 100, y)
        pointer.send('release', left + width * 40 // 100, y)

    def ink_sample(image, clean):
        # Find the center of the independently observed flat red line and bound all changed native pixels.
        pixels = image.get_pixels()
        channels, stride = image.get_n_channels(), image.get_rowstride()
        changed = []
        for y in range(127):
            for x in range(383):
                i = y * stride + channels * x
                rgb = pixels[i:i + 3]
                if rgb != clean[i:i + 3]:
                    if x >= 128 or y < 95:
                        raise RuntimeError(f'Unexpected changed native pixel outside lower white band: {(x, y)}')
                    if rgb[0] > max(rgb[1:]) + 100:
                        changed.append((x, y))
        if len(changed) < 25:
            raise RuntimeError(f'Expected a red native pen stroke on the SDR companion, measured {len(changed)} pixels')
        return (sum(x for x, _ in changed) // len(changed), sum(y for _, y in changed) // len(changed))

    def check_ink(path, sample, image):
        report = inspect(path, sample)
        i = sample[1] * image.get_rowstride() + sample[0] * image.get_n_channels()
        rgb = image.get_pixels()[i:i + 3]
        base = report['sdr_sample_rgb']
        red, green, blue = report['hdr_sample_rgb_nits']
        if max(abs(a - b) for a, b in zip(rgb, base)) > 35 or min(red - green, red - blue) < 45:
            raise RuntimeError(f'HEIC annotation at {sample}: companion={list(rgb)}, SDR primary={base}, HDR reconstruction={(red, green, blue)}')

    seen = set()

    def drop():
        [pid] = until(lambda: set(re.findall(r'^HC_APP_RESULT=(\d+)$', log.read_text(), re.MULTILINE)) - seen, 'new HDR thumbnail')
        seen.add(pid)
        pointer = panel_input(log, int(pid))
        ledger = home / f'{pid}-uri'
        receiver_log = home / f'{pid}-drop.log'
        receiver = Path(__file__).with_name('plasma_feedback_gate.py')
        with program([sys.executable, '-I', receiver, '--drop', ledger, pid, inspector], {**app, 'GDK_BACKEND': 'wayland'}, receiver_log) as child:
            def mapped():
                if child.poll() is not None:
                    raise RuntimeError(f'GTK URI drop receiver exited: {receiver_log.read_text()}')
                return 'HC_DROP_READY' in receiver_log.read_text()
            until(mapped, 'independent GTK receiver on private HDR output')
            (left, top, width, height), _ = pointer.send('sample')
            x, y = left + width // 2, top + height // 2
            # Enter the fullscreen GTK target, then move inside it so Wayland can negotiate the drop.
            if left <= 112:
                raise RuntimeError(f'Expected the result card on the right of the HDR output: {(left, top, width, height)}')
            pointer.send('press', x, y)
            pointer.send('move', x - 24, y)
            pointer.send('move', 112, 56)
            pointer.send('move', 96, 64)
            pointer.send('release', 96, 64)
            if child.wait(timeout=20) or not ledger.is_file():
                raise RuntimeError(f'GTK receiver failed to decode the URI after result exit: {receiver_log.read_text()}')
            mime, uris = json.loads(ledger.read_text())
            if mime != 'text/uri-list' or len(uris) != 1:
                raise RuntimeError(f'Unexpected drag offer: {mime}, {uris}')
        return uris[0], Path(Gio.File.new_for_uri(uris[0]).get_path())

    configure(copy='sdr', drag='heic', pair=False, thumbnail=True)
    open_editor()
    click('Copy')
    closed('explicit HDR capture copied as SDR PNG')
    if 'image/png' not in mime_types() or 'image/heic' in mime_types() or list(shots.glob('*')):
        raise RuntimeError('Explicit SDR clipboard preference created a file or offered HEIC')
    bare = png(clipboard()).get_pixels()
    _, temporary = drop()
    if not temporary.is_relative_to(Path(app['XDG_RUNTIME_DIR'])) or temporary.suffix != '.heic' or list(shots.glob('*')):
        raise RuntimeError('Copy-only HDR drag did not deliver a private runtime HEIC without a saved capture')
    inspect(temporary)

    configure()
    open_editor()
    click('Copy')
    closed('explicit HEIC Copy')
    if 'image/heic' not in mime_types() or list(shots.glob('*')):
        raise RuntimeError(f'Explicit HDR Copy did not offer HEIC independently of Save: {mime_types()}')
    copied = home / 'clipboard.heic'
    copied.write_bytes(clipboard('image/heic'))
    inspect(copied)

    shots.mkdir(mode=0o700, exist_ok=True)
    occupied = shots / 'Pair.png'
    occupied.write_bytes(b'existing companion')
    before = {occupied}
    for copy, drag, pair in [('sdr', 'heic', True), ('heic', 'sdr', False)]:
        configure(copy=copy, drag=drag, pair=pair, thumbnail=True)
        pointer = open_editor()
        stroke(pointer)
        finish()
        closed('combined native HDR publish')
        new = set(shots.iterdir()) - before
        [primary] = [p for p in new if p.suffix == '.heic']
        companion = primary.with_suffix('.png')
        if new != ({primary, companion} if pair else {primary}) or any(stat.S_IMODE(p.stat().st_mode) != 0o600 for p in new):
            raise RuntimeError(f'Wrong native HDR outputs or permissions: {new}')
        if occupied.read_bytes() != b'existing companion' or (pair and primary.stem == occupied.stem):
            raise RuntimeError('Existing companion was overwritten or paired with an unrelated HEIC')
        uri, dropped = drop()
        if drag == 'heic':
            if uri != primary.as_uri() or 'image/png' not in mime_types() or 'image/heic' in mime_types():
                raise RuntimeError('HEIC drag or independent SDR clipboard did not match the selected formats')
            sdr = png(companion.read_bytes())
            if sdr.get_pixels() != png(clipboard()).get_pixels():
                raise RuntimeError('Native annotated SDR companion differs from the requested PNG clipboard')
        else:
            if not dropped.is_relative_to(Path(app['XDG_RUNTIME_DIR'])) or dropped.suffix != '.png' or 'image/heic' not in mime_types():
                raise RuntimeError(f'Expected a distinct temporary SDR drop with independent HEIC clipboard, got {uri} and {mime_types()}')
            sdr = png(dropped.read_bytes())
            copied.write_bytes(clipboard('image/heic'))
        sample = ink_sample(sdr, bare)
        check_ink(primary, sample, sdr)
        if copy == 'heic':
            check_ink(copied, sample, sdr)
        before.update(new)

    configure()
    set_sentinel()
    pointer = open_editor()
    click('More')
    click('Save As')
    until(lambda: button('', entry=True), 'HEIC Save As filename field')
    click('Cancel')
    hit = until(lambda: button('More'), 'original editor restored after HEIC chooser cancellation')
    if hit.get_process_id() != pointer.pid:
        raise RuntimeError('Cancelling HEIC Save As replaced the editor')
    pointer.send('escape')
    closed('physical Escape cancels HDR editor')
    if set(shots.iterdir()) != before or occupied.read_bytes() != b'existing companion':
        raise RuntimeError('Cancelling HDR editing changed the existing outputs')
    check_sentinel()
    print('Verified native gain-map clipboard, annotated companion and primary, both Wayland drag formats, collision and cancellation')
