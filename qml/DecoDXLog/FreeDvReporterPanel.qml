import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Decodium.UI

Item {
    id: root

    ColumnLayout {
        anchors.fill: parent
        spacing: 8

        RowLayout {
            Layout.fillWidth: true
            spacing: 10
            GlassButton {
                text: decolog.freeDvReporter.running ? qsTr("Disconnect") : qsTr("Connect")
                tone: decolog.freeDvReporter.running ? Theme.warningColor : Theme.primaryColor
                buttonHeight: 28
                onClicked: decolog.freeDvReporter.running
                           ? decolog.freeDvReporter.stop()
                           : decolog.freeDvReporter.start()
            }
            Text {
                Layout.fillWidth: true
                text: decolog.freeDvReporter.connected ? qsTr("Connected to the public feed")
                      : decolog.freeDvReporter.running ? qsTr("Connecting to FreeDV Reporter…")
                      : decolog.freeDvReporter.error.length ? decolog.freeDvReporter.error
                      : qsTr("Disconnected")
                color: decolog.freeDvReporter.connected ? Theme.accentColor
                     : decolog.freeDvReporter.error.length ? Theme.errorColor : Theme.textSecondary
                font.pixelSize: 12
                elide: Text.ElideRight
            }
            Text {
                text: qsTr("%1 stations").arg(decolog.freeDvReporter.count)
                color: Theme.textSecondary
                font.family: Theme.monoFamily
                font.pixelSize: 11
            }
        }

        Text {
            Layout.fillWidth: true
            text: qsTr("Public station reports from FreeDV Reporter. This panel is read-only and sends no station, frequency, or transmission reports.")
            wrapMode: Text.WordWrap
            color: Theme.textSecondary
            font.pixelSize: 11
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Text { Layout.preferredWidth: 105; text: qsTr("Callsign"); color: Theme.textSecondary; font.bold: true; font.pixelSize: 11 }
            Text { Layout.preferredWidth: 75; text: qsTr("Grid"); color: Theme.textSecondary; font.bold: true; font.pixelSize: 11 }
            Text { Layout.preferredWidth: 85; text: qsTr("Frequency"); color: Theme.textSecondary; font.bold: true; font.pixelSize: 11 }
            Text { Layout.preferredWidth: 72; text: qsTr("Mode"); color: Theme.textSecondary; font.bold: true; font.pixelSize: 11 }
            Text { Layout.preferredWidth: 72; text: qsTr("State"); color: Theme.textSecondary; font.bold: true; font.pixelSize: 11 }
            Text { Layout.fillWidth: true; text: qsTr("Message / heard station"); color: Theme.textSecondary; font.bold: true; font.pixelSize: 11 }
        }

        ListView {
            id: stations
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            spacing: 2
            model: decolog.freeDvReporter
            ScrollBar.vertical: PanelScrollBar {}
            delegate: Rectangle {
                required property string callsign
                required property string grid
                required property real frequencyMHz
                required property string mode
                required property string status
                required property bool rxOnly
                required property string message
                required property var snr
                required property var heardSnr
                required property string heardBy
                required property string rxCallsign
                width: ListView.view.width
                height: 30
                radius: 3
                color: index % 2 ? Theme.bgMedium : Theme.bgDeep
                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 8
                    anchors.rightMargin: 8
                    spacing: 8
                    Text { Layout.preferredWidth: 105; text: callsign.length ? callsign : qsTr("Unknown"); color: Theme.primaryColor; font.bold: true; font.family: Theme.monoFamily; font.pixelSize: 11; elide: Text.ElideRight }
                    Text { Layout.preferredWidth: 75; text: grid; color: Theme.textPrimary; font.family: Theme.monoFamily; font.pixelSize: 11 }
                    Text { Layout.preferredWidth: 85; text: frequencyMHz > 0 ? frequencyMHz.toFixed(3) + " MHz" : "—"; color: Theme.textSecondary; font.family: Theme.monoFamily; font.pixelSize: 10 }
                    Text { Layout.preferredWidth: 72; text: mode; color: Theme.textSecondary; font.family: Theme.monoFamily; font.pixelSize: 10 }
                    Text { Layout.preferredWidth: 72; text: status; color: rxOnly ? Theme.textSecondary : status === "TX" ? Theme.warningColor : Theme.accentColor; font.bold: true; font.pixelSize: 10 }
                    Text {
                        Layout.fillWidth: true
                        text: message.length ? message
                              : rxCallsign.length ? qsTr("Hears %1%2").arg(rxCallsign).arg(snr === null || snr === undefined ? "" : " (%1 dB)".arg(snr))
                              : heardBy.length ? qsTr("Heard by %1%2").arg(heardBy).arg(heardSnr === null || heardSnr === undefined ? "" : " (%1 dB)".arg(heardSnr)) : ""
                        color: Theme.textSecondary
                        font.pixelSize: 10
                        elide: Text.ElideRight
                    }
                }
            }
            Text {
                anchors.centerIn: parent
                visible: stations.count === 0
                text: decolog.freeDvReporter.connected ? qsTr("No station reports are currently available.") : qsTr("Connect to load the current public station reports.")
                color: Theme.textSecondary
                font.pixelSize: 12
            }
        }
    }
}
