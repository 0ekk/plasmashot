"""Exercise the installed desktop entry with real input, editor, clipboard and file."""

import contextlib
import os
import re
import runpy
import shutil
import signal
import subprocess
import sys
import tempfile
import time
from pathlib import Path


def until(check, phase, timeout=12):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        value = check()
        if value:
            return value
        time.sleep(0.075)
    raise RuntimeError("Timed out: " + phase)


@contextlib.contextmanager
def program(argv, env, log):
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
                    p.wait(timeout=2)
                except subprocess.TimeoutExpired:
                    os.killpg(p.pid, signal.SIGKILL)
                    p.wait(timeout=3)


class PanelInput:
    """Send physical pointer input and read committed state on the isolated output."""

    def __init__(self, log, pid):
        self.log = log
        self.pid = pid
        self.request = Path(os.environ["XDG_RUNTIME_DIR"]) / "ps-test-input"
        self.sequence = 0

    def send(self, op, x=0, y=0):
        self.sequence += 1
        pending = self.request.with_suffix(".tmp")
        pending.write_text(f"{self.sequence} {op} {x} {y}\n")
        pending.rename(self.request)
        reply = re.compile(
            rf"^PS_APP_INPUT={self.pid} {self.sequence} (-?\d+) (-?\d+) (\d+) (\d+) (\S+)$",
            re.MULTILINE,
        )
        match = until(lambda: reply.search(self.log.read_text()), f"KWin {op} reply", 3)
        return tuple(map(int, match.groups()[:4])), match[5]

    def sample(self, expected, rows=0):
        deadline = time.monotonic() + 3
        while True:
            frame, digest = self.send("sample", y=rows)
            if frame == expected:
                return digest
            if time.monotonic() >= deadline:
                raise RuntimeError(f"KWin preview frame {frame}, expected {expected}")


