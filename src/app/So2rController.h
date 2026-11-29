// DecoDXLog — SO2R: due radio, un operatore.
//
// La radio 1 e' quella di sempre (Impostazioni → Radio); la radio 2 si collega
// qui, per rigctld, TCI, flrig o OmniRig. Una delle due ha il "fuoco": e' quella
// su cui va l'inserimento, la sintonia, il CW. La scatola SO2R (MK2R, SO2RDuino,
// YCCC SO2R+...) si comanda con OTRSP su una porta seriale: TX1/TX2 per il
// trasmettitore, RX1/RX2 per le cuffie, RX1S/RX2S per l'ascolto stereo.
#pragma once

#include "core/FlrigControl.h"
#include "core/OmniRigControl.h"
#include "core/RigControl.h"
#include "core/RotorLink.h"
#include "core/TciControl.h"

#include <QObject>
#include <QString>
#include <functional>

class QSerialPort;

namespace decolog::core {

namespace otrsp {
// Il comando OTRSP per mettere trasmettitore e cuffie: {"TX2", "RX2S"}.
QStringList commands(int focus, bool stereo);
} // namespace otrsp

} // namespace decolog::core

namespace decolog::app {

class So2rController : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool enabled READ enabled WRITE setEnabled NOTIFY changed)
    Q_PROPERTY(int focus READ focus WRITE setFocus NOTIFY focusChanged)
    Q_PROPERTY(bool stereo READ stereo WRITE setStereo NOTIFY focusChanged)
    Q_PROPERTY(QString otrspPort READ otrspPort WRITE setOtrspPort NOTIFY changed)
    Q_PROPERTY(bool otrspOpen READ otrspOpen NOTIFY stateChanged)
    Q_PROPERTY(QString link READ link WRITE setLink NOTIFY changed)          // network, tci, flrig, omnirig
    Q_PROPERTY(QString address READ address WRITE setAddress NOTIFY changed) // host:port, o 1/2 per OmniRig
    Q_PROPERTY(bool radio2Connected READ radio2Connected NOTIFY stateChanged)
    Q_PROPERTY(QString radio2Status READ radio2Status NOTIFY stateChanged)
    Q_PROPERTY(qint64 radio2Hz READ radio2Hz NOTIFY stateChanged)
    Q_PROPERTY(QString radio2Mode READ radio2Mode NOTIFY stateChanged)
    Q_PROPERTY(bool rotor2Enabled READ rotor2Enabled WRITE setRotor2Enabled NOTIFY stateChanged)
    Q_PROPERTY(QString rotor2Backend READ rotor2Backend WRITE setRotor2Backend NOTIFY stateChanged)
    Q_PROPERTY(QString rotor2Host READ rotor2Host WRITE setRotor2Host NOTIFY stateChanged)
    Q_PROPERTY(int rotor2Port READ rotor2Port WRITE setRotor2Port NOTIFY stateChanged)
    Q_PROPERTY(bool rotor2Connected READ rotor2Connected NOTIFY stateChanged)
    Q_PROPERTY(double rotor2Azimuth READ rotor2Azimuth NOTIFY stateChanged)
    Q_PROPERTY(bool rotor2AzimuthKnown READ rotor2AzimuthKnown NOTIFY stateChanged)
    Q_PROPERTY(QVariantMap rotor2Offsets READ rotor2Offsets NOTIFY stateChanged)

public:
    struct Context {
        std::function<void(const QString& category, const QString& text, const QString& level)> activity;
    };

    explicit So2rController(Context context, QObject* parent = nullptr);
    ~So2rController() override;

    void start();

    bool enabled() const { return m_enabled; }
    void setEnabled(bool on);
    int focus() const { return m_enabled ? m_focus : 1; }
    void setFocus(int radio);
    bool stereo() const { return m_stereo; }
    void setStereo(bool on);
    QString otrspPort() const { return m_otrspPort; }
    void setOtrspPort(const QString& port);
    bool otrspOpen() const;
    QString link() const { return m_link; }
    void setLink(const QString& link);
    QString address() const { return m_address; }
    void setAddress(const QString& address);

    bool radio2Connected() const { return m_radio2 && m_radio2->connected(); }
    QString radio2Status() const { return m_radio2 ? m_radio2->status() : QString(); }
    qint64 radio2Hz() const { return m_radio2 ? m_radio2->frequencyHz() : 0; }
    QString radio2Mode() const { return m_radio2 ? m_radio2->mode() : QString(); }
    // La radio 2, quando ha il fuoco: la sintonia e il CW vanno a lei.
    core::RigLink* radio2() const { return m_radio2; }
    bool rotor2Enabled() const { return m_rotor2Enabled; }
    void setRotor2Enabled(bool enabled);
    QString rotor2Backend() const { return m_rotor2Backend; }
    void setRotor2Backend(const QString& backend);
    QString rotor2Host() const { return m_rotor2Host; }
    void setRotor2Host(const QString& host);
    int rotor2Port() const { return m_rotor2Port; }
    void setRotor2Port(int port);
    bool rotor2Connected() const { return m_rotor2Enabled && m_rotor2.state().connected; }
    double rotor2Azimuth() const { return m_rotor2.state().az; }
    bool rotor2AzimuthKnown() const { return rotor2Connected() && m_rotor2.state().updated.isValid(); }
    Q_INVOKABLE bool pointRotor2(double azimuth);
    bool pointRotor2Band(double azimuth,const QString& band);
    QVariantMap rotor2Offsets() const { return m_rotor2Offsets; }
    Q_INVOKABLE void setRotor2Offset(const QString& band,int degrees);
    Q_INVOKABLE void stopRotor2() { if (rotor2Connected()) m_rotor2.halt(); }
    bool radio2HasFocus() const { return m_enabled && m_focus == 2; }

    Q_INVOKABLE void toggleFocus() { setFocus(focus() == 1 ? 2 : 1); }
    Q_INVOKABLE void toggleStereo() { setStereo(!m_stereo); }
    Q_INVOKABLE void connectRadio2();
    Q_INVOKABLE QStringList serialPorts() const;

signals:
    void changed();
    void focusChanged();
    void stateChanged();

private:
    void sendOtrsp();
    void openOtrsp();

    Context m_ctx;
    bool m_enabled{false};
    int m_focus{1};
    bool m_stereo{false};
    QString m_otrspPort;
    QString m_link{QStringLiteral("network")};
    QString m_address{QStringLiteral("127.0.0.1:4533")};
    QSerialPort* m_serial{nullptr};
    core::RigControl m_hamlib;
    core::TciControl m_tci;
    core::FlrigControl m_flrig;
    core::OmniRigControl m_omni;
    core::RigLink* m_radio2{nullptr};
    core::RotorLink m_rotor2;
    bool m_rotor2Enabled{false};
    QString m_rotor2Backend{QStringLiteral("rotctld")};
    QString m_rotor2Host{QStringLiteral("127.0.0.1")};
    int m_rotor2Port{4540};
    QVariantMap m_rotor2Offsets;
    void connectRotor2();
};

} // namespace decolog::app
