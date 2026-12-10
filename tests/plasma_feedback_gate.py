"""Exercise published results through independent Wayland and D-Bus consumers in private KWin."""
import json
import os
import re
import select
import subprocess
import sys
import time
from pathlib import Path


def services(ledger):
    import dbus
    import dbus.service
    from dbus.mainloop.glib import DBusGMainLoop
    from gi.repository import GLib

    DBusGMainLoop(set_as_default=True)
    bus = dbus.SessionBus()
    notify = 'org.freedesktop.Notifications'
    manager = 'org.freedesktop.FileManager1'

    def record(**fields):
        with ledger.open('a') as out:
            print(json.dumps(fields), file=out)

    class Notifications(dbus.service.Object):
        @dbus.service.method(notify, in_signature='', out_signature='ssss')
        def GetServerInformation(self):
            return 'private capture test', 'fixture', '1.0', '1.2'

        @dbus.service.method(notify, in_signature='', out_signature='as')
        def GetCapabilities(self):
            return ['body', 'actions']

        @dbus.service.method(notify, in_signature='susssasa{sv}i', out_signature='u')
        def Notify(self, app, replaces, icon, summary, body, actions, hints, timeout):
            files = (Path.home() / 'Pictures/Screenshots').glob('*.png')
            record(method='Notify', app=app, summary=summary, body=body, files=[p.name for p in files if p.is_file()])
            return 1

    class FileManager(dbus.service.Object):
        @dbus.service.method(manager, in_signature='ass', out_signature='')
        def ShowItems(self, uris, startup):
            record(method='ShowItems', uris=uris)

        @dbus.service.method(manager, in_signature='ass', out_signature='')
        def ShowFolders(self, uris, startup):
            record(method='ShowFolders', uris=uris)

    owners = [dbus.service.BusName(name, bus=bus, do_not_queue=True) for name in (notify, manager)]
    objects = [Notifications(owners[0], '/org/freedesktop/Notifications'), FileManager(owners[1], '/org/freedesktop/FileManager1')]
    GLib.MainLoop().run()
    del objects


def drop_target(path, sender=None, inspector=None):
    import gi
    gi.require_version('Gtk', '3.0')
    gi.require_version('Gdk', '3.0')
    from gi.repository import Gdk, GdkPixbuf, Gio, GLib, Gtk

    win = Gtk.Window(title='Private URI receiver')
    win.set_decorated(False)
    win.fullscreen()
    win.drag_dest_set(Gtk.DestDefaults.ALL, [Gtk.TargetEntry.new('text/uri-list', 0, 1)], Gdk.DragAction.COPY)
    offers = []

    def receive(_, context, x, y, selection, info, timestamp):
        offers.append((selection.get_target().name(), selection.get_uris()))
        GLib.idle_add(Gtk.main_quit)
    win.connect('drag-data-received', receive)
    win.connect('map', lambda *_: print('HC_DROP_READY', flush=True))
    sender_fd = os.pidfd_open(sender) if sender is not None else None
    win.show_all()
    Gtk.main()
    Gdk.Display.get_default().flush()
    [(mime, uris)] = offers
    if sender_fd is not None:
        try:
            if not select.select([sender_fd], [], [], 8)[0]:
                raise RuntimeError('Result process did not exit after GTK accepted the drop')
        finally:
            os.close(sender_fd)
        [uri] = uris
        source = Path(Gio.File.new_for_uri(uri).get_path()).resolve(strict=True)
        if not source.is_relative_to(Path.home()) or not source.is_file() or source.stat().st_mode & 0o077:
            raise RuntimeError('Expected a private file in the isolated capture home')
        if source.suffix == '.heic':
            subprocess.run([inspector, '--inspect-file', source, '--reference-patches'], check=True, timeout=10)
        elif source.suffix == '.png':
            image = GdkPixbuf.Pixbuf.new_from_file(str(source))
            if (image.get_width(), image.get_height()) != (383, 127):
                raise RuntimeError('Delayed PNG drop lost native HDR selection dimensions')
        else:
            raise RuntimeError(f'Unexpected dropped image format: {source.suffix}')
    path.write_text(json.dumps([mime, uris]))


