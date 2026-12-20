#pragma once

#include <QDateTime>
#include <QJsonDocument>
#include <QList>
#include <QString>
#include <optional>
#include "core/LogDatabase.h"

namespace decolog::core::cqmarathon {

struct Entry {
    qint64 qsoId{0};
    QString call;
    int dxcc{0};
    int cqZone{0};
    QString band;
    QString mode;
    QDateTime timestamp;
    qint64 stationProfileId{0};
    QString region; // recorded ADIF REGION, never inferred from the callsign
    int entityCode{0}; // preliminary Marathon entity; original DXCC remains unchanged
    QString entityBasis;
    QString myGrid; // per-QSO ADIF evidence, not the current station profile
    bool invalidExtra{false};
    QString propMode;
    QString satName;
    std::optional<double> frequencyMhz;
    bool invalidFrequency{false};
    QString submode; // recorded ADIF SUBMODE, used for specific-mode views
};

struct Rules {
    int year{0};
    QString category; // "mixed", mode groups, or a local "mode:ft8" filter
    int maxPerEntity{1};
    qint64 stationProfileId{0}; // mandatory scope when non-zero
    QString band; // empty means all bands
};

struct Result {
    Rules rules;
    QList<Entry> selected;
    QList<Entry> zoneCandidates; // preliminary, independent of entity selection
    QList<Entry> entityAlternatives; // all eligible contacts before per-entity limit
    QList<Entry> zoneAlternatives; // all eligible contacts with valid recorded zone
    QStringList exclusions;
    QStringList warnings; // potential data conflicts; candidate eligibility is unchanged
    QStringList locationGrids; // distinct recorded four-character own grids
    int locationMissing{0};
    int locationInvalid{0};
    bool reviewed{false};
    bool isValid(QString* error = nullptr) const;
    QJsonDocument toJson() const;
};
struct ReviewAdif { QByteArray bytes; int count{0}; int invalidTimestamp{0}; QString error; };
// Exports all recorded alternatives for one explicit station profile and UTC
// year from a consistent read transaction; this is not an official submission.
ReviewAdif reviewAdif(const LogDatabase& db, int year, qint64 stationProfileId, const QString& expectedIdentity = {},
                      const QByteArray& expectedFileIdentity = {});

Result select(const QList<Entry>& entries, const Rules& rules);
// Replaces candidates atomically, preserving the same covered entity/zone counts.
bool applyReviewChoices(Result& result, const QList<qint64>& entityIds, const QList<qint64>& zoneIds, QString* error = nullptr);
bool restoreReviewChoices(Result& result, const QJsonObject& file, const QString& expectedSnapshot, QString* error = nullptr);
QList<Entry> loadEntries(const LogDatabase& db, QString* error = nullptr);

} // namespace decolog::core::cqmarathon
