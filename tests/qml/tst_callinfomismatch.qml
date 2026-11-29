import QtQuick
import QtTest
import "../../qml/DecoDXLog"

TestCase {
    id: testCase
    name: "CallInfoMismatch"
    when: windowShown
    width: 700; height: 700; visible: true
    property var decolog: backend
    QtObject {
        id: backend
        property var callInfo: ({call:"VP0SG", entity:"South Sandwich Islands", entityDxcc:240,
                                  country:"South Georgia Islands", count:0})
        property var myPosition: ({})
        property string qrzProfileState: "unverified"
        property string qrzProfileCall: ""
        property string hamqthProfileState: "unverified"
        property string hamqthProfileCall: ""
        property var stationProfiles: ({activeProfile:{}})
        property string deCall: ""
        property string dialBand: ""
        property var callLists: ({sources:[], revision:0, lookup:function(call) { return [] }})
        function subdivisionName(state, dxcc) { return state }
        function showDate(value) { return value }
        signal bandModeQsosReady(string token, var rows, bool ok)
    }
    Component { id: panelComponent; CallInfoPanel { width: 660; height: 660 } }
    function test_conflictIsVisibleOnlyWhenProvided() {
        const panel=createTemporaryObject(panelComponent,testCase)
        verify(panel)
        const warning=findChild(panel,"callInfoEntityMismatch")
        verify(warning); compare(warning.visible,false)
        backend.callInfo={call:"VP0SG",entity:"South Sandwich Islands",entityDxcc:240,
                          country:"South Georgia Islands",callbookEntity:"South Georgia Islands",
                          callbookDxcc:235,entityMismatch:true,count:0}
        tryCompare(warning,"visible",true)
        verify(warning.text.indexOf("240")>=0 && warning.text.indexOf("235")>=0)
    }
}
