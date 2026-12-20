// DecoDXLog — la finestra riaperta dove uno schermo c'e' davvero.
//
// Misura e posizione di ogni finestra restano da una sessione all'altra, ed e'
// giusto: chi lavora con due monitor vuole ritrovare le cose dove le ha messe.
// Ma il secondo monitor a volte non c'e' piu' — staccato, spento, un portatile
// tornato a casa — e la finestra si riapriva a quelle coordinate, cioe' nel
// nulla: si apriva davvero, semplicemente non si vedeva da nessuna parte.
//
// Si mette una riga in ogni finestra:  OnScreen { target: root }
import QtQuick

QtObject {
    id: keeper

    property Window target: null
    // Quanto della finestra deve restare visibile perche' la si possa
    // riprendere col mouse: la barra del titolo e un pezzo di bordo.
    readonly property int margin: 80

    function screensRect() {
        const list = []
        const screens = Qt.application.screens
        for (let i = 0; i < screens.length; ++i) {
            list.push({x: screens[i].virtualX, y: screens[i].virtualY,
                       w: screens[i].width, h: screens[i].height})
        }
        return list
    }

    function isVisibleSomewhere(screenList) {
        if (!keeper.target)
            return true
        const screens = screenList === undefined ? keeper.screensRect() : screenList
        // A visible strip at the bottom of a window is not enough: the user
        // must be able to grab its title bar after moving to another display.
        const titleHeight = Math.min(30, Math.max(1, keeper.target.height))
        const requiredTitleHeight = Math.min(20, titleHeight)
        for (let i = 0; i < screens.length; ++i) {
            const s = screens[i]
            const overlapX = Math.min(keeper.target.x + keeper.target.width, s.x + s.w) - Math.max(keeper.target.x, s.x)
            const overlapY = Math.min(keeper.target.y + titleHeight, s.y + s.h) - Math.max(keeper.target.y, s.y)
            if (overlapX >= Math.min(keeper.margin, keeper.target.width) && overlapY >= requiredTitleHeight)
                return true
        }
        return false
    }

    function bringBack(screenList) {
        const screens = screenList === undefined ? keeper.screensRect() : screenList
        if (!keeper.target || keeper.isVisibleSomewhere(screens))
            return
        if (screens.length === 0)
            return
        const s = screens[0]
        // In mezzo allo schermo principale, e non piu' grande di lui.
        keeper.target.width = Math.min(keeper.target.width, s.w - 40)
        keeper.target.height = Math.min(keeper.target.height, s.h - 60)
        keeper.target.x = s.x + Math.max(0, (s.w - keeper.target.width) / 2)
        keeper.target.y = s.y + Math.max(0, (s.h - keeper.target.height) / 2)
    }

    Component.onCompleted: {
        if (target && target.Screen.desktopAvailableWidth > 0 && target.Screen.desktopAvailableHeight > 0) {
            target.width = Math.min(target.width, target.Screen.desktopAvailableWidth)
            target.height = Math.min(target.height, target.Screen.desktopAvailableHeight)
        }
        keeper.bringBack()
    }
}
