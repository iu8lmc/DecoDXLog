import QtQuick
import Decodium.UI

Rectangle {
    z: 10
    anchors.fill: parent
    visible: parent ? parent.activeFocus : false
    color: "transparent"
    border.width: 2
    border.color: Theme.highContrast ? Theme.accentColor : Theme.primaryColor
    radius: 4
}
