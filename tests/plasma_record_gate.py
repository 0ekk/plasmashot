"""Decode recordings made through the installed desktop entry against private synthetic sources."""
import json
import os
import re
import runpy
import socket
import subprocess
import time
from pathlib import Path


def configure(config, videos, *, fmt='mp4', sound='off', duration=2, countdown=0, hdr=False, **overrides):
    keys = {'screenshot_mode': 'hdr' if hdr else 'sdr', 'include_cursor': 'false', 'show_thumbnail': 'false',
            'screenshot_notification': 'false', 'hdr_clipboard_format': 'sdr', 'window_border': 'remove', 'window_shadow': 'remove',
            'record_save_dir': videos, 'record_format': fmt, 'record_audio': sound, 'record_audio_output': 'hc_system',
            'record_audio_input': 'hc_microphone', 'record_fps': 10, 'record_max_seconds': duration,
            'record_countdown_seconds': countdown, **overrides}
    (config / 'hyprcapture-plasma.ini').write_text('[Capture]\n' + ''.join(f'{k}={v}\n' for k, v in keys.items()))


def recording_state():
    """Read the v1 JSON that status bars receive from the effect's recording state socket."""
    with socket.socket(socket.AF_UNIX) as client:
        client.settimeout(3)
        client.connect(str(Path(os.environ['XDG_RUNTIME_DIR']) / 'hyprcapture' / 'recording.sock'))
        data = b''
        while chunk := client.recv(4096):
            data += chunk
    return json.loads(data)


def start(button, click, until, directory, countdown, *, pointer=None, fmt='mp4', sound='off', codec=None, formats=None, observe=None):
    from gi.repository import Atspi
    click('More')
    until(lambda: button('Scroll'), 'expanded More menu in the installed editor')
    if not button('Record'):
        raise RuntimeError('Missing Record in the expanded More menu of the installed editor')
    click('Record')

    def expand(widget):
        nodes = [until(lambda: button('Start'), 'record settings').get_parent()]
        for node in nodes:
            if node.get_accessible_id().endswith('.' + widget):
                break
            nodes.extend(node.get_child_at_index(i) for i in range(node.get_child_count()))
        else:
            raise RuntimeError(f'Could not find {widget} in the installed recording settings')
        if not node.get_action_iface().do_action(0):
            raise RuntimeError(f'Could not expand {widget}')
        listing = node.get_child_at_index(0)
        until(lambda: listing.get_extents(Atspi.CoordType.WINDOW).height > 0, 'mapped choice list')
        return listing

    if formats is not None:
        listing = expand('plasmaRecordFormat')
        offered = [listing.get_child_at_index(i).get_name() for i in range(listing.get_child_count())]
        pointer.send('enter')
        if offered != formats:
            raise RuntimeError(f'Recording formats {offered}, expected {formats}')
    for widget, value in [('plasmaRecordFormat', {'gif': 'GIF', 'apng': 'APNG', 'webp': 'WebP', 'mkv': 'MKV',
                                                  'mov': 'MOV', 'webm': 'WebM'}.get(fmt)),
                          ('plasmaRecordCodec', codec),
                          ('plasmaRecordAudio', {'system': 'System', 'microphone': 'Microphone', 'mix': 'Both'}.get(sound))]:
        if not value:
            continue
        listing = expand(widget)
        index = next(i for i in range(listing.get_child_count()) if listing.get_child_at_index(i).get_name() == value)
        for _ in range(index):
            pointer.send('next-choice')
        pointer.send('enter')
        # The accessible name identifies the field, not its value. Verify the
        # selection through the list and independently through the decoded file.
        def selected(listing=listing, index=index):
            return listing.get_child_at_index(index).get_state_set().contains(Atspi.StateType.SELECTED)
        until(selected, f'selected list item {value}', 3)
    before = set(directory.iterdir())
    pressed = time.monotonic()
    click('Start')
    if countdown:
        for second in range(countdown, 0, -1):
            hit = until(lambda second=second: button('Stop', f'Countdown: {second}'), f'visible countdown {second}', 3)
            if hit.get_state_set().contains(Atspi.StateType.ENABLED) or set(directory.iterdir()) != before:
                raise RuntimeError('Stop was enabled or a recording file appeared during the countdown')
            if observe:
                observe()
    def running():
        control = button('Stop', 'Recording ·')
        return control and control.get_state_set().contains(Atspi.StateType.ENABLED)
    until(running, 'visible running timer and enabled Stop', 10)
    active = time.monotonic()
    if countdown and active - pressed < countdown - .15:
        raise RuntimeError(f'Countdown expired after only {active - pressed:.3f} seconds')
    if any(p for p in set(directory.iterdir()) - before if not p.name.startswith('.')):
        raise RuntimeError('A public recording name appeared during capture')
    return active


