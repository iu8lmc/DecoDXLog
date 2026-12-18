#include "core/RigControl.h"
#include "core/CwKeyer.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDebug>

#include <algorithm>
#include <cstdlib>

#include <utility>

namespace decolog::core {

namespace {
// Quanto spesso si chiede alla radio dov'e'. Un secondo e mezzo: abbastanza da
// seguire il VFO, poco abbastanza da non intasare la seriale sotto rigctld.
constexpr int kPollMs = 1500;
constexpr int kRetryMs = 5000;
// Quanto si aspetta prima di chiedere se lo split e' stato preso: la radio (o
// Decodium, se il CAT passa da li') ci mette un momento a confermarlo.
constexpr int kSplitCheckMs = 3000;
constexpr int kStopFallbackMs = 500;
constexpr int kSharedPttMs = 900;
constexpr int kMinPttBudgetMs = 100;
constexpr int kFtdx3000 = 1037;
constexpr int kTs590s = 2031;

struct ReleaseTiming {
    int retryMs;
    int replyMs;
};

ReleaseTiming releaseTiming(int model)
{
    // Hamlib newcat_set_ptt sleeps 300 ms *after* TX0 on the FT-DX3000
    // outside CW. The full command and readback take about 430 ms. An
    // external daemon can hide the model. The TS-590S backend also needs
    // time for serial PTT release and readback. Never delay the first OFF.
    if (model == kFtdx3000 || model == kTs590s || model == 0)
        return {650, 900};
    return {220, 260};
}

// Extended replies identify their request. Keep the selector for levels
// and functions because several of them travel in the same poll.
QString replyCommand(const QString& header)
{
    static const QHash<QString, QString> commands{
        {"get_freq", "f"}, {"get_mode", "m"}, {"get_ptt", "t"},
        {"get_split_vfo", "s"}, {"get_split_freq", "i"}, {"get_vfo", "v"},
        {"get_rit", "j"}, {"get_xit", "z"}, {"get_powerstat", "\\get_powerstat"},
        {"set_freq", "F"}, {"set_mode", "M"}, {"set_ptt", "T"},
        {"set_split_vfo", "S"}, {"set_split_freq", "I"}, {"set_vfo", "V"},
        {"set_rit", "J"}, {"set_xit", "Z"}, {"set_powerstat", "\\set_powerstat"},
        {"set_level", "L"}, {"set_func", "U"}, {"send_morse", "b"},
        {"stop_morse", "\\stop_morse"}, {"send_cmd", "w"}
    };
    const auto colon = header.indexOf(QLatin1Char(':'));
    if (colon < 0)
        return {}; // plain bridge or unlabelled RPRT
    const QString name = header.left(colon);
    if (name == QLatin1String("get_level") || name == QLatin1String("get_func"))
        return (name == QLatin1String("get_level") ? QStringLiteral("l ") : QStringLiteral("u "))
                + header.mid(colon + 1).trimmed();
    return commands.value(name);
}

RigLink::TxState pttState(const QStringList& lines)
{
    // Bare zero can also mean the underlying radio is offline.
    if (lines.size() != 3 || lines.first() != QLatin1String("get_ptt:")
        || !lines.at(1).startsWith(QLatin1String("PTT:")) || lines.last() != QLatin1String("RPRT 0"))
        return RigLink::TxState::Unknown;
    const QString value = lines.at(1).mid(4).trimmed();
    if (value == QLatin1String("0"))
        return RigLink::TxState::Receive;
    if (value == QLatin1String("1") || value == QLatin1String("2") || value == QLatin1String("3"))
        return RigLink::TxState::Transmit;
    return RigLink::TxState::Unknown;
}
} // namespace

RigControl::RigControl(QObject* parent)
    : RigLink(parent)
    , m_socket(new QTcpSocket(this))
{
    connect(m_socket, &QTcpSocket::connected, this, [this] {
        setStatus(tr("Radio connected (rigctld %1:%2)").arg(m_host).arg(m_port));
        m_pending.clear();
        m_lines.clear();
        m_buffer.clear();
        m_plainBridge = false;
        m_powerStateKnown = false;
        m_swrKnown = false;
        m_alcKnown = false;
        m_rfPowerKnown = false;
        m_tunerKnown = false;
        // An interrupted session may have keyed the radio without getting
        // an OFF acknowledgement. Release first, before polls or observers.
        m_sharedPttOffSeq = 0;
        if (m_sharedPttOnSeq)
            setPtt(false);
        refresh();
        m_poll.start();
        emit changed();
    });
    connect(m_socket, &QTcpSocket::readyRead, this, &RigControl::readFromRig);
    connect(m_socket, &QTcpSocket::errorOccurred, this, [this](QAbstractSocket::SocketError) {
        if (!m_wanted)
            return;
        cancelMorseQueue();
        setStatus(tr("Radio not reachable: %1").arg(m_socket->errorString()));
        emit failed(m_status);
        m_poll.stop();
        m_retry.start();
        emit changed();
    });
    connect(m_socket, &QTcpSocket::disconnected, this, [this] {
        finishSharedOffReplies(false);
        cancelSharedPttOn();
        cancelTxRead();
        cancelMorseQueue();
        m_poll.stop();
        if (m_stopInFlight)
            sendEmergencyStop();
        else if (m_sharedPttOnSeq && m_wanted)
            emergencyStop();
        if (m_wanted)
            m_retry.start();
        emit changed();
    });

    m_poll.setInterval(kPollMs);
    connect(&m_poll, &QTimer::timeout, this, &RigControl::refresh);

    m_retry.setInterval(kRetryMs);
    m_retry.setSingleShot(true);
    connect(&m_retry, &QTimer::timeout, this, [this] {
        if (m_wanted && m_socket->state() == QAbstractSocket::UnconnectedState)
            m_socket->connectToHost(m_host, m_port);
    });

    m_morseTimer.setSingleShot(true);
    connect(&m_morseTimer, &QTimer::timeout, this, [this] {
        if (!m_morseInFlight)
            return;
        m_morseInFlight = false;
        m_activeMorse.clear();
        m_activeMorseToken = 0;
        startNextMorse();
    });

    m_stopFallback.setSingleShot(true);
    m_stopFallback.setInterval(kStopFallbackMs);
    connect(&m_stopFallback, &QTimer::timeout, this, &RigControl::sendEmergencyStop);
}

RigControl::~RigControl()
{
    finishSharedOffReplies(false);
    if (connected() && m_sharedPttOnSeq)
        setPtt(false);
    else
        cancelSharedPttOn();
}

bool RigControl::connected() const
{
    return m_socket->state() == QAbstractSocket::ConnectedState;
}

void RigControl::connectTo(const QString& host, quint16 port)
{
    if (connected() && m_sharedPttOnSeq)
        setPtt(false);
    else
        cancelSharedPttOn();
    cancelMorseQueue();
    resetStopRequest();
    m_noStopMorse = false;
    const auto newHost = host.trimmed().isEmpty() ? QStringLiteral("127.0.0.1") : host.trimmed();
    const quint16 newPort = port > 0 ? port : 4532;
    if (newHost != m_host || newPort != m_port) {
        m_sharedPttOnSeq = 0;  // never send an old OFF to a different radio
        m_sharedPttRestoreHz = 0;
    }
    m_sharedPttOffSeq = 0;
    m_host = newHost;
    m_port = newPort;
    m_wanted = false;
    if (m_socket->state() != QAbstractSocket::UnconnectedState)
        m_socket->abort();
    m_wanted = true;
    m_retry.stop();
    setStatus(tr("Looking for the radio on %1:%2…").arg(m_host).arg(m_port));
    emit changed();
    m_socket->connectToHost(m_host, m_port);
}

void RigControl::disconnectFromRig()
{
    if (connected() && m_sharedPttOnSeq)
        setPtt(false);
    else
        cancelSharedPttOn();
    m_sharedPttOffSeq = 0;
    m_sharedPttRestoreHz = 0;
    cancelTxRead();
    cancelMorseQueue();
    m_wanted = false;
    m_poll.stop();
    m_retry.stop();
    m_socket->abort();
    m_frequencyHz = 0;
    m_mode.clear();
    m_powerStateKnown = false;
    m_swrKnown = false;
    m_alcKnown = false;
    m_rfPowerKnown = false;
    m_tunerKnown = false;
    setStatus(tr("Radio off"));
    emit changed();
}

void RigControl::setStatus(const QString& text)
{
    m_status = text;
}

void RigControl::send(const QString& kind, const QString& command, int values, const QString& text,
                      quint64 cwToken)
{
    if (!connected())
        return;
    const QString diagnostic = kind == QLatin1String("morse")
        ? command.section(QLatin1Char(' '), 0, 0) : command;
    m_pending.enqueue({kind, text, values, ++m_seq, cwToken, diagnostic});
    if (qEnvironmentVariableIntValue("DECODXLOG_CAT_DIAGNOSTIC") > 0)
        qInfo().noquote() << "CAT-DIAG" << QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)
                          << "request" << m_seq << diagnostic;
    m_socket->write(QStringLiteral("+%1\n").arg(command).toUtf8());
}

