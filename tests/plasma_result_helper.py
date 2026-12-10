"""Exercise the installed helper protocol with synthetic pixels and private sockets."""
import array
import base64
import fcntl
import json
import os
import socket
import subprocess
import sys
import tempfile
import time
from contextlib import contextmanager
from pathlib import Path


@contextmanager
def helper(binary, env, png, revoked=False, drag_fd=None, **options):
    def channel():
        return socket.socketpair(socket.AF_UNIX, socket.SOCK_SEQPACKET)
    control, child = channel()
    lease, peer = channel()
    with control, child, lease, peer:
        info = {'kind': 'result-info', 'output': 'Wide', 'path': '', 'thumbnail': True,
                'notify': False, 'canDelete': False, 'canRestore': True}
        data = json.dumps(info | options).encode()
        if drag_fd is None:
            control.send(data)
        else:
            control.sendmsg([data], [(socket.SOL_SOCKET, socket.SCM_RIGHTS, array.array('i', [drag_fd]))])
        if revoked:
            lease.close()
        fds = (child.fileno(), peer.fileno())
        command = [binary, '--result', str(png), *map(str, fds)]
        process = subprocess.Popen(command, env=env, pass_fds=fds + ((png,) if png >= 0 else ()))
        try:
            yield process, lease
        finally:
            if process.poll() is None:
                process.kill()
            process.wait(timeout=4)


def wait_for(check):
    until = time.monotonic() + 4
    while not check():
        assert time.monotonic() < until, 'Timed out waiting for private notification service'
        time.sleep(.01)


def run(binary, screens, root):
    # A valid single black pixel. No real desktop images or live services are used.
    png = base64.b64decode('iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mNk+A8AAQUBAScY42YAAAAASUVORK5CYII=')
    env = {'HOME': str(root), 'PATH': os.defpath, 'LANG': 'C.UTF-8', 'XDG_CONFIG_HOME': str(root),
           'XDG_RUNTIME_DIR': str(root), 'QT_QPA_PLATFORM': 'offscreen:configfile=' + screens,
           'DBUS_SESSION_BUS_ADDRESS': 'unix:path=' + str(root / 'no-bus'),
           'DBUS_SYSTEM_BUS_ADDRESS': 'unix:path=' + str(root / 'no-bus')}
    settings = root / 'hyprcapture-plasma.ini'
    with os.fdopen(os.memfd_create('result-pixel', os.MFD_ALLOW_SEALING), 'wb', buffering=0) as image:
        image.write(png)
        fcntl.fcntl(image, fcntl.F_ADD_SEALS, fcntl.F_SEAL_WRITE | fcntl.F_SEAL_GROW | fcntl.F_SEAL_SHRINK | fcntl.F_SEAL_SEAL)
        settings.write_text('[Capture]\nthumbnail_timeout_ms=0\n')
        with helper(binary, env, image.fileno()) as (result, guard):
            try:
                result.wait(timeout=.5)
            except subprocess.TimeoutExpired:
                pass
            else:
                raise AssertionError(f'Result helper exited {result.returncode} before dismissal')
            guard.close()
            assert result.wait(timeout=3) == 0
        with helper(binary, env, image.fileno(), dragMime='image/heic', drag_fd=image.fileno()) as (result, _):
            assert result.wait(timeout=3) == 1, 'A PNG cannot be offered as an HDR HEIC drag'
        with helper(binary, env, image.fileno(), dragMime='image/heic') as (result, _):
            assert result.wait(timeout=3) == 1, 'An unsaved HEIC drag needs its sealed image'
        with helper(binary, env, image.fileno(), dragPath=str(root / 'unknown')) as (result, _):
            assert result.wait(timeout=3) == 1, 'A drag path needs a negotiated format'
        with helper(binary, env, image.fileno(), dragMime='image/png') as (result, guard):
            try:
                result.wait(timeout=.3)
            except subprocess.TimeoutExpired:
                pass
            else:
                raise AssertionError('The card closed before its first drag')
            assert not list(root.glob('Screenshot-*')), 'Showing a draggable result must not create a transfer file'
            guard.close()
            assert result.wait(timeout=3) == 0
        settings.write_text('[Capture]\nthumbnail_timeout_ms=240\n')
        # The offscreen plugin puts a pointer on the window and pauses the timer.
        # The minimal plugin has no pointer and a single unnamed output.
        start = time.monotonic()
        with helper(binary, env | {'QT_QPA_PLATFORM': 'minimal'}, image.fileno(), output='') as (result, _):
            assert result.wait(timeout=4) == 0 and time.monotonic() - start >= .15
    print('PASS: sealed thumbnail dismisses on guard EOF and honors its configured timeout')
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    try:
        from notification_fixture import NotificationFixture
    except ImportError:
        print('SKIP subcase: private notification service requires PyGObject')
        return
    with NotificationFixture() as daemon:
        env['DBUS_SESSION_BUS_ADDRESS'] = daemon.address
        path = str(root / 'Photos' / '<capture>&.png')
        with helper(binary, env, -1, revoked=True, path=path, thumbnail=False, notify=True) as (result, _):
            assert result.wait(timeout=3) == 1 and not daemon.acknowledged
        with helper(binary, env, -1, path=path, thumbnail=False, notify=True) as (result, guard):
            wait_for(lambda: daemon.acknowledged)
            [(app, _, icon, title, body, actions, hints, timeout)] = daemon.acknowledged
            assert (app, icon, title, body) == ('HyprCapture', 'camera-photo', 'Screenshot saved', '&lt;capture&gt;&amp;.png')
            assert not actions and hints == {'desktop-entry': 'org.hyprcapture.Plasma', 'transient': True} and timeout > 0
            guard.close()
            assert result.wait(timeout=3) == 0
            wait_for(lambda: daemon.closed == [1])
        print('PASS: notification-only Save sent only the escaped basename and closed its notification on guard EOF')
        settings.write_text('[Capture]\nnotification_title_template=Export {mode}\nnotification_body_template={window_title} | {filename}\n')
        with helper(binary, env, -1, path=path, thumbnail=False, notify=True, mode='window', windowTitle='<window>& {path}') as (result, guard):
            wait_for(lambda: len(daemon.acknowledged) == 2)
            title, body = daemon.acknowledged[-1][3:5]
            assert (title, body) == ('Export window', '&lt;window&gt;&amp; {path} | &lt;capture&gt;&amp;.png')
            guard.close()
            assert result.wait(timeout=3) == 0
        settings.write_text('[Capture]\n')
        with helper(binary, env, -1, thumbnail=False, previewOnly=True, notify=True) as (result, guard):
            wait_for(lambda: len(daemon.acknowledged) == 3)
            assert daemon.acknowledged[-1][3:5] == ('Screenshot captured', '')
            guard.close()
            assert result.wait(timeout=3) == 0
        print('PASS: window metadata stays literal and a feedback-only Finish has its own notification')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as home:
        run(sys.argv[1], sys.argv[2], Path(home))
