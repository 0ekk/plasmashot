#pragma once

#include "effect_text.hpp"
#include <QByteArray>
#include <QList>
#include <QString>
#include <QFile>
#include <QUuid>
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace hyprcapture::plasma {
inline QByteArray displayFileName(qsizetype index, const QString &output, bool hdr) {
    QByteArray label = output.left(64).toLatin1();
    for (char &c : label) {
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) c = '_';
    }
    return QByteArray::number(index + 1).rightJustified(2, '0') + '-' + label + (hdr ? ".heic" : ".png");
}

inline bool protectsStageName(int destination) {
    struct stat parent{};
    return !fstat(destination, &parent) && S_ISDIR(parent.st_mode) && (parent.st_uid == geteuid() || parent.st_uid == 0) &&
           (!(parent.st_mode & 0022) || (parent.st_mode & S_ISVTX));
}

inline bool sameFile(int directory, const QByteArray &name, int original) {
    struct stat file{}, current{};
    return original >= 0 && !fstat(original, &file) && S_ISREG(file.st_mode) &&
           !fstatat(directory, name.constData(), &current, AT_SYMLINK_NOFOLLOW) && file.st_dev == current.st_dev && file.st_ino == current.st_ino;
}

// Claim the entry before unlinking, so a concurrently substituted file is preserved.
inline QString removePublishedFile(int directory, const QByteArray &name, int original) {
    if (!sameFile(directory, name, original)) return {};
    const auto moved = ".hyprcapture-undo-" + QUuid::createUuid().toByteArray(QUuid::Id128);
    if (renameat2(directory, name.constData(), directory, moved.constData(), RENAME_NOREPLACE))
        return effectText("Could not remove the saved screenshot.");
    if (!sameFile(directory, moved, original) || unlinkat(directory, moved.constData(), 0)) {
        if (renameat2(directory, moved.constData(), directory, name.constData(), RENAME_NOREPLACE))
            return effectText("The destination changed. Its file was preserved as %1.").arg(QFile::decodeName(moved));
        return effectText("The saved file changed and was preserved.");
    }
    return {};
}

inline bool isSaveStage(int destination, const QByteArray &name, int directory) {
    if (destination < 0 || directory < 0 || !name.startsWith(".hyprcapture-") || name.contains('/') || name.contains('\0')) return false;
    struct stat owned{}, named{};
    return !fstat(directory, &owned) && S_ISDIR(owned.st_mode) && owned.st_uid == geteuid() && !(owned.st_mode & 0077) &&
           !fstatat(destination, name.constData(), &named, AT_SYMLINK_NOFOLLOW) && named.st_dev == owned.st_dev && named.st_ino == owned.st_ino;
}

// Both peers may run cleanup. Claim the inner directory by rename before
// unlinking any set members: publication and cleanup cannot win the same name.
inline void removeSaveStage(int destination, const QByteArray &name, int directory, const QList<QByteArray> &members = {}) {
    if (!isSaveStage(destination, name, directory)) return;
    if (!members.isEmpty()) {
        if (renameat(directory, "set", directory, "discard") && errno != ENOENT) return;
        const int discard = openat(directory, "discard", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (discard >= 0) {
            for (int attempt = 0; attempt < 2; ++attempt) {
                for (const auto &member : members) unlinkat(discard, member.constData(), 0);
                if (unlinkat(directory, "discard", AT_REMOVEDIR) == 0 || errno != ENOTEMPTY) break;
                // An open already resolving the old "set" path can finish once.
            }
            close(discard);
        }
    }
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (!isSaveStage(destination, name, directory)) return;
        if (members.isEmpty()) {
            unlinkat(directory, "image", 0);
            unlinkat(directory, "companion", 0);
        }
        if (unlinkat(destination, name.constData(), AT_REMOVEDIR) == 0 || errno != ENOTEMPTY) return;
        // A single-file writer may have opened "image" between unlink and rmdir.
    }
}
} // namespace hyprcapture::plasma