void RigControl::refresh()
{
    // Se la radio non risponde piu', la coda cresce a vuoto: meglio fermarsi.
    if (m_sharedPttReply || m_sharedPttOffSeq || m_pending.size() > 8)
        return;
    send(QStringLiteral("freq"), QStringLiteral("f"), 1);
    send(QStringLiteral("mode"), QStringLiteral("m"), 2);
    // The full Yaesu meter batch can outlast a digital client's PTT poll.
    // During shared TX read individual meters on demand instead.
    if (m_sharedPttOnSeq && m_rigModel == kFtdx3000)
        return;
    send(QStringLiteral("speed"), QStringLiteral("l KEYSPD"), 1);
    // Un giro e' dedicato ai meter e allo stato di alimentazione/tuner; quello
    // successivo alle funzioni VFO. Cosi' il polling non satura le radio lente.
    const int pollCycle = m_extraPoll++ % 3;
    if (pollCycle == 1) {
        send(QStringLiteral("powerstat"), QStringLiteral("\\get_powerstat"), 1);
        send(QStringLiteral("swr"), QStringLiteral("l SWR"), 1);
        send(QStringLiteral("alc"), QStringLiteral("l ALC"), 1);
        send(QStringLiteral("powerwatts"), QStringLiteral("l RFPOWER_METER_WATTS"), 1);
        send(QStringLiteral("tuner"), QStringLiteral("u TUNER"), 1);
        return;
    }
    if (pollCycle != 0)
        return;
    if (m_features & Split) {
        send(QStringLiteral("split"), QStringLiteral("s"), 2);
        if (m_split)
            send(QStringLiteral("txfreq"), QStringLiteral("i"), 1);
    }
    if (m_features & VfoSelect)
        send(QStringLiteral("vfo"), QStringLiteral("v"), 1);
    if (m_features & Rit)
        send(QStringLiteral("rit"), QStringLiteral("j"), 1);
    if (m_features & Xit)
        send(QStringLiteral("xit"), QStringLiteral("z"), 1);
}

bool RigControl::requestSharedMeter(const QString& level, std::function<void()> ready)
{
    if (m_rigModel != kFtdx3000 || !connected() || !m_sharedPttOnSeq || m_sharedPttOffSeq
        || m_sharedPttReply || m_stopInFlight || m_meterSeq || !m_meterCooldown.value(level).hasExpired())
        return false;
    QString kind;
    if (level == QLatin1String("ALC")) {
        kind = QStringLiteral("alc");
        m_alcKnown = false;
    } else if (level == QLatin1String("SWR")) {
        kind = QStringLiteral("swr");
        m_swrKnown = false;
    } else if (level == QLatin1String("RFPOWER_METER_WATTS")) {
        kind = QStringLiteral("powerwatts");
        m_rfPowerKnown = false;
    } else {
        return false;
    }
    m_meterCooldown.insert(level, QDeadlineTimer(kPollMs));
    send(kind, QStringLiteral("l ") + level, 1, QString::number(m_sharedPttOnSeq));
    m_meterSeq = m_seq;
    m_meterReady = std::move(ready);
    return true;
}

void RigControl::setSplit(bool on, qint64 txHz)
{
    // Con lo split si trasmette sul VFO B.
    send(QStringLiteral("setsplit"), QStringLiteral("S %1 %2").arg(on ? 1 : 0).arg(on ? QStringLiteral("VFOB")
                                                                                     : QStringLiteral("VFOA")), 0);
    m_lastSet.insert(QStringLiteral("split"), m_seq);
    if (on && txHz > 0) {
        send(QStringLiteral("setsplit"), QStringLiteral("I %1").arg(txHz), 0);
        m_lastSet.insert(QStringLiteral("txfreq"), m_seq);
        m_txHz = txHz;
    } else if (!on && m_plainBridge) {
        // Il ponte di Decodium lo split lo spegne con la frequenza TX a zero:
        // "S 0" lo accetta e non fa niente. A rigctld vero non si manda.
        send(QStringLiteral("setsplit"), QStringLiteral("I 0"), 0);
        m_lastSet.insert(QStringLiteral("txfreq"), m_seq);
        m_txHz = 0;
    }
    m_split = on;
    m_splitWanted = on;
    m_splitTxWanted = on ? txHz : 0;
    const quint64 check = ++m_splitCheck;
    QTimer::singleShot(kSplitCheckMs, this, [this, check] {
        if (check != m_splitCheck || !connected())
            return;
        send(QStringLiteral("splitcheck"), QStringLiteral("s"), 2);
        // E dove trasmette: Decodium, se il CAT passa da li', la frequenza di
        // trasmissione se la rifa' da se' (per l'FT8) e la nostra sparisce.
        if (m_splitWanted && m_splitTxWanted > 0)
            send(QStringLiteral("txcheck"), QStringLiteral("i"), 1);
    });
    emit changed();
}

