"""Lock a new virtual KWin with its installed screenshot editor open."""
import os
from pathlib import Path
import select
import signal
import subprocess
import sys
import tempfile
import time


def wait_for(check, description):
    deadline = time.monotonic() + 8
    while time.monotonic() < deadline:
        value = check()
        if value:
            return value
        time.sleep(0.03)
    raise RuntimeError(f'Timed out waiting for {description}')


def run(home, prefix, grace_plugin, acquiring=False):
    import dbus
    from dbus.mainloop.glib import DBusGMainLoop
    from gi.repository import GLib

    runtime = home / 'runtime'
    runtime.mkdir(mode=0o700)
    address = 'unix:path=' + str(runtime / 'bus')
    # No service activation, host Wayland socket, or connection to logind.
    config = home / 'bus.conf'
    config.write_text(f'<busconfig><type>session</type><listen>{address}</listen><auth>EXTERNAL</auth>'
                      '<policy context="default"><allow send_destination="*"/><allow receive_sender="*"/>'
                      '<allow own="*"/></policy></busconfig>')
    env = dict(HOME=str(home), PATH=os.defpath, LANG='C.UTF-8', XDG_RUNTIME_DIR=str(runtime),
               XDG_DATA_HOME=str(home / 'data'), XDG_CONFIG_HOME=str(home / 'config'),
               XDG_CACHE_HOME=str(home / 'cache'), XDG_CURRENT_DESKTOP='KDE', XDG_SESSION_TYPE='wayland',
               DBUS_SESSION_BUS_ADDRESS=address, DBUS_SYSTEM_BUS_ADDRESS='unix:path=' + str(home / 'no-system-bus'),
               QT_PLUGIN_PATH=str(prefix / 'lib/qt6/plugins'), QT_NO_XDG_DESKTOP_PORTAL='1',
               QT_QPA_PLATFORMTHEME='generic', LIBGL_ALWAYS_SOFTWARE='1', TMPDIR=str(home.parent))
    if grace_plugin:
        env['QT_PLUGIN_PATH'] = str(grace_plugin) + os.pathsep + env['QT_PLUGIN_PATH']
    editor = (prefix / 'bin/hyprcapture-plasma').resolve(strict=True)
    screenshots = home / 'Pictures/Screenshots'
    screenshots.mkdir(parents=True)
    previous = screenshots / 'previous.png'
    previous.write_bytes(b'unchanged')

    command = ['dbus-run-session', '--config-file=' + str(config), '--', 'kwin_wayland', '--virtual',
               '--socket', 'hc-installed-lock', '--width', '640', '--height', '480', '--no-global-shortcuts', '--no-kactivities']
    with (home / 'kwin.log').open('w') as log:
        group = subprocess.Popen(command, cwd=home, env=env, stdout=log, stderr=subprocess.STDOUT, start_new_session=True)
        try:
            wait_for((runtime / 'bus').is_socket, 'the private bus')
            bus = dbus.bus.BusConnection(address, mainloop=DBusGMainLoop())
            locker_name = 'org.freedesktop.ScreenSaver'
            wait_for(lambda: bus.name_has_owner('org.kde.KWin') and bus.name_has_owner(locker_name) and
                     (runtime / 'hc-installed-lock').is_socket(), 'the private locker')
            daemon = dbus.Interface(bus.get_object('org.freedesktop.DBus', '/org/freedesktop/DBus'), 'org.freedesktop.DBus')
            kwin = int(daemon.GetConnectionUnixProcessID('org.kde.KWin'))
            if os.getpgid(kwin) != group.pid or daemon.GetConnectionUnixProcessID(locker_name) != kwin:
                raise RuntimeError('The virtual compositor must own both services on the private bus')
            screen_saver = bus.get_object(locker_name, '/ScreenSaver')
            locker = dbus.Interface(screen_saver, locker_name)
            settings = dbus.Interface(screen_saver, 'org.kde.screensaver')
            events = []
            def record(state):
                events.append((state, time.monotonic()))
            settings.connect_to_signal('AboutToLock', lambda: record('about-to-lock'))
            locker.connect_to_signal('ActiveChanged', lambda active: record('locked' if active else 'unlocked'))
            loop = GLib.MainContext.default()
            def observed(expected):
                while loop.pending():
                    loop.iteration(False)
                return [state for state, _ in events] == expected

            effects = dbus.Interface(bus.get_object('org.kde.KWin', '/Effects'), 'org.kde.kwin.Effects')
            wait_for(lambda: effects.isEffectLoaded('hyprcapture_plasma_effect'), 'the installed effect')
            capture = dbus.Interface(bus.get_object('org.kde.KWin', '/org/hyprcapture/Plasma'), 'org.hyprcapture.Plasma1')
            children = Path(f'/proc/{kwin}/task/{kwin}/children')
            def editors():
                return [int(pid) for pid in children.read_text().split() if Path(f'/proc/{pid}/exe').resolve() == editor]
            if locker.GetActive():
                raise RuntimeError('The fixture must start unlocked')
            if acquiring:
                # An active unsupported paint pass keeps the production service waiting before its first frame.
                props = dbus.Interface(bus.get_object('org.kde.KWin', '/Effects'), 'org.freedesktop.DBus.Properties')
                if not effects.loadEffect('showpaint') or 'showpaint' not in props.Get('org.kde.kwin.Effects', 'activeEffects'):
                    raise RuntimeError('The private startup barrier effect is not active')
                replies = []
                capture.Start(reply_handler=replies.append, error_handler=replies.append, timeout=8)
                def pending_editor():
                    observed([])  # Dispatch the request and any premature Start reply.
                    if replies:
                        raise RuntimeError(f'Start completed before lock: {replies!r}')
                    return editors()
                [pid] = wait_for(pending_editor, 'the installed editor waiting for frames')
            else:
                if capture.Start(timeout=8):
                    raise RuntimeError('The installed editor did not open on the unlocked output')
                [pid] = editors()
            # Pin the editor across lock and PID reuse.
            pidfd = os.pidfd_open(pid)
            try:
                exited = select.poll()
                exited.register(pidfd, select.POLLIN)
                if exited.poll(0):
                    raise RuntimeError('The editor exited before lock')
                if grace_plugin:
                    # Start a three-second idle timer after the editor is open. KDE's standard
                    # five-second grace period applies to automatic locks with authentication enabled.
                    config_dir = home / 'config'
                    config_dir.mkdir(exist_ok=True)
                    (config_dir / 'kscreenlockerrc').write_text('[Daemon]\nAutolock=true\nTimeout=0.05\n'
                                                               'Lock=true\nRequirePassword=true\nLockGrace=5\n')
                    settings.configure()
                else:
                    locker.Lock(timeout=8)
                wait_for(lambda: observed(['about-to-lock', 'locked']), 'AboutToLock followed by ActiveChanged(true)')
                if not locker.GetActive() or not exited.poll(5000):
                    raise RuntimeError('The real lock did not engage and revoke the open editor')
            finally:
                os.close(pidfd)
            if acquiring:
                wait_for(lambda: observed(['about-to-lock', 'locked']) and replies, 'the pending Start reply after lock')
                if replies[0] not in ('The capture session was cancelled.', 'The screenshot editor exited during startup.'):
                    raise RuntimeError(f'Unexpected startup result after lock: {replies!r}')
                print(f'PASS: lock revoked the pending acquisition: {replies[0]}')
            wait_for(lambda: not editors(), 'KWin to reap the revoked editor')
            def locked_rejection():
                if not locker.GetActive() or editors():
                    raise RuntimeError('Expected a locked output with no capture editor')
                reply = capture.Start()
                if not locker.GetActive() or editors():
                    raise RuntimeError('Capture changed the locked state or opened an editor')
                if reply == 'A screenshot is already active.':
                    # KWin may still be dispatching QProcess::finished for the exited editor.
                    return False
                if reply != 'KWin could not start an unlocked capture session.':
                    raise RuntimeError(f'Unexpected capture reply while locked: {reply!r}')
                return True
            wait_for(locked_rejection, 'KWin to explicitly reject capture because the screen is locked')
            if grace_plugin:
                if not effects.loadEffect('hyprcapture_grace_activity'):
                    raise RuntimeError('Could not load the private pointer fixture')
                wait_for(lambda: observed(['about-to-lock', 'locked', 'unlocked']), 'idle grace cancellation')
                if locker.GetActive() or editors() or capture.Start(timeout=8):
                    raise RuntimeError('Expected an unlocked output with no editor until a fresh Start')
                [new_pid] = editors()
                if new_pid == pid or daemon.GetConnectionUnixProcessID('org.kde.KWin') != kwin:
                    raise RuntimeError('Expected a fresh installed editor in the original KWin process')
                interval_ms = (events[2][1] - events[1][1]) * 1000
                print(f'PASS: observed AboutToLock, locked, then idle grace cancellation {interval_ms:.0f} ms later. '
                      f'No editor resumed. A fresh Start opened editor {new_pid} after {pid} exited in the same KWin.')
            if list(screenshots.iterdir()) != [previous] or previous.read_bytes() != b'unchanged':
                raise RuntimeError('The cancelled session changed the output directory')
            print('PASS: real lock closed the installed editor, denied a new capture and preserved the output directory')
        except Exception:
            print((home / 'kwin.log').read_text(errors='replace')[-3000:])
            raise
        finally:
            if group.poll() is None:
                os.killpg(group.pid, signal.SIGTERM)
                try:
                    group.wait(timeout=4)
                except subprocess.TimeoutExpired:
                    os.killpg(group.pid, signal.SIGKILL)
                    group.wait(timeout=4)
            # KWin can outlive dbus-run-session and keep writing its QML cache into the temporary home.
            deadline = time.monotonic() + 4
            try:
                while time.monotonic() < deadline:
                    os.killpg(group.pid, signal.SIGKILL)
                    time.sleep(.05)
            except ProcessLookupError:
                pass


if __name__ == '__main__':
    if len(sys.argv) > 2:
        raise SystemExit('Usage: plasma_installed_lock.py [--acquiring | IDLE_GRACE_PLUGIN_ROOT]')
    prefix = os.environ.get('HC_PLASMA_TEST_PREFIX')
    if not prefix:
        print('SKIP: set HC_PLASMA_TEST_PREFIX to a staged Plasma installation')
        raise SystemExit(77)
    with tempfile.TemporaryDirectory(prefix='hc-installed-lock-') as directory:
        acquiring = sys.argv[1:] == ['--acquiring']
        plugin = Path(sys.argv[1]).resolve(strict=True) if len(sys.argv) == 2 and not acquiring else None
        run(Path(directory), Path(prefix).resolve(strict=True), plugin, acquiring)
