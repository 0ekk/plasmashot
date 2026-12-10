"""Save native windows from the private installed picker and check their PNGs."""
import re

from gi.repository import GdkPixbuf


class Pixels:
    def __init__(self, path):
        pixbuf = GdkPixbuf.Pixbuf.new_from_file(str(path))
        if not pixbuf.get_has_alpha():
            pixbuf = pixbuf.add_alpha(False, 0, 0, 0)
        self.size = pixbuf.get_width(), pixbuf.get_height()
        self.data = pixbuf.get_pixels()
        self.stride = pixbuf.get_rowstride()

    def at(self, x, y):
        start = y * self.stride + x * 4
        return tuple(self.data[start:start + 4])


def verify(image, role, background, geometry, display=None):
    client, bounds = geometry
    if image.size != bounds[2:]:
        raise RuntimeError(f"{role}/{background} size {image.size}, expected {bounds}")
    origin = client[0] - bounds[0], client[1] - bounds[1]
    colors = {
        "middle": ((0, 255, 0), (255, 255, 0)),
        "bottom": ((0, 255, 255), (255, 0, 255)),
    }.get(role, ((255, 0, 0), (0, 0, 255)))
    tile_x, tile_y = (4, 4) if role == "middle" else (11, 7)
    clear = {"white": (255, 255, 255, 255), "black": (0, 0, 0, 255), "transparent": (0, 0, 0, 0)}
    for y in range(client[3]):
        for x in range(client[2]):
            # The server theme clips the client corners and can paint the outline
            # over its outer edge. Their pixels are not in the xdg client's pattern.
            if role == "decor" and min(x, y, client[2] - 1 - x, client[3] - 1 - y) < 12:
                continue
            if role not in ("middle", "bottom") and 32 <= x < 96 and 32 <= y < 128:
                expected = display.at(client[0] + x, client[1] + y) if display else clear[background]
            else:
                expected = colors[(x // tile_x + y // tile_y) % 2] + (255,)
            actual = image.at(origin[0] + x, origin[1] + y)
            if any(abs(a - b) > 2 for a, b in zip(actual, expected)):
                raise RuntimeError(f"{role}/{background} pixel {x},{y}: expected {expected}, got {actual}")


def run(start_client, launch, button, click, alive, until, panel_input, log, config, shots, bus):
    regions = {}

    def place(role):
        process = start_client(role)
        ready = re.compile(rf"^HC_WINDOW_READY {process.pid} {role} ([\d, -]+)$", re.MULTILINE)
        match = until(lambda: ready.search(log.read_text()), f"mapped synthetic {role} window")
        client, frame, visible = (tuple(map(int, rect.split(","))) for rect in match[1].split())
        regions[role] = client, frame, visible
        return process

    def open_picker(background="transparent", border="remove", shadow="remove"):
        (config / "hyprcapture-plasma.ini").write_text(
            f"[Capture]\nwindow_background={background}\nwindow_border={border}\nwindow_shadow={shadow}\n"
        )
        launch()
        pid = until(lambda: button("Display (F)"), "installed window picker").get_process_id()
        pointer = panel_input(log, pid)
        pointer.sample((0, 0, 1280, 720))
        return pointer

    overlap = (160, 216)

    def select(pointer, point=overlap, wheel=None):
        pointer.send("move", *point)
        for direction in wheel or ():
            pointer.send("wheel-" + direction)
        pointer.send("press", *point)
        pointer.send("release", *point)

    def save():
        before = set(shots.glob("*.png"))
        until(lambda: button("Save"), "native window selection to open the installed editor", 4)
        click("Save")
        until(lambda: not alive(), "installed window editor exit")
        paths = set(shots.glob("*.png")) - before
        if len(paths) != 1:
            raise RuntimeError(f"Expected one window capture, got {paths}")
        return Pixels(paths.pop())

    def capture(role, *, background="transparent", wheel=None, border="remove", shadow="remove", display=None):
        select(open_picker(background, border, shadow), wheel=wheel)
        client, frame, visible = regions[role]
        bounds = visible if shadow == "keep" else frame if border == "keep" else client
        image = save()
        verify(image, role, background, (client, bounds), display)
        if role == "decor" and border == "keep":
            title_x = frame[0] + frame[2] // 2 - bounds[0]
            if not any(image.at(title_x, y - bounds[1])[3] > 100 for y in range(frame[1], client[1])):
                raise RuntimeError("Kept titlebar has no painted pixels above the client")
            if shadow == "keep":
                center_x = frame[0] + frame[2] // 2 - bounds[0]
                below = range(frame[1] + frame[3] - bounds[1], bounds[3])
                if not any(0 < image.at(center_x, y)[3] < 255 for y in below):
                    raise RuntimeError("Kept shadow has no translucent pixels below the window frame")

    place("bottom")
    middle = place("middle")
    top = place("top")
    if regions["bottom"][0][0] != -48:
        raise RuntimeError(f"Expected bottom window partly outside the output, got {regions['bottom']}")
    capture("top")
    capture("bottom", wheel=("down", "down"))
    # A window-bound pull includes its authorized native pixels outside the desktop.
    select(open_picker(), (20, 200))
    until(lambda: button("Save"), "selected offscreen window editor")
    click("More")
    click("Scroll")
    client = regions["bottom"][0]
    until(lambda: button("Finish", f"{client[2]} × {client[3]}"), "native scroll pull for the partially offscreen window", 4)
    click("Finish")
    verify(save(), "bottom", "transparent", (client, client))
    capture("middle", wheel=("down", "down", "up"))
    for bg in ("white", "black"):
        capture("top", background=bg)

    select(open_picker(), (1110, 580))
    display = save()
    if display.size != (1280, 720):
        raise RuntimeError(f"Background click produced {display.size}")
    # The middle client alternates green and yellow every four pixels. A real blur
    # mixes red while preserving green inside the top client's transparent hole.
    red, green, blue, alpha = display.at(96 + 64, 176 + 80)
    if not (12 < red < 244 and green > 250 and blue < 4 and alpha == 255):
        raise RuntimeError(f"Missing compositor blur in the independently saved display: {(red, green, blue, alpha)}")
    capture("top", background="real", display=display)

    # Exclude the underlay *after* the display froze. Real window blur must
    # not sample that frozen display or KWin's shared onscreen blur texture.
    pointer = open_picker("real")
    pointer.send("exclude", middle.pid)
    select(pointer)
    filtered = save()
    select(open_picker(), (1110, 580))
    filtered_display = save()
    _, _, blue, alpha = filtered_display.at(96 + 64, 176 + 80)
    if blue < 250 or alpha != 255:
        raise RuntimeError("Excluded green/yellow underlay still obscures the blue channel of the bottom window")
    client = regions["top"][0]
    verify(filtered, "top", "real", (client, client), filtered_display)
    pointer = open_picker("real")
    pointer.send("include", middle.pid)
    select(pointer)
    verify(save(), "top", "real", (client, client), display)

    def reject(pointer, point, change, survivor, survivor_point):
        before = set(shots.glob("*.png"))
        pointer.send("move", *point)
        change()
        select(pointer, point)
        until(lambda: button("Display (F)", "changed or is no longer available"), "visible stale-window error in picker", 4)
        if button("Save") or set(shots.glob("*.png")) != before:
            raise RuntimeError("Rejected window selection published a result or opened the editor")
        select(pointer, survivor_point)
        client = regions[survivor][0]
        verify(save(), survivor, "transparent", (client, client))

    for change in ("shift", "exclude"):
        pointer = open_picker()
        reject(pointer, overlap, lambda: pointer.send(change, top.pid), "middle", (62, 285))
    capture("middle")  # The excluded top window also stays out of the next session's target stack.

    def close_middle():
        middle.terminate()
        middle.wait(timeout=3)
        until(lambda: f"HC_WINDOW_CLOSED {middle.pid}\n" in log.read_text(), "compositor removal of middle window")
        effects = bus.get_object("org.kde.KWin", "/Effects")
        until(lambda: "scale" not in effects.Get("org.kde.kwin.Effects", "activeEffects",
                                                 dbus_interface="org.freedesktop.DBus.Properties"),
              "end of the private window close animation")

    reject(open_picker(), overlap, close_middle, "bottom", (20, 200))
    place("decor")
    client, frame, visible = regions["decor"]
    if frame == client:
        raise RuntimeError(f"Missing compositor decorations for synthetic window: {frame}")
    capture("decor")
    capture("decor", border="keep")
    if visible != frame:
        capture("decor", border="keep", shadow="keep")
    place("fullscreen")
    capture("fullscreen", border="keep", shadow="keep")
    print("PASS: saved private KWin windows, bidirectional cycling, covered and offscreen pixels, alpha, solid and real blur, rejected excluded and closed targets, decoration policies and fullscreen")
