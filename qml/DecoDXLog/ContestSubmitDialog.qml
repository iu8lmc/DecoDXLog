// DecoDXLog — mandare il log a gara finita.
//
// Il programma non manda niente da solo: scrive il Cabrillo dove dici tu e
// apre la pagina del contest, che e' il posto dove il log va caricato. Chi
// carica sei tu, e vedi cosa carichi — un log spedito per sbaglio non si
// richiama indietro.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import Decodium.UI

DialogFrame {
    id: root

    readonly property var act: decolog.activation
    property int revision: 0
    readonly property var scoring: { revision; return act.score() }
    readonly property bool arrl10ExportUnavailable: (scoring.ruleSheetAvailable === undefined ? !scoring.valid : !scoring.ruleSheetAvailable)
    property string message: ""
    property bool messageOk: false

    function submissionInfo() {
        const current = act.score()
        const info = act.cabrilloDefaults()
        if (String(current.contestId || "").toUpperCase() === "CQ-WW-RTTY") {
            info.location = rttyLocation.text.trim().toUpperCase()
            info.rttySentExchange = rttyExchange.text.trim().toUpperCase()
        }
        info.claimedScore = current.valid && !Number(current.eligibilityReview || 0) && !Number(current.geographyReview || 0) && !Number(current.duplicateReview || 0) && !Number(current.exchangeReview || 0) ? (current.score || 0) : 0
        info.automaticScore = true
        return info
    }

    Connections { target: root.act; function onChanged() { root.revision++ } }
    Connections { target: decolog; function onLogChanged() { root.revision++ } }

    function openDialog() {
        revision++
        message = ""
        messageOk = false
        open()
    }

    title: qsTr("Send the log")
    dotColor: Theme.accentColor
    dialogKey: "contestsubmit"
    width: 620
    height: 460

    FileDialog {
        id: saveDialog
        title: qsTr("Write the Cabrillo")
        fileMode: FileDialog.SaveFile
        defaultSuffix: "cbr"
        nameFilters: [qsTr("Cabrillo (*.cbr *.log)"), qsTr("All files (*)")]
        onAccepted: {
            const info = root.submissionInfo()
            root.message = root.act.exportCabrillo(selectedFile, info)
            root.messageOk = root.message.length === 0
            if (root.messageOk)
                root.message = qsTr("Cabrillo written. Now upload it on the contest page.")
        }

    }

    // La riga di spiegazione, come nelle altre finestre.
    component Note: Text {
        Layout.fillWidth: true
        wrapMode: Text.Wrap
        color: Theme.textSecondary
        font.pixelSize: 12
    }

    body: ColumnLayout {
        anchors.margins: 14
        spacing: 12

        SectionTitle { text: root.scoring.contestId || qsTr("Contest") }

        RowLayout {
            visible: String(root.scoring.contestId || "").toUpperCase() === "CQ-WW-RTTY"
            Layout.fillWidth: true
            ColumnLayout {
                Layout.fillWidth: true
                Text { text: qsTr("Station location (DX or state/province)"); color: Theme.textSecondary }
                StyledTextField { id: rttyLocation; objectName: "rttyExportLocation"; Layout.fillWidth: true; placeholderText: "DX" }
            }
            ColumnLayout {
                Layout.fillWidth: true
                Text { text: qsTr("Sent zone and location"); color: Theme.textSecondary }
                StyledTextField { id: rttyExchange; objectName: "rttyExportExchange"; Layout.fillWidth: true; placeholderText: "15 DX" }
            }
        }

        Note {
            objectName: "contestSubmitEligibilityWarning"
            visible: Number(root.scoring.eligibilityReview || 0) > 0
            color: Theme.warningColor
            text: qsTr("%1 QSO need band, mode or time review. The log can be exported, but its incomplete score will not be added automatically.").arg(root.scoring.eligibilityReview || 0)
        }
        Note {
            objectName: "contestSubmitExchangeWarning"
            visible: Number(root.scoring.exchangeReview || 0) > 0
            color: Theme.warningColor
            text: qsTr("%1 QSO have a missing or invalid received exchange. Review the log; the score will not be added automatically.").arg(root.scoring.exchangeReview || 0)
        }
        Note {
            objectName: "contestSubmitDuplicateWarning"
            visible: Number(root.scoring.duplicateReview || 0) > 0
            color: Theme.warningColor
            text: qsTr("%1 repeated QSO have conflicting provinces. Check the log; the score will not be added automatically.").arg(root.scoring.duplicateReview || 0)
        }
        Note {
            objectName: "contestSubmitAriEligibilityWarning"
            visible: String(root.scoring.contestId || "").toUpperCase() === "ARI-40-80"
            color: Theme.warningColor
            text: qsTr("Provisional score: verify each station's operating location and licence, the contest period and all other eligibility rules before submitting.")
        }
        Note {
            objectName: "contestSubmitGeographyWarning"
            visible: Number(root.scoring.geographyReview || 0) > 0
            color: Theme.warningColor
            text: qsTr("%1 QSO need geography review. The log can be exported, but its incomplete score will not be added automatically.")
                .arg(root.scoring.geographyReview || 0)
        }
        Note {
            objectName: "arrl10ExportUnavailable"
            visible: root.arrl10ExportUnavailable
            color: Theme.warningColor
            text: String(root.scoring.contestId || "").toUpperCase() === "ARRL-10"
                  ? qsTr("Quick export is unavailable. Use the Cabrillo header in the contest window for a provisional log requiring review.")
                  : qsTr("Cabrillo export is unavailable because this contest has no verified rule sheet.")
        }
        Note {
            visible: !root.scoring.valid
            color: Theme.warningColor
            text: qsTr("The contest score is unavailable and will not be added automatically.")
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Repeater {
                model: [
                    { label: qsTr("QSO"), value: String(root.act.qsoCount || 0) },
                    { label: qsTr("Points"), value: String(root.scoring.points || 0) },
                    { label: qsTr("Mult"), value: String(root.scoring.multipliers || 0) },
                    { label: qsTr("Score"), value: String(root.scoring.score || 0) },
                ]
                Rectangle {
                    required property var modelData
                    Layout.fillWidth: true
                    Layout.preferredHeight: 58
                    radius: 5
                    color: Theme.bgDeep
                    border.color: Theme.borderSoft
                    ColumnLayout {
                        anchors.centerIn: parent
                        spacing: 1
                        Text {
                            Layout.alignment: Qt.AlignHCenter
                            text: modelData.label
                            color: Theme.textSecondary
                            font.family: Theme.monoFamily
                            font.pixelSize: 10
                        }
                        Text {
                            Layout.alignment: Qt.AlignHCenter
                            text: modelData.value
                            color: Theme.accentColor
                            font.family: Theme.monoFamily
                            font.pixelSize: 20
                            font.bold: true
                        }
                    }
                }
            }
        }

        Note {
            visible: !!root.scoring.valid && Number(root.scoring.eligibilityReview || 0) === 0 && Number(root.scoring.geographyReview || 0) === 0 && Number(root.scoring.duplicateReview || 0) === 0 && Number(root.scoring.exchangeReview || 0) === 0
            text: root.scoring.submitHours > 0
                  ? qsTr("The log goes uploaded on the contest page, within %n hour(s) from the end "
                         + "of the contest. The score written in the Cabrillo is the one counted "
                         + "here; who checks the logs recounts it anyway.", "", root.scoring.submitHours)
                  : root.scoring.submitDays > 0
                  ? qsTr("The log goes uploaded on the contest page, within %n day(s) from the end "
                         + "of the contest. The score written in the Cabrillo is the one counted "
                         + "here; who checks the logs recounts it anyway.", "", root.scoring.submitDays)
                  : qsTr("The log goes uploaded on the contest page. The score written in the "
                         + "Cabrillo is the one counted here; who checks the logs recounts it anyway.")
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            GlassButton {
                objectName: "contestWriteCabrillo"
                text: qsTr("Write the Cabrillo…")
                enabled: !root.arrl10ExportUnavailable
                tone: Theme.primaryColor
                filled: true
                onClicked: saveDialog.open()
            }
            GlassButton {
                text: qsTr("Open the contest page")
                tone: Theme.accentColor
                enabled: (root.scoring.submitUrl || "").length > 0
                onClicked: Qt.openUrlExternally(root.scoring.submitUrl)
            }
            Item { Layout.fillWidth: true }
        }

        Text {
            Layout.fillWidth: true
            visible: (root.scoring.submitUrl || "").length > 0
            text: root.scoring.submitUrl || ""
            color: Theme.textSecondary
            font.family: Theme.monoFamily
            font.pixelSize: 11
            wrapMode: Text.WrapAnywhere
        }
        Text {
            Layout.fillWidth: true
            visible: (root.scoring.submitUrl || "").length === 0 && !root.arrl10ExportUnavailable
            wrapMode: Text.Wrap
            text: qsTr("For this contest the program does not know where the log goes: write the "
                       + "Cabrillo and send it the way the rules say.")
            color: Theme.warningColor
            font.pixelSize: 12
        }

        Text {
            Layout.fillWidth: true
            visible: root.message.length > 0
            text: root.message
            color: root.messageOk ? Theme.accentColor : Theme.errorColor
            wrapMode: Text.Wrap
            font.pixelSize: 12
        }

        Item { Layout.fillHeight: true }

        RowLayout {
            Layout.fillWidth: true
            Item { Layout.fillWidth: true }
            GlassButton { text: qsTr("Close"); onClicked: root.close() }
        }
    }
}
