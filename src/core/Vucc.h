#pragma once

#include <QJsonDocument>
#include <QJsonArray>
#include <QList>
#include <QMap>
#include <QString>
#include "core/LogDatabase.h"

namespace decolog::core::vucc {

struct Entry {
    qint64 qsoId{0};
    QString grid;
    QString band;
    QString account;
    QString site;
    bool confirmed{false};
    QString evidence;
    QString grids;
    QString myGrids;
    QString myGrid;
    QString otherEvidence; // recorded confirmations not accepted by this candidate filter
    QString propMode, satName, rxBand, classification;
    QString qsoUtc;
    QJsonArray lotwGridObservations;
    int lotwGridObservationCount{0};
    QString qsoUuid;
    int qsoRevision{0};
    QString call;
    QString myLat, myLon;
    QString rxFrequency;
};

struct Rules {
    QString account;
    QString site;
    QString band;
    int target{100};
    QString scope{QStringLiteral("terrestrial")};
};

struct Alternative {
    qint64 qsoId{0};
    QString qsoUuid;
    int qsoRevision{0};
    QString qsoUtc;
    QString evidence;
    QString call;
};
struct Result {
    Rules rules;
    QList<Entry> eligible;
    QMap<QString,QList<Alternative>> alternatives;
    QMap<QString,int> alternativeCounts;
    QMap<QString,int> alternativeOffsets;
    QStringList exclusions;
    QString siteAnchorGrid;
    qint64 siteAnchorQsoId{0};
    double siteDistanceLimitKm{0};
    int siteMissingCount{0};
    int siteCoordinateProblemCount{0};
    int siteDistantCount{0};
    int siteUniqueLocators{0};
    int siteComparedLocators{0};
    bool siteScreenTruncated{false};
    QStringList siteDistanceWarnings;
    bool officialRulesVerified{false};
    bool isValid(QString* error = nullptr) const;
    QJsonDocument toJson() const;
};

Result select(const QList<Entry>& entries, const Rules& rules, const QMap<QString,qint64>& preferred = {}, const QMap<QString,int>& offsets = {},
              const QMap<qint64,QPair<QString,int>>& groundedAeronautical = {});
QList<Entry> loadEntries(const LogDatabase& db, QString* error = nullptr);
bool validGrid4(const QString& grid);
// Initial category threshold from the January 2026 VUCC rules; zero if unsupported.
int initialThreshold(const QString& scope, const QString& band);

} // namespace decolog::core::vucc
