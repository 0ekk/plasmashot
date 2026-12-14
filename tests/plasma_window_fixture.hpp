#pragma once

#include <scene/backgroundeffectitem.h>
#include <scene/windowitem.h>
#include <wayland/surface.h>
#include <window.h>
#include <workspace.h>
#include <QFileInfo>

namespace KWin {
// Called only by the guarded installed-input probe inside the virtual compositor.
inline Window *patternWindow(const QString &binary, int pid) {
    for (auto *w : workspace()->windows()) {
        if (!w->isDeleted() && w->pid() == pid && w->isNormalWindow() &&
            QFileInfo(QStringLiteral("/proc/%1/exe").arg(pid)).canonicalFilePath() == binary) return w;
    }
    return nullptr;
}

inline void placePatternWindows(const QString &binary) {
    for (auto *w : workspace()->windows()) {
        if (w->property("hcPatternReady").toBool() || !w->readyForPainting() || !w->surface() || !w->surface()->buffer() ||
            !w->captionNormal().startsWith(QStringLiteral("PS pattern ")) || patternWindow(binary, w->pid()) != w) continue;
        const auto role = w->captionNormal().mid(11);
        const QPoint at = role == "bottom" ? QPoint(-48, 104) : role == "middle" ? QPoint(48, 144) : QPoint(96, 176);
        if (role == "fullscreen") {
            if (!w->isFullScreen() || w->clientGeometry().size() != QSizeF(1280, 720)) continue;
        } else if (w->frameGeometry().topLeft() != at) {
            w->move(at);
            continue;
        }
        if (role == "top" && (!w->windowItem() || w->surface()->blurRegion().isEmpty() ||
            !std::ranges::any_of(w->windowItem()->childItems(), [](Item *i) { return qobject_cast<BackgroundEffectItem *>(i); }))) continue;
        w->setProperty("hcPatternReady", true);
        const auto rect = [](const QRectF &r) { return QStringLiteral("%1,%2,%3,%4").arg(r.x()).arg(r.y()).arg(r.width()).arg(r.height()); };
        qInfo().noquote() << "PS_WINDOW_READY" << w->pid() << role << rect(w->clientGeometry()) << rect(w->frameGeometry()) << rect(w->visibleGeometry());
        QObject::connect(w, &Window::closed, w, [pid = w->pid()] { qInfo() << "PS_WINDOW_CLOSED" << pid; });
    }
}
}
