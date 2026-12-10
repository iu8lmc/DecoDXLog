import QtQuick
import QtQuick.Controls
import QtTest
import "../../qml/DecoDXLog"

TestCase {
    id: testCase
    name: "CallInfoQrz"
    visible: true
    when: windowShown
    width: 640; height: 800
    property var decolog: fakeDecolog
    property var opened: []

    QtObject {
        id: fakeDecolog
        property var callInfo: ({call: ""})
        property bool callbookBusy: false
        property int eqslMemberRevision: 1
        function isEqslMember(call) { return call === "9H1SR" }
        property string dialBand: ""
        property string qrzProfileState: "unknown"
        property string qrzProfileCall: ""
        property string hamqthProfileState: "unknown"
        property string hamqthProfileCall: ""
        property var slotRequest: ({})
        property QtObject cluster: QtObject {
            property int lotwUsers: 1
            function lotwUserActive(call) { return call === "K1ARRL" || call === "9H1SR" }
        }
        property var myPosition: ({lat: 35.9, lon: 14.5})
        property string deCall: "K1HOME"
        property QtObject stationProfiles: QtObject {
            property var activeProfile: ({stationCallsign: "9H1TEST"})
            function byId(id) { return {} }
        }
        property QtObject callLists: QtObject {
            property int revision: 0
            property var sources: []
            property bool busy: false
            function lookup(call) { return [] }
        }
        function subdivisionName(state, dxcc) { return state }
        function requestBandModeQsos(token, call, dxcc, band, group) {
            slotRequest = {call: call, dxcc: dxcc, band: band, group: group}
        }
        signal bandModeQsosReady(string token, var rows, bool ok)
    }
    Component {
        id: panelComponent
        CallInfoPanel {
            width: 600; height: 740
            function openQrzUrl(url) { testCase.opened.push(url) }
            function openHamqthUrl(url) { testCase.opened.push(url) }
        }
    }
    SignalSpy { id: clicks; signalName: "clicked" }

    Component { id: logbookComponent; UnconfirmedLogbookFixture {} }

    function visibleText(item, text) {
        if (!item || !item.visible) return false
        if (item.text === text) return true
        for (const child of item.children)
            if (visibleText(child, text)) return true
        return false
    }

    function test_workedStationAndEntityAreClearlyIdentified() {
        const card = createTemporaryObject(panelComponent, testCase)
        const cells = [
            {band: "40m", count: 0},
            {band: "20m", count: 2, confirmed: true, marks: "L"},
            {band: "13cm", count: 0}
        ]
        const grid = {bands: ["40m", "20m", "13cm"], rows: [{group: "DATA", label: "Digital", cells: cells}]}
        fakeDecolog.callInfo = {
            call: "J51A", count: 3, entity: "Guinea-Bissau", entityDxcc: 109, entityWorked: 7,
            slots: grid, entitySlots: grid,
            recent: [{date: "2026-03-15", band: "20m", mode: "FT8", lotw: true}]
        }
        verify(visibleText(card, "worked 3×"))
        verify(visibleText(card, "J51A · bands · modes"))
        verify(visibleText(card, "Guinea-Bissau · bands · modes"))
        verify(!visibleText(card, "Worked before"))
        verify(!visibleText(card, "2026-03-15"))
        verify(visibleText(card, "40"))
        verify(visibleText(card, "20"))
        verify(visibleText(card, "13c"))
        verify(!visibleText(card, "2"))
        verify(!visibleText(card, "70c"))
        fakeDecolog.slotRequest = {}
        card.showSlot("20m", "DATA", false)
        compare(fakeDecolog.slotRequest.call, "J51A")
        compare(fakeDecolog.slotRequest.band, "20m")
        compare(fakeDecolog.slotRequest.group, "DATA")
        card.showSlot("20m", "DATA", true)
        compare(fakeDecolog.slotRequest.call, "")
        compare(fakeDecolog.slotRequest.dxcc, 109)
        const gridWithTwoMetres = {
            bands: ["40m", "20m", "2m"],
            rows: [{group: "DATA", label: "Digital", cells: [cells[0], cells[1], {band: "2m", count: 1}]}]
        }
        const updated = Object.assign({}, fakeDecolog.callInfo, {slots: gridWithTwoMetres, entitySlots: gridWithTwoMetres})
        fakeDecolog.callInfo = updated
        tryVerify(function() { return visibleText(card, "2") })
        fakeDecolog.callInfo = Object.assign({}, updated, {slots: grid, entitySlots: grid})
        tryVerify(function() { return !visibleText(card, "2") })
        fakeDecolog.callInfo = {call: ""}
    }

    function test_newAndConfirmationColorsTogether() {
        const log = createTemporaryObject(logbookComponent, testCase)
        verify(log)
        log.controller.logColors = {"colorNewDxcc": {fg: "#ff00ff", bg: ""},
                                    "colorLotwConfirmed": {fg: "#00ff00", bg: "#004400"}}
        log.records.setProperty(0, "rowCategory", "colorNewDxcc")
        log.records.setProperty(0, "qslState", 4)
        tryVerify(function() { return !!log.tableCell(0) })
        const cell = log.tableCell(0)
        tryCompare(cell, "mixedCategories", true)
        compare(cell.paintFg, "#ff00ff")
        compare(cell.confirmationFg, "#00ff00")
        compare(cell.confirmationBg, "#004400")
        log.records.setProperty(0, "qslState", 0)
        tryCompare(cell, "mixedCategories", false)
    }

    function test_clickOnUnconfirmedLogRowChangesMembership() {
        const card = createTemporaryObject(panelComponent, testCase, {y: 370})
        const log = createTemporaryObject(logbookComponent, testCase)
        verify(card && log)
        // The controller's lookup result has only local log data and no callbook record.
        log.controller.lookupCallChanged.connect(function() {
            fakeDecolog.callInfo = {call: log.controller.lookupCall, count: 1}
        })
        tryVerify(function() { return !!log.tableCell(0) })
        const first = log.tableCell(0)
        const second = first.TableView.view.itemAtCell(Qt.point(0, 1))
        verify(second)
        compare(first.qslState, 0)
        compare(second.qslState, 0)
        mouseClick(first)
        compare(log.controller.lookupCall, "9H1SR")
        verify(visibleText(card, "eQSL · member"), "Missing eQSL membership after selecting an unconfirmed QSO")
        verify(visibleText(card, "LoTW · ARRL"), "Missing LoTW activity after selecting an unconfirmed QSO")
        mouseClick(second)
        compare(log.controller.lookupCall, "K1UNKNOWN")
        verify(!visibleText(card, "eQSL · member"))
        verify(!visibleText(card, "LoTW · ARRL"))
        verify(visibleText(card, "eQSL") && visibleText(card, "LoTW"))
        fakeDecolog.callInfo = {call: ""}
    }

    function test_serviceHintsFollowCurrentCall() {
        const panel=createTemporaryObject(panelComponent,testCase)
        const hints=findChild(panel,"callInfoServiceHints")
        verify(hints)
        fakeDecolog.callInfo={call:"K1BOOK",callbook:{lotw:true,eqsl:true}}
        fakeDecolog.qrzProfileState="available"; fakeDecolog.qrzProfileCall="K1BOOK"
        verify(hints.bookLotw); verify(hints.bookEqsl); verify(hints.qrzAvailable)
        fakeDecolog.callInfo={call:"K1ARRL"}
        verify(hints.listedLotw); verify(!hints.bookEqsl); verify(!hints.qrzAvailable)
        fakeDecolog.callInfo={call:"9H1SR",callbook:{source:"QRZ.com",eqsl:false}}
        compare(hints.eqslText, "eQSL · member")
        fakeDecolog.callInfo={call:"K1UNKNOWN"}
        compare(hints.eqslText, "eQSL")
        verify(!hints.listedLotw); verify(!hints.bookLotw); verify(!hints.bookEqsl)
        fakeDecolog.callInfo={call:""}; fakeDecolog.qrzProfileState="unknown"; fakeDecolog.qrzProfileCall=""
    }

    function test_journeyFromUnworkedCall() {
        const panel = createTemporaryObject(panelComponent, testCase)
        verify(panel)
        const button = findChild(panel, "callJourneyButton")
        const launcher = findChild(panel, "callJourneyLauncher")
        verify(button && launcher, "Expected a map button and a lazy flight window in the callsign card")
        fakeDecolog.callInfo = {call: "K1DX", count: 0}
        compare(button.enabled, false)
        compare(launcher.active, false)
        fakeDecolog.callInfo = {call: "K1DX", count: 0, position: {lat: 0, lon: -42}, positionApprox: true}
        compare(button.enabled, true)
        fakeDecolog.myPosition = {}
        compare(button.enabled, false)
        fakeDecolog.myPosition = {lat: 35.9, lon: 0}
        compare(button.enabled, true)
        mouseClick(button, button.width / 2, button.height / 2)
        tryVerify(function() { return launcher.item && launcher.item.visible }, 8000)
        const flight = launcher.item
        compare(flight.fields.STATION_CALLSIGN, "9H1TEST")
        compare(flight.fields.CALL, "K1DX")
        compare(flight.fields.QSO_DATE, undefined)
        compare(flight.origin.longitude, 0)
        compare(flight.destination.latitude, 0)
        compare(flight.destination.longitude, -42)
        compare(flight.approximateDestination, true)
        tryVerify(function() { return flight.progress > 0 }, 8000)
        fakeDecolog.callInfo = {call: "K2DX", count: 0, position: {lat: 1, lon: -40}}
        compare(flight.fields.CALL, "K1DX") // An open flight keeps its endpoints.
        flight.close()
        tryCompare(launcher, "active", false)
        fakeDecolog.myPosition = {lat: 35.9, lon: 14.5}
    }

    function test_profileButtonFollowsVerifiedCall() {
        const panel = createTemporaryObject(panelComponent, testCase)
        verify(panel !== null)
        const button = findChild(panel, "qrzProfileButton")
        const area = findChild(panel, "qrzProfileArea")
        verify(button !== null)
        verify(area !== null)
        clicks.target = button
        opened = []
        fakeDecolog.callInfo = {call: "K1ABC", count: 1}
        fakeDecolog.qrzProfileCall = "K1ABC"
        fakeDecolog.qrzProfileState = "checking"
        compare(button.enabled, false)
        compare(button.Accessible.description, "Checking the QRZ.com profile…")
        fakeDecolog.qrzProfileState = "unknown"
        compare(button.enabled, false)
        verify(button.Accessible.description.indexOf("not verified") >= 0)
        wait(100)
        mouseMove(area, button.width / 2, button.height / 2)
        tryCompare(area.ToolTip, "visible", true)
        mouseClick(button, button.width / 2, button.height / 2)
        compare(clicks.count, 0)
        compare(opened.length, 0)
        fakeDecolog.qrzProfileState = "available"
        compare(button.enabled, true)
        compare(button.profileUrl, "https://www.qrz.com/db/K1ABC")
        mouseClick(button, button.width / 2, button.height / 2)
        compare(clicks.count, 1)
        compare(opened.length, 1)
        compare(opened[0], "https://www.qrz.com/db/K1ABC")
        // A late response for the previous callsign cannot enable the new one.
        fakeDecolog.callInfo = {call: "EA8/K1ABC", count: 0}
        compare(button.enabled, false)
        fakeDecolog.qrzProfileCall = "EA8/K1ABC"
        compare(button.enabled, true)
        compare(button.profileUrl, "https://www.qrz.com/db/EA8%2FK1ABC")
        mouseClick(button, button.width / 2, button.height / 2)
        compare(opened.length, 2)
        compare(opened[1], "https://www.qrz.com/db/EA8%2FK1ABC")
        fakeDecolog.callInfo = {call: ""}
        compare(button.enabled, false)
    }

    function test_hamqthIndependentAndNarrowLayout() {
        const panel = createTemporaryObject(panelComponent, testCase)
        verify(panel !== null)
        const qrz = findChild(panel, "qrzProfileButton")
        const ham = findChild(panel, "hamqthProfileButton")
        const area = findChild(panel, "hamqthProfileArea")
        const qrzArea = findChild(panel, "qrzProfileArea")
        verify(qrz !== null && ham !== null && area !== null && qrzArea !== null)
        opened = []
        fakeDecolog.callInfo = {call: "OK2CQR", count: 1}
        fakeDecolog.qrzProfileCall = "OK2CQR"
        fakeDecolog.qrzProfileState = "unknown"
        fakeDecolog.hamqthProfileCall = "OK2CQR"
        fakeDecolog.hamqthProfileState = "checking"
        compare(ham.enabled, false)
        compare(ham.Accessible.description, "Checking the HamQTH profile…")
        fakeDecolog.hamqthProfileState = "unknown"
        compare(ham.enabled, false)
        verify(ham.Accessible.description.indexOf("not verified") >= 0)
        wait(100)
        mouseMove(area, ham.width / 2, ham.height / 2)
        tryCompare(area.ToolTip, "visible", true)
        mouseClick(ham, ham.width / 2, ham.height / 2)
        compare(opened.length, 0)
        fakeDecolog.hamqthProfileState = "available"
        compare(ham.enabled, true)
        compare(qrz.enabled, false)
        mouseClick(ham, ham.width / 2, ham.height / 2)
        compare(opened.length, 1)
        compare(opened[0], "https://www.hamqth.com/OK2CQR")
        fakeDecolog.callInfo = {call: "DL/OK2CQR", count: 0}
        compare(ham.enabled, false)
        fakeDecolog.hamqthProfileCall = "DL/OK2CQR"
        compare(ham.enabled, true)
        compare(ham.profileUrl, "https://www.hamqth.com/DL%2FOK2CQR")
        panel.width = 220
        tryVerify(function() { return area.y > qrzArea.y })
    }
}
