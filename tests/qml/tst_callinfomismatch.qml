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
        property var cluster: null
        property var callLists: ({sources:[], revision:0, lookup:function(call) { return [] }})
        function subdivisionName(state, dxcc) { return state }
        function showDate(value) { return value }
        signal bandModeQsosReady(string token, var rows, bool ok)
    }
    Component { id: panelComponent; CallInfoPanel { width: 660; height: 660 } }
    function findTextContaining(item, text) {
        if (!item || !item.visible) return null
        if (typeof item.text === "string" && item.text.indexOf(text) >= 0) return item
        for (const child of item.children) {
            const match = findTextContaining(child, text)
            if (match) return match
        }
        return null
    }
    function test_entityCodeIsNotShownInLocation() {
        backend.callInfo = {call: "J51A", country: "Guinea-Bissau", entityDxcc: 109,
                            gridsquare: "IK21FQ", cqz: 35, ituz: 46, count: 1}
        const panel = createTemporaryObject(panelComponent, testCase)
        const location = findTextContaining(panel, "Guinea-Bissau")
        verify(location)
        compare(location.text, "IK21FQ · Guinea-Bissau · CQ 35 · ITU 46")
        compare(backend.callInfo.entityDxcc, 109)
    }
    function test_loggedAndGeographicZonesStayDistinct() {
        const panel = createTemporaryObject(panelComponent, testCase)
        const zones = findChild(panel, "callInfoUsZones")
        verify(zones)
        backend.callInfo = {call: "W0LS", state: "MN", cqz: 5, cqzSource: "QSO", cqzAlternative: 4,
                            cqzAlternativeSource: "MN", ituz: 7, ituzSource: "QSO"}
        compare(zones.text, "CQ 4 (MN) / 5 (QSO) · ITU 7 (QSO)")
        backend.callInfo = {call: "W6TEST", cqz: 3, cqzSource: "CA", ituz: 6, ituzSource: "CA"}
        compare(zones.text, "CQ 3 (CA) · ITU 6 (CA)")
        backend.callInfo = {call: "K0TEST", cqz: 4, cqzSource: "MN"}
        compare(zones.text, "CQ 4 (MN)")
        backend.callInfo = {call: "VP0SG"}
        compare(zones.visible, false)
    }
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
