#pragma once

#include "plasma_fixture_mouse.hpp"
#include "plasma_fixture_process.hpp"
#include <core/graphicsbufferview.h>
#include <effect/effecthandler.h>
#include <wayland/surface.h>
#include <window.h>
#include <workspace.h>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QTextStream>
#include <linux/input-event-codes.h>

namespace KWin {
// Called only after the private mixed-scale KWin fixture and its lock state are checked.
inline void pinCommands(FixtureMouse &mouse) {
    const QString runtime = qEnvironmentVariable("XDG_RUNTIME_DIR");
    QFile request(runtime + "/ps-pin-input");
    if (!request.open(QIODevice::ReadOnly)) return;
    int id, x, y;
    QString op;
    QTextStream in(&request);
    in >> id >> op >> x >> y;
    if (in.status() != QTextStream::Ok || !request.remove()) return;
    QJsonArray pins;
    for (auto *w : workspace()->windows()) {
        auto *surface = w->surface();
        if (w->isDeleted() || !w->readyForPainting() || !surface || !surface->isMapped() || !surface->buffer() ||
            fixtureAppMode(w->pid()) != "--pin") continue;
        const auto *output = w->output();
        if (!output || w->frameGeometry() != RectF(output->geometry()) || surface->size() != w->frameGeometry().size()) continue;
        if (op != "inspect") { pins.append(w->pid()); continue; }
        const GraphicsBufferView view(surface->buffer(), GraphicsBuffer::Read);
        if (view.isNull() || surface->bufferTransform() != OutputTransform::Normal) continue;
        // Observe actual committed pixels, not the widget's intention or its Wayland input mask.
        QImage pixels(surface->size().toSize(), QImage::Format_ARGB32_Premultiplied);
        {
            QPainter p(&pixels);
            p.setCompositionMode(QPainter::CompositionMode_Source);
            p.drawImage(pixels.rect(), *view.image(), surface->bufferSourceBox());
        }
        int left = pixels.width(), top = pixels.height(), right = -1, bottom = -1;
        for (int row = 0; row < pixels.height(); ++row) {
            const auto *line = reinterpret_cast<const QRgb *>(pixels.constScanLine(row));
            for (int col = 0; col < pixels.width(); ++col) if (qAlpha(line[col])) {
                left = std::min(left, col); top = std::min(top, row);
                right = std::max(right, col); bottom = row;
            }
        }
        const QRect area(QPoint(left, top), QPoint(right, bottom));
        const auto pos = output->geometry().topLeft() + area.topLeft();
        QString filename;
        if (area.isValid()) {
            filename = QStringLiteral("%1/pin-%2-%3.png").arg(runtime).arg(w->pid()).arg(output->name());
            if (!pixels.copy(area).save(filename)) return;
        }
        pins.append(QJsonObject{{"pid", w->pid()}, {"output", output->name()}, {"x", pos.x()}, {"y", pos.y()},
                                {"image", filename}, {"excluded", w->excludeFromCapture()}});
    }
    if (op != "inspect") {
        if (pins.isEmpty() || !(op == "move" || op == "press" || op == "release" || op == "zoom")) return;
        const QPoint pos(x, y);
        if (!std::ranges::any_of(effects->screens(), [&](auto *o) { return o->geometry().contains(pos); })) return;
        const auto now = [] { return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()); };
        Q_EMIT mouse.pointerMotionAbsolute(pos, now(), &mouse);
        Q_EMIT mouse.pointerFrame(&mouse);
        if (op == "zoom") Q_EMIT mouse.pointerAxisChanged(PointerAxis::Vertical, -15, -120, PointerAxisSource::Wheel, false, false, now(), &mouse);
        else if (op != "move") Q_EMIT mouse.pointerButtonChanged(BTN_LEFT, op == "press" ? PointerButtonState::Pressed : PointerButtonState::Released, now(), &mouse);
        Q_EMIT mouse.pointerFrame(&mouse);
    }
    qInfo().noquote() << "PS_PIN_REPLY" << id << QJsonDocument(pins).toJson(QJsonDocument::Compact).constData();
}
}
