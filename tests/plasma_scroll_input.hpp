#pragma once

#include "plasma_fixture_mouse.hpp"
#include "plasma_fixture_process.hpp"
#include <core/graphicsbufferview.h>
#include <effect/effecthandler.h>
#include <wayland/surface.h>
#include <window.h>
#include <workspace.h>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTextStream>
#include <algorithm>
#include <chrono>
#include <linux/input-event-codes.h>

namespace KWin {
// The caller already verified the exact private two-output geometry, socket, HOME and unlocked session.
inline void scrollCommands(FixtureMouse &mouse) {
    QFile request(qEnvironmentVariable("XDG_RUNTIME_DIR") + "/hc-scroll-input");
    if (!request.open(QIODevice::ReadOnly)) return;
    int id, x, y;
    QString op;
    QTextStream in(&request);
    in >> id >> op >> x >> y;
    if (in.status() != QTextStream::Ok || !request.remove()) return;
    QJsonArray windows;
    bool pageMapped = false;
    for (auto *w : workspace()->windows()) {
        if (w->isDeleted() || !w->readyForPainting() || !w->output() || !w->surface() || !w->surface()->isMapped()) continue;
        const bool page = w->isFullScreen() && QFileInfo(QStringLiteral("/proc/%1/exe").arg(w->pid())).canonicalFilePath() == qEnvironmentVariable("HC_GEOMETRY_PATTERN");
        if (!page && fixtureAppMode(w->pid()) != "--editor") continue;
        pageMapped |= page;
        if (page && op == "place") {
            auto *output = workspace()->outputAt(QPoint(x, y));
            if (output && w->output() != output) w->sendToOutput(output);
        }
        const auto r = w->frameGeometry().toRect();
        QJsonObject row{{"pid", w->pid()}, {"page", page}, {"output", w->output()->name()},
                        {"x", r.x()}, {"y", r.y()}, {"width", r.width()}, {"height", r.height()}};
        if (op == "ink-sample" && !page && r.contains(QPoint(x, y)) && w->surface()->buffer()) {
            const GraphicsBufferView view(w->surface()->buffer(), GraphicsBuffer::Read);
            if (view.isNull()) return;
            const QRectF box = w->surface()->bufferSourceBox();
            const int px = int(box.x() + (x - r.x() + 0.5) * box.width() / r.width());
            const int py = int(box.y() + (y - r.y() + 0.5) * box.height() / r.height());
            const QRect strip(px - 8, py, 17, 1);
            if (view.image()->rect().contains(strip)) {
                const QImage sample = view.image()->copy(strip).convertToFormat(QImage::Format_RGBA8888);
                row.insert("ink", QString::fromLatin1(QByteArrayView(sample.constBits(), sample.sizeInBytes()).toByteArray().toHex()));
            }
        }
        windows.append(row);
    }
    if (op != "inspect" && op != "place" && op != "ink-sample") {
        const QPoint pos(x, y);
        if (!pageMapped || !std::ranges::any_of(effects->screens(), [&](auto *s) { return s->geometry().contains(pos); })) return;
        const auto now = [] { return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()); };
        Q_EMIT mouse.pointerMotionAbsolute(pos, now(), &mouse);
        Q_EMIT mouse.pointerFrame(&mouse);
        if (op == "up" || op == "down") {
            const int sign = op == "down" ? 1 : -1;
            Q_EMIT mouse.pointerAxisChanged(PointerAxis::Vertical, 15 * sign, 120 * sign, PointerAxisSource::Wheel, false, false, now(), &mouse);
        } else if (op == "press" || op == "release") {
            Q_EMIT mouse.pointerButtonChanged(BTN_LEFT, op == "press" ? PointerButtonState::Pressed : PointerButtonState::Released, now(), &mouse);
        } else if (op != "move") return;
        Q_EMIT mouse.pointerFrame(&mouse);
    }
    qInfo().noquote() << "HC_SCROLL_REPLY" << id << QJsonDocument(windows).toJson(QJsonDocument::Compact).constData();
}
}
