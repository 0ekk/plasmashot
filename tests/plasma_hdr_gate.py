"""Known-content HDR round trip on a matching KWin installation, isolated from login sessions."""

import contextlib
import hashlib
import os
import shutil
import signal
import subprocess
import sys
import tempfile
import time
from pathlib import Path


@contextlib.contextmanager
def child(argv, log, env):
    with log.open("wb") as output:
        p = subprocess.Popen(
            argv,
            env=env,
            stdout=output,
            stderr=subprocess.STDOUT,
            start_new_session=True,
        )
        try:
            yield p
        finally:
            if p.poll() is None:
                os.killpg(p.pid, signal.SIGTERM)
                try:
                    p.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    os.killpg(p.pid, signal.SIGKILL)
                    p.wait(timeout=3)


def wait(test, processes, stage, seconds=20):
    start = time.monotonic()
    while not test():
        if any(p.poll() is not None for p in processes):
            raise RuntimeError(f"process exited before {stage}")
        if time.monotonic() - start > seconds:
            raise RuntimeError(f"timeout: {stage}")
        time.sleep(0.05)


def run_session(fixture, plugins, client):
    home = Path(os.environ["HOME"])
    runtime = Path(os.environ["XDG_RUNTIME_DIR"])
    compositor_log = home / "kwin.log"
    client_log = home / "patches.log"
    markers_log = home / "markers.log"
    compositor = dict(os.environ)
    if plugins != "--editor-preview":
        compositor["QT_PLUGIN_PATH"] = plugins
    wayland = dict(
        os.environ,
        WAYLAND_DISPLAY="hc-test",
        QT_QPA_PLATFORM="wayland",
        QT_WAYLAND_DISABLE_WINDOWDECORATION="1",
    )
    try:
        with contextlib.ExitStack() as stack:
            kwin = stack.enter_context(child([fixture], compositor_log, compositor))
            wait(
                lambda: (runtime / "hc-test").is_socket(),
                [kwin],
                "private Wayland socket",
            )
            if plugins == "--editor-preview":
                subprocess.run(
                    [client, "nativePreviewLifecycle"],
                    env=dict(wayland, QT_WAYLAND_SHELL_INTEGRATION="layer-shell"),
                    timeout=30,
                    check=True,
                )
                return
            source = stack.enter_context(
                child(
                    [client, "--live-reference-patches"],
                    client_log,
                    dict(wayland, QT_WAYLAND_SHELL_INTEGRATION="layer-shell"),
                )
            )
            wait(
                lambda: (runtime / "hc-hdr-display-ok").is_file(),
                [source, kwin],
                "600-nit display framebuffer",
            )
            if "HDR_READY=1" not in client_log.read_text(errors="replace").splitlines():
                raise RuntimeError("display marker without a submitted HDR surface")
            markers = stack.enter_context(
                child(
                    [client, "--live-exclusion-markers"],
                    markers_log,
                    dict(wayland, QT_WAYLAND_SHELL_INTEGRATION="xdg-shell"),
                )
            )
            load = subprocess.run(
                [
                    "qdbus6",
                    "org.kde.KWin",
                    "/Effects",
                    "org.kde.kwin.Effects.loadEffect",
                    "hyprcapture_hdr_probe",
                ],
                capture_output=True,
                text=True,
                timeout=8,
                check=False,
            )
            if load.returncode or load.stdout.strip() != "true":
                raise RuntimeError(
                    "could not load isolated positive probe: "
                    + load.stdout
                    + load.stderr
                )

            def done():
                lines = compositor_log.read_text(errors="replace").splitlines()
                if any(line.startswith("HC_HDR_ROUNDTRIP_FAIL:") for line in lines):
                    raise RuntimeError("the capture probe reported failure")
                return "HC_HDR_ROUNDTRIP_OK" in lines

            wait(
                done,
                [kwin, source, markers],
                "filtered HDR acquisition, edit and decode",
                seconds=23,
            )
            lines = compositor_log.read_text(errors="replace").splitlines()
            if (
                "HC_HDR_BOTH_MARKERS_VISIBLE" not in lines
                or "HC_HDR_DISPLAY_OK" not in lines
            ):
                raise RuntimeError("missing display or positive exclusion control")
            accepted = [
                l.partition("=")[2] for l in lines if l.startswith("HC_HDR_PNG_SHA256=")
            ]
            query = lambda args: (
                subprocess.run(
                    ["wl-paste", *args],
                    env=wayland,
                    timeout=5,
                    capture_output=True,
                    check=True,
                ).stdout
            )
            if query(["--list-types"]).splitlines() != [b"image/png"]:
                raise RuntimeError("seat did not offer only image/png")
            if [
                hashlib.sha256(
                    query(["--no-newline", "--type", "image/png"])
                ).hexdigest()
            ] != accepted:
                raise RuntimeError(
                    "clipboard pixels differ from the verified annotated PNG"
                )
            print("HC_HDR_CLIPBOARD_VERIFIED")
            print(
                "Display measurement:",
                (runtime / "hc-hdr-display-ok").read_text().strip(),
            )
            for line in lines:
                if line.startswith(("HC_HDR_", "HDR decoded reference patches:")):
                    print(line)
    except (OSError, RuntimeError, subprocess.SubprocessError) as e:
        for log in (compositor_log, client_log, markers_log):
            if log.is_file():
                print(
                    f"{log.name}:\n" + log.read_text(errors="replace")[-12000:],
                    file=sys.stderr,
                )
        sys.exit(str(e))


