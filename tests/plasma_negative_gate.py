"""Load the negative-only effect in a new virtual KWin, never the login session."""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile


def run(plugins, locker_flags, expected, commit_case=None):
    with tempfile.TemporaryDirectory(prefix="kwin-capture-test-") as directory:
        home = Path(directory)
        runtime = home / "runtime"
        runtime.mkdir(mode=0o700)
        # Do not inherit session bus, display, desktop activation tokens, user
        # plugins/configuration, or a connection to the host's seat manager.
        env = {"PATH": os.defpath + ":/usr/bin", "HOME": directory, "LANG": "C.UTF-8",
               "XDG_RUNTIME_DIR": str(runtime), "XDG_CONFIG_HOME": str(home / "config"),
               "XDG_DATA_HOME": str(home / "data"), "XDG_CACHE_HOME": str(home / "cache"),
               "XDG_SESSION_TYPE": "wayland", "XDG_CURRENT_DESKTOP": "KDE",
               "QT_PLUGIN_PATH": str(plugins), "QT_ACCESSIBILITY": "0", "QT_FORCE_STDERR_LOGGING": "1",
               "QT_MESSAGE_PATTERN": "%{message}",
               "DBUS_SYSTEM_BUS_ADDRESS": "unix:path=" + str(home / "no-system-bus")}
        env["TMPDIR"] = directory
        module = "hyprcapture_commit_probe" if commit_case else "hyprcapture_negative_probe"
        client = shlex.join(["qdbus6", "org.kde.KWin", "/Effects", "org.kde.kwin.Effects.loadEffect", module])
        if commit_case:
            env["HYPRCAPTURE_TEST_COMMIT"] = commit_case
            if commit_case != "topology":
                # Both commands target the private KWin. The topology fixture
                # exercises output add/remove while the session stays unlocked.
                lock = "qdbus6 org.freedesktop.ScreenSaver /ScreenSaver org.freedesktop.ScreenSaver.Lock"
                client = shlex.join(["/bin/sh", "-ec", client + " && " + lock])
        cmd = ["dbus-run-session", "--", "timeout", "-k", "2s", "20s", "kwin_wayland", "--virtual",
               "--socket", "hc-test", "--width", "640", "--height", "480", "--no-global-shortcuts",
               "--no-kactivities", *locker_flags,
               "--exit-with-session", client]
        result = subprocess.run(cmd, cwd=home, env=env, capture_output=True, text=True, timeout=30)
        marker = "HC_COMMIT_RESULT: " + commit_case if commit_case else "HC_NEGATIVE_RESULT: " + expected
        if result.returncode or result.stdout.strip() != "true" or marker not in result.stderr.splitlines():
            raise SystemExit(f"Virtual KWin did not confirm {expected!r}: status={result.returncode}\n"
                             f"{result.stdout}\n{result.stderr}")
        print("PASS:", expected)


if __name__ == "__main__":
    for program in ("dbus-run-session", "kwin_wayland", "qdbus6", "timeout"):
        if not shutil.which(program, path=os.defpath):
            print(f"SKIP: isolated KWin test needs {program}")
            sys.exit(77)
    root = Path(sys.argv[1]).resolve(strict=True)
    if sys.argv[2:] == ["--topology"]:
        run(root, [], "topology", "topology")
        sys.exit(0)
    if sys.argv[2:] == ["--commits"]:
        for case in ("lock-first", "lock-before-new", "save-first", "copy-first"):
            run(root, [], case, case)
        sys.exit(0)
    run(root, ["--no-lockscreen"], "KWin screen locker is unavailable")
    run(root, ["--lockscreen"], "Capture cancelled by the screen lock")
    run(root, [], "Selected output is not in HDR mode")
