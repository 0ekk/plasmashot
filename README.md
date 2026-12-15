# PlasmaShot

PlasmaShot is a fork of [HyprCapture](https://github.com/gfhdhytghd/HyprCapture).

> [!IMPORTANT]
> For the Hyprland edition, `master` targets the latest official Hyprland release, currently v0.57.2 (`hyprwm/Hyprland` `11cbc6c5`); `flake.lock` pins that release.
> For Hyprland's development `main`, use the `hyprland-master` branch.
> The compositor and plugin must come from the same Hyprland revision; the plugin refuses to load when its headers do not match the running compositor.

PlasmaShot is a screenshot and screen recording tool for Wayland, in two editions:

- **KDE Plasma 6:** a native KWin effect freezes the outputs and starts the Qt editor. Install it [from the AUR](#kde-plasma-6-wayland-on-arch-linux).
- **Hyprland:** a compositor plugin captures frozen compositor artifacts and launches a Qt layer-shell helper. The helper provides the selection overlay, output rendering, clipboard integration, and result thumbnail.

All Hyprland configuration examples in this document use the Lua config API available in Hyprland 0.56 and later.

See [GitHub Releases](https://github.com/0ekk/plasmashot/releases) for release notes. Releases up to 0.7.0 were published by the upstream [HyprCapture](https://github.com/gfhdhytghd/HyprCapture/releases) project.

> [!IMPORTANT]
> `hyprpm` builds the compositor plugin and installs the helper to `~/.local/bin/plasmashot-ui`. Set `plugin.plasmashot.helper` with `hl.config` only when you want to override that default helper path.

> [!WARNING]
> Hyprland plugins run inside the compositor process and with high permission. Install plugins only from sources you trust.

> [!WARNING]
> This software is vibe coded: 2% human, 20% Claude, 78% OpenAI Codex. It has been manually audited; warning in case you mind it.

## Open-source acknowledgements

The screenshot annotation interface is inspired by [Omarchy Screenshot](https://github.com/manateelazycat/omarchy-screenshot) by [Andy Stewart](https://github.com/manateelazycat), particularly its compact grouped toolbar, color palette, and light/dark appearance. Thank you for sharing the project with the open-source community. Omarchy Screenshot is licensed under [GPL-3.0-only](https://github.com/manateelazycat/omarchy-screenshot/blob/main/LICENSE).

## Features

- Fullscreen, region, and window capture modes
- Fullscreen, region, and window recording as video or fixed-duration GIF/APNG/WebP animations
- Immediate frozen desktop image behind the overlay
- [HDR support](#hdr-support): native HDR overlay and editing, SDR-compatible gain-map HEIC screenshots, and HDR-to-SDR conversion for recording
- Display-resolution output for fullscreen and region captures
- Compositor-side window artifacts, including windows that are occluded or partly off-screen
- Window output backgrounds: follow system, white, black, real background, or transparent
- Optional window border and shadow removal
- Optional image watermarks from PNG, JPG/JPEG, or built-in presets
- Optional in-place screenshot editing with annotations and desktop pinning
- [OCR](#ocr): select recognized text in the editor like a document, or copy it all with one click (Tesseract, PaddleOCR CLI/HTTP API, or any command)
- UI translations for English, Simplified and Traditional Chinese, Japanese, German, French, Spanish, and Korean
- Save-to-file and clipboard output
- Stable Wayland clipboard writes through `wl-copy` when available, with Qt clipboard fallback
- macOS-style result thumbnail with open, copy, show in folder, delete, and close actions
- Thumbnail swipe gestures: swipe right to close, swipe down to delete and restore the previous clipboard snapshot
- Recording does not use `wf-recorder`, `grim`, screencopy, PipeWire portals, or Hyprland managed screenshare sessions


https://github.com/user-attachments/assets/03a642d3-569d-4b77-8ccf-17934620bc20


## Installation

### KDE Plasma 6 Wayland on Arch Linux

Install [`plasmashot` from the AUR](https://aur.archlinux.org/packages/plasmashot), for example with `yay -S plasmashot`, or build the [Plasma package](packaging/plasmashot/README.md) yourself. The package must be built for your running KWin version. The native effect can be built for **6.8.3 or 6.8.4**; each binary targets one exact version. Starting with `0.7.0-6`, PlasmaShot no longer blocks Arch's rolling KWin upgrades. If KWin moves ahead of the available build, only capture is unavailable until a matching build is installed. Building against a newer, unreviewed KWin stops with an error; you can [build it anyway at your own risk](packaging/plasmashot/README.md#build-for-an-unreviewed-kwin). For PlasmaShot-only updates on the same KWin version, you can [reload the effect without signing out](packaging/plasmashot/README.md#load-an-update-without-signing-out). Launch **PlasmaShot** from the applications menu or press **Alt+Shift+A**. The package also registers three global shortcuts without default keys: **Capture Region Without Editing**, **Capture Window Without Editing** and **Capture Display Without Editing**, which run `plasmashot --direct region`, `window` and `fullscreen`. Change or assign the keys under **PlasmaShot** in **System Settings → Keyboard → Shortcuts**. KDE does not resolve a conflict with another application's custom shortcut: if one already uses Alt+Shift+A, both hold the key until you remove it from the other application on the same page. If the PlasmaShot entries are missing right after installing the package, run `kbuildsycoca6` once. The package installs the native KWin effect together with the editor.

Drag a region on any one screen, using the crosshair guides to line up its edges. A label beside the pointer shows its desktop coordinates, and the selection size while you drag. To capture a whole monitor at its native resolution, click **Display (F)** on that monitor or press **F** in the focused picker. To hide the guides and the label, set `selection_guides=false` under `[Capture]` in `~/.config/plasmashot.ini`. After choosing the target, the full-screen pickers close and a compact annotation panel appears on that screen. Small selections are not enlarged; large ones fit the panel. This changes only the preview, not the saved pixels. A fine outline follows the edge of the preview, with the desktop visible beyond it. Drag blank space to move the preview and its toolbar together. After drawing, press **V** to return to Select. Drag a shape to move it, or roll the wheel over a rectangle or arrow to resize it around its center. **Ctrl+Z** undoes the resize. Roll the wheel elsewhere on the image to zoom the preview without changing the screenshot. **Ctrl+wheel** zooms even over a rectangle or arrow. Use the middle mouse button or hold **Space** while dragging to pan a zoomed image. Toolbar and **More** actions are icons; hover over one for its name and shortcut. Click a tool such as Pen to see its variants. The toolbar ends with **Pin**, **Save** and **Copy**. Press **Esc** in the preview to discard the capture.

To change the editor's keys, open **More → Shortcuts** in the editor, choose **Configure Shortcuts…** from PlasmaShot's right-click menu in the application launcher, or run `plasmashot --shortcuts`. From the editor, the window opens inside the preview, and closing it returns to the same capture. Click a field and press a key; keys pressed within a second of each other are added as alternatives, and the field's clear button removes them. A key you assign is removed from the action that had it, and the window says so. **Restore Defaults** resets every action, and **Global Shortcuts…** opens PlasmaShot's page in System Settings for Alt+Shift+A and the direct capture keys. **Save** writes the changed actions to a `[Shortcuts]` group in `~/.config/plasmashot/editor.ini`, which you can also edit by hand. The Hyprland editor reads the same file.

```ini
[Shortcuts]
rectangle=S
undo=Ctrl+Z
pin=none
```

Each action takes one or more keys separated by commas, written like `Ctrl+Shift+Z`. An empty value or `none` removes its keys. The first key appears in the button's tooltip. A key you assign is taken from the action that has it by default; **Esc** and **Enter** cannot be assigned. The actions and their defaults are `select` (V), `rectangle` (R), `ellipse` (E), `arrow` (A), `pen` (D), `line` (W), `highlighter` (H), `text` (T), `number` (B), `mosaic` (G), `rounded_rectangle` (Shift+R), `filled_ellipse` (Shift+E), `curved_arrow` (Shift+A), `filled_rectangle` (Shift+D), `spotlight` (Shift+B), `double_arrow` (Shift+W), `color` (Q), `live_text` (O), `undo` (Z, Ctrl+Z), `redo` (X, Ctrl+Shift+Z, Ctrl+Y), `pin` (P, Ctrl+P), `fit` (Ctrl+0), `save` (Ctrl+S) and `copy` (Ctrl+C). `save` and `copy` press the toolbar's **Save** and **Copy**; the Hyprland editor has no **Copy** button, so `copy` does nothing there. When recognized text is selected, `copy` copies the text instead of the image. Changes apply to the next capture.

For scripts, run `plasmashot --shot region -o shot.png`. It waits for you to drag the region and writes one complete, native-resolution SDR PNG. `window` waits for a window click; `fullscreen` waits for you to choose a display. Add `--editor` to annotate, then click **Send**. For a pipeline, omit `-o`: `plasmashot --shot region | tesseract stdin stdout`. The command does not copy to the clipboard or create a screenshot in the default folder. Use `-o PATH` rather than shell redirection to preserve an existing file on cancellation; successful capture atomically replaces a regular file with an owner-only PNG. Exit codes: `0` success, `1` cancelled or locked during selection, `2` service, busy or output error, `64` invalid arguments or binary stdout to a terminal, `124` when the requested `--timeout SEC` expires while waiting for the capture. The picker is always visible; this is not unattended screen capture.

To apply your configured save/clipboard actions without opening the annotation editor, run `plasmashot --direct [region|window|fullscreen]`. By default (`confirm_before_capture=true` under `[Capture]`), `--direct` asks you to click **Capture** after selecting; set `confirm_before_capture=false` to finish immediately upon selection. To skip the confirmation step on a per-call basis, set `allow_quick=true` under `[Capture]` and run `plasmashot --quick [region|window|fullscreen]`; the picker still requires physical selection. For local integrations using the v1 raw RGBA FIFO protocol (`HYPRCAP_PIPE_V1`), set `allow_external_stream=true` under `[Capture]` (disabled by default) and run `plasmashot --export-pipe REQUEST_FIFO` using owner-only FIFOs under `/tmp/plasmashot-$UID/` or `/dev/shm/plasmashot-$UID/`. Each export opens a visible consent dialog listing the outputs and destination FIFO and requires a physical click before writing pixels.

With multiple monitors, open **Options → All displays** to edit one image of the desktop. It follows the monitor layout and leaves gaps transparent. For a separate file at each monitor's native resolution, open **Options → Each display** on the monitor you want to annotate. **Save** places the images together in a new folder. Your annotations appear on the selected monitor's image, and **Copy** puts that image on the clipboard. **Options → This display** captures only that monitor.

Set `fullscreen_scope` under `[Capture]` to choose what **Display (F)**, **F**, a desktop click and `--direct`/`--quick fullscreen` capture: `current` (the default) is the chosen monitor, `all` the whole desktop, and `per-monitor` one image per display. `--shot fullscreen` writes one image, so `per-monitor` uses the chosen monitor there. With `remember_settings=true`, the scope chosen in **Options** becomes the next default. The window background and the recording panel's format, codec, frame rate, GIF/APNG/WebP duration, sound mode, devices and mix preset are remembered too, including when you cancel. The choices are stored in `~/.config/plasmashot/last-settings.ini`, which the Hyprland backend shares, and override the configured values until you set `remember_settings=false`. The animation duration is not remembered, because the same setting limits video recordings.

In the default fusion picker, click a window to capture its own pixels, including covered or partly offscreen content. Click the desktop to capture that display. Scroll down to select a lower window or up to return toward the top. Click or press **Enter** to capture the highlighted window. **Options** controls the background, window border, shadow and treatment of fullscreen clients for this capture. KWin supplies the window image when selected. If the window closes, moves or becomes excluded, the picker lets you choose another target.

Set `language=zh_CN` under `[Capture]` in `~/.config/plasmashot.ini` to use Simplified Chinese starting with the next capture. Other choices are `en`, `zh_TW`, `ja`, `de`, `fr`, `es` and `ko`. The default, `auto`, uses `PLASMASHOT_LANGUAGE` from the Plasma session, then the system locale; unsupported languages fall back to English. The picker and editor translations are built in. On Arch, `qt6-translations` provides localized standard file-dialog labels. This setting does not change OCR recognition languages.

Set defaults in `[Capture]` in `~/.config/plasmashot.ini`. `window_background` accepts `follow-system`, `white`, `black`, `real` and `transparent`. `window_border` and `window_shadow` accept `keep` or `remove` for compositor decorations. `fusion_mode=false` separates the region and window pickers, with **W** to switch. `window_wheel_scope=under-cursor` limits cycling to overlapping windows, and `window_wheel_scroll=false` disables cycling. `capture_fullscreen_clients_as_monitor=true` captures the display when you select a fullscreen client.

For a scrolling screenshot, select a region or window and choose **More → Scroll**. Scroll over the source application in either direction. The compact controls show the stitched dimensions. Choose **Finish** to edit the long image. Roll the wheel to zoom in, then use **Select (V)** and left-drag an unmarked area to see content outside the panel. Drag upward to see lower rows. **Save** and **Copy** export the whole image, not just the visible portion. **Cancel** returns to the original crop and annotations. The source application stays at its current scroll position.

To record, select a display, region or window and open **More → Record**. Choose the format, codec and frame rate, then click **Start**. Video formats include MP4, MOV, WebM and MKV. **Auto** tries NVIDIA NVENC and then VA-API at the recorded size and falls back to software H.264 (VP9 for WebM). VA-API needs the GPU's VA-API driver, such as `intel-media-driver` on Intel. H.265, AV1 and VP9 fall back to their software encoders; MKV also offers lossless FFV1. Set the defaults with `record_codec`, `record_preset` (x264/x265 speed, default `veryfast`) and `record_fps_options` (frame-rate choices, default `15 24 30 60`) under `[Capture]`. A window captured with a transparent background records with straight alpha: the panel then offers only WebM (VP9), MKV (FFV1), APNG and WebP, starting from `record_transparent_format` (default `webm`) and `record_transparent_codec`. With `record_solid_alpha=true`, a window recorded over a white, black or system background stays opaque inside its frame while its shadow keeps alpha, when the format and codec can hold alpha; otherwise the recording is opaque. Choose system audio, microphone, both, or off. When both are active, choose a mix preset or set the two gains manually. For GIF, APNG and animated WebP, set the duration. The panel shows the countdown and elapsed time. **Stop** finishes and saves the file; launching PlasmaShot again, for example with its shortcut, does the same, like Hyprland's `record_toggle`. **Cancel** discards it. Status bars can read the [recording state socket](#recording-state-socket); Plasma reports the `compositor` backend. HDR sources are converted to SDR for recording. To change the destination, set `record_save_dir` in `[Capture]`. It defaults to `Screenrecords` under the XDG Videos directory.

To change the crop after marking it, open **More → Adjust**. Drag an edge or corner on the frozen screen, then release to return to the preview. **Esc** cancels the adjustment. Existing marks keep their positions on the source image, and text recognition uses the new crop.

Click **Width** on the preview toolbar to set the next stroke to 1–24 image pixels. Use **−** or **+**, or type a value and press **Enter**. To change an existing line, arrow, pen stroke, highlighter stroke, rectangle, or ellipse, press **V**, click the mark, then click **Width**. **Ctrl+Z** undoes that change. Editing an existing mark preserves the default for new strokes. The highlighter paints at five times the chosen width.

To copy text, drag across it in Select, then right-click it and choose **Copy**. Selecting alone never changes the clipboard. The preview recognizes text in the background with local Tesseract by default. You can also press **O** to open Live text, then **Ctrl+A** and **Ctrl+C** to copy everything. **Esc** leaves Live text. A configured HTTP OCR service runs only when you activate Live text. See [Plasma OCR settings](docs/ocr.md#plasma-wayland) for language packs, one-click copy, and other engines.

Click **Pin** on the toolbar or press **P** to leave the annotated preview on the desktop without saving a file or replacing the clipboard. Drag a pin across monitors, scroll over it to zoom, or click its **×** to close just that pin. Pins stay visible after the editor closes and do not appear in later screenshots. Locking the session closes them. Text in a pin stays selectable: drag across recognized text, then right-click it and choose **Copy**, or **Copy text** for all of it. Dragging anywhere else moves the pin.

Press **Enter** in the editor or choose **More → Finish** to apply your `save` and `clipboard` preferences. Both default to `true`. **Copy** places the selected image format on the clipboard. **Save** writes a unique file and preserves the clipboard. **More → Save As** lets you choose a destination and asks before replacing an existing file. **More → Reselect** returns to the frozen screens.

Set `save_dir` and `filename_template` in `[Capture]` to choose where screenshots go and how they are named. For example, `save_dir=~/Pictures/Captures` and `filename_template=Shot-%Y-%m-%d-{window_title}.png` save dated files with a sanitized capture title. Region captures use `region` for the title and class. A full-display capture uses its sole eligible window when there is one, or `fullscreen` otherwise. Set `dynamic_window_metadata=false` to use the selected or initially focused window. A name collision adds a number. Without these settings, Plasma uses the XDG Pictures `Screenshots` folder and a timestamp with a unique suffix.

Set `include_cursor=true` to capture the pointer at its position when capture starts. To stamp a PNG image on exports, set `watermark` to its path. Use `watermark_position=up-right`, `watermark_width=8%` and `watermark_offset=-12 12` to place it 12 native pixels inside the top-right corner. The stamp appears on saved images, clipboard images and pins. OCR reads the unstamped capture.

After **Save**, a desktop notification names the saved file. **Save** and **Copy** also show a result thumbnail. Right-click it for **Show in folder** or **Copy image**, or drag a saved file into another app. Swipe right to dismiss the thumbnail. On a saved screenshot, swipe down to delete the published file. If you copied the image, the same gesture restores the previous supported clipboard contents while PlasmaShot still owns the selection. A newer clipboard selection is preserved. Configure `show_thumbnail`, `screenshot_notification` and `thumbnail_timeout_ms` under `[Capture]` in `~/.config/plasmashot.ini`. The first two default to `true` and the timeout defaults to `5000` milliseconds. The [thumbnail appearance settings](#configuration) also apply under `[Capture]`: `thumbnail_position`, `thumbnail_monitor`, `thumbnail_max_width`, `thumbnail_max_height`, `thumbnail_margin`, `thumbnail_rounding`, `thumbnail_opacity`, `thumbnail_border_size`, `thumbnail_border_color` and `thumbnail_animation`. On Plasma, `thumbnail_monitor=active` means the captured display, and `all` shows one thumbnail per display that swipe together. Set `notification_title_template` and `notification_body_template` to customize the text. Both support date and time directives and the fields `{mode}`, `{window_class}`, `{window_title}`, `{filename}` and `{path}`.

SDR screens default to PNG. On a supported HDR screen, the picker and editor show **HDR preview** when the native color-managed surface is ready. **SDR preview** identifies the fallback. HDR saves default to ISO gain-map HEIC. To always save PNG, set `screenshot_mode=sdr`. Set `show_hdr_control=false` to hide the editor’s format selector. If a requested HDR capture or encoder is unavailable, choose **Use SDR** to save PNG.

For HDR captures, set `hdr_save_sdr=true` to also save a native-resolution `.png` with the same basename and annotations. Set `hdr_clipboard_format` and `hdr_drag_format` independently to `heic` (default) or `sdr`. For example, use `hdr_clipboard_format=sdr` to paste a PNG into a document while keeping HEIC for file saves and thumbnail drags.

A missing or incompatible effect stops capture. Install a matching package after upgrading KWin. KWin's **Translucency** effect can stay enabled, including alongside **Blur**. Changing window opacity alone does not force SDR. A blurred panel on the selected screen can still require an 8-bit intermediate; in that case the editor offers SDR explicitly. If an active effect cannot render the filtered scene safely, the error names the effect. For the remaining Plasma ports, see the [feature parity plan](docs/plans/2026-12-08-plasma-feature-parity.md). See the [standalone build and verification instructions](docs/plans/2026-12-04-plasma-wayland-capture.md#reproduce-the-checks).

### Install on Omarchy

PlasmaShot ships as an [Omarchy](https://omarchy.org/) shell plugin. Add and enable it with:

```sh
omarchy plugin add https://github.com/0ekk/plasmashot.git --enable
```

On first enable a terminal opens, installs any missing build dependencies with `pacman` (it asks for your password), and compiles the plugin and its helper against the Hyprland you are running. The build lives in `~/.cache/io.github.gfhdhytghd.plasmashot/`; nothing is installed system-wide. The build includes [HDR support](#hdr-support): native HDR preview and editing, and gain-map HEIC export built from checksum-verified libultrahdr/libheif sources. Optional AEC runtime/model installation runs in the background and does not block capture when offline or unsupported. Its progress is logged to `~/.cache/io.github.gfhdhytghd.plasmashot/aec-install.log`; rerun setup to retry. The same terminal asks whether PlasmaShot should handle the **Screenshot** and **Screenrecord** entries of the Omarchy menu. If you agree, a clearly marked block is added to `~/.config/omarchy/extensions/omarchy-menu.jsonc`; it is removed again when the plugin is disabled or removed. Change your answer later with `~/.config/omarchy/plugins/io.github.gfhdhytghd.plasmashot/omarchy/plugin menu on` (or `off`).

When the build finishes the plugin loads and these bindings are registered at runtime:

| Input | Action | Replaces Omarchy default |
| --- | --- | --- |
| `Print` | Select a target, then annotate | Screenshot |
| `Shift + Print` | Capture the full screen | — |
| `Alt + Print` | Open the overlay in recording mode, or stop the active recording | Screenrecording |
| Menu › Capture › Screenshot | Select a target, then annotate | omarchy-capture-screenshot |
| Menu › Capture › Screenrecord | Open the overlay in recording mode, or stop the active recording | Screenrecord submenu |

A key you bound yourself is never taken over; it is skipped and logged instead. If PlasmaShot is not loaded, for example right after a Hyprland update, the menu entries fall back to Omarchy's own tools. To choose your own bindings and settings, copy [`omarchy/defaults.lua`](omarchy/defaults.lua) to `~/.config/plasmashot/omarchy.lua` and edit it. When that file exists it replaces the defaults, and it is applied after every config reload. Configure `plugin.plasmashot` there rather than in `hyprland.lua`: the plugin is not loaded yet when your main config first runs.

After a Hyprland update, a notification offers to rebuild. `omarchy plugin update` pulls new versions and asks for a rebuild only when the native code changed. If you previously installed PlasmaShot with `hyprpm`, run `hyprpm disable plasmashot` first so only one copy is loaded. The optional DTLN echo canceller is prepared in the background; failure leaves normal capture available.

`omarchy plugin disable io.github.gfhdhytghd.plasmashot` unloads the plugin and restores Omarchy's bindings and menu. `omarchy plugin remove io.github.gfhdhytghd.plasmashot` does the same and deletes the checkout; remove `~/.cache/io.github.gfhdhytghd.plasmashot` as well to reclaim the build space.

### Dependencies

- Hyprland development headers for the exact Hyprland build you are running
- `cmake`
- `pkg-config`
- a C++23-capable compiler
- nlohmann-json
- OpenSSL libcrypto (OCR API SHA-256 and base64)
- ICU (Qt-free OCR grapheme counting)
- `curl` (runtime, for the PaddleOCR HTTP API)
- Qt 6 Core, Gui, Widgets, Svg, DBus, and Network
- LayerShellQt `layer-shell-qt`
- OpenCV CPU image registration, built from pinned sources and statically linked by default
- libpipewire-0.3 development headers (`libpipewire` on Arch, `libpipewire-0.3-dev` on Debian/Ubuntu)
- PipeWire development files, FFTW3 and FFmpeg libswresample/libavutil for the native DTLN-AEC candidate
- Optional TensorFlow Lite 2.14.0 runtime (installed by `plasmashot-install-aec`); OpenVINO is only needed for experimental NPU
- libpulse development headers (`libpulse` on Arch, `libpulse-dev` on Debian/Ubuntu)
- FFmpeg (including `ffprobe`, AAC and Opus encoders) for recording output
- FFmpeg development libraries `libavformat`, `libavcodec`, and `libavutil` for timestamped RGBA transport (`ffmpeg` on Arch; `libavformat-dev libavcodec-dev libavutil-dev` on Debian/Ubuntu)
- PulseAudio or PipeWire with its PulseAudio compatibility service for sound recording
- HEIC gain-map encoding needs an HEVC encoder and decoder (`x265` and `libde265` development packages), patch and system libjpeg-turbo development files (`libjpeg-turbo` on Arch, `libjpeg-turbo8-dev` on Debian/Ubuntu). CMake builds SHA256-pinned private libultrahdr 2.0.2 / libheif dependencies on the first build; system libraries are not replaced. Set `-DPLASMASHOT_GAINMAP_HEIC=OFF` for an offline PNG-only build. Nix fetches and patches these dependencies separately.
- `wl-clipboard` for persistent Wayland clipboard ownership

### Install with `hyprpm`

Install the [dependencies](#dependencies) before running `hyprpm`; it builds the plugin but does not install missing system packages. On Arch Linux, start with [Install on Arch Linux](#install-on-arch-linux), including its dependency command.

Use `hyprpm` for the compositor plugin:

```sh
hyprpm update
hyprpm add https://github.com/0ekk/plasmashot
hyprpm enable plasmashot
hyprpm reload
```

If you use Hyprland's permission system, allow `hyprpm` in your config:

```lua
hl.permission("/usr/(bin|local/bin)/hyprpm", "plugin", "allow")
```

Do not also manually `hyprctl plugin load` the same `.so` if you manage it through `hyprpm`.

### Install on Arch Linux

These steps target Hyprland v0.57.2. Build against the headers of the Hyprland you actually run; `hyprpm` does this for you.

#### 1. Install dependencies

Perform a full system upgrade while installing the build tools and libraries:

```sh
sudo pacman -Syu --needed base-devel cmake git cpio \
    hyprland nlohmann-json openssl icu curl lua glib2 \
    qt6-base qt6-svg qt6-wayland layer-shell-qt \
    pipewire libpipewire fftw libpulse ffmpeg wl-clipboard
```

`base-devel` supplies GCC, Make, and `pkgconf` (the `pkg-config` command), but not CMake. [Qt SVG](https://archlinux.org/packages/extra/x86_64/qt6-svg/) is a separate package; `qt6-wayland` supplies the helper's native Wayland support. `libpipewire` supplies the PipeWire development files, and `ffmpeg` supplies both the recording tools and the required FFmpeg libraries. `git` and `cpio` are used by `hyprpm` when preparing sources and headers.

The default build downloads and statically links the OpenCV modules used for scrolling screenshots. The helper keeps working when a system OpenCV upgrade changes its shared-library SONAME. Package maintainers who manage the OpenCV runtime together with PlasmaShot can set `-DPLASMASHOT_USE_SYSTEM_OPENCV=ON`. For an offline default build, point `FETCHCONTENT_SOURCE_DIR_PLASMASHOT_OPENCV` to the matching OpenCV source tree.

For sound recording, use a running PulseAudio server or PipeWire's PulseAudio compatibility service. If your desktop uses PipeWire, install the service and session manager if missing:

```sh
sudo pacman -S --needed pipewire-pulse wireplumber
```

Keep your existing PulseAudio setup if you use it; `pipewire-pulse` replaces the PulseAudio server. If the upgrade changed Hyprland or you changed audio services, log out and back in before continuing so the running session matches the installed packages.

#### 2. Build and enable the plugin

Run these commands as your normal desktop user, inside the Hyprland session:

```sh
hyprpm update
hyprpm add https://github.com/0ekk/plasmashot
hyprpm enable plasmashot
hyprpm reload
```

`hyprpm add` builds `master`, which targets the official release. If you run Hyprland built from `main`, or the [gfhdhytghd/Hyprland](https://github.com/gfhdhytghd/Hyprland) fork that follows `main`, add the `hyprland-master` branch instead:

```sh
hyprpm remove https://github.com/0ekk/plasmashot
hyprpm add https://github.com/0ekk/plasmashot origin/hyprland-master
```

The revision argument stays with the repository, so `hyprpm update` keeps following `hyprland-master`.

If you use Hyprland's permission system, first add the `hyprpm` permission shown in [Install with `hyprpm`](#install-with-hyprpm). The manifest builds the plugin and installs `plasmashot-ui` to `~/.local/bin`; no separate manual helper installation is needed.

The installer also attempts to prepare the optional DTLN-AEC runtime. If it reports that AEC is pending, normal capture remains available; retry later with `~/.local/bin/plasmashot-install-aec`.

#### 3. Configure and check capture

Add the Lua shortcuts from [Lua actions and key bindings](#lua-actions-and-key-bindings) to your Hyprland Lua configuration and reload the config. The examples bind **Super + Shift + S** to the overlay, **Super + Shift + W** to window capture, and **Super + Shift + F** to fullscreen capture.

Check that the plugin is loaded and the helper was installed:

```sh
hyprctl plugin list
test -x "$HOME/.local/bin/plasmashot-ui" && echo "PlasmaShot helper installed"
```

Press **Super + Shift + S**, take a screenshot, and verify saving or copying it. If the build reports missing `Qt6Svg`, install `qt6-svg`; if it reports missing `libpipewire-0.3`, install `libpipewire`. For a Hyprland version/header mismatch after an upgrade, restart into the updated Hyprland session, run `hyprpm update`, then `hyprpm reload`.

### Troubleshoot `hyprpm` build failures

Run this when no capture overlay or recording is active:

```sh
hyprctl version
hyprpm update -v
```

Read the first CMake or compiler error after `Building plasmashot`. The summary `Plugin plasmashot failed to build` does not identify the cause. The later `Hyprland's ABI changed` warning can appear when a missing dependency prevents rebuilding; it does not by itself prove that PlasmaShot is incompatible with your Hyprland version.

CMake checks required system libraries before downloading the private HEIC dependencies. If any are missing, it prints a `PlasmaShot: missing required build dependencies` summary with the missing names and an Arch Linux installation command. Installers on other distributions should install the matching development packages. `hyprpm` hides build output unless `-v` is enabled, so use `hyprpm update -v` to see this summary. Optional HDR and inference capabilities are checked separately.

With `PLASMASHOT_USE_SYSTEM_OPENCV=ON`, CMake requires the OpenCV development package. If CMake cannot find it, set `OpenCV_DIR` to the directory containing `OpenCVConfig.cmake`.

After the rebuild succeeds, run `hyprpm reload`. If it still fails, include `hyprctl version` and the first CMake or compiler error, with the surrounding lines, in your report.

### Install on NixOS

The example below pins the supported Hyprland release. Add PlasmaShot to the same flake as Hyprland and make its Hyprland input follow yours. Keeping both inputs on the same revision is required because Hyprland plugins are ABI-sensitive:

```nix
{
  inputs = {
    hyprland.url = "github:hyprwm/Hyprland/v0.57.2";
    plasmashot = {
      url = "github:0ekk/plasmashot";
      inputs.hyprland.follows = "hyprland";
    };
  };
}
```

After changing the release tag, run `nix flake update hyprland plasmashot` from your configuration's flake directory and rebuild. Ensure the system's Hyprland package also uses this same input; setting Home Manager's `package = null` does not automatically make the plugin build against the system compositor. Log out and back in after upgrading Hyprland so the running compositor matches the rebuilt plugin.

With the Home Manager Hyprland module:

```nix
{ inputs, pkgs, ... }:
{
  wayland.windowManager.hyprland.plugins = [
    inputs.plasmashot.packages.${pkgs.stdenv.hostPlatform.system}.plasmashot
  ];
}
```

The Nix package contains both `lib/libplasmashot.so` and `bin/plasmashot-ui`. It embeds the matching helper path and trusted Nix store paths for its runtime tools, so no manual helper setting is needed.

Install the optional runtime tools you use (`ffmpeg`, `gpu-screen-recorder`, `wl-clipboard`, `grim`, `libnotify`, and `xdg-utils`) in your NixOS or Home Manager profile. PlasmaShot accepts executables from the standard system and per-user Nix profiles after applying the same ownership and permission checks as other trusted paths.

You can also build it directly:

```sh
nix build github:0ekk/plasmashot
```

### Enable microphone echo cancellation on NixOS

The default Nix package omits the runtime and model weights for DTLN acoustic echo cancellation (AEC). Enabling it builds TensorFlow Lite 2.14.0 from source and fetches the DTLN model weights. OCR uses a separate external engine at runtime.

To enable AEC, override the plugin package in your Home Manager configuration:

```nix
{ inputs, pkgs, ... }:
{
  wayland.windowManager.hyprland.plugins = [
    (inputs.plasmashot.packages.${pkgs.stdenv.hostPlatform.system}.plasmashot.override {
      withAec = true;
    })
  ];
}
```

Apply your Home Manager configuration and restart your Hyprland session. In PlasmaShot's [recording settings](#recording-sound), use `record_audio_echo_cancellation = -1` for automatic mode or `1` to request AEC whenever it is available. Use `0` to keep it off at runtime, including preventing automatic model downloads.

### Helper install path

The `hyprpm` manifest installs the helper automatically:

```toml
build = [
    "cmake -S . -B build-hyprpm -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF",
    "cmake --build build-hyprpm",
    "install -Dm755 build-hyprpm/plasmashot-ui \"$HOME/.local/bin/plasmashot-ui\""
]
```

The plugin default helper lookup is:

1. `PLASMASHOT_HELPER`
2. `$HOME/.local/bin/plasmashot-ui`
3. `/usr/local/bin/plasmashot-ui`
4. `/usr/bin/plasmashot-ui`

Helper paths must resolve to trusted regular executables owned by the current user or root, without group/other write permission, and with trusted parent directory permissions.

Only configure `plugin.plasmashot.helper` if you want to use a custom helper path:

```lua
hl.config({
    plugin = {
        plasmashot = {
            helper = "/home/you/.local/bin/plasmashot-ui",
        },
    },
})
```

### HDR support

PlasmaShot supports HDR screenshots with native HDR preview and editing. Choose SDR PNG or HDR HEIC from the **SDR / HDR** segmented control. HDR HEIC includes an SDR base image and an ISO 21496-1 gain map, so compatible HDR viewers retain the highlights and wide-gamut colors while ordinary viewers display the SDR base. Recording converts HDR desktop content to SDR.

On a color-managed HDR output, screenshots retain the compositor's half-float linear sRGB/scRGB pixels (1.0 = 80 cd/m²) until export. The overlay and in-place editor present the frozen HDR image through a separate Wayland color-managed BT.2020 surface beneath the transparent Qt controls: FP16 linear when supported, otherwise 10-bit PQ. The linear encoding declares 80 cd/m² at 1.0; PQ retains its fixed 10000 cd/m² encoding span. Both carry the captured output's reference white and a separate mastering peak, so content brightness does not become an extra encoding multiplier or trigger unnecessary tone mapping. Native presentation requires mastering-luminance support; FP16 also requires extended target volume support. Thumbnails and SDR PNG output use an sRGB rendition normalized to the output's SDR reference white, with a smooth highlight shoulder and gamut compression. SDR monitor captures stay on the sRGB path.

Ordinary annotations are drawn in a transparent Qt layer over an immutable HDR background, so drawing does not reconvert or upload the HDR image. HDR gain and Mosaic use an exact HDR composite with release-aware incremental buffers; Spotlight uses an alpha-only Qt mask. See [HDR annotation layers](docs/hdr-annotation-layers.md) for preview/reference-white semantics, validation and timing.

Choose **HDR** in the **SDR / HDR** segmented control to preserve HDR highlights, or set:

```lua
hl.config({
    plugin = { plasmashot = { screenshot_mode = "hdr", show_hdr_control = true } },
})
```

The control is shown whenever at least one connected display has HDR output enabled, including when the current capture is on an SDR display. HDR capability alone does not show the control. The control is enabled when the HDR encoder is also available. Without active HDR output or an encoder, capture falls back to SDR. Set `screenshot_mode = "sdr"` or `"hdr"` for the default, and `show_hdr_control = false` to hide the control while retaining that default. The mode starts from configuration on each capture, independently of `remember_settings`. The helper also accepts `--screenshot-mode hdr --show-hdr-control 0`. HEIC output uses a normal sRGB SDR primary image with an ICC profile and matching NCLX, plus a full-resolution RGB ISO 21496-1 gain map (`tmap`). Viewers that ignore gain maps display the SDR image; gain-map-aware HDR viewers can reconstruct HDR brightness and BT.2020/P3 colors. Straight alpha is retained as a HEIF auxiliary image when needed. Its suffix becomes `.heic`; the clipboard defaults to HEIC (`image/heic`). Set `hdr_clipboard_format = "sdr"` to copy SDR PNG instead. `hdr_drag_format = "heic"` (default) or `"sdr"` selects the file dragged from the thumbnail, independently of the file opened by clicking it. `hdr_save_sdr = true` saves both the HEIC and a same-name SDR PNG; its default is `false`. SDR transport copies are private temporary PNGs when simultaneous saving is disabled. These options only affect HDR screenshots; SDR screenshots continue to use PNG. The SDR base uses exactly the screenshot's PNG conversion, including each monitor's reference white and annotations. Screenshots spanning HDR and SDR monitors combine the HDR pixels with the SDR monitor images promoted to a 203 cd/m² diffuse white. Builds without the gain-map encoder still capture and export SDR PNG; unavailable HDR pixels/encoders produce an error rather than an SDR file mislabeled as HDR. The compositor plugin and helper must both support the float transport.

HDR export covers region, fullscreen, window and scrolling screenshots on outputs with a linear HDR work buffer. Scrolling capture matches SDR frames while retaining and stitching paired half-float HDR pixels, so the completed editor can preview and export the full HDR HEIC. Native HDR preview requires Wayland color-management-v1 parametric PQ support, viewporter, 10-bit shared-memory buffers, and Qt GUI private development headers plus wayland-client, wayland-protocols and wayland-scanner at build time. Unsupported environments explicitly fall back to an SDR preview. HDR presentation in external applications requires ISO HEIF gain-map support as well as HDR display output. General HDR/PQ support alone is insufficient. Ordinary viewers still get the SDR base instead of uninterpreted PQ values.

For Arch Linux, the repository includes an [HDRView PKGBUILD](packaging/hdrview/README.md) with ISO HEIC gain-map decoding and Wayland HDR display fixes for viewing these screenshots.

Video output stays SDR. Captures touching HDR, wide-gamut or ICC-managed outputs use the compositor backend, including when `record_window_backend` requests the external recorder. Capture first renders in Hyprland's actual monitor work space, retaining a floating-point buffer on HDR outputs. An explicit GPU resolve converts that buffer to SDR sRGB before RGBA readback or GPU export, normalizing to the output's SDR white and preserving its black level. Merely tagging the framebuffer as sRGB is insufficient on Hyprland 0.56. Encoders use an explicit BT.709 YCbCr matrix and limited range, tagged with sRGB transfer/BT.709 primaries; RGB-preserving and animation formats keep their appropriate RGB path. No HDR recording option is introduced.

### Manual helper install

Install the Dependencies

Build and install the helper:

```sh
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release
cmake --build build-release
install -Dm755 build-release/plasmashot-ui "$HOME/.local/bin/plasmashot-ui"
```

To build against a Hyprland source checkout, point CMake at the matching tree so the plugin uses the same Lua-config-capable headers:

```sh
cmake -S . -B build-local -DCMAKE_BUILD_TYPE=RelWithDebInfo -DHYPRLAND_SOURCE_DIR="$HOME/data/Hyprland"
cmake --build build-local
```

For development without installing, point `helper` at the build-tree executable or launch Hyprland with:

```sh
PLASMASHOT_HELPER=/path/to/plasmashot-ui Hyprland
```

### Manual build and reload

For local development, the plugin output is `build-cmake/libplasmashot.so`.

```sh
cmake -S . -B build-cmake -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON
cmake --build build-cmake
ctest --test-dir build-cmake --output-on-failure
```

Safe reload shape:

```sh
hyprctl plugin unload "$(pwd)/build-cmake/libplasmashot.so"
hyprctl plugin unload "$(pwd)/build-hyprpm/libplasmashot.so"
hyprctl plugin load "$(pwd)/build-cmake/libplasmashot.so"
hyprctl plugin list
```

`plugin not loaded` is expected when the unloaded path is not the active copy.

Build outputs:

- Plugin: `build-cmake/libplasmashot.so`
- Helper: `build-cmake/plasmashot-ui`
- Config test: `build-cmake/plasmashot-config-test`

## Usage

### Shell pipelines

```sh
plasmashot-shot [region|fullscreen|window] [-o PATH|-o -] [--editor] [--timeout SEC]
```

`plasmashot-shot` opens the normal target selection overlay and blocks until the
capture finishes. The mode defaults to `region`; output defaults to stdout.
`--editor` opens the annotation toolbar after selection and exports the final
annotated image. Output is exactly one SDR PNG, including in HDR sessions.

```sh
plasmashot-shot > shot.png
plasmashot-shot -o "$tmp" && ocr --image "$tmp"
plasmashot-shot | wl-copy -t image/png
plasmashot-shot window | swappy -f -
```

`-o PATH` writes a private temporary file in the destination directory and renames
it atomically after success. Cancellation or errors preserve an existing PATH.
Stdout carries only PNG bytes; diagnostics use stderr. Writing PNG to a terminal
is refused. `--timeout SEC` accepts positive seconds (including fractions) and
bounds the wait; the default has no timeout. Timeout and SIGINT/SIGTERM request
cancellation of this capture and remove the command's temporary files and socket.

| Exit | Meaning |
| --- | --- |
| `0` | One complete PNG delivered. |
| `1` | User cancelled (Esc, right-click, or normal Cancel), or SIGINT. No image output. |
| `2` | Plugin unavailable, helper failure, locked session, active capture, timeout, SIGTERM, or I/O error. One-line reason on stderr. |
| `64` | Usage error, including stdout being a terminal. |

This invocation suppresses save_dir output, clipboard writes, thumbnails,
screenshot notifications, and confirm-before-capture prompts. It does not read
or write remembered interactive settings. Cursor, window decorations, shadow,
scale, and other capture settings still apply. The capture toolbar's recording
button is hidden for this screenshot-only command.

On the pinned official Hyprland v0.57.2, the command uses `hyprctl eval` and the
Lua actions below. That release has only the Lua config manager; legacy plugin
dispatchers are unavailable. Its owner-only result socket lives in a unique
directory under the existing `plasmashot-$UID` private runtime root. The command never
cancels another invocation's capture.

### Lua actions and key bindings

```lua
hl.bind("SUPER + SHIFT + s", hl.plugin.plasmashot.open)
hl.bind("SUPER + CTRL + s", hl.plugin.plasmashot.open_editor)

hl.bind("SUPER + SHIFT + w", function()
    hl.plugin.plasmashot.open("window")
end)

hl.bind("SUPER + SHIFT + f", function()
    hl.plugin.plasmashot.open("fullscreen")
end)
```

| Lua action | Description |
| --- | --- |
| `hl.plugin.plasmashot.open()` | Select a screenshot target using `default_mode`, then capture without the annotation toolbar. |
| `hl.plugin.plasmashot.open(mode)` | Select a target in `region`, `fullscreen`, or `window` mode, then capture without the annotation toolbar. |
| `hl.plugin.plasmashot.shot(socket_path, mode, editor)` | Internal shell command entry: pass the private result socket, capture mode, and editor boolean. Prefer `plasmashot-shot` in scripts. |
| `hl.plugin.plasmashot.shot_cancel(socket_path)` | Cancel only the shot associated with this result socket. |
| `hl.plugin.plasmashot.open_editor()` | Select a screenshot target using `default_mode`, then open the annotation toolbar before output. |
| `hl.plugin.plasmashot.open_editor(mode)` | Select a target in `region`, `fullscreen`, or `window` mode, then open the annotation toolbar before output. |
| `hl.plugin.plasmashot.quick()` | Capture immediately using `default_mode`; disabled unless `allow_quick = true`. |
| `hl.plugin.plasmashot.quick(mode)` | Capture immediately in `region`, `fullscreen`, or `window` mode; disabled unless `allow_quick = true`. |
| `hl.plugin.plasmashot.export_pipe(fifo)` | Export fullscreen compositor RGBA frames to a trusted private FIFO client. Intended for tools such as screenland. |
| `hl.plugin.plasmashot.cancel()` | Reserved action; currently returns successfully without changing an active helper. |

Available Lua functions are `open`, `open_editor`, `shot`, `shot_cancel`, `quick`, `record`, `record_toggle`, `record_stop`, `record_start`, `window_capture`, `export_pipe`, `cancel`, and `dispatch`.
`dispatch` accepts the dispatcher name plus an optional argument, for example `hl.plugin.plasmashot.dispatch("open", "fullscreen")`.
Use `hl.plugin.plasmashot.dispatch("open_editor", "fullscreen")` for the editor flow.

Use lowercase `s` for `SUPER + s`. In Lua config key strings, uppercase `S` means Shift is part of the binding.

### Overlay

- Region mode: drag a rectangle, then release or press Enter.
- Fullscreen mode: captures according to `fullscreen_scope`.
- Window mode: hover a window and press Enter or click it. With `window_wheel_scroll` enabled, scroll down to select a lower window or scroll up to move back toward the top; selection stops at each end of the stack. `window_wheel_scope` chooses between every window on the pointer's current workspace/output and only windows directly under the pointer.
- Fusion mode: the toolbar keeps the fullscreen action and configuration controls; drag anywhere to capture a region, single-click a window to capture that window, or use the same wheel selection before clicking. A region drag still takes precedence over a wheel-selected window.
- Esc cancels the helper.
- The toolbar is anchored near the bottom of the screen and only shows controls relevant to the active mode.

### Scrolling screenshots

After selecting a region or window in `open_editor()` (or an `open()` confirmation session), scroll inside it to start a long screenshot. Ordinary `open()` and `quick()` retain their direct-output behavior. Use **Ctrl + wheel** to zoom while editing. The separate scrolling-mode button is no longer needed.

Scroll in either direction, including back over captured content. A live preview appears at the bottom right; click it or **Finish** to move the image smoothly into the central editor. Pausing does not finish the session. **Cancel** restores the original selection, annotations and undo history; the source application stays at its current scroll position.

Scrolling capture supports HDR HEIC on linear HDR outputs. SDR frames determine alignment; paired scRGB half-float frames use the same accepted positions, clipping, fixed headers/footers and sidebar seams. The completed editor retains the SDR/HDR choice, HDR annotations, simultaneous HDR/SDR saving, drag format and clipboard format settings. Cancelling preserves the original choice. HDR capture requires scroll-session version 2 in both plugin and helper; an older plugin or a target without HDR pixels produces SDR PNG. HDR long screenshots are limited to 16 megapixels (SDR: 64 megapixels), with a 128 MiB limit for each paired frame; the row, frame-count and time limits below still apply.

On touchscreens, one finger draws with the current tool and two fingers scroll the source application. A second finger cancels the unfinished stroke; lift all fingers before drawing again. During scrolling, annotations move slightly and fade out. Once the page is stable and aligned, they reappear at their measured content positions and drawing resumes. In the completed editor, two fingers pan the long image.

The plugin captures native, cursor-free frames while excluding this helper's layers. A window uses its own native render; a region stays within one monitor. Fixed headers and footers are retained once. Fixed sidebars expand at a quiet pixel band near the bottom, outside the footer: a linear gradient fills the added space without stretching text or icons. Dense stationary backgrounds can repeat captured pixel blocks while moving foreground anchors determine alignment. If there is no safe insertion band or alignment is ambiguous, capture retains confirmed content and asks you to recover overlap.

Image matching uses a bounded CPU worker and preserves source pixels; it does not infer displacement from wheel distances. The limits are 200 accepted frames, 64 megapixels, 32,768 output rows and five minutes. Closing the target or changing its geometry/scale stops new capture and leaves confirmed content available. Both plugin and helper must support scroll-session version 1; older plugins retain ordinary capture and editing.

### In-place screenshot editing

Use `hl.plugin.plasmashot.open_editor()` or `open_editor(mode)` to keep the capture overlay open after selecting a screenshot target. Bind it to a separate shortcut from `open()` to choose the editor or direct-output flow for each capture. The editor shows the rendered screenshot with the configured window background, border, shadow, cursor, and watermark options. Annotations use native image coordinates, so exported edits retain their position at the original capture resolution.

The `in_place_edit_toolbar` configuration option has been removed: delete it from existing configs and use `open_editor()` for shortcuts that need editing. `open()` keeps the existing `confirm_before_capture` behavior, while `open_editor()` uses the editor's confirmation instead. `quick()` captures without entering the editor. Full-desktop captures that extend outside the active output are fitted into the editor. Window captures remain at their original desktop position, including windows that cross an output edge; Ctrl + 0 fits them on demand.

The annotation toolbar provides selection and movement, outlined or filled rectangles (including rounded corners) and ellipses, straight/curved/double-headed arrows, lines, pen, highlighter, multiline text, numbered markers, opaque mosaic, and elliptical spotlight. It also includes undo/redo, preset or custom colors, stroke width, and light/dark toolbar themes. Text entry stays in a visible box inside the capture overlay. Drag empty space inside the text box or its border to move it; drag a corner or the short handle at the center of each edge to resize; text wraps to the box width. A separate floating toolbar follows the text box, with controls for a scalable system font, pixel size with +/− buttons, and color. The color input sits beside the palette button on the second row. Its color picker provides a visual saturation/value palette and hue strip, presets, and hexadecimal input. Enter inserts a new line, Ctrl + Enter confirms, and Esc cancels the text edit. Font, color, size, and box geometry survive confirmation, undo/redo, and reopening. Click existing text with the selection or text tool to edit it, or press Delete to remove a selected annotation.

The compact toolbar follows the screenshot edge, moving above it when there is no room below. Annotation tools sit above the background and capture controls. In region mode, drag any edge or corner handle to resize the capture while keeping annotations anchored to the desktop. Related tools share variant popups. Changing the background of the same target preserves annotations; choosing another target or capture mode starts a new edit. **✓** or **Enter** continues the normal capture flow using the configured save and clipboard settings; **×** cancels without output. **Esc** closes an open toolbar popup first, otherwise cancels. **Pin** is available in the overflow menu. Once the pinned image confirms that it loaded successfully, it continues through the same configured save, clipboard, and thumbnail flow as **✓**. A failed save or pin launch keeps the editor open. Recording continues to use its existing capture flow.

Use the wheel to zoom around the cursor, Space + left drag or middle drag to pan, and Ctrl + 0 to fit the image. Ctrl + Z undoes; Ctrl + Shift + Z or Ctrl + Y redoes. Q opens the color palette. Its **Width** control also adjusts a selected stroke. Z and X also undo and redo. P or Ctrl + P invokes Pin. The checkerboard behind transparent pixels is a preview aid and is not exported.

Tool shortcuts: V selection, R rectangle, E ellipse, A arrow, W line, D pen, H highlighter, T text, B numbered marker, G mosaic, Shift + B spotlight, and Shift + D filled rectangle. Color, stroke width, and toolbar theme are remembered in `~/.config/plasmashot/editor.ini`. To change the keys, add a `[Shortcuts]` group to that file, as described for [KDE Plasma](#kde-plasma-6-wayland-on-arch-linux).

Pins stay above normal windows, support dragging across outputs and wheel zoom, and close with their × button or Esc after focusing the pin. Each pin has its own helper process, so later captures can create additional pins. Pinning also follows the configured screenshot saving, clipboard, and thumbnail settings; disabled outputs remain disabled.

### Hymission Stage window capture

With a matching Hymission build, window mode and fusion-mode clicks can select
individual windows inside the Stage sidebar. The highlight follows the actual
preview and its card clipping; the screenshot renders the original window at
native resolution, including windows on inactive workspaces, without activating
them. Pinned floating windows retain priority above the sidebar.

`open_editor()` opens a Stage-selected image centered and fitted into the editor;
zoom and pan affect only its display, not the saved resolution. Desktop window
captures retain their normal position. A fullscreen window selected inside Stage
is captured as a window rather than redirecting to the current monitor. If the
window closes before capture, no thumbnail or unrelated desktop crop is used as
a substitute.

This integration requires Hymission's `hymission-stage-state` response to expose
`captureVersion: 1` and `captureWindows`. Older Hymission builds keep ordinary
window/overview capture but do not expose Stage targets. Update both plugins.

### UI language

The `language` setting defaults to `auto`. Supported values are `en`, `zh_CN`, `zh_TW`, `ja`, `de`, `fr`, `es`, and `ko`; missing translations and unsupported languages fall back to English. An explicit configured language, or `--language zh_CN` when launching the helper directly, takes precedence. With `auto`, `PLASMASHOT_LANGUAGE` takes precedence over the system locale. Regional locale names such as `de_DE.UTF-8` are accepted.

### External FIFO capture backend

PlasmaShot can act as a fullscreen compositor capture backend for another local tool. The client creates a private request FIFO and response FIFO under the per-user PlasmaShot runtime root, writes a newline-terminated JSON request to the request FIFO, then calls:

```sh
hyprctl eval "hl.plugin.plasmashot.export_pipe('/dev/shm/plasmashot-$UID/<client>/request.fifo')"
```

Request JSON v1:

```json
{"version":1,"responseFifo":"/dev/shm/plasmashot-1000/<client>/response.fifo","mode":"fullscreen","fullscreenScope":"all"}
```

The response FIFO starts with `HYPRCAP_PIPE_V1`, a decimal JSON header length, the JSON header, and then the raw `rgba8888` monitor payloads in header order. FIFO paths must be absolute, owned by the current user, not group/other writable, and inside the private `plasmashot-$UID` runtime root. Large payload writes happen from a managed writer thread so the compositor dispatcher does not block on FIFO backpressure.

### Recording

Recording is toggled from the normal screenshot overlay toolbar. Click the record icon, choose an output format and backend, then choose fullscreen, drag a region, or choose a window exactly like a screenshot. The default `auto` backend uses PlasmaShot's compositor renderer for windows and `gpu-screen-recorder` for fullscreen or region video. Virtual-output targets always use the compositor because GPU Screen Recorder cannot address them.

To stop an active recording, open the same overlay and click the checked record icon.

Current recording output is a single file under `record_save_dir`. With `record_window_backend = "auto"`, normal fullscreen and region video use `gpu-screen-recorder`, while windows, virtual outputs, GIF, APNG, and WebP use compositor RGBA readback. Codec limits are checked against the scaled physical capture size: H.264 is used through 4096 pixels per axis, HEVC through 8192, and larger fullscreen canvases go directly to compositor recording. If the preferred backend fails during startup, PlasmaShot tries the compatible alternate backend; a GSR process that exits without producing data also falls back to compositor recording. Transparent recordings and virtual outputs stay on compositor because GSR is not an equivalent fallback. Compositor FFmpeg exit status and output size are validated, and failed encodes are removed instead of being reported as completed zero-byte recordings. APNG records a hidden 60 fps MKV intermediate first, then the helper transcodes it to APNG while showing the thumbnail with progress when thumbnails are enabled. Animation formats require a fixed duration of 3, 5, 10, 15, or 30 seconds and default to 5 seconds. `gsr-visible` records a selected on-screen window rectangle with lower overhead, without portal or managed screenshare sessions, but captures what is visibly present in that region. Finished recordings use the same `clipboard` and `show_thumbnail` settings as screenshots; clipboard output is a local file URI.

#### Recording state socket

Local status bars and other integrations can read recording state from a Unix stream socket. The primary path is:

```text
$XDG_RUNTIME_DIR/plasmashot/recording.sock
```

If `XDG_RUNTIME_DIR` is unavailable or unsafe, PlasmaShot falls back to `/dev/shm/plasmashot-$UID/recording.sock`, then `/tmp/plasmashot-$UID/recording.sock`. The runtime directory is owner-only and the socket mode is `0600`. The socket is removed on a clean plugin unload; a user-owned stale socket is replaced on the next load. On Plasma, the KWin effect serves the same socket while it is loaded.

Connect once to receive one newline-terminated JSON object, after which PlasmaShot closes the connection. No request body is needed and the socket does not accept commands:

```sh
socat - UNIX-CONNECT:"${XDG_RUNTIME_DIR}/plasmashot/recording.sock"
```

Protocol v1 example:

```json
{"version":1,"active":true,"phase":"recording","backend":"gpu-screen-recorder","output":"/home/user/Videos/Screenrecords/Recording.mp4","elapsed":12.345,"elapsedMs":12345,"startedAt":"2026-07-23T12:34:56Z","mode":"fullscreen","format":"mp4"}
```

`phase` is `inactive`, `recording`, or `finalizing`. `active` is true only while frames are being captured. During `finalizing`, the encoder is draining and `elapsed`/`elapsedMs` remain frozen at the captured duration; `output` remains available until finalization completes. `backend` is `gpu-screen-recorder` or `compositor`. Inactive string fields are empty and elapsed values are zero. Clients should ignore unknown fields so later protocol versions can add metadata without breaking existing integrations.

### Thumbnail

The thumbnail appears after a completed capture when `show_thumbnail = true`. HDR screenshot thumbnails and HDR scrolling previews retain the linear HDR pixels and display them through a native PQ/BT.2020 child surface; they do not use the SDR PNG as the HDR display source. A bounded half-float preview is passed privately to the thumbnail helper and consumed on startup. Unsupported color-management environments retain the SDR preview. With in-place editing enabled, target selection opens the editor first.

- Left click opens the saved image.
- Drag starts a file drag for targets that accept image files.
- Right click opens the thumbnail menu.
- Swipe right with a touchpad or two-dimensional wheel to close.
- Swipe down to delete the file and restore the clipboard snapshot captured before the screenshot.

## Configuration

All user-facing settings live under `plugin.plasmashot` in `hl.config`.

Example:

```lua
hl.config({
    plugin = {
        plasmashot = {
            default_mode = "region",
            fullscreen_scope = "all",
            overlay_scope = "fix",
            window_background = "follow-system",
            window_border = "keep",
            window_shadow = "keep",
            notification_backend = "system",
            screenshot_notification = true,
            notification_title_template = "Screenshot captured",
            notification_body_template = "Saved {filename} ({window_title})",
            save = true,
            clipboard = true,
            show_thumbnail = true,
            language = "auto",
            remember_settings = false,
            allow_quick = false,
            confirm_before_capture = false,
            fusion_mode = true,
            selection_guides = true,
            capture_fullscreen_clients_as_monitor = false,
            dynamic_window_metadata = true,
            window_wheel_scroll = true,
            window_wheel_scope = "workspace",
            fullscreen_preview_rounding = "auto",
            save_dir = "$XDG_PICTURES_DIR/Screenshots",
            filename_template = "Screenshot-%Y-%m-%d-%H%M%S.png",
            record_save_dir = "$XDG_VIDEOS_DIR/Screenrecords",
            record_filename_template = "Recording-%Y-%m-%d-%H%M%S.mp4",
            record_format = "mp4",
            record_transparent_format = "webm",
            record_fps = 30,
            record_fps_options = "15 24 30 60",
            record_window_fps_limit = 12,
            record_window_real_bg_fps_limit = 8,
            record_audio = "off",
            record_audio_output = "auto",
            record_audio_input = "default",
            record_codec = "auto",
            record_transparent_codec = "auto",
            record_solid_alpha = false,
            record_preset = "veryfast",
            record_gsr_flags = "",
            record_window_backend = "auto",
            record_max_seconds = 0,
            record_countdown_seconds = 0,
            include_cursor = false,
            thumbnail_timeout_ms = 5000,
            thumbnail_monitor = "active",
            watermark = "",
            watermark_position = "central",
            watermark_width = "20%",
            watermark_offset = "0 0",
        },
    },
})
```

### Lua API notes

Use `hl.config` for settings and `hl.plugin.plasmashot` for actions:

```lua
hl.bind("SUPER + s", hl.plugin.plasmashot.open)

hl.bind("SUPER + SHIFT + s", function()
    hl.plugin.plasmashot.open("window")
end)

hl.bind("SUPER + CTRL + s", hl.plugin.plasmashot.record_toggle)
```

Do not use `hyprctl dispatch plasmashot:open` as a Lua fallback. Hyprland's Lua config dispatcher parser treats `plasmashot:open` as Lua syntax. Use `hl.plugin.plasmashot.open()` once the plugin is loaded, or bind a direct helper command during development while testing an older loaded plugin.

`open`, `open_editor`, and `quick` accept an optional second table with boolean
`save` and `clipboard` overrides. Omitted fields retain their global defaults;
these choices apply only to that capture. Pass `nil` as the mode to keep
`default_mode`. Unknown keys and non-boolean values raise a Lua error.

```lua
-- Copy only; keep the thumbnail available for saving later.
hl.bind("SUPER + ALT + c", function()
    hl.plugin.plasmashot.open("region", { save = false, clipboard = true })
end)
-- Save and copy this capture, regardless of the global save setting.
hl.bind("SUPER + ALT + s", function()
    hl.plugin.plasmashot.open("region", { save = true, clipboard = true })
end)
```

The equivalent generic Lua entry is
`hl.plugin.plasmashot.dispatch("open", "region", { save = false, clipboard = true })`.
Its string form also accepts `"region save=false clipboard=true"` (`1`/`0` are
accepted). PlasmaShot does not register legacy `plasmashot:*` dispatchers;
use the Lua functions above.

The thumbnail and its action menu have **Save** beside **Copy image**. With `save = false`,
Save writes the complete capture to `save_dir` using `filename_template` and the
same SDR PNG / HDR HEIC encoder as automatic saving, including `hdr_save_sdr`.
Open, Show in folder and Delete become available after saving. Save is disabled
for an already saved capture, including thumbnails shown on multiple monitors.
Private temporary files used for clipboard, drag and preview are not persistent
screenshots in `save_dir`.

The editor toolbar's **Save** exports the current annotations and finishes the
capture, even with `save = false`; clipboard behavior follows this capture's
setting. Like the existing confirmation path, a new edited capture receives a
unique filename instead of overwriting an earlier screenshot. Failed saving
keeps the editor open for retry.

The old misspelled `fushion_mode` key is still accepted as a compatibility alias, but new configs should use `fusion_mode`.

### Capture options

A window in compositor/output fullscreen is always captured at its content
bounds, without compositor borders, shadows, rounded padding or hyprbars, even with
`window_border = "keep"` and `window_shadow = "keep"`. This also applies to
window recording and window streams. Hyprland's internal `FSMODE_FULLSCREEN`
selects this behavior; maximized windows and client-only fake fullscreen keep
the normal decoration policies. Transparent pixels belonging to the client
remain subject to `window_background`; no margin is added around its content.

| Option | Type | Default | Description |
| --- | --- | --- | --- |
| `default_mode` | string | `region` | Default mode for `hl.plugin.plasmashot.open()`, `open_editor()`, and `quick()`. Supports `region`, `fullscreen`, and `window`. |
| `fullscreen_scope` | string | `all` | Fullscreen capture scope. `all` composes the desktop at a shared resolution. `current` captures the monitor under the cursor. For screenshots, `per-monitor` saves one image per monitor at its own resolution when saving is enabled. The clipboard, thumbnail, editor, and single-image CLI use the monitor under the cursor. Edits apply only to that monitor. |
| `overlay_scope` | string | `fix` | Overlay monitor behavior. `fix` keeps it on the monitor where capture starts, `focus` moves it to the monitor under the pointer while it is open, and `all` shows it on every monitor. The legacy typo `forcus` is accepted as `focus`. |
| `window_background` | string | `follow-system` | Background behind transparent window pixels. Supports `follow-system`, `white`, `black`, `real`, and `transparent`. |
| `window_border` | string | `keep` | Window border policy. Supports `keep` and `remove`. |
| `window_shadow` | string | `keep` | Window shadow policy. Supports `keep` and `remove`. Transparent window recordings keep shadows and normalize the alpha falloff so the shadow fades out instead of encoding as a hard border. |
| `notification_backend` | string | `system` | Backend for screenshot notifications plus non-error recording status and warnings. `hyprland` uses Hyprland's overlay; `system` uses the desktop notification service through `notify-send` (libnotify), includes the saved screenshot as its image/icon hint, and falls back to the Hyprland overlay when the command cannot be launched. Errors always use the Hyprland overlay so missing external notification infrastructure cannot hide failures. |
| `include_cursor` | bool | `false` | Include the cursor visible when the capture session starts in fullscreen, region, and window screenshots. The interactive overlay cursor is not baked into the output. |
| `language` | string | `auto` | UI language: `auto`, `en`, `zh_CN`, `zh_TW`, `ja`, `de`, `fr`, `es`, or `ko`. `auto` uses `PLASMASHOT_LANGUAGE` when set, then the system locale. Explicit language values take precedence; missing translations fall back to English. |
| `ocr_mode` | string | `off` | Editor OCR tool: `off`, `capture` (copy all), `text_layer` (select text), or `both`. See [OCR](#ocr). |
| `ocr_engine` | string | `tesseract` | External adapter: `tesseract`, `paddleocr`, or `command`. See [Engines](#engines). |
| `ocr_languages` | string | `eng+chi_sim` | Tesseract language expression. PaddleOCR uses its installed default model; use `command` for explicit model/language arguments. See [Engines](#engines). |
| `ocr_command` | string | empty | For `ocr_engine=command`. Quoted argv with `{image}` substitution; no shell evaluation. See [Custom command](#custom-command-json-lines). |
| `ocr_output` | string | `text` | For `ocr_engine=command`. `text` copies all text; `json` supplies polygons (and optional word boxes) for selectable text. See [Custom command](#custom-command-json-lines). |
| `ocr_api_url` | string | empty | Full PaddleOCR HTTP endpoint; empty uses the local CLI. Other engines ignore it. See [PaddleOCR HTTP API](#paddleocr-http-api). |
| `ocr_api_key` | string | empty | Optional HTTP API key; stored in plain text in the Hyprland config. See [PaddleOCR HTTP API](#paddleocr-http-api). |
| `ocr_timeout` | integer | `30` | Deadline in seconds, `1..86400`; timeout kills the engine process group. See [OCR](#ocr). |
| `remember_settings` | bool | `false` | Restore only dropdown choices: fullscreen scope, window background, recording format/codec/FPS/backend, the GIF/APNG/WebP duration and sound mode/devices/mix preset. Capture mode and volume sliders are not saved or restored, and `record_max_seconds` always comes from configuration, so a remembered animation duration never stops a later video. Saves on capture or cancel (including Esc) to `$XDG_CONFIG_HOME/plasmashot/last-settings.ini` (default `~/.config/plasmashot/last-settings.ini`). Quick capture and the stop-recording UI bypass this state. The open/record dispatcher still determines screenshot versus recording. Saved choices override configured defaults while enabled; disabling this option uses the configured defaults again. |
| `allow_quick` | bool | `false` | Enable no-confirmation `hl.plugin.plasmashot.quick()` calls. Leave disabled unless your Hyprland IPC policy already restricts untrusted same-user clients. |
| `confirm_before_capture` | bool | `false` | For `hl.plugin.plasmashot.open()`, require an explicit confirmation after choosing a fullscreen, region, or window target. Region targets can be moved or resized; window targets can be switched before confirming. `quick()` and direct `record()` calls keep their existing no-extra-confirmation behavior. |
| `fusion_mode` | bool | `true` | Fuse region and window interactions in one overlay: drag anywhere, including from the desktop background, to capture a region; single-click a window to capture that window; or single-click the background to capture the clicked monitor. The toolbar keeps the fullscreen action and configuration controls; fullscreen multi-monitor scope is shown only when multiple monitors are present. |
| `fushion_mode` | bool | `false` | Legacy compatibility alias for `fusion_mode`. New configs should use `fusion_mode`. |
| `selection_guides` | bool | `true` | While selecting a region, draw a horizontal and a vertical guide line through the pointer that extend to the edges of the monitor, to help line up the selection with non-rectangular content. Guides show in region mode before and during a drag, and while dragging a region in fusion mode or resizing it during confirmation. Set to `false` to hide them. |
| `capture_fullscreen_clients_as_monitor` | bool | `false` | In window and fusion modes, capture the fullscreen client's entire monitor instead of the isolated client. Disabled by default for compatibility. |
| `dynamic_window_metadata` | bool | `true` | Resolve `{window_class}` and `{window_title}` from the final screenshot mode. Region captures use `region`; window captures use the selected window; fullscreen captures use the only window in the captured workspace scope, or `fullscreen` when there are zero or multiple windows. Set to `false` to restore the focused-window fallback. |
| `window_wheel_scroll` | bool | `true` | Enable mouse-wheel and touchpad-scroll window cycling in window and fusion modes. Set to `false` to leave wheel events unused by window selection. |
| `window_wheel_scope` | string | `workspace` | Controls wheel-based window cycling in window and fusion modes. `workspace` cycles every selectable window on the pointer's current workspace/output; `under-cursor` cycles only windows whose selectable geometry contains the pointer. Both modes follow window z-order and stop at the top and bottom instead of wrapping. |
| `fullscreen_preview_rounding` | string | `auto` | Fullscreen preview border rounding. `auto` detects opaque or near-uniform desktop corner masks from each frozen monitor image, a non-negative number forces that logical-pixel radius, and `0` keeps square corners. Low-confidence auto detection falls back to square corners and never crops the captured image. |

### Output options

| Option | Type | Default | Description |
| --- | --- | --- | --- |
| `save` | bool | `true` | Save the output image to `save_dir` as an owner-only file. |
| `clipboard` | bool | `true` | Copy the output image to the clipboard. Uses `wl-copy` when available so the clipboard survives helper exit. |
| `show_thumbnail` | bool | `true` | Show the result thumbnail after capture. |
| `screenshot_notification` | bool | `true` | Show a notification after a screenshot is successfully saved. Disable this independently of recording status notifications. |
| `save_dir` | string | `$XDG_PICTURES_DIR/Screenshots` | Output directory. `~` is expanded against `HOME`; `$XDG_PICTURES_DIR` is read from XDG user-dirs with `~/Pictures` as fallback. |
| `screenshot_mode` | string | `sdr` | Default screenshot dynamic range: `sdr` or `hdr`. When unset, the legacy `screenshot_format` is used. |
| `show_hdr_control` | bool | `true` | Show the SDR / HDR segmented control when a display has HDR output enabled; hiding it retains the configured default. Recording hides it automatically. |
| `hdr_save_sdr` | bool | `false` | Also save a same-name SDR PNG for HDR screenshots. |
| `hdr_drag_format` | string | `heic` | Drag HDR HEIC or SDR PNG (`sdr`) from the result thumbnail. |
| `hdr_clipboard_format` | string | `heic` | Copy HDR HEIC (`image/heic`) or SDR PNG (`sdr`) to the clipboard. |
| `screenshot_format` | string | `png` | Legacy alias; `screenshot_mode` takes precedence when set. `png` saves SDR sRGB; `heic` saves an SDR-compatible base plus an HDR ISO gain map. The toolbar offers HEIC when the gain-map encoder is available. |
| `filename_template` | string | `Screenshot-%Y-%m-%d-%H%M%S.png` | `strftime` template for saved screenshot filenames. `{window_class}` and `{window_title}` follow `dynamic_window_metadata`; values are filename-sanitized and missing metadata expands to `unknown`. Existing `strftime` directives, including `%w`, keep their original meaning. |
| `notification_title_template` | string | `Screenshot captured` | Screenshot notification title. Supports `strftime` directives and `{mode}`, `{window_class}`, `{window_title}`, `{filename}`, and `{path}`. Window metadata is not filename-sanitized. |
| `notification_body_template` | string | `Saved {filename} ({window_title})` | Screenshot notification body. Supports the same placeholders and `strftime` directives as `notification_title_template`. |
| `record_save_dir` | string | `$XDG_VIDEOS_DIR/Screenrecords` | Output directory for recordings. `$XDG_VIDEOS_DIR` is read from XDG user-dirs with `~/Videos` as fallback. Finished recordings can be copied to the clipboard as local file URIs and shown in the thumbnail when those global output settings are enabled. |
| `record_filename_template` | string | `Recording-%Y-%m-%d-%H%M%S.mp4` | `strftime` template for saved recording filenames. |
| `record_format` | string | `mp4` | Default recording format shown in the overlay for non-transparent window backgrounds, fullscreen recording, and region recording. Supports `mp4`, `mov`, `webm`, `mkv`, `gif`, `apng`, and `webp`; the selected value replaces the filename extension. |
| `record_transparent_format` | string | `webm` | Default recording container shown when `window_background = "transparent"`. |
| `record_fps` | int | `30` | Recording frame rate. Higher values increase compositor readback and encoder load. |
| `record_fps_options` | string | `15 24 30 60` | Whitespace, comma, or semicolon separated FPS choices shown in the overlay. The current `record_fps` value is added if it is not already listed. |
| `record_window_fps_limit` | int | `12` | Safety cap for window recording with the current compositor-readback backend. Use `0` to disable the cap. |
| `record_window_real_bg_fps_limit` | int | `8` | Additional safety cap for window recording with `window_background = "real"`. Use `0` to disable the cap. |
| `record_audio` | string | `off` | Sound mode: `off`, `system`, `microphone`, or `mix`. Mix produces one audio track containing both sources. |
| `record_audio_echo_cancellation` | int | `-1` | DTLN-AEC policy: `-1` automatic, `0` always off, `1` always on after correctness validation. Runtime overload protection applies to all modes. |
| `record_audio_echo_backend` | string | `cpu` | `cpu` (default) or experimental `npu`, explicitly selected and independently validated. |
| `record_audio_mix` | string | `voice-priority` | `manual`, `auto-balance`, or `voice-priority`. |
| `record_audio_system_gain` | int | `0` | System gain in dB, −60 to +24; −61 mutes. |
| `record_audio_mic_gain` | int | `0` | Microphone gain in dB, −60 to +24; −61 mutes. |
| `record_audio_output` | string | `auto` | Auto follows the recording target: system default for fullscreen/region, target application for window recording. Also accepts `default`, a stable output name, or `window:<address>`. |
| `record_audio_input` | string | `default` | Microphone source name or `default`. Monitor sources are excluded from the microphone picker. |
| `record_codec` | string | `auto` | Default recording codec shown in the overlay for normal video formats. The UI exposes codec families only: `auto`, `h264`, `h265`, `av1`, `vp9`, and `ffv1`. For compositor recording, PlasmaShot probes NVENC and VAAPI at the actual encoded resolution. `auto` prefers H.264 up to 4096 pixels per dimension and HEVC above that, trying both hardware codec families before falling back to software H.264. Explicit families retain their corresponding software fallback. Legacy implementation-specific values remain accepted and are folded into their codec family. GIF, APNG, and WebP use fixed FFmpeg image-animation encoders. |
| `record_transparent_codec` | string | `auto` | Default recording codec shown when `window_background = "transparent"`. `auto` probes a tiny FFmpeg encode/decode sample and uses a hardware alpha encoder only when it actually preserves alpha; otherwise it falls back to CPU VP9/FFV1 and shows a warning. |
| `record_solid_alpha` | bool | `false` | For window recordings with `window_background` set to `"follow-system"`, `"white"`, or `"black"`, keep alpha outside the window content when the selected format/codec supports transparency. This uses the same edge behavior as screenshot output and falls back to opaque recording when unsupported. |
| `record_preset` | string | `veryfast` | FFmpeg preset used with `libx264`/`libx264rgb`. |
| `record_gsr_flags` | string | empty | Extra default flags passed to `gpu-screen-recorder` for fullscreen and region recordings. `-w` and `-o` are rejected because PlasmaShot owns the capture target and output path. If defaults conflict with overlay-controlled format, codec, FPS, cursor, target, or output settings, the overlay settings are appended later and take precedence. |
| `record_window_backend` | string | `auto` | Recording backend. `auto` uses compositor for windows and GSR for ordinary fullscreen/region video. `compositor` prefers compositor for every mode; `gsr-visible` prefers GSR, including a visible window region. Compatible startup failures try the other backend. Virtual outputs, transparent recordings, GIF, APNG, and WebP always use compositor. |
| `record_max_seconds` | int | `0` | Optional automatic stop in seconds. `0` means no duration limit for normal video formats. GIF, APNG, and WebP require one of `3`, `5`, `10`, `15`, or `30` seconds in the overlay and fall back to `5` when configured otherwise. |
| `record_countdown_seconds` | int | `0` | Optional countdown before recording starts. `0` disables it; values are clamped to 60 seconds. When enabled, PlasmaShot closes the capture overlay, shows an input-transparent countdown window centered on the active screen, then starts recording. |
| `thumbnail_timeout_ms` | int | `5000` | Thumbnail auto-close timeout in milliseconds. Use `0` to keep it open until user action. |
| `thumbnail_monitor` | string | `active` | Monitor used for result thumbnails. Supports `active`, `primary`, `all`, or a case-insensitive output name such as `DP-2`. `active` is resolved from Hyprland's pointer position before the helper starts. `all` shows one synchronized thumbnail per monitor; swipe progress and swipe-to-close/delete animations are shared, while right-click menus remain independent. Unknown names fall back to the active monitor. |
| `thumbnail_max_width` | int | `180` | Result image maximum width in logical px; clamped to 48..1024. Preserves aspect ratio without enlargement. |
| `thumbnail_max_height` | int | `120` | Result image maximum height in logical px; clamped to 48..1024. |
| `thumbnail_position` | string | `bottom_right` | `top_left`, `top_right`, `bottom_left`, or `bottom_right`; invalid values use `bottom_right`. |
| `thumbnail_margin` | int | `24` | Logical px of card padding at the chosen screen edges; clamped to 0..512. |
| `thumbnail_rounding` | int | `0` | Thumbnail image corner radius in logical px, clamped to 0..128. The image keeps its full size; a border of width b grows outward with outer radius R+b around image radius R. Above 0, HDR thumbnails use a premultiplied ARGB2101010 corner mask when supported (four alpha levels); unsupported formats or upload failures use the SDR preview. Menus are always square and borderless. |
| `thumbnail_opacity` | int | `100` | Overall thumbnail opacity in percent, clamped to 0..100. Below 100 uses the SDR preview instead of the native HDR surface. |
| `thumbnail_border_size` | int | `0` | Thumbnail image border width in logical px, added outside the image bounds without shrinking the image; clamped to 0..16. Menus never draw a border. |
| `thumbnail_border_color` | string | `""` | Thumbnail image border color; empty/invalid uses foreground RGB with alpha 90/255. |
| `thumbnail_animation` | bool | `true` | Enable swipe reset/dismissal animations. Does not disable recording progress animation. |
| `helper` | string | empty | Optional absolute helper override. By default the plugin tries `PLASMASHOT_HELPER`, then `$HOME/.local/bin/plasmashot-ui`, then trusted system install paths. |

Thumbnail color strings accept `#RRGGBB`, `#RRGGBBAA`, `rgba(RRGGBBAA)`, or
`0xAARRGGBB` (quote them in config). Explicit alpha is preserved. Invalid colors
and values longer than 64 bytes fall back to the palette before helper launch. These keys affect only result thumbnails, including
final scrolling captures and recordings; capture/editor toolbars, pins and active
scroll-capture controls keep their existing appearance. Result-thumbnail menus
are square and borderless; earlier versions drew a 1 px border with 7 px corners.
There is no thumbnail shadow. The [constant inventory](docs/development/thumbnail-customization.md)
records the original visual and placement constants. New settings apply to newly
launched thumbnails after config reload.

### Recording sound

The recording toolbar has a third **Sound** row. Choose **Off**, **System**, **Microphone**, or **Mix**, then select the sound source and/or microphone. The **Source** menu includes **Auto** (default), **System default**, output devices, and current windows. Auto captures the system default output for fullscreen/region recording and the target window application for window recording. Device menus refresh when opened and include **System default**. Defaults are resolved when recording starts and remain fixed for that recording. GIF, APNG, and WebP do not carry audio; their Sound controls are disabled without forgetting your video settings.

Both recording backends use a separate headless helper process for sound. Mix outputs a single stereo track. Choose **Manual**, **Auto balance**, or **Voice priority** (default) in the Sound row. Auto balance applies a microphone high-pass filter, gentle noise gate and bounded speech normalization, plus system-sound compression and attenuation. Voice priority also ducks system sound when the processed microphone level rises; this is level-based ducking, not speech recognition.

Manual shows a fourth row with separate **Sound** and **Mic** gain sliders (−60 to +24 dB, plus Mute), post-gain sample-peak/RMS meters in dBFS, a 1.2-second peak hold and clipping indication. The preview always samples both selected sources independently of the recording Sound mode (including Off), without playback or PCM storage, and stops when the manual panel closes. Sound mode controls only which channels are included in the recording. Gain changes affect the recording, not desktop playback volume. Each meter represents its channel before summing and the final limiter; the sum can exceed 0 dBFS even when the individual channels do not. Both channels feed a final limiter. Settings are chosen before recording; the panel is not a live recording mixer. Gain settings also apply after processing in automatic presets.

The **AEC** row is available in all mixing presets. This candidate uses **Auto / Always on / Always off**, a **CPU / NPU*** selector, a result label and **Retest**. Automatic mode selects 512 before 256 only when both ten-second complete-chain trials achieve at least 3× real time and P99 ≤ 4 ms. Unavailable, busy or untested machines use the raw microphone while testing remains pending. Always on still requires valid output and retains overload protection; it may use a correctly validated 256 model that missed the automatic speed threshold. No 128 model is offered.

An independent native C++ worker runs TensorFlow Lite 2.14.0 / XNNPACK on one CPU thread. The optional OpenVINO module explicitly targets NPU and validates its recurrent states against fixed references. PipeWire's echo-cancel module supplies the playback reference, synchronization and clock compensation through the custom DTLN SPA adapter. The microphone is processed as 16 kHz mono and restored to 48 kHz (approximately 8 kHz microphone bandwidth). System sound is untouched by the model. Preview and recording use the same worker path. Worker failure or a queue over 100 ms for one second restores the original microphone and reports that state. A recording does not change models or retry AEC after fallback.

`hyprpm` installs the native components and runs the optional AEC installer after normal tests. Standard installs provide `plasmashot-install-aec /path/to/bin`; this downloads checksum-pinned sources and builds the CPU runtime when missing, then downloads and verifies models and checks the machine. Initial source compilation can take several minutes and needs a C/C++ compiler, Ninja, curl, tar and flock. All 15 nested CPU dependencies use the SHA256 manifest in `nix/aec-sources.json`; they are pre-seeded before configuring with `FETCHCONTENT_FULLY_DISCONNECTED=ON`. No pip or model conversion is run. `plasmashot-aec --install` retries model installation and testing; `--check --force` retests without downloading. Add `--npu` only for the experimental backend. Failure does not disable ordinary capture. Nix uses fixed source/model hashes and checks the actual machine on first UI launch.

Performance results live in the user cache, bound to hashed machine identity, CPU features, available cores, backend/driver and component hashes. Explicit choices live separately in `plasmashot/aec.ini` under the user config directory; they survive machine migration. Old ambiguous remembered booleans become Auto; explicit `0`/`1` configuration keeps its meaning. Test input is a redistributable synthetic signal and never opens the microphone or speakers. See [AEC assets](resources/aec/README.md). This remains a release candidate until the real recording, speech-quality and long-duration acceptance gates pass.

If a device is missing or disconnects, PlasmaShot reports the error and keeps recording video; the failed source becomes silent while another source continues. Output devices and microphones are not automatically switched or reconnected during a recording. Window sources follow playback streams from the selected application process and its children, including streams created after recording starts; unrelated applications on the same output are excluded. Window capture waits silently when that application is not playing audio and never falls back to desktop audio. Applications that share one process/audio service across multiple windows (for example, browsers) cannot always be isolated per window. Matching uses process identity, not window title or application name. The source menu refreshes when opened; a closed window selection remains marked unavailable.

Stopping displays **Merging sound** while FFmpeg copies the video stream and adds AAC (MP4/MOV) or Opus (WebM/MKV). The video is not reencoded. Temporary float PCM files are stored with private permissions in a `.plasmashot-sound-*` directory next to the video (about 23 MB per minute per source). Successful merging removes these files. A failed merge preserves the original video and recoverable audio, and the error gives the recovery directory. Do not remove it until you have recovered any sound you need.

GSR sound synchronization requires `gpu-screen-recorder` with `-write-first-frame-ts` support. Sound-enabled requests reject conflicting `record_gsr_flags` options (`-a`, `-ac`, `-ab`, `-ffmpeg-audio-opts`, `-ffmpeg-opts`, `-write-first-frame-ts`); use the Sound row instead. With Sound off, existing custom audio flags retain their behavior.

For 60 fps, prefer hardware encoding:

```lua
hl.config({
    plugin = {
        plasmashot = {
            record_fps = 60,
            record_codec = "auto",
        },
    },
})
```

`auto` prefers H.264 for canvases up to 4096 pixels in both dimensions and HEVC for larger compositor recordings. For example, a 5204×3356 window tries HEVC NVENC/VAAPI first. All hardware candidates are probed at the actual output dimensions; if the preferred family fails, the other hardware family is tried before software H.264. Selecting `h264` or `h265` explicitly keeps that codec family, including its software fallback. For alpha-preserving window recordings, use `webm`/VP9, `mkv`/FFV1, APNG, or WebP; `mp4` is blocked by the overlay when `window_background = "transparent"`. MOV/HEVC alpha exists in Apple's ecosystem, but this Linux FFmpeg path does not currently encode that alpha profile, so transparent MOV is also blocked. WebP animation uses `libwebp_anim` in lossy mode at quality 75.

Normal compositor video recordings carry the captured frame’s monotonic timestamp through a NUT RGBA stream to FFmpeg. A slow encoder skips capture opportunities instead of accumulating repeated frames; elapsed time remains correct and audio uses the same first-frame clock. At stop, at most one terminal sample holds the last picture through the recording end. GIF, APNG intermediates, and WebP retain their existing animation timing.

The compositor recording path uses synchronous compositor readback. To avoid making Hyprland sluggish, window recordings are capped by `record_window_fps_limit` until the GPU-only encoder path lands. GIF, APNG, and WebP use the same compositor path for fullscreen and region captures, so keep area and FPS modest. For visible on-screen windows where 60 fps matters more than offscreen/occlusion-safe capture, set `record_window_backend = "gsr-visible"` and use a normal video format.

### Watermark options

| Option | Type | Default | Description |
| --- | --- | --- | --- |
| `watermark` | string | empty | Disabled when empty. Set to a PNG or JPG/JPEG path, or use built-in `activate-linux`, `hypercam2`, or `hyprcam2`. External SVG files are ignored; transparency is preserved for PNG. |
| `watermark_position` | string | `central` | Supports `up-left`, `up-middle`, `up-right`, `left-middle`, `central`, `right-middle`, `down-left`, `down-middle`, and `down-right`. Common aliases like `center`, `top-center`, and `right-meddle` are accepted. |
| `watermark_width` | string | `20%` | Watermark width. Use pixels like `320` / `320px`, or screenshot-width percent like `18%`. |
| `watermark_offset` | string | `0 0` | X/Y offset from the selected position. Vec2-like values such as `12 -8`, `2% -4%`, or `12px, -8px` are accepted. Percent X is relative to screenshot width; percent Y is relative to screenshot height. |

## OCR

PlasmaShot can recognize text in a screenshot and let you select it like a
document (macOS Live Text style) or copy all of it with one click. Recognition
runs in an external engine: PlasmaShot never links an OCR library and keeps
working when no engine is installed. OCR is off by default.

The editor locally tightens word boxes to visible ink for every positioned OCR
engine, including lines with estimated character widths. It preserves recognized
text and confidence, supports perspective and vertical lines, and keeps input
boxes when the pixels are ambiguous. See [Word box refinement](docs/ocr.md#word-box-refinement)
for the method and limits. The OCR service requires no changes.

### Quick start

```lua
hl.config({ plugin = { plasmashot = {
    ocr_mode = "text_layer",    -- or "capture", "both", "off"
    ocr_engine = "tesseract",   -- or "paddleocr", "command"
    ocr_languages = "eng+chi_sim",
} } })
hl.bind("SUPER + CTRL + s", hl.plugin.plasmashot.open_editor)
```

Take a screenshot into the annotation editor and click **Live text (O)** or press
**O**. While the engine runs, a light sweeps across the image; recognized text is
then outlined.

| `ocr_mode` | Editor button |
| --- | --- |
| `off` (default) | Hidden. |
| `capture` | One click recognizes the whole image and copies all text. |
| `text_layer` | Toggles the selectable text layer. |
| `both` | Same as `text_layer`. |

In the text layer, drag to select, double-click for a word, triple-click for a
line, **Ctrl+A** selects all and **Ctrl+C** copies. The context menu offers
**Copy**, **Copy text** and **Select all**. **O** or **Esc** returns to the
drawing tools. OCR reads the original image at physical resolution without
annotations, never changes the image, history or saved output, and caches the
result until the image changes. The tool is hidden in blocking
`plasmashot-shot` sessions.

### Engines

| Engine | Setup | Text positions |
| --- | --- | --- |
| Tesseract | Install `tesseract` and the tessdata packages for `ocr_languages`, e.g. `tesseract-data-eng`, `tesseract-data-chi_sim`. | Lines and words |
| PaddleOCR CLI | Install PaddleOCR 3.x on `PATH`. Its installed model sets the language. The model loads on every run, so raise `ocr_timeout` if needed. | Lines and words |
| PaddleOCR HTTP API | Set `ocr_api_url` (and `ocr_api_key` if the service needs one). Needs `curl`. | Lines, plus words when the service returns them |
| Command | `ocr_engine = "command"`, `ocr_command` with `{image}`; `ocr_output = "text"` or `"json"`. No shell is evaluated. | Only with `json` |

#### PaddleOCR HTTP API

A resident service avoids reloading the model for every click:

```lua
hl.config({ plugin = { plasmashot = {
    ocr_engine = "paddleocr",
    ocr_api_url = "http://ocr.example.lan:8008/ocr",
    ocr_api_key = "",   -- optional; stored in the config in plain text
} } })
```

Two wire formats are detected automatically, with no extra setting:

- **Simple PP-OCR servers**: multipart field `file`; response
  `results[{text, confidence, box}]`, optionally with per-line `words` or flat
  `text_word`/`text_word_boxes` arrays of equal length. `words` takes precedence
  when present. Native word boxes accept polygons or `[x0,y0,x1,y1]` rectangles;
  whitespace tokens are skipped and may have `null` boxes. Neighbouring CJK
  boxes may overlap. Invalid word metadata keeps the line and emits a warning.
- **Official PaddleX / AI Studio serving**: base64 JSON request; response
  `result.ocrResults[].prunedResult` with `rec_texts`/`rec_polys` and, when
  available, `text_word`/`text_word_boxes`.

PlasmaShot always asks for word boxes (`return_word_box=true` or
`returnWordBox: true`). A service that rejects the parameter is retried once
without it and used with line boxes only. The URL, key and request body are
passed to `curl` on stdin, never on the command line, and are redacted from
errors.

#### Custom command (JSON Lines)

With `ocr_output = "json"`, the command prints one JSON object per line. `words`
is optional; each word takes `poly` or `box` (`[x1,y1,x2,y2]`):

```json
{"text":"中文 OCR","poly":[[10,70],[200,70],[200,95],[10,95]],"conf":0.98,"words":[{"text":"中","box":[10,70,40,95]},{"text":"文","box":[40,70,70,95]},{"text":"OCR","box":[90,70,200,95]}]}
```

Coordinates are physical image pixels. Lines whose words do not match their text
keep the line and drop only its word boxes. `ocr_output = "text"` copies plain
stdout; the text layer then falls back to copy-all and says so once.

### Selection accuracy

With word or character boxes, selection edges follow the real glyph positions.
Without them (line boxes only), characters are placed proportionally inside the
line, counting a Latin character as half the width of a CJK character. Each
line falls back independently, so mixed responses work.

### Copied text

Copied text is reflowed for reading rather than copied one row per line:

- A larger vertical gap between rows starts a new paragraph (blank line).
- Inside a paragraph, wrapped rows are joined (a space only between Latin
  words); a row that is clearly shorter than the paragraph keeps its line break.
- List items (`-`, `•`, `1.`, `a.`, `(1)`, `①`, `一、`, `[ ]`), indentation
  changes and rows after a trailing colon always start a new line.
- Monospace, symbol-rich text is treated as code: every line and its
  indentation are kept.

### Cache and probe

The detected API format and "this service does not return word boxes" are
cached per URL in `~/.cache/plasmashot/ocr-api-format.json` (only a hash of the
URL is stored). The word-box decision expires after 24 hours, so an upgraded
service is picked up automatically. To re-test immediately:

```sh
plasmashot-ocr probe                 # endpoint, key and timeout from hyprctl
plasmashot-ocr cache show
plasmashot-ocr cache clear [--url URL]
```

`probe` runs a built-in sample against the configured service and prints the
format, whether word boxes are returned, line and word counts and latency, then
refreshes the cache. A key can be given with `--key-file` (an owner-only file);
keys are never printed.

### Pipelines

`plasmashot-shot` prints a screenshot as PNG, so any OCR tool can be chained
without the editor (see [Shell pipelines](#shell-pipelines)):

```sh
plasmashot-shot | tesseract stdin stdout -l eng+chi_sim | wl-copy
```

Set `PLASMASHOT_REDUCED_MOTION=1` or `QT_ANIMATIONS_DISABLED=1` to make the OCR
animations instant. Full format details and limits are in
[docs/ocr.md](docs/ocr.md).

## Development

Tests are retained but disabled by default. Hyprpm and Nix builds explicitly disable them and do not run CTest. Enable them with `-DBUILD_TESTING=ON` when running the suite manually.

Useful commands:

```sh
cmake -S . -B build-cmake -DCMAKE_BUILD_TYPE=Debug -DBUILD_TESTING=ON
cmake --build build-cmake
ctest --test-dir build-cmake --output-on-failure
./build-cmake/plasmashot-ui --help
```

Temporary compositor artifacts and thumbnail/clipboard scratch files are written under a per-user private runtime directory such as `/dev/shm/plasmashot-$UID` when available, with `/tmp/plasmashot-$UID` as fallback. The directory is forced to `0700`, scratch files are written as owner-only files, and compositor artifact files are removed by the helper after loading.

## Notes

- The repository includes a root [`hyprpm.toml`](hyprpm.toml) manifest, which is expected by `hyprpm`.
- `window_background = "real"` uses compositor-captured real background data when available and falls back to reconstructing from the frozen desktop snapshot. When the compositor cannot provide an independent blurred background, a notification identifies the fallback. Window recordings use a solid background in that case.
- Recording applies window decoration cropping and solid/follow-system backgrounds in the compositor-side path. Since plugin-side recording cannot query the helper's Qt palette, `window_background = "follow-system"` uses the same light fallback color as the screenshot helper. `record_solid_alpha = true` lets follow-system/white/black window recordings keep transparent pixels outside the window content when the selected format/codec supports alpha. `window_background = "real"` uses live compositor background data for window recordings and is treated as opaque for recording-format validation. Transparent output requires an alpha-capable format such as `webm`/VP9 or `mkv`/FFV1; MP4/MOV H.264/H.265 output is intentionally rejected for transparent recordings.
- Do not run `hyprpm update` or reload the plugin while an active screenshot overlay is being used.

To verify application audio isolation against a running PipeWire server, run `python3 tests/audio_application_live_test.py build-codex/plasmashot-ui`. This creates private test outputs without changing the default output, and checks multiple streams, subprocess matching, late playback and live metering.

AEC integration test: `python3 tests/audio_echo_live_test.py build-codex/plasmashot-ui` uses private synthetic playback/microphone nodes to check echo suppression, double talk, unmodified defaults and node cleanup.

## AI-powered maintenance

This repository uses AI-powered automated maintenance, shared with the maintainer's other
Hyprland plugins and the [Hyprland fork](https://github.com/gfhdhytghd/Hyprland). An agent
checks new issues, pull requests and comments every two hours (replies and reviews within
about ten minutes), so your [issues](https://github.com/0ekk/plasmashot/issues) and
[pull requests](https://github.com/0ekk/plasmashot/pulls) will usually be handled or
receive a response within three hours. Human maintainers periodically review the project and
its changes to ensure code quality.

The agent may reply, review, request changes, fix reproducible bugs, merge contributor pull
requests, and push to the long-lived branches (`master`, `hyprland-master`, `omarchy-
marketplace`) and keep them in sync. Before anything is merged or pushed, the change is
built and tested in a sandbox against the exact Hyprland revision each branch targets,
loaded into a private headless compositor, and reviewed independently. Larger changes (hooks
or ABI, config semantics, Hyprland pin bumps, packaging) are opened as a pull request for
the maintainer instead. Releases, tags and marketplace submissions stay manual.

If you want a human to look at something, say so in the issue or pull request; the agent
then steps back and briefs the maintainer. The pipeline is documented in
[hymission/maintenance](https://github.com/gfhdhytghd/hymission/tree/master/maintenance).
