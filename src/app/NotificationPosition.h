#pragma once

#include <QList>
#include <QRect>
#include <algorithm>

namespace decolog::app {
inline QPoint notificationPosition(const QList<QRect>& screens, const QRect& requested,
                                   const QPoint& fallback, int fallbackScreen)
{
    auto clamp = [&](const QRect& area, const QPoint& p) {
        return QPoint(std::clamp(p.x(), area.left(), std::max(area.left(), area.right()-requested.width()+1)),
                      std::clamp(p.y(), area.top(), std::max(area.top(), area.bottom()-requested.height()+1)));
    };
    for (const QRect& area : screens) {
        const QRect overlap = area.intersected(requested);
        if (overlap.width() >= std::min(requested.width(), 80)
            && overlap.height() >= std::min(requested.height(), 40))
            return clamp(area, requested.topLeft());
    }
    return fallbackScreen >= 0 && fallbackScreen < screens.size() ? clamp(screens[fallbackScreen], fallback) : fallback;
}
}
