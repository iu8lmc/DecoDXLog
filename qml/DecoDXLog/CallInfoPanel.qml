// DecoDXLog — a destra: cosa sa il log del nominativo che si sta lavorando.
//
// Nel mockup la testata dice "QRZ.com": il callbook arriva con le release 1.x.
// Fino ad allora nome, QTH e locatore vengono dai QSO gia' fatti, e la testata
// lo dichiara.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Window
import Decodium.UI

GlassPanel {
    id: root

    signal openQso(var id)

    readonly property var info: decolog.callInfo
    readonly property bool hasCall: (info.call || "").length > 0
    readonly property bool worked: (info.count || 0) > 0
    readonly property string profileCall: String(info.call || "").trim().toUpperCase()
    readonly property var journeyOrigin: decolog.myPosition
    readonly property bool canShowJourney: hasCall && hasCoordinates(journeyOrigin) && hasCoordinates(info.position)
    function openQrzUrl(url) { Qt.openUrlExternally(url) }
    function openHamqthUrl(url) { Qt.openUrlExternally(url) }

    function hasCoordinates(point) {
        return !!point && Number.isFinite(point.lat) && Math.abs(point.lat) <= 90
                       && Number.isFinite(point.lon) && Math.abs(point.lon) <= 180
    }

    function showJourney() {
        if (!canShowJourney)
            return
        const profile = decolog.stationProfiles.activeProfile || {}
        journey.openJourney({
            fields: {STATION_CALLSIGN: profile.stationCallsign || decolog.deCall, CALL: profileCall},
            preview: {origin: journeyOrigin, destination: info.position, approximate: !!info.positionApprox}
        })
    }

    QsoJourneyLauncher { id: journey; objectName: "callJourneyLauncher" }

    function showSlot(band, group, entity) {
        slotWindow.rows = []
        slotWindow.loading = true
        slotWindow.failed = false
        slotWindow.requestToken = Date.now().toString() + Math.random().toString()
        slotWindow.title = (entity ? (root.info.entity || qsTr("Entity")) : root.info.call)
                           + " · " + band + " · " + group
        slotWindow.show()
        slotWindow.raise()
        decolog.requestBandModeQsos(slotWindow.requestToken, entity ? "" : root.info.call,
                                    entity ? (root.info.entityDxcc || 0) : 0, band, group)
    }

    Window {
        id: slotWindow
        width: 680; height: 440
        minimumWidth: 420; minimumHeight: 240
        transientParent: root.Window.window
        flags: Qt.Window | Qt.WindowTitleHint | Qt.WindowCloseButtonHint | Qt.WindowSystemMenuHint
        color: Theme.bgDeep
        property string requestToken: ""
        property var rows: []
        property bool loading: false
        property bool failed: false
        Connections {
            target: decolog
            function onBandModeQsosReady(token, rows, ok) {
                if (token !== slotWindow.requestToken) return
                slotWindow.rows = rows
                slotWindow.failed = !ok
                slotWindow.loading = false
            }
        }
        ColumnLayout {
            anchors.fill: parent; anchors.margins: 14; spacing: 8
            Text {
                Layout.fillWidth: true
                text: slotWindow.loading ? qsTr("Loading QSOs…")
                      : slotWindow.failed ? qsTr("Could not load QSOs.")
                      : qsTr("%n QSO(s) · click a row to open its details", "", slotWindow.rows.length)
                color: Theme.textSecondary; font.pixelSize: 12
            }
            ListView {
                Layout.fillWidth: true; Layout.fillHeight: true
                clip: true; spacing: 2
                model: slotWindow.rows
                ScrollBar.vertical: PanelScrollBar {}
                delegate: Rectangle {
                    required property var modelData
                    width: ListView.view.width; height: 36; radius: 3
                    color: itemHover.hovered ? Theme.bgMedium : "transparent"
                    RowLayout {
                        anchors.fill: parent; anchors.leftMargin: 8; anchors.rightMargin: 8; spacing: 12
                        Text { text: modelData.call; Layout.preferredWidth: 100; color: Theme.accentColor; font.bold: true }
                        Text { text: (modelData.date || "").replace("T", " ").slice(0, 16); Layout.fillWidth: true; color: Theme.textSecondary }
                        Text { text: modelData.mode; Layout.preferredWidth: 55; color: Theme.textSecondary }
                        Text {
                            text: modelData.confirmed ? qsTr("Confirmed") + " · " + modelData.services : qsTr("Unconfirmed")
                            Layout.preferredWidth: 180; elide: Text.ElideRight
                            color: modelData.confirmed ? Theme.successColor : Theme.warningColor
                        }
                    }
                    HoverHandler { id: itemHover; cursorShape: Qt.PointingHandCursor }
                    TapHandler {
                        onTapped: {
                            const qsoId = modelData.id
                            slotWindow.close()
                            Qt.callLater(function() { root.openQso(qsoId) })
                        }
                    }
                }
            }
        }
    }

    title: qsTr("Call info")
    dotColor: Theme.secondaryColor
    headerTools: [
        Text {
            anchors.verticalCenter: parent.verticalCenter
            // Da dove vengono nome e QTH: il callbook scelto, o solo il log.
            text: decolog.callbookBusy ? (root.info.callbookSource || "") + " …"
                : root.info.callbook ? root.info.callbook.source
                : root.info.callbookSource ? root.info.callbookSource + " · " + qsTr("log") : qsTr("from log")
            color: Theme.textSecondary
            font.family: Theme.monoFamily
            font.pixelSize: 11
        }
    ]

    // L'ora locale dall'altra parte scorre: si ricalcola ogni minuto.
    property string localTime: ""
    function updateLocalTime() {
        if (root.info.utcOffsetHours === undefined) {
            localTime = "—"
            return
        }
        const d = new Date(Date.now() + root.info.utcOffsetHours * 3600000)
        localTime = ("0" + d.getUTCHours()).slice(-2) + ":" + ("0" + d.getUTCMinutes()).slice(-2)
    }
    onInfoChanged: updateLocalTime()
    Timer { interval: 30000; running: true; repeat: true; onTriggered: root.updateLocalTime() }

    ScrollView {
        anchors.fill: parent
        contentWidth: availableWidth
        clip: true
        ScrollBar.vertical: PanelScrollBar {}

        ColumnLayout {
            width: parent.width
            spacing: 10

            Text {
                visible: !root.hasCall
                Layout.fillWidth: true
                Layout.topMargin: 20
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
                text: qsTr("Select a QSO or type a callsign.\nThe call Decodium is working shows up here by itself.")
                color: Theme.textSecondary
                font.pixelSize: 12
            }

            RowLayout {
                visible: root.hasCall
                Layout.fillWidth: true
                spacing: 10

            // La foto del callbook, quando c'e'.
            Rectangle {
                visible: root.info.callbook !== undefined && (root.info.callbook.imageUrl || "").length > 0
                Layout.preferredWidth: 56
                Layout.preferredHeight: 56
                Layout.alignment: Qt.AlignTop
                radius: 4
                color: Theme.bgMedium
                border.width: 1
                border.color: Theme.glassBorder
                clip: true
                Image {
                    id: photo
                    anchors.fill: parent
                    anchors.margins: 1
                    source: parent.visible ? root.info.callbook.imageUrl : ""
                    fillMode: Image.PreserveAspectCrop
                    asynchronous: true
                    sourceSize.width: 112
                    sourceSize.height: 112
                }
                Text {
                    anchors.centerIn: parent
                    visible: photo.status !== Image.Ready
                    text: photo.status === Image.Loading ? "…" : qsTr("photo")
                    color: Theme.textSecondary
                    font.family: Theme.monoFamily
                    font.pixelSize: 10
                }

                // Col mouse sopra, la foto grande: 640x480, in una finestrella
                // sua che puo' uscire dal pannello. Sta DI FIANCO alla
                // miniatura, mai sotto il mouse: se il mouse ci finisce sopra,
                // la miniatura perde l'hover, la foto sparisce, l'hover torna e
                // la foto ricompare — era il lampeggio. E si chiude con un
                // attimo di ritardo, cosi' passare dalla miniatura alla foto
                // grande non la fa sparire.
                HoverHandler {
                    id: photoHover
                    cursorShape: Qt.PointingHandCursor
                    onHoveredChanged: {
                        if (hovered) {
                            bigPhotoHide.stop()
                            if (photo.status === Image.Ready && !bigPhoto.opened)
                                bigPhotoShow.start()
                        } else {
                            bigPhotoShow.stop()
                            bigPhotoHide.start()
                        }
                    }
                }
                Timer { id: bigPhotoShow; interval: 250; onTriggered: bigPhoto.open() }
                Timer {
                    id: bigPhotoHide
                    interval: 180
                    onTriggered: if (!photoHover.hovered && !bigPhotoHover.hovered) bigPhoto.close()
                }
                Popup {
                    id: bigPhoto
                    // A sinistra se la miniatura sta nella meta' destra dello
                    // schermo, a destra altrimenti: dove c'e' posto.
                    readonly property bool onLeft: {
                        const at = parent.mapToGlobal(0, 0)
                        const screen = parent.Window.window ? parent.Window.window.screen : null
                        const middle = screen ? screen.virtualX + screen.width / 2 : 960
                        return at.x > middle
                    }
                    x: onLeft ? -width - 10 : parent.width + 10
                    y: -40
                    padding: 4
                    popupType: Popup.Window
                    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
                    background: Rectangle { color: Theme.panelColor; border.color: Theme.glassBorder; radius: 6 }
                    contentItem: Item {
                        implicitWidth: 640
                        implicitHeight: 480
                        Image {
                            anchors.fill: parent
                            source: photo.source
                            fillMode: Image.PreserveAspectFit
                            asynchronous: true
                            sourceSize.width: 640
                            sourceSize.height: 480
                        }
                        HoverHandler {
                            id: bigPhotoHover
                            onHoveredChanged: if (!hovered) bigPhotoHide.start()
                        }
                    }
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 2
                RowLayout {
                    spacing: 8
                    Text {
                        text: root.info.call || ""
                        color: Theme.textPrimary
                        font.family: Theme.monoFamily
                        font.pixelSize: 20
                        font.bold: true
                        font.letterSpacing: 0.8
                    }
                    Pill {
                        text: root.worked ? qsTr("worked %1×").arg(root.info.count) : qsTr("new station")
                        tone: root.worked ? Theme.textSecondary : Theme.accentColor
                        pillHeight: 20
                        fontPixelSize: 10
                    }
                    // L'entita' conta piu' del nominativo: e' quella che fa l'award.
                    Pill {
                        readonly property bool hasEntity: root.info.entityDxcc !== undefined && !root.info.entityCounting
                        readonly property bool newDxcc: hasEntity && root.info.entityWorked === 0
                        readonly property bool newOnBand: hasEntity && !newDxcc && decolog.dialBand.length > 0
                                                          && (root.info.entityBands || []).indexOf(decolog.dialBand) < 0
                        visible: newDxcc || newOnBand
                        text: newDxcc ? qsTr("NEW DXCC") : qsTr("NEW DXCC on %1").arg(decolog.dialBand)
                        tone: Theme.warningColor
                        pillHeight: 20
                        fontPixelSize: 10
                    }
                }
                Text {
                    Layout.fillWidth: true
                    visible: text.length > 0
                    elide: Text.ElideRight
                    text: [root.info.name, root.info.qth].filter(s => s).join(" · ")
                    color: Theme.textPrimary
                    font.pixelSize: 12
                }
                Text {
                    Layout.fillWidth: true
                    visible: text.length > 0
                    elide: Text.ElideRight
                    text: {
                        const parts = []
                        if (root.info.gridsquare) parts.push(root.info.gridsquare)
                        // Lo stato: la provincia, lo stato USA, la prefettura.
                        if (root.info.state) parts.push(decolog.subdivisionName(root.info.state, root.info.entityDxcc || root.info.dxcc || 0))
                        if (root.info.country) parts.push(root.info.country)
                        if (root.info.entityDxcc) parts.push("DXCC " + root.info.entityDxcc)
                        if (root.info.cqz) parts.push("CQ " + root.info.cqz)
                        if (root.info.ituz) parts.push("ITU " + root.info.ituz)
                        return parts.join(" · ")
                    }
                    color: Theme.textSecondary
                    font.family: Theme.monoFamily
                    font.pixelSize: 11
                }
                Row {
                    visible: root.info.callbook !== undefined
                    spacing: 6
                    Pill { visible: !!(root.info.callbook && root.info.callbook.lotw); text: "LoTW user"; tone: Theme.accentColor; pillHeight: 18; fontPixelSize: 9 }
                    Pill { visible: !!(root.info.callbook && root.info.callbook.eqsl); text: "eQSL"; tone: Theme.secondaryColor; pillHeight: 18; fontPixelSize: 9 }
                    Pill {
                        visible: !!root.info.callbook && (root.info.callbook.qslVia || "").length > 0
                        text: "QSL " + (root.info.callbook ? root.info.callbook.qslVia : "")
                        tone: Theme.textSecondary
                        pillHeight: 18
                        fontPixelSize: 9
                    }
                }
                Text {
                    objectName: "callInfoEntityMismatch"
                    Layout.fillWidth: true
                    visible: !!root.info.entityMismatch
                    wrapMode: Text.Wrap
                    textFormat: Text.PlainText
                    color: Theme.warningColor
                    text: qsTr("DXCC differs: CTY %1 (%2); callbook %3 (%4). Verify before logging.")
                          .arg(root.info.entity || "").arg(root.info.entityDxcc || "")
                          .arg(root.info.callbookEntity || "").arg(root.info.callbookDxcc || "")
                }
                Text {
                    Layout.fillWidth: true
                    visible: (root.info.callbookError || "").length > 0
                    wrapMode: Text.Wrap
                    text: root.info.callbookError || ""
                    color: (root.info.callbookError || "").toLowerCase().indexOf("not found") >= 0
                           ? Theme.textSecondary : Theme.warningColor
                    font.family: Theme.monoFamily
                    font.pixelSize: 10
                }
            }
            }

            Flow {
                visible: root.hasCall
                Layout.fillWidth: true
                spacing: 6

                Item {
                    objectName: "qrzProfileArea"
                    width: qrzButton.implicitWidth; height: qrzButton.implicitHeight
                    GlassButton {
                        id: qrzButton
                        objectName: "qrzProfileButton"
                        text: qsTr("View on QRZ.com")
                        tone: Theme.primaryColor
                        readonly property string profileUrl: "https://www.qrz.com/db/" + encodeURIComponent(root.profileCall)
                        enabled: root.profileCall.length > 0 && decolog.qrzProfileState === "available"
                                 && decolog.qrzProfileCall === root.profileCall
                        Accessible.description: enabled ? qsTr("Open this callsign on QRZ.com")
                                               : decolog.qrzProfileState === "checking" && decolog.qrzProfileCall === root.profileCall
                                                 ? qsTr("Checking the QRZ.com profile…")
                                                 : qsTr("QRZ.com profile not verified; check your connection and QRZ callbook settings")
                        onClicked: root.openQrzUrl(profileUrl)
                    }
                    HoverHandler { id: qrzHover }
                    ToolTip.visible: qrzHover.hovered
                    ToolTip.delay: 500
                    ToolTip.text: qrzButton.Accessible.description
                }
                Item {
                    objectName: "hamqthProfileArea"
                    width: hamqthButton.implicitWidth; height: hamqthButton.implicitHeight
                    GlassButton {
                        id: hamqthButton
                        objectName: "hamqthProfileButton"
                        text: qsTr("View on HamQTH")
                        tone: Theme.primaryColor
                        readonly property string profileUrl: "https://www.hamqth.com/" + encodeURIComponent(root.profileCall)
                        enabled: root.profileCall.length > 0 && decolog.hamqthProfileState === "available"
                                 && decolog.hamqthProfileCall === root.profileCall
                        Accessible.description: enabled ? qsTr("Open this callsign on HamQTH (data provided by HamQTH.com)")
                                               : decolog.hamqthProfileState === "checking" && decolog.hamqthProfileCall === root.profileCall
                                                 ? qsTr("Checking the HamQTH profile…")
                                                 : qsTr("HamQTH profile not verified; check your connection and HamQTH callbook settings")
                        onClicked: root.openHamqthUrl(profileUrl)
                    }
                    HoverHandler { id: hamqthHover }
                    ToolTip.visible: hamqthHover.hovered
                    ToolTip.delay: 500
                    ToolTip.text: hamqthButton.Accessible.description
                }
                Item {
                    width: journeyButton.implicitWidth; height: journeyButton.implicitHeight
                    GlassButton {
                        id: journeyButton
                        objectName: "callJourneyButton"
                        text: qsTr("Show map")
                        tone: Theme.primaryColor
                        enabled: root.canShowJourney
                        Accessible.description: enabled ? qsTr("Preview the flight from your station to this callsign")
                                               : qsTr("The station and destination positions are needed to show the map")
                        onClicked: root.showJourney()
                    }
                    HoverHandler { id: journeyHover }
                    ToolTip.visible: journeyHover.hovered
                    ToolTip.delay: 500
                    ToolTip.text: journeyButton.Accessible.description
                }
            }

            RowLayout {
                visible: root.hasCall
                Layout.fillWidth: true
                spacing: 6
                StatTile {
                    Layout.fillWidth: true
                    label: qsTr("Distance")
                    // Senza locatore la distanza e' dal centro dell'entita': si dice.
                    value: root.info.distanceKm !== undefined
                           ? (root.info.positionApprox ? "≈ " : "")
                             + root.info.distanceKm.toLocaleString(Qt.locale("en_US"), "f", 0) + " km" : "—"
                }
                StatTile {
                    Layout.fillWidth: true
                    label: qsTr("Azimuth")
                    value: root.info.azimuth !== undefined ? root.info.azimuth + "°" : "—"
                }
                StatTile {
                    Layout.fillWidth: true
                    label: qsTr("Local ≈")
                    value: root.localTime
                }
            }

            CallListMatches {
                Layout.fillWidth: true
                controller: decolog.callLists
                callsign: root.info.call || ""
            }

            // ── Worked before ───────────────────────────────────────────────
            ColumnLayout {
                visible: root.hasCall
                Layout.fillWidth: true
                spacing: 0
                RowLayout {
                    Layout.fillWidth: true
                    Layout.bottomMargin: 4
                    spacing: 8
                    SectionTitle { text: qsTr("Worked before") }
                    Pill {
                        text: String(root.info.count || 0)
                        tone: root.worked ? Theme.accentColor : Theme.textSecondary
                        pillHeight: 18
                        fontPixelSize: 10
                    }
                    Item { Layout.fillWidth: true }
                    Text {
                        readonly property bool entityNewOnFt2: (root.info.entityWorked || 0) > 0
                                                               && (root.info.entityModes || []).indexOf("FT2") < 0
                        visible: entityNewOnFt2 || (root.worked && !root.info.workedFt2)
                        text: entityNewOnFt2 ? qsTr("new DXCC on FT2") : qsTr("new on FT2")
                        color: Theme.warningColor
                        font.family: Theme.monoFamily
                        font.pixelSize: 11
                        font.bold: true
                    }
                    Text {
                        readonly property bool newBand: root.worked && decolog.dialBand.length > 0
                                                        && (root.info.bands || []).indexOf(decolog.dialBand) < 0
                        visible: newBand && root.info.workedFt2
                        text: qsTr("new on %1").arg(decolog.dialBand)
                        color: Theme.warningColor
                        font.family: Theme.monoFamily
                        font.pixelSize: 11
                        font.bold: true
                    }
                }
                Repeater {
                    model: root.info.recent || []
                    RowLayout {
                        required property var modelData
                        required property int index
                        Layout.fillWidth: true
                        Layout.preferredHeight: 22
                        spacing: 8
                        Text { text: modelData.date; color: Theme.textSecondary; font.family: Theme.monoFamily; font.pixelSize: 11; Layout.preferredWidth: 78 }
                        Text { text: modelData.band; color: Theme.textSecondary; font.family: Theme.monoFamily; font.pixelSize: 11; Layout.preferredWidth: 40 }
                        Text { text: modelData.mode; color: Theme.textSecondary; font.family: Theme.monoFamily; font.pixelSize: 11; Layout.preferredWidth: 44 }
                        Text {
                            Layout.fillWidth: true
                            text: modelData.lotw ? qsTr("LoTW ✓") : "—"
                            color: modelData.lotw ? Theme.accentColor : Theme.textSecondary
                            font.family: Theme.monoFamily
                            font.pixelSize: 11
                        }
                    }
                }
                Text {
                    visible: !root.worked
                    text: qsTr("Not in the log yet.")
                    color: Theme.textSecondary
                    font.pixelSize: 11
                }
            }

            // ── Griglia banda x modo ────────────────────────────────────────
            // Prima la stazione, poi la sua entita': la seconda e' quella che
            // conta per il DXCC, ma chi chiama vuole vedere subito la prima.
            ColumnLayout {
                visible: root.worked
                Layout.fillWidth: true
                spacing: 4
                SectionTitle { text: qsTr("Bands · modes") }
                BandModeGrid {
                    Layout.fillWidth: true
                    grid: root.info.slots || ({})
                    onSlotClicked: (band, group) => root.showSlot(band, group, false)
                }
            }

            ColumnLayout {
                visible: (root.info.entityWorked || 0) > 0
                Layout.fillWidth: true
                spacing: 4
                SectionTitle {
                    text: root.info.entity !== undefined
                          ? qsTr("%1 · bands · modes").arg(root.info.entity)
                          : qsTr("Entity · bands · modes")
                }
                BandModeGrid {
                    Layout.fillWidth: true
                    grid: root.info.entitySlots || ({})
                    onSlotClicked: (band, group) => root.showSlot(band, group, true)
                }
            }

            // ── QSL dell'ultimo QSO ─────────────────────────────────────────
            ColumnLayout {
                visible: root.worked
                Layout.fillWidth: true
                spacing: 4
                SectionTitle { text: qsTr("QSL status · last QSO") }
                GridLayout {
                    Layout.fillWidth: true
                    columns: 5
                    columnSpacing: 4
                    uniformCellWidths: true
                    Repeater {
                        model: root.info.qsl || []
                        Rectangle {
                            required property var modelData
                            readonly property color tone: modelData.rcvd === "Y" ? Theme.accentColor
                                                        : modelData.sent !== "N" ? Theme.warningColor
                                                        : Theme.textSecondary
                            Layout.fillWidth: true
                            implicitHeight: 38
                            radius: 4
                            color: "transparent"
                            border.width: 1
                            border.color: modelData.rcvd === "Y" || modelData.sent !== "N" ? tone : Theme.borderSoft
                            Column {
                                anchors.centerIn: parent
                                Text {
                                    anchors.horizontalCenter: parent.horizontalCenter
                                    text: modelData.label
                                    color: parent.parent.tone
                                    font.family: Theme.monoFamily
                                    font.pixelSize: 10
                                }
                                Text {
                                    anchors.horizontalCenter: parent.horizontalCenter
                                    // ✓ inviato, ✓ confermato; ↑ in coda; · niente.
                                    text: (modelData.sent === "Y" ? "✓" : modelData.sent === "N" ? "·" : "↑")
                                          + (modelData.rcvd === "Y" ? "✓" : " ·")
                                    color: parent.parent.tone
                                    font.family: Theme.monoFamily
                                    font.pixelSize: 10
                                }
                            }
                        }
                    }
                }
                GlassButton {
                    Layout.alignment: Qt.AlignRight
                    text: qsTr("Open last QSO")
                    buttonHeight: 24
                    fontPixelSize: 11
                    onClicked: root.openQso(root.info.lastId)
                }
            }
        }
    }
}
