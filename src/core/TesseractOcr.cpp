#include "core/TesseractOcr.h"
#include "core/Bands.h"
#include <QFileInfo>
#include <QImageReader>
#include <QStandardPaths>
#include <QDate>
#include <QRegularExpression>
#include <QSet>
#include <QFile>
#include <QSaveFile>
#include <QCryptographicHash>
#include <QPointer>
#include <QUuid>
#include <cmath>

namespace decolog::core {
namespace {
constexpr qint64 kMaxImageBytes = 32 * 1024 * 1024;
constexpr qsizetype kMaxOutputBytes = 4 * 1024 * 1024;
QString locateTesseract()
{
    QString path = QStandardPaths::findExecutable(QStringLiteral("tesseract"));
#ifdef Q_OS_MACOS
    if (path.isEmpty()) {
        for (const QString &candidate : {QStringLiteral("/opt/homebrew/bin/tesseract"), QStringLiteral("/usr/local/bin/tesseract")}) {
            if (QFileInfo(candidate).isExecutable()) { path = candidate; break; }
        }
    }
#endif
    return path;
}
}
TesseractOcr::TesseractOcr(const QString &executableOverride, QObject *parent)
    : QObject(parent), m_executable(executableOverride.isEmpty() ? locateTesseract() : executableOverride)
{
    m_timeout.setSingleShot(true);
    connect(&m_timeout, &QTimer::timeout, this, [this] {
        if (!m_busy) return;
        m_error = tr("OCR timed out");
        m_process.kill();
    });
    connect(&m_process, &QProcess::readyReadStandardOutput, this, &TesseractOcr::collect);
    connect(&m_process, &QProcess::readyReadStandardError, this, [this] { m_process.readAllStandardError(); });
    connect(&m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart && m_busy)
            finish(false, tr("Cannot start the OCR engine"));
    });
    connect(&m_process, qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
            [this](int code, QProcess::ExitStatus status) {
        if (!m_busy) return;
        collect();
        if (m_cancelled) { finish(false, tr("OCR cancelled")); return; }
        if (m_tooLarge) { finish(false, tr("OCR output is too large")); return; }
        if (!m_error.isEmpty()) { finish(false, m_error); return; }
        if (status != QProcess::NormalExit || code != 0) { finish(false, tr("OCR engine failed")); return; }
        parse();
        finish(true);
    });
}
TesseractOcr::~TesseractOcr()
{
    if (m_copyCancel) m_copyCancel->store(true);
    m_pool.waitForDone();
    if (m_process.state() != QProcess::NotRunning) { m_process.kill(); m_process.waitForFinished(1000); }
}
bool TesseractOcr::start(const QUrl &image)
{
    if (m_busy) return false;
    if (!m_snapshotPath.isEmpty()) QFile::remove(m_snapshotPath);
    m_snapshotPath.clear(); m_snapshotSha256.clear(); m_sourcePath.clear();
    m_text.clear(); m_words.clear(); m_suggestions.clear(); m_output.clear(); m_error.clear(); m_cancelled = false; m_tooLarge = false;
    const QFileInfo info(image.toLocalFile());
    if (!image.isLocalFile() || !info.isFile() || !info.isReadable() || info.size() <= 0 || info.size() > kMaxImageBytes) {
        m_error = tr("Choose a readable local image up to 32 MB"); emit changed(); return false;
    }
    if (m_executable.isEmpty() || !QFileInfo(m_executable).isExecutable()) {
        m_error = tr("Tesseract OCR was not found"); emit changed(); return false;
    }
    if (!m_tempDir.isValid()) {
        m_error = tr("Cannot create a temporary image copy"); emit changed(); return false;
    }
    m_busy = true;
    m_copyCancel = std::make_shared<std::atomic_bool>(false);
    const auto cancelled = m_copyCancel;
    const QString original = info.absoluteFilePath();
    m_sourcePath = original;
    const QString snapshot = m_tempDir.filePath(QUuid::createUuid().toString(QUuid::WithoutBraces));
    emit changed();
    QPointer<TesseractOcr> self(this);
    m_pool.start([self, original, snapshot, cancelled] {
        QString error;
        QString digest;
        QFile input(original);
        QSaveFile output(snapshot);
        QCryptographicHash hash(QCryptographicHash::Sha256);
        if (!input.open(QIODevice::ReadOnly) || !output.open(QIODevice::WriteOnly)) {
            error = tr("Cannot create a temporary image copy");
        } else {
            qint64 total = 0;
            while (!cancelled->load()) {
                const QByteArray block = input.read(256 * 1024);
                if (block.isEmpty()) {
                    if (input.error() != QFile::NoError) error = tr("Cannot read the image");
                    break;
                }
                total += block.size();
                if (total > kMaxImageBytes || output.write(block) != block.size()) {
                    error = tr("Cannot create a temporary image copy"); break;
                }
                hash.addData(block);
            }
            if (!cancelled->load() && error.isEmpty() && total > 0 && output.commit()) {
                QImageReader reader(snapshot);
                const QSize size = reader.size();
                if (!size.isValid() || size.width() > 12000 || size.height() > 12000 ||
                    qint64(size.width()) * size.height() > 40000000)
                    error = tr("Unsupported image or image dimensions too large");
                else
                    digest = QString::fromLatin1(hash.result().toHex());
            } else if (!cancelled->load() && error.isEmpty()) {
                error = tr("Cannot create a temporary image copy");
            }
        }
        if (!error.isEmpty() || cancelled->load()) QFile::remove(snapshot);
        QMetaObject::invokeMethod(self.data(), [self, snapshot, digest, error, cancelled] {
            if (!self) return;
            self->m_copyCancel.reset();
            if (cancelled->load()) { QFile::remove(snapshot); self->finish(false, tr("OCR cancelled")); return; }
            if (!error.isEmpty()) { self->finish(false, error); return; }
            self->m_snapshotPath = snapshot;
            self->m_snapshotSha256 = digest;
            self->m_process.setProgram(self->m_executable);
            self->m_process.setArguments({snapshot, QStringLiteral("stdout"), QStringLiteral("-l"), QStringLiteral("eng"),
                                          QStringLiteral("--psm"), QStringLiteral("3"), QStringLiteral("tsv")});
            self->m_timeout.start(90000);
            self->m_process.start();
        }, Qt::QueuedConnection);
    });
    return true;
}
void TesseractOcr::cancel()
{
    if (!m_busy) return;
    m_cancelled = true;
    if (m_copyCancel) m_copyCancel->store(true);
    if (m_process.state() != QProcess::NotRunning) m_process.kill();
}
void TesseractOcr::collect()
{
    const QByteArray chunk = m_process.readAllStandardOutput();
    if (m_output.size() + chunk.size() > kMaxOutputBytes) {
        m_tooLarge = true;
        m_process.kill();
        return;
    }
    m_output += chunk;
}
void TesseractOcr::parse()
{
    QByteArray previous;
    for (const QByteArray &line : m_output.split('\n')) {
        const auto cells = line.split('\t');
        if (cells.size() < 12 || cells[0] != "5") continue;
        const QString word = QString::fromUtf8(cells[11]).trimmed();
        if (word.isEmpty()) continue;
        bool ok = false;
        const double parsedConfidence = cells[10].toDouble(&ok);
        ok = ok && std::isfinite(parsedConfidence) && parsedConfidence >= 0.0 && parsedConfidence <= 100.0;
        const double confidence = ok ? parsedConfidence : -1.0;
        const QByteArray key = cells[1] + '/' + cells[2] + '/' + cells[3] + '/' + cells[4];
        if (!m_text.isEmpty()) m_text += key == previous ? QLatin1Char(' ') : QLatin1Char('\n');
        m_text += word;
        previous = key;
        m_words << QVariantMap{{QStringLiteral("text"), word}, {QStringLiteral("confidence"), confidence},
                               {QStringLiteral("uncertain"), !ok || confidence < 75.0},
                               {QStringLiteral("lineKey"),QString::fromLatin1(key)}};
    }
    m_suggestions = suggestionsFromWords(m_words);
}
QVariantMap TesseractOcr::suggestionsFromWords(const QVariantList &words)
{
    QVariantList calls, dates, times, bands, modes;
    QHash<QString,qsizetype> seen;
    bool truncated = false;
    QSet<QString> validBands;
    for (const auto& band : bands::all()) validBands.insert(band.toUpper());
    const QSet<QString> validModes{QStringLiteral("CW"), QStringLiteral("SSB"), QStringLiteral("USB"),
        QStringLiteral("LSB"), QStringLiteral("AM"), QStringLiteral("FM"), QStringLiteral("FT2"), QStringLiteral("FT8"),
        QStringLiteral("FT4"), QStringLiteral("FST4"), QStringLiteral("FST4W"), QStringLiteral("Q65"),
        QStringLiteral("JTTY"), QStringLiteral("RTTY")};
    static const QRegularExpression callRe(QStringLiteral("^(?=.{3,24}$)(?=.*[A-Z])(?=.*[0-9])[A-Z0-9]+(?:/[A-Z0-9]+)*$"));
    static const QRegularExpression isoRe(QStringLiteral("^(\\d{4})[-/.](\\d{1,2})[-/.](\\d{1,2})$"));
    static const QRegularExpression compactDateRe(QStringLiteral("^(\\d{4})(\\d{2})(\\d{2})$"));
    static const QRegularExpression dayRe(QStringLiteral("^\\d{1,2}$"));
    static const QRegularExpression yearRe(QStringLiteral("^\\d{4}$"));
    static const QStringList monthNames{QStringLiteral("JAN"),QStringLiteral("FEB"),QStringLiteral("MAR"),QStringLiteral("APR"),
        QStringLiteral("MAY"),QStringLiteral("JUN"),QStringLiteral("JUL"),QStringLiteral("AUG"),QStringLiteral("SEP"),
        QStringLiteral("OCT"),QStringLiteral("NOV"),QStringLiteral("DEC")};
    static const QRegularExpression localRe(QStringLiteral("^(\\d{1,2})[-/.](\\d{1,2})[-/.](\\d{4})$"));
    static const QRegularExpression timeRe(QStringLiteral("^([01]\\d|2[0-3]):([0-5]\\d)$"));
    static const QRegularExpression twelveHourRe(QStringLiteral("^(\\d{1,2}):([0-5]\\d)$"));
    static const QRegularExpression compactTimeRe(QStringLiteral("^([01]\\d|2[0-3])([0-5]\\d)$"));
    static const QRegularExpression zuluTimeRe(QStringLiteral("^([01]\\d|2[0-3]):?([0-5]\\d)Z$"));
    const auto sameLine=[](const QVariantMap& a,const QVariantMap& b) {
        const QString first=a.value(QStringLiteral("lineKey")).toString(), second=b.value(QStringLiteral("lineKey")).toString();
        return first.isEmpty() || second.isEmpty() || first==second;
    };
    const auto append = [&](QVariantList &list, const QString &kind, const QString &value,
                            const QString &raw, bool uncertain, bool ambiguous = false) {
        const QString key = kind + QLatin1Char('|') + value + QLatin1Char('|') + raw;
        if (seen.contains(key)) {
            const qsizetype index=seen.value(key);
            auto existing=list.at(index).toMap();
            existing[QStringLiteral("uncertain")]=existing.value(QStringLiteral("uncertain")).toBool() || uncertain;
            existing[QStringLiteral("ambiguous")]=existing.value(QStringLiteral("ambiguous")).toBool() || ambiguous;
            list[index]=existing;
            return;
        }
        if (list.size() >= 100) { truncated = true; return; }
        seen.insert(key,list.size());
        list << QVariantMap{{QStringLiteral("value"), value}, {QStringLiteral("raw"), raw},
                            {QStringLiteral("uncertain"), uncertain}, {QStringLiteral("ambiguous"), ambiguous}};
    };
    for (qsizetype i = 0; i < words.size(); ++i) {
        const auto item = words.at(i).toMap();
        const QString raw = item.value(QStringLiteral("text")).toString();
        const QString token = raw.trimmed().toUpper();
        const bool uncertain = item.value(QStringLiteral("uncertain"), true).toBool();
        if (dayRe.match(token).hasMatch() && i+2<words.size()
            && sameLine(item,words.at(i+1).toMap()) && sameLine(item,words.at(i+2).toMap())) {
            const auto monthWord=words.at(i+1).toMap(), yearWord=words.at(i+2).toMap();
            const QString monthRaw=monthWord.value(QStringLiteral("text")).toString();
            const QString yearRaw=yearWord.value(QStringLiteral("text")).toString();
            const int month=monthNames.indexOf(monthRaw.trimmed().toUpper())+1;
            if (month>0 && yearRe.match(yearRaw.trimmed()).hasMatch()) {
                const QDate d(yearRaw.trimmed().toInt(),month,token.toInt());
                if (d.isValid()) append(dates,"date",d.toString(Qt::ISODate),raw+QLatin1Char(' ')+monthRaw+QLatin1Char(' ')+yearRaw,
                    uncertain || monthWord.value(QStringLiteral("uncertain"),true).toBool() || yearWord.value(QStringLiteral("uncertain"),true).toBool(),true);
                i+=2; continue;
            }
        }
        if (validBands.contains(token)) { append(bands, "band", token.toLower(), raw, uncertain); continue; }
        if (validModes.contains(token)) { append(modes, "mode", token, raw, uncertain); continue; }
        auto date = isoRe.match(token);
        if (date.hasMatch()) {
            const QDate d(date.captured(1).toInt(), date.captured(2).toInt(), date.captured(3).toInt());
            if (d.isValid()) append(dates, "date", d.toString(Qt::ISODate), raw, uncertain);
            continue;
        }
        date = compactDateRe.match(token);
        if (date.hasMatch()) {
            const QDate d(date.captured(1).toInt(), date.captured(2).toInt(), date.captured(3).toInt());
            if (d.isValid()) append(dates, "date", d.toString(Qt::ISODate), raw, uncertain, true);
            continue;
        }
        date = localRe.match(token);
        if (date.hasMatch()) {
            const int a = date.captured(1).toInt(), b = date.captured(2).toInt(), y = date.captured(3).toInt();
            const QDate dayFirst(y, b, a), monthFirst(y, a, b);
            const bool ambiguous = dayFirst.isValid() && monthFirst.isValid() && dayFirst != monthFirst;
            if (dayFirst.isValid()) append(dates, "date", dayFirst.toString(Qt::ISODate), raw, uncertain, ambiguous);
            if (monthFirst.isValid() && monthFirst != dayFirst) append(dates, "date", monthFirst.toString(Qt::ISODate), raw, uncertain, ambiguous);
            continue;
        }
        const QVariantMap following=i+1<words.size() && sameLine(item,words.at(i+1).toMap()) ? words.at(i+1).toMap() : QVariantMap{};
        const QVariantMap preceding=i>0 && sameLine(item,words.at(i-1).toMap()) ? words.at(i-1).toMap() : QVariantMap{};
        const QVariantMap earlier=i>1 && sameLine(item,words.at(i-2).toMap()) ? words.at(i-2).toMap() : QVariantMap{};
        const QString previous=preceding.value(QStringLiteral("text")).toString().trimmed().toUpper();
        const QString earlierText=earlier.value(QStringLiteral("text")).toString().trimmed().toUpper();
        const auto localLabel=[](const QString& text) { return text==QLatin1String("LOCAL") || text==QLatin1String("LOCAL:") || text==QLatin1String("LT") || text==QLatin1String("LT:"); };
        const bool timeLabel=previous==QLatin1String("TIME") || previous==QLatin1String("TIME:");
        const bool prefixLocal=localLabel(previous) || (timeLabel && localLabel(earlierText));
        const QString marker=following.value(QStringLiteral("text")).toString().trimmed().toUpper();
        const auto zulu=zuluTimeRe.match(token);
        if (zulu.hasMatch()) {
            const bool suffixLocal=localLabel(marker), local=prefixLocal || suffixLocal;
            QString displayRaw=raw;
            if (prefixLocal) displayRaw=(localLabel(previous) ? preceding.value("text").toString()
                : earlier.value("text").toString()+QLatin1Char(' ')+preceding.value("text").toString())+QLatin1Char(' ')+displayRaw;
            if (suffixLocal) displayRaw+=QLatin1Char(' ')+following.value("text").toString();
            const bool labelUncertain=(suffixLocal && following.value("uncertain",true).toBool())
                || (prefixLocal && (preceding.value("uncertain",true).toBool()
                    || (!localLabel(previous) && earlier.value("uncertain",true).toBool())));
            append(times,"time",zulu.captured(1)+QLatin1Char(':')+zulu.captured(2),displayRaw,uncertain || labelUncertain,local);
            continue;
        }
        const bool am=marker==QLatin1String("AM") || marker==QLatin1String("A.M.");
        const bool pm=marker==QLatin1String("PM") || marker==QLatin1String("P.M.");
        const auto twelve=twelveHourRe.match(token);
        if ((am || pm) && twelve.hasMatch()) {
            const int hour=twelve.captured(1).toInt();
            if (hour>=1 && hour<=12) {
                const int converted=(hour%12)+(pm ? 12 : 0);
                append(times,"time",QStringLiteral("%1:%2").arg(converted,2,10,QLatin1Char('0')).arg(twelve.captured(2)),
                       raw+QLatin1Char(' ')+following.value(QStringLiteral("text")).toString(),
                       uncertain || following.value(QStringLiteral("uncertain"),true).toBool(),true);
            }
            ++i; continue;
        }
        auto time = timeRe.match(token);
        bool timeUncertain=uncertain;
        if (!time.hasMatch()) {
            const QVariantMap before=preceding, after=following;
            const QString next=after.value("text").toString().toUpper();
            const bool beforeLabel=previous==QLatin1String("TIME") || previous==QLatin1String("TIME:")
                || previous==QLatin1String("UTC") || previous==QLatin1String("UTC:") || localLabel(previous);
            const bool afterLabel=next==QLatin1String("UTC") || next==QLatin1String("UTC:");
            if (beforeLabel || afterLabel) {
                time = compactTimeRe.match(token);
                if (beforeLabel) timeUncertain |= before.value(QStringLiteral("uncertain"),true).toBool();
                if (afterLabel) timeUncertain |= after.value(QStringLiteral("uncertain"),true).toBool();
            }
        }
        if (time.hasMatch()) {
            const bool suffixLocal=localLabel(marker), local=prefixLocal || suffixLocal;
            QString displayRaw=raw;
            if (prefixLocal) displayRaw=(localLabel(previous) ? preceding.value("text").toString()
                : earlier.value("text").toString()+QLatin1Char(' ')+preceding.value("text").toString())+QLatin1Char(' ')+displayRaw;
            if (suffixLocal) displayRaw+=QLatin1Char(' ')+following.value("text").toString();
            append(times, "time", time.captured(1) + ':' + time.captured(2),
                   displayRaw,timeUncertain || (suffixLocal && following.value(QStringLiteral("uncertain"),true).toBool())
                       || (prefixLocal && (preceding.value(QStringLiteral("uncertain"),true).toBool()
                           || (!localLabel(previous) && earlier.value(QStringLiteral("uncertain"),true).toBool()))),local);
            if (suffixLocal) ++i;
            continue;
        }
        if (callRe.match(token).hasMatch()) append(calls, "call", token, raw, uncertain);
    }
    return {{QStringLiteral("calls"), calls}, {QStringLiteral("dates"), dates}, {QStringLiteral("times"), times},
            {QStringLiteral("bands"), bands}, {QStringLiteral("modes"), modes}, {QStringLiteral("truncated"), truncated}};
}
void TesseractOcr::finish(bool success, const QString &message)
{
    m_timeout.stop();
    m_busy = false;
    m_error = message;
    if (!success) {
        m_text.clear(); m_words.clear(); m_suggestions.clear(); m_snapshotSha256.clear();
        if (!m_snapshotPath.isEmpty()) QFile::remove(m_snapshotPath);
        m_snapshotPath.clear();
        m_sourcePath.clear();
    }
    emit changed();
    emit finished(success);
}
} // namespace decolog::core
