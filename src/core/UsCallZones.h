#pragma once

#include <QString>

namespace decolog::core {

struct UsCallZones {
    int cq = 0;
    int itu = 0;
};

// Geographic zones of a station in the contiguous US. Zero means that
// the supplied location does not establish that particular zone.
UsCallZones usCallZones(int dxcc, const QString& state, const QString& grid = {});

} // namespace decolog::core
