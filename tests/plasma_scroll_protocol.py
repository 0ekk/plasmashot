"""Exercise pull-based capture in the installed effect under a private virtual KWin."""
import array
import fcntl
import json
import os
import re
import select
import shlex
import shutil
import socket
import stat
import subprocess
import sys
import tempfile
import time
from pathlib import Path


def peer(control, guard):
    channel = socket.socket(fileno=control)
    channel.settimeout(8)

    def send(kind, fd=None, **fields):
        rights = [] if fd is None else [(socket.SOL_SOCKET, socket.SCM_RIGHTS, array.array('i', [fd]))]
        channel.sendmsg([json.dumps(dict(kind=kind, **fields)).encode()], rights)

    def receive(kind, image=False):
        raw, attachments, flags, _ = channel.recvmsg(8192, socket.CMSG_SPACE(8))
        assert not flags & (socket.MSG_CTRUNC | socket.MSG_TRUNC)
        message = json.loads(raw)
        assert message.get('kind') == kind, message
        fds = array.array('i')
        for level, name, data in attachments:
            assert (level, name) == (socket.SOL_SOCKET, socket.SCM_RIGHTS)
            fds.frombytes(data)
        try:
            assert len(fds) == int(image or kind == 'record-started'), (message, len(fds))
            if kind == 'record-started':
                return fds.pop()
            if image:
                seals = fcntl.F_SEAL_WRITE | fcntl.F_SEAL_SHRINK | fcntl.F_SEAL_GROW | fcntl.F_SEAL_SEAL
                assert fcntl.fcntl(fds[0], fcntl.F_GET_SEALS) & seals == seals
                assert os.fstat(fds[0]).st_size == message['width'] * message['height'] * (8 if message['linear'] else 4)
        finally:
            for fd in fds:
                os.close(fd)
        return message

    original = receive('frame', image=True)
    mode, scenario = (Path.home() / 'scenario').read_text().split()
    assert receive('ready').get('recording' if mode == 'record' else 'scrolling') is True
    assert 'timestampUs' not in original
    send('opened')
    source = {'output': original['name'], 'x': 16, 'y': 32, 'w': 192, 'h': 128, 'linear': False}
    if mode == 'record':
        recording(channel, guard, send, receive, source, scenario)
    else:
        scrolling(channel, guard, send, receive, source, scenario)
    print('HC_LIVE_PROTOCOL_PASS', file=sys.stderr, flush=True)


def scrolling(channel, guard, send, receive, source, scenario):
    send('scroll-pull')
    assert receive('scroll-error')['error']
    for invalid in ({'output': 'Unknown'}, {'x': -4}, {'w': -1}, {'window': 1}, {'linear': True}):
        send('scroll-start', **(source | invalid))
        assert receive('scroll-error')['error']
    for _ in range(2):
        send('scroll-start', **source)
        receive('scroll-started')
        assert not select.select([channel], [], [], 0.1)[0], 'Unexpected frame before the first pull'
        for _ in range(3):
            send('scroll-pull')
            frame = receive('frame', image=True)
            assert (frame['name'], frame['x'], frame['y'], frame['w'], frame['h']) == (source['output'], 16, 32, 192, 128)
            assert (frame['width'], frame['height'], frame['linear']) == (192, 128, False)
        send('scroll-stop')
        receive('scroll-stopped')
        send('scroll-pull')
        assert receive('scroll-error')['error']
    send('scroll-start', **source)
    receive('scroll-started')
    revoke(channel, guard, send, 'scroll-pull', scenario)


def recording_state():
    """Read the v1 status-bar JSON the effect serves at the documented runtime path."""
    path = Path(os.environ['XDG_RUNTIME_DIR']) / 'hyprcapture' / 'recording.sock'
    assert stat.S_IMODE(path.parent.lstat().st_mode) == 0o700 and stat.S_IMODE(path.lstat().st_mode) == 0o600
    with socket.socket(socket.AF_UNIX) as client:
        client.settimeout(3)
        client.connect(str(path))
        data = b''
        while chunk := client.recv(4096):
            data += chunk
    assert data.endswith(b'\n') and data.count(b'\n') == 1, data
    state = json.loads(data)
    assert state['version'] == 1 and state['active'] is (state['phase'] == 'recording'), state
    if state['phase'] == 'inactive':
        assert [state[k] for k in ('backend', 'output', 'startedAt', 'mode', 'format', 'elapsedMs')] == ['', '', '', '', '', 0], state
    else:
        assert state['backend'] == 'compositor' and re.fullmatch(r'\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ', state['startedAt']), state
    return state


