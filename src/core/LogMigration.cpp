#include "core/LogMigration.h"
#include <QStringDecoder>

#include "core/Bands.h"
#include "core/LogDatabase.h"

#include <QCoreApplication>
#include <QDate>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QSqlRecord>
#include <QThread>
#include <QTime>
#include <QUuid>
#include <cmath>

namespace decolog::core::migration {

bool estimateImport(const LogDatabase& source,const QByteArray& adif,ImportResult* result,QString* error,const std::function<bool()>& cancelled)
{
    if (error) error->clear();
    auto fail=[&](const QString& message) { if (error) *error=message; return false; };
    if (!source.isOpen() || !result || adif.isEmpty()) return fail(QStringLiteral("Invalid import preview request"));
    if (cancelled && cancelled()) return fail(QStringLiteral("Import preview cancelled"));
    LogDatabase probe; if (!probe.open(QStringLiteral(":memory:"))) return fail(probe.lastError());
    probe.setDedupWindows(source.dedupWindowSeconds(false),source.dedupWindowSeconds(true));
    QSqlDatabase src=source.connection(), dst=probe.connection();
    if (!src.transaction()) return fail(src.lastError().text());
    if (!dst.transaction()) { src.rollback(); return fail(dst.lastError().text()); }
    QSqlQuery read(src), write(dst); read.setForwardOnly(true);
    if (!read.exec(QStringLiteral("SELECT id,call,band,mode,submode,qso_datetime_on FROM qso WHERE deleted=0")) ||
        !write.prepare(QStringLiteral("INSERT INTO qso(uuid,call,band,mode,submode,qso_datetime_on,source,created_at,updated_at) VALUES(?,?,?,?,?,?,'preview','preview','preview')"))) {
        const QString message=read.lastError().isValid()?read.lastError().text():write.lastError().text(); dst.rollback(); src.rollback(); return fail(message);
    }
    while (read.next()) {
        if (cancelled && cancelled()) { read.finish(); write.finish(); dst.rollback(); src.rollback(); return fail(QStringLiteral("Import preview cancelled")); }
        write.bindValue(0,QStringLiteral("preview-%1").arg(read.value(0).toLongLong()));
        for (int i=1;i<6;++i) write.bindValue(i,read.value(i));
        if (!write.exec()) { const QString message=write.lastError().text(); dst.rollback(); src.rollback(); return fail(message); }
    }
    if (read.lastError().isValid()) { const QString message=read.lastError().text(); dst.rollback(); src.rollback(); return fail(message); }
    read.finish(); write.finish();
    if (!src.rollback()) { const QString message=src.lastError().text(); dst.rollback(); return fail(message); }
    if (!dst.commit()) { const QString message=dst.lastError().text(); dst.rollback(); return fail(message); }
    *result=probe.importAdif(adif,QStringLiteral("preview"),0,{},128,cancelled);
    if (result->cancelled) return fail(QStringLiteral("Import preview cancelled"));
    const int expected=adif::parse(adif).records.size();
    if (result->read!=expected || result->inserted+result->duplicates+result->invalid!=expected || result->errors.size()>qMin(result->invalid,20))
        return fail(result->errors.isEmpty() ? QStringLiteral("Incomplete import preview") : result->errors.join(QStringLiteral("; ")));
    return true;
}

namespace {

// Il nome di una colonna, senza spazi, trattini e maiuscole: "RST Sent",
// "rst_sent" e "RSTSENT" sono la stessa cosa.
QString squash(const QString& name)
{
    QString out;
    for (const QChar c : name) {
        if (c.isLetterOrNumber())
            out += c.toLower();
    }
    return out;
}

// Le colonne che si riconoscono, verso il campo ADIF.
const QHash<QString, QString>& csvColumns()
{
    static const QHash<QString, QString> map{
        {QStringLiteral("call"), QStringLiteral("CALL")},
        {QStringLiteral("callsign"), QStringLiteral("CALL")},
        {QStringLiteral("nominativo"), QStringLiteral("CALL")},
        {QStringLiteral("date"), QStringLiteral("QSO_DATE")},
        {QStringLiteral("qsodate"), QStringLiteral("QSO_DATE")},
        {QStringLiteral("data"), QStringLiteral("QSO_DATE")},
        {QStringLiteral("time"), QStringLiteral("TIME_ON")},
        {QStringLiteral("timeon"), QStringLiteral("TIME_ON")},
        {QStringLiteral("utc"), QStringLiteral("TIME_ON")},
        {QStringLiteral("ora"), QStringLiteral("TIME_ON")},
        {QStringLiteral("timeoff"), QStringLiteral("TIME_OFF")},
        {QStringLiteral("band"), QStringLiteral("BAND")},
        {QStringLiteral("banda"), QStringLiteral("BAND")},
        {QStringLiteral("bandrx"), QStringLiteral("BAND_RX")},
        {QStringLiteral("rxband"), QStringLiteral("BAND_RX")},
        {QStringLiteral("freq"), QStringLiteral("FREQ")},
        {QStringLiteral("frequency"), QStringLiteral("FREQ")},
        {QStringLiteral("frequenza"), QStringLiteral("FREQ")},
        {QStringLiteral("mhz"), QStringLiteral("FREQ")},
        {QStringLiteral("freqrx"), QStringLiteral("FREQ_RX")},
        {QStringLiteral("rxfreq"), QStringLiteral("FREQ_RX")},
        {QStringLiteral("rxfrequency"), QStringLiteral("FREQ_RX")},
        {QStringLiteral("receivefrequency"), QStringLiteral("FREQ_RX")},
        {QStringLiteral("mode"), QStringLiteral("MODE")},
        {QStringLiteral("modo"), QStringLiteral("MODE")},
        {QStringLiteral("submode"), QStringLiteral("SUBMODE")},
        {QStringLiteral("rstsent"), QStringLiteral("RST_SENT")},
        {QStringLiteral("rsts"), QStringLiteral("RST_SENT")},
        {QStringLiteral("sent"), QStringLiteral("RST_SENT")},
        {QStringLiteral("rstinviato"), QStringLiteral("RST_SENT")},
        {QStringLiteral("rstrcvd"), QStringLiteral("RST_RCVD")},
        {QStringLiteral("rstr"), QStringLiteral("RST_RCVD")},
        {QStringLiteral("rcvd"), QStringLiteral("RST_RCVD")},
        {QStringLiteral("rstricevuto"), QStringLiteral("RST_RCVD")},
        {QStringLiteral("name"), QStringLiteral("NAME")},
        {QStringLiteral("nome"), QStringLiteral("NAME")},
        {QStringLiteral("qth"), QStringLiteral("QTH")},
        {QStringLiteral("grid"), QStringLiteral("GRIDSQUARE")},
        {QStringLiteral("gridsquare"), QStringLiteral("GRIDSQUARE")},
        {QStringLiteral("locator"), QStringLiteral("GRIDSQUARE")},
        {QStringLiteral("locatore"), QStringLiteral("GRIDSQUARE")},
        {QStringLiteral("comment"), QStringLiteral("COMMENT")},
        {QStringLiteral("comments"), QStringLiteral("COMMENT")},
        {QStringLiteral("commento"), QStringLiteral("COMMENT")},
        {QStringLiteral("note"), QStringLiteral("NOTES")},
        {QStringLiteral("notes"), QStringLiteral("NOTES")},
        {QStringLiteral("country"), QStringLiteral("COUNTRY")},
        {QStringLiteral("paese"), QStringLiteral("COUNTRY")},
        {QStringLiteral("dxcc"), QStringLiteral("DXCC")},
        {QStringLiteral("state"), QStringLiteral("STATE")},
        {QStringLiteral("provincia"), QStringLiteral("STATE")},
        {QStringLiteral("iota"), QStringLiteral("IOTA")},
        {QStringLiteral("pota"), QStringLiteral("POTA_REF")},
        {QStringLiteral("sota"), QStringLiteral("SOTA_REF")},
        {QStringLiteral("power"), QStringLiteral("TX_PWR")},
        {QStringLiteral("txpwr"), QStringLiteral("TX_PWR")},
        {QStringLiteral("potenza"), QStringLiteral("TX_PWR")},
        {QStringLiteral("operator"), QStringLiteral("OPERATOR")},
        {QStringLiteral("mycall"), QStringLiteral("STATION_CALLSIGN")},
        {QStringLiteral("stationcallsign"), QStringLiteral("STATION_CALLSIGN")},
    };
    return map;
}

// Una riga CSV con le virgolette: "a, b",c → [a, b] [c].
QStringList splitCsv(const QString& line, QChar sep, bool trim = true)
{
    QStringList out;
    QString cell;
    bool quoted = false;
    for (qsizetype i = 0; i < line.size(); ++i) {
        const QChar c = line.at(i);
        if (quoted) {
            if (c == QLatin1Char('"')) {
                if (i + 1 < line.size() && line.at(i + 1) == QLatin1Char('"')) {
                    cell += QLatin1Char('"');
                    ++i;
                } else {
                    quoted = false;
                }
            } else {
                cell += c;
            }
        } else if (c == QLatin1Char('"')) {
            quoted = true;
        } else if (c == sep) {
            out << (trim ? cell.trimmed() : cell);
            cell.clear();
        } else {
            cell += c;
        }
    }
    out << (trim ? cell.trimmed() : cell);
    return out;
}

bool validCsvQuotes(const QString& line,QChar sep)
{
    enum class State { Start, Unquoted, Quoted, Closed } state=State::Start;
    for (qsizetype i=0;i<line.size();++i) {
        const QChar c=line.at(i);
        if (state==State::Quoted) {
            if (c==QLatin1Char('"')) {
                if (i+1<line.size() && line.at(i+1)==QLatin1Char('"')) ++i; else state=State::Closed;
            }
        } else if (c==sep) state=State::Start;
        else if (state==State::Start && c==QLatin1Char('"')) state=State::Quoted;
        else if (c==QLatin1Char('"')) return false;
        else if (state==State::Closed && !c.isSpace()) return false;
        else if (state==State::Start && !c.isSpace()) state=State::Unquoted;
    }
    return state!=State::Quoted;
}

QString dateToAdif(const QString& text)
{
    const QString t = text.trimmed();
    if (t.size()>10 && t.at(10)!=QLatin1Char('T') && t.at(10)!=QLatin1Char(' ')) return {};
    for (const char* format : {"yyyy-MM-dd", "yyyyMMdd", "dd/MM/yyyy", "dd.MM.yyyy", "dd-MM-yyyy", "yyyy/MM/dd"}) {
        const QDate d = QDate::fromString(t.left(10), QLatin1String(format));
        if (d.isValid())
            return d.toString(QStringLiteral("yyyyMMdd"));
    }
    // "2026-09-28 12:03:00" o "2026-09-28T12:03": la data e basta.
    const QDateTime dt = QDateTime::fromString(t, Qt::ISODate);
    return dt.isValid() ? dt.date().toString(QStringLiteral("yyyyMMdd")) : QString();
}

QString timeToAdif(const QString& text)
{
    QString t = text.trimmed();
    // When a date is included, validate it before extracting the time.
    if (t.contains(QLatin1Char('T')) || t.contains(QLatin1Char(' '))) {
        if (t.size()<=11 || (t.at(10)!=QLatin1Char('T') && t.at(10)!=QLatin1Char(' ')) || dateToAdif(t.left(10)).isEmpty()) return {};
        t=t.mid(11).trimmed();
        if (t.contains(QLatin1Char('T')) || t.contains(QLatin1Char(' '))) return {};
    }
    for (const char* format : {"HH:mm:ss", "HH:mm", "HHmmss", "HHmm", "H:mm"}) {
        const QTime h = QTime::fromString(t, QLatin1String(format));
        if (h.isValid())
            return h.toString(QStringLiteral("HHmmss"));
    }
    const QTime iso = QTime::fromString(t, Qt::ISODateWithMs);
    if (iso.isValid()) return iso.toString(QStringLiteral("HHmmss"));
    return {};
}

} // namespace

QList<AdifRecord> readCsv(const QByteArray& data, QString* error)
{
    QList<AdifRecord> out;
    if (error)
        error->clear();
    QString text;
    if (data.startsWith(QByteArray::fromHex("fffe0000")) || data.startsWith(QByteArray::fromHex("0000feff"))) {
        if (error) *error = QCoreApplication::translate("LogMigration", "UTF-32 CSV is not supported");
        return {};
    }
    const bool little = data.startsWith(QByteArray::fromHex("fffe"));
    const bool big = data.startsWith(QByteArray::fromHex("feff"));
    if (little || big) {
        const auto encoding = little ? QStringConverter::Utf16LE : QStringConverter::Utf16BE;
        const QByteArray payload = data.mid(2);
        QStringDecoder decoder(encoding);
        text = decoder(payload);
        QStringEncoder encoder(encoding);
        bool unpaired = false;
        for (qsizetype i = 0; i < text.size(); ++i) {
            if (text.at(i).isHighSurrogate()) {
                if (i + 1 >= text.size() || !text.at(i + 1).isLowSurrogate()) { unpaired = true; break; }
                ++i;
            } else if (text.at(i).isLowSurrogate()) { unpaired = true; break; }
        }
        if (decoder.hasError() || unpaired || encoder(text) != payload) {
            if (error) *error = QCoreApplication::translate("LogMigration", "CSV declares UTF-16 but contains invalid or incomplete data");
            return {};
        }
    } else {
        QStringDecoder decoder(QStringDecoder::Utf8);
        text = decoder(data);
        if (decoder.hasError() && data.startsWith("\xef\xbb\xbf")) {
            if (error)
                *error = QCoreApplication::translate("LogMigration", "CSV declares UTF-8 but contains invalid byte sequences");
            return {};
        }
        if (decoder.hasError())
            text = QString::fromLatin1(data);
    }
    if (text.startsWith(QChar(0xFEFF)))
        text.remove(0, 1);
    // A quoted CSV field may contain line breaks. Keep logical records intact
    // and retain their physical start line for diagnostics.
    QStringList lines; QList<int> lineNumbers; QString line; bool quoted=false;
    int physicalLine=1, recordStart=1;
    for (qsizetype i=0;i<text.size();++i) {
        const QChar c=text.at(i);
        if (c==QLatin1Char('"')) {
            line+=c;
            if (quoted && i+1<text.size() && text.at(i+1)==QLatin1Char('"')) line+=text.at(++i);
            else quoted=!quoted;
        } else if (c==QLatin1Char('\n')) {
            if (quoted) line+=c;
            else { if (line.endsWith(QLatin1Char('\r'))) line.chop(1); lines.append(line); lineNumbers.append(recordStart); line.clear(); recordStart=physicalLine+1; }
            ++physicalLine;
        } else line+=c;
    }
    if (quoted) { if (error) *error=QCoreApplication::translate("LogMigration","row %1: unclosed quoted field").arg(recordStart); return {}; }
    if (!line.isEmpty()) { lines.append(line); lineNumbers.append(recordStart); }
    while (!lines.isEmpty() && lines.first().trimmed().isEmpty()) { lines.removeFirst(); lineNumbers.removeFirst(); }
    if (lines.isEmpty()) {
        if (error)
            *error = QStringLiteral("empty file");
        return out;
    }
    // Il separatore: quello che nella prima riga c'e' di piu'.
    const QString head = lines.first();
    QChar sep = QLatin1Char(',');
    const auto unquotedCount=[&head](QChar separator) {
        int count=0; bool inside=false;
        for (qsizetype i=0;i<head.size();++i) {
            if (head.at(i)==QLatin1Char('"')) {
                if (inside && i+1<head.size() && head.at(i+1)==QLatin1Char('"')) ++i; else inside=!inside;
            } else if (!inside && head.at(i)==separator) ++count;
        }
        return count;
    };
    int best = unquotedCount(QLatin1Char(','));
    for (const QChar c : {QChar(QLatin1Char(';')), QChar(QLatin1Char('\t'))}) {
        if (unquotedCount(c) > best) {
            best = unquotedCount(c);
            sep = c;
        }
    }
    for (qsizetype i=0;i<lines.size();++i) {
        if (!validCsvQuotes(lines.at(i),sep)) {
            if (error) *error=QCoreApplication::translate("LogMigration","row %1: invalid CSV quoting").arg(lineNumbers.at(i));
            return {};
        }
    }
    QStringList fields, frequencyUnits;
    const QStringList headers=splitCsv(head,sep);
    for (const QString& column : headers) {
        const QString normalized=squash(column);
        QString field = csvColumns().value(normalized);
        QString unit;
        for (const QString& suffix : {QStringLiteral("mhz"),QStringLiteral("khz"),QStringLiteral("hz")}) {
            if (!normalized.endsWith(suffix)) continue;
            const QString base=normalized.left(normalized.size()-suffix.size());
            const QString mapped=base.isEmpty() && suffix==QLatin1String("mhz") ? QStringLiteral("FREQ") : csvColumns().value(base);
            if (mapped==QLatin1String("FREQ") || mapped==QLatin1String("FREQ_RX")) { field=mapped; unit=suffix; }
            break;
        }
        // Una colonna che ha gia' il nome ADIF resta com'e'.
        if (field.isEmpty() && column.trimmed().contains(QLatin1Char('_')))
            field = column.trimmed().toUpper();
        if (field.isEmpty() && squash(column) == QLatin1String("call"))
            field = QStringLiteral("CALL");
        fields << field;
        frequencyUnits << unit;
    }
    if (!fields.contains(QStringLiteral("CALL"))) {
        if (error)
            *error = QStringLiteral("no Call column in the first line");
        return out;
    }
    for (qsizetype l = 1; l < lines.size(); ++l) {
        if (lines.at(l).trimmed().isEmpty())
            continue;
        const QStringList cells = splitCsv(lines.at(l), sep);
        const QStringList sourceCells = splitCsv(lines.at(l), sep, false);
        QHash<QString,QString> recordedBands;
        for (qsizetype i=0;i<cells.size() && i<fields.size();++i)
            if ((fields.at(i)==QLatin1String("BAND") || fields.at(i)==QLatin1String("BAND_RX")) && !cells.at(i).trimmed().isEmpty()) {
                const QString band=cells.at(i).trimmed().toLower();
                if (!recordedBands.contains(fields.at(i))) recordedBands.insert(fields.at(i),band);
                else if (recordedBands.value(fields.at(i))!=band) {
                    if (error) *error=QCoreApplication::translate("LogMigration","row %1: conflicting values for mapped field %2").arg(lineNumbers.at(l)).arg(fields.at(i)); return {};
                }
            }
        for (qsizetype i=fields.size(); i<cells.size(); ++i) {
            if (!sourceCells.at(i).isEmpty()) {
                if (error) *error=QCoreApplication::translate("LogMigration","row %1: extra CSV values have no column header").arg(lineNumbers.at(l));
                return {};
            }
        }
        // Offset-bearing date/time must be converted as one instant.
        QString zonedDateTime, dateValue, timeValue, endDateValue, endTimeValue;
        int dateColumns = 0, timeColumns = 0, endDateColumns = 0, endTimeColumns = 0;
        bool endTime = false, separateZoned = false;
        static const QRegularExpression zoneSuffix(QStringLiteral("(?:Z|[+-].*)$"), QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression numericOffset(QStringLiteral("[+-]"));
        const auto hasTimeOffset = [&](const QString& value) {
            const qsizetype separator = qMax(value.lastIndexOf(QLatin1Char('T')), value.lastIndexOf(QLatin1Char(' ')));
            return numericOffset.match(separator >= 0 ? value.mid(separator + 1) : value).hasMatch();
        };
        static const QRegularExpression separateIsoTime(QStringLiteral("^\\d{2}:\\d{2}(?::\\d{2}(?:\\.\\d+)?)?(?:[+-]\\d{2}:\\d{2}|Z)$"), QRegularExpression::CaseInsensitiveOption);
        const auto hasExplicitTimeZone = [&](const QString& value) {
            return hasTimeOffset(value) || (value.contains(QLatin1Char(':')) && value.endsWith(QLatin1Char('Z'), Qt::CaseInsensitive));
        };
        for (qsizetype i = 0; i < cells.size() && i < fields.size(); ++i) {
            const QString value = cells.at(i).trimmed();
            if (value.isEmpty()) continue;
            const QString field = fields.at(i);
            if (field == QLatin1String("TIME_ON")) { ++timeColumns; timeValue = value; }
            if (field == QLatin1String("TIME_OFF")) { endTime = true; ++endTimeColumns; endTimeValue = value; }
            if (field == QLatin1String("QSO_DATE_OFF")) { endTime = true; ++endDateColumns; endDateValue = value; }
            if (field == QLatin1String("QSO_DATE")) {
                ++dateColumns; dateValue = value;
                if (value.size() > 10 && zoneSuffix.match(value.mid(10)).hasMatch()) zonedDateTime = value;
            }
        }
        QDateTime endInstant;
        QString originalEnd;
        if (endTime && (hasExplicitTimeZone(endTimeValue) || !zonedDateTime.isEmpty() || hasExplicitTimeZone(timeValue))) {
            QDate endDate;
            for (const char* format : {"yyyy-MM-dd", "yyyyMMdd", "dd/MM/yyyy", "dd.MM.yyyy", "dd-MM-yyyy", "yyyy/MM/dd"}) {
                endDate = QDate::fromString(endDateValue, QLatin1String(format));
                if (endDate.isValid()) break;
            }
            if (endDateColumns != 1 || endTimeColumns != 1 || !endDate.isValid() || !separateIsoTime.match(endTimeValue).hasMatch()) {
                if (error) *error = QCoreApplication::translate("LogMigration", "row %1: offset end time requires a separate date and explicit offset").arg(lineNumbers.at(l));
                return {};
            }
            QString isoEndTime = endTimeValue;
            if (isoEndTime.endsWith(QLatin1Char('z'))) isoEndTime[isoEndTime.size()-1] = QLatin1Char('Z');
            endInstant = QDateTime::fromString(endDate.toString(Qt::ISODate) + QLatin1Char('T') + isoEndTime, Qt::ISODateWithMs);
            if (!endInstant.isValid() || endInstant.timeSpec() == Qt::LocalTime) {
                if (error) *error = QCoreApplication::translate("LogMigration", "row %1: invalid end timestamp or offset").arg(lineNumbers.at(l));
                return {};
            }
            endInstant = endInstant.toUTC();
            originalEnd = endDateValue + QLatin1Char(' ') + endTimeValue;
        }
        const bool combinedTimeZoned = timeColumns==1 && hasExplicitTimeZone(timeValue)
            && timeValue.size()>10 && (timeValue.at(10)==QLatin1Char('T') || timeValue.at(10)==QLatin1Char(' '));
        if (combinedTimeZoned) {
            const QString embeddedDate=dateToAdif(timeValue.left(10));
            if (dateColumns>1 || !zonedDateTime.isEmpty() || embeddedDate.isEmpty() ||
                (dateColumns==1 && (dateValue.size()>10 || dateToAdif(dateValue)!=embeddedDate))) {
                if (error) *error=QCoreApplication::translate("LogMigration", "row %1: combined start date conflicts with separate start date").arg(lineNumbers.at(l));
                return {};
            }
            zonedDateTime=timeValue;
        }
        const bool separateOffset = hasExplicitTimeZone(timeValue) && !combinedTimeZoned;
        if (separateOffset) {
            if (!separateIsoTime.match(timeValue).hasMatch() || dateColumns != 1 || timeColumns != 1 || (endTime && !endInstant.isValid()) || !zonedDateTime.isEmpty()) {
                if (error) *error = QCoreApplication::translate("LogMigration", "row %1: unsupported or ambiguous separate timestamp and offset").arg(lineNumbers.at(l));
                return {};
            }
            QDate date;
            for (const char* format : {"yyyy-MM-dd", "yyyyMMdd", "dd/MM/yyyy", "dd.MM.yyyy", "dd-MM-yyyy", "yyyy/MM/dd"}) {
                date = QDate::fromString(dateValue, QLatin1String(format));
                if (date.isValid()) break;
            }
            if (!date.isValid()) {
                if (error) *error = QCoreApplication::translate("LogMigration", "row %1: separate offset time requires one valid date").arg(lineNumbers.at(l));
                return {};
            }
            zonedDateTime = dateValue + QLatin1Char(' ') + timeValue;
            separateZoned = true;
        }
        QDateTime instant;
        if (!zonedDateTime.isEmpty()) {
            if ((!separateZoned && !combinedTimeZoned && timeColumns != 0) || (endTime && !endInstant.isValid()) || (combinedTimeZoned ? dateColumns>1 : dateColumns!=1)) {
                if (error) *error = QCoreApplication::translate("LogMigration", "row %1: offset timestamp conflicts with separate date or time, or an end time requiring conversion").arg(lineNumbers.at(l));
                return {};
            }
            QString iso = zonedDateTime;
            if (separateZoned) {
                QDate date;
                for (const char* format : {"yyyy-MM-dd", "yyyyMMdd", "dd/MM/yyyy", "dd.MM.yyyy", "dd-MM-yyyy", "yyyy/MM/dd"}) {
                    date = QDate::fromString(dateValue, QLatin1String(format));
                    if (date.isValid()) break;
                }
                iso = date.toString(Qt::ISODate) + QLatin1Char('T') + timeValue;
            } else if (iso.size() > 10 && iso[10] == QLatin1Char(' ')) iso[10] = QLatin1Char('T');
            if (iso.endsWith(QLatin1Char('z'))) iso[iso.size()-1] = QLatin1Char('Z');
            instant = QDateTime::fromString(iso, Qt::ISODateWithMs);
            if (!instant.isValid() || instant.timeSpec() == Qt::LocalTime) {
                if (error) *error = QCoreApplication::translate("LogMigration", "row %1: invalid timestamp or UTC offset").arg(lineNumbers.at(l));
                return {};
            }
            instant = instant.toUTC();
        }
        if (endInstant.isValid() && !instant.isValid()) {
            if (error) *error = QCoreApplication::translate("LogMigration", "row %1: offset end timestamp requires explicit offset on start").arg(lineNumbers.at(l));
            return {};
        }
        if (endInstant.isValid() && endInstant < instant) {
            if (error) *error = QCoreApplication::translate("LogMigration", "row %1: end timestamp precedes start").arg(lineNumbers.at(l));
            return {};
        }
        AdifRecord r;
        QJsonArray unmapped;
        QHash<QString,QString> mappedValues;
        for (qsizetype i = 0; i < cells.size() && i < fields.size(); ++i) {
            const QString field = fields.at(i);
            QString value = cells.at(i);
            if (field.isEmpty() && !sourceCells.at(i).isEmpty())
                unmapped.append(QJsonObject{{QStringLiteral("column"),int(i+1)},{QStringLiteral("header"),headers.at(i)},{QStringLiteral("value"),sourceCells.at(i)}});
            if (field.isEmpty() || value.isEmpty())
                continue;
            if (endInstant.isValid() && (field == QLatin1String("QSO_DATE_OFF") || field == QLatin1String("TIME_OFF"))) continue;
            if (field == QLatin1String("QSO_DATE")) {
                if (instant.isValid()) continue;
                // Una colonna "Data" con anche l'ora: l'ora va a TIME_ON se manca.
                if (value.size() > 10) {
                    const QString timePart=value.mid(11).trimmed();
                    const QString time = (value.at(10)==QLatin1Char('T') || value.at(10)==QLatin1Char(' '))
                        && !timePart.contains(QLatin1Char('T')) && !timePart.contains(QLatin1Char(' '))
                        ? timeToAdif(timePart) : QString();
                    if (time.isEmpty()) { if (error) *error=QCoreApplication::translate("LogMigration","row %1: invalid start time").arg(lineNumbers.at(l)); return {}; }
                    if (r.contains(QStringLiteral("TIME_ON")) && r.value(QStringLiteral("TIME_ON"))!=time) {
                        if (error) *error=QCoreApplication::translate("LogMigration","row %1: conflicting values for mapped field %2").arg(lineNumbers.at(l)).arg(QStringLiteral("TIME_ON")); return {};
                    }
                    r.set(QStringLiteral("TIME_ON"),time); mappedValues.insert(QStringLiteral("TIME_ON"),time);
                }
                value = dateToAdif(value);
                if (value.isEmpty()) { if (error) *error=QCoreApplication::translate("LogMigration","row %1: invalid start date").arg(lineNumbers.at(l)); return {}; }
            } else if (field == QLatin1String("QSO_DATE_OFF")) {
                QDate endDate;
                for (const char* format : {"yyyy-MM-dd", "yyyyMMdd", "dd/MM/yyyy", "dd.MM.yyyy", "dd-MM-yyyy", "yyyy/MM/dd"}) {
                    endDate = QDate::fromString(value.trimmed(), QLatin1String(format));
                    if (endDate.isValid()) break;
                }
                if (!endDate.isValid()) {
                    if (error) *error = QCoreApplication::translate("LogMigration", "row %1: invalid end date").arg(lineNumbers.at(l));
                    return {};
                }
                value = endDate.toString(QStringLiteral("yyyyMMdd"));
            } else if (field == QLatin1String("TIME_ON") || field == QLatin1String("TIME_OFF")) {
                if (instant.isValid() && field == QLatin1String("TIME_ON")) continue;
                if (field == QLatin1String("TIME_OFF")) {
                    const QString raw=value.trimmed(); QTime time;
                    for (const char* format : {"HH:mm:ss", "HH:mm", "HHmmss", "HHmm", "H:mm"}) {
                        time=QTime::fromString(raw, QLatin1String(format));
                        if (time.isValid()) break;
                    }
                    if (!time.isValid()) {
                        QString iso=raw;
                        if (iso.size()>10 && iso[10]==QLatin1Char(' ')) iso[10]=QLatin1Char('T');
                        const auto datetime=QDateTime::fromString(iso, Qt::ISODateWithMs);
                        if (datetime.isValid() && datetime.timeSpec()==Qt::LocalTime) {
                            const QString combinedDate=datetime.date().toString(QStringLiteral("yyyyMMdd"));
                            if (endDateColumns>1 || (endDateColumns==1 && dateToAdif(endDateValue)!=combinedDate)) {
                                if (error) *error=QCoreApplication::translate("LogMigration", "row %1: combined end date conflicts with separate end date").arg(lineNumbers.at(l));
                                return {};
                            }
                            r.set(QStringLiteral("QSO_DATE_OFF"),combinedDate);
                            time=datetime.time();
                        }
                    }
                    if (!time.isValid()) {
                        if (error) *error=QCoreApplication::translate("LogMigration", "row %1: invalid end time").arg(lineNumbers.at(l));
                        return {};
                    }
                    value=time.toString(QStringLiteral("HHmmss"));
                } else {
                    const QString raw=value.trimmed();
                    if (raw.size()>10 && (raw.at(10)==QLatin1Char('T') || raw.at(10)==QLatin1Char(' '))
                        && !dateValue.isEmpty() && dateToAdif(raw.left(10))!=dateToAdif(dateValue)) {
                        if (error) *error=QCoreApplication::translate("LogMigration", "row %1: combined start date conflicts with separate start date").arg(lineNumbers.at(l));
                        return {};
                    }
                    value = timeToAdif(value);
                    if (value.isEmpty()) { if (error) *error=QCoreApplication::translate("LogMigration","row %1: invalid start time").arg(lineNumbers.at(l)); return {}; }
                    if (raw.size()>10 && (raw.at(10)==QLatin1Char('T') || raw.at(10)==QLatin1Char(' '))) {
                        const QString combinedDate=dateToAdif(raw.left(10));
                        if (r.contains(QStringLiteral("QSO_DATE")) && r.value(QStringLiteral("QSO_DATE"))!=combinedDate) {
                            if (error) *error=QCoreApplication::translate("LogMigration", "row %1: combined start date conflicts with separate start date").arg(lineNumbers.at(l));
                            return {};
                        }
                        r.set(QStringLiteral("QSO_DATE"),combinedDate); mappedValues.insert(QStringLiteral("QSO_DATE"),combinedDate);
                    }
                }
            } else if (field == QLatin1String("FREQ") || field == QLatin1String("FREQ_RX")) {
                const QString recordedBand=recordedBands.value(field==QLatin1String("FREQ") ? QStringLiteral("BAND") : QStringLiteral("BAND_RX"));
                bool ok = false;
                double mhz = value.replace(QLatin1Char(','), QLatin1Char('.')).toDouble(&ok);
                if (!ok || !std::isfinite(mhz) || mhz<=0) { if (error) *error=QCoreApplication::translate("LogMigration","row %1: invalid frequency").arg(lineNumbers.at(l)); return {}; }
                const QString unit=frequencyUnits.at(i);
                if (unit==QLatin1String("khz")) mhz/=1000.0;
                else if (unit==QLatin1String("hz")) mhz/=1000000.0;
                if (!unit.isEmpty()) {
                    if (!recordedBand.isEmpty() && bands::all().contains(recordedBand) && bands::fromMhz(mhz)!=recordedBand) {
                        if (error) *error=QCoreApplication::translate("LogMigration","row %1: frequency does not match the stated band").arg(lineNumbers.at(l)); return {};
                    }
                } else if (mhz>1000) {
                    const QString direct=bands::fromMhz(mhz), converted=bands::fromMhz(mhz/1000.0);
                    if (!recordedBand.isEmpty() && recordedBand==direct && recordedBand!=converted) { /* MHz */ }
                    else if (!recordedBand.isEmpty() && recordedBand==converted && recordedBand!=direct) mhz/=1000.0;
                    else if (!recordedBand.isEmpty() && bands::all().contains(recordedBand)) {
                        if (error) *error=QCoreApplication::translate("LogMigration","row %1: frequency does not match the stated band").arg(lineNumbers.at(l)); return {};
                    }
                    else if (!direct.isEmpty() && converted.isEmpty()) { /* MHz */ }
                    else if (direct.isEmpty() && !converted.isEmpty()) mhz/=1000.0;
                    else { if (error) *error=QCoreApplication::translate("LogMigration","row %1: frequency unit is ambiguous; specify a matching band").arg(lineNumbers.at(l)); return {}; }
                } else if (!recordedBand.isEmpty() && bands::all().contains(recordedBand) && bands::fromMhz(mhz)!=recordedBand) {
                    if (bands::fromMhz(mhz/1000.0)==recordedBand) mhz/=1000.0;
                    else { if (error) *error=QCoreApplication::translate("LogMigration","row %1: frequency does not match the stated band").arg(lineNumbers.at(l)); return {}; }
                }
                value = QString::number(mhz, 'f', 6);
            } else if (field == QLatin1String("CALL") || field == QLatin1String("MODE")
                       || field == QLatin1String("GRIDSQUARE")) {
                value = value.toUpper();
            }
            if (!value.isEmpty()) {
                const auto previous=mappedValues.constFind(field);
                if (previous!=mappedValues.cend() && previous.value()!=value) {
                    if (error) *error=QCoreApplication::translate("LogMigration", "row %1: conflicting values for mapped field %2").arg(lineNumbers.at(l)).arg(field);
                    return {};
                }
                mappedValues.insert(field,value);
                r.set(field, value);
            }
        }
        if (!unmapped.isEmpty()) {
            const QString field=QStringLiteral("APP_DECOLOG_CSV_UNMAPPED_V1");
            const QString preserved=QString::fromUtf8(QJsonDocument(unmapped).toJson(QJsonDocument::Compact));
            if (r.contains(field) && r.value(field)!=preserved) {
                if (error) *error=QCoreApplication::translate("LogMigration","row %1: unmapped CSV data conflicts with a supplied preservation field").arg(lineNumbers.at(l));
                return {};
            }
            r.set(field,preserved);
        }
        if (instant.isValid()) {
            r.set(QStringLiteral("TIME_ON"), instant.time().toString(QStringLiteral("HHmmss")));
            r.set(QStringLiteral("QSO_DATE"), instant.date().toString(QStringLiteral("yyyyMMdd")));
            const QString field = QStringLiteral("APP_DECOLOG_CSV_ORIGINAL_DATETIME");
            if (r.contains(field) && r.value(field) != zonedDateTime) {
                if (error) *error = QCoreApplication::translate("LogMigration", "row %1: original timestamp field conflicts with CSV input").arg(lineNumbers.at(l));
                return {};
            }
            r.set(field, zonedDateTime);
        }
        if (endInstant.isValid()) {
            r.set(QStringLiteral("QSO_DATE_OFF"), endInstant.date().toString(QStringLiteral("yyyyMMdd")));
            r.set(QStringLiteral("TIME_OFF"), endInstant.time().toString(QStringLiteral("HHmmss")));
            const QString field = QStringLiteral("APP_DECOLOG_CSV_ORIGINAL_DATETIME_OFF");
            if (r.contains(field) && r.value(field) != originalEnd) {
                if (error) *error = QCoreApplication::translate("LogMigration", "row %1: original end timestamp field conflicts with CSV input").arg(lineNumbers.at(l));
                return {};
            }
            r.set(field, originalEnd);
        }
        if (!instant.isValid() && r.contains(QStringLiteral("QSO_DATE_OFF")) && r.contains(QStringLiteral("TIME_OFF"))) {
            const QDate startDate=QDate::fromString(r.value(QStringLiteral("QSO_DATE")),QStringLiteral("yyyyMMdd"));
            const QTime startTime=QTime::fromString(r.value(QStringLiteral("TIME_ON")),QStringLiteral("HHmmss"));
            const QDate endDate=QDate::fromString(r.value(QStringLiteral("QSO_DATE_OFF")),QStringLiteral("yyyyMMdd"));
            const QTime endTimeValue=QTime::fromString(r.value(QStringLiteral("TIME_OFF")),QStringLiteral("HHmmss"));
            if (startDate.isValid() && startTime.isValid() && endDate.isValid() && endTimeValue.isValid()
                && (endDate<startDate || (endDate==startDate && endTimeValue<startTime))) {
                if (error) *error=QCoreApplication::translate("LogMigration", "row %1: end timestamp precedes start").arg(lineNumbers.at(l));
                return {};
            }
        }
        if (r.value(QStringLiteral("BAND")).isEmpty() && !r.value(QStringLiteral("FREQ")).isEmpty())
            r.set(QStringLiteral("BAND"), bands::fromMhz(r.value(QStringLiteral("FREQ")).toDouble()));
        if (r.value(QStringLiteral("CALL")).isEmpty()) {
            bool hasData=false; for (const auto& cell : cells) if (!cell.trimmed().isEmpty()) { hasData=true; break; }
            if (hasData) { if (error) *error=QCoreApplication::translate("LogMigration","row %1: callsign is missing; review the source before importing").arg(lineNumbers.at(l)); return {}; }
        } else out << r;
    }
    return out;
}

QList<AdifRecord> readN1mmDatabase(const QString& path, QString* error)
{
    QList<AdifRecord> out;
    if (error) error->clear();
    // Una connessione sua, con un nome che nessun altro usa.
    const QString name = QStringLiteral("n1mm-%1").arg(QUuid::createUuid().toString(QUuid::Id128));
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name);
        db.setDatabaseName(path);
        db.setConnectOptions(QStringLiteral("QSQLITE_OPEN_READONLY"));
        if (!db.open()) {
            if (error)
                *error = db.lastError().text();
        } else {
            QSqlQuery q(db);
            const QSqlRecord schema=db.record(QStringLiteral("DXLOG"));
            if (schema.isEmpty()) {
                if (error)
                    *error = QStringLiteral("no DXLOG table: is it an N1MM Logger+ database?");
            } else if (schema.indexOf(QStringLiteral("TS"))<0) {
                if (error) *error=QCoreApplication::translate("LogMigration","N1MM DXLOG is missing the TS timestamp column; review the source before importing");
            } else if (!q.exec(QStringLiteral("SELECT * FROM DXLOG ORDER BY TS"))) {
                if (error) *error=q.lastError().text();
            } else {
                const QSqlRecord columns = q.record();
                auto col = [&columns](const char* n) { return columns.indexOf(QLatin1String(n)); };
                const int ts = col("TS"), call = col("Call"), freq = col("Freq"), mode = col("Mode"),
                          snt = col("Snt"), rcv = col("Rcv"), sntnr = col("SntNr"), rcvnr = col("RcvNr"),
                          exch = col("Exchange1"), sect = col("Sect"), zn = col("Zn"), nameCol = col("Name"),
                          comment = col("Comment"), grid = col("GridSquare"), op = col("Operator"),
                          contest = col("ContestName"), id = col("ID"), station = col("StationPrefix");
                const QSet<int> mapped{ts,call,freq,mode,snt,rcv,sntnr,rcvnr,exch,sect,zn,nameCol,comment,grid,op,contest,id,station};
                auto text = [&q](int i) { return i >= 0 ? q.value(i).toString().trimmed() : QString(); };
                while (q.next()) {
                    const QString rowId=text(id).isEmpty() ? QStringLiteral("?") : text(id).left(100);
                    if (text(call).isEmpty()) {
                        if (error) *error=QCoreApplication::translate("LogMigration","N1MM record %1 has no callsign; review the source before importing").arg(rowId);
                        out.clear(); break;
                    }
                    AdifRecord r;
                    r.set(QStringLiteral("CALL"), text(call).toUpper());
                    const QString timestamp=text(ts);
                    QDateTime when;
                    if (!timestamp.isEmpty()) {
                        QString iso=timestamp;
                        if (iso.size()>10 && iso.at(10)==QLatin1Char(' ')) iso[10]=QLatin1Char('T');
                        // Qt accepts date-only ISO strings as midnight. Do not invent a
                        // contact time when the source omitted it.
                        static const QRegularExpression completeTimestamp(QStringLiteral("^\\d{4}-\\d{2}-\\d{2}T\\d{2}:\\d{2}:\\d{2}(?:\\.\\d+)?(?:Z|[+-]\\d{2}:?\\d{2})?$"),QRegularExpression::CaseInsensitiveOption);
                        static const QRegularExpression explicitZone(QStringLiteral("(?:Z|[+-]\\d{2}:?\\d{2})$"),QRegularExpression::CaseInsensitiveOption);
                        if (completeTimestamp.match(iso).hasMatch()) {
                            // Unqualified N1MM times have always been treated as UTC;
                            // parse them as such, independent of the computer's DST.
                            if (!explicitZone.match(iso).hasMatch()) iso+=QLatin1Char('Z');
                            when=QDateTime::fromString(iso,Qt::ISODateWithMs);
                            if (when.isValid()) when=when.toUTC();
                        }
                    }
                    if (when.isValid()) {
                        r.set(QStringLiteral("QSO_DATE"), when.toString(QStringLiteral("yyyyMMdd")));
                        r.set(QStringLiteral("TIME_ON"), when.toString(QStringLiteral("HHmmss")));
                    }
                    // Freq in kHz nella tabella di N1MM.
                    bool freqOk=false; const double khz = freq >= 0 ? q.value(freq).toDouble(&freqOk) : 0.0;
                    if (freq>=0 && !text(freq).isEmpty() && (!freqOk || !std::isfinite(khz) || khz<0)) {
                        if (error) *error=QCoreApplication::translate("LogMigration","N1MM record %1 has an invalid frequency").arg(rowId);
                        out.clear(); break;
                    }
                    if (khz > 0) {
                        r.set(QStringLiteral("FREQ"), QString::number(khz / 1000.0, 'f', 6));
                        r.set(QStringLiteral("BAND"), bands::fromMhz(khz / 1000.0));
                    }
                    const QString m = text(mode).toUpper();
                    if (m == QLatin1String("USB") || m == QLatin1String("LSB")) {
                        r.set(QStringLiteral("MODE"), QStringLiteral("SSB"));
                        r.set(QStringLiteral("SUBMODE"), m);
                    } else {
                        r.set(QStringLiteral("MODE"), m);
                    }
                    adif::normalizeMode(r);
                    r.set(QStringLiteral("RST_SENT"), text(snt));
                    r.set(QStringLiteral("RST_RCVD"), text(rcv));
                    if (text(sntnr).toInt() > 0)
                        r.set(QStringLiteral("STX"), text(sntnr));
                    bool sentNumeric=false; const int sentNumber=text(sntnr).toInt(&sentNumeric);
                    if (!text(sntnr).isEmpty() && (!sentNumeric || sentNumber>0))
                        r.set(QStringLiteral("STX_STRING"), text(sntnr));
                    if (text(rcvnr).toInt() > 0)
                        r.set(QStringLiteral("SRX"), text(rcvnr));
                    QString receivedExchange=text(exch);
                    if (receivedExchange.isEmpty()) {
                        const QString receivedNumber=text(rcvnr);
                        bool numeric=false; const int number=receivedNumber.toInt(&numeric);
                        if (!receivedNumber.isEmpty() && (!numeric || number>0)) receivedExchange=receivedNumber;
                    }
                    r.set(QStringLiteral("SRX_STRING"), receivedExchange);
                    r.set(QStringLiteral("ARRL_SECT"), text(sect));
                    if (text(zn).toInt() > 0)
                        r.set(QStringLiteral("CQZ"), text(zn));
                    r.set(QStringLiteral("NAME"), text(nameCol));
                    r.set(QStringLiteral("COMMENT"), text(comment));
                    r.set(QStringLiteral("GRIDSQUARE"), text(grid).toUpper());
                    r.set(QStringLiteral("OPERATOR"), text(op).toUpper());
                    r.set(QStringLiteral("CONTEST_ID"), text(contest));
                    r.set(QStringLiteral("STATION_CALLSIGN"), text(station).toUpper());
                    r.set(QStringLiteral("APP_N1MM_ID"), text(id));
                    QJsonArray unmapped, source;
                    for (int i=0;i<columns.count();++i) {
                        if (q.value(i).isNull()) continue;
                        const QVariant value=q.value(i);
                        const bool binary=value.metaType().id()==QMetaType::QByteArray;
                        const QJsonObject original{{QStringLiteral("column"),i+1},{QStringLiteral("name"),columns.fieldName(i)},
                            {QStringLiteral("type"),QString::fromLatin1(value.typeName() ? value.typeName() : "unknown")},
                            {QStringLiteral("encoding"),binary ? QStringLiteral("base64") : QStringLiteral("text")},
                            {QStringLiteral("value"),binary ? QString::fromLatin1(value.toByteArray().toBase64()) : value.toString()}};
                        if (mapped.contains(i)) source.append(original); else unmapped.append(original);
                    }
                    if (!source.isEmpty()) r.set(QStringLiteral("APP_DECOLOG_N1MM_SOURCE_V1"),QString::fromUtf8(QJsonDocument(source).toJson(QJsonDocument::Compact)));
                    if (!unmapped.isEmpty()) r.set(QStringLiteral("APP_DECOLOG_N1MM_UNMAPPED_V1"),QString::fromUtf8(QJsonDocument(unmapped).toJson(QJsonDocument::Compact)));
                    // I campi vuoti non si portano.
                    AdifRecord clean;
                    for (const auto& f : r.fields()) {
                        if (!f.value.isEmpty())
                            clean.set(f.name, f.value);
                    }
                    out << clean;
                }
                if (q.lastError().isValid()) { if (error) *error=q.lastError().text(); out.clear(); }
            }
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(name);
    return out;
}

void mapProgramFields(AdifRecord& r)
{
    // Il logbook di QRZ: C = confermato, con la data della conferma.
    if (r.value(QStringLiteral("APP_QRZLOG_STATUS")).trimmed().toUpper() == QLatin1String("C")
        && r.value(QStringLiteral("QRZCOM_QSO_DOWNLOAD_STATUS")).isEmpty()) {
        r.set(QStringLiteral("QRZCOM_QSO_DOWNLOAD_STATUS"), QStringLiteral("Y"));
        const QString date = r.value(QStringLiteral("APP_QRZLOG_QSLDATE")).trimmed();
        if (!date.isEmpty())
            r.set(QStringLiteral("QRZCOM_QSO_DOWNLOAD_DATE"), date);
    }
    // eQSL: l'"Authenticity Guaranteed" non e' una conferma in piu', ma
    // EQSL_QSL_RCVD a volte manca nell'esportazione della casella.
    if (r.value(QStringLiteral("APP_EQSL_QSL_RCVD")).trimmed().toUpper() == QLatin1String("Y")
        && r.value(QStringLiteral("EQSL_QSL_RCVD")).isEmpty())
        r.set(QStringLiteral("EQSL_QSL_RCVD"), QStringLiteral("Y"));
}

QByteArray asAdif(const QString& path, QString* error, QString* kind)
{
    const QString suffix = QFileInfo(path).suffix().toLower();
    if (suffix == QLatin1String("s3db") || suffix == QLatin1String("db")) {
        if (kind)
            *kind = QStringLiteral("n1mm");
        const QList<AdifRecord> records = readN1mmDatabase(path, error);
        if (records.isEmpty()) {
            if (error && error->isEmpty())
                *error = QStringLiteral("no QSO in the N1MM database");
            return {};
        }
        AdifDocument doc;
        doc.header.set(QStringLiteral("PROGRAMID"), QStringLiteral("N1MM Logger+ (DecoDXLog import)"));
        doc.records = records;
        return adif::writeDocument(doc);
    }
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (error)
            *error = f.errorString();
        return {};
    }
    const QByteArray data = f.readAll();
    if (suffix == QLatin1String("csv") || suffix == QLatin1String("tsv")) {
        if (kind)
            *kind = QStringLiteral("csv");
        const QList<AdifRecord> records = readCsv(data, error);
        if (records.isEmpty()) {
            if (error && error->isEmpty())
                *error = QStringLiteral("no QSO in the file");
            return {};
        }
        AdifDocument doc;
        doc.header.set(QStringLiteral("PROGRAMID"), QStringLiteral("CSV (DecoDXLog import)"));
        doc.records = records;
        return adif::writeDocument(doc);
    }
    if (kind)
        *kind = QStringLiteral("adif");
    return data;
}

} // namespace decolog::core::migration
