// DecoDXLog — i QSO doppi, e come unirli.
//
// Un QSO arriva due volte quando lo scrivono due programmi (Decodium e un
// import dal suo ADIF), o quando lo stesso log si importa con l'ora un po'
// diversa. Qui si cercano: stesso nominativo, banda, genere di modo (CW,
// fonia, digitali) e profilo di stazione, entro i minuti scelti. Di ogni
// gruppo se ne tiene uno — quello proposto e' il piu' confermato, poi il piu'
// completo, e un clic ne sceglie un altro — che prende dagli altri quello che
// gli manca; gli altri si cancellano e restano nello storico.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Decodium.UI

Popup {
    id: root

    signal openQso(var id)

    readonly property var result: decolog.duplicates
    readonly property var groups: result.groups || []
    // Per gruppo (l'id del primo QSO): quello da tenere e se si salta.
    property var keepFor: ({})
    property var skipped: ({})

    function groupKey(g) { return g.rows[0].id }
    function keepOf(g) {
        const k = root.keepFor[root.groupKey(g)]
        return k !== undefined ? k : g.keep
    }
    function ticked() {
        return root.groups.filter(g => root.skipped[root.groupKey(g)] !== true)
    }
    function mergeTicked() {
        const list = root.ticked().map(g => ({ keep: root.keepOf(g), ids: g.rows.map(r => r.id) }))
        if (list.length > 0)
            decolog.mergeDuplicatesAsync(list)
    }

    // Dzēst visus dublikātus: pārbauda, parāda, cik to ir, un pēc apstiprinājuma
    // apvieno visas grupas, meklējot no jauna, līdz neviena vairs nepaliek.
    property bool deletingAll: false
    property string deletePhase: ""
    property int deleteMinutes: 2
    property int deleteRound: 0
    property int deletedGroups: 0
    property int lastGroupCount: -1
    property bool deleteDone: false

    function openAndSearch() {
        root.deleteDone = false
        root.open()
        decolog.findDuplicates(windowBox.model[windowBox.currentIndex])
    }
    function startDeleteAll() {
        if (root.deletingAll || root.groups.length === 0) return
        root.deleteMinutes = root.result.windowMinutes || windowBox.model[windowBox.currentIndex]
        root.deletedGroups = 0
        root.deleteRound = 0
        root.lastGroupCount = -1
        root.deleteDone = false
        root.deletePhase = "search"
        root.deletingAll = true
        root.deleteStep()
    }
    function deleteStep() {
        if (!root.deletingAll) return
        const r = decolog.duplicates
        if (r.busy || r.merging || decolog.bulkProgress >= 0) return
        if (r.error) { root.deletingAll = false; return }
        if (root.deletePhase === "merge") {
            root.deletePhase = "search"
            decolog.findDuplicates(root.deleteMinutes)
            return
        }
        if (root.deletePhase !== "search" || r.searched !== true) return
        const all = r.groups || []
        if (all.length === 0) { root.deletingAll = false; root.deleteDone = true; return }
        // Ja pēc apvienošanas grupu nav kļuvis mazāk, apstājas, lai neiet pa apli.
        if (root.lastGroupCount >= 0 && !r.limited && all.length >= root.lastGroupCount) { root.deletingAll = false; return }
        root.lastGroupCount = all.length
        const list = all.map(g => ({ keep: root.keepOf(g), ids: g.rows.map(x => x.id) }))
        root.deletePhase = "merge"
        root.deleteRound += 1
        root.deletedGroups += list.length
        if (!decolog.mergeDuplicatesAsync(list)) { root.deletedGroups -= list.length; root.deletingAll = false }
    }

    Connections {
        target: decolog
        function onDuplicatesChanged() { if (root.deletingAll) Qt.callLater(root.deleteStep) }
        function onBulkChanged() { if (root.deletingAll) Qt.callLater(root.deleteStep) }
    }

    popupType: Popup.Window
    parent: Overlay.overlay
    anchors.centerIn: parent
    implicitWidth: 820
    implicitHeight: 620
    width: 820
    height: 620
    modal: true
    padding: 14
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    background: Rectangle { color: Theme.panelColor; border.color: Theme.glassBorder; radius: 6 }
    onOpened: {
        root.keepFor = ({})
        root.skipped = ({})
    }

    contentItem: ColumnLayout {
        spacing: 10

        Text {
            text: qsTr("DUPLICATE QSO")
            color: Theme.secondaryColor
            font.family: Theme.monoFamily
            font.pixelSize: 11
            font.bold: true
        }
        Text {
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            color: Theme.textSecondary
            font.pixelSize: 11
            text: qsTr("Same call, band, kind of mode (CW, phone, digital) and station profile, within the minutes "
                       + "chosen. Of each group one QSO is kept — a click on a row chooses which — and it takes from "
                       + "the others what it is missing: fields, confirmations, tags. The others are deleted; they "
                       + "stay in the history and can be recovered.")
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Text { text: qsTr("Within"); color: Theme.textSecondary; font.pixelSize: 12 }
            StyledComboBox {
                id: windowBox
                Layout.preferredWidth: 90
                model: [1, 2, 5, 10, 30, 60]
                // L'ultima ricerca, o i due minuti dei doppioni digitali.
                currentIndex: Math.max(0, model.indexOf(root.result.windowMinutes || 2))
            }
            Text { text: qsTr("minutes"); color: Theme.textSecondary; font.pixelSize: 12 }
            GlassButton {
                text: root.result.busy ? qsTr("Searching…") : qsTr("Search")
                enabled: !root.deletingAll && !root.result.busy && decolog.bulkProgress < 0
                onClicked: {
                    root.deleteDone = false
                    root.keepFor = ({})
                    root.skipped = ({})
                    decolog.findDuplicates(windowBox.model[windowBox.currentIndex])
                }
            }
            Item { Layout.fillWidth: true }
            Text {
                visible: root.result.searched === true
                text: root.groups.length === 0
                      ? qsTr("No duplicates within %1 minutes").arg(root.result.windowMinutes)
                      : root.result.limited
                        ? qsTr("The first %1 groups: merge them and search again for the rest").arg(root.groups.length)
                        : qsTr("%1 groups found, %2 ticked").arg(root.groups.length).arg(root.ticked().length)
                color: root.groups.length === 0 ? Theme.accentColor : Theme.textPrimary
                font.pixelSize: 12
            }
        }

        Text { Layout.fillWidth: true; visible: !!root.result.error; wrapMode: Text.Wrap; color: Theme.warningColor
            text: qsTr("Duplicate review: %1").arg(root.result.error || "") }

        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            color: Theme.bgMedium
            border.color: Theme.borderSoft
            radius: 4
            ListView {
                id: list
                anchors.fill: parent
                anchors.margins: 4
                clip: true
                enabled: decolog.bulkProgress < 0
                spacing: 6
                model: root.groups
                ScrollBar.vertical: ScrollBar {}
                delegate: Rectangle {
                    id: group
                    required property var modelData
                    readonly property bool on: root.skipped[root.groupKey(modelData)] !== true
                    width: ListView.view.width - 10
                    height: groupColumn.implicitHeight + 10
                    color: Theme.glassOverlay
                    border.color: on ? Theme.borderColor : Theme.borderSoft
                    radius: 4
                    opacity: on ? 1 : 0.55
                    ColumnLayout {
                        id: groupColumn
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.top: parent.top
                        anchors.margins: 5
                        spacing: 2
                        RowLayout {
                            spacing: 6
                            CheckBox {
                                padding: 0
                                checked: group.on
                                onToggled: {
                                    const next = Object.assign({}, root.skipped)
                                    if (checked)
                                        delete next[root.groupKey(group.modelData)]
                                    else
                                        next[root.groupKey(group.modelData)] = true
                                    root.skipped = next
                                }
                            }
                            Text {
                                text: group.modelData.rows[0].call
                                color: Theme.primaryColor
                                font.family: Theme.monoFamily
                                font.pixelSize: 13
                                font.bold: true
                            }
                            Text {
                                text: qsTr("%1 QSO").arg(group.modelData.rows.length)
                                color: Theme.textSecondary
                                font.pixelSize: 11
                            }
                        }
                        Repeater {
                            model: group.modelData.rows
                            delegate: Rectangle {
                                id: row
                                required property var modelData
                                readonly property bool keep: root.keepOf(group.modelData) === modelData.id
                                Layout.fillWidth: true
                                implicitHeight: 24
                                radius: 3
                                color: rowArea.containsMouse ? Theme.glassOverlay : "transparent"
                                MouseArea {
                                    id: rowArea
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: {
                                        const next = Object.assign({}, root.keepFor)
                                        next[root.groupKey(group.modelData)] = row.modelData.id
                                        root.keepFor = next
                                    }
                                    onDoubleClicked: root.openQso(row.modelData.id)
                                }
                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: 26
                                    anchors.rightMargin: 6
                                    spacing: 10
                                    Pill {
                                        Layout.preferredWidth: 70
                                        text: row.keep ? qsTr("KEEP") : qsTr("merge")
                                        tone: row.keep ? Theme.accentColor : Theme.textSecondary
                                        pillHeight: 18
                                        fontPixelSize: 9
                                    }
                                    Text {
                                        Layout.preferredWidth: 140
                                        text: row.modelData.when
                                        color: Theme.textPrimary
                                        font.family: Theme.monoFamily
                                        font.pixelSize: 11
                                    }
                                    Text {
                                        Layout.preferredWidth: 50
                                        text: row.modelData.band
                                        color: Theme.textPrimary
                                        font.family: Theme.monoFamily
                                        font.pixelSize: 11
                                    }
                                    Text {
                                        Layout.preferredWidth: 60
                                        text: row.modelData.mode
                                        color: Theme.textPrimary
                                        font.family: Theme.monoFamily
                                        font.pixelSize: 11
                                    }
                                    Text {
                                        Layout.preferredWidth: 110
                                        elide: Text.ElideRight
                                        text: row.modelData.source
                                        color: Theme.textSecondary
                                        font.pixelSize: 11
                                    }
                                    Text {
                                        Layout.fillWidth: true
                                        elide: Text.ElideRight
                                        text: row.modelData.confirmed.length
                                              ? qsTr("confirmed: %1").arg(row.modelData.confirmed) : ""
                                        color: Theme.accentColor
                                        font.pixelSize: 11
                                    }
                                    Text {
                                        text: qsTr("%1 fields").arg(row.modelData.fields)
                                        color: Theme.textSecondary
                                        font.pixelSize: 10
                                    }
                                }
                            }
                        }
                    }
                }
            }
            Text {
                anchors.centerIn: parent
                visible: root.groups.length === 0
                text: root.result.busy ? qsTr("Reading the whole log…")
                                       : root.result.searched ? qsTr("Nothing to merge.")
                                                              : qsTr("Choose the minutes and press Search.")
                color: Theme.textSecondary
                font.pixelSize: 12
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Text {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                text: root.deletingAll ? qsTr("Deleting all duplicates… round %1").arg(root.deleteRound)
                      : root.deleteDone ? qsTr("Done: %1 duplicate groups deleted").arg(root.deletedGroups)
                      : root.result.merging ? qsTr("Merging… %1%").arg(Math.round(decolog.bulkProgress * 100))
                                            : qsTr("A double click opens the QSO.")
                color: Theme.textSecondary
                font.pixelSize: 11
            }
            GlassButton { text: qsTr("Close"); onClicked: root.close() }
            GlassButton {
                text: qsTr("Delete all (%1 groups)").arg(root.groups.length)
                tone: Theme.warningColor
                enabled: !root.deletingAll && !root.result.busy && decolog.bulkProgress < 0
                         && root.result.searched === true && root.groups.length > 0
                onClicked: root.startDeleteAll()
            }
            GlassButton {
                text: qsTr("Merge %1 groups").arg(root.ticked().length)
                tone: Theme.accentColor
                filled: true
                enabled: !root.deletingAll && !root.result.busy && decolog.bulkProgress < 0 && root.ticked().length > 0
                onClicked: root.mergeTicked()
            }
        }
    }
}