def launch_again():
    """Run the launcher's Start call; during a recording it must return at once without opening a second session."""
    return subprocess.run(['qdbus6', 'org.kde.KWin', '/org/hyprcapture/Plasma', 'org.hyprcapture.Plasma1.Start'],
                          capture_output=True, text=True, check=True, timeout=6).stdout.strip()


def revoke(channel, guard, send, next_request, scenario):
    assert os.environ['WAYLAND_DISPLAY'] == 'hc-test'
    assert os.environ['XDG_RUNTIME_DIR'] == str(Path.home() / 'runtime')
    if scenario == 'topology':
        command = ['qdbus6', 'org.kde.KWin', '/Effects', 'org.kde.kwin.Effects.loadEffect', 'hyprcapture_commit_probe']
    else:
        command = ['qdbus6', 'org.freedesktop.ScreenSaver', '/ScreenSaver', 'org.freedesktop.ScreenSaver.Lock']
    subprocess.run(command, check=True, timeout=6)
    assert select.select([guard], [], [], 6)[0] and os.read(guard, 1) == b''
    try:
        send(next_request)
    except (BrokenPipeError, ConnectionResetError):
        pass
    try:
        assert channel.recv(8192) == b'', 'A revoked peer received another frame'
    except ConnectionResetError:
        pass  # Closing SOCK_SEQPACKET with an unread pull may reset the connection.
    assert recording_state()['phase'] == 'inactive'


