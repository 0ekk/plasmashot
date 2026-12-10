#pragma once

#include "editor.hpp"
#include <QWidget>
#include <functional>

class QLabel;
class QPushButton;

namespace hyprcapture::plasma {
class RecordControls final : public QWidget {
    Q_OBJECT
public:
    // A transparent window offers only alpha-capable formats and codecs, starting from the transparent defaults.
    RecordControls(const CaptureDefaults &defaults, const FilenameMetadata &metadata, bool transparent, QWidget *parent);
    void setStatus(const QString &message, bool canStop, bool canCancel);
    // The defaults with the panel's current choices applied.
    CaptureDefaults choices() const { return m_choices(); }
Q_SIGNALS:
    void startRequested(EditorRecordRequest options);
    void stopRequested(bool save);
protected:
    void keyPressEvent(QKeyEvent *event) override;
private:
    QLabel *m_status;
    QPushButton *m_stop, *m_cancel;
    std::function<CaptureDefaults()> m_choices;
};
} // namespace hyprcapture::plasma
