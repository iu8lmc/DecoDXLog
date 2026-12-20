import QtQuick
import QtTest
import "../../qml/DecoDXLog"

TestCase {
    name: "OnScreenTransfer"
    when: windowShown
    width: 300; height: 200; visible: true

    Window { id: testedWindow; width: 400; height: 300; visible: false }
    OnScreen { id: keeper; target: testedWindow }
    readonly property var threeScreens: [
        {x: 0, y: 0, w: 1920, h: 1080},
        {x: 1920, y: 0, w: 1920, h: 1080},
        {x: -1280, y: 0, w: 1280, h: 1024}
    ]

    function init() { testedWindow.width=400; testedWindow.height=300; testedWindow.x=100; testedWindow.y=100 }
    function test_visibleOnOtherMonitors() {
        testedWindow.x=2100; testedWindow.y=100
        verify(keeper.isVisibleSomewhere(threeScreens))
        keeper.bringBack(threeScreens); compare(testedWindow.x,2100)
        testedWindow.x=-1100; testedWindow.y=100
        verify(keeper.isVisibleSomewhere(threeScreens))
        keeper.bringBack(threeScreens); compare(testedWindow.x,-1100)
    }
    function test_disconnectedMonitor() {
        testedWindow.x=2100; testedWindow.y=100
        keeper.bringBack([threeScreens[0]])
        verify(keeper.isVisibleSomewhere([threeScreens[0]])); compare(testedWindow.x,760)
    }
    function test_titleOutsideDisplay() {
        testedWindow.x=100; testedWindow.y=-200
        verify(!keeper.isVisibleSomewhere([threeScreens[0]]))
        keeper.bringBack([threeScreens[0]])
        verify(testedWindow.y >= 0)
    }
    function test_noScreensDoesNotMove() {
        testedWindow.x=2100; keeper.bringBack([]); compare(testedWindow.x,2100)
    }
}