def run(stack, app, config, home, shots, log, launch, click, button, panel_button, until, alive, screenshot, clipboard, bus, program, panel_input, failed_save_as):
    import dbus
    from gi.repository import GdkPixbuf
    here = Path(__file__).resolve()

    def preferences(thumbnail, notify):
        (config / 'hyprcapture-plasma.ini').write_text(
            f'[Capture]\nshow_thumbnail={str(thumbnail).lower()}\nscreenshot_notification={str(notify).lower()}\nthumbnail_timeout_ms=30000\n')

    preferences(True, True)
    ledger = home / 'service-events'
    ledger.touch()
    daemon = stack.enter_context(program([sys.executable, '-I', here, '--services', ledger], app, home / 'mock.log'))
    notify = 'org.freedesktop.Notifications'
    manager = 'org.freedesktop.FileManager1'
    until(lambda: bus.name_has_owner(notify) and bus.name_has_owner(manager), 'private desktop service mocks')
    ni = dbus.Interface(bus.get_object(notify, '/org/freedesktop/Notifications'), notify)
    fm = dbus.Interface(bus.get_object(manager, '/org/freedesktop/FileManager1'), manager)
    ni.Notify('private test', 0, '', 'calibrate', '', [], {}, -1)
    fm.ShowFolders([home.as_uri()], '')

    def events():
        if daemon.poll() is not None:
            raise RuntimeError('Private desktop service mock stopped')
        return [json.loads(row) for row in ledger.read_text().splitlines()]

    def counts():
        return log.read_text().count('HC_APP_RESULT='), sum(e['method'] == 'Notify' for e in events())

    if [event['method'] for event in events()] != ['Notify', 'ShowFolders']:
        raise RuntimeError('Private service calibration failed')
    ledger.write_text('')
    seen = set()

    def consume_result():
        until(lambda: not alive(), 'publication closes the editor')
        def fresh():
            return [int(p) for p in re.findall(r'^HC_APP_RESULT=(\d+)$', log.read_text(), re.MULTILINE) if int(p) not in seen]
        [pid] = until(fresh, 'new installed --result thumbnail surface')
        seen.add(pid)
        return panel_input(log, pid)

    def publish(action):
        launch()
        click(action, panel=True)
        return consume_result()

    def saved_result(existing):
        paths = set(shots.glob('*.png')) - existing
        if len(paths) != 1:
            raise RuntimeError(f'Expected one newly published PNG, got {paths}')
        path = paths.pop()
        screenshot(path.read_bytes())
        until(lambda: any(e['method'] == 'Notify' and e['app'] == 'HyprCapture' and path.name in e['body'] and path.name in e['files']
                          for e in events()), 'Notify naming exactly the accepted file after publication')
        return path

    def seed(data, mime='text/plain'):
        subprocess.run(['wl-copy', '--type', mime], env=app, input=data, timeout=4, check=True)
        until(lambda: clipboard(mime) == data, 'independent clipboard offer')

    def center(pointer):
        (x, y, w, h), _ = pointer.send('sample')
        return x + w // 2, y + h // 2

    def menu_action(result, name):
        result.send('context', *center(result))
        hit = until(lambda: button(name, result=True), f'visible thumbnail action {name}')
        if not hit.get_action_iface().do_action(0):
            raise RuntimeError(f'Thumbnail refused {name}')

    def closed(result):
        until(lambda: not Path(f'/proc/{result.pid}/exe').exists(), 'result worker to close')

    def swipe(result, direction):
        result.send('swipe-' + direction, *center(result))
        closed(result)

    previous = b'clipboard before private capture'
    newer = b'independent offer after capture'
    seed(previous)
    # Force failure before the destination directory can be created.
    shots.write_bytes(b'not a directory')
    launch()
    click('Save', panel=True)
    until(lambda: button('More', 'Could not create the Screenshots directory'), 'visible failed Save')
    time.sleep(.4)
    if shots.read_bytes() != b'not a directory' or events() or 'HC_APP_RESULT=' in log.read_text() or clipboard('text/plain') != previous:
        raise RuntimeError('Failed Save changed a file, clipboard, result surface or notification state')
    shots.unlink()
    click('Save', panel=True)
    result = consume_result()
    first = saved_result(set())
    original = first.read_bytes()
    menu_action(result, 'Show in folder')

    dropped = home / 'dropped-uri'
    drop_log = home / 'drop.log'
    with program([sys.executable, '-I', here, '--drop', dropped], dict(app, GDK_BACKEND='wayland'), drop_log) as receiver:
        def receiver_ready():
            if receiver.poll() is not None:
                raise RuntimeError(f'Private GTK receiver exited: {drop_log.read_text()}')
            return 'HC_DROP_READY' in drop_log.read_text()
        until(receiver_ready, 'mapped private GTK drop target')
        x, y = center(result)
        result.send('press', x, y)
        result.send('move', x + (24 if x < 640 else -24), y)
        result.send('move', 620, 340)
        result.send('move', 640, 360)
        result.send('release', 640, 360)
        until(dropped.is_file, 'Wayland data offer accepted by independent receiver')
        if json.loads(dropped.read_text()) != ['text/uri-list', [first.as_uri()]]:
            raise RuntimeError('Drop receiver did not receive the saved file URI')
        closed(result)

    launch()
    pid = panel_button('More').get_process_id()
    before_failure = counts()
    failed_save_as(pid)
    time.sleep(.4)  # Let KWin map any erroneously launched helper and dispatch pending Notify calls.
    after_failure = counts()
    if after_failure != before_failure or clipboard('text/plain') != previous:
        raise RuntimeError(f'Failed Save As changed (result surfaces, Notify calls) {before_failure} → {after_failure}, or the clipboard')
    print(f'Failed Save As kept (result surfaces, Notify calls) at {before_failure}; editor and original file retained')
    click('Save', panel=True)
    second_result = consume_result()
    second = saved_result({first})
    swipe(second_result, 'right')
    if second.read_bytes() != original or clipboard('text/plain') != previous:
        raise RuntimeError('Dismissing a saved result changed the image or clipboard')
    third_result = publish('Save')
    third = saved_result({first, second})
    seed(newer)
    swipe(third_result, 'down')
    if third.exists() or first.read_bytes() != original or second.read_bytes() != original or clipboard('text/plain') != newer:
        raise RuntimeError('Deleting a saved result did not preserve unrelated files and the current clipboard')

    for superseded in (False, True):
        seed(previous, 'text/plain;charset=utf-8')
        saved = publish('Save')
        path = saved_result({first, second})
        menu_action(saved, 'Copy image')
        screenshot(until(clipboard, 'thumbnail Copy image replacing the old text selection'))
        if superseded:
            seed(newer)
        swipe(saved, 'down')
        if path.exists() or clipboard('text/plain') != (newer if superseded else previous) or clipboard():
            raise RuntimeError('Save → Copy image → Delete did not remove its file and respect clipboard ownership')

    stale_result = publish('Save')
    reused = saved_result({first, second})
    moved = reused.rename(home / 'published-original.png')
    reused.write_bytes(b'new file at old path')

    def rejected(result):
        result.send('swipe-down', *center(result))
        until(lambda: button(None, 'no longer available', result=True), 'visible stale ownership error')
        swipe(result, 'right')

    rejected(stale_result)
    if moved.read_bytes() != original or reused.read_bytes() != b'new file at old path' or clipboard('text/plain') != newer:
        raise RuntimeError('Deleting a superseded save changed an unowned file or clipboard')

    for superseded in (False, True):
        seed(previous)
        result = publish('Copy')
        png = until(clipboard, 'published clipboard PNG')
        screenshot(png)
        if superseded:
            # An independent Wayland owner offers identical bytes and MIME. Comparing
            # contents instead of selection ownership would incorrectly restore text.
            seed(png, 'image/png')
            rejected(result)
            expected = (b'', png)
        else:
            swipe(result, 'down')
            expected = (previous, b'')
        if (clipboard('text/plain'), clipboard()) != expected or set(shots.glob('*')) != {first, second, reused}:
            raise RuntimeError('Copy-only delete did not respect clipboard ownership or modified an unrelated file')
    if counts()[1] != 6:
        raise RuntimeError('Expected exactly one notification per accepted Save and none for failed Save or Copy')

    def full_save():
        before = set(shots.glob('*.png'))
        marker = Path(app['XDG_RUNTIME_DIR']) / 'hc-feedback-full'
        marker.touch()
        try:
            launch()
            click('Display (F)')
            click('Save')
            until(lambda: not alive(), 'full display saved with current feedback preferences')
        finally:
            marker.unlink()
        [path] = set(shots.glob('*.png')) - before
        image = GdkPixbuf.Pixbuf.new_from_file(str(path))
        if (image.get_width(), image.get_height()) != (1280, 720):
            raise RuntimeError('Expected a complete private virtual display')
        return path, image

    start_windows, start_notifications = counts()
    preferences(False, False)
    _, baseline = full_save()
    time.sleep(.35)
    if counts() != (start_windows, start_notifications):
        raise RuntimeError('Disabled preferences still produced result feedback')

    preferences(True, False)
    visible = publish('Save')
    (left, top, width, height), grid = visible.send('pixels')
    bg = baseline.get_pixels()
    different = 0
    for y in range(1, 8):
        for x in range(1, 8):
            i = ((y-1)*7 + x-1)*8
            alpha, r, g, b = bytes.fromhex(grid[i:i+8])
            at = (top + y*height//8) * baseline.get_rowstride() + (left + x*width//8) * baseline.get_n_channels()
            if alpha == 255 and any(abs(value-back) > 80 for value, back in zip((r, g, b), bg[at:at+3])):
                different += 1
    if different < 3 or counts() != (start_windows + 1, start_notifications):
        raise RuntimeError(f'Thumbnail-only result did not independently obscure the source: witnesses={different}, counts={counts()}')

    preferences(False, True)
    path, later = full_save()
    until(lambda: any(e['method'] == 'Notify' and path.name in e['body'] for e in events()), 'notification-only result')
    if later.get_pixels() != bg or visible.send('pixels')[1] != grid or counts() != (start_windows + 1, start_notifications + 1):
        raise RuntimeError('Subsequent capture included the live thumbnail, changed it, or did not honor notification-only settings')

    # Never direct a lock request to any locker other than this fixture's private KWin.
    name = 'org.freedesktop.ScreenSaver'
    if bus.get_name_owner(name) != bus.get_name_owner('org.kde.KWin'):
        raise RuntimeError('Unexpected private screen locker owner')
    locker = dbus.Interface(bus.get_object(name, '/ScreenSaver'), name)
    if locker.GetActive() or not Path(f'/proc/{visible.pid}/exe').exists():
        raise RuntimeError('Expected a visible result on an unlocked private output')
    locker.Lock(timeout=8)
    until(locker.GetActive, 'private KWin locker activation')
    closed(visible)
    until(lambda: any((e['method'], e.get('uris')) in (('ShowItems', [first.as_uri()]), ('ShowFolders', [shots.as_uri()])) for e in events()),
          'private file manager to open the containing directory', 2)
    print(f'PASS: failed Save stayed silent; folder and URI drop reached independent consumers; swipes, saved/copy-only undo and ownership checks passed. Independent preferences, {different} contrasting thumbnail samples, clean full-display capture and real lock revocation passed.')


if __name__ == '__main__':
    if len(sys.argv) == 3 and sys.argv[1] == '--services':
        services(Path(sys.argv[2]))
    elif len(sys.argv) == 3 and sys.argv[1] == '--drop':
        drop_target(Path(sys.argv[2]))
    elif len(sys.argv) == 5 and sys.argv[1] == '--drop':
        drop_target(Path(sys.argv[2]), int(sys.argv[3]), sys.argv[4])
    else:
        raise SystemExit('Use plasma_app_gate.py --feedback to run the installed feedback gate.')
