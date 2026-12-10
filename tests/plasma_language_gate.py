"""Observe localization on the installed desktop entry, never on a directly launched editor."""

from pathlib import Path

# Setting, launch environment, expected catalog. Each case gets its own HOME, bus and KWin.
CASES = {
    "explicit-over-environment": ("de_DE", {"HYPRCAPTURE_LANGUAGE": "fr"}, "de"),
    "inherited-environment": (None, {"HYPRCAPTURE_LANGUAGE": "es_MX"}, "es"),
    "system-locale": ("auto", {"LANG": "zh_CN.UTF-8"}, "zh_CN"),
    "unknown-fallback": ("not-a-language", {"HYPRCAPTURE_LANGUAGE": "de"}, "en"),
    **{lang: (lang, {}, lang) for lang in ("en", "fr", "ja", "ko", "zh_TW")},
}

# Plasma picker, shared Select tool, Qt QFileDialog filename label (sans mnemonic).
LABELS = {
    "en": ("Display (F)", "Select", "File name:"),
    "de": ("Bildschirm (F)", "Auswählen", "Dateiname:"),
    "es": ("Pantalla (F)", "Seleccionar", "Nombre de archivo:"),
    "fr": ("Écran (F)", "Sélectionner", "Nom de fichier :"),
    "ja": ("ディスプレイ (F)", "選択", "ファイル名:"),
    "ko": ("디스플레이 (F)", "선택", "파일 이름:"),
    "zh_CN": ("整屏 (F)", "选择", "文件名称:"),
    "zh_TW": ("整螢幕 (F)", "選取", "檔名:"),
}


def check(case, config, launch, button, until, bus):
    setting, _, lang = CASES[case]
    if setting is not None:
        (config / "hyprcapture-plasma.ini").write_text(f"[Capture]\nlanguage={setting}\n")
    launch()

    def find(name):
        return until(lambda: button(None, object_name=name), f"{case}: visible {name}")

    def activate(node):
        if not node.get_action_iface().do_action(0):
            raise RuntimeError(f"{case}: could not activate {node.get_name()!r}")

    picker = find("plasmaCaptureDisplay")
    pid = picker.get_process_id()
    if Path(f"/proc/{pid}/cmdline").read_bytes().split(b"\0")[1:2] != [b"--editor"]:
        raise RuntimeError(f"{case}: picker does not belong to a private editor")
    picker_text = picker.get_name()
    if lang == "de":
        capture = bus.get_object("org.kde.KWin", "/org/hyprcapture/Plasma")
        reply = capture.Start(dbus_interface="org.hyprcapture.Plasma1", timeout=5)
        picker = find("plasmaCaptureDisplay")
        if picker.get_process_id() != pid or picker.get_name() != picker_text:
            raise RuntimeError(f"{case}: duplicate Start replaced the open picker")
        if reply != "Es läuft bereits eine Bildschirmaufnahme.":
            raise RuntimeError(f"{case}: KWin retained the picker but returned {str(reply)!r} for duplicate Start")
    activate(picker)
    select = find("annotationTool0")
    editor_text = select.get_name()
    activate(find("annotationMore"))
    activate(find("plasmaSaveAs"))
    filename = find("fileNameLabel")
    if filename.get_process_id() != pid or select.get_process_id() != pid:
        raise RuntimeError(f"{case}: dialog or toolbar belongs to another process")
    # Qt accessibility may retain the mnemonic suffix and a locale-specific colon/space.
    qt_text = filename.get_name().replace("&", "").replace("(N)", "").replace("：", ":").replace("\xa0", " ")
    actual = picker_text, editor_text, qt_text
    if actual != LABELS[lang]:
        raise RuntimeError(f"{case} ({lang}): picker, editor, Qt dialog {actual!r}; expected {LABELS[lang]!r}")
    print(f"PASS: {case} ({lang}) private editor {pid}: {actual!r}", flush=True)