def finished(videos, before, extension, button, until, alive):
    try:
        until(lambda: not alive(), 'recording publication and installed editor exit', 14)
    except RuntimeError:
        button('')  # Collect any visible status or error in the enclosing harness diagnostic.
        raise
    created = set(videos.iterdir()) - before
    if len(created) != 1 or next(iter(created)).suffix != '.' + extension:
        raise RuntimeError(f'Expected one complete {extension} publication, found {sorted(p.name for p in created)}')
    return created.pop()


def hdr(home, config, shots, log, inspector, launch, button, click, until, alive, clipboard, screenshot):
    media = runpy.run_path(str(Path(__file__).with_name('plasma_record_media.py')))
    videos = home / 'Recordings'
    videos.mkdir(mode=0o700)
    configure(config, videos, hdr=True)
    def open_editor():
        launch()
        pid = until(lambda: button('Save'), 'installed HDR editor').get_process_id()
        until(lambda: f'HC_APP_PANEL={pid} ' in log.read_text(), 'mapped HDR editor on the private output')
    open_editor()
    click('Save')
    until(lambda: not alive(), 'independent HDR still')
    [heic] = shots.glob('*.heic')
    reference = json.loads(subprocess.check_output([inspector, '--inspect-file', heic, '--reference-patches'], timeout=10))
    if (reference['width'], reference['height']) != (383, 127):
        raise RuntimeError(f'Unexpected HDR control dimensions {reference}')
    open_editor()
    click('Copy')
    until(lambda: not alive(), 'independent SDR PNG from the HDR selection')
    png = screenshot(clipboard(), size=(383, 127))
    xs = (72, 192, 308)
    expected = [tuple(png.get_pixels()[p:p + 3]) for x in xs
                for p in [64 * png.get_rowstride() + x * png.get_n_channels()]]
    open_editor()
    start(button, click, until, videos, 0)
    path = finished(videos, set(), 'mp4', button, until, alive)
    [video] = media['probe'](path, '-select_streams', 'v:0', '-show_streams')['streams']
    if (video['width'], video['height'], video.get('color_space'), video.get('color_transfer'),
            video.get('color_primaries'), video.get('color_range')) != (383, 127, 'bt709', 'iec61966-2-1', 'bt709', 'tv'):
        raise RuntimeError(f'HDR recording did not decode with native dimensions and SDR color tags: {video}')
    raw = media['decode'](path, '-map', '0:v:0', '-vf', 'crop=383:1:0:64:exact=1', '-fps_mode', 'passthrough',
                          '-pix_fmt', 'rgb24', '-f', 'rawvideo')
    stride = 383 * 3
    if len(raw) < 4 * stride or len(raw) % stride:
        raise RuntimeError('HDR recording has too few complete decoded rows')
    for offset in range(0, len(raw), stride):
        for x, target in zip(xs, expected):
            rgb = tuple(raw[offset + 3 * x:offset + 3 * x + 3])
            if max(abs(a - b) for a, b in zip(rgb, target)) > 8:
                raise RuntimeError(f'Decoded HDR-to-SDR RGB at x={x} is {rgb}, expected {target}')
    print(f'Native HDR still calibration passed; decoded {len(raw) // stride} SDR video frames matched '
          f'PNG controls at the 203-nit, 1000-nit and Display-P3 red patches {expected}', flush=True)


