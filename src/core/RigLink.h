// DecoDXLog — la radio, comunque ci si arrivi.
//
// Alla radio si arriva in due modi: attraverso rigctld, il demone di Hamlib
// (RigControl), o con TCI, il protocollo delle SDR Expert Electronics e di chi
// lo parla (TciControl). Per chi sta sopra — il pannello CW, la barra con la
// frequenza, il cluster che sintonizza — e' la stessa radio: questa e' la
// faccia che hanno in comune.
#pragma once

#include <QDeadlineTimer>
#include <QTimer>
#include <functional>
#include <utility>
#include <QObject>
#include <QString>

namespace decolog::core {

class RigLink : public QObject {
    Q_OBJECT

public:
    explicit RigLink(QObject* parent = nullptr) : QObject(parent) {}
    ~RigLink() override
    {
        if (m_txReply)
            std::exchange(m_txReply, {})(TxState::Unknown);
    }

    virtual void disconnectFromRig() = 0;
    virtual bool connected() const = 0;
    virtual qint64 frequencyHz() const = 0;
    // Il modo come lo scrive Hamlib: USB, LSB, CW, AM, FM, PKTUSB, PKTLSB…
    virtual QString mode() const = 0;
    virtual int speedWpm() const = 0;
    // Cosa sta succedendo, in una riga da mostrare a chi guarda.
    virtual QString status() const = 0;

    virtual void refresh() = 0;
    virtual void setFrequency(qint64 hz) = 0;
    // Il modo come lo scrive Hamlib (USB, CW, PKTUSB…).
    virtual void setMode(const QString& mode) = 0;
    enum class TxState { Unknown, Receive, Transmit };
    using TxReply = std::function<void(TxState)>;

    // Each read is bound to this connection and has a short deadline. A
    // delayed answer, a reconnect or a local TX command invalidates it.
    void readTransmitState(TxReply done)
    {
        if (!connected() || m_txReply) {
            done(TxState::Unknown);
            return;
        }
        const quint64 id = ++m_txRead;
        m_txReply = std::move(done);
        m_txDeadline = QDeadlineTimer(1500, Qt::PreciseTimer);
        QTimer::singleShot(1500, Qt::PreciseTimer, this, [this, id] { finishTxRead(id, TxState::Unknown); });
        queryTransmitState(id);
    }

    virtual void setPtt(bool on) = 0;
    // True only when the connected backend is known to support distinct
    // CAT microphone and data PTT requests.
    virtual bool sharedPttMicDataSupported() const { return false; }

    // CatShare may only report success once an asynchronous backend has
    // confirmed PTT. A refused request never takes ownership of the callback.
    using PttReply = std::function<void(bool)>;
    virtual bool requestSharedPttOn(PttReply reply, qint64 /*expectedHz*/ = 0, int /*pttKind*/ = 1)
    {
        setPtt(true);
        if (reply)
            reply(true);
        return true;
    }
    virtual void cancelSharedPttOn() {}
    virtual void requestSharedPttOff(PttReply reply)
    {
        setPtt(false);
        reply(true);
    }
    // A backend that defers automatic TX metering may refresh one level
    // asynchronously for the PTT owner. Otherwise use the existing cache.
    virtual bool requestSharedMeter(const QString&, std::function<void()>) { return false; }
    virtual bool powerOn() const { return connected(); }
    virtual bool powerStateKnown() const { return false; }
    virtual double swr() const { return 0.0; }
    virtual bool swrKnown() const { return false; }
    virtual double alc() const { return 0.0; }
    virtual bool alcKnown() const { return false; }
    virtual double rfPowerWatts() const { return 0.0; }
    virtual bool rfPowerKnown() const { return false; }
    virtual bool tunerOn() const { return false; }
    virtual bool tunerKnown() const { return false; }
    virtual void setPowerOn(bool on)
    {
        Q_UNUSED(on);
        emit failed(tr("This radio link cannot control power"));
    }
    virtual void setTunerOn(bool on)
    {
        Q_UNUSED(on);
        emit failed(tr("This radio link cannot control the tuner"));
    }
    virtual void setSpeedWpm(int wpm) = 0;
    virtual void sendMorse(const QString& text) = 0;
    virtual void stopMorse() = 0;
    // Arresto di sicurezza: prima si rilascia il PTT, poi si ferma il keyer.
    // L'ordine e' importante: un backend puo' avere il CW in una coda o in una
    // memoria della radio, mentre togliere il PTT deve essere il primo comando
    // che vede. I backend che hanno una via urgente la sovrascrivono.
    virtual void emergencyStop()
    {
        setPtt(false);
        stopMorse();
    }

    // Split, i due VFO, RIT e XIT. Non tutte le radio (e non tutti i
    // collegamenti) li sanno fare: features() dice cosa, e il resto risponde
    // failed().
    enum Feature { Split = 1, VfoSelect = 2, Rit = 4, Xit = 8 };
    virtual int features() const { return 0; }
    virtual bool split() const { return false; }
    // In split: la frequenza di trasmissione (il VFO B); 0 se non si sa.
    virtual qint64 txFrequencyHz() const { return 0; }
    virtual QString vfo() const { return {}; }   // "VFOA", "VFOB"
    virtual int ritHz() const { return 0; }
    virtual int xitHz() const { return 0; }
    // Split acceso con la trasmissione su `txHz` (0 = dove sta il VFO B).
    virtual void setSplit(bool on, qint64 txHz = 0)
    {
        Q_UNUSED(on);
        Q_UNUSED(txHz);
        emit failed(tr("This radio link does not do split"));
    }
    virtual void setVfo(const QString& vfo)
    {
        Q_UNUSED(vfo);
        emit failed(tr("This radio link cannot choose the VFO"));
    }
    // 0 spegne.
    virtual void setRit(int hz)
    {
        Q_UNUSED(hz);
        emit failed(tr("This radio link does not do RIT"));
    }
    virtual void setXit(int hz)
    {
        Q_UNUSED(hz);
        emit failed(tr("This radio link does not do XIT"));
    }

protected:
    virtual void queryTransmitState(quint64 id) { finishTxRead(id, TxState::Unknown); }
    void finishTxRead(quint64 id, TxState state)
    {
        if (id != m_txRead || !m_txReply)
            return;
        auto done = std::exchange(m_txReply, {});
        done(connected() && !m_txDeadline.hasExpired() ? state : TxState::Unknown);
    }
    void cancelTxRead() { finishTxRead(m_txRead, TxState::Unknown); }

private:
    quint64 m_txRead{0};
    QDeadlineTimer m_txDeadline;
    TxReply m_txReply;

signals:
    void changed();
    void failed(const QString& message);
    // Il testo e' stato preso dalla radio: e' partito in aria.
    void morseSent(const QString& text);
    // Questa radio (o questo ponte CAT) il CW non lo sa mandare.
    void morseUnsupported();
};

} // namespace decolog::core
