#pragma once

#include <QByteArrayView>
#include <QtEndian>

namespace hyprcapture::plasma {
// Inspect only the bounded FileTypeBox. Image decoding belongs to the editor.
inline bool heicHeader(QByteArrayView bytes) {
    if (bytes.size() < 16 || bytes.sliced(4, 4) != "ftyp") return false;
    const auto size = qFromBigEndian<quint32>(bytes.data());
    if (size < 16 || size > 256 || size > bytes.size() || size % 4) return false;
    for (qsizetype i = 8; i < size; i += (i == 8 ? 8 : 4)) {
        const auto brand = bytes.sliced(i, 4);
        if (brand == "heic" || brand == "heix") return true;
    }
    return false;
}
}