void RigControl::setVfo(const QString& vfo)
{
    const QString v = vfo.trimmed().toUpper();
    if (v != QLatin1String("VFOA") && v != QLatin1String("VFOB"))
        return;
    send(QStringLiteral("setvfo"), QStringLiteral("V %1").arg(v), 0);
    m_lastSet.insert(QStringLiteral("vfo"), m_seq);
    m_vfo = v;
    emit changed();
}

void RigControl::setRit(int hz)
{
    send(QStringLiteral("setrit"), QStringLiteral("J %1").arg(hz), 0);
    m_lastSet.insert(QStringLiteral("rit"), m_seq);
    m_rit = hz;
    emit changed();
}

void RigControl::setXit(int hz)
{
    send(QStringLiteral("setxit"), QStringLiteral("Z %1").arg(hz), 0);
    m_lastSet.insert(QStringLiteral("xit"), m_seq);
    m_xit = hz;
    emit changed();
}

void RigControl::setFrequency(qint64 hz)
{
    if (hz > 0 && connected()) {
        cancelSharedPttOn();
        if (m_sharedPttOnSeq) {
            // Fake It restores the RX dial immediately after asking for OFF.
            // Do not move the dial under a transmitter still being released.
            m_sharedPttRestoreHz = hz;
            return;
        }
        send(QStringLiteral("set"), QStringLiteral("F %1").arg(hz), 0);
        m_lastSet.insert(QStringLiteral("freq"), m_seq);
    }
}

void RigControl::setMode(const QString& mode)
{
    const QString clean = mode.trimmed().toUpper();
    if (!clean.isEmpty() && connected()) {
        send(QStringLiteral("set"), QStringLiteral("M %1 0").arg(clean), 0);
        m_lastSet.insert(QStringLiteral("mode"), m_seq);
    }
}

void RigControl::queryTransmitState(quint64 id)
{
    // An expired or cancelled +t can still be on the wire. Two untagged
    // PTT reads would make it impossible to tell which one answered RX.
    if (!m_pttReadbackAvailable || m_sharedPttReply || m_sharedPttOffSeq
        || m_morseInFlight || !m_morseQueue.isEmpty() || m_stopInFlight
        || std::any_of(m_pending.cbegin(), m_pending.cend(), [](const Pending& p) {
               return p.kind == QLatin1String("pttRead");
           })) {
        finishTxRead(id, TxState::Unknown);
        return;
    }
    send(QStringLiteral("pttRead"), QStringLiteral("t"), 1, QString::number(id));
}

void RigControl::setPtt(bool on)
{
    if (on && (m_sharedPttOnSeq || m_sharedPttReply))
        return;
    cancelTxRead();
    finishSharedPtt(false, false);
    if (!on && connected() && m_sharedPttOnSeq) {
        // Keep one bounded release transaction, even if a client also
        // sends OFF immediately after a rejected key-up.
        if (!m_sharedPttOffSeq)
            sendSharedPttOff(2);
        return;
    }
    send(QStringLiteral("set"), QStringLiteral("T %1").arg(on ? (m_dataPtt ? 3 : 1) : 0), 0);
    if (!on && connected())
        m_socket->flush();
}

void RigControl::requestSharedPttOff(PttReply reply)
{
    if (!m_sharedPttOnSeq) {
        RigLink::requestSharedPttOff(std::move(reply));
        return;
    }
    if (!connected()) {
        emergencyStop();
        reply(false);
        return;
    }
    // A client deadline bounds only its TCP response. Never cancel a
    // pending release because a client timed out or closed its socket.
    const quint64 id = ++m_nextOffReply;
    const int replyMs = releaseTiming(m_rigModel).replyMs;
    m_sharedOffReplies.insert(id, {std::move(reply), QDeadlineTimer(replyMs, Qt::PreciseTimer)});
    QTimer::singleShot(replyMs, Qt::PreciseTimer, this, [this, id] {
        auto waiter = m_sharedOffReplies.take(id);
        if (waiter.reply) {
            emit failed(tr("Shared CAT: the radio has not confirmed RX yet. PTT release is still in progress."));
            waiter.reply(false);
        }
    });
    setPtt(false);
}

void RigControl::finishSharedOffReplies(bool released)
{
    const auto waiting = std::exchange(m_sharedOffReplies, {});
    for (const auto& waiter : waiting)
        waiter.reply(released && !waiter.deadline.hasExpired());
}

void RigControl::sendSharedPttOff(int retries)
{
    // Keep the command and its readback together on the same socket. In
    // particular, a lost serial reply cannot put a frequency write in between.
    send(QStringLiteral("sharedPttOff"), QStringLiteral("T 0"), 0, QString::number(retries));
    if (m_sharedPttCanRead)
        send(QStringLiteral("sharedPttRx"), QStringLiteral("t"), 1, QString::number(retries));
    m_sharedPttOffSeq = m_seq;
    QTimer::singleShot(releaseTiming(m_rigModel).retryMs, Qt::PreciseTimer, this, [this, seq = m_seq, retries] {
        retrySharedPttOff(seq, retries);
    });
    m_socket->flush();
}

void RigControl::confirmSharedPttOff()
{
    if (m_rigModel == kFtdx3000)
        m_swrKnown = m_alcKnown = m_rfPowerKnown = false;
    m_sharedPttOnSeq = 0;
    m_sharedPttOffSeq = 0;
    if (m_sharedPttRestoreHz)
        setFrequency(std::exchange(m_sharedPttRestoreHz, 0));
    finishSharedOffReplies(true);
}

void RigControl::retrySharedPttOff(quint64 seq, int retries)
{
    if (!connected() || !m_sharedPttOnSeq || m_sharedPttOffSeq != seq)
        return;
    m_sharedPttOffSeq = 0;
    if (retries > 0) {
        sendSharedPttOff(retries - 1);
        return;
    }
    finishSharedOffReplies(false);
    emit failed(tr("PTT release was not acknowledged. Check the radio's TX state."));
}

