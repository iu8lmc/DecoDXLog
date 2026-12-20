import QtQuick
import QtQuick.Controls

// Keep the panel geometry in logical pixels even on a small scaled desktop.
Flickable {
    id: view
    property int minimumContentWidth: 0
    property int minimumContentHeight: 0
    anchors.fill: parent
    contentWidth: Math.max(width, minimumContentWidth)
    contentHeight: Math.max(height, minimumContentHeight)
    clip: contentWidth > width || contentHeight > height
    interactive: clip
    boundsBehavior: Flickable.StopAtBounds
    ScrollBar.horizontal: ScrollBar { policy: view.contentWidth > view.width ? ScrollBar.AlwaysOn : ScrollBar.AlwaysOff }
    ScrollBar.vertical: ScrollBar { policy: view.contentHeight > view.height ? ScrollBar.AlwaysOn : ScrollBar.AlwaysOff }

    Connections {
        target: view.Window.window
        enabled: view.clip
        function onActiveFocusItemChanged() {
            const item = view.Window.window.activeFocusItem
            let ancestor = item
            while (ancestor && ancestor !== view.contentItem) ancestor = ancestor.parent
            if (!ancestor) return
            const p = item.mapToItem(view.contentItem, 0, 0)
            if (item.width < view.width)
                view.contentX = Math.max(0, Math.min(view.contentWidth - view.width,
                    Math.min(p.x, Math.max(view.contentX, p.x + item.width + 16 - view.width))))
            if (item.height < view.height)
                view.contentY = Math.max(0, Math.min(view.contentHeight - view.height,
                    Math.min(p.y, Math.max(view.contentY, p.y + item.height + 16 - view.height))))
        }
    }
}
