#include "core/Cabrillo.h"
#include "core/ContestRules.h"
#include "core/Bands.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QRegularExpression>
#include <QSet>
#include <QTimeZone>
#include <algorithm>
#include <cmath>

namespace decolog::core::cabrillo {

namespace {

QString value(const AdifRecord& r, const char* name)
{
    return r.value(QLatin1String(name)).trimmed();
}

// Padding for fixed-width fields. Callsigns are handled separately so longer
// valid calls remain intact in the space-separated Cabrillo QSO line.
QString pad(const QString& text, int width)
{
    return text.left(width).leftJustified(width, QLatin1Char(' '));
}

QString padRight(const QString& text, int width)
{
    return text.left(width).rightJustified(width, QLatin1Char(' '));
}

void addLine(QByteArray& out, const QString& keyword, const QString& text)
{
    if (text.trimmed().isEmpty())
        return;
    out += (keyword + QStringLiteral(": ") + text.trimmed() + QLatin1Char('\n')).toUtf8();
}

bool completeRttyExchange(const QString& text)
{
    static const QRegularExpression exchange(QStringLiteral("^([0-9]{1,2})\\s+([A-Z]{2,3})$"));
    const auto match = exchange.match(text.trimmed().toUpper());
    return match.hasMatch() && match.captured(1).toInt() >= 1 && match.captured(1).toInt() <= 40;
}

bool validCallColumn(const QString& call)
{
    static const QRegularExpression allowed(QStringLiteral("^[A-Za-z0-9/]+$"));
    return allowed.match(call).hasMatch();
}

QString rttyBandCode(const QString& band)
{
    static const QMap<QString,QString> codes{{QStringLiteral("80m"),QStringLiteral("3500")},
        {QStringLiteral("40m"),QStringLiteral("7000")},{QStringLiteral("20m"),QStringLiteral("14000")},
        {QStringLiteral("15m"),QStringLiteral("21000")},{QStringLiteral("10m"),QStringLiteral("28000")}};
    return codes.value(band.trimmed().toLower());
}

QString rttySent(const Info& info, const AdifRecord& record)
{
    const QString recorded=value(record,"STX_STRING").simplified().toUpper();
    bool numeric=false; recorded.toInt(&numeric);
    return recorded.isEmpty() || numeric ? info.rttySentExchange.simplified().toUpper() : recorded;
}

QString rttyReceived(const AdifRecord& record)
{
    QString received=value(record,"SRX_STRING").simplified().toUpper();
    if (received.isEmpty()) received=value(record,"SRX").simplified().toUpper();
    bool ok=false; const int zone=received.toInt(&ok);
    bool dxccOk=false; const int dxcc=value(record,"DXCC").toInt(&dxccOk);
    if (ok && zone>=1 && zone<=40 && dxccOk && dxcc>0 && dxcc!=1 && dxcc!=291 && !contestrules::isMaritimeMobile(value(record,"CALL")))
        received += QStringLiteral(" DX");
    return received;
}

bool categoryValue(const QString& value, const QSet<QString>& allowed)
{
    return allowed.contains(value.trimmed().toUpper());
}

QString categoryBandCode(const QString& value)
{
    const QString band=value.trimmed().toUpper();
    static const QMap<QString,QString> aliases{{"1.25M","222"},{"70CM","432"},{"33CM","902"},
        {"23CM","1.2G"},{"13CM","2.3G"},{"9CM","3.4G"},{"6CM","5.7G"},{"3CM","10G"},
        {"1.25CM","24G"},{"6MM","47G"},{"4MM","75G"},{"2.5MM","122G"},{"2MM","134G"},{"1MM","241G"}};
    return aliases.value(band,band);
}

QString categoryError(const Info& info)
{
    if (!categoryValue(info.categoryOperator,
                       {QStringLiteral("SINGLE-OP"), QStringLiteral("MULTI-OP"), QStringLiteral("MULTI-ONE"),
                        QStringLiteral("MULTI-TWO"), QStringLiteral("CHECKLOG")}))
        return QStringLiteral("Unsupported CATEGORY-OPERATOR");
    if (!categoryValue(info.categoryAssisted,
                       {QStringLiteral("ASSISTED"), QStringLiteral("NON-ASSISTED")}))
        return QStringLiteral("Unsupported CATEGORY-ASSISTED");
    if (!categoryValue(categoryBandCode(info.categoryBand),
                       {QStringLiteral("ALL"), QStringLiteral("160M"), QStringLiteral("80M"),
                        QStringLiteral("40M"), QStringLiteral("20M"), QStringLiteral("15M"),
                        QStringLiteral("10M"), QStringLiteral("6M"), QStringLiteral("4M"), QStringLiteral("2M"),
                        QStringLiteral("222"),QStringLiteral("432"),QStringLiteral("902"),QStringLiteral("1.2G"),QStringLiteral("2.3G"),
                        QStringLiteral("3.4G"),QStringLiteral("5.7G"),QStringLiteral("10G"),QStringLiteral("24G"),QStringLiteral("47G"),
                        QStringLiteral("75G"),QStringLiteral("122G"),QStringLiteral("134G"),QStringLiteral("241G"),QStringLiteral("LIGHT"),
                        QStringLiteral("VHF-3-BAND"),QStringLiteral("VHF-FM-ONLY")}))
        return QStringLiteral("Unsupported CATEGORY-BAND");
    if (!(info.categoryMode.trimmed().isEmpty() && (info.contest.trimmed().startsWith(QLatin1String("CQ-WPX-"),Qt::CaseInsensitive) || info.contest.trimmed().compare(QLatin1String("CQ-WW-RTTY"),Qt::CaseInsensitive)==0)) && !categoryValue(info.categoryMode,
                       {QStringLiteral("MIXED"), QStringLiteral("CW"), QStringLiteral("SSB"),
                        QStringLiteral("DIGITAL"), QStringLiteral("DIGI"), QStringLiteral("FM"), QStringLiteral("RTTY")}))
        return QStringLiteral("Unsupported CATEGORY-MODE");
    if (!categoryValue(info.categoryPower,
                       {QStringLiteral("HIGH"), QStringLiteral("LOW"), QStringLiteral("QRP")}))
        return QStringLiteral("Unsupported CATEGORY-POWER");
    const bool wpxUnlimited=info.contest.trimmed().startsWith(QLatin1String("CQ-WPX-"),Qt::CaseInsensitive)
        && info.categoryOperator.trimmed().compare(QLatin1String("MULTI-OP"),Qt::CaseInsensitive)==0
        && info.categoryTransmitter.trimmed().compare(QLatin1String("UNLIMITED"),Qt::CaseInsensitive)==0;
    if (!wpxUnlimited && !categoryValue(info.categoryTransmitter,
                       {QStringLiteral("ONE"), QStringLiteral("TWO")}))
        return QStringLiteral("Unsupported CATEGORY-TRANSMITTER");
    return {};
}

} // namespace

QString modeCode(const QString& mode, const QString& submode)
{
    const QString m = mode.trimmed().toUpper();
    const QString s = submode.trimmed().toUpper();
    if (m == QLatin1String("CW") || m == QLatin1String("CW-R") || m == QLatin1String("CWR"))
        return QStringLiteral("CW");
    if (m == QLatin1String("SSB") || m == QLatin1String("AM") || m == QLatin1String("USB") || m == QLatin1String("LSB")
        || m == QLatin1String("PHONE") || m == QLatin1String("PH"))
        return QStringLiteral("PH");
    if (m == QLatin1String("FM"))
        return QStringLiteral("FM");
    if (m == QLatin1String("RTTY") || m == QLatin1String("RTTY-R") || m == QLatin1String("RTTYR") || s == QLatin1String("RTTY"))
        return QStringLiteral("RY");
    if (m.isEmpty())
        return QStringLiteral("DG");
    // FT2, FT8, FT4, PSK, MFSK e tutto il resto: digitale.
    return QStringLiteral("DG");
}

QList<SerialReuse> wpxSerialReuse(const QList<AdifRecord>& records)
{
    QMap<QPair<QString,int>,int> counts;
    static const QRegularExpression serialPattern(QStringLiteral("^[0-9]{1,6}$"));
    for (const auto& record : records) {
        QString band=value(record,"BAND").toLower();
        if (band.isEmpty()) { bool ok=false; const double frequency=value(record,"FREQ").toDouble(&ok); if (ok && std::isfinite(frequency)) band=bands::fromMhz(frequency); }
        QString serial=value(record,"STX_STRING"); if (serial.isEmpty()) serial=value(record,"STX");
        bool ok=false; const int number=serial.toInt(&ok);
        if (band.isEmpty() || !serialPattern.match(serial).hasMatch() || !ok || number<=0) continue;
        ++counts[qMakePair(band,number)];
    }
    QList<SerialReuse> issues;
    for (auto it=counts.cbegin();it!=counts.cend();++it) if (it.value()>1) issues.append({it.key().first,it.key().second,it.value()});
    return issues;
}

QList<SerialRegression> wpxSerialRegressions(const QList<AdifRecord>& records)
{
    struct Point { QString band; QDateTime at; int number; QString call; };
    QList<Point> points;
    static const QRegularExpression serialPattern(QStringLiteral("^[0-9]{1,6}$"));
    for (const auto& record : records) {
        QString band=value(record,"BAND").toLower();
        if (band.isEmpty()) { bool ok=false; const double f=value(record,"FREQ").toDouble(&ok); if (ok && std::isfinite(f)) band=bands::fromMhz(f); }
        QString serial=value(record,"STX_STRING"); if (serial.isEmpty()) serial=value(record,"STX");
        bool ok=false; const int number=serial.toInt(&ok);
        const QString time=value(record,"TIME_ON"), date=value(record,"QSO_DATE");
        if (band.isEmpty() || !serialPattern.match(serial).hasMatch() || !ok || number<=0 || (time.size()!=4 && time.size()!=6)) continue;
        const QDate day=QDate::fromString(date,QStringLiteral("yyyyMMdd"));
        const QTime clock=QTime::fromString(time.leftJustified(6,QLatin1Char('0')),QStringLiteral("HHmmss"));
        const QDateTime at(day,clock,QTimeZone::UTC);
        if (at.isValid()) points.append({band,at,number,value(record,"CALL")});
    }
    std::sort(points.begin(),points.end(),[](const Point& a,const Point& b) { return a.band!=b.band ? a.band<b.band : a.at<b.at; });
    QList<SerialRegression> issues;
    QString band; QDateTime previousTime; int priorMax=0,groupMax=0;
    for (const auto& point:points) {
        if (point.band!=band) { band=point.band; previousTime={}; priorMax=groupMax=0; }
        if (!previousTime.isValid() || point.at!=previousTime) { priorMax=qMax(priorMax,groupMax); groupMax=0; previousTime=point.at; }
        if (point.number<priorMax) issues.append({band,priorMax,point.number,point.call});
        groupMax=qMax(groupMax,point.number);
    }
    return issues;
}

QString frequencyField(const QString& freqMhz, const QString& band)
{
    bool ok = false;
    const double mhz = freqMhz.trimmed().toDouble(&ok);
    // Sopra i 50 MHz Cabrillo non vuole la frequenza ma il nome della banda.
    QString b = band.trimmed().toLower();
    if (b.isEmpty() && ok && std::isfinite(mhz) && mhz >= 50.0)
        b = bands::fromMhz(mhz);
    static const QList<QPair<QString, QString>> vhf{
        {QStringLiteral("6m"), QStringLiteral("50")},     {QStringLiteral("4m"), QStringLiteral("70")},
        {QStringLiteral("2m"), QStringLiteral("144")},    {QStringLiteral("1.25m"), QStringLiteral("222")},
        {QStringLiteral("70cm"), QStringLiteral("432")},  {QStringLiteral("33cm"), QStringLiteral("902")},
        {QStringLiteral("23cm"), QStringLiteral("1.2G")}, {QStringLiteral("13cm"), QStringLiteral("2.3G")},
        {QStringLiteral("9cm"), QStringLiteral("3.4G")},  {QStringLiteral("6cm"), QStringLiteral("5.7G")},
        {QStringLiteral("3cm"), QStringLiteral("10G")}, {QStringLiteral("1.25cm"), QStringLiteral("24G")},
        {QStringLiteral("6mm"), QStringLiteral("47G")}, {QStringLiteral("4mm"), QStringLiteral("75G")},
        {QStringLiteral("2.5mm"), QStringLiteral("122G")}, {QStringLiteral("2mm"), QStringLiteral("134G")},
        {QStringLiteral("1mm"), QStringLiteral("241G")},
    };
    for (const auto& pair : vhf) {
        if (b == pair.first)
            return pair.second;
    }
    if (freqMhz.trimmed().isEmpty()) {
        if (b == QLatin1String("160m")) return QStringLiteral("1800");
        const QString standardBand=rttyBandCode(b);
        if (!standardBand.isEmpty()) return standardBand;
    }
    if (ok && mhz > 0.0)
        return QString::number(qRound(mhz * 1000.0));
    return QStringLiteral("0");
}

QString qsoLine(const Info& info, const AdifRecord& r)
{
    const QString call = value(r, "CALL").toUpper();
    const QString date = value(r, "QSO_DATE");
    const QString time = value(r, "TIME_ON");
    const bool validTime=(time.size()==4 || time.size()==6)
        && QTime::fromString(time,time.size()==4 ? QStringLiteral("hhmm") : QStringLiteral("hhmmss")).isValid();
    if (call.isEmpty() || date.size()!=8 || !QDate::fromString(date,QStringLiteral("yyyyMMdd")).isValid() || !validTime)
        return {};

    const QString myCall = info.callsign.trimmed().toUpper();
    // Lo scambio mandato: il numero progressivo se c'e', altrimenti la sezione o
    // la zona della testata.
    QString sent = value(r, "STX_STRING");
    if (sent.isEmpty())
        sent = value(r, "STX");
    if (sent.isEmpty())
        sent = info.location;
    QString rcvd = value(r, "SRX_STRING");
    if (rcvd.isEmpty())
        rcvd = value(r, "SRX");
    if (info.contest.trimmed().compare(QLatin1String("CQ-WW-RTTY"), Qt::CaseInsensitive) == 0) {
        sent = rttySent(info,r);
        rcvd = rttyReceived(r);
    }

    QString rstSent = value(r, "RST_SENT");
    QString rstRcvd = value(r, "RST_RCVD");
    const QString mode = modeCode(value(r, "MODE"), value(r, "SUBMODE"));
    if (rstSent.isEmpty())
        rstSent = mode == QLatin1String("PH") ? QStringLiteral("59") : QStringLiteral("599");
    if (rstRcvd.isEmpty())
        rstRcvd = mode == QLatin1String("PH") ? QStringLiteral("59") : QStringLiteral("599");

    const QString day = date.left(4) + QLatin1Char('-') + date.mid(4, 2) + QLatin1Char('-') + date.mid(6, 2);
    const QString frequency=info.contest.trimmed().compare(QLatin1String("CQ-WW-RTTY"),Qt::CaseInsensitive)==0 && value(r,"FREQ").isEmpty()
        ? rttyBandCode(value(r,"BAND")) : frequencyField(value(r,"FREQ"),value(r,"BAND"));
    const QStringList fields{padRight(frequency, 5),
                             pad(mode, 2), day, time.left(4),
                             myCall.leftJustified(13, QLatin1Char(' ')), rstSent.leftJustified(3, QLatin1Char(' ')), sent.leftJustified(6, QLatin1Char(' ')),
                             call.leftJustified(13, QLatin1Char(' ')), rstRcvd.leftJustified(3, QLatin1Char(' ')), rcvd.leftJustified(6, QLatin1Char(' '))};
    QString line=QStringLiteral("QSO: ") + fields.join(QLatin1Char(' '));
    const bool wpx=info.contest.trimmed().toUpper().startsWith(QLatin1String("CQ-WPX-"));
    const bool multiTwo=info.categoryOperator.trimmed().compare(QLatin1String("MULTI-TWO"),Qt::CaseInsensitive)==0 ||
        (info.categoryOperator.trimmed().compare(QLatin1String("MULTI-OP"),Qt::CaseInsensitive)==0 && info.categoryTransmitter.trimmed().compare(QLatin1String("TWO"),Qt::CaseInsensitive)==0);
    if (wpx && multiTwo) {
        if (line.size()>80) return {};
        line=line.leftJustified(80,QLatin1Char(' '))+value(r,"APP_DECOLOG_CONTEST_TX_ID");
    } else if (info.contest.trimmed().compare(QLatin1String("CQ-WW-RTTY"),Qt::CaseInsensitive)==0 &&
        info.categoryOperator.trimmed().startsWith(QLatin1String("MULTI-"),Qt::CaseInsensitive))
        line += QLatin1Char(' ') + value(r,"APP_DECOLOG_CONTEST_TX_ID");
    return line;
}

QByteArray write(const Info& info, const QList<AdifRecord>& qsos, QString* error)
{
    QStringList headerFields{info.contest,info.callsign,info.categoryOperator,info.categoryAssisted,info.categoryBand,
        info.categoryPower,info.categoryMode,info.categoryTransmitter,info.categoryOverlay,info.gridLocator,
        info.location,info.club,info.name,info.email,info.operators};
    headerFields.append(info.address); headerFields.append(info.soapbox);
    for (const QString& field : headerFields) {
        if (std::any_of(field.cbegin(),field.cend(),[](QChar c) { return !c.isPrint(); })) {
            if (error) *error=QCoreApplication::translate("Cabrillo", "A header field contains a control character; correct it before export.");
            return {};
        }
    }
    if (info.callsign.trimmed().isEmpty()) {
        if (error)
            *error = QCoreApplication::translate("Cabrillo", "The station callsign is missing");
        return {};
    }
    if (!validCallColumn(info.callsign.trimmed())) {
        if (error) *error = QCoreApplication::translate("Cabrillo", "The station callsign contains invalid characters.");
        return {};
    }
    if (info.contest.trimmed().isEmpty()) {
        if (error)
            *error = QCoreApplication::translate("Cabrillo", "The contest name is missing");
        return {};
    }
    if (info.contest.trimmed().compare(QLatin1String("CQ-WPX-RTTY"),Qt::CaseInsensitive)==0) {
        const QString mode=info.categoryMode.trimmed().toUpper();
        if (mode==QLatin1String("CW") || mode==QLatin1String("SSB") || mode==QLatin1String("FM")) {
            if (error) *error=QCoreApplication::translate("Cabrillo", "CQ WPX RTTY requires RTTY category mode.");
            return {};
        }
    }
    const QString namedContest=info.contest.trimmed().toUpper(), namedMode=info.categoryMode.trimmed().toUpper();
    if (namedContest==QLatin1String("ARRL-10") && info.categoryOperator.trimmed().compare(QLatin1String("SINGLE-OP"),Qt::CaseInsensitive)==0
        && namedMode!=QLatin1String("MIXED") && namedMode!=QLatin1String("CW") && namedMode!=QLatin1String("SSB")) {
        if (error) *error=QCoreApplication::translate("Cabrillo", "ARRL 10-Meter requires MIXED, CW or SSB as the mode category; phone contacts may include FM.");
        return {};
    }
    if (namedContest==QLatin1String("ARRL-10") && info.categoryOperator.trimmed().toUpper().startsWith(QLatin1String("MULTI-"))
        && namedMode!=QLatin1String("MIXED")) {
        if (error) *error=QCoreApplication::translate("Cabrillo", "ARRL 10-Meter multi-operator entries require the mixed mode category.");
        return {};
    }
    if (namedContest==QLatin1String("ARRL-10") && info.categoryOperator.trimmed().toUpper().startsWith(QLatin1String("MULTI-"))
        && info.operators.trimmed().isEmpty()) {
        if (error) *error=QCoreApplication::translate("Cabrillo", "ARRL 10-Meter multi-operator entries require the operator callsigns.");
        return {};
    }
    if (namedContest==QLatin1String("ARRL-10")) {
        const QString op=info.categoryOperator.trimmed().toUpper(), tx=info.categoryTransmitter.trimmed().toUpper();
        const QString band=categoryBandCode(info.categoryBand);
        if (band!=QLatin1String("ALL") && band!=QLatin1String("10M")) {
            if (error) *error=QCoreApplication::translate("Cabrillo", "ARRL 10-Meter requires the 10-meter band category."); return {};
        }
        if (op.startsWith(QLatin1String("MULTI-")) && info.categoryPower.trimmed().compare(QLatin1String("QRP"),Qt::CaseInsensitive)==0) {
            if (error) *error=QCoreApplication::translate("Cabrillo", "ARRL 10-Meter has no multi-operator QRP category."); return {};
        }
        if (op==QLatin1String("MULTI-TWO") || (op==QLatin1String("MULTI-OP") && tx==QLatin1String("TWO"))) {
            if (error) *error=QCoreApplication::translate("Cabrillo", "ARRL 10-Meter multi-operator entries use one transmitter."); return {};
        }
    }
    if ((namedContest==QLatin1String("CQ-WPX-CW") || namedContest==QLatin1String("CQ-WPX-SSB"))
        && info.categoryOperator.trimmed().toUpper().startsWith(QLatin1String("MULTI-")) && info.operators.trimmed().isEmpty()) {
        if (error) *error=QCoreApplication::translate("Cabrillo", "CQ WPX multi-operator entries require the operator callsigns.");
        return {};
    }
    if (namedContest==QLatin1String("CQ-WPX-CW") || namedContest==QLatin1String("CQ-WPX-SSB") || namedContest==QLatin1String("CQ-WPX-RTTY")) {
        const QString band=info.categoryBand.trimmed().toUpper();
        if (info.categoryOperator.trimmed().toUpper().startsWith(QLatin1String("MULTI-")) && band!=QLatin1String("ALL")) {
            if (error) *error=QCoreApplication::translate("Cabrillo", "CQ WPX multi-operator entries require the all band category.");
            return {};
        }
        const QStringList allowed{QStringLiteral("ALL"),QStringLiteral("80M"),QStringLiteral("40M"),QStringLiteral("20M"),QStringLiteral("15M"),QStringLiteral("10M")};
        if (!allowed.contains(band) && !(band==QLatin1String("160M") && namedContest!=QLatin1String("CQ-WPX-RTTY"))) {
            if (error) *error=QCoreApplication::translate("Cabrillo", "CQ WPX category band is not available for the selected contest.");
            return {};
        }
    }
    if ((namedContest==QLatin1String("CQ-WPX-CW") || namedContest==QLatin1String("CQ-WPX-SSB")) && !namedMode.isEmpty()
        && namedMode!=QLatin1String("MIXED") && namedMode!=namedContest.section(QLatin1Char('-'),2,2)) {
        if (error) *error=QCoreApplication::translate("Cabrillo", "CQ WPX category mode must match the selected contest.");
        return {};
    }
    const QString invalidCategory = categoryError(info);
    if (!invalidCategory.isEmpty()) {
        if (error)
            *error = invalidCategory;
        return {};
    }

    if (info.contest.trimmed().compare(QLatin1String("CQ-WW-RTTY"), Qt::CaseInsensitive) == 0) {
        const auto fail = [error](const char* message) {
            if (error) *error = QCoreApplication::translate("Cabrillo", message);
            return QByteArray{};
        };
        if (info.location.trimmed().isEmpty())
            return fail("CQ WW RTTY requires the station location in the Cabrillo header.");
        const bool multi=info.categoryOperator.trimmed().startsWith(QLatin1String("MULTI-"),Qt::CaseInsensitive);
        if (info.categoryMode.trimmed().compare(QLatin1String("FM"), Qt::CaseInsensitive) == 0 ||
            info.categoryMode.trimmed().compare(QLatin1String("CW"), Qt::CaseInsensitive) == 0 ||
            info.categoryMode.trimmed().compare(QLatin1String("SSB"), Qt::CaseInsensitive) == 0)
            return fail("CQ WW RTTY requires RTTY mode.");
        for (const AdifRecord& record : qsos) {
            const QString call=value(record,"CALL"), date=value(record,"QSO_DATE"), time=value(record,"TIME_ON");
            const bool validTime=(time.size()==4 || time.size()==6) && QTime::fromString(time,time.size()==4 ? QStringLiteral("hhmm") : QStringLiteral("hhmmss")).isValid();
            if (!validCallColumn(call) || date.size()!=8 || !QDate::fromString(date,QStringLiteral("yyyyMMdd")).isValid() || !validTime) {
                if (error) *error = QCoreApplication::translate("Cabrillo", "CQ WW RTTY: QSO %1 has a missing or invalid callsign, UTC date or time.").arg(call.isEmpty() ? QStringLiteral("?") : call);
                return {};
            }
            static const QRegularExpression report(QStringLiteral("^[0-9]{1,3}$"));
            const QString sentReport=value(record,"RST_SENT"), receivedReport=value(record,"RST_RCVD");
            if (!report.match(sentReport).hasMatch() || !report.match(receivedReport).hasMatch()) {
                if (error) *error = QCoreApplication::translate("Cabrillo", "CQ WW RTTY: QSO %1 has a missing or invalid sent or received signal report.").arg(call);
                return {};
            }
            bool freqOk=false; const double mhz=value(record,"FREQ").toDouble(&freqOk);
            const QString actualBand=freqOk && std::isfinite(mhz) ? bands::fromMhz(mhz) : QString();
            const QString recordedBand=value(record,"BAND").toLower();
            static const QSet<QString> allowedBands{QStringLiteral("80m"),QStringLiteral("40m"),QStringLiteral("20m"),QStringLiteral("15m"),QStringLiteral("10m")};
            const bool bandOnly=value(record,"FREQ").isEmpty();
            if ((bandOnly && !allowedBands.contains(recordedBand)) || (!bandOnly && (!allowedBands.contains(actualBand) || (!recordedBand.isEmpty() && recordedBand!=actualBand)))) {
                if (error) *error = QCoreApplication::translate("Cabrillo", "CQ WW RTTY: QSO %1 needs a contest band or a frequency consistent with its band.").arg(call);
                return {};
            }
            if (multi && value(record,"APP_DECOLOG_CONTEST_TX_ID") != QLatin1String("0") && value(record,"APP_DECOLOG_CONTEST_TX_ID") != QLatin1String("1")) {
                if (error) *error = QCoreApplication::translate("Cabrillo", "CQ WW RTTY: QSO %1 requires transmitter ID 0 or 1 in APP_DECOLOG_CONTEST_TX_ID.").arg(value(record,"CALL"));
                return {};
            }
            if (modeCode(value(record,"MODE"),value(record,"SUBMODE")) != QLatin1String("RY")) {
                if (error) *error = QCoreApplication::translate("Cabrillo", "CQ WW RTTY: QSO %1 is not in RTTY mode.").arg(value(record,"CALL"));
                return {};
            }
            if (!completeRttyExchange(rttySent(info,record)) || !completeRttyExchange(rttyReceived(record))) {
                if (error) *error = QCoreApplication::translate("Cabrillo", "CQ WW RTTY: QSO %1 requires sent and received exchanges with zone and location.").arg(value(record,"CALL"));
                return {};
            }
            if (info.location.trimmed().compare(QLatin1String("DX"),Qt::CaseInsensitive)==0 &&
                rttySent(info,record).section(QLatin1Char(' '),-1)!=QLatin1String("DX")) {
                if (error) *error = QCoreApplication::translate("Cabrillo", "CQ WW RTTY: QSO %1 has a sent location inconsistent with the DX station header.").arg(call);
                return {};
            }
            bool dxccOk=false; const int dxcc=value(record,"DXCC").toInt(&dxccOk);
            if (contestrules::isMaritimeMobile(call)) {
                if (!contestrules::checkExchange(contestrules::forId(QStringLiteral("CQ-WW-RTTY")),rttyReceived(record)).isEmpty()) {
                    if (error) *error = QCoreApplication::translate("Cabrillo", "CQ WW RTTY: QSO %1 requires sent and received exchanges with zone and location.").arg(call);
                    return {};
                }
            } else if (dxccOk && dxcc>0) {
                const QString received=rttyReceived(record);
                const QString location=received.section(QLatin1Char(' '),-1);
                const bool valid=(dxcc==1 || dxcc==291)
                    ? !contestrules::wveQth(received,QString(),dxcc).isEmpty()
                    : location==QLatin1String("DX");
                if (!valid) {
                    if (error) *error = QCoreApplication::translate("Cabrillo", "CQ WW RTTY: QSO %1 has a received location inconsistent with its recorded DXCC; review the log.").arg(value(record,"CALL"));
                    return {};
                }
            }
        }
    }

    QByteArray out;
    addLine(out, QStringLiteral("START-OF-LOG"), QStringLiteral("3.0"));
    addLine(out, QStringLiteral("CONTEST"), info.contest.toUpper());
    addLine(out, QStringLiteral("CALLSIGN"), info.callsign.toUpper());
    const QString op=info.categoryOperator.trimmed().toUpper();
    addLine(out, QStringLiteral("CATEGORY-OPERATOR"), op==QLatin1String("MULTI-ONE") || op==QLatin1String("MULTI-TWO") ? QStringLiteral("MULTI-OP") : info.categoryOperator);
    addLine(out, QStringLiteral("CATEGORY-ASSISTED"), info.categoryAssisted);
    addLine(out, QStringLiteral("CATEGORY-BAND"), namedContest==QLatin1String("ARRL-10") ? QStringLiteral("10M") : categoryBandCode(info.categoryBand));
    const QString categoryMode=info.categoryMode.trimmed().toUpper();
    addLine(out, QStringLiteral("CATEGORY-MODE"), (namedContest==QLatin1String("CQ-WPX-CW") || namedContest==QLatin1String("CQ-WPX-SSB")) ? namedContest.section(QLatin1Char('-'),2,2) : (info.contest.trimmed().compare(QLatin1String("CQ-WW-RTTY"),Qt::CaseInsensitive)==0 || info.contest.trimmed().compare(QLatin1String("CQ-WPX-RTTY"),Qt::CaseInsensitive)==0)
            && (categoryMode.isEmpty() || categoryMode==QLatin1String("MIXED") || categoryMode==QLatin1String("DIGITAL") || categoryMode==QLatin1String("DIGI"))
            ? QStringLiteral("RTTY") : categoryMode==QLatin1String("DIGITAL") ? QStringLiteral("DIGI") : categoryMode);
    addLine(out, QStringLiteral("CATEGORY-POWER"), info.categoryPower);
    addLine(out, QStringLiteral("CATEGORY-TRANSMITTER"), op==QLatin1String("MULTI-ONE") ? QStringLiteral("ONE") : op==QLatin1String("MULTI-TWO") ? QStringLiteral("TWO") : info.categoryTransmitter);
    addLine(out, QStringLiteral("CATEGORY-OVERLAY"), info.categoryOverlay);
    addLine(out, QStringLiteral("GRID-LOCATOR"), info.gridLocator.toUpper());
    addLine(out, QStringLiteral("LOCATION"), info.location);
    addLine(out, QStringLiteral("CLAIMED-SCORE"), info.claimedScore > 0 ? QString::number(info.claimedScore) : QString());
    addLine(out, QStringLiteral("CLUB"), info.club);
    addLine(out, QStringLiteral("NAME"), info.name);
    for (const QString& line : info.address)
        addLine(out, QStringLiteral("ADDRESS"), line);
    addLine(out, QStringLiteral("EMAIL"), info.email);
    addLine(out, QStringLiteral("OPERATORS"), info.operators.toUpper());
    addLine(out, QStringLiteral("CREATED-BY"),
            QStringLiteral("DecoDXLog %1").arg(QCoreApplication::applicationVersion()));
    for (const QString& line : info.soapbox)
        addLine(out, QStringLiteral("SOAPBOX"), line);

    int written = 0;
    QList<const AdifRecord*> exportOrder;
    exportOrder.reserve(qsos.size());
    for (const AdifRecord& record : qsos) exportOrder.append(&record);
    if (namedContest==QLatin1String("CQ-WPX-CW") || namedContest==QLatin1String("CQ-WPX-SSB") || namedContest==QLatin1String("CQ-WPX-RTTY")) {
        std::stable_sort(exportOrder.begin(),exportOrder.end(),[](const AdifRecord* a,const AdifRecord* b) {
            const QString left=value(*a,"QSO_DATE")+value(*a,"TIME_ON").leftJustified(6,QLatin1Char('0'));
            const QString right=value(*b,"QSO_DATE")+value(*b,"TIME_ON").leftJustified(6,QLatin1Char('0'));
            return left<right;
        });
    }
    for (const AdifRecord* selected : std::as_const(exportOrder)) {
        const AdifRecord& r=*selected;
        const QString contest=info.contest.trimmed().toUpper();
        if (contest==QLatin1String("ARRL-10")) {
            const QString mode=modeCode(value(r,"MODE"),value(r,"SUBMODE"));
            const QString station=value(r,"STATION_CALLSIGN");
            const auto contact=contestrules::arrl10ContactFromAdif(r);
            const QString propagation=contact.propagationMode.trimmed().toUpper();
            if ((!contact.receiveBand.trimmed().isEmpty() && contact.receiveBand.trimmed().compare(QLatin1String("10m"),Qt::CaseInsensitive)!=0)
                || contact.receiveFrequencyInvalid || (contact.receiveFrequencyHz>0 && (contact.receiveFrequencyHz<28000000 || contact.receiveFrequencyHz>=29700000))
                || propagation==QLatin1String("RPT") || propagation==QLatin1String("ECH") || propagation==QLatin1String("IRL")
                || propagation==QLatin1String("SAT") || !contact.satelliteName.trimmed().isEmpty()) {
                if (error) *error=QCoreApplication::translate("Cabrillo", "ARRL 10-Meter: QSO %1 has cross-band, relayed or satellite data, or an invalid receive frequency; review it before export.").arg(value(r,"CALL"));
                return {};
            }
            if (!station.isEmpty() && station.compare(info.callsign.trimmed(),Qt::CaseInsensitive)!=0) {
                if (error) *error=QCoreApplication::translate("Cabrillo", "ARRL 10-Meter: QSO %1 has a station callsign different from the header; review it before export.").arg(value(r,"CALL"));
                return {};
            }
            bool ok=false; const double mhz=value(r,"FREQ").toDouble(&ok);
            const QString band=value(r,"BAND").trimmed().toLower();
            if (!ok || !std::isfinite(mhz) || mhz<28.0 || mhz>=29.7 || (mhz>=28.0 && mhz<29.7 && qRound(mhz*1000.0)>=29700) || (!band.isEmpty() && band!=QLatin1String("10m"))
                || (mode!=QLatin1String("CW") && mode!=QLatin1String("PH") && mode!=QLatin1String("FM"))
                || (mode==QLatin1String("CW") && qRound(mhz*1000.0)>=28300)) {
                if (error) *error=QCoreApplication::translate("Cabrillo", "ARRL 10-Meter: QSO %1 has a missing or invalid contest frequency, band or mode; correct it before export.").arg(value(r,"CALL"));
                return {};
            }
        }
        if (contest==QLatin1String("ARRL-10") && (value(r,"RST_SENT").isEmpty() || value(r,"RST_RCVD").isEmpty())) {
            if (error) *error=QCoreApplication::translate("Cabrillo", "ARRL 10-Meter: QSO %1 is missing a sent or received signal report; correct it before export.").arg(value(r,"CALL"));
            return {};
        }
        if (contest==QLatin1String("ARRL-10")) {
            static const QRegularExpression report(QStringLiteral("\\A[A-Za-z0-9]{1,3}\\z"));
            if (!report.match(value(r,"RST_SENT")).hasMatch() || !report.match(value(r,"RST_RCVD")).hasMatch()) {
                if (error) *error=QCoreApplication::translate("Cabrillo", "ARRL 10-Meter: QSO %1 has a signal report that does not fit the Cabrillo field; correct it before export.").arg(value(r,"CALL"));
                return {};
            }
        }
        if (contest==QLatin1String("ARRL-10") && ((value(r,"STX_STRING").isEmpty() && value(r,"STX").isEmpty())
            || (value(r,"SRX_STRING").isEmpty() && value(r,"SRX").isEmpty()))) {
            if (error) *error=QCoreApplication::translate("Cabrillo", "ARRL 10-Meter: QSO %1 is missing a recorded sent or received exchange; correct it before export.").arg(value(r,"CALL"));
            return {};
        }
        if (contest==QLatin1String("ARRL-10")) {
            const QString sent=value(r,"STX_STRING").isEmpty() ? value(r,"STX") : value(r,"STX_STRING");
            const QString received=value(r,"SRX_STRING").isEmpty() ? value(r,"SRX") : value(r,"SRX_STRING");
            static const QRegularExpression exchange(QStringLiteral("\\A[A-Za-z0-9]{1,6}\\z"));
            if (!exchange.match(sent).hasMatch() || !exchange.match(received).hasMatch()) {
                if (error) *error=QCoreApplication::translate("Cabrillo", "ARRL 10-Meter: QSO %1 has an exchange that does not fit the Cabrillo field; correct it before export.").arg(value(r,"CALL"));
                return {};
            }
        }
        if (contest==QLatin1String("CQ-WPX-CW") || contest==QLatin1String("CQ-WPX-SSB") || contest==QLatin1String("CQ-WPX-RTTY")) {
            if (contest==QLatin1String("CQ-WPX-RTTY")) {
                QString band=value(r,"BAND").toLower();
                if (band.isEmpty()) { bool ok=false; const double f=value(r,"FREQ").toDouble(&ok); if (ok && std::isfinite(f)) band=bands::fromMhz(f); }
                const QStringList allowed{QStringLiteral("80m"),QStringLiteral("40m"),QStringLiteral("20m"),QStringLiteral("15m"),QStringLiteral("10m")};
                if (modeCode(value(r,"MODE"),value(r,"SUBMODE"))!=QLatin1String("RY") || !allowed.contains(band)) {
                    if (error) *error=QCoreApplication::translate("Cabrillo", "CQ WPX RTTY: QSO %1 has a mode or band outside the contest; review it before export.").arg(value(r,"CALL"));
                    return {};
                }
            }
            if (contest==QLatin1String("CQ-WPX-CW") || contest==QLatin1String("CQ-WPX-SSB")) {
                QString band=value(r,"BAND").toLower();
                if (band.isEmpty()) { bool ok=false; const double f=value(r,"FREQ").toDouble(&ok); if (ok && std::isfinite(f)) band=bands::fromMhz(f); }
                const QStringList allowed{QStringLiteral("160m"),QStringLiteral("80m"),QStringLiteral("40m"),QStringLiteral("20m"),QStringLiteral("15m"),QStringLiteral("10m")};
                const QString required=contest.endsWith(QLatin1String("-CW")) ? QStringLiteral("CW") : QStringLiteral("PH");
                const bool am=value(r,"MODE").compare(QLatin1String("AM"),Qt::CaseInsensitive)==0;
                if (am || modeCode(value(r,"MODE"),value(r,"SUBMODE"))!=required || !allowed.contains(band)) {
                    if (error) *error=QCoreApplication::translate("Cabrillo", "CQ WPX: QSO %1 has a mode or band outside the contest; review it before export.").arg(value(r,"CALL"));
                    return {};
                }
            }
            if (value(r,"RST_SENT").isEmpty() || value(r,"RST_RCVD").isEmpty()) {
                if (error) *error=QCoreApplication::translate("Cabrillo", "CQ WPX: QSO %1 is missing a sent or received signal report; correct it before export.").arg(value(r,"CALL"));
                return {};
            }
            static const QRegularExpression report(QStringLiteral("^[A-Za-z0-9]{1,3}$"));
            if (!report.match(value(r,"RST_SENT")).hasMatch() || !report.match(value(r,"RST_RCVD")).hasMatch()) {
                if (error) *error=QCoreApplication::translate("Cabrillo", "CQ WPX: QSO %1 has a signal report that does not fit the Cabrillo field; correct it before export.").arg(value(r,"CALL"));
                return {};
            }
            const QString op=info.categoryOperator.trimmed().toUpper(), tx=info.categoryTransmitter.trimmed().toUpper();
            if ((op==QLatin1String("MULTI-TWO") || (op==QLatin1String("MULTI-OP") && tx==QLatin1String("TWO")))
                && value(r,"APP_DECOLOG_CONTEST_TX_ID")!=QLatin1String("0") && value(r,"APP_DECOLOG_CONTEST_TX_ID")!=QLatin1String("1")) {
                if (error) *error=QCoreApplication::translate("Cabrillo", "CQ WPX: QSO %1 requires transmitter ID 0 or 1 for MULTI-TWO.").arg(value(r,"CALL"));
                return {};
            }
            QString sent=value(r,"STX_STRING");
            if (sent.isEmpty()) sent=value(r,"STX");
            static const QRegularExpression serial(QStringLiteral("^[0-9]{1,6}$"));
            if (!serial.match(sent).hasMatch() || sent.toInt()<=0) {
                if (error) *error=QCoreApplication::translate("Cabrillo", "CQ WPX: QSO %1 has no valid recorded sent serial; correct it before export.").arg(value(r,"CALL"));
                return {};
            }
            QString received=value(r,"SRX_STRING");
            if (received.isEmpty()) received=value(r,"SRX");
            if (!serial.match(received).hasMatch() || received.toInt()<=0) {
                if (error) *error=QCoreApplication::translate("Cabrillo", "CQ WPX: QSO %1 has no valid recorded received serial; correct it before export.").arg(value(r,"CALL"));
                return {};
            }
        }
        if (value(r,"MODE").isEmpty()) {
            if (error) *error = QCoreApplication::translate("Cabrillo", "QSO %1 has no mode; correct it before export.")
                .arg(value(r,"CALL").isEmpty() ? QStringLiteral("?") : value(r,"CALL"));
            return {};
        }
        const QString frequency=value(r,"FREQ");
        bool frequencyOk=false;
        const double mhz=frequency.toDouble(&frequencyOk);
        const bool invalidFrequency=!frequency.isEmpty() && (!frequencyOk || !std::isfinite(mhz) || mhz<=0 || mhz>2000000.0);
        const QString band=value(r,"BAND").toLower();
        const bool inconsistentBand=!frequency.isEmpty() && !invalidFrequency && !band.isEmpty() && bands::fromMhz(mhz)!=band;
        const QString frequencyOutput=invalidFrequency ? QString() : frequencyField(frequency,value(r,"BAND"));
        if (invalidFrequency || inconsistentBand || frequencyOutput.isEmpty() || frequencyOutput==QLatin1String("0") || frequencyOutput.size()>5) {
            if (error) *error = QCoreApplication::translate("Cabrillo", "QSO %1 has a missing or invalid frequency or band; correct it before export.")
                .arg(value(r,"CALL").isEmpty() ? QStringLiteral("?") : value(r,"CALL"));
            return {};
        }
        const auto invalidReport = [](const QString& report) {
            return std::any_of(report.cbegin(), report.cend(), [](QChar c) { return c.isSpace() || !c.isPrint(); });
        };
        if (invalidReport(value(r,"RST_SENT")) || invalidReport(value(r,"RST_RCVD"))) {
            if (error) *error = QCoreApplication::translate("Cabrillo", "QSO %1 has whitespace or control characters in a signal report; correct it before export.")
                .arg(value(r,"CALL").isEmpty() ? QStringLiteral("?") : value(r,"CALL"));
            return {};
        }
        const auto lineBreak = [](const QString& field) { return field.contains(QLatin1Char('\n')) || field.contains(QLatin1Char('\r')); };
        if (lineBreak(value(r,"STX_STRING")) || lineBreak(value(r,"STX")) ||
            lineBreak(value(r,"SRX_STRING")) || lineBreak(value(r,"SRX"))) {
            if (error) *error = QCoreApplication::translate("Cabrillo", "QSO %1 has a line break in its contest exchange; correct it before export.")
                .arg(value(r,"CALL").isEmpty() ? QStringLiteral("?") : value(r,"CALL"));
            return {};
        }
        if (!validCallColumn(value(r,"CALL"))) {
            if (error) *error = QCoreApplication::translate("Cabrillo", "QSO %1 has a missing or invalid callsign; correct it before export.")
                .arg(value(r,"CALL").isEmpty() ? QStringLiteral("?") : value(r,"CALL"));
            return {};
        }
        const QString line = qsoLine(info, r);
        if (line.isEmpty()) {
            const QString op=info.categoryOperator.trimmed().toUpper(), tx=info.categoryTransmitter.trimmed().toUpper();
            const QString date=value(r,"QSO_DATE"), time=value(r,"TIME_ON");
            const bool validDate=date.size()==8 && QDate::fromString(date,QStringLiteral("yyyyMMdd")).isValid();
            const bool validTime=(time.size()==4 || time.size()==6) && QTime::fromString(time,time.size()==4 ? QStringLiteral("hhmm") : QStringLiteral("hhmmss")).isValid();
            if (contest.startsWith(QLatin1String("CQ-WPX-")) && (op==QLatin1String("MULTI-TWO") || (op==QLatin1String("MULTI-OP") && tx==QLatin1String("TWO"))) && validDate && validTime) {
                if (error) *error=QCoreApplication::translate("Cabrillo", "CQ WPX: QSO %1 is too long to place the transmitter ID in column 81; review its fields.").arg(value(r,"CALL"));
                return {};
            }
            if (error) *error = QCoreApplication::translate("Cabrillo", "QSO %1 has a missing callsign or a missing or invalid date or time; correct it before export.")
                .arg(value(r,"CALL").isEmpty() ? QStringLiteral("?") : value(r,"CALL"));
            return {};
        }
        out += line.toUtf8() + '\n';
        ++written;
    }
    out += QByteArray("END-OF-LOG:\n");

    if (written == 0 && error)
        *error = QCoreApplication::translate("Cabrillo", "No usable QSO");
    return out;
}

} // namespace decolog::core::cabrillo