bool RigControl::requestSharedPttOn(PttReply reply, qint64 expectedHz, int pttKind)
{
    // A connected TCP socket does not mean rigctld has finished rig_open().
    // Never leave a key-up queued behind a stalled poll or retune. Ask for
    // fresh evidence on the very same ordered connection first.
    if (!reply || !connected() || m_sharedPttReply || m_sharedPttOnSeq || m_stopInFlight
        || m_morseInFlight || !m_morseQueue.isEmpty()
        || std::any_of(m_pending.cbegin(), m_pending.cend(), [](const Pending& p) {
               return p.kind == QLatin1String("sharedPtt");
           }))
        return false;
    m_sharedPttReply = std::move(reply);
    m_sharedPttHz = expectedHz;
    // Explicit MIC/DATA requests take precedence; the radio profile chooses
    // the source only for the generic PTT command.
    m_sharedPttKind = pttKind == 2 || pttKind == 3 ? pttKind : (m_dataPtt ? 3 : 1);
    m_sharedPttCanRead = m_pttReadbackAvailable;
    m_sharedReadRetries = 0;
    const quint64 id = ++m_sharedPttId;
    m_sharedPttDeadline = QDeadlineTimer(kSharedPttMs, Qt::PreciseTimer);
    QTimer::singleShot(kSharedPttMs, Qt::PreciseTimer, this, [this, id] {
        if (id == m_sharedPttId && m_sharedPttReply) {
            if (!m_sharedPttSent)
                emit failed(tr("Shared CAT: frequency check timed out before transmission."));
            cancelSharedPttOn();
        }
    });
    cancelTxRead();
    if (m_sharedPttReply && m_sharedPttId == id)
        send(QStringLiteral("sharedPtt"), QStringLiteral("f"), 1, QString::number(id));
    return true;
}

void RigControl::cancelSharedPttOn()
{
    finishSharedPtt(false);
}

void RigControl::finishSharedPtt(bool accepted, bool release)
{
    if (!m_sharedPttReply)
        return;
    auto done = std::exchange(m_sharedPttReply, {});
    const bool keyed = std::exchange(m_sharedPttSent, false);
    accepted = accepted && connected() && !m_sharedPttDeadline.hasExpired();
    if (!accepted && keyed && release) {
        emit failed(tr("Shared CAT: TX could not be confirmed; releasing PTT. Check the radio connection and PTT readback."));
        // The key-up might have reached the radio even when its reply is lost.
        if (connected())
            setPtt(false);
        else
            emergencyStop();
    }
    done(accepted);
}

bool RigControl::retrySharedRead(const QString& command)
{
    // A fast, valid but stale reading is different from a missing reply.
    // Only re-read, never repeat a key-up or frequency write. The original
    // deadline covers the entire request, including both settling periods.
    const int delayMs = 25 << m_sharedReadRetries;
    const int reserveMs = m_sharedPttSent ? 0 : kMinPttBudgetMs;
    if (m_sharedReadRetries >= 3 || m_sharedPttDeadline.remainingTime() <= delayMs + reserveMs)
        return false;
    ++m_sharedReadRetries;
    QTimer::singleShot(delayMs, Qt::PreciseTimer, this, [this, command, id = m_sharedPttId] {
        if (!m_sharedPttReply || m_sharedPttId != id)
            return;
        if (!connected() || m_sharedPttDeadline.hasExpired()) {
            cancelSharedPttOn();
            return;
        }
        send(QStringLiteral("sharedPtt"), command, 1, QString::number(id));
    });
    return true;
}

void RigControl::handleSharedPttReply(const Pending& what, const QStringList& lines)
{
    if (!m_sharedPttReply || what.text.toULongLong() != m_sharedPttId)
        return;
    if (!connected() || m_sharedPttDeadline.hasExpired() || m_morseInFlight || m_stopInFlight) {
        cancelSharedPttOn();
        return;
    }
    const bool ok = lines.last() == QLatin1String("RPRT 0");
    if (what.command == QLatin1String("f")) {
        // The F command immediately preceding a Fake It transmission may
        // have been refused or ignored. Never transmit on a different dial.
        const qint64 hz = ok && lines.size() == 3 && lines.first() == QLatin1String("get_freq:")
            && lines.at(1).startsWith(QLatin1String("Frequency:"))
            ? lines.at(1).mid(10).trimmed().toLongLong() : 0;
        if (hz > 0 && m_sharedPttHz && hz != m_sharedPttHz) {
            if (retrySharedRead(what.command))
                return;
            emit failed(tr("Shared CAT: requested %1 Hz, radio reports %2 Hz. Transmission cancelled.")
                            .arg(m_sharedPttHz).arg(hz));
            cancelSharedPttOn();
            return;
        }
        if (hz <= 0 || m_sharedPttDeadline.remainingTime() < kMinPttBudgetMs) {
            emit failed(tr("Shared CAT: could not verify the frequency before transmission."));
            cancelSharedPttOn();
            return;
        }
        m_sharedReadRetries = 0;
        m_sharedPttSent = true;
        if (m_rigModel == kFtdx3000) {
            // Never serve last RX meter readings as live TX telemetry.
            m_swrKnown = m_alcKnown = m_rfPowerKnown = false;
            m_meterCooldown.clear();
            m_meterSeq = 0;
            m_meterReady = {};
        }
        send(what.kind, QStringLiteral("T %1").arg(m_sharedPttKind), 0, what.text);
        m_sharedPttOnSeq = m_seq;
    } else if (what.command == QLatin1String("T 1") || what.command == QLatin1String("T 2")
               || what.command == QLatin1String("T 3")) {
        const bool confirmed = ok && lines.size() == 2 && lines.first() == QStringLiteral("set_ptt: %1").arg(what.command.mid(2));
        if (!confirmed || !m_sharedPttCanRead) {
            finishSharedPtt(confirmed);
            return;
        }
        send(what.kind, QStringLiteral("t"), 1, what.text);
    } else {
        // An explicitly unsupported get_ptt leaves the successful set_ptt
        // acknowledgement authoritative. RX, malformed data or timeout do not.
        const bool unsupported = lines.size() == 2 && lines.first() == QLatin1String("get_ptt:")
            && (lines.last() == QLatin1String("RPRT -11") || lines.last() == QLatin1String("RPRT -4"));
        const auto state = pttState(lines);
        if (state == TxState::Receive && retrySharedRead(what.command))
            return;
        if (unsupported && !m_sharedReadRetries)
            m_sharedPttCanRead = false;
        finishSharedPtt(!m_sharedPttCanRead || state == TxState::Transmit);
    }
}

void RigControl::setPowerOn(bool on)
{
    if (!connected())
        return;
    send(QStringLiteral("setpowerstat"), QStringLiteral("\\set_powerstat %1").arg(on ? 1 : 0), 0);
    m_powerOn = on;
    m_powerStateKnown = true;
    emit changed();
}

void RigControl::setTunerOn(bool on)
{
    if (!connected())
        return;
    send(QStringLiteral("settuner"), QStringLiteral("U TUNER %1").arg(on ? 1 : 0), 0);
    m_tunerOn = on;
    m_tunerKnown = true;
    emit changed();
}

void RigControl::setSpeedWpm(int wpm)
{
    const int clamped = qBound(5, wpm, 60);
    m_wpm = clamped;
    send(QStringLiteral("set"), QStringLiteral("L KEYSPD %1").arg(clamped), 0);
    emit changed();
}

QString RigControl::morseText(const QString& text)
{
    // Il manipolatore della radio vuole le maiuscole e i segni del CW: le
    // Yaesu (comando KM di Hamlib) rifiutano tutto il messaggio per una
    // minuscola o un segno che non conoscono, e le altre lo saltano. Il resto
    // si toglie qui, e il messaggio parte.
    static const QString allowed = QStringLiteral("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 /?.,=+-");
    QString out;
    for (const QChar c : text.toUpper()) {
        if (allowed.contains(c))
            out += c;
    }
    return out.simplified();
}

