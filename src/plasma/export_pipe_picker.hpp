#pragma once
#include "ui/overlay_screen.hpp"
#include <QApplication>
#include <QDialog>
#include <QLabel>
#include <QMouseEvent>
#include <QPushButton>
#include <QVBoxLayout>
#include <functional>

namespace hyprcapture::plasma {
// The accessible button remains labeled and discoverable, but programmatic click(),
// AT-SPI Invoke, mnemonic, default-dialog Return and synthesized Qt events never grant consent.
class PipeConsentButton final : public QPushButton {
public:
    explicit PipeConsentButton(QWidget *parent) : QPushButton(tr("Share one full-resolution screenshot of all displays"), parent) {
        setAutoDefault(false); setDefault(false);
    }
    std::function<void()> consent;
protected:
    void mousePressEvent(QMouseEvent *e) override {
        armed = physical(e) && rect().contains(e->position().toPoint());
        QPushButton::mousePressEvent(e);
    }
    void mouseReleaseEvent(QMouseEvent *e) override {
        const bool accept = std::exchange(armed, false) && physical(e) && isDown() && rect().contains(e->position().toPoint());
        QPushButton::mouseReleaseEvent(e);
        if (accept && consent) { setEnabled(false); consent(); }
    }
private:
    bool physical(QMouseEvent *e) const {
        return e->spontaneous() && e->source() == Qt::MouseEventNotSynthesized && e->button() == Qt::LeftButton &&
               isVisible() && window()->windowHandle() && window()->windowHandle()->isExposed();
    }
    bool armed = false;
};
class PipePicker final : public QDialog {
public:
    PipePicker(const QStringList &outputs, const QString &destination, std::function<void()> consent, std::function<void()> cancel) {
        setWindowTitle(tr("HyprCapture"));
        setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
        auto *layout = new QVBoxLayout(this);
        layout->setAlignment(Qt::AlignCenter);
        auto *info = new QLabel(tr("Share one screenshot of every display with this local FIFO?") + "\n" + outputs.join(", ") + "\n" + destination, this);
        info->setTextFormat(Qt::PlainText); info->setWordWrap(true);
        layout->addWidget(info);
        auto *allow = new PipeConsentButton(this);
        allow->consent = std::move(consent);
        layout->addWidget(allow);
        auto *deny = new QPushButton(tr("Cancel"),this);
        deny->setAutoDefault(false);
        layout->addWidget(deny);
        connect(deny, &QPushButton::clicked, this, &QDialog::reject);
        connect(this, &QDialog::rejected, this, std::move(cancel));
        auto *screen = QApplication::primaryScreen();
        if (screen) resize(screen->geometry().size());
        ui::bindCaptureScreen(*this, screen);
    }
    void accept() override {} // No default dialog acceptance.
};
}
