#pragma once

class QDialog;
class QWidget;

namespace plasmashot::plasma {

// The editor key settings window. It edits [Shortcuts] in editor.ini; System Settings keeps the global keys.
QDialog* createShortcutSettings(QWidget* parent = nullptr);

} // namespace plasmashot::plasma
