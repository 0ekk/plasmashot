# AUR release

## Request

On 2026-12-14 the user asked to publish the Plasma package on the Arch User Repository (AUR). The user chose these options:

- Version **0.8.0**, tagged as `v0.8.0`.
- Only the stable `plasmashot` package, without a `plasmashot-git` package.
- The Git commit identity (name and email) as the PKGBUILD maintainer line.

The user had no AUR account yet.

## Decisions

- **Version 0.8.0, pkgrel 1:** every local build so far was `0.7.0-N`, and source changes were released by raising `pkgrel`. Arch reserves `pkgrel` for packaging changes, and the AUR source must be an immutable upstream release. 0.8.0 is the first tagged PlasmaShot release. It sorts above the installed `0.7.0-47`, so `pacman` treats the change as an upgrade. The CMake project, the Hyprland plugin metadata, `manifest.json` and `nix/package.nix` carry the same version, because the tag covers the whole repository.
- **Source from the tag:** the first source entry is `$pkgname-$pkgver.tar.gz::$url/archive/refs/tags/v$pkgver.tar.gz`. GitHub names the archive's top directory `plasmashot-$pkgver`, which `prepare` and `build` already use. The archive holds the whole repository. The build still selects only the Plasma edition (`PLASMASHOT_BUILD_HYPRLAND=OFF`). The checksum of a tag archive cannot be committed in the tagged commit itself, so a commit after the tag records it. The AUR receives that PKGBUILD and its `.SRCINFO`.
- **Building a checkout:** `source-archive.sh` still packages the checkout under the same file name. `makepkg` prefers an existing file over the download, so a local build records its own checksum with `updpkgsums`, and that checksum is not committed. The script now reads `pkgver` from the PKGBUILD instead of hard-coding the archive name.
- **Licenses:** the package statically includes OpenCV and libultrahdr (Apache-2.0), libheif (LGPL-3.0-or-later) and Material Symbols icons (Apache-2.0), so `license` lists `GPL-3.0-only`, `Apache-2.0` and `LGPL-3.0-or-later`. The license texts were already installed.
- **No `-git` package:** each AUR release is a tested tag.
- **KWin versions:** the effect builds only against reviewed KWin SDKs (currently 6.8.3 and 6.8.4; Arch `extra` has 6.8.4). When Arch moves to a newer KWin, the AUR build fails until a release adds that SDK. This follows the existing policy of not pinning `kwin` for users.
- **Unreviewed KWin opt-in:** asked whether PlasmaShot could be decoupled from the KWin version, the user chose an at-your-own-risk switch over building unreviewed SDKs by default, a ScreenShot2 SDR fallback, or no change. A binary cannot be decoupled: KWin 6.8.4's effect loader (`src/effect/effectloader.cpp:299`) refuses an effect whose IID differs, and the IID ends with `KWIN_PLUGIN_VERSION_STRING`. ScreenShot2 in 6.8.4 delivers only 8-bit images, and the capture design forbids falling back to a stock screenshot. `cmake/PlasmaKWin.cmake` therefore still rejects an unreviewed SDK. With `PLASMASHOT_ALLOW_UNREVIEWED_KWIN=1` in the environment, it builds with a warning that names the risk. The variable is read from the environment so that `makepkg` passes it through without a PKGBUILD change. The `static_assert` that the compiler's headers match the SDK CMake found still applies. The copied private headers in `src/plasma/kwin-6.8.3/` are not checked against an unreviewed version; a layout change there is one of the accepted risks.
- **Account:** publishing needs the user's own AUR account and SSH key. Registration and key upload happen in the AUR web interface. The push uses a dedicated key configured for `aur.archlinux.org` in `~/.ssh/config`.
- **Release notes:** the user noticed that the README still called PlasmaShot Hyprland-only. Checking the other descriptions showed that the changelog site `https://0ekk.github.io/plasmashot/` returned 404 and had never been deployed, although the README and the hyprpm post-install message linked to it. Its 17 releases were upstream HyprCapture's: `gfhdhytghd/HyprCapture` publishes `v0.7.0-v0.57.2` at the same `published_at`, while `0ekk/plasmashot` had no GitHub Release, so every release link on the page was broken. Rewording it alone would not help. The user chose GitHub Releases over reviving the site or only rewording it. `docs/changelog/`, `docs/index.html` and `.github/workflows/pages.yml` are removed. The README and the hyprpm message link to this repository's Releases, and the README also links to HyprCapture's releases for history up to 0.7.0. Each release publishes its notes with `gh release create`. The GitHub repository description now names both editions.