void RigControl::sendMorse(const QString& text)
{
    cancelTxRead();
    const QString clean = morseText(text);
    if (clean.isEmpty())
        return;
    if (!connected()) {
        emit failed(tr("The radio is not connected: nothing sent in CW"));
        return;
    }
    // Il manipolatore della radio manda solo in CW: in USB o in DATA il testo
    // lo prende e non va in aria. DecoDXLog il modo non lo cambia da solo.
    const QString mode = m_mode.toUpper();
    if (!mode.isEmpty() && !mode.startsWith(QLatin1String("CW")))
        emit failed(tr("The radio is in %1: its keyer sends only in CW. Switch it to CW.").arg(m_mode));
    if (m_yaesuKeyerMemoryMode) {
        // Non lasciare che Hamlib tronchi silenziosamente le macro a 50
        // caratteri. Ogni parte attende la fine stimata della precedente.
        // Conservare anche gli spazi mantiene la separazione delle parole.
        QString remaining = clean;
        while (remaining.size() > 50) {
            const qsizetype space = remaining.lastIndexOf(QLatin1Char(' '), 49);
            const qsizetype length = space > 0 ? space + 1 : 50;
            m_morseQueue.enqueue(remaining.left(length));
            remaining.remove(0, length);
        }
        m_morseQueue.enqueue(remaining);
    } else {
        m_morseQueue.enqueue(clean);
    }
    startNextMorse();
}

void RigControl::stopMorse()
{
    cancelMorseQueue();
    if (m_noStopMorse)
        return;
    // Il nome lungo dei comandi di rigctld vuole la barra rovescia davanti.
    send(QStringLiteral("stopmorse"), QStringLiteral("\\stop_morse"), 0);
}

void RigControl::startNextMorse()
{
    if (m_stopInFlight || m_morseInFlight || m_morseQueue.isEmpty() || !connected())
        return;

    m_morseInFlight = true;
    m_activeMorse = m_morseQueue.dequeue();
    m_activeMorseToken = ++m_morseToken;
    QString payload = m_activeMorse;
    if (m_yaesuKeyerMemoryMode && payload.size() == 1)
        payload += QLatin1Char(' '); // "? " is text; "1 " must not recall memory 1.
    send(QStringLiteral("morse"), QStringLiteral("b %1").arg(payload), 0, m_activeMorse,
         m_activeMorseToken);
}

void RigControl::cancelMorseQueue()
{
    // Invalidare il token e' essenziale: una risposta RPRT della macro
    // annullata puo' arrivare dopo Ferma o dopo una riconnessione.
    ++m_morseToken;
    m_morseQueue.clear();
    m_morseTimer.stop();
    m_morseInFlight = false;
    m_activeMorse.clear();
    m_activeMorseToken = 0;
}

void RigControl::finishMorse(const Pending& what, bool accepted)
{
    if (!m_morseInFlight || what.cwToken == 0 || what.cwToken != m_activeMorseToken)
        return;

    if (!accepted) {
        m_morseInFlight = false;
        m_activeMorse.clear();
        m_activeMorseToken = 0;
        // Un messaggio rifiutato non deve ingoiare quelli dopo: il prossimo
        // parte nel giro successivo, dopo aver mostrato l'errore di questo.
        QTimer::singleShot(0, this, &RigControl::startNextMorse);
        return;
    }

    emit morseSent(what.text);
    // rigctld conferma quando ha passato il testo alla radio, non quando la
    // radio ha finito di batterlo. Aspettare il tempo Morse stimato evita che
    // la macro seguente rimpiazzi il buffer interno prima della fine della
    // precedente, comprese le parti di una macro Yaesu piu' lunga di 50 caratteri.
    const int wpm = m_wpm > 0 ? qBound(5, m_wpm, 60) : 20;
    const int estimated = CwKeyer::millisFor(what.text, wpm);
    m_morseTimer.start(qBound(150, estimated + 180, 120000));
}

void RigControl::emergencyStop()
{
    finishSharedPtt(false, false);
    cancelTxRead();
    cancelMorseQueue();
    // One transaction, even on double clicks. Never create competing CAT
    // sessions per click: raw reads on those sessions can consume replies
    // belonging to an in-flight Hamlib command. Once finished, another Stop
    // still sends PTT OFF (the rig may be keying independently of our UI).
    if (m_stopInFlight)
        return;
    m_stopInFlight = true;
    if (!connected()) {
        sendEmergencyStop();
        return;
    }
    if (m_sharedPttOnSeq)
        setPtt(false);
    else
        send(QStringLiteral("set"), QStringLiteral("T 0"), 0);
    if (!m_emergencyCatOffCommand.isEmpty())
        send(QStringLiteral("set"), QStringLiteral("w %1").arg(m_emergencyCatOffCommand), 0);
    if (!m_noStopMorse)
        send(QStringLiteral("stopmorse"), QStringLiteral("\\stop_morse"), 0);
    m_stopLastSeq = m_seq;
    // Keep an emergency path for a stalled/disconnected CAT, without
    // duplicating every healthy transaction on a second socket.
    m_stopFallback.start();
}

void RigControl::setEmergencyCatOffCommand(const QString& command)
{
    const QString clean = command.trimmed();
    // This value becomes one rigctld protocol line.  It is configured only by
    // RigController, but reject separators here as a defence in depth.
    m_emergencyCatOffCommand = clean.contains(QLatin1Char('\n'))
            || clean.contains(QLatin1Char('\r')) ? QString() : clean;
}