def session(
    prefix,
    plugins,
    source,
    fixture=None,
    inspector=None,
    *,
    geometry=False,
    scrolling=False,
    pins=False,
    feedback=False,
    preferences=False,
    language=None,
    windows=False,
    cli=None,
    fifo=False,
    recording=False,
    ocr=False,
    limit_client=None,
    hdr_export=None,
):
    import dbus
    import gi

    gi.require_version("Atspi", "2.0")
    gi.require_version("GdkPixbuf", "2.0")
    from gi.repository import Atspi, GdkPixbuf

    home = Path(os.environ["HOME"])
    config = home / "config"
    config.mkdir(mode=0o700)
    (config / "kdeglobals").write_text("[KDE]\nAnimationDurationFactor=0\n")
    # This models a user-assigned shortcut, not a product default. Only a
    # newly-created HOME and registry are used by this KWin instance.
    (config / "kglobalshortcutsrc").write_text(
        "[services][org.plasmashot.Plasma.desktop]\n_launch=Meta+Shift+F8\n"
    )
    (config / "xdg-desktop-portal").mkdir()
    (config / "xdg-desktop-portal/portals.conf").write_text(
        "[preferred]\ndefault=none\n"
    )
    (config / "user-dirs.dirs").write_text('XDG_PICTURES_DIR="$HOME/Pictures"\n')
    pics = home / "Pictures"
    pics.mkdir()
    shots = pics / "Screenshots"
    prefix = Path(prefix)
    desktop = prefix / "share/applications/org.plasmashot.Plasma.desktop"
    editor = (prefix / "bin/plasmashot").resolve(strict=True)
    filelog = home / "kwin.log"
    socket = "ps-geometry-test" if geometry else "ps-app-test"
    app = dict(
        os.environ,
        WAYLAND_DISPLAY="ps-test" if fixture else socket,
        QT_QPA_PLATFORM="wayland",
        PATH=str(prefix / "bin") + ":" + os.defpath,
        XDG_DATA_DIRS=str(prefix / "share") + ":/usr/share",
    )
    if ocr:
        try:
            languages = subprocess.check_output(
                ["tesseract", "--list-langs"], text=True, timeout=5,
                env=dict(app, PATH=app["PATH"] + ":/run/current-system/sw/bin:/nix/var/nix/profiles/default/bin"),
            ).splitlines()
        except FileNotFoundError:
            print("SKIP: installed OCR gate requires Tesseract")
            sys.exit(77)
        if not {"eng", "chi_sim"}.intersection(languages):
            print("SKIP: installed OCR gate requires Tesseract's eng or chi_sim language data")
            sys.exit(77)
    kwenv = dict(
        os.environ,
        PS_INSTALLED_APP=str(editor),
        PATH=app["PATH"],
        XDG_DATA_DIRS=app["XDG_DATA_DIRS"],
        QT_PLUGIN_PATH=f"{plugins}:{prefix}/lib/qt6/plugins",
    )
    native_preview_test = fixture is not None and not limit_client and not hdr_export
    if native_preview_test:
        kwenv["PS_NATIVE_PREVIEW_TEST"] = "1"
    if windows or cli or recording:
        kwenv["PS_WINDOW_PATTERN"] = source
        # Keep blur, without framebuffer-anchored grain. Window comparisons also need
        # stable geometry on the first frame after each synthetic window opens or closes.
        animation = "scaleEnabled=false\n" if windows or cli else ""
        (config / "kwinrc").write_text(f"[Plugins]\n{animation}blurEnabled=true\n[Effect-blur]\nNoiseStrength=0\n")
    if feedback or hdr_export or cli == "actions" or (preferences and not geometry):
        kwenv["PS_RESULT_TEST"] = "1"
    if pins:
        kwenv["PS_PIN_TEST"] = "1"
    if scrolling:
        kwenv["PS_SCROLL_TEST"] = "1"
    if geometry:
        # The editor inherits KWin's startup environment. The reference client uses the native output grid.
        if fifo:
            kwenv["PS_FIFO_TEST"] = "1"
        else:
            kwenv["QT_SCALE_FACTOR"] = "2"
        kwenv["PS_GEOMETRY_PATTERN"] = source
    bus = dbus.SessionBus()
    prop = dbus.Interface(
        bus.get_object("org.a11y.Bus", "/org/a11y/bus"),
        "org.freedesktop.DBus.Properties",
    )
    prop.Set("org.a11y.Status", "IsEnabled", dbus.Boolean(True))
    atbus = os.environ["AT_SPI_BUS_ADDRESS"] = str(
        bus.get_object("org.a11y.Bus", "/org/a11y/bus").GetAddress(
            dbus_interface="org.a11y.Bus"
        )
    )
    kwenv["AT_SPI_BUS_ADDRESS"] = atbus
    app["AT_SPI_BUS_ADDRESS"] = atbus

    observed_editors = set()
    visible_labels = set()

    def button(name, label=None, entry=False, picker=None, result=False, object_name=None):
        root = Atspi.get_desktop(0)
        for i in range(root.get_child_count()):
            try:
                application = root.get_child_at_index(i)
                application.set_cache_mask(Atspi.Cache.NONE)
                pid = application.get_process_id()
                if Path(f"/proc/{pid}/exe").resolve() != editor:
                    continue
                mode = Path(f"/proc/{pid}/cmdline").read_bytes().split(b'\0')[1:2]
                if mode == [b'--pin'] or (mode == [b'--result']) != result:
                    continue
                queue = [application]
                buttons = {}
                texts = []
                for node in queue:
                    if len(queue) > 600:
                        break
                    text = node.get_name()
                    state = node.get_state_set()
                    if text and state.contains(Atspi.StateType.SHOWING):
                        texts.append(text)
                        visible_labels.add(text)
                        if object_name and node.get_accessible_id().split(".")[-1] == object_name:
                            return node
                        if name is None and label and label in text:
                            return node
                    if (
                        entry
                        and state.contains(Atspi.StateType.SHOWING)
                        and state.contains(Atspi.StateType.EDITABLE)
                    ):
                        iface = node.get_text_iface()
                        if (
                            iface
                            and node.get_editable_text_iface()
                            and Atspi.Text.get_text(iface, 0, -1).endswith((".png", ".heic"))
                        ):
                            return node
                    if (
                        not entry
                        and text == name
                        and (picker is None or picker in node.get_accessible_id().split("."))
                        and state.contains(Atspi.StateType.SHOWING)
                        and node.get_action_iface() is not None
                    ):
                        buttons[text] = node
                    queue.extend(
                        node.get_child_at_index(j)
                        for j in range(node.get_child_count())
                    )
                if name in buttons and (
                    label is None or any(label in text for text in texts)
                ):
                    if not result:
                        observed_editors.add(pid)
                    return buttons[name]
            except (RuntimeError, OSError, AttributeError):
                continue
        return None

    def panel_button(name):
        pid = until(lambda: button(name), f"accessible {name}").get_process_id()
        until(
            lambda: f"PS_APP_PANEL={pid} " in filelog.read_text(),
            f"KWin to map the compact editor and sample its reference patches for {name} in process {pid}",
        )
        log = filelog.read_text()
        expected = (
            f"PS_APP_ALPHA={pid} outside=0 inside=255 opaqueGutter=0 outline=255 "
        )
        if native_preview_test:
            expected = f"PS_APP_NATIVE={pid} editor "
        if expected not in log:
            raise RuntimeError(
                "Expected a single opaque outline with transparent margins"
            )
        if log.count(f"PS_APP_DRAG={pid} ") != 1:
            raise RuntimeError("Expected one full-output picker drag for this editor")
        hit = until(lambda: button(name), f"accessible {name} after resize")
        parent_id = hit.get_parent().get_accessible_id()
        parent = ".annotationMorePanel" if name in ("Save As", "Finish") else ".annotationToolbar"
        if not parent_id.endswith(parent):
            raise RuntimeError(f"{name} belongs to {parent_id}, expected {parent}")
        return hit

    def click(name, label=None, *, panel=False):
        hit = (
            panel_button(name)
            if panel
            else until(lambda: button(name, label), f"accessible {name} {label or ''}")
        )
        if not hit.get_action_iface().do_action(0):
            raise RuntimeError("Action was not accepted: " + name)

    def choose_path(path):
        click("More", panel=True)
        click("Save As", panel=True)
        field = until(lambda: button("", entry=True), "chooser filename field")
        if not field.get_editable_text_iface().set_text_contents(str(path)):
            raise RuntimeError("chooser rejected path")
        click("Save")

    def failed_save_as(pid):
        destination = pics / "protected"
        destination.mkdir()
        previous = destination / "existing.png"
        previous.write_bytes(b"previous image")
        choose_path(previous)
        until(lambda: button("Replace", str(previous)), "replacement confirmation")
        destination.chmod(0o500)
        try:
            expected_error = "Permission denied"
            if os.access(destination, os.W_OK):
                # A privileged test process may bypass directory permissions.
                destination = destination.rename(pics / "moved")
                previous = destination / previous.name
                expected_error = "Could not open the destination directory."
            click("Replace")
            retry = until(lambda: button("More", expected_error), expected_error)
            if retry.get_process_id() != pid:
                raise RuntimeError("Save error reopened a different editor")
            if list(destination.iterdir()) != [previous] or previous.read_bytes() != b"previous image":
                raise RuntimeError("Failed Save As changed the existing file or left staging behind")
            return expected_error
        finally:
            destination.chmod(0o700)

    def effect(op, name):
        cmd = [
            "qdbus6",
            "org.kde.KWin",
            "/Effects",
            "org.kde.kwin.Effects." + op + "Effect",
            name,
        ]
        r = subprocess.run(
            cmd, env=app, text=True, capture_output=True, timeout=6, check=True
        )
        if op == "load" and r.stdout.strip() != "true":
            raise RuntimeError("Could not load " + name)

    def launch():
        subprocess.run(
            ["gio", "launch", str(desktop)],
            env=app,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            check=True,
            timeout=5,
        )

    def clipboard(mime="image/png"):
        result = subprocess.run(
            ["wl-paste", "--no-newline", "--type", mime],
            env=app,
            capture_output=True,
            timeout=4,
            check=False,
        )
        return result.stdout if result.returncode == 0 else b""

    def screenshot(data, size=(304, 64)):
        loader = GdkPixbuf.PixbufLoader.new_with_type("png")
        loader.write(data)
        loader.close()
        im = loader.get_pixbuf()
        actual = (im.get_width(), im.get_height())
        if actual != size:
            raise RuntimeError(f"Native crop size {actual}, expected {size}")
        pixels = im.get_pixels()
        channels = im.get_n_channels()
        sample = lambda x: tuple(
            pixels[
                32 * im.get_rowstride() + x * channels : 32 * im.get_rowstride()
                + x * channels
                + 3
            ]
        )
        left, right = sample(24), sample(280)
        if not (
            min(left) > 140
            and max(left) - min(left) < 10
            and right[0] > 140
            and right[1] < 90
            and right[2] < 90
        ):
            raise RuntimeError(f"Wrong source patch positions: {left}, {right}")
        return im

    def alive():
        # The menu launcher and editor both use this exact staged executable.
        return any(
            Path(f"/proc/{pid}/exe").resolve() == editor for pid in observed_editors
        )

    try:
        with contextlib.ExitStack() as stack:
            stack.enter_context(
                program(
                    ["/usr/lib/at-spi2-registryd"],
                    dict(os.environ, DBUS_SESSION_BUS_ADDRESS=atbus),
                    home / "atspi.log",
                )
            )
            atconn = dbus.bus.BusConnection(atbus)
            until(
                lambda: atconn.name_has_owner("org.a11y.atspi.Registry"),
                "private accessibility registry",
            )
            Atspi.init()
            Atspi.set_timeout(1000, 2000)
            cmd = (
                [fixture]
                if fixture
                else [
                    "kwin_wayland",
                    "--virtual",
                    "--socket",
                    socket,
                    *(["--output-count", "2"] if geometry else []),
                    "--width",
                    "960" if geometry else "1280",
                    "--height",
                    "720",
                    "--no-kactivities",
                ]
            )
            kwin = stack.enter_context(program(cmd, kwenv, filelog))
            until(lambda: bus.name_has_owner("org.kde.KWin"), "private KWin startup")
            src_log = home / "patches.log"
            if recording or windows or cli:
                effect("load", "plasmashot_app_input")
            if cli:
                gate = runpy.run_path(str(Path(__file__).with_name("plasma_action_gate.py" if cli == "actions" else "plasma_cli_gate.py")))
                pattern = stack.enter_context(program([source, "middle"], app, src_log))
                gate["run"](app, editor, filelog, pics, bus, kwin.pid, pattern.pid, button, click, until, PanelInput, clipboard)
                return
            if recording:
                gate = runpy.run_path(str(Path(__file__).with_name("plasma_record_gate.py")))
                gate["run"](app, home, config, filelog, shots, bus, source, program, launch, button, click, until, alive, PanelInput, stack)
                return
            if windows:
                gate = runpy.run_path(str(Path(__file__).with_name("plasma_window_gate.py")))
                gate["run"](lambda role: stack.enter_context(program([source, role], app, home / (role + ".log"))),
                            launch, button, click, alive, until, PanelInput, filelog, config, shots, bus)
                return
            if geometry:
                effect("load", "plasmashot_geometry_input")
                if scrolling:
                    gate = runpy.run_path(str(Path(__file__).with_name("plasma_scroll_gate.py")))
                    gate["run"](app, home, config, shots, filelog, bus, source, program, launch, button, click, until, alive, clipboard)
                    return
                stack.enter_context(program([source], app, src_log))
                until(
                    lambda: "PS_GEOMETRY_PATTERN_READY" in filelog.read_text(),
                    "both full-output coordinate patterns",
                )
                if fifo:
                    gate = runpy.run_path(str(Path(__file__).with_name("plasma_fifo_gate.py")))
                    gate["run"](app, editor, config, pics, bus, kwin.pid, filelog, button, until, clipboard, fifo == "fifo-removal")
                    return
                if pins:
                    gate = runpy.run_path(str(Path(__file__).with_name("plasma_pin_gate.py")))
                    gate["run"](launch, button, click, until, filelog, bus, source, shots, editor)
                    return
                def select_scope(name, picker):
                    launch()
                    for action in ("Options", name):
                        hit = until(lambda action=action: button(action, picker=picker), f"{action} on {picker}")
                        if not hit.get_action_iface().do_action(0):
                            raise RuntimeError(f"Could not activate {action} on {picker}")

                if preferences:
                    gate = runpy.run_path(str(Path(__file__).with_name("plasma_output_gate.py")))
                    gate["composition"](config, home, launch, select_scope, click, until, alive, clipboard, source)
                    return
                for monitor, fullscreen in (("portrait", False), ("wide", False), ("portrait", True), ("wide", True)):
                    before = set(shots.glob("*.png"))
                    launch()
                    if fullscreen:
                        picker = "plasmaScreen-Virtual-1" if monitor == "portrait" else "plasmaScreen-Virtual-0"
                        control = until(lambda picker=picker: button("Display (F)", picker=picker), f"fullscreen action on {monitor}")
                        if not control.get_action_iface().do_action(0):
                            raise RuntimeError(f"Fullscreen action failed on {monitor}")
                    else:
                        until(
                            lambda monitor=monitor: f"PS_GEOMETRY_HELD {monitor} " in filelog.read_text(),
                            f"{monitor} picker highlight and dimmed peer while dragging",
                        )
                    click("Save")
                    until(lambda: not alive(), f"{monitor} editor exit")
                    paths = set(shots.glob("*.png")) - before
                    if len(paths) != 1:
                        raise RuntimeError(f"Expected one saved PNG on {monitor}")
                    subprocess.run(
                        [source, "--verify-fullscreen" if fullscreen else "--verify", monitor, paths.pop()],
                        check=True,
                        timeout=5,
                    )
                # fullscreen_scope drives Display (F); remember_settings keeps the scope chosen in Options.
                ini = config / "plasmashot.ini"
                remembered = config / "plasmashot" / "last-settings.ini"

                def saved_capture(choose, phase):
                    before = set(shots.iterdir())
                    choose()
                    click("Save")
                    until(lambda: not alive(), phase)
                    created = set(shots.iterdir()) - before
                    if len(created) != 1:
                        raise RuntimeError(f"Expected one publication for {phase}, got {created}")
                    return created.pop()

                def full_display(**settings):
                    ini.write_text("[Capture]\n" + "".join(f"{k}={v}\n" for k, v in settings.items()))

                    def choose():
                        launch()
                        control = until(lambda: button("Display (F)", picker="plasmaScreen-Virtual-1"), f"Full display with {settings}")
                        if not control.get_action_iface().do_action(0):
                            raise RuntimeError(f"Full display failed with {settings}")
                    return saved_capture(choose, f"Full display with {settings}")

                def verify(path, scope):
                    if scope == "all":
                        subprocess.run([source, "--verify-composite", path], check=True, timeout=5)
                    elif scope == "current":
                        subprocess.run([source, "--verify-fullscreen", "portrait", path], check=True, timeout=5)
                    else:
                        files = sorted(path.iterdir()) if path.is_dir() else []
                        if len(files) != 2:
                            raise RuntimeError(f"Expected a two-image display set, got {path}")
                        for monitor, output in (("portrait", "Virtual-1"), ("wide", "Virtual-0")):
                            image, = [f for f in files if output in f.stem]
                            subprocess.run([source, "--verify-fullscreen", monitor, image], check=True, timeout=5)

                for scope in ("all", "per-monitor", "current"):
                    verify(full_display(fullscreen_scope=scope), scope)
                # Options sets and remembers the scope; the remembered scope overrides the configured one.
                ini.write_text("[Capture]\nremember_settings=true\n")
                verify(saved_capture(lambda: select_scope("All displays", "plasmaScreen-Virtual-0"), "All displays"), "all")
                if "fullscreenScope=all" not in remembered.read_text():
                    raise RuntimeError("All displays was not remembered")
                verify(full_display(remember_settings="true"), "all")
                verify(full_display(remember_settings="false"), "current")
                ini.write_text("[Capture]\nremember_settings=true\nfullscreen_scope=all\n")
                verify(saved_capture(lambda: select_scope("This display", "plasmaScreen-Virtual-1"), "This display"), "current")
                verify(full_display(remember_settings="true", fullscreen_scope="all"), "current")
                print("fullscreen_scope all, per-monitor and current drove Full display; remember_settings restored the Options scope")

                # Result thumbnails follow thumbnail_monitor and the appearance settings on the two outputs.
                from gi.repository import GdkPixbuf
                outputs = {"Virtual-0": (480, 96, 960, 720, 1.0), "Virtual-1": (0, 0, 480, 640, 1.5)}
                thumbnail_keys = {"thumbnail_max_width": 160, "thumbnail_max_height": 120, "thumbnail_margin": 10,
                                  "thumbnail_timeout_ms": 2500}

                def result_helpers():
                    found = set()
                    for proc in Path("/proc").iterdir():
                        try:
                            if proc.name.isdigit() and (proc / "cmdline").read_bytes().split(b"\0")[1:2] == [b"--result"]:
                                found.add(proc.name)
                        except OSError:
                            continue
                    return found

                def thumbnails(expected, **settings):
                    line = re.compile(r"^PS_GEOMETRY_RESULT=(\d+) (\S+) (-?\d+),(-?\d+) (\d+)x(\d+)$", re.MULTILINE)
                    # Earlier thumbnails commit buffers until their timeout; start each case without one.
                    until(lambda: not result_helpers(), "earlier result thumbnails to time out")
                    earlier = {m[1] for m in line.finditer(filelog.read_text())}
                    full_display(**thumbnail_keys, **settings)
                    seen = lambda: {m[2]: m for m in line.finditer(filelog.read_text()) if m[1] not in earlier}
                    try:
                        until(lambda: set(seen()) == set(expected), f"result thumbnails on {expected} with {settings}")
                    except RuntimeError as error:
                        raise RuntimeError(f"{error}; new cards {[(m[1], k, m[3], m[4]) for k, m in seen().items()]}, earlier helpers {sorted(earlier)}") from None
                    time.sleep(0.4)  # Keep the last committed buffer of each card.
                    result = {}
                    for name, m in seen().items():
                        pixbuf = GdkPixbuf.Pixbuf.new_from_file(str(Path(app["XDG_RUNTIME_DIR"]) / f"ps-result-{m[1]}-{name}.png"))
                        result[name] = (tuple(map(int, m.groups()[2:])), pixbuf.add_alpha(False, 0, 0, 0))
                    return result

                def pixel(image, x, y, scale):
                    x, y = int(x * scale), int(y * scale)
                    i = y * image.get_rowstride() + x * 4
                    return tuple(image.get_pixels()[i:i + 4])

                def corner(name, frame, position):
                    ox, oy, ow, oh, _ = outputs[name]
                    x, y, w, h = frame
                    left, top = position.split("_")[1] == "left", position.split("_")[0] == "top"
                    if (x == ox if left else x + w == ox + ow) and (y == oy if top else y + h == oy + oh):
                        return
                    raise RuntimeError(f"{position} thumbnail on {name} has frame {frame}, output {outputs[name][:4]}")

                # A named monitor, top-left, red border and rounding: the 3:4 portrait image fits 90x120 inside the border.
                (frame, image), = thumbnails(["Virtual-0"], thumbnail_monitor="Virtual-0", thumbnail_position="top_left",
                                             thumbnail_border_size=4, thumbnail_border_color="#ff0000", thumbnail_rounding=20).values()
                corner("Virtual-0", frame, "top_left")
                border, inside, rounded = pixel(image, 11, 74, 1), pixel(image, 59, 74, 1), pixel(image, 10, 10, 1)
                if border[:3] != (255, 0, 0) or border[3] != 255 or inside[3] != 255 or inside[:3] == (255, 0, 0) or rounded[3] > 32:
                    raise RuntimeError(f"Top-left card border {border}, image {inside}, rounded corner {rounded}")
                # The captured output is the active monitor; bottom-right with the 1.5 device scale.
                (frame, image), = thumbnails(["Virtual-1"], thumbnail_position="bottom_right").values()
                corner("Virtual-1", frame, "bottom_right")
                # Every monitor, top-right, half opacity.
                cards = thumbnails(["Virtual-0", "Virtual-1"], thumbnail_monitor="all", thumbnail_position="top_right", thumbnail_opacity=50)
                for name, (frame, image) in cards.items():
                    corner(name, frame, "top_right")
                    alpha = pixel(image, frame[2] - 10 - 45, 10 + 60, outputs[name][4])[3]
                    if abs(alpha - 128) > 12:
                        raise RuntimeError(f"Half-opacity thumbnail on {name} has alpha {alpha}")
                ini.unlink()
                print("Result thumbnails followed thumbnail_monitor (name, active, all), each corner, margin, border, rounding and opacity")

                before = set(shots.iterdir())
                select_scope("All displays", "plasmaScreen-Virtual-0")
                click("Save")
                until(lambda: not alive(), "combined desktop save")
                combined = set(shots.iterdir()) - before
                if len(combined) != 1:
                    raise RuntimeError(f"Expected one combined desktop image, got {combined}")
                subprocess.run([source, "--verify-composite", combined.pop()], check=True, timeout=5)

                before = set(shots.iterdir())
                select_scope("Each display", "plasmaScreen-Virtual-1")
                click("Save")
                until(lambda: not alive(), "per-display folder publication")
                folders = set(shots.iterdir()) - before
                if len(folders) != 1:
                    raise RuntimeError(f"Expected one display set, got {folders}")
                folder = folders.pop()
                if not folder.is_dir() or folder.stat().st_mode & 0o077:
                    raise RuntimeError("Expected a private per-display folder")
                files = list(folder.iterdir())
                if len(files) != 2 or any(p.suffix != ".png" or p.stat().st_mode & 0o077 for p in files):
                    raise RuntimeError(f"Expected two private display images, got {files}")
                for monitor, output in (("portrait", "Virtual-1"), ("wide", "Virtual-0")):
                    image, = [p for p in files if output in p.stem]
                    subprocess.run([source, "--verify-fullscreen", monitor, image], check=True, timeout=5)
                select_scope("Each display", "plasmaScreen-Virtual-1")
                click("Copy")
                until(lambda: not alive(), "selected display clipboard publication")
                copied = home / "selected-display.png"
                copied.write_bytes(clipboard())
                subprocess.run([source, "--verify-fullscreen", "portrait", copied], check=True, timeout=5)
                if set(shots.iterdir()) != before | {folder}:
                    raise RuntimeError("Copy published an additional display set")

                select_scope("Each display", "plasmaScreen-Virtual-0")
                until(lambda: button("Save"), "editable display set before hot-unplug")
                (Path(app["XDG_RUNTIME_DIR"]) / "unplug-portrait").touch()
                until(lambda: "PS_GEOMETRY_PORTRAIT_REMOVED" in filelog.read_text(), "private portrait output removal")
                until(lambda: not alive(), "display removal to close the editor")
                if set(shots.iterdir()) != before | {folder} or clipboard() != copied.read_bytes():
                    raise RuntimeError("Removing a display during editing changed the files or clipboard")
                for line in filelog.read_text().splitlines():
                    if line.startswith("PS_GEOMETRY_"):
                        print(line)
                return
            source_args = [source, "--live-reference-patches"]
            if ocr:
                source_args.append(Path(__file__).resolve().parents[1] / "resources/ocr-probe.png")
            patches = stack.enter_context(
                program(
                    source_args,
                    dict(app, QT_WAYLAND_SHELL_INTEGRATION="layer-shell"),
                    src_log,
                )
            )
            until(
                lambda: "HDR_READY=1" in src_log.read_text(errors="replace"),
                "known source client",
            )
            if fixture:
                # Adding a pointer can paint a cursor over the center sample.
                # Measure the display first, before any input device exists.
                until(
                    lambda: (
                        Path(os.environ["XDG_RUNTIME_DIR"]) / "ps-hdr-display-ok"
                    ).is_file(),
                    "measured 600-nit display",
                )
            if language:
                language_gate()["check"](language, config, launch, button, until, bus)
                return
            effect("load", "plasmashot_app_input")

            if preferences:
                gate = runpy.run_path(str(Path(__file__).with_name("plasma_output_gate.py")))
                gate["actions"](stack, app, config, home, shots, filelog, launch, click, button, panel_button, until,
                                alive, screenshot, clipboard, bus, program, PanelInput)
                return
            if feedback:
                gate = runpy.run_path(str(Path(__file__).with_name("plasma_feedback_gate.py")))
                gate["run"](stack, app, config, home, shots, filelog, launch, click, button, panel_button, until,
                            alive, screenshot, clipboard, bus, program, PanelInput, failed_save_as)
                return
            sentinel = b"Save keeps this clipboard"

            def set_sentinel():
                subprocess.run(
                    ["wl-copy", "--type", "text/plain"],
                    env=app,
                    input=sentinel,
                    check=True,
                    timeout=4,
                )

            def check_sentinel():
                if clipboard("text/plain") != sentinel:
                    raise RuntimeError("Previous clipboard changed")

            if ocr:
                name = "Live text (O)"

                def activate_ocr(pointer):
                    hit = panel_button(name)
                    (left, top, _, _), _ = pointer.send("sample")
                    rect = hit.get_extents(Atspi.CoordType.WINDOW)
                    x, y = left + rect.x + rect.width // 2, top + rect.y + rect.height // 2
                    pointer.send("press", x, y)
                    pointer.send("release", x, y)
                    return pointer

                def checked(expected):
                    hit = button(name)
                    return hit is not None and hit.get_state_set().contains(Atspi.StateType.CHECKED) == expected

                def open_preview():
                    launch()
                    return PanelInput(filelog, panel_button(name).get_process_id())

                set_sentinel()
                pointer = open_preview()
                check_sentinel()
                mime = "text/plain;charset=utf-8"
                crop = re.search(rf"PS_APP_ALPHA={pointer.pid} .*cropX=(\d+)\.\.\d+ cropTop=(\d+)", filelog.read_text())
                crop_x, crop_y = map(int, crop.groups())

                menu_size = []

                def choose(target, x, y, row, expected):
                    """Right-click recognized text at x, y and choose a row of Copy, Copy text and Select all."""
                    target.send("context", x, y)

                    def menu():
                        # AT-SPI does not list Qt popups, so KWin reports the menu's geometry.
                        _, geometry = target.send("popup")
                        return None if geometry == "-" else tuple(map(int, geometry.split(",")))

                    try:
                        mx, my, mw, mh = until(menu, "Live text context menu", 2)
                    except RuntimeError:
                        return False  # Not over recognized text yet.
                    if mw > 400 or mh > 300 or abs(mx - x) > 40 or abs(my - y) > 40:
                        raise RuntimeError(f"Live text menu at {mx},{my} {mw}x{mh}, expected a small menu at the pointer")
                    menu_size[:] = [mw, mh]
                    # A disabled row ignores the click.
                    target.send("press", mx + mw // 2, my + mh * (2 * row + 1) // 6)
                    target.send("release", mx + mw // 2, my + mh * (2 * row + 1) // 6)
                    try:
                        return until(lambda: clipboard(mime) == expected, f"{expected!r} copied from the context menu", 2)
                    except RuntimeError:
                        target.send("escape")
                        return False

                def copy_first_word(target, x, y, previous):
                    # Before the local worker finishes the same drag moves the panel and no menu opens.
                    target.send("press", x + 43, y)
                    target.send("move", x + 94, y)
                    target.send("release", x + 94, y)
                    if clipboard("text/plain") != previous:
                        raise RuntimeError("Selecting text changed the clipboard")
                    return choose(target, x + 70, y, 0, b"OCR")

                def preview_word():
                    (left, top, _, _), _ = pointer.send("sample")
                    return copy_first_word(pointer, left + crop_x, top + crop_y + 31, sentinel)

                until(preview_word, "select just OCR in Select, then right-click and choose Copy", timeout=30)
                if not checked(False):
                    raise RuntimeError("Preview drag entered explicit OCR mode")
                activate_ocr(pointer)
                until(lambda: checked(True), "OCR toolbar click to activate the default text layer")
                expected_text = b"OCR 123"  # the identical line above the 304x64 crop must not be copied

                def copied_selection():
                    # Recognition is asynchronous. An empty selection copies nothing before it finishes.
                    pointer.send("select-copy")
                    text = clipboard(mime)
                    if text and text not in (expected_text, sentinel):
                        raise RuntimeError(f"Expected {expected_text!r} from the crop, got {text[:128]!r}")
                    return text == expected_text

                until(copied_selection, "Ctrl+A, Ctrl+C to copy exactly the cropped OCR line")
                until(lambda: button(name).get_state_set().contains(Atspi.StateType.ENABLED),
                      "editor acknowledgement of text publication")
                pointer.send("ocr")
                until(lambda: checked(False), "O shortcut to turn off the text layer")
                pointer.send("ocr")
                until(lambda: checked(True), "O shortcut to restore the text layer")
                click("Save", panel=True)
                until(lambda: not alive(), "Save from active OCR layer and editor exit")
                if clipboard(mime) != expected_text:
                    raise RuntimeError("Recognized text did not survive editor exit")
                saved = list(shots.glob("*.png"))
                if len(saved) != 1:
                    raise RuntimeError("Save from OCR must create exactly one PNG")
                exported = screenshot(saved[0].read_bytes())
                launch()
                click("Copy", panel=True)
                until(lambda: not alive(), "PNG Copy after OCR")
                if screenshot(clipboard()).get_pixels() != exported.get_pixels():
                    raise RuntimeError("Live text changed the pixels of the saved crop")
                print(f"PASS: preview selection copied OCR only from the {menu_size[0]}x{menu_size[1]} context menu, Live text copied OCR 123, Save retained text after editor exit, saved pixels match fresh PNG Copy")

                # Pin the crop: the desktop pin keeps its recognized text selectable and copies through KWin.
                set_sentinel()
                pointer = open_preview()
                (left, top, _, _), _ = pointer.send("sample")
                x, y = left + crop_x, top + crop_y + 31
                click("Pin", panel=True)
                until(lambda: not alive(), "editor exit after Pin")
                pin_pid = int(until(lambda: re.search(r"^PS_APP_PIN=(\d+)$", filelog.read_text(), re.MULTILINE),
                                    "mapped desktop pin")[1])
                pin = PanelInput(filelog, pin_pid)

                def copy_pin_text():
                    # Right presses before recognition finishes open no menu and leave the pin in place.
                    check_sentinel()
                    return choose(pin, x + 70, y, 1, expected_text)

                until(copy_pin_text, "right-click text on the pin and choose Copy text", timeout=30)
                until(lambda: copy_first_word(pin, x, y, expected_text), "select just OCR on the pin, then choose Copy", timeout=10)
                # The close control stays at the top-right corner of the unmoved 304-pixel crop.
                for op in ("press", "release"):
                    pin.send(op, left + crop_x + 304 - 18, top + crop_y + 18)
                until(lambda: not Path(f"/proc/{pin_pid}").exists(), "pin exit from its close control")
                print("PASS: the desktop pin copied OCR 123 from Copy text and a dragged OCR selection from Copy")

                cancel = runpy.run_path(str(Path(__file__).with_name("plasma_ocr_cancel.py")))
                cancel["run_cancel"](config / "plasmashot.ini", open_preview, activate_ocr,
                                     lambda: effect("unload", "plasmashot_effect"))
                return
            if hdr_export == 'hdr-recording':
                gate = runpy.run_path(str(Path(__file__).with_name('plasma_record_gate.py')))
                gate['hdr'](home, config, shots, filelog, inspector, launch, button, click, until, alive, clipboard, screenshot)
                return
            if hdr_export:
                gate = runpy.run_path(str(Path(__file__).with_name("plasma_hdr_export_gate.py")))
                gate["run"](hdr_export, config, home, shots, filelog, launch, click, button, until, alive,
                            screenshot, clipboard, app, inspector, program, PanelInput, set_sentinel, check_sentinel)
                return
            if limit_client:
                (config / 'plasmashot.ini').write_text(
                    '[Capture]\nscreenshot_mode=hdr\nhdr_clipboard_format=heic\nhdr_drag_format=heic\nhdr_save_sdr=true\n')
                client_log = home / "hdr-limit-client.log"
                stack.enter_context(
                    program(
                        [limit_client],
                        dict(app, QT_WAYLAND_SHELL_INTEGRATION="layer-shell"),
                        client_log,
                    )
                )
                until(
                    lambda: "PS_TRANSPORT_LIMIT_READY" in client_log.read_text(),
                    "mapped wide-gamut transport-limit pixel",
                )
                reason = (
                    "HDR frame unavailable. HDR pixel exceeds the scRGB transport range"
                )

                def check_exports(enabled):
                    for name in ("Save", "Copy", "Save As"):
                        if name == "Save As":
                            click("More")

                        def has_state(name=name):
                            hit = button(name)
                            return hit and all(
                                hit.get_state_set().contains(s) == enabled
                                for s in (
                                    Atspi.StateType.ENABLED,
                                    Atspi.StateType.SENSITIVE,
                                )
                            )

                        until(
                            has_state,
                            f"{name} must be {'enabled' if enabled else 'disabled'}",
                            4,
                        )
                        if name == "Save As":
                            click("More")

                def fallback_png(data):
                    im = screenshot(data, size=(383, 127))
                    pixels = im.get_pixels()
                    i = 116 * im.get_rowstride() + 12 * im.get_n_channels()
                    r, g, b = pixels[i : i + 3]
                    if r >= 90 or min(g, b) <= 140:
                        raise RuntimeError(
                            f"Missing cyan transport-limit client in the PNG: {(r, g, b)}"
                        )
                    return pixels

                set_sentinel()
                saved = []
                for action in ("Save", "Copy"):
                    launch()
                    until(
                        lambda: button("Use SDR", reason),
                        "visible scRGB transport warning and consent",
                    )
                    check_exports(False)
                    check_sentinel()
                    if list(shots.glob("*")) != saved:
                        raise RuntimeError(
                            "Unavailable HDR frame created a file without consent"
                        )
                    click("Use SDR", reason)
                    check_exports(True)
                    click(action)
                    until(lambda: not alive(), f"consented SDR {action} exit")
                    if action == "Save":
                        saved = list(shots.glob("*.png"))
                        if (
                            len(saved) != 1
                            or list(shots.iterdir()) != saved
                            or saved[0].stat().st_mode & 0o077
                        ):
                            raise RuntimeError(
                                "Consented SDR Save must create exactly one private PNG"
                            )
                        saved_pixels = fallback_png(saved[0].read_bytes())
                        check_sentinel()
                    else:
                        copied = fallback_png(
                            until(clipboard, "consented SDR clipboard PNG")
                        )
                        types = subprocess.check_output(['wl-paste', '--list-types'], env=app, timeout=4).splitlines()
                        if list(shots.iterdir()) != saved or copied != saved_pixels or types != [b'image/png']:
                            raise RuntimeError(
                                "Consented SDR Copy changed files or differs from the saved PNG"
                            )
                print(
                    f"PASS: '{reason}'; Save, Copy and Save As disabled before consent; explicit SDR consent enabled export in each capture; matching private 383x127 PNG file and clipboard pixels included the color-managed client"
                )
                return
            if fixture:
                set_sentinel()
                launch()
                pointer = PanelInput(filelog, panel_button("Save").get_process_id())
                (left, top, width, height), _ = pointer.send("sample")
                # Grab the white reference patch measured by the KWin alpha probe.
                x, y = left + width // 2, top + height * 3 // 8
                pointer.send("press", x, y)
                pointer.send("move", x + 12, y + 5)
                expected = (left + 12, top + 5, width, height)
                pointer.sample(expected)
                pointer.send("release", x + 12, y + 5)
                pointer.sample(expected)
                click("Save", panel=True)
                output = until(lambda: list(shots.glob("*.heic")), "default HDR file")
                until(lambda: not alive(), "HDR editor exit")
                if (
                    len(output) != 1
                    or output[0].stat().st_mode & 0o077
                    or list(shots.iterdir()) != output
                ):
                    raise RuntimeError("unexpected HDR output names or permissions")
                r = subprocess.run(
                    [
                        inspector,
                        "--inspect-file",
                        str(output[0]),
                        "--reference-patches",
                    ],
                    capture_output=True,
                    text=True,
                    check=True,
                    timeout=8,
                )
                import json

                report = json.loads(r.stdout)
                if (report["width"], report["height"]) != (383, 127):
                    raise RuntimeError("incorrect HDR crop dimensions")
                print(r.stdout.strip())
                print("\n".join(line for line in filelog.read_text().splitlines() if line.startswith("PS_APP_NATIVE=")))
                check_sentinel()
                print(
                    "PASS: installed desktop entry, measured 600-nit display, 383x127 drag, compact editor moved by (12,5) on the picker surface, default HEIC verified and clipboard unchanged"
                )
                return
            launch()
            click("Copy", panel=True)
            copied = until(clipboard, "PNG from accepted copy")
            screenshot(copied)
            until(lambda: not alive(), "first editor exit")
            types = subprocess.check_output(["wl-paste", "--list-types"], env=app, timeout=4).splitlines()
            if types != [b"image/png"]:
                raise RuntimeError(f"Unexpected clipboard formats after Copy: {types}")
            if shots.exists() and list(shots.iterdir()):
                raise RuntimeError("Copy created a screenshot file")

            launch()
            pointer = PanelInput(filelog, panel_button("Copy").get_process_id())
            click("More")
            click("Adjust")
            pointer.sample((0, 0, 1280, 720))
            pointer.send("press", 40, 32)
            pointer.send("move", 48, 40)
            pointer.send("release", 48, 40)
            click("Copy", panel=True)
            until(lambda: not alive(), "adjusted crop editor exit")
            resized = screenshot(clipboard(), size=(296, 56))
            reference = screenshot(copied)
            actual_pixels, source_pixels = resized.get_pixels(), reference.get_pixels()
            channels = reference.get_n_channels()
            for y in range(resized.get_height()):
                start = (y + 8) * reference.get_rowstride() + 8 * channels
                end = start + resized.get_width() * channels
                dest = y * resized.get_rowstride()
                row = actual_pixels[dest : dest + end - start]
                expected = source_pixels[start:end]
                if row != expected:
                    i = next(i for i, value in enumerate(row) if value != expected[i])
                    raise RuntimeError(f"Adjusted crop mismatch at {i // channels},{y} channel {i % channels}: {row[i]} vs {expected[i]}")
            set_sentinel()
            (Path(os.environ["XDG_RUNTIME_DIR"]) / "ps-test-shortcut").touch()
            click("Save", panel=True)
            saved = until(lambda: list(shots.glob("*.png")), "unique Save output")
            until(lambda: not alive(), "second editor exit")
            if len(saved) != 1 or saved[0].stat().st_mode & 0o077:
                raise RuntimeError("Save name count or permissions incorrect")
            first_save = saved[0]
            first_bytes = first_save.read_bytes()
            screenshot(first_bytes)
            check_sentinel()
            launch()
            click("Save", panel=True)
            until(lambda: not alive(), "repeat Save exit")
            saved = sorted(shots.iterdir())
            if len(saved) != 2 or first_save not in saved or first_save.read_bytes() != first_bytes:
                raise RuntimeError("Repeat Save did not preserve the first file")
            second = next(path for path in saved if path != first_save)
            if second.suffix != ".png" or second.stat().st_mode & 0o077:
                raise RuntimeError("Repeat Save did not create a private PNG")
            screenshot(second.read_bytes())
            check_sentinel()
            # Start on the bare screenshot with the opening tool, then use the
            # moved toolbar to draw and reopen the embedded chooser in this edit.
            launch()
            pen = panel_button("Pen")
            bounds = pen.get_extents(Atspi.CoordType.WINDOW)
            strip = pen.get_parent().get_extents(Atspi.CoordType.WINDOW)
            right, bottom = bounds.x + bounds.width, bounds.y + bounds.height
            strip_right, strip_bottom = strip.x + strip.width, strip.y + strip.height
            if not (
                pen.get_accessible_id().endswith(".annotationToolbar.annotationTool5")
                and 0 <= strip.x <= bounds.x < right <= strip_right <= 560
                and 64 + 8 <= strip.y <= bounds.y < bottom <= strip_bottom <= 160
            ):
                raise RuntimeError(
                    f"Invalid Pen bounds ({bounds.x}, {bounds.y}) to ({right}, {bottom}) "
                    f"or toolbar ({strip.x}, {strip.y}, {strip.width}, {strip.height})"
                )

            def toolbar_geometry():
                current = panel_button("Pen")
                rects = [current.get_parent(), current]
                return [
                    (r.x, r.y, r.width, r.height)
                    for r in (w.get_extents(Atspi.CoordType.WINDOW) for w in rects)
                ]

            original_toolbar = toolbar_geometry()
            pointer = PanelInput(filelog, pen.get_process_id())
            frame, pixels = pointer.send("sample", y=strip.y)
            width, height = frame[2:]
            # The centered 304x64 crop ends eight pixels above the toolbar.
            image_y = strip.y - 8 - 64 // 2

            def drag(frame, offsets, *, burst=False):
                left, top = frame[:2]
                grab_x, grab_y = left + width // 2, top + image_y
                pointer.send("press", grab_x, grab_y)
                for i, (dx, dy) in enumerate(offsets):
                    op = "burst-release" if burst and i == len(offsets) - 1 else "move"
                    pointer.send(op, grab_x + dx, grab_y + dy)
                    expected = (
                        min(max(0, left + dx), 1280 - width),
                        min(max(0, top + dy), 720 - height),
                        width,
                        height,
                    )
                    if pointer.sample(expected, strip.y) != pixels:
                        raise RuntimeError(
                            f"Local image or outline changed at {expected}"
                        )
                if not burst:
                    pointer.send("release", grab_x + dx, grab_y + dy)
                if (
                    pointer.sample(expected, strip.y) != pixels
                    or toolbar_geometry() != original_toolbar
                ):
                    raise RuntimeError(
                        f"Preview contents or toolbar moved within {expected}"
                    )
                return expected

            frame = drag(frame, [(24, 12), (60, 30), (92, 45)])
            # Both overshoots keep the pointer inside the output. Regrab the
            # clamped panel and leave it near the edge for the larger chooser.
            frame = drag(frame, [(320, 255)])
            # Deliver four motions and release before the client can commit a move.
            frame = drag(frame, [(-36, -20)], burst=True)
            left, top = frame[:2]
            def click_center(bounds):
                x, y = left + bounds.x + bounds.width // 2, top + bounds.y + bounds.height // 2
                pointer.send("press", x, y)
                pointer.send("release", x, y)

            click_center(bounds)
            until(lambda: button("Highlighter"), "physical Pen click to open variants")
            middle, y = left + width // 2, top + image_y
            pointer.send("press", middle - 8, y)
            pointer.send("move", middle + 16, y)
            pointer.send("release", middle + 16, y)
            pointer.sample(frame)
            click_center(panel_button("Select").get_extents(Atspi.CoordType.WINDOW))
            until(lambda: button("Select").get_state_set().contains(Atspi.StateType.CHECKED), "Select tool activation")
            pointer.send("press", middle, y)
            pointer.send("release", middle, y)
            click_center(panel_button("Width").get_extents(Atspi.CoordType.WINDOW))
            plus = until(lambda: button("Width +"), "stroke width controls")
            row = plus.get_parent()
            spin = next(child for child in (row.get_child_at_index(i) for i in range(row.get_child_count()))
                        if child.get_accessible_id().endswith(".annotationWidth"))
            value = spin.get_value_iface()
            if value.get_current_value() != 4:
                raise RuntimeError("Expected a 4-pixel stroke before adjusting its width")
            step = plus.get_extents(Atspi.CoordType.WINDOW)
            for target in range(5, 13):
                click_center(step)
                until(lambda target=target: value.get_current_value() == target, f"stroke width {target}")
            click("More", panel=True)
            click("Save As", panel=True)
            until(lambda: button("", entry=True), "first chooser filename field")
            until(lambda: pointer.send("sample")[0][3] > height, "KWin chooser resize")
            click("Cancel")
            pointer.sample(frame)
            if toolbar_geometry() != original_toolbar:
                raise RuntimeError("Chooser cancel changed the local toolbar geometry")
            manual = pics / "chosen.png"
            if manual.exists() or sorted(shots.iterdir()) != saved:
                raise RuntimeError("chooser cancel modified files")

            expected_error = failed_save_as(pointer.pid)
            check_sentinel()
            choose_path(manual)
            until(manual.is_file, "manual output after retry")
            until(lambda: not alive(), "Save As editor exit")
            base, marked = screenshot(copied), screenshot(manual.read_bytes())
            original, edited = base.get_pixels(), marked.get_pixels()
            stride, channels = base.get_rowstride(), base.get_n_channels()
            if (stride, channels) != (marked.get_rowstride(), marked.get_n_channels()):
                raise RuntimeError("PNG format changed")
            # Require a red stroke in the center band, with every changed pixel
            # confined to the line region. Metadata-only differences cannot pass.
            center_rows = 0
            for y in range(64):
                for x in range(304):
                    i = y * stride + x * channels
                    if original[i : i + channels] == edited[i : i + channels]:
                        continue
                    if not (136 <= x <= 176 and 24 <= y <= 40):
                        raise RuntimeError(
                            f"Unexpected edit outside the stroke at {x},{y}"
                        )
                    if x == 152 and edited[i] > edited[i + 1] + 65:
                        center_rows += 1
            if abs(center_rows - 12) > 1:
                raise RuntimeError(f"Expected a 12-pixel red stroke in the saved PNG, measured {center_rows}")
            check_sentinel()

            launch()
            escape = PanelInput(filelog, panel_button("Copy").get_process_id())
            escape.send("escape")
            until(lambda: not alive(), "editor exit on Escape")
            if sorted(shots.iterdir()) != saved:
                raise RuntimeError("Escape created an output file")
            check_sentinel()

            # Unload with the chooser open, before it can submit a destination.
            launch()
            cancelled_pid = panel_button("More").get_process_id()
            click("More", panel=True)
            click("Save As", panel=True)
            field = until(lambda: button("", entry=True), "chooser before service unload")
            abandoned = pics / "abandoned.png"
            if not field.get_editable_text_iface().set_text_contents(str(abandoned)):
                raise RuntimeError("chooser rejected path before service unload")
            effect("unload", "plasmashot_effect")
            until(lambda: not alive(), "editor exit on effect unload")
            launch()
            click("OK", "effect is unavailable")
            until(lambda: not alive(), "unavailable effect dialog exit")
            check_sentinel()
            effect("load", "plasmashot_effect")
            launch()
            pointer = PanelInput(filelog, panel_button("Copy").get_process_id())
            if pointer.pid == cancelled_pid or abandoned.exists():
                raise RuntimeError("Reload resumed the abandoned edit")
            (left, top, width, height), _ = pointer.send("sample")
            x, y = left + width // 2, top + height * 3 // 8
            pointer.send("press", x, y)
            pointer.send("move", x + 72, y + 48)
            pointer.send("release", x + 72, y + 48)
            pointer.sample((left + 72, top + 48, width, height))

            # Remove the live reference so only the original frozen frame can pass.
            patches.terminate()
            patches.wait(timeout=4)
            click("More", panel=True)
            click("Reselect")
            pointer.sample((0, 0, 1280, 720))
            pointer.send("press", 344, 96)
            pointer.send("move", 0, 0)
            pointer.send("release", 0, 0)
            pointer.sample((360, 268, 560, 184))
            check_sentinel()
            click("Copy", panel=True)
            copied_png = until(clipboard, "reselected PNG")
            edge = screenshot(copied_png, size=(344, 96))
            overlap = edge.new_subpixbuf(40, 32, 304, 64)
            if overlap.get_n_channels() != channels:
                raise RuntimeError("Reselect changed the PNG pixel format")
            # A subpixbuf retains its wider parent's row stride.
            area = overlap.get_pixels()
            row_bytes = base.get_width() * channels
            for y in range(base.get_height()):
                i, j = y * stride, y * overlap.get_rowstride()
                if area[j : j + row_bytes] != original[i : i + row_bytes]:
                    raise RuntimeError(f"Reselect changed frozen pixels in row {y}")
            until(lambda: not alive(), "reselected editor exit")
            effect("unload", "plasmashot_effect")
            if clipboard() != copied_png:
                raise RuntimeError("Unloading the effect changed the accepted clipboard PNG")
            if (
                abandoned.exists()
                or sorted(shots.iterdir()) != saved
                or filelog.read_text().count("PS_APP_DRAG=") != 8
            ):
                raise RuntimeError("unexpected extra capture or output")
            if "PS_APP_SHORTCUT=Meta+Shift+F8" not in filelog.read_text():
                raise RuntimeError("Missing test keyboard event")
            print(
                "PASS: menu and shortcut, preview drag, PNG-only Copy, two unique private Saves, Escape cancellation. "
                "Save As cancel restored the moved preview. "
                f"Save As reported '{expected_error}', preserved the existing file and clipboard, then saved the stroke on retry. "
                "Unloading the effect closed the chooser, a launch while unavailable showed a warning, and a fresh launch after reload "
                "restored capture. Reselect returned to 1280x720 and the 344x96 crop retained the frozen pixels after the source exited."
            )
    except (RuntimeError, OSError, subprocess.SubprocessError) as e:
        print("Visible editor controls:", sorted(visible_labels), file=sys.stderr)
        print(
            filelog.read_text(errors="replace")[-10000:] if filelog.exists() else "",
            file=sys.stderr,
        )
        raise SystemExit(str(e))


def language_gate():
    return runpy.run_path(str(Path(__file__).with_name("plasma_language_gate.py")))


def run_private(mode, paths, case=None, overrides=None):
    with tempfile.TemporaryDirectory(prefix="ps-installed-app-") as root:
        runtime = Path(root) / "runtime"
        runtime.mkdir(mode=0o700)
        # No standard service directories. In particular, the documents portal
        # must never FUSE-mount runtime/doc while the test cleans up its HOME.
        services = Path(root) / "services"
        services.mkdir(mode=0o700)
        for name in ("org.a11y.Bus", "ca.desrt.dconf"):
            (services / (name + ".service")).symlink_to(
                Path("/usr/share/dbus-1/services") / (name + ".service")
            )
        config = Path(root) / "test-bus.conf"
        config.write_text(
            f"<busconfig><type>session</type><listen>unix:path={runtime}/session-bus</listen><auth>EXTERNAL</auth>"
            f'<servicedir>{services}</servicedir><policy context="default"><allow send_destination="*"/>'
            '<allow receive_sender="*"/><allow own="*"/></policy></busconfig>'
        )
        env = {
            "HOME": root,
            "PATH": os.defpath,
            "LANG": "C.UTF-8",
            "XDG_RUNTIME_DIR": str(runtime),
            "XDG_SESSION_TYPE": "wayland",
            "XDG_CURRENT_DESKTOP": "KDE",
            "XDG_CONFIG_HOME": root + "/config",
            "XDG_DATA_HOME": root + "/data",
            "XDG_CACHE_HOME": root + "/cache",
            "DBUS_SYSTEM_BUS_ADDRESS": "unix:path=" + root + "/no-system-bus",
            "QT_MESSAGE_PATTERN": "%{message}",
            "QT_FORCE_STDERR_LOGGING": "1",
            "QT_QPA_PLATFORMTHEME": "generic",
            "QT_NO_XDG_DESKTOP_PORTAL": "1",
            "LIBGL_ALWAYS_SOFTWARE": "1",
        }
        env.update(overrides or {})
        volume = []
        if mode == '--hdr-write-error':
            bwrap = shutil.which('bwrap', path=os.defpath)
            capacity = Path(root) / 'capacity'
            capacity.mkdir(mode=0o700)
            # A full test-only filesystem lets the real encoder run out of space without filling any shared volume.
            if bwrap:
                volume = [bwrap, '--die-with-parent', '--bind', '/', '/', '--dev-bind', '/dev', '/dev', '--size', '65536', '--perms', '0700', '--tmpfs', str(capacity), '--']
            if not volume or subprocess.run([*volume, 'true'], env=env, check=False, timeout=4).returncode:
                print('SKIP: private HDR write failure requires a size-limited bubblewrap tmpfs')
                sys.exit(77)
        return subprocess.run(
            [
                *volume,
                "dbus-run-session",
                "--config-file=" + str(config),
                "--",
                sys.executable,
                "-I",
                str(Path(__file__).resolve()),
                "--private" + mode[1:],
                *paths,
                *([case] if case else []),
            ],
            cwd=root,
            env=env,
            timeout=85,
            check=False,
        ).returncode


if __name__ == "__main__":
    if len(sys.argv) == 7 and sys.argv[1] == "--private-hdr-fallback":
        session(*sys.argv[2:-1], limit_client=sys.argv[-1])
        sys.exit(0)
    if len(sys.argv) == 6 and sys.argv[1] == "--private-language":
        session(*sys.argv[2:-1], language=sys.argv[-1])
        sys.exit(0)
    export_modes = {"hdr-exports", "hdr-write-error", "hdr-recording"}
    if len(sys.argv) == 7 and sys.argv[1].removeprefix("--private-") in export_modes:
        session(*sys.argv[2:], hdr_export=sys.argv[1].removeprefix("--private-"))
        sys.exit(0)
    sdr_modes = {"geometry", "pins", "feedback", "preferences", "composition", "ocr", "windows", "scrolling", "recording", "language", "cli", "actions", "fifo"}
    if len(sys.argv) in (5, 7) and sys.argv[1].startswith("--private"):
        mode = sys.argv[1].removeprefix("--private").removeprefix("-")
        if mode and mode not in sdr_modes and mode != "fifo-removal":
            sys.exit("Unknown private test mode: " + mode)
        session(*sys.argv[2:], geometry=mode in ("geometry", "pins", "composition", "scrolling", "fifo", "fifo-removal"),
                scrolling=mode == "scrolling", fifo=mode if mode.startswith("fifo") else None,
                pins=mode == "pins", ocr=mode == "ocr",
                windows=mode == "windows", cli=mode if mode in ("cli", "actions") else None, recording=mode == "recording", feedback=mode == "feedback",
                preferences=mode in ("preferences", "composition"))
        sys.exit(0)
    modes = {"--" + name for name in sdr_modes | export_modes | {"hdr-fallback"}}
    mode = sys.argv.pop(1) if len(sys.argv) > 1 and sys.argv[1] in modes else ""
    if (
        len(sys.argv) not in (3, 4)
        or (mode.removeprefix("--") in sdr_modes and len(sys.argv) != 3)
        or (mode.removeprefix("--") in export_modes | {"hdr-fallback"} and len(sys.argv) != 4)
    ):
        sys.exit("Usage: plasma_app_gate.py [" + " | ".join(sorted(modes)) + "] TEST_PLUGIN_ROOT CLIENT [HDR_INSPECTOR | HDR_LIMIT_CLIENT]")
    prefix = os.environ.get("PS_PLASMA_TEST_PREFIX")
    if not prefix:
        print("SKIP: set PS_PLASMA_TEST_PREFIX to a staged Plasma installation")
        sys.exit(77)
    args = [prefix, *sys.argv[1:3]]
    if len(sys.argv) == 4:
        fixture = os.environ.get("PS_KWIN_HDR_FIXTURE")
        if not fixture:
            print("SKIP: set PS_KWIN_HDR_FIXTURE to the isolated HDR compositor")
            sys.exit(77)
        args.extend([fixture, sys.argv[3]])
    paths = [str(Path(p).resolve(strict=True)) for p in args]
    if mode == "--language":
        failed = [case for case, (_, overrides, _) in language_gate()["CASES"].items()
                  if run_private(mode, paths, case, overrides)]
        if failed:
            sys.exit("Failed installed language cases: " + ", ".join(failed))
    else:
        status = run_private(mode, paths)
        if not status and mode == "--fifo":
            status = run_private("--fifo-removal", paths)
        sys.exit(status)
