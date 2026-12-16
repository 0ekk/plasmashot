# Plasma Wayland package

The same PKGBUILD is published as [`plasmashot` on the AUR](https://aur.archlinux.org/packages/plasmashot). To build it from this checkout, run these commands on Arch Linux with `base-devel` installed. The effect uses private KWin interfaces; build it against a reviewed SDK (6.8.3 or 6.8.4). A binary built for one cannot be loaded by the other.

```sh
cd packaging/plasmashot
makepkg --cleanbuild -s
```

`makepkg` downloads the tagged release source from GitHub and verifies the recorded SHA-256 for it, the two pinned codec archives and the OpenCV source used for scrolling screenshots before building. Once the archives are cached, the build works offline.

To build this checkout instead, including unreleased changes and new source files:

```sh
cd packaging/plasmashot
bash source-archive.sh
updpkgsums
makepkg --cleanbuild -s
```

`source-archive.sh` writes `plasmashot-$pkgver.tar.gz` from the build inputs in this checkout. It normalizes file order, timestamps and ownership. `makepkg` uses that file instead of downloading the tag, so `updpkgsums` (from `pacman-contrib`) must first record its checksum. Do not commit that checksum: the PKGBUILD's checksum belongs to the tagged release. Package maintainers regenerate `.SRCINFO` with `makepkg --printsrcinfo` after updating the PKGBUILD.

Install the resulting `plasmashot` package with `pacman -U`. Launch PlasmaShot from the applications menu or with **Alt+Shift+A**. Change its global shortcuts under **PlasmaShot** in KDE System Settings → Keyboard → Shortcuts, and the editor's keys with **Configure Shortcuts…** in its right-click menu in the application launcher.

### Rolling KWin upgrades

Starting with `0.7.0-6`, the Arch runtime dependency is `kwin`, without a version pin. To migrate from `0.7.0-5` or earlier, install the new PlasmaShot package with `pacman -U` **before** `pacman -Syu`. Finish the full system upgrade normally; do not skip dependencies or hold back KWin. After upgrading KWin itself, start a session using the updated compositor to use the corresponding native effect. Do not unload a working effect from the old session to try to load one built for the new KWin.

If a future KWin version arrives before PlasmaShot supports it, the system can still upgrade. KWin checks the exact plugin interface ID before loading the effect. Capture stays unavailable until a matching, reviewed build is installed; the application does not switch to an unguarded screenshot backend. There is no privilege-requiring build hook or automatic change to desktop settings.

### Load an update without signing out

## Build for an unreviewed KWin

When Arch ships a KWin version that no PlasmaShot release has reviewed yet, the build stops with `Unreviewed KWin SDK`. To build anyway at your own risk, run this in a clone of the AUR repository or in this directory:

```sh
PLASMASHOT_ALLOW_UNREVIEWED_KWIN=1 makepkg --cleanbuild -si
```

The effect then uses private KWin interfaces that nobody has checked for that version. Capture can fail, show windows that should be excluded, or crash KWin. Replace the package with a release that lists your KWin version once one exists. A binary built this way still loads only into the exact KWin version it was built against.

## Publish a release on the AUR

1. Raise `pkgver` (and the other version strings), reset `pkgrel=1`, test, commit and push `master`.
2. Create and push a signed tag: `git tag -s v$pkgver`, then `git push origin v$pkgver`. Publish its release notes with `gh release create v$pkgver --verify-tag --title "PlasmaShot $pkgver" --notes-file NOTES.md`.
3. In an empty directory, run `updpkgsums` on a copy of the PKGBUILD so it downloads the tag archive, and copy the new checksum into this PKGBUILD.
4. Regenerate `.SRCINFO` with `makepkg --printsrcinfo > .SRCINFO`, then commit and push both files.
5. Copy `PKGBUILD` and `.SRCINFO` into a clone of `ssh://aur@aur.archlinux.org/plasmashot.git`, commit and push its `master` branch.

For a packaging-only fix, raise `pkgrel` and skip the tag.

Release `0.8.2-2` rebuilds 0.8.2 against x265 4.4. An installed build linked to the previous x265 cannot start after Arch's x265 4.4 upgrade (`libx265.so.217: cannot open shared object file`). The source is unchanged; upgrade and reload the effect as usual.

Release `0.8.2-1` lets you select and copy text in desktop pins; see [Plasma OCR](../../docs/ocr.md#plasma-wayland). The editor and the effect change: finish any open capture, close pins and result cards, upgrade the package, and reload the effect using the commands below on the same KWin version.

Release `0.8.1-1` lets you [build against an unreviewed KWin](#build-for-an-unreviewed-kwin) at your own risk. The editor and effect code is unchanged from `0.8.0-1`; the upgrade reloads the effect as usual.

Release `0.8.0-1` is the first release built from a GitHub tag. Its code is the same as `0.7.0-47`; only the version changes. The KWin effect's code is unchanged from `0.7.0-42`: finish or cancel any open capture and install the package.

Release `0.7.0-47` adds a window for the editor's keys. Open it with **More → Shortcuts** in the editor, where it opens inside the preview and keeps the capture, with **Configure Shortcuts…** in PlasmaShot's right-click menu in the application launcher, or with `plasmashot --shortcuts`. Its **Global Shortcuts…** button opens PlasmaShot's page in System Settings. The KWin effect's code is unchanged from `-42`: finish or cancel any open capture and install the package.

Release `0.7.0-44` registers PlasmaShot's global shortcuts with KDE. **Alt+Shift+A** opens the picker; if another application already uses that key, remove it there. Run `kbuildsycoca6` once if the PlasmaShot shortcuts do not appear after installing. **Capture Region Without Editing**, **Capture Window Without Editing** and **Capture Display Without Editing** have no default keys; assign them under **PlasmaShot** in System Settings → Keyboard → Shortcuts. In the editor, **Ctrl+C** copies the image (or the selected recognized text) and **Ctrl+S** saves it. The editor's keys can be changed in a `[Shortcuts]` group in `~/.config/plasmashot/editor.ini`, as described in the [README](../../README.md#kde-plasma-6-wayland-on-arch-linux). The KWin effect's code is unchanged from `-42`: finish or cancel any open capture and install the package.

Release `0.7.0-42` renames the project to PlasmaShot. The package, command, KWin effect, D-Bus service, desktop entry, settings files and environment variables all use the new name, and nothing is migrated. Uninstall the earlier package, then install this one; both packages can be installed side by side, but only one effect should be loaded. Unload the earlier effect in KDE System Settings → Desktop Effects (or sign out), and load **PlasmaShot**. Copy any settings into `~/.config/plasmashot.ini` and `~/.config/plasmashot/` yourself, and assign the application shortcut again.

Release `0.7.0-40` stops copying recognized text when a selection ends. Right-click the selected text and choose **Copy**; the same menu offers **Copy text** and **Select all**, and **Ctrl+C** still copies the selection. The KWin effect is unchanged from `-39`: finish or cancel any open capture and install the package.

Release `0.7.0-39` shows the pointer's desktop coordinates beside it while you select a region, and the selection size while you drag. `selection_guides=false` hides the label together with the guides. The KWin effect's code is unchanged from `-38`: finish or cancel any open capture and install the package.

Release `0.7.0-38` shows the editor's toolbar and **More** actions as icons. Hover over one to see its name. **Pin** moves from **More** to the toolbar, next to **Save** and **Copy**. **More** lists **Save As**, **Scroll**, **Record**, **Adjust** and **Finish** before **Clear**, **Fit** and **Reselect**. The KWin effect is unchanged from `-37`: finish or cancel any open capture and install the package. The next capture uses the new toolbar.

Release `0.7.0-24` adds **More → Record** for a selected display, region or window. Choose a format, optional audio and countdown, then choose **Start**. **Stop** saves the finished file. Set `record_save_dir` under `[Capture]` in `~/.config/plasmashot.ini` to choose the destination. The package uses FFmpeg for video and animation encoding and libpulse for system and microphone audio. When upgrading from `-23` on the same KWin version, finish any capture and close pins and result cards before reloading the effect.

Release `0.7.0-23` adds **More → Scroll** for a region or window. Scroll over the application, then choose **Finish** to return the stitched image to the editor. Choose **Cancel** to recover the original selection and its annotations. When upgrading from `-22` on the same KWin version, finish the current capture and close pins and result cards before reloading the effect.

The `0.7.0-22` update adds native HDR preview on supported outputs. In the `[Capture]` section, set `hdr_save_sdr=true` to save a same-name SDR PNG alongside the HEIC. `hdr_clipboard_format` and `hdr_drag_format` each accept `heic` or `sdr`. Set `screenshot_mode=sdr` to default to PNG and `show_hdr_control=false` to hide the format selector. When upgrading from `-21` on the same KWin version, finish the capture and close any pins and result cards before reloading the effect.

Release `0.7.0-21` adds **More → Finish** and the **Enter** shortcut for the configured save and clipboard actions. Set the output folder, filename, notification templates, watermark and cursor in `[Capture]` in `~/.config/plasmashot.ini`. After upgrading from `-20` on the same KWin version, close open captures, pins and result cards before reloading the effect.

Release `0.7.0-20` adds result thumbnails after **Save** and **Copy**, and a notification after a successful save. Right-click a saved thumbnail to show the file in its folder, or drag it into another application. Swipe right to dismiss it. Reload the effect after finishing the current edit and any work with open pins or thumbnails. Reloading closes those windows.

Release `0.7.0-19` adds **More → Pin** (shortcut **P**). A pin keeps the annotated image on the desktop without writing a file or changing the clipboard. Multiple pins can be moved and zoomed independently; captures omit them and locking closes them. When upgrading from `-18` on the same KWin version, finish any open capture before reloading the effect.

Release `0.7.0-18` adds **Options → All displays** and **Options → Each display** on multi-monitor desktops. The first opens one image with transparent gaps. The second edits the selected screen, copies that screen on **Copy**, and saves all screens together in a new folder on **Save**. Each output with an available HDR source can be saved as HEIC. When upgrading from `-17` on the same KWin version, finish the current capture and reload the effect as described below.

Release `0.7.0-17` adds window capture. Click a window, scroll to another window in stacking order, drag a region or click the desktop to capture the display. The picker’s **Options** menu controls background, border and shadow for this capture. Use the effect reload commands below after upgrading from `-16` on the same KWin version and finishing any open capture.

Release `0.7.0-16` adds **More → Adjust**. Drag an edge or corner on the frozen display and release to apply, or press **Esc** to return to the same edit. Annotations stay anchored to the captured image. When upgrading from `-15` on a matching KWin version, the next capture opens the updated editor.

Release `0.7.0-15` adds monitor-edge crosshair guides and a **Display (F)** action on each picker. Both use the frozen frames of the current capture. Upgrading from `-14` on a matching KWin version activates them on the next capture.

Release `0.7.0-14` adds drag-to-copy in the ordinary preview. In Select (**V**), drag recognized characters and release to copy. Roll the wheel over a rectangle or arrow to change its size. **Ctrl+wheel** zooms the preview. When upgrading from `-13` on the same KWin version, the next capture uses the updated editor.

Release `0.7.0-13` adds **Live text (O)** and changes the effect to publish recognized text. Install the optional Tesseract engine and the language data (`tesseract-data-eng` and `tesseract-data-chi_sim` for the default pair). Finish any open capture, upgrade the package, and reload the effect using the commands below on the same KWin version. No shortcut changes or Hyprland configuration are needed. See [Plasma OCR](../../docs/ocr.md#plasma-wayland) for controls and configuration.

Release `0.7.0-12` adds **Width** to the compact toolbar. Set the next stroke's width there, or press **V**, click an existing stroke and adjust its width. When upgrading from `-11` on the same KWin version, finish the current capture and install the package. The next capture uses the updated editor. When upgrading directly from `-10`, also reload the effect as described below to activate the `-11` clipboard fix.

Release `0.7.0-11` changes the editor and the effect. The picker follows Plasma's per-display scale when the session also sets `QT_SCALE_FACTOR`. The effect releases the previous screenshot when KWin replaces its clipboard data source. After updating from `-10` on the same KWin version, use the effect reload commands below to activate the clipboard fix.

The `0.7.0-10` editor opens with the Select tool active. Drag an unmarked part of the screenshot to move the preview and toolbar together. After drawing, press **V** to return to Select. The preview retains its fine outline and transparent surroundings. Copied and saved images contain only the crop and its annotations.

For KWin 6.8.4, releases `0.7.0-6` through `0.7.0-10` contain identical effect binaries. For an upgrade within that range, finish or cancel any open capture and install the package. The next capture opens the updated editor. The same procedure applies to the earlier editor-only upgrade from `0.7.0-4` to `0.7.0-5` on its matching KWin version.

For updates that **do** change the effect: starting with `0.7.0-4`, the package installs each release's effect at a distinct path. After upgrading **PlasmaShot only** on the same supported KWin version, finish or cancel any open screenshot first, and close any desktop pins you no longer need. Unloading the effect discards the current edit and closes all pins. Run the following as your desktop user, **not** with `sudo`:

```sh
qdbus6 org.kde.KWin /Effects org.kde.kwin.Effects.unloadEffect plasmashot_effect &&
qdbus6 org.kde.KWin /Effects org.kde.kwin.Effects.loadEffect plasmashot_effect
```

The load should print `true`. On first installation run just the second command if you want to activate capture immediately. These explicit actions affect only PlasmaShot in the current session; they are not package hooks and do not change your saved effects settings. Do not run them for an effect you want to keep disabled. Reinstalling different binaries under the same package version and release does not give them distinct paths: bump `pkgrel` for new builds. If **KWin itself** has changed ABI, use a matching build and a session running the new compositor instead.