def main():
    if len(sys.argv) == 5 and sys.argv[1] == "--private":
        run_session(*sys.argv[2:])
        return
    if len(sys.argv) != 3:
        sys.exit("Usage: plasma_hdr_gate.py TEST_PLUGIN_ROOT HDR_TEST_CLIENT | --editor-preview EDITOR_TEST")
    fixture = os.environ.get("HC_KWIN_HDR_FIXTURE")
    if not fixture:
        print(
            "SKIP: HC_KWIN_HDR_FIXTURE must point to the isolated 600-nit KWin test compositor"
        )
        sys.exit(77)
    # An explicit but broken fixture is a test failure. Never substitute a host
    # compositor or treat a submitted HDR surface on an SDR output as a pass.
    fixture = str(Path(fixture).resolve(strict=True))
    plugins, client = sys.argv[1:]
    if plugins != "--editor-preview":
        plugins = str(Path(plugins).resolve(strict=True))
    client = str(Path(client).resolve(strict=True))
    for binary in ("dbus-run-session", "qdbus6", "wl-paste"):
        if not shutil.which(binary, path=os.defpath):
            sys.exit("Missing fixture dependency: " + binary)
    with tempfile.TemporaryDirectory(prefix="hc-hdr-roundtrip-") as root:
        os.chmod(root, 0o700)
        runtime = Path(root) / "runtime"
        runtime.mkdir(mode=0o700)
        # Sample steady source pixels, never a partially faded-in test window.
        config = Path(root) / "config"
        config.mkdir(mode=0o700)
        (config / "kdeglobals").write_text("[KDE]\nAnimationDurationFactor=0\n")
        # The probe loads stock translucency once mapped and animates a marker,
        # not the reference image. Keep the marker patterns recognizable.
        (config / "kwinrc").write_text("[Plugins]\ntranslucencyEnabled=false\n[Effect-translucency]\nInactive=99\n")
        env = {
            "PATH": os.defpath,
            "LANG": "C.UTF-8",
            "HOME": root,
            "XDG_RUNTIME_DIR": str(runtime),
            "XDG_CONFIG_HOME": root + "/config",
            "XDG_DATA_HOME": root + "/data",
            "XDG_CACHE_HOME": root + "/cache",
            "XDG_SESSION_TYPE": "wayland",
            "XDG_CURRENT_DESKTOP": "KDE",
            "LIBGL_ALWAYS_SOFTWARE": "1",
            "KWIN_EFFECTS_FORCE_ANIMATIONS": "1",
            "DBUS_SYSTEM_BUS_ADDRESS": "unix:path=" + root + "/no-system-bus",
            "QT_ACCESSIBILITY": "0",
            "QT_QPA_PLATFORMTHEME": "generic",
            "QT_NO_XDG_DESKTOP_PORTAL": "1",
            "QT_FORCE_STDERR_LOGGING": "1",
            "QT_MESSAGE_PATTERN": "%{message}",
            "TMPDIR": root,
        }
        command = [
            "dbus-run-session",
            "--",
            sys.executable,
            "-I",
            str(Path(__file__).resolve()),
            "--private",
            fixture,
            plugins,
            client,
        ]
        sys.exit(subprocess.run(command, cwd=root, env=env, timeout=75, check=False).returncode)


if __name__ == "__main__":
    main()