void RigControl::sendEmergencyStop()
{
    if (!m_stopInFlight || m_emergencySocket)
        return;
    m_stopFallback.stop();
    if (m_host.isEmpty() || m_port == 0) {
        finishStopRequest(false);
        return;
    }

    // La socket normale puo' avere davanti interrogazioni CAT o una risposta
    // lenta. Una seconda connessione a rigctld non partecipa alla sua coda
    // locale; manda solo operazioni di arresto idempotenti e si autodistrugge.
    QByteArray commands = QByteArrayLiteral("+T 0\n");
    if (!m_emergencyCatOffCommand.isEmpty())
        commands += QByteArrayLiteral("+w ") + m_emergencyCatOffCommand.toLatin1() + '\n';
    const bool requestMorseStop = !m_noStopMorse;
    if (requestMorseStop)
        commands += QByteArrayLiteral("+\\stop_morse\n");

    auto* emergency = new QTcpSocket(this);
    m_emergencySocket = emergency;
    connect(emergency, &QTcpSocket::connected, emergency, [emergency, commands] {
        emergency->write(commands);
        emergency->flush();
    });
    // bytesWritten only confirms delivery to the OS, not that rigctld has
    // processed the commands. Drain every RPRT before closing the connection.
    connect(emergency, &QTcpSocket::readyRead, this,
            [this, emergency, requestMorseStop, remaining = commands.count('\n')]() mutable {
        while (emergency->canReadLine()) {
            const QByteArray line = emergency->readLine().trimmed();
            if (!line.startsWith("RPRT "))
                continue;
            const int result = line.mid(5).toInt();
            if (--remaining == 0 && requestMorseStop)
                handleStopMorseReply(result);
            else if (result != 0)
                emit failed(tr("The radio answered with an error (rigctld: %1)").arg(result));
            if (remaining == 0) {
                m_emergencySocket.clear();
                emergency->disconnectFromHost();
                finishStopRequest();
                break;
            }
        }
    });
    const auto incomplete = [this, emergency] {
        if (m_emergencySocket == emergency) {
            m_emergencySocket.clear();
            finishStopRequest(false);
            emit failed(tr("CW stop was not acknowledged. Check the radio's TX state."));
        }
        emergency->deleteLater();
    };
    connect(emergency, &QTcpSocket::disconnected, this, incomplete);
    connect(emergency, &QTcpSocket::errorOccurred, this,
            [incomplete](QAbstractSocket::SocketError) { incomplete(); });
    // Anche un rigctld irraggiungibile non deve lasciare una socket appesa.
    QTimer::singleShot(3000, emergency, [emergency, incomplete] {
        emergency->abort();
        incomplete();
    });
    emergency->connectToHost(m_host, m_port);
}

void RigControl::finishStopRequest(bool allowNewMorse)
{
    m_stopFallback.stop();
    m_stopInFlight = false;
    m_stopLastSeq = 0;
    if (allowNewMorse)
        QTimer::singleShot(0, this, &RigControl::startNextMorse);
    else
        cancelMorseQueue();
}

void RigControl::resetStopRequest()
{
    finishStopRequest(false);
    if (m_emergencySocket) {
        QTcpSocket* socket = m_emergencySocket.data();
        m_emergencySocket.clear();
        socket->disconnect(this);
        socket->abort();
        socket->deleteLater();
    }
}

void RigControl::handleStopMorseReply(int result)
{
    if (result == -11 || result == -4) {
        if (m_noStopMorse)
            return;
        m_noStopMorse = true;
        emit failed(tr("This radio cannot stop the CW from CAT: the message ends by itself. "
                       "To cut it short use the radio, or a serial keyer."));
    } else if (result != 0) {
        // A timeout/I/O error is not a permanent lack of support: next Stop
        // must be allowed to retry.
        emit failed(tr("The radio answered with an error (rigctld: %1)").arg(result));
    }
}

void RigControl::readFromRig()
{
    // A reply already buffered (even a partial line) cannot answer a
    // request issued by a callback while processing this same batch.
    const quint64 through = m_seq;
    if (m_lines.isEmpty() && m_buffer.isEmpty())
        m_replyThrough = through;
    m_buffer += m_socket->readAll();
    const QPointer<RigControl> self(this);
    while (true) {
        const int end = m_buffer.indexOf('\n');
        if (end < 0)
            break;
        const QString line = QString::fromUtf8(m_buffer.left(end)).trimmed();
        m_buffer.remove(0, end + 1);
        m_lines << line;

        if (line.startsWith(QLatin1String("RPRT"))) {
            const QStringList block = m_lines;
            m_lines.clear();
            handleReply(block, std::exchange(m_replyThrough, through));
            if (!self || !connected())
                return;
            continue;
        }

        // Rigctld "vero" chiude ogni risposta con RPRT; altri ponti CAT — come
        // quello di Decodium — rispondono col valore nudo e basta. Allora si
        // conta: quando sono arrivate tutte le righe che quella domanda si
        // aspettava, la risposta e' finita lo stesso.
        if (m_pending.isEmpty())
            continue;
        const int wanted = m_pending.head().values;
        if (wanted <= 0)
            continue;
        // Una riga coi due punti ("get_level: KEYSPD", "Mode: CW") dice che
        // questa risposta e' di rigctld vero, e quello il RPRT lo manda sempre:
        // qui non si conta niente e si aspetta.
        //
        // Contare lo stesso era un guaio serio: la risposta si chiudeva al
        // valore nudo, e il RPRT che arrivava subito dopo si prendeva la
        // domanda seguente. Da li' in poi ogni risposta finiva sulla domanda
        // sbagliata — e l'errore "questa radio non manipola" spariva del tutto.
        bool extended = false;
        for (const QString& seen : std::as_const(m_lines)) {
            if (seen.contains(QLatin1Char(':')))
                extended = true;
        }
        if (extended)
            continue;
        if (m_lines.size() >= wanted) {
            QStringList block = m_lines;
            block << QStringLiteral("RPRT 0");
            m_lines.clear();
            m_plainBridge = true;
            handleReply(block, std::exchange(m_replyThrough, through));
            if (!self || !connected())
                return;
        }
    }
}