def recording(channel, guard, send, receive, source, scenario):
    dest = Path.home() / 'movies'
    dest.mkdir(mode=0o700)
    name = 'export.gif'
    output = dest / name
    directory = os.open(dest, os.O_RDONLY | os.O_DIRECTORY)
    source.update(name=name, fps=8)

    def start(**overrides):
        send('record-start', directory, **(source | overrides))
        fd = receive('record-started')
        info = os.fstat(fd)
        assert stat.S_ISREG(info.st_mode) and stat.S_IMODE(info.st_mode) == 0o600
        assert info.st_uid == os.getuid() and info.st_size == 0 and info.st_nlink == 1
        assert os.lseek(fd, 0, os.SEEK_CUR) == 0 and fcntl.fcntl(fd, fcntl.F_GETFL) & os.O_ACCMODE == os.O_RDWR
        assert len(list(dest.glob('.hyprcapture-*'))) == 1 and not output.exists()
        return os.fdopen(fd, 'r+b', buffering=0)

    def pull():
        before = time.monotonic_ns() // 1000
        send('record-pull')
        frame = receive('frame', image=True)
        us = frame['timestampUs']
        assert type(us) is int and before <= us <= time.monotonic_ns() // 1000, frame
        assert [frame[k] for k in ('name', 'x', 'y', 'w', 'h')] == [source[k] for k in ('output', 'x', 'y', 'w', 'h')]
        assert (frame['width'], frame['height'], frame['linear']) == (source['w'], source['h'], False)
        return us

    def stop():
        before = time.monotonic_ns() // 1000
        send('record-stop')
        us = receive('record-stopped')['timestampUs']
        assert before <= us <= time.monotonic_ns() // 1000
        assert not output.exists()
        return us

    assert recording_state()['phase'] == 'inactive'
    if scenario != 'publish':
        with start() as file:
            assert recording_state()['phase'] == 'recording'
            pull()
            file.write(b'unfinished')
            if scenario in ('lock', 'disconnect'):
                stop()  # The open private file remains revocable while the encoder finishes.
            if scenario == 'disconnect':
                channel.close()
                assert select.select([guard], [], [], 6)[0] and os.read(guard, 1) == b''
            elif scenario == 'guard-disconnect':
                os.close(guard)  # Control stays open and sends no further requests.
            else:
                revoke(channel, guard, send, 'record-publish' if scenario == 'lock' else 'record-pull', scenario)
            deadline = time.monotonic() + 4
            while list(dest.iterdir()) and time.monotonic() < deadline:
                time.sleep(0.01)
            assert not list(dest.iterdir()) and os.fstat(file.fileno()).st_nlink == 0
        os.close(directory)
        return

    for kind in ('record-pull', 'record-stop', 'record-publish'):
        send(kind)
        assert receive('record-error')['error']
    for invalid in ({'output': 'Unknown'}, {'x': -1}, {'window': 1}, {'linear': True}, {'fps': 0}, {'fps': 61},
                    {'fps': 1.5}, {'name': '../outside.gif'}, {'name': 'export.exe'}):
        send('record-start', directory, **(source | invalid))
        assert receive('record-error')['error'] and not list(dest.iterdir())
    with (Path.home() / 'regular-file').open('wb') as other:
        send('record-start', other.fileno(), **source)
        assert receive('record-error')['error']
    dest.chmod(0o777)
    send('record-start', directory, **source)
    assert receive('record-error')['error'] and not list(dest.iterdir())
    dest.chmod(0o700)
    output.write_bytes(b'existing destination')
    send('record-start', directory, **source)
    assert receive('record-error')['error'] and list(dest.iterdir()) == [output] and output.read_bytes() == b'existing destination'
    output.unlink()

    with start(fps=1) as file:
        pull()
        send('record-pull')
        send('record-pull')
        assert receive('record-error')['error'] and os.fstat(file.fileno()).st_nlink == 0
    with start(fps=1):
        pull()
        send('record-pull')
        stop()  # Cancels the scheduled pull before its one-second interval has elapsed.
        assert not select.select([channel], [], [], 1.1)[0], 'Frame arrived after Stop'
        send('record-cancel')
        receive('record-cancelled')

    assert recording_state()['phase'] == 'inactive'  # Cancelled recordings clear the state.
    for situation in ('cancel', 'cancel-stopped', 'publish-before-stop', 'no-frames', 'empty', 'changed-file', 'unprotected-parent', 'late-collision', 'save'):
        with start() as file:
            assert not select.select([channel], [], [], 0.04)[0], 'Frame arrived before a pull'
            if situation != 'no-frames':
                first = pull()
                if situation == 'save':
                    second = pull()
                    assert second - first >= 1000000 // source['fps'] - 1
                    state = recording_state()
                    assert (state['phase'], state['output'], state['mode'], state['format']) == ('recording', str(output), 'region', 'gif'), state
                    assert state['elapsedMs'] >= (second - first) // 1000 and state['elapsed'] == state['elapsedMs'] / 1000, state
                    # A second launch asks the editor to stop and save instead of starting another session.
                    assert launch_again() == ''
                    receive('record-toggle')
            if situation in ('cancel', 'cancel-stopped'):
                file.write(b'unfinished')
                if situation == 'cancel-stopped':
                    stop()
                send('record-cancel')
                receive('record-cancelled')
                assert os.fstat(file.fileno()).st_nlink == 0 and not list(dest.iterdir())
                continue
            if situation != 'publish-before-stop':
                end = stop()
                if situation == 'save':
                    assert end >= second
                    frozen = recording_state()
                    assert (frozen['phase'], frozen['active'], frozen['output']) == ('finalizing', False, str(output)), frozen
                    time.sleep(0.05)
                    assert recording_state()['elapsedMs'] == frozen['elapsedMs']
                    assert launch_again() == 'A screenshot is already active.'  # Finalizing is not toggled again.
            if situation != 'empty':
                # A complete, one-pixel GIF serves as the trusted encoder's closed output.
                gif = bytes.fromhex('47494638396101000100800000000000ffffff2c00000000010001000002024401003b')
                file.write(gif)
        if situation == 'late-collision':
            output.write_bytes(b'created during capture')
        if situation == 'unprotected-parent':
            dest.chmod(0o777)
        if situation == 'changed-file':
            staged, = dest.glob('.hyprcapture-*/image')
            staged.unlink()
            staged.write_bytes(b'substitution')
            staged.chmod(0o600)
        send('record-publish')
        if situation in ('no-frames', 'publish-before-stop'):
            assert receive('record-error')['error'] and not list(dest.iterdir())
            continue
        result = receive('result')
        assert result['saved'] is (situation == 'save') and bool(result['error']) is (situation != 'save'), (situation, result)
        if situation == 'unprotected-parent':
            dest.chmod(0o700)
        if situation == 'late-collision':
            assert output.read_bytes() == b'created during capture'
            output.unlink()
        assert recording_state()['phase'] == 'inactive'
        if situation == 'save':
            assert list(dest.iterdir()) == [output] and output.read_bytes() == gif
        else:
            assert not list(dest.iterdir())
    os.close(directory)


