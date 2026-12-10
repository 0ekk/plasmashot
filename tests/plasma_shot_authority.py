"""Check StartShot rejection, consent, disconnect and lock on a private virtual KWin."""
import json
import os
import select
import shlex
import socket
import subprocess
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path


def exercise(home):
    import dbus

    assert os.environ['WAYLAND_DISPLAY'] == 'hc-shot-auth' and Path(os.environ['XDG_RUNTIME_DIR']) == home / 'run'
    bus = dbus.SessionBus()
    capture = dbus.Interface(bus.get_object('org.kde.KWin', '/org/hyprcapture/Plasma'), 'org.hyprcapture.Plasma1')
    locker = dbus.Interface(bus.get_object('org.freedesktop.ScreenSaver', '/ScreenSaver'), 'org.freedesktop.ScreenSaver')
    assert not locker.GetActive()

    def shot(peer, mode='region'):
        return str(capture.StartShot(mode, False, dbus.types.UnixFd(peer.fileno()), timeout=15))

    invalid = 'Invalid screenshot request.'
    busy = 'A screenshot is already active.'
    for kind in (socket.SOCK_STREAM | socket.SOCK_NONBLOCK, socket.SOCK_SEQPACKET):
        a, b = socket.socketpair(type=kind)
        with a, b:
            assert shot(a) == invalid
    with socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET | socket.SOCK_NONBLOCK) as unconnected:
        assert shot(unconnected) == invalid
    # Hold startup before freeze, then disconnect while StartShot still owes its D-Bus reply.
    effects = dbus.Interface(bus.get_object('org.kde.KWin', '/Effects'), 'org.kde.kwin.Effects')
    assert effects.loadEffect('showpaint')
    daemon = dbus.Interface(bus.get_object('org.freedesktop.DBus', '/org/freedesktop/DBus'), 'org.freedesktop.DBus')
    pid = daemon.GetConnectionUnixProcessID('org.kde.KWin')
    children = Path(f'/proc/{pid}/task/{pid}/children')
    a, b = socket.socketpair(type=socket.SOCK_SEQPACKET | socket.SOCK_NONBLOCK)
    with a, b, ThreadPoolExecutor(1) as pool:
        assert shot(a, 'quick') == invalid
        pending = pool.submit(shot, a)
        deadline = time.monotonic() + 5
        while not any(Path(f'/proc/{p}/exe').resolve().name == 'hyprcapture-plasma' for p in children.read_text().split()):
            assert not pending.done() and time.monotonic() < deadline, 'Did not observe pending picker'
            time.sleep(.01)
        assert not pending.done()
        b.close()
        assert pending.result(timeout=5) == 'The capture session was cancelled.'
    effects.unloadEffect('showpaint')
    for action in ('disconnect', 'unexpected-command', 'lock'):
        a, b = socket.socketpair(type=socket.SOCK_SEQPACKET | socket.SOCK_NONBLOCK)
        with a, b:
            deadline = time.monotonic() + 8
            while (reply := shot(a)) == busy and time.monotonic() < deadline:
                time.sleep(.05)
            assert not reply, reply
            assert capture.Start() == busy and shot(a) == busy
            a.close()  # KWin is now the only holder of this endpoint.
            assert not select.select([b], [], [], .15)[0], 'A shot completed without a gesture'
            if action != 'disconnect':
                if action == 'lock':
                    locker.Lock()
                else:
                    b.send(b'{"kind":"shot-png"}')  # The public socket is output-only.
                assert select.select([b], [], [], 5)[0], f'{action} failed to revoke'
                try:
                    data, descriptors, flags, _ = b.recvmsg(4096, socket.CMSG_SPACE(8))
                except ConnectionResetError:
                    # Closing with unread unsolicited data can discard the cancellation notice.
                    assert action == 'unexpected-command'
                    continue
                assert not descriptors and not flags and json.loads(data) == {'kind': 'shot-cancelled'}
                if action == 'lock':
                    assert select.select([b], [], [], 5)[0] and b.recv(4096) == b'', 'Duplicate or unfinished completion'
        # Closing the caller side must have relinquished the first picker before the next one starts.
    (home / 'passed').touch()


def run(plugins):
    with tempfile.TemporaryDirectory(prefix='hc-shot-auth-') as name:
        home = Path(name)
        (home / 'run').mkdir(mode=0o700)
        config = home / 'bus.conf'
        config.write_text('<busconfig><type>session</type><listen>unix:tmpdir=/tmp</listen><auth>EXTERNAL</auth>'
                          '<policy context="default"><allow send_destination="*"/><allow receive_sender="*"/>'
                          '<allow own="*"/></policy></busconfig>')
        env = {'HOME': name, 'PATH': os.defpath, 'LANG': 'C.UTF-8', 'XDG_RUNTIME_DIR': str(home / 'run'),
               'XDG_SESSION_TYPE': 'wayland', 'XDG_CURRENT_DESKTOP': 'KDE', 'QT_PLUGIN_PATH': str(plugins),
               'DBUS_SYSTEM_BUS_ADDRESS': 'unix:path=' + str(home / 'no-system-bus'), 'LIBGL_ALWAYS_SOFTWARE': '1'}
        client = shlex.join([sys.executable, '-I', str(Path(__file__).resolve()), '--private'])
        result = subprocess.run(['dbus-run-session', '--config-file=' + str(config), '--', 'kwin_wayland', '--virtual', '--socket', 'hc-shot-auth',
                                 '--no-kactivities', '--no-global-shortcuts', '--exit-with-session', client],
                                env=env, cwd=home, capture_output=True, text=True, timeout=45, check=False)
        assert result.returncode == 0 and (home / 'passed').exists(), result.stderr


if __name__ == '__main__':
    if sys.argv[1:] == ['--private']:
        exercise(Path(os.environ['HOME']))
    else:
        run(Path(sys.argv[1]).resolve(strict=True))
