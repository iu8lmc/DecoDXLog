// decodium-ui — campo di testo. `mono` per nominativi, frequenze, RST e orari.
import QtQuick
import QtQuick.Controls
import Decodium.UI

TextField {
    id: root

    Accessible.name: parent instanceof LabeledField ? parent.label : placeholderText
    property bool mono: true
    property bool uppercase: false
    // Chi usa il campo puo' segnalare un valore formalmente errato senza
    // dover ridisegnare il controllo (date, orari, riferimenti ADIF...).
    property bool invalid: false
    property int fieldHeight: 30
    property color accentBorder: Theme.primaryColor

    implicitHeight: fieldHeight + (Theme.increasedSpacing ? 6 : 0)
    // Larghezza naturale piccola: nei layout decide lo spazio disponibile, non il
    // testo segnaposto, cosi' le colonne di una scheda restano uguali.
    implicitWidth: 60
    font.pixelSize: Theme.fontSize
    font.family: mono ? Theme.monoFamily : Theme.uiFamily
    font.capitalization: uppercase ? Font.AllUppercase : Font.MixedCase
    color: enabled ? Theme.textPrimary : Theme.textSecondary
    placeholderTextColor: Theme.textSecondary
    selectionColor: Theme.primaryColor
    selectedTextColor: Theme.bgDeep
    leftPadding: 8
    rightPadding: 8
    verticalAlignment: TextInput.AlignVCenter
    selectByMouse: true

    background: Rectangle {
        radius: 4
        color: Theme.bgMedium
        border.width: 1
        border.color: root.invalid ? Theme.errorColor
                      : root.activeFocus ? root.accentBorder : Theme.glassBorder
    }

    FocusOutline {}
}