def run(mode, revocation, plugins):
    prefix = os.environ.get('HC_PLASMA_TEST_PREFIX')
    needed = ('bwrap', 'dbus-run-session', 'kwin_wayland', 'qdbus6')
    if not prefix or not all(shutil.which(cmd, path=os.defpath) for cmd in needed):
        print('SKIP: private capture protocol requires staged KWin and bubblewrap')
        return 77
    script = str(Path(__file__).resolve(strict=True))
    editor = str((Path(prefix) / 'bin/hyprcapture-plasma').resolve(strict=True))
    with tempfile.TemporaryDirectory(prefix='kwin-capture-test-') as directory:
        home = Path(directory)
        (home / 'scenario').write_text(f'{mode} {revocation}')
        runtime = home / 'runtime'
        runtime.mkdir(mode=0o700)
        launcher = home / 'private-editor'
        launcher.write_text('#!/bin/sh\nexec ' + shlex.join([sys.executable, '-I', script]) + ' "$@"\n')
        launcher.chmod(0o700)
        env = {'PATH': os.defpath, 'HOME': directory, 'XDG_RUNTIME_DIR': str(runtime), 'XDG_CONFIG_HOME': str(home / 'config'),
                   'XDG_DATA_HOME': str(home / 'data'), 'XDG_CACHE_HOME': str(home / 'cache'), 'XDG_SESSION_TYPE': 'wayland',
                   'LANG': 'C.UTF-8', 'LIBGL_ALWAYS_SOFTWARE': '1', 'XDG_CURRENT_DESKTOP': 'KDE',
                   'QT_FORCE_STDERR_LOGGING': '1', 'QT_MESSAGE_PATTERN': '%{message}',
                   'QT_PLUGIN_PATH': plugins + ':' + str(Path(prefix) / 'lib/qt6/plugins'),
                   'HYPRCAPTURE_TEST_COMMIT': revocation, 'DBUS_SYSTEM_BUS_ADDRESS': 'unix:path=' + str(home / 'no-system-bus')}
        sandbox = ['bwrap', '--die-with-parent', '--bind', '/', '/', '--dev-bind', '/dev', '/dev', '--ro-bind', str(launcher), editor, '--']
        if subprocess.run(sandbox + ['true'], env=env, capture_output=True, check=False).returncode:
            print('SKIP: private read-only editor bind is unavailable')
            return 77
        # The driver keeps KWin running until the peer has observed revocation and closed.
        driver = shlex.join([sys.executable, '-I', script, '--start'])
        command = [*sandbox, 'dbus-run-session', '--', 'kwin_wayland', '--virtual', '--socket', 'hc-test',
                   '--width', '640', '--height', '480', '--no-global-shortcuts', '--no-kactivities', '--exit-with-session', driver]
        result = subprocess.run(command, env=env, cwd=home, capture_output=True, text=True, timeout=30, check=False)
        if (result.returncode or 'HC_LIVE_PROTOCOL_PASS' not in result.stderr or
                (revocation == 'topology' and 'HC_COMMIT_RESULT: topology' not in result.stderr)):
            raise RuntimeError(result.stdout + result.stderr)
        print(f'Passed private {mode} protocol, {revocation}')
    return 0


if __name__ == '__main__':
    if sys.argv[1:2] == ['--editor']:
        try:
            peer(*map(int, sys.argv[2:]))
        finally:
            (Path.home() / 'peer-done').touch()
    elif sys.argv[1:] == ['--start']:
        subprocess.run(['qdbus6', 'org.kde.KWin', '/org/hyprcapture/Plasma', 'org.hyprcapture.Plasma1.Start'], check=True, timeout=12)
        for _ in range(240):
            if (Path.home() / 'peer-done').exists():
                break
            time.sleep(0.05)
    else:
        plugins = str(Path(sys.argv[1]).resolve(strict=True))
        mode = sys.argv[2] if len(sys.argv) > 2 else 'scroll'
        scenarios = ('publish', 'lock', 'topology', 'disconnect', 'guard-disconnect') if mode == 'record' else ('lock', 'topology')
        for scenario in scenarios:
            result = run(mode, scenario, plugins)
            if result:
                sys.exit(result)
