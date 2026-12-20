#pragma once
#include <QString>
#include <QVariantMap>

namespace decolog::core::lotwreporttext {
// Returns an empty string when the summary has no LoTW download.
QString format(const QVariantMap& summary);
}
