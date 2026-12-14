# Rename the project to PlasmaShot

## Request

On 2026-12-10 the user asked to rename the project to plasmashot and to replace the old name everywhere, without omissions.

## Decisions

- **Scope:** the whole repository, including the Hyprland plugin and its helpers, not only the Plasma edition (user's choice).
- **Compatibility:** a clean break (user's choice). There is no migration code, no package `replaces` or `conflicts`, and the old settings paths are not read. Existing users lose their settings unless they copy them; the maintainer's machine was migrated by hand.
- **Upstream:** one attribution line under the README title links the upstream project. Everything else was replaced, including recorded logs under `docs/validation` and `docs/performance` and the links in the inherited changelog (user's choice).
- **Display name:** PlasmaShot. Identifiers use `plasmashot`, `PLASMASHOT`, and `Plasmashot` inside camelCase names.
- **One-to-one replacement:** every case form of the old name was replaced literally. The new name did not occur anywhere before, so the replacement cannot merge two names. The first build (0.7.0-41) therefore kept the Plasma edition suffix everywhere (`plasmashot-plasma`, `plasmashot_plasma_effect`).
- **Plasma names without the suffix:** the user then asked for plain `plasmashot`, so 0.7.0-42 drops the suffix from every name a user sees: package, command and settings file `plasmashot`, effect `plasmashot_effect`, versioned effect directory `/usr/lib/plasmashot/`, license directory `plasmashot`, and `PLASMASHOT_EDITOR_PATH`. Internal CMake target names keep the `plasmashot-plasma` prefix. Both editions can be configured in one build, the Hyprland plugin target is already called `plasmashot`, and six other Plasma targets would take the names of Hyprland targets (blur, HDR, media, scroll, test and window helpers). The application target sets `OUTPUT_NAME plasmashot` instead. The application ID `org.plasmashot.Plasma` and the D-Bus names are unchanged. Both editions' install rules use `share/licenses/plasmashot`; they install the same license files.
- **Test prefix:** the two-letter prefix derived from the old name (Wayland socket names, temporary directories, test environment variables, PipeWire test nodes, fixture window titles, the HDR test output name) became `ps` / `PS`. The vendored KWin headers were not touched.
- **Repository URLs:** links now point at `https://github.com/0ekk/plasmashot` and `https://0ekk.github.io/plasmashot/`. The owner renamed the GitHub repository to `0ekk/plasmashot` on 2026-12-10, so the repository links resolve. The Pages links resolve once Pages is enabled. Issue and release links in the inherited changelog keep their upstream numbers and tags, which do not exist in this repository.
- **Not changed:** git history. The owner renamed the GitHub repository and the local checkout directory on 2026-12-10, after the rename commit.

## Impact

All of these are breaking changes:

- **Plasma:** package `plasmashot`, command `/usr/bin/plasmashot`, KWin effect `plasmashot_effect`, D-Bus interface `org.plasmashot.Plasma1` at `/org/plasmashot/Plasma`, desktop entry `org.plasmashot.Plasma.desktop`, settings `~/.config/plasmashot.ini`. Shared editor settings live in `~/.config/plasmashot/`, data in `~/.local/share/plasmashot/`, cache in `~/.cache/plasmashot/`. Application shortcuts must be assigned again.
- **Hyprland:** configuration namespace `plugin:plasmashot`, Lua dispatchers `hl.plugin.plasmashot.*`, helpers `plasmashot-ui`, `plasmashot-shot` and `plasmashot-ocr`, and the hyprpm, Nix and omarchy package name `plasmashot`. Users must update their Hyprland configuration.
- **Build and tests:** CMake options and cache variables are `PLASMASHOT_*`. Existing build directories must be reconfigured, because cache entries under the old names are ignored. The OpenCV FetchContent name is `plasmashot_opencv` (`FETCHCONTENT_SOURCE_DIR_PLASMASHOT_OPENCV`). The libultrahdr patch reads `PLASMASHOT_BUILD_HEIF` and `PLASMASHOT_LIBHEIF_URL`. Runtime and test environment variables are `PLASMASHOT_*` and `PS_*`, and the C++ namespace is `plasmashot::`.
- **Translations:** catalog keys that contain the product name changed, so the embedded catalog was regenerated (the key order changed).

## Verification

- **Leftover scan:** a case-insensitive search for the old name across all tracked and untracked files matches only the README attribution line. No file or directory name contains it. Outside the vendored KWin headers, no identifier keeps the two-letter prefix.
- **Generated files:** `translations/generate_catalog.py --check` and `docs/changelog/build.py --check` pass.
- **Release 0.7.0-41 (local only, with the edition suffix):** source archive sha256 `1bb2464c6b0a419f1b071b717201b8cef95f2fc2458bdd7c4f96c6f660ab88a2`, package sha256 `0799b164cc7b588494294e01c1e68e01b44fca3914676d3e5514095c11de8cae`.
  - The KWin 6.8.4 suite passed 102/102 (172.23 s) on the installed package payload. namcap reports only the known `xdg-utils` warning.
  - The KWin 6.8.3 compatibility matrix passed 69/69 (132.02 s) on the staged build.
  - The Hyprland suite gave 92 outcomes identical to 0.7.0-40: 83 passed, 4 timeouts, 4 skipped, 1 failed. All 92 outcomes are unchanged from 0.7.0-40 in the offline sandbox.
- **HDR test compositor:** rebuilt for both KWin versions, because its socket, output and marker names changed. The downloaded KWin 6.8.4 source matched the sha256 recorded in Arch Linux's `kwin` 6.8.4-1 PKGBUILD.
- **Validation findings:**
  - Prepatched libultrahdr trees still read the old option name, so HEIF was silently disabled. They were rebuilt from the pristine archive with the current patch, and libheif was re-extracted.
  - The validation roots and the host still carried the earlier effect, so test KWin sessions loaded two effects. The first 6.8.4 run failed `plasma-installed-ocr` because of this. The sandboxes now expose only the tested package's effect directory, which matches a system where the earlier package was removed first.
  - Stale build outputs with the old names were deleted.
- **Not run:** the same-ABI private upgrade test. It needs two releases of one package. The installed-package gates and the host installation cover loading the renamed package.
- **Host, 0.7.0-41:** installed `plasmashot-plasma` 0.7.0-41 (23 files, 0 altered). The earlier effect was unloaded, `plasmashot_plasma_effect` was loaded in the same KWin process, and `Start` was verified on `org.plasmashot.Plasma1`. Only then was the earlier package removed. Settings and data were moved to the new paths.
- **Release 0.7.0-42 (plain names):** source archive sha256 `dab244ac207ff4b38f93c41c6191f225bca2b4ed2b485afef18b3620810069b9`, package sha256 `d33cdae7ecad11b4bfb5ac45af97e6e65cb23edaf4cd8b25ead3aca339ca7215`.
  - The KWin 6.8.4 suite passed 102/102 (172.99 s) on the installed package payload. namcap reports only the known `xdg-utils` warning.
  - The KWin 6.8.3 compatibility matrix passed 69/69 (134.53 s). The staged install contains `/usr/bin/plasmashot`, `plasmashot_effect.so`, the desktop entry and `share/licenses/plasmashot`.
  - The Hyprland suite gave the same 92 outcomes as 0.7.0-40.
  - Stale `plasmashot_plasma_effect` and `plasmashot-plasma` outputs were deleted from the build directories first, so test sessions could not load the 0.7.0-41 effect.
- **Host, 0.7.0-42:** the first `pacman -U` was refused because 0.7.0-41 owns the same desktop entry, and pacman rolled the transaction back. The installer then unloaded `plasmashot_plasma_effect`, removed `plasmashot-plasma`, installed `plasmashot` 0.7.0-42 (23 files, 0 altered), checked the payload against the tested one, loaded `plasmashot_effect` in the same KWin process and verified `Start`. On any failure it would reinstall 0.7.0-41 and reload its effect. `~/.config/plasmashot-plasma.ini` became `~/.config/plasmashot.ini`.
