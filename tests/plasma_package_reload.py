"""Test same-ABI package reloads or foreign-ABI rejection in a private KWin process."""
import os
from pathlib import Path, PurePosixPath
import shlex
import subprocess
import sys
import tarfile
import tempfile

PLUGIN = 'hyprcapture_plasma_effect'
ENTRY = Path('usr/lib/qt6/plugins/kwin/effects/plugins') / (PLUGIN + '.so')


def stage(package, root):
    # Read only this package's effect and reproduce its installed link layout.
    # Never extract arbitrary paths from the archive.
    with tarfile.open(package) as archive:
        entry = archive.getmember(str(ENTRY))
        dest = root / ENTRY
        dest.parent.mkdir(parents=True, exist_ok=True)
        target = dest
        if entry.issym():
            assert not PurePosixPath(entry.linkname).is_absolute()
            target = (dest.parent / entry.linkname).resolve()
            assert target.is_relative_to(root / 'usr/lib/hyprcapture-plasma') and target.name == dest.name
            entry = archive.getmember(str(target.relative_to(root)))
        assert entry.isfile() and 0 < entry.size < 64 * 1024 * 1024
        target.parent.mkdir(parents=True, exist_ok=True)
        # Do not overwrite a mapped ELF in place.
        tmp = target.with_suffix('.incoming')
        tmp.write_bytes(archive.extractfile(entry).read())
        tmp.replace(target)
        if target != dest:
            link = dest.with_suffix('.new')
            link.symlink_to(os.path.relpath(target, dest.parent))
            link.replace(dest)
        return target


def private_upgrade(home, new):
    assert os.environ['WAYLAND_DISPLAY'] == 'hc-reload' and Path(os.environ['XDG_RUNTIME_DIR']) == home / 'run'
    def dbus(*args):
        return subprocess.check_output(['qdbus6', *args], timeout=5, text=True).strip()
    def effect(op):
        return dbus('org.kde.KWin', '/Effects', 'org.kde.kwin.Effects.' + op, PLUGIN)
    def owner():
        return dbus('org.freedesktop.DBus', '/org/freedesktop/DBus', 'org.freedesktop.DBus.GetConnectionUnixProcessID', 'org.kde.KWin')
    def endpoint():
        xml = dbus('org.kde.KWin', '/org/hyprcapture/Plasma', 'org.freedesktop.DBus.Introspectable.Introspect')
        assert 'org.hyprcapture.Plasma1' in xml and 'name="Start"' in xml
    def loaded(path):
        lines = (home / 'kwin.log').read_text(errors='replace').splitlines()
        return any('"' + str(path) + '" loaded library' in line for line in lines)

    pid = owner()
    old = (home / ENTRY).resolve()
    if new is None:
        assert effect('loadEffect') == 'false' and effect('isEffectLoaded') == 'false'
        log = (home / 'kwin.log').read_text(errors='replace')
        assert any(PLUGIN in line and 'built for a different version of KWin' in line for line in log.splitlines()), log
        assert not loaded(old) and owner() == pid
        objects = dbus('org.kde.KWin')
        assert '/org/hyprcapture/Plasma' not in objects.splitlines()
        (home / 'passed').touch()
        return
    assert effect('loadEffect') == 'true' and loaded(old)
    endpoint()
    current = stage(new, home)
    assert current != old and not loaded(current)
    effect('unloadEffect')
    assert effect('isEffectLoaded') == 'false'
    assert effect('loadEffect') == 'true' and owner() == pid
    assert loaded(current), 'KWin did not initialize the new ELF'
    endpoint()
    (home / 'passed').touch()


def run(old, new=None):
    with tempfile.TemporaryDirectory(prefix='hc-package-reload-') as directory:
        home = Path(directory)
        stage(old, home)
        (home / 'config').mkdir(); (home / 'run').mkdir(mode=0o700)
        # Load the test copy explicitly instead of racing the startup effect scan.
        (home / 'config/kwinrc').write_text('[Plugins]\n' + PLUGIN + 'Enabled=false\n')
        env = {'HOME': directory, 'PATH': os.defpath, 'LANG': 'C.UTF-8', 'XDG_SESSION_TYPE': 'wayland',
               'XDG_CURRENT_DESKTOP': 'KDE', 'XDG_RUNTIME_DIR': str(home / 'run'), 'XDG_CONFIG_HOME': str(home / 'config'),
               'XDG_CACHE_HOME': str(home / 'cache'), 'XDG_DATA_HOME': str(home / 'data'), 'LIBGL_ALWAYS_SOFTWARE': '1',
               'DBUS_SYSTEM_BUS_ADDRESS': 'unix:path=' + str(home / 'no-system-bus'), 'QT_ACCESSIBILITY': '0',
               'QT_PLUGIN_PATH': str(home / 'usr/lib/qt6/plugins'), 'QT_FORCE_STDERR_LOGGING': '1',
               'QT_LOGGING_RULES': 'qt.core.library.debug=true', 'QT_MESSAGE_PATTERN': '%{message}'}
        client = shlex.join([sys.executable, '-I', str(Path(__file__).resolve()), '--private', str(new) if new else '--reject-mismatch'])
        cmd = ['dbus-run-session', '--', 'kwin_wayland', '--virtual', '--socket', 'hc-reload', '--no-kactivities',
               '--no-global-shortcuts', '--exit-with-session', client]
        with (home / 'kwin.log').open('w') as log:
            proc = subprocess.run(cmd, env=env, cwd=home, timeout=30, stdout=log, stderr=subprocess.STDOUT)
        if proc.returncode or not (home / 'passed').exists():
            lines = (home / 'kwin.log').read_text(errors='replace').splitlines()
            sys.exit('\n'.join([s for s in lines if PLUGIN in s] + lines[-18:]))
        print('PASS: same-ABI reload registered the new Start endpoint.' if new else
              'PASS: KWin rejected the foreign effect IID without loading the module or registering Start.')


if __name__ == '__main__':
    if len(sys.argv) != 3:
        sys.exit('Usage: plasma_package_reload.py PREVIOUS|--reject-mismatch PACKAGE')
    if sys.argv[1] == '--private':
        private_upgrade(Path(os.environ['HOME']), None if sys.argv[2] == '--reject-mismatch' else Path(sys.argv[2]))
    elif sys.argv[1] == '--reject-mismatch':
        run(Path(sys.argv[2]).resolve(strict=True))
    else:
        run(*(Path(p).resolve(strict=True) for p in sys.argv[1:]))
