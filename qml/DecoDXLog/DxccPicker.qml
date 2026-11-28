import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Decodium.UI

Popup {
    id: root
    signal entitySelected(var entity)
    property string callsign: ""
    property var entities: []
    property var suggestion: ({})
    property var suggestions: []
    function sourceLabel(source) {
        if (source === "exact") return qsTr("exact callsign exception")
        if (source === "prefix") return qsTr("prefix exception")
        return qsTr("entity default")
    }
    readonly property var filtered: {
        const term = search.text.trim().toUpperCase()
        return entities.filter(e => !term || String(e.name).toUpperCase().indexOf(term) >= 0
                               || String(e.prefix).toUpperCase().indexOf(term) >= 0
                               || String(e.dxcc).indexOf(term) >= 0)
    }
    function openPicker() {
        entities = decolog.dxccChoices(); suggestions = decolog.dxccZoneSuggestions(callsign)
        sourceChoice.currentIndex = 0
        suggestion = suggestions.length === 1 ? suggestions[0] : ({})
        useZones.checked = false; search.text = ""; open(); search.forceActiveFocus()
    }
    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(560, parent ? parent.width - 20 : 560)
    height: Math.min(480, parent ? parent.height - 20 : 480)
    modal: true; focus: true; padding: 12
    closePolicy: Popup.CloseOnEscape
    background: Rectangle { color: Theme.panelColor; border.color: Theme.glassBorder; radius: 6 }
    contentItem: ColumnLayout {
        spacing: 8
        Text { text: qsTr("Force DXCC entity for this QSO"); color: Theme.textPrimary; font.bold: true }
        Text { Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.textSecondary; font.pixelSize: 11
            text: qsTr("Select the entity explicitly. CQ and ITU zones can vary within an entity: verify the state and zones for this station before saving. Leave unknown zones empty.") }
        ColumnLayout {
            Layout.fillWidth: true; spacing: 2
            Repeater { model: root.suggestions
                Text { required property var modelData; Layout.fillWidth: true
                    objectName: "dxccZoneSuggestion"; wrapMode: Text.Wrap; color: Theme.textSecondary; font.pixelSize: 11
                    text: qsTr("%1 %2: %3 (DXCC %4), CQ %5 (%6), ITU %7 (%8)")
                        .arg(modelData.source || "CTY.CSV").arg(modelData.version || "")
                        .arg(modelData.name || "").arg(modelData.dxcc || "—")
                        .arg(modelData.cqZone || "—").arg(root.sourceLabel(modelData.cqSource))
                        .arg(modelData.ituZone || "—").arg(root.sourceLabel(modelData.ituSource)) }
            }
        }
        StyledComboBox { id: sourceChoice; objectName: "dxccSuggestionSource"; Layout.fillWidth: true
            visible: root.suggestions.length > 1
            model: [qsTr("Select a source to use its zones…")].concat(root.suggestions.map(s => s.source + " · " + (s.version || "—")))
            onActivated: { root.suggestion = currentIndex > 0 ? root.suggestions[currentIndex - 1] : ({}); useZones.checked = false }
        }
        CheckBox { id: useZones; objectName: "useDxccSuggestedZones"; visible: !!root.suggestion.dxcc
            text: qsTr("Replace CQ and ITU with suggestions when DXCC matches") }
        StyledTextField { id: search; objectName: "dxccPickerSearch"; Layout.fillWidth: true; placeholderText: qsTr("Search by name, prefix or DXCC number") }
        ListView {
            id: list; objectName: "dxccPickerList"; Layout.fillWidth: true; Layout.fillHeight: true; clip: true
            model: root.filtered
            ScrollBar.vertical: PanelScrollBar {}
            delegate: Rectangle {
                required property var modelData
                width: ListView.view.width; height: 34
                color: hover.hovered ? Theme.glassOverlay : "transparent"
                Text { anchors.fill: parent; anchors.leftMargin: 8; verticalAlignment: Text.AlignVCenter
                    color: Theme.textPrimary; elide: Text.ElideRight
                    text: modelData.name + " · " + modelData.dxcc + " · " + modelData.prefix + " · " + modelData.continent }
                HoverHandler { id: hover; cursorShape: Qt.PointingHandCursor }
                TapHandler { onTapped: {
                    const selected = Object.assign({}, modelData)
                    if (useZones.checked && Number(modelData.dxcc) === Number(root.suggestion.dxcc))
                        selected.zoneSuggestion = root.suggestion
                    root.entitySelected(selected); root.close()
                } }
            }
        }
        GlassButton { Layout.alignment: Qt.AlignRight; text: qsTr("Cancel"); onClicked: root.close() }
    }
}
