#include "core/UsCallZones.h"

#include "core/Awards.h"
#include "core/Maidenhead.h"

#include <QHash>

namespace decolog::core {
namespace {

struct Bounds {
    int west, east, south, north;
};

struct StateZones {
    int cq;
    int westItu;
    // For a split state, constrain the locator to a plausible position
    // before using it as evidence for one side of the zone boundary.
    Bounds splitStateBounds{};
};

// CQ: https://www.cqww.com/cq_waz_list.htm (NC is zone 5).
// ITU: https://www.adif.org/317/ADIF_317.htm#Primary_Administrative_Subdivision
// and https://www.arrl.org/iaru-hf-world-championship (110 W / 90 W boundaries).
// Split-state bounds are rounded outward to whole degrees from US Census
// TIGERweb, Generalized_ACS2024/State_County/MapServer/9 (States 20M).
const QHash<QString, StateZones> &stateZones()
{
    static const QHash<QString, StateZones> states{
        {"AL", {4,8}}, {"AR", {4,7,{-95,-89,33,37}}}, {"AZ", {3,6,{-115,-109,31,38}}},
        {"CA", {3,6}}, {"CO", {4,7}}, {"CT", {5,8}}, {"DC", {5,8}}, {"DE", {5,8}},
        {"FL", {5,8}}, {"GA", {5,8}}, {"IA", {4,7}}, {"ID", {3,6}},
        {"IL", {4,7,{-92,-87,36,43}}}, {"IN", {4,8}}, {"KS", {4,7}}, {"KY", {4,8}},
        {"LA", {4,7,{-95,-89,28,34}}}, {"MA", {5,8}}, {"MD", {5,8}}, {"ME", {5,8}},
        {"MI", {4,7,{-91,-82,41,49}}}, {"MN", {4,7,{-98,-89,43,50}}},
        {"MO", {4,7,{-96,-89,35,41}}}, {"MS", {4,7,{-92,-88,30,35}}},
        {"MT", {4,6,{-117,-104,44,50}}}, {"NC", {5,8}}, {"ND", {4,7}}, {"NE", {4,7}},
        {"NH", {5,8}}, {"NJ", {5,8}}, {"NM", {4,7}}, {"NV", {3,6}}, {"NY", {5,8}},
        {"OH", {4,8}}, {"OK", {4,7}}, {"OR", {3,6}}, {"PA", {5,8}}, {"RI", {5,8}},
        {"SC", {5,8}}, {"SD", {4,7}}, {"TN", {4,7,{-91,-81,34,37}}}, {"TX", {4,7}},
        {"UT", {3,6,{-115,-109,36,43}}}, {"VA", {5,8}}, {"VT", {5,8}}, {"WA", {3,6}},
        {"WI", {4,7,{-93,-86,42,48}}}, {"WV", {5,8}}, {"WY", {4,7}},
    };
    return states;
}

QString stateCode(const QString& state)
{
    const QString text = state.trimmed().toUpper();
    if (text.startsWith(QLatin1String("US-")) && text.size() == 5)
        return text.mid(3);
    if (text.size() <= 2)
        return text;
    if (text == QLatin1String("DISTRICT OF COLUMBIA"))
        return QStringLiteral("DC");
    const auto& names = awards::usStates();
    for (auto it = names.cbegin(); it != names.cend(); ++it) {
        if (it.value().compare(text, Qt::CaseInsensitive) == 0)
            return it.key();
    }
    return {};
}

} // namespace

UsCallZones usCallZones(int dxcc, const QString& state, const QString& grid)
{
    if (dxcc != 291)
        return {};
    const auto& states = stateZones();
    const auto it = states.constFind(stateCode(state));
    if (it == states.cend())
        return {};
    const auto bounds = it->splitStateBounds;
    if (bounds.west == 0)
        return {it->cq, it->westItu};

    const QString locator = grid.trimmed();
    if (locator.size() < 4 || !maidenhead::toLatLon(locator))
        return {it->cq, 0};

    // Both meridians coincide with four-character locator edges. Comparing
    // whole squares avoids assigning a zone from the centre of a coarse field.
    const auto square = *maidenhead::toLatLon(locator.left(4));
    if (square.lon + 1 <= bounds.west || square.lon - 1 >= bounds.east ||
        square.lat + 0.5 <= bounds.south || square.lat - 0.5 >= bounds.north)
        return {it->cq, 0};
    const int boundary = it->westItu == 6 ? -110 : -90;
    return {it->cq, square.lon < boundary ? it->westItu : it->westItu + 1};
}

} // namespace decolog::core