def run(app, home, config, log, shots, bus, source, program, launch, button, click, until, alive, panel_input, stack):
    import dbus
    from gi.repository import GdkPixbuf, Gio, GLib
    audio = runpy.run_path(str(Path(__file__).with_name('plasma_record_audio.py')))
    media = runpy.run_path(str(Path(__file__).with_name('plasma_record_media.py')))
    videos = home / 'Recordings'
    videos.mkdir(mode=0o700)
    configure(config, videos)
    def place(role, every=False):
        process = stack.enter_context(program([source, role], app, home / (role + '.log')))
        ready = re.compile(rf'^HC_WINDOW_READY {process.pid} {role} ([\d, -]+)$', re.MULTILINE)
        match = until(lambda: ready.search(log.read_text()), f'mapped moving-source fixture {role}')
        # Client, frame and visible (shadow) rectangles.
        rects = [tuple(map(int, r.split(','))) for r in match[1].split()]
        return process, rects if every else rects[0]

    def select(scope, wheel=True):
        launch()
        action = until(lambda: button('Display (F)'), 'installed desktop picker')
        pointer = panel_input(log, action.get_process_id())
        pointer.sample((0, 0, 1280, 720))
        if scope == 'screen':
            click('Display (F)')
        elif scope == 'region':
            pointer.send('press', 64, 64)
            pointer.send('move', 384, 304)
            pointer.send('release', 384, 304)
        elif scope == 'window':
            # Select the middle window through the overlapping opaque cover.
            pointer.send('move', 160, 216)
            if wheel:
                pointer.send('wheel-down')
            pointer.send('press', 160, 216)
            pointer.send('release', 160, 216)
        until(lambda: button('Save'), f'installed {scope} selection opened the editor')
        return pointer

    def save_png(scope):
        before = set(shots.glob('*.png'))
        select(scope)
        click('Save')
        until(lambda: not alive(), 'ordinary Save finished')
        [image] = set(shots.glob('*.png')) - before
        return GdkPixbuf.Pixbuf.new_from_file(str(image))

    def phase(pixbuf):
        if (pixbuf.get_width(), pixbuf.get_height()) != (320, 240):
            raise RuntimeError('Moving control crop has incorrect dimensions')
        pixels, channels = pixbuf.get_pixels(), pixbuf.get_n_channels()
        offset = 40 * pixbuf.get_rowstride()
        row = [tuple(pixels[offset + x * channels:offset + x * channels + 3]) for x in range(128)]
        green = [x for x, rgb in enumerate(row) if rgb[1] > 175 and rgb[0] < 65 and rgb[2] < 115]
        blue = [x for x, rgb in enumerate(row) if rgb[0] < 65 and rgb[1] < 85 and rgb[2] > 100]
        if len(green) != 24 or len(blue) != 104:
            raise RuntimeError(f'Moving control has {len(green)} green and {len(blue)} blue pixels across one period')
        return next(x for x in green if (x - 1) % 128 not in green)

    full, geometry = place('fullscreen')
    if geometry != (0, 0, 1280, 720):
        raise RuntimeError('Moving fullscreen source has unexpected geometry')
    stack.enter_context(audio['tones'](app, home, program, until))
    phases = set()
    for _ in range(6):
        phases.add(phase(save_png('region')))
        if len(phases) >= 2:
            break
    if len(phases) < 2:
        raise RuntimeError('Independent native PNG controls did not observe the synthetic bar move')
    print(f'Independent 320x240 native region PNG controls observed moving bar phases {sorted(phases)}', flush=True)
    def idle(when):
        if (state := recording_state())['phase'] != 'inactive':
            raise RuntimeError(f'Recording state {when}: {state}')

    def record(scope, size, sound, *, fmt='mp4', countdown=0, early=False, codec=None):
        configure(config, videos, duration=12 if early else 2, countdown=countdown)
        before = set(videos.iterdir())
        pointer = select(scope)
        relaunch = early == 'launch'
        active = start(button, click, until, videos, countdown, pointer=pointer, fmt=fmt, sound=sound, codec=codec,
                       observe=(lambda: idle('during the countdown')) if relaunch else None)
        expected = 2
        if relaunch:
            state = recording_state()
            output = Path(state['output'])
            if ((state['phase'], state['backend'], state['mode'], state['format'], output.parent, output.suffix) !=
                    ('recording', 'compositor', scope, fmt, videos.resolve(), '.' + fmt) or state['elapsedMs'] <= 0):
                raise RuntimeError(f'Unexpected recording state while capturing: {state}')
        if early:
            until(lambda: button('Stop', 'Recording · 0:01'), 'running timer reached one second', 3)
            expected = time.monotonic() - active
            launch() if relaunch else click('Stop')  # A second launch stops and saves, like record_toggle.
        path = finished(videos, before, fmt, button, until, alive)
        if relaunch:
            idle('after publication')
            if path.resolve() != output:
                raise RuntimeError(f'Recording state named {output}, but {path} was published')
            print(f'Recording state socket reported {output.name} while recording; a second launch saved it', flush=True)
        media['inspect'](path, size, expected, sound, source)
        return path

    full.terminate()
    full.wait(timeout=3)
    middle, middle_rect = place('middle')
    cover, cover_rect = place('cover')
    if middle_rect != (48, 144, 256, 192) or cover_rect != (96, 176, 256, 192):
        raise RuntimeError('Overlapping calibration windows have unexpected geometry')
    desktop = save_png('screen')
    offset = 240 * desktop.get_rowstride() + 180 * desktop.get_n_channels()
    cover_rgb = tuple(desktop.get_pixels()[offset:offset + 3])
    if max(abs(a - b) for a, b in zip(cover_rgb, (225, 30, 160))) > 9:
        raise RuntimeError(f'Expected the opaque foreground cover at 180,240, observed {cover_rgb}')
    selected = save_png('window')
    origin = 10 * selected.get_rowstride() + 10 * selected.get_n_channels()
    anchor_rgb = tuple(selected.get_pixels()[origin:origin + 3])
    if ((selected.get_width(), selected.get_height()) != (256, 192) or
            max(abs(a - b) for a, b in zip(anchor_rgb, (240, 180, 32))) > 9):
        raise RuntimeError(f'Window control has dimensions {(selected.get_width(), selected.get_height())} and corner {anchor_rgb}')
    print('Independent PNG controls observed the magenta foreground and the native 256×192 window beneath it', flush=True)
    window = record('window', (256, 192), 'mix')
    # The gold corner is unique to the selected client at its local origin. The verified bar strip is under the cover.
    anchor = media['decode'](window, '-map', '0:v:0', '-vf', 'crop=1:1:10:10:exact=1', '-fps_mode', 'passthrough',
                             '-pix_fmt', 'rgb24', '-f', 'rawvideo')
    if any(max(abs(a - b) for a, b in zip(anchor[i:i + 3], (240, 180, 32))) > 20 for i in range(0, len(anchor), 3)):
        raise RuntimeError('Occluded-window recording did not preserve the selected client origin')
    print('Screen control observed the magenta cover; every selected-window frame decoded its gold corner and underlying bars', flush=True)

    for client in (cover, middle):
        client.terminate()
        client.wait(timeout=3)

    def remembered():
        """remember_settings: change dropdowns, cancel, relaunch and find them restored; disabling uses the configuration."""
        from gi.repository import Atspi

        def expanded(node, phase):
            if not node.get_action_iface().do_action(0):
                raise RuntimeError(f'Could not expand {phase}')
            listing = node.get_child_at_index(0)
            until(lambda: listing.get_extents(Atspi.CoordType.WINDOW).height > 0, f'mapped {phase} list')
            time.sleep(0.5)  # KWin's configure arrives after the list maps.
            extents = listing.get_extents(Atspi.CoordType.WINDOW)
            if extents.width >= 640 or extents.height >= 360:  # Half of the 1280x720 output.
                raise RuntimeError(f'The {phase} list covers {extents.width}x{extents.height} of the output')
            return listing

        def panel_node(widget):
            nodes = [until(lambda: button('Start'), 'record settings').get_parent()]
            for node in nodes:
                if node.get_accessible_id().endswith('.' + widget):
                    return node
                nodes.extend(node.get_child_at_index(i) for i in range(node.get_child_count()))
            raise RuntimeError(f'Could not find {widget} in the recording settings')

        def chosen(listing):
            items = [listing.get_child_at_index(i) for i in range(listing.get_child_count())]
            return [item.get_name() for item in items if item.get_state_set().contains(Atspi.StateType.SELECTED)]

        def handle(pointer, listing, value):
            names = [listing.get_child_at_index(i).get_name() for i in range(listing.get_child_count())]
            if value is None:
                observed = chosen(listing)
                pointer.send('enter')  # Closing the list keeps the highlighted current item.
                return observed
            [current] = chosen(listing)
            for _ in range(names.index(value) - names.index(current)):
                pointer.send('next-choice')
            pointer.send('enter')
            until(lambda: chosen(listing) == [value], f'selected {value}', 3)
            return [value]

        def session(background=None, fmt=None, seconds=None):
            launch()
            action = until(lambda: button('Display (F)'), 'installed desktop picker')
            pointer = panel_input(log, action.get_process_id())
            pointer.sample((0, 0, 1280, 720))
            click('Options')
            observed = handle(pointer, expanded(until(lambda: button(None, object_name='plasmaWindowBackground'), 'background choice'), 'background'), background)
            pointer.send('press', 64, 64)
            pointer.send('move', 384, 304)
            pointer.send('release', 384, 304)
            until(lambda: button('Save'), 'region editor')
            click('More')
            until(lambda: button('Scroll'), 'expanded More menu')
            click('Record')
            observed += handle(pointer, expanded(panel_node('plasmaRecordFormat'), 'plasmaRecordFormat'), fmt)
            if observed[-1] == 'GIF':  # The duration row exists only for animated images.
                duration = panel_node('plasmaRecordDuration').get_value_iface()
                if seconds is not None:
                    duration.set_current_value(seconds)
                    until(lambda: duration.get_current_value() == seconds, f'{seconds}-second GIF duration', 3)
                observed.append(int(duration.get_current_value()))
            click('Cancel')  # Cancelling the panel keeps its choices.
            until(lambda: button('Save') and not button('Start'), 'editor after cancelling the record panel')
            click('Cancel')  # The editor's Cancel (Esc) discards the capture.
            until(lambda: not alive(), 'cancelled capture')
            return observed

        configure(config, videos, remember_settings='true')
        session('Black background', 'MKV')
        saved = (config / 'hyprcapture' / 'last-settings.ini').read_text()
        if 'windowBackground=black' not in saved or 'recordFormat=mkv' not in saved:
            raise RuntimeError(f'Cancelled capture did not remember its choices: {saved}')
        if (observed := session()) != ['Black background', 'MKV']:
            raise RuntimeError(f'Relaunch restored {observed}, expected the remembered black background and MKV')
        configure(config, videos, remember_settings='false')
        if (observed := session()) != ['System background', 'MP4']:
            raise RuntimeError(f'With remember_settings=false the panels showed {observed}, expected the configured defaults')
        # The GIF duration is remembered under its own key; the legacy key older versions wrote no longer caps recordings.
        configure(config, videos, remember_settings='true')
        ini = config / 'hyprcapture' / 'last-settings.ini'
        ini.write_text('[General]\nversion=1\nrecordMaxSeconds=5\n')
        session(None, 'GIF', 12)
        saved = ini.read_text()
        if 'recordAnimationSeconds=12' not in saved or 'recordMaxSeconds' in saved:
            raise RuntimeError(f'GIF duration was not remembered separately: {saved}')
        if (observed := session()) != ['System background', 'GIF', 12]:
            raise RuntimeError(f'Relaunch restored {observed}, expected the remembered 12-second GIF')
        ini.unlink()
        print('remember_settings restored the background and recording format after a cancelled capture; disabling it restored the configuration; '
              'the GIF duration was remembered separately and the legacy duration key was removed', flush=True)

    def rgba(path, size, points):
        # FFmpeg's native VP9 decoder drops the alpha side stream.
        decoder = ['-c:v', 'libvpx-vp9'] if path.suffix == '.webm' else []
        raw = subprocess.check_output(['ffmpeg', '-nostdin', '-v', 'error', *decoder, '-i', path, '-fps_mode', 'passthrough',
                                       '-pix_fmt', 'rgba', '-f', 'rawvideo', '-'], timeout=15)
        stride = size[0] * size[1] * 4
        if len(raw) < 4 * stride or len(raw) % stride:
            raise RuntimeError(f'{path.name} has too few complete RGBA frames')
        return [[tuple(raw[o + (y * size[0] + x) * 4:o + (y * size[0] + x) * 4 + 4]) for x, y in points]
                for o in range(0, len(raw), stride)]

    def near(rgba, color, alpha, tolerance=16):
        return abs(rgba[3] - alpha) <= 10 and (color is None or max(abs(a - b) for a, b in zip(rgba, color)) <= tolerance)

    def record_glass(fmt, settings, formats=None):
        configure(config, videos, fmt=fmt, **settings)
        before = set(videos.iterdir())
        pointer = select('window', wheel=False)
        start(button, click, until, videos, 0, pointer=pointer, fmt=None, formats=formats)
        return finished(videos, before, fmt, button, until, alive)

    glass, glass_rect = place('glass')
    if glass_rect != (96, 176, 256, 192):
        raise RuntimeError(f'Glass window has unexpected geometry {glass_rect}')
    # A transparent window offers only alpha-capable formats and starts from record_transparent_format/codec.
    for fmt, codec, configured in (('mkv', 'ffv1', 'ffv1'), ('webm', 'vp9', 'auto')):
        transparent = {'window_background': 'transparent', 'record_transparent_format': fmt, 'record_transparent_codec': configured}
        path = record_glass(fmt, transparent, ['WebM', 'MKV', 'APNG', 'WebP'] if fmt == 'mkv' else None)
        [video] = media['probe'](path, '-select_streams', 'v:0', '-show_streams')['streams']
        if video['codec_name'] != codec:
            raise RuntimeError(f'Transparent {fmt} recording used {video["codec_name"]}, expected {codec}')
        for gold, half, clear in rgba(path, (256, 192), [(10, 10), (160, 96), (224, 96)]):
            if not (near(gold, (240, 180, 32), 255) and near(half, (200, 40, 40), 128) and near(clear, None, 0)):
                raise RuntimeError(f'Transparent {fmt} frame decoded {gold}, {half}, {clear}')
    print('Transparent window recordings offered only WebM, MKV, APNG and WebP, honored the transparent defaults, '
          'and every MKV/FFV1 and automatic WebM/VP9 frame kept opaque, half and clear alpha', flush=True)
    glass.terminate()
    glass.wait(timeout=3)

    # record_solid_alpha composites inside the window over black and keeps the decoration shadow translucent.
    decor, (client_rect, frame_rect, visible_rect) = place('glass-decor', every=True)
    vx, vy, vw, vh = visible_rect
    if (vw, vh) == frame_rect[2:]:
        raise RuntimeError('Decorated glass window has no shadow')
    cx, cy = client_rect[0] - vx, client_rect[1] - vy
    points = [(cx + 10, cy + 10), (cx + 160, cy + 96), (cx + 224, cy + 96),
              (frame_rect[0] - vx + frame_rect[2] // 2, frame_rect[1] - vy + frame_rect[3] + 3)]
    solid = {'window_background': 'black', 'window_border': 'keep', 'window_shadow': 'keep', 'record_solid_alpha': 'true'}
    for gold, half, hole, shadow in rgba(record_glass('webm', solid), (vw, vh), points):
        if not (near(gold, (240, 180, 32), 255) and near(half, (100, 20, 20), 255) and near(hole, (0, 0, 0), 255)
                and 0 < shadow[3] < 255):
            raise RuntimeError(f'Solid-alpha WebM frame decoded {gold}, {half}, {hole}, shadow {shadow}')
    # MP4 cannot keep alpha: the recording falls back to the opaque black background.
    fallback = record_glass('mp4', solid)
    for gold, half, hole, shadow in rgba(fallback, (vw, vh), points):
        if not (near(half, (100, 20, 20), 255) and near(hole, (0, 0, 0), 255) and shadow[3] == 255 and max(shadow[:3]) <= 24):
            raise RuntimeError(f'Opaque solid-alpha fallback decoded {half}, {hole}, shadow {shadow}')
    print('Solid-alpha WebM kept the window opaque over black and its shadow translucent; MP4 fell back to opaque black', flush=True)
    decor.terminate()
    decor.wait(timeout=3)
    place('fullscreen')
    remembered()
    record('region', (320, 240), 'system', countdown=2, early=True)
    record('region', (320, 240), 'off', countdown=1, early='launch')
    record('screen', (1280, 720), 'microphone')
    for fmt in ('gif', 'apng', 'webp'):
        record('region', (320, 240), 'off', fmt=fmt)
    # The panel offers per-container codecs; the decoded stream proves the choice reached the encoder.
    for fmt, label, expected in (('mkv', 'FFV1', 'ffv1'), ('mp4', 'H.265', 'hevc')):
        path = record('region', (320, 240), 'off', fmt=fmt, codec=label)
        [stream] = media['probe'](path, '-select_streams', 'v:0', '-show_streams')['streams']
        if stream['codec_name'] != expected:
            raise RuntimeError(f'Selected {label} in {fmt.upper()} but decoded {stream["codec_name"]}')
        print(f'Installed panel recorded {fmt.upper()} with {label}', flush=True)

    configure(config, videos, sound='mix', duration=12)
    before = set(videos.iterdir())
    public_events = []
    watcher = Gio.File.new_for_path(str(videos)).monitor_directory(Gio.FileMonitorFlags.NONE, None)
    def changed(_monitor, file, _other, event):
        if event in (Gio.FileMonitorEvent.CREATED, Gio.FileMonitorEvent.MOVED_IN) and not file.get_basename().startswith('.'):
            public_events.append(file.get_basename())
    watcher.connect('changed', changed)
    try:
        select('region')
        start(button, click, until, videos, 0)
        until(lambda: button('Stop', 'Recording · 0:01'), 'active audio/video before lock')
        service = 'org.freedesktop.ScreenSaver'
        if bus.get_name_owner(service) != bus.get_name_owner('org.kde.KWin'):
            raise RuntimeError('Unexpected private locker owner')
        locker = dbus.Interface(bus.get_object(service, '/ScreenSaver'), service)
        locker.Lock(timeout=6)
        until(locker.GetActive, 'private KWin lock during active recording')
        until(lambda: not alive(), 'editor and recording revoked on lock')
        until(lambda: set(videos.iterdir()) == before, 'recording staging cleaned after lock')
        while GLib.MainContext.default().iteration(False):
            pass
        if public_events:
            raise RuntimeError(f'Lock-revoked recording published a file: {public_events}')
    finally:
        watcher.cancel()
    print('Lock revoked an active mixed recording with no public file creation and no remaining staging file', flush=True)
