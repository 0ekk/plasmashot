# Pin text selection

## Request

On 2026-12-15 the user asked that a pinned image also let them select the text in it. The user chose these options:

- **Drag by position:** dragging on recognized text selects it. Dragging anywhere else moves the pin, like the editor's Select tool.
- **Plasma only:** the Hyprland pin stays unchanged. Its build and test outcomes must not change.

## Decisions

- **One recognition per pin:** `recognizeLiveText()` (`src/ui/live_text_layer.cpp`) now holds the worker body of `LiveTextLayer`: a private PNG, the preview or explicit OCR engine, word-box refinement and the layout. `LiveTextLayer` and the pin both call it. The pin runs it once in a `std::jthread` owned by `PinState`, and every output surface of a pin uses the same `LiveTextLayout`. Closing the pin requests a stop and joins the thread, so the engine's process group is cancelled as in the editor.
- **Automatic engines only:** a pin has no Live text button. It recognizes text only when `ocrSupportsPreviewSelection()` allows background recognition (Tesseract, offline Paddle, or a JSON command under `unshare --net`). A Paddle HTTP endpoint never receives a pinned image. The pin reads `[OCR]` from `plasmashot.ini` when it opens, through the new `readPlasmaOcrConfig()`, which the editor also uses.
- **Pointer and keys:** a left drag that starts on recognized text selects it; elsewhere it clears the selection and moves the pin. A double-click selects a word. A right-click on text or with a selection opens a menu with **Copy**, **Copy text** and **Select all**, the same strings as the editor. **Ctrl+C** and **Ctrl+A** work after the pin has keyboard focus. Selecting never copies. A short notice on the image reports **Copied** or the error. The scroll zoom, the close control and a drag across monitors are unchanged, and the selection follows the pin.
- **Text goes through KWin:** the security rule from [Plasma Wayland capture](2026-12-04-plasma-wayland-capture.md) still holds: a helper never writes the clipboard. The effect gives each new pin a private socket as a 9th argument, as the result helper already has. The pin sends `{"kind":"copy-text"}` with a sealed UTF-8 fd and waits for `{"kind":"result","error":…}`. Any other packet ends the helper.
- **Pin authority:** a pin outlives its capture generation, so `CaptureAuthority::publishPinText()` checks only that the session is unlocked, not the generation. The effect accepts a command only from a pin it still tracks, whose window is still excluded from captures, whose session-lock guard is idle, and while the session is unlocked. Anything else closes the pin. Locking still closes every pin. `publishText()` and `publishPinText()` share the MIME builder `textMime()`.
- **Compatibility:** an older effect starts pins with 8 arguments. Those pins have no control socket and show no text layer. The Hyprland pin calls the path overload of `createPinnedImage()` without `PinnedText`, so it never starts recognition.
- **No new strings:** the menu, notices and errors reuse existing `uiText` entries, so the translation catalog does not change. The pin's accessible description was left unchanged for the same reason.

## Impact

- Users can copy text from a pin with the same gestures as in the editor's Select tool.
- Each pin with text runs one local OCR job when it opens, the same cost as opening the editor preview.
- The pin process now reads `plasmashot.ini` and links the OCR engine, which the Plasma helper binary already contained.
- Version 0.8.2. The effect changes, so an upgrade must reload it; the packaging README says so.

## Verification

- `plasma-pin-text` (new, offscreen): pins `resources/ocr-probe.png` at 2× zoom with a recording publisher. It checks that a drag on text keeps the pin in place and publishes nothing, that **Ctrl+C** publishes `OCR 123`, that a double-click and menu **Copy** publish `OCR`, that an error reply shows and a retry through **Copy text** succeeds, that a blank drag moves the pin by the drag offset, that the selection is cleared after the move, and that the text moves with the pin. With `textAt()` forced to `false` the test fails at "recognized text under the pointer"; restored, it passes.
- `plasma-installed-ocr` (installed gate, nested KWin): after the editor checks, it pins the crop, right-clicks the pin's text and chooses **Copy text** (`OCR 123` on the clipboard), drags across `OCR` and chooses **Copy** (`OCR`), checks that selecting alone left the clipboard unchanged, then closes the pin from its close control. The input probe effect (`tests/plasma_app_input.cpp`) now reports `PS_APP_PIN` and routes input to a pin when no editor or result window exists.
- Focused run in the 6.8.4 test sandbox: `plasma-pin-text`, `plasma-installed-ocr`, `plasma-installed-desktop-pins`, `plasma-editor-actions`, `plasma-result-helper`, `plasma-lock-publication`, `plasma-feedback-pin`, `plasma-cancel-encoded-pin`, `ocr-copy`, `live-text-layout` and `ocr-editor-wiring` passed. A first run of `plasma-installed-ocr` timed out at an existing editor step ("O shortcut to restore the text layer") before the new pin step; the rerun passed.
- Release harness for 0.8.2-1, built from a checkout archive: `makepkg` in the package sandbox, then the 6.8.4 suite against the extracted package passed 103 of 103 tests (102 before, plus `plasma-pin-text`). The 6.8.3 compatibility suite passed its 69 tests. `namcap` reported only the known `xdg-utils` warning.
- Hyprland build: it compiled, and all 92 test outcomes matched the 0.8.1 run. The known failures are unchanged: `annotation-editor` and four scrolling timeouts.
- Host: the tested package was installed over 0.8.1-1 between captures. The effect reloaded, `Start` is on `org.plasmashot.Plasma1`, and `pacman -Qkk` reports 25 files with none altered. The PKGBUILD carries the checkout archive's checksum until the `v0.8.2` tag exists, as in the [AUR release](2026-12-14-aur-release.md) process.
- Tag archive: the GitHub archive of `v0.8.2` holds the same 159 build inputs as the tested checkout archive, byte for byte. `makepkg --verifysource` passed with its checksum. The package rebuilt from it differs from the installed one only in `usr/bin/plasmashot`, by an embedded build timestamp, so the host keeps the tested build.
