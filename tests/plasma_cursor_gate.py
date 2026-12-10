"""Measure the frozen cursor on two private virtual outputs with an asymmetric test theme."""

import os
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path


def cursor_theme(home):
    # One Xcursor image chunk, 12x10 ARGB, hotspot (3,7), transparent between the markers.
    header = [0x72756358, 16, 0x10000, 1, 0xfffd0002, 12, 28, 36, 0xfffd0002, 12, 1, 12, 10, 3, 7, 0]
    pixels = [0xffff0000 if x < 5 and y < 5 else 0xff00ff00 if x >= 7 and y >= 5 else 0
              for y in range(10) for x in range(12)]
    cursors = home / 'fixture/cursors'
    cursors.mkdir(parents=True)
    words = header + pixels
    (cursors / 'left_ptr').write_bytes(struct.pack(f'<{len(words)}I', *words))


if __name__ == '__main__':
    if not all(shutil.which(p, path=os.defpath) for p in ('qdbus6', 'kwin_wayland', 'dbus-run-session', 'timeout')):
        sys.exit(77)
    plugins = str(Path(sys.argv[1]).resolve(strict=True))
    with tempfile.TemporaryDirectory(prefix='hc-cursor-', dir='/tmp') as root:
        home = Path(root)
        (home / 'runtime').mkdir(mode=0o700)
        (home / 'config').mkdir()
        (home / 'config/kwinrc').write_text('[Plugins]\nscreentransformEnabled=false\n')
        cursor_theme(home)
        env = {
            'PATH': os.defpath, 'HOME': root, 'LANG': 'C.UTF-8', 'XDG_RUNTIME_DIR': root + '/runtime',
            'XDG_CONFIG_HOME': root + '/config', 'XDG_DATA_HOME': root + '/data', 'XDG_CACHE_HOME': root + '/cache',
            'DBUS_SYSTEM_BUS_ADDRESS': 'unix:path=' + root + '/no-system', 'XDG_CURRENT_DESKTOP': 'KDE',
            'XDG_SESSION_TYPE': 'wayland', 'QT_PLUGIN_PATH': plugins, 'QT_FORCE_STDERR_LOGGING': '1',
        }
        client = 'qdbus6 org.kde.KWin /Effects org.kde.kwin.Effects.loadEffect hyprcapture_cursor_probe'
        cmd = ['dbus-run-session', '--', 'timeout', '-k', '2s', '20s', 'kwin_wayland', '--virtual', '--socket', 'hc-cursor',
               '--width', '320', '--height', '240', '--output-count', '2', '--no-global-shortcuts', '--no-kactivities', '--exit-with-session', client]
        result = subprocess.run(cmd, env=env, cwd=root, text=True, capture_output=True, timeout=28, check=False)
        markers = [line for line in result.stderr.splitlines() if 'HC_CURSOR_GRID_OK:' in line]
        if result.returncode or result.stdout.strip() != 'true' or len(markers) != 1:
            sys.exit(result.stdout + result.stderr)
        print(markers[0])
