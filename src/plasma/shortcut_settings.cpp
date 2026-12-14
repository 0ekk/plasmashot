#include "shortcut_settings.hpp"

#include "ui/annotation_editor.hpp"
#include "ui/i18n.hpp"

#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QProcess>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QVBoxLayout>
#include <memory>
#include <vector>

namespace plasmashot::plasma {
namespace {

using Action = AnnotationEditor::ShortcutAction;

struct Row {
    const Action* action;
    QKeySequenceEdit* edit;
};

QString actionLabel(const Action& action) {
    const auto text = ui::uiText(action.label[0]);
    return action.label[1] ? text + QStringLiteral(" · ") + ui::uiText(action.label[1]) : text;
}

QKeySequence defaultKeys(const Action& action) {
    return QKeySequence::fromString(QLatin1String(action.keys), QKeySequence::PortableText);
}

// Each key of an edited sequence is one alternative, as in the comma-separated list in editor.ini.
// A QKeySequence holds at most four keys, so the window keeps at most four alternatives per action.
QList<QKeyCombination> keysOf(const QKeySequence& sequence) {
    QList<QKeyCombination> keys;
    for (int i = 0; i < sequence.count(); ++i) keys.push_back(sequence[i]);
    return keys;
}

QKeySequence sequenceOf(const QList<QKeyCombination>& keys) {
    const auto at = [&](qsizetype i) { return i < keys.size() ? keys[i] : QKeyCombination::fromCombined(0); };
    return QKeySequence(at(0), at(1), at(2), at(3));
}

} // namespace

QDialog* createShortcutSettings(QWidget* parent) {
    auto* dialog = new QDialog(parent);
    dialog->setWindowTitle(ui::uiText("PlasmaShot Shortcuts"));
    dialog->resize(460, 640);
    auto* layout = new QVBoxLayout(dialog);
    auto* hint = new QLabel(ui::uiText("Click a field, then press a key. Press more keys within a second to add alternatives. "
                                       "Changes apply to the next capture."), dialog);
    hint->setWordWrap(true);
    layout->addWidget(hint);
    auto* status = new QLabel(dialog);
    status->setObjectName(QStringLiteral("shortcutStatus"));
    status->setWordWrap(true);
    auto* page = new QWidget;
    auto* form = new QFormLayout(page);
    auto rows = std::make_shared<std::vector<Row>>();
    const auto current = AnnotationEditor::loadShortcuts(QSettings(AnnotationEditor::settingsPath(), QSettings::IniFormat));
    for (const auto& action : AnnotationEditor::shortcutActions()) {
        auto* edit = new QKeySequenceEdit(page);
        edit->setObjectName(QStringLiteral("shortcut_") + QLatin1String(action.id));
        edit->setClearButtonEnabled(true);
        QList<QKeyCombination> keys;
        for (const auto& sequence : current.value(QLatin1String(action.id))) keys.push_back(sequence[0]);
        edit->setKeySequence(sequenceOf(keys));
        form->addRow(actionLabel(action), edit);
        rows->push_back({&action, edit});
        // A recorded key leaves the action that had it, so the window shows exactly what the editor will use.
        QObject::connect(edit, &QKeySequenceEdit::editingFinished, dialog, [rows, edit, status] {
            QStringList notes;
            QList<QKeyCombination> keys;
            for (const auto key : keysOf(edit->keySequence())) {
                if (!AnnotationEditor::reservedShortcut(key)) {
                    if (!keys.contains(key)) keys.push_back(key);
                } else if (notes.isEmpty()) {
                    notes.push_back(ui::uiText("Esc, Enter and Return cannot be changed."));
                }
            }
            edit->setKeySequence(sequenceOf(keys));
            for (const auto& row : *rows) {
                auto other = keysOf(row.edit->keySequence());
                if (row.edit == edit || std::ranges::none_of(keys, [&](auto key) { return other.contains(key); })) continue;
                for (const auto key : keys) {
                    if (other.removeAll(key))
                        notes.push_back(ui::uiText("%1 was removed from %2.")
                                            .arg(QKeySequence(key).toString(QKeySequence::NativeText), actionLabel(*row.action)));
                }
                row.edit->setKeySequence(sequenceOf(other));
            }
            status->setText(notes.join(QLatin1Char('\n')));
        });
    }
    auto* scroll = new QScrollArea(dialog);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidget(page);
    layout->addWidget(scroll, 1);
    layout->addWidget(status);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel | QDialogButtonBox::RestoreDefaults, dialog);
    // Outside the button box, so that every platform layout keeps it at the left with Restore Defaults.
    auto* global = new QPushButton(ui::uiText("Global Shortcuts…"), dialog);
    global->setObjectName(QStringLiteral("shortcutGlobal"));
    global->setToolTip(ui::uiText("Keys that start a capture anywhere on the desktop are set in System Settings."));
    QObject::connect(global, &QPushButton::clicked, dialog, [status] {
        if (!QProcess::startDetached(QStringLiteral("kcmshell6"), {QStringLiteral("kcm_keys"), QStringLiteral("--args"),
                                                                    QStringLiteral("org.plasmashot.Plasma.desktop")}))
            status->setText(ui::uiText("System Settings is unavailable."));
    });
    QObject::connect(buttons->button(QDialogButtonBox::RestoreDefaults), &QPushButton::clicked, dialog, [rows, status] {
        for (const auto& row : *rows) row.edit->setKeySequence(defaultKeys(*row.action));
        status->clear();
    });
    QObject::connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    QObject::connect(buttons, &QDialogButtonBox::accepted, dialog, [dialog, rows, status] {
        QSettings settings(AnnotationEditor::settingsPath(), QSettings::IniFormat);
        // Actions left at their defaults stay out of the file, so they follow the defaults of later releases.
        for (const auto& row : *rows) {
            const auto name = QStringLiteral("Shortcuts/") + QLatin1String(row.action->id);
            const auto sequence = row.edit->keySequence();
            if (sequence == defaultKeys(*row.action)) {
                settings.remove(name);
                continue;
            }
            QStringList keys;
            for (const auto key : keysOf(sequence)) keys.push_back(QKeySequence(key).toString(QKeySequence::PortableText));
            settings.setValue(name, keys.isEmpty() ? QVariant(QStringLiteral("none")) : QVariant(keys));
        }
        settings.sync();
        if (settings.status() != QSettings::NoError) return status->setText(ui::uiText("The shortcuts could not be saved."));
        dialog->accept();
    });
    auto* row = new QHBoxLayout;
    row->addWidget(global);
    row->addWidget(buttons, 1);
    layout->addLayout(row);
    return dialog;
}

} // namespace plasmashot::plasma
