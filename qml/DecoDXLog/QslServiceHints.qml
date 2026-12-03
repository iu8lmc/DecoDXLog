import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Decodium.UI

Flow {
    id: root
    property string callsign: ""
    property var info: ({})
    property var cluster: null
    property var eqslDirectory: null
    property string qrzState: ""
    property string qrzCall: ""
    property string hamqthState: ""
    property string hamqthCall: ""
    readonly property string normalizedCall: callsign.trim().toUpperCase()
    readonly property bool matches: normalizedCall.length > 0 && String(info.call || "").trim().toUpperCase() === normalizedCall
    readonly property var book: matches && info.callbook ? info.callbook : ({})
    readonly property bool listedLotw: !!cluster && !!cluster.lotwUserActive && cluster.lotwUsers > 0 && cluster.lotwUserActive(normalizedCall)
    readonly property bool bookLotw: !!book.lotw
    readonly property bool bookEqsl: !!book.eqsl
    readonly property bool listedEqsl: normalizedCall.length > 0 && !!eqslDirectory
                                       && eqslDirectory.eqslMemberRevision > 0
                                       && eqslDirectory.isEqslMember(normalizedCall)
    readonly property bool qrzAvailable: qrzState === "available" && qrzCall.trim().toUpperCase() === normalizedCall
    readonly property bool hamqthAvailable: hamqthState === "available" && hamqthCall.trim().toUpperCase() === normalizedCall
    readonly property string lotwText: listedLotw ? qsTr("LoTW · ARRL") : bookLotw ? qsTr("LoTW · callbook") : qsTr("LoTW")
    readonly property string eqslText: listedEqsl ? qsTr("eQSL · member") : bookEqsl ? qsTr("eQSL · callbook") : qsTr("eQSL")
    visible: normalizedCall.length > 0
    Layout.fillWidth: true
    spacing: 6
    Text {
        text: root.lotwText; color: root.listedLotw || root.bookLotw ? Theme.accentColor : Theme.textSecondary; font.pixelSize: 10
        ToolTip.visible: lotwHover.hovered
        ToolTip.text: root.listedLotw ? qsTr("ARRL list: uploaded to LoTW within the last 365 days; not a QSO confirmation.") : qsTr("Callbook indication if available; dim means unknown, not a negative result.")
        HoverHandler { id: lotwHover }
    }
    Text {
        objectName: "eqslServiceLabel"
        text: root.eqslText; color: root.listedEqsl || root.bookEqsl ? Theme.accentColor : Theme.textSecondary; font.pixelSize: 10
        ToolTip.visible: eqslHover.hovered
        ToolTip.text: root.listedEqsl ? qsTr("Listed in the official eQSL membership directory.")
                      : root.bookEqsl ? qsTr("The callbook reports that this station accepts eQSL.")
                      : qsTr("eQSL membership is unknown for this callsign.")
        HoverHandler { id: eqslHover }
    }
    Text { text: root.qrzAvailable ? qsTr("QRZ profile") : qsTr("QRZ"); color: root.qrzAvailable ? Theme.accentColor : Theme.textSecondary; font.pixelSize: 10
        ToolTip.visible: qrzHover.hovered; ToolTip.text: qsTr("Callbook profile lookup; it does not verify QRZ Logbook use.")
        HoverHandler { id: qrzHover } }
    Text { text: root.hamqthAvailable ? qsTr("HamQTH profile") : qsTr("HamQTH"); color: root.hamqthAvailable ? Theme.accentColor : Theme.textSecondary; font.pixelSize: 10
        ToolTip.visible: hamHover.hovered; ToolTip.text: qsTr("Callbook profile lookup; it does not verify logbook use.")
        HoverHandler { id: hamHover } }
    Text { text: qsTr("CRX"); color: Theme.textSecondary; font.pixelSize: 10
        ToolTip.visible: crxHover.hovered; ToolTip.text: qsTr("The other station's service status is unavailable."); HoverHandler { id: crxHover } }
    Text { text: qsTr("HRDLog"); color: Theme.textSecondary; font.pixelSize: 10
        ToolTip.visible: hrdHover.hovered; ToolTip.text: qsTr("The other station's service status is unavailable."); HoverHandler { id: hrdHover } }
}
