"""Measure stock blur and translucency on two clients in a private SDR compositor."""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile
import time


EXPECTED = {
    'blur': ('HC_BLUR_VISIBLE panel=', 'HC_BLUR_EXCLUDED panel='),
    'window': ('HC_BLUR_WINDOW_CROP_OK ', 'HC_BLUR_ROTATED_SCROLL_OK '),
    'opacity': ('HC_BLUR_FOCUSED panel=', 'HC_BLUR_VISIBLE panel=', 'HC_BLUR_EXCLUDED panel='),
    'brightness': ('HC_BLUR_FOCUSED panel=', 'HC_BLUR_BRIGHTNESS_REJECTED '),
}


def private_client(binary):
    # KWin sets WAYLAND_DISPLAY for --exit-with-session clients. The parent
    # created both the runtime socket and the session bus for this invocation.
    home = Path(os.environ['HOME'])
    assert os.environ['WAYLAND_DISPLAY'] == 'hc-test' and Path(os.environ['XDG_RUNTIME_DIR']) == home / 'runtime'
    assert os.environ['DBUS_SYSTEM_BUS_ADDRESS'] == 'unix:path=' + str(home / 'no-system-bus')
    mode = os.environ['HC_BLUR_CASE']
    bus = ['qdbus6', 'org.kde.KWin', '/Effects', 'org.kde.kwin.Effects.loadEffect']
    subprocess.run([*bus, 'blur'], check=True, timeout=5)
    clients = []
    try:
        for role in ('--marker', '--window-stack' if mode == 'window' else '--panel'):
            env = dict(os.environ, QT_QPA_PLATFORM='wayland')
            if role != '--panel': env['QT_WAYLAND_SHELL_INTEGRATION'] = 'xdg-shell'
            clients.append(subprocess.Popen([binary, role], env=env))
        result = subprocess.run([*bus, 'hyprcapture_blur_probe'], check=True, capture_output=True, text=True, timeout=5)
        if result.stdout.strip() != 'true': raise RuntimeError('Private blur probe did not load')
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline and all(p.poll() is None for p in clients):
            log = (home / 'kwin.log').read_text(errors='replace')
            if 'HC_BLUR_WINDOW_CROP_FAIL' in log: raise RuntimeError('Blur beneath the selected window differs from the full display')
            if EXPECTED[mode][-1] in log: return
            time.sleep(.05)
        raise RuntimeError(f'The private probe did not complete the {mode} measurements')
    finally:
        for process in clients:
            process.terminate()
            try: process.wait(timeout=2)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()


if __name__ == '__main__':
    if sys.argv[1:] and sys.argv[1] == '--private':
        private_client(sys.argv[2])
        sys.exit(0)
    plugins, binary = (str(Path(p).resolve(strict=True)) for p in sys.argv[1:3])
    mode = sys.argv[3] if len(sys.argv) > 3 else 'blur'
    expected = EXPECTED[mode]
    if not all(shutil.which(p, path=os.defpath) for p in ('qdbus6', 'kwin_wayland', 'dbus-run-session', 'timeout')):
        print('SKIP: isolated blur test dependencies unavailable')
        sys.exit(77)
    with tempfile.TemporaryDirectory(prefix='kwin-private-panel-') as root:
        home = Path(root)
        (home / 'runtime').mkdir(mode=0o700)
        if mode in ('opacity', 'brightness'):
            (home / 'config').mkdir()
            (home / 'config/kwinrc').write_text('[Plugins]\ntranslucencyEnabled=false\n[Effect-translucency]\nInactive=50\n')
        if mode == 'brightness':
            # KWin 6.8.3 resolves the effect's main.js through GenericDataLocation.
            # This private variant changes only the attribute of the stock animation.
            script = Path('kwin/effects/translucency/contents/code/main.js')
            stock = (Path('/usr/share') / script).read_text()
            if 'Effect.Opacity' not in stock:
                sys.exit('Expected the stock translucency script to animate opacity')
            override = home / 'data' / script
            override.parent.mkdir(parents=True)
            override.write_text(stock.replace('Effect.Opacity', 'Effect.Brightness'))
        env = dict(PATH=os.defpath, HOME=root, TMPDIR=root, LANG='C.UTF-8', XDG_RUNTIME_DIR=root + '/runtime',
                   XDG_CONFIG_HOME=root + '/config', XDG_DATA_HOME=root + '/data', XDG_DATA_DIRS='/usr/share', XDG_CACHE_HOME=root + '/cache',
                   XDG_SESSION_TYPE='wayland', XDG_CURRENT_DESKTOP='KDE', QT_PLUGIN_PATH=plugins,
                   QT_ACCESSIBILITY='0', QT_FORCE_STDERR_LOGGING='1', QT_MESSAGE_PATTERN='%{message}',
                   QT_NO_XDG_DESKTOP_PORTAL='1',
                   DBUS_SYSTEM_BUS_ADDRESS='unix:path=' + root + '/no-system-bus', HC_BLUR_TEST='1', HC_BLUR_CASE=mode)
        if mode in ('opacity', 'brightness'):
            # KWin otherwise disables scripted effects on software renderers.
            env['KWIN_EFFECTS_FORCE_ANIMATIONS'] = '1'
        client = shlex.join([sys.executable, '-I', str(Path(__file__).resolve()), '--private', binary])
        cmd = ['dbus-run-session', '--', 'timeout', '-k', '2s', '22s', 'kwin_wayland', '--virtual', '--socket', 'hc-test',
               '--width', '640', '--height', '480', '--no-global-shortcuts', '--no-kactivities', '--exit-with-session', client]
        with (home / 'kwin.log').open('wb') as log:
            result = subprocess.run(cmd, cwd=root, env=env, stdout=log, stderr=subprocess.STDOUT, timeout=28)
        lines = (home / 'kwin.log').read_text(errors='replace').splitlines()
        markers = [line for line in lines if line.startswith(expected)]
        if result.returncode or len(markers) != len(expected) or not all(line.startswith(prefix) for line, prefix in zip(markers, expected)):
            sys.exit('\n'.join(lines[-70:]))
        print('\n'.join(markers))