void RigControl::handleReply(const QStringList& lines, quint64 through)
{
    if (qEnvironmentVariableIsSet("DECODXLOG_RIG_DEBUG"))
        qDebug() << "reply" << lines << "pending" << m_pending.size();
    if (m_pending.isEmpty() || m_pending.constFirst().seq > through)
        return;
    const auto invalidateTelemetry = [this](const QString& kind) {
        if (kind == QLatin1String("powerstat")) m_powerStateKnown = false;
        else if (kind == QLatin1String("swr")) m_swrKnown = false;
        else if (kind == QLatin1String("alc")) m_alcKnown = false;
        else if (kind == QLatin1String("powerwatts")) m_rfPowerKnown = false;
        else if (kind == QLatin1String("tuner")) m_tunerKnown = false;
        else return false;
        return true;
    };
    const QString& header = lines.constFirst();
    const QString command = replyCommand(header);
    if (!command.isEmpty()) {
        // Find the oldest matching request in this batch. Never guess the
        // result of a write or skip over one to deliver a later read.
        qsizetype i = 0;
        for (; i < m_pending.size(); ++i) {
            const Pending& p = m_pending.at(i);
            if (p.seq > through)
                return;
            if (p.values == 0) {
                // A missing ON reply must not swallow a positively identified
                // OFF sent after cancellation or timeout. Never infer ON.
                if (header == QLatin1String("set_ptt: 0") && !m_sharedPttReply
                    && p.kind == QLatin1String("sharedPtt") && (p.command == QLatin1String("T 1") || p.command == QLatin1String("T 3")))
                    continue;
                // Redundant OFF attempts after one confirmed release must
                // not trap subsequent reads behind a missing duplicate reply.
                if (p.kind == QLatin1String("sharedPttOff") && header != QLatin1String("set_ptt: 0")
                    && (!m_sharedPttOnSeq || (command == QLatin1String("t") && m_sharedPttCanRead)))
                    continue;
                if (p.command.section(QLatin1Char(' '), 0, 0) != command)
                    return;
                break;
            }
            if (p.command == command)
                break;
        }
        if (i == m_pending.size())
            return; // unsolicited or stale
        if (i && qEnvironmentVariableIntValue("DECODXLOG_CAT_DIAGNOSTIC") > 0)
            qInfo() << "CAT-DIAG missing" << i << "read replies before" << command;
        bool missingTelemetry = false;
        while (i-- > 0) {
            const Pending skipped = m_pending.dequeue();
            missingTelemetry |= invalidateTelemetry(skipped.kind);
            if (skipped.kind == QLatin1String("pttRead")) {
                // A completion can immediately issue another request.
                QTimer::singleShot(0, this, [this, id = skipped.text.toULongLong()] {
                    finishTxRead(id, TxState::Unknown);
                });
            }
        }
        // Invalidate before any PTT callback, but do not notify observers
        // while the matching reply is still at the head of the queue.
        if (missingTelemetry)
            QTimer::singleShot(0, this, &RigControl::changed);
    } else if (header.startsWith(QLatin1String("get_")) || header.startsWith(QLatin1String("set_"))) {
        return; // unknown extended command
    }
    const Pending what = m_pending.dequeue();
    if (what.seq == m_meterSeq) {
        m_meterSeq = 0;
        // Deliver only after the level below has been parsed or invalidated.
        QTimer::singleShot(0, this, std::exchange(m_meterReady, {}));
    }
    if (!what.text.isEmpty() && (what.kind == QLatin1String("swr") || what.kind == QLatin1String("alc")
                                || what.kind == QLatin1String("powerwatts"))
        && (m_sharedPttOffSeq || what.text.toULongLong() != m_sharedPttOnSeq))
        return; // delayed meter from an earlier transmission
    const int result = lines.last().mid(4).trimmed().toInt();
    if (qEnvironmentVariableIntValue("DECODXLOG_CAT_DIAGNOSTIC") > 0)
        qInfo().noquote() << "CAT-DIAG" << QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)
                          << "reply" << what.seq << what.command << "result" << result;

    if (m_stopInFlight && what.seq == m_stopLastSeq) {
        m_stopFallback.stop();
        m_stopLastSeq = 0;
        // If fallback has started, finish draining it before allowing new CW.
        if (!m_emergencySocket)
            finishStopRequest();
    }

    if (what.kind == QLatin1String("sharedPttOff") || what.kind == QLatin1String("sharedPttRx")) {
        if (!m_sharedPttOnSeq || what.seq <= m_sharedPttOnSeq)
            return;
        const bool reading = what.kind == QLatin1String("sharedPttRx");
        if (reading != m_sharedPttCanRead)
            return; // the paired readback decides, even if OFF itself returned an error
        const bool released = reading ? pttState(lines) == TxState::Receive
            : lines.size() == 2 && header == QLatin1String("set_ptt: 0") && lines.last() == QLatin1String("RPRT 0");
        if (released)
            confirmSharedPttOff();
        else
            retrySharedPttOff(what.seq, what.text.toInt());
        return;
    }
    if (what.kind == QLatin1String("sharedPtt")) {
        handleSharedPttReply(what, lines);
        return;
    }
    if (what.kind == QLatin1String("pttRead")) {
        finishTxRead(what.text.toULongLong(), pttState(lines));
        return;
    }

    if (result != 0) {
        // -1 e' "questa radio non lo sa fare": per il CW vuol dire che il
        // manipolatore della radio non si comanda da qui.
        if (what.kind == QLatin1String("morse") && (result == -11 || result == -4)) {
            finishMorse(what, false);
            // -11 e -4 sono "non lo so fare": il ponte CAT o la radio non
            // manipolano, e i tasti si spengono.
            setStatus(tr("This CAT link does not key CW (rigctld: %1)").arg(result));
            emit morseUnsupported();
            emit failed(tr("The CAT server or radio does not support sending CW text (rigctld: %1). "
                           "For shared CAT, update the master application and enable its transmit permission. "
                           "The radio must support a CAT CW keyer; a direct serial connection is not required.").arg(result));
        } else if (what.kind == QLatin1String("morse")) {
            finishMorse(what, false);
            // Un rifiuto di questo messaggio, non della radio: i tasti restano
            // accesi. Prima uno solo bastava a spegnerli fino al riavvio.
            emit failed(tr("The radio refused the CW text (rigctld: %1). Check that it is in CW (now %2), "
                           "that break-in (BK-IN) is on, and that the CAT server allows transmission.")
                            .arg(result)
                            .arg(m_mode.isEmpty() ? QStringLiteral("?") : m_mode));
        } else if (what.kind == QLatin1String("stopmorse")) {
            handleStopMorseReply(result);
        } else if (invalidateTelemetry(what.kind)) {
            emit changed();
        } else if (what.kind == QLatin1String("setpowerstat") || what.kind == QLatin1String("settuner")) {
            if (what.kind == QLatin1String("setpowerstat")) m_powerStateKnown = false;
            if (what.kind == QLatin1String("settuner")) m_tunerKnown = false;
            emit failed(tr("The radio refused the CAT power/tuner command (rigctld: %1)").arg(result));
            emit changed();
        } else if (what.kind == QLatin1String("split") || what.kind == QLatin1String("txfreq")
                   || what.kind == QLatin1String("setsplit") || what.kind == QLatin1String("splitcheck")
                   || what.kind == QLatin1String("txcheck")) {
            // Questa radio lo split da qui non lo fa: non si chiede piu'.
            m_features &= ~Split;
            if (what.kind == QLatin1String("setsplit"))
                emit failed(tr("The radio does not take split from here (rigctld: %1)").arg(result));
            emit changed();
        } else if (what.kind == QLatin1String("vfo") || what.kind == QLatin1String("setvfo")) {
            m_features &= ~VfoSelect;
            if (what.kind == QLatin1String("setvfo"))
                emit failed(tr("The radio does not change VFO from here (rigctld: %1)").arg(result));
            emit changed();
        } else if (what.kind == QLatin1String("rit") || what.kind == QLatin1String("setrit")) {
            m_features &= ~Rit;
            if (what.kind == QLatin1String("setrit"))
                emit failed(tr("The radio does not take RIT from here (rigctld: %1)").arg(result));
            emit changed();
        } else if (what.kind == QLatin1String("xit") || what.kind == QLatin1String("setxit")) {
            m_features &= ~Xit;
            if (what.kind == QLatin1String("setxit"))
                emit failed(tr("The radio does not take XIT from here (rigctld: %1)").arg(result));
            emit changed();
        } else if (what.kind != QLatin1String("speed")) {
            emit failed(tr("The radio answered with an error (rigctld: %1)").arg(result)
                        + QStringLiteral(" [CAT: %1]").arg(what.command));
        }
        return;
    }

    auto valueOf = [&lines](const QString& key) {
        for (const QString& line : lines) {
            if (line.startsWith(key + QLatin1Char(':')))
                return line.mid(key.size() + 1).trimmed();
        }
        return QString();
    };

    // Senza etichette (risposta nuda) si prendono le righe in ordine.
    QStringList plain;
    for (const QString& line : lines) {
        if (line.startsWith(QLatin1String("RPRT")) || line.endsWith(QLatin1Char(':'))
            || line.contains(QLatin1String(": ")))
            continue;
        plain << line;
    }

    // Una risposta a una domanda partita prima dell'ultimo comando dice lo
    // stato di prima: si aspetta il giro dopo.
    const QString setKind = what.kind == QLatin1String("splitcheck") ? QStringLiteral("split")
                            : what.kind == QLatin1String("txcheck")  ? QStringLiteral("txfreq")
                                                                     : what.kind;
    if (what.seq < m_lastSet.value(setKind, 0))
        return;

    bool moved = false;
    auto first = [&](const QString& label) {
        const QString v = valueOf(label);
        return v.isEmpty() && !plain.isEmpty() ? plain.first() : v;
    };
    if (what.kind == QLatin1String("split") || what.kind == QLatin1String("splitcheck")) {
        const bool on = first(QStringLiteral("Split")).toInt() != 0;
        if (on != m_split) {
            m_split = on;
            moved = true;
        }
        // La radio non ha fatto quello che si e' chiesto: lo si dice, con
        // la ragione piu' probabile.
        if (what.kind == QLatin1String("splitcheck") && on != m_splitWanted) {
            if (m_splitWanted && m_plainBridge)
                emit failed(tr("The radio did not go split. The CAT goes through Decodium, and Decodium does "
                               "not carry out split asked by other programs: it manages split itself, for "
                               "FT8. For split from DecoDXLog, DecoDXLog must hold the CAT of the radio."));
            else if (m_splitWanted)
                emit failed(tr("The radio did not go split: rigctld took the command, but the radio says "
                               "split is off."));
            else
                emit failed(tr("The radio is still split: switch it off on the radio, or from the program "
                               "that holds the CAT."));
        }
    } else if (what.kind == QLatin1String("txcheck")) {
        const qint64 hz = first(QStringLiteral("TX Frequency")).toLongLong();
        if (hz > 0 && hz != m_txHz) {
            m_txHz = hz;
            moved = true;
        }
        // Lo split c'e', ma la trasmissione non e' dove l'abbiamo messa: la
        // frequenza l'ha cambiata chi tiene il CAT.
        if (m_splitWanted && m_splitTxWanted > 0 && std::llabs(hz - m_splitTxWanted) > 100) {
            const QString where = QString::number(hz / 1e6, 'f', 4);
            if (m_plainBridge)
                emit failed(tr("Decodium moved the transmit frequency to %1 MHz: it manages split itself, "
                               "for FT8, and overrides the one from DecoDXLog. For split from DecoDXLog, "
                               "DecoDXLog must hold the CAT of the radio.").arg(where));
            else
                emit failed(tr("The radio is transmitting on %1 MHz, not where the split put it.").arg(where));
        }
    } else if (what.kind == QLatin1String("txfreq")) {
        const qint64 hz = first(QStringLiteral("TX Frequency")).toLongLong();
        if (hz > 0 && hz != m_txHz) {
            m_txHz = hz;
            moved = true;
        }
    } else if (what.kind == QLatin1String("vfo")) {
        const QString v = first(QStringLiteral("VFO")).toUpper();
        if (!v.isEmpty() && v != m_vfo) {
            m_vfo = v;
            moved = true;
        }
    } else if (what.kind == QLatin1String("rit") || what.kind == QLatin1String("xit")) {
        const bool rit = what.kind == QLatin1String("rit");
        const int hz = first(rit ? QStringLiteral("RIT") : QStringLiteral("XIT")).toInt();
        int& target = rit ? m_rit : m_xit;
        if (hz != target) {
            target = hz;
            moved = true;
        }
    } else if (what.kind == QLatin1String("freq")) {
        const QString label = valueOf(QStringLiteral("Frequency"));
        const qint64 hz = (label.isEmpty() && !plain.isEmpty() ? plain.first() : label).toLongLong();
        if (hz > 0 && hz != m_frequencyHz) {
            m_frequencyHz = hz;
            moved = true;
        }
    } else if (what.kind == QLatin1String("mode")) {
        const QString label = valueOf(QStringLiteral("Mode"));
        const QString mode = label.isEmpty() && !plain.isEmpty() ? plain.first() : label;
        if (!mode.isEmpty() && mode != m_mode) {
            m_mode = mode;
            moved = true;
        }
    } else if (what.kind == QLatin1String("speed")) {
        // Both a plain integer and the extended Level Value field are legal.
        // Bridges may format integer levels as e.g. 24.000000.
        const QString text = first(QStringLiteral("Level Value"));
        bool ok = false;
        const double value = text.toDouble(&ok);
        if (ok && value >= 5 && value <= 60 && value == int(value) && int(value) != m_wpm) {
            m_wpm = int(value);
            moved = true;
        }
    } else if (what.kind == QLatin1String("powerstat")) {
        const QString v = first(QStringLiteral("Power Status"));
        m_powerOn = (v.isEmpty() && !plain.isEmpty() ? plain.first() : v).toInt() != 0;
        m_powerStateKnown = true;
        moved = true;
    } else if (what.kind == QLatin1String("swr")) {
        const QString v = first(QStringLiteral("Level Value"));
        bool ok = false;
        const double value = (v.isEmpty() && !plain.isEmpty() ? plain.first() : v).toDouble(&ok);
        if (ok && value >= 1.0) {
            m_swr = value;
            m_swrKnown = true;
            moved = true;
        }
    } else if (what.kind == QLatin1String("alc")) {
        const QString v = first(QStringLiteral("Level Value"));
        bool ok = false;
        const double value = (v.isEmpty() && !plain.isEmpty() ? plain.first() : v).toDouble(&ok);
        if (ok && value >= 0.0) {
            m_alc = value;
            m_alcKnown = true;
            moved = true;
        }
    } else if (what.kind == QLatin1String("powerwatts")) {
        const QString v = first(QStringLiteral("Level Value"));
        bool ok = false;
        const double value = (v.isEmpty() && !plain.isEmpty() ? plain.first() : v).toDouble(&ok);
        if (ok && value >= 0.0) {
            m_rfPowerWatts = value;
            m_rfPowerKnown = true;
            moved = true;
        }
    } else if (what.kind == QLatin1String("tuner")) {
        const QString v = first(QStringLiteral("Tuner"));
        m_tunerOn = (v.isEmpty() && !plain.isEmpty() ? plain.first() : v).toInt() != 0;
        m_tunerKnown = true;
        moved = true;
    } else if (what.kind == QLatin1String("setpowerstat") || what.kind == QLatin1String("settuner")) {
        moved = true;
    } else if (what.kind == QLatin1String("morse")) {
        finishMorse(what, true);
    }

    if (moved)
        emit changed();
}

} // namespace decolog::core