## Impact

- `packaging/plasmashot/PKGBUILD`: maintainer line, `pkgver=0.8.0`, `pkgrel=1`, license list and download source. `.SRCINFO` is regenerated.
- `packaging/plasmashot/source-archive.sh` takes the version from the PKGBUILD.
- `packaging/plasmashot/README.md` describes building the tagged release and building a checkout.
- Version strings in `CMakeLists.txt`, `src/plugin/main.cpp`, `manifest.json` and `nix/package.nix` become 0.8.0.
- The 0.8.0 release itself created no GitHub Release; see **Release notes** below.

## Implementation record

- **Before tagging (local archive):** KWin 6.8.3 compatibility 69/69 (135.61 sec), KWin 6.8.4 release suite 102/102 (178.47 sec), namcap reports only the known `xdg-utils` warning, and all 92 Hyprland outcomes match 0.7.0-44.
- **Tag:** `v0.8.0` is a GPG-signed tag on the merge commit in `master`. GitHub's archive of the tag has SHA-256 `a224d9b71310832961ec089166300f6f823e9f54b730548929de77b8e59dfb9e`. Its 626 files include all 159 tested build inputs, byte for byte. In an empty directory, `makepkg --verifysource` downloaded all four sources and verified them.
- **Package from the tag archive:** `makepkg --cleanbuild` from that archive, then the KWin 6.8.4 release suite: 102/102 (179.66 sec). namcap reports only `xdg-utils`. Package SHA-256 `7cf663dc7d75368e1a0e09151c4b70be84f6f016258b4a6e3f3c77cb54ae5ba7`.
- **Host:** upgraded from 0.7.0-47 to 0.8.0-1 (25 files, 0 altered). The effect reloaded, `Start` answered, and Alt+Shift+A still belongs to PlasmaShot.
- **Not tested:** a clean-chroot build (`devtools` is not installed), so missing `makedepends` would only show on a system without them.
- **AUR:** a signed commit with `PKGBUILD` and `.SRCINFO` was pushed to `ssh://aur@aur.archlinux.org/plasmashot.git` (`master`). The package page shows `plasmashot 0.8.0-1`, first submitted 2026-12-14 08:59 UTC. Right after the push, the AUR RPC interface (used by AUR helpers) still returned no results.
- **Unreviewed KWin opt-in:** `tests/build_dependencies_test.py` configures `cmake/PlasmaKWin.cmake` with fake KWin SDKs. 6.8.3 and 6.8.4 build with or without the variable. 6.8.5 and 6.9.0 are rejected without it and with `PLASMASHOT_ALLOW_UNREVIEWED_KWIN=yes`, and build with a warning when it is `1`. The test passed and, run against the previous gate, failed. A probe PKGBUILD showed that `makepkg` passes the variable to `build()`. Not tested: a real build against an unreviewed KWin, because none exists yet.
- **0.8.1 before tagging (local archive):** KWin 6.8.3 compatibility 69/69 (136.04 sec), KWin 6.8.4 release suite 102/102 (180.59 sec) including `build-dependencies`, namcap reports only `xdg-utils`, and all 92 Hyprland outcomes match 0.8.0.
- **0.8.1 from the tag:** GitHub's archive of the signed tag `v0.8.1` has SHA-256 `c5551f288138c02aee2b3529afdc5e9fc2752f201915a99c4d70139414b215e6` and contains all 159 tested build inputs byte for byte. `makepkg --verifysource` in an empty directory verified all four downloads. The package built from that archive passed the KWin 6.8.4 release suite 102/102 (177.85 sec); namcap reports only `xdg-utils`; package SHA-256 `a8e40c77354e8874bff5bacb2ea6f1c6d5fbef54e83d1314028a679d8b0afbed`. The host upgraded from 0.8.0-1 to 0.8.1-1 (25 files, 0 altered); the effect reloaded, `Start` answered, and Alt+Shift+A still belongs to PlasmaShot.
- **Release notes:** `gh release create` published PlasmaShot 0.8.0 and 0.8.1 on the existing signed tags; `gh release list` shows 0.8.1 as Latest. `hyprpm.toml` still parses as TOML, and no test reads it. No file outside the plan records refers to the removed site.
