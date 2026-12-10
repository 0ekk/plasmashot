#pragma once

#include <QFile>
#include <QFileInfo>

inline QByteArray fixtureAppMode(int pid) {
    const QString proc = QStringLiteral("/proc/%1/").arg(pid);
    if (QFileInfo(proc + "exe").canonicalFilePath() != qEnvironmentVariable("HC_INSTALLED_APP")) return {};
    QFile args(proc + "cmdline");
    return args.open(QIODevice::ReadOnly) ? args.readAll().split('\0').value(1) : QByteArray{};
}
