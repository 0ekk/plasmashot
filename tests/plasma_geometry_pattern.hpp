#pragma once

#include <QColor>

inline QColor geometryTile(int column, int row, bool portrait) {
    return QColor(column % 5 == 0 || column % 5 == 2 ? 255 : 0,
                  row % 7 == 0 || row % 7 == 3 || row % 7 == 4 ? 255 : 0, portrait ? 255 : 0);
}
