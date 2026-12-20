import QtQuick
import QtTest
import "../../qml/DecoDXLog"

TestCase {
    id: testCase
    name: "NewQsoTuning"
    when: windowShown
    width: 600
    height: 750
    visible: true
    property var decolog: fakeDecolog
    QtObject {
        id: fakeDecolog
        property var incoming: []
        function visibleNotificationPosition(x,y,w,h,fx,fy) { return {x:x,y:y} }
        property var newQsoVisibleFields: []
        property var newQsoCustomFields: []
        property var submitted: null
        property int submissions: 0
        property int tuneCalls: 0
        property bool datComparison: false
        property string clockDate: "2026-11-02"
        property string clockTime: "12:00"
        property bool enterToLogQso: false
        function newQsoFieldOptions() { return [{key: "IOTA", label: "IOTA"}] }
        function dxccChoices() { return [{dxcc: 24, name: "Bouvet", prefix: "3Y/b", continent: "AF"}, {dxcc: 199, name: "Peter 1 Island", prefix: "3Y/p", continent: "AN"}] }
        function dxccZoneSuggestion(call, selected) {
            if (call !== "3Y0A" || (selected && selected !== 24)) return ({})
            return {dxcc: 24, name: "Bouvet", cqZone: 38, ituZone: 67, cqSource: "exact", ituSource: "prefix"}
        }
        function dxccZoneSuggestions(call) {
            const s = dxccZoneSuggestion(call, 0)
            if (!s.dxcc) return []
            s.source = "CTY.CSV"; s.version = "VER20260225"
            return datComparison ? [s, {source: "CTY.DAT", version: "VER20260225", dxcc: 24,
                name: "Bouvet", cqZone: 12, ituZone: 72, cqSource: "exact", ituSource: "exact"}] : [s]
        }
        function logManualQso(fields) { submitted = fields; submissions++; return "" }
        property var bands: ["6m", "20m"]
        property var decoLinkClients: []
        property bool clientConnected: false
        property string shownFrequency: "50.318000"
        property string shownMode: "FT4"
        property string dateHint: ""
        property string lookupCall: ""
        property bool callbookAutofill: false
        property var callInfo: ({call: ""})
        property var eqslMembers: []
        property int eqslMemberRevision: 0
        function isEqslMember(call) { return eqslMembers.includes(call) }
        property string qrzProfileState: "unverified"
        property string qrzProfileCall: ""
        property string hamqthProfileState: "unverified"
        property string hamqthProfileCall: ""
        property QtObject rig: QtObject { property bool connected: false }
        property QtObject stationProfiles: QtObject { property var activeProfile: ({defaultTxPwr: 0}) }
        property QtObject net: QtObject { property var queuedCalls: [] }
        property QtObject activation: QtObject { property bool active: false; property var session: ({}); property var state: ({serialEnabled: false}); property string nextSerial: "" }
        property QtObject cluster: QtObject {
            property var sources: []
            property int lotwUsers: 1
            function lotwUserActive(call) { return call === "K1ARRL" }
            function checkSpot() { return {ok: false} }
        }
        function utcNow() { return {date: clockDate, time: clockTime} }
        function bandForFrequency(freq) { return Number(freq) >= 50 ? "6m" : "20m" }
        function bandFrequency(band, mode) { return mode === "FT8" ? 50.313 : 50.318 }
        function showDate(value) { return value }
        function readDate(value) { return value }
        function tuneTo() { tuneCalls++ }
        signal tuningChanged()
        signal qsoPrepared(var fields)
        signal lookupChanged()
    }
    Component { id: panelComponent; NewQsoPanel { width: 580; height: 700 } }
    Component { id: dialogComponent; NewQsoDialog {} }

    function test_eqslDirectory_data() {
        return [{tag: "manual", full: false}, {tag: "full", full: true}]
    }

    function test_eqslDirectory(data) {
        fakeDecolog.eqslMemberRevision = 0
        fakeDecolog.eqslMembers = []
        fakeDecolog.callInfo = {call: "9H1SR", callbook: {name: "Salvatore", qth: "Swatar"}}
        const form = createTemporaryObject(data.full ? dialogComponent : panelComponent, testCase)
        if (data.full) form.open()
        const field = findChild(form, "manualCallsignField")
        const hints = findChild(form, data.full ? "fullManualServiceHints" : "manualServiceHints")
        const label = findChild(hints, "eqslServiceLabel")
        field.text = "9H1SR"
        compare(label.text, "eQSL")
        const dimColor = label.color.toString()
        fakeDecolog.eqslMembers.push("9H1SR")
        fakeDecolog.eqslMemberRevision++
        compare(label.text, "eQSL · member")
        verify(label.color.toString() !== dimColor)
        fakeDecolog.callInfo = {call: "9H1SR", callbook: {eqsl: true}}
        compare(hints.eqslText, "eQSL · member")
        field.text = "K1UNKNOWN"
        compare(label.text, "eQSL")
        compare(label.color.toString(), dimColor)
        fakeDecolog.callInfo = {call: "K1UNKNOWN", callbook: {eqsl: true}}
        compare(hints.eqslText, "eQSL · callbook")
        if (data.full) form.close()
        fakeDecolog.eqslMembers = []
        fakeDecolog.callInfo = {call: ""}
    }

    function test_eqslDirectoryOnIncomingBalloon() {
        fakeDecolog.incoming = []
        fakeDecolog.eqslMembers = ["9H1SR"]
        fakeDecolog.eqslMemberRevision++
        fakeDecolog.callInfo = {call: "K1OTHER", callbook: {eqsl: true}}
        const panel = createTemporaryObject(panelComponent, testCase)
        const hints = findChild(panel.incomingBalloonItem, "incomingServiceHints")
        verify(hints)
        const incoming = {call: "9H1SR", grid: "", status: "logged", message: "LoggedADIF",
                          freq: "14.074", mode: "FT8", rstSent: "-10", rstRcvd: "-09", time: "12:00"}
        fakeDecolog.incoming = [incoming]
        tryCompare(panel.incomingBalloonWindow, "visible", true)
        compare(hints.eqslText, "eQSL · member")
        fakeDecolog.incoming = [Object.assign({}, incoming, {call: "K1UNKNOWN"}), incoming]
        compare(hints.eqslText, "eQSL")
        fakeDecolog.eqslMembers = []
        fakeDecolog.callInfo = {call: ""}
        fakeDecolog.incoming = []
    }

    function test_headerKeyboardAndNames() {
        const panel = createTemporaryObject(panelComponent, testCase)
        const configure = findChild(panel, "configureQsoFields")
        const expand = findChild(panel, "expandQsoForm")
        verify(configure && expand)
        compare(configure.Accessible.name, "Configure New QSO fields")
        compare(expand.Accessible.name, "Full form (Ctrl+N)")
        verify(configure.activeFocusOnTab && expand.activeFocusOnTab)
        compare(configure.nextItemInFocusChain(true), expand)
        let opened = false
        panel.expandRequested.connect(function() { opened = true })
        expand.forceActiveFocus()
        keyClick(Qt.Key_Space)
        verify(opened)
    }

    function test_incomingBalloonDoesNotMoveFormAndExpires() {
        fakeDecolog.incoming=[]
        const panel=createTemporaryObject(panelComponent,testCase)
        const call=findChild(panel,"manualCallsignField")
        const balloon=panel.incomingBalloonItem
        const popup=panel.incomingBalloonWindow
        verify(call); verify(balloon); verify(!popup.visible)
        const initialY=call.mapToItem(panel,0,0).y
        const item={call:"K1AAA",grid:"FN42",status:"logged",message:"LoggedADIF",freq:"14.074",mode:"FT8",rstSent:"-10",rstRcvd:"-09",time:"12:00"}
        fakeDecolog.incoming=[item]; tryCompare(popup,"visible",true)
        compare(call.mapToItem(panel,0,0).y,initialY)
        fuzzyCompare(balloon.color.a,0.88,0.01)
        mouseClick(balloon,balloon.width/2,balloon.height/2); compare(fakeDecolog.lookupCall,"K1AAA")
        const oldX=panel.incomingBalloonPosition.screenX
        const oldY=panel.incomingBalloonPosition.screenY
        const oldHas=panel.incomingBalloonPosition.hasScreenPosition
        const startX=popup.x, startY=popup.y
        mouseDrag(balloon,balloon.width/2,balloon.height/2,60,55)
        verify(popup.x > startX); verify(popup.y > startY)
        wait(600)
        panel.incomingBalloonPosition.sync()
        const savedX=panel.incomingBalloonPosition.screenX, savedY=panel.incomingBalloonPosition.screenY
        wait(100)
        const restored=createTemporaryObject(panelComponent,testCase)
        tryCompare(restored.incomingBalloonPosition,"screenX",savedX)
        compare(restored.incomingBalloonPosition.screenY,savedY)
        panel.incomingBalloonPosition.screenX=oldX
        panel.incomingBalloonPosition.screenY=oldY
        panel.incomingBalloonPosition.hasScreenPosition=oldHas
        panel.incomingBalloonPosition.sync()
        wait(2600)
        const second=Object.assign({},item,{call:"K2BBB",status:"duplicate"})
        fakeDecolog.incoming=[second,item]; tryCompare(popup,"visible",true)
        compare(panel.balloonIncoming.call,"K2BBB")
        wait(2600); verify(popup.visible)
        wait(2450); tryCompare(popup,"visible",false,1500)
        verify((popup.flags & Qt.WindowStaysOnTopHint) !== 0)
        fakeDecolog.incoming=[Object.assign({},item,{call:"K3CCC"})]
        tryCompare(popup,"visible",true)
        compare(panel.balloonIncoming.call,"K3CCC")
        compare(call.mapToItem(panel,0,0).y,initialY)
        fakeDecolog.incoming=[]
        const reopened=createTemporaryObject(panelComponent,testCase)
        verify(!reopened.incomingBalloonWindow.visible)
        fakeDecolog.incoming=[]
    }

    function test_zDxccOverrideAB() {
        const panel = createTemporaryObject(panelComponent, testCase)
        const call = findChild(panel, "manualCallsignField")
        call.text = "3Y0A"
        panel.submit()
        compare(decolog.submitted.dxcc, "")
        call.text = "3Y0A"
        const picker = findChild(panel, "compactDxccPicker")
        picker.openPicker(); wait(50)
        compare(picker.sourceLabel(picker.suggestion.cqSource), "exact callsign exception")
        const search = findChild(picker, "dxccPickerSearch")
        search.text = "Bouvet"; wait(50)
        const list = findChild(picker, "dxccPickerList")
        compare(list.count, 1)
        const row = list.itemAtIndex(0)
        verify(row !== null)
        mouseClick(row, 10, 10); wait(50)
        compare(panel.forcedDxcc.dxcc, 24)
        const state = findChild(panel, "compactManualState")
        verify(state.visible); state.text = "XX"
        const cq = findChild(panel, "forcedCqZone")
        const itu = findChild(panel, "forcedItuZone")
        verify(cq.visible && itu.visible)
        cq.text = "2"; itu.text = "9"
        panel.submit()
        compare(decolog.submitted.dxcc, 24)
        compare(decolog.submitted.country, "Bouvet")
        compare(decolog.submitted.state, "XX")
        compare(decolog.submitted.cqz, "2"); compare(decolog.submitted.ituz, "9")
        verify(decolog.submitted.force_dxcc)
        call.text = "3Y0A"
        picker.entitySelected(decolog.dxccChoices()[0])
        call.text = "K1ABC"
        panel.submit()
        compare(decolog.submitted.dxcc, "")
        verify(!decolog.submitted.force_dxcc)
        compare(decolog.submitted.cqz, "")
    }

    function test_zSuggestedZonesOptInAndDxccMismatch() {
        const panel = createTemporaryObject(panelComponent, testCase)
        const call = findChild(panel, "manualCallsignField")
        call.text = "3Y0A"
        const picker = findChild(panel, "compactDxccPicker")
        picker.openPicker(); wait(50)
        findChild(picker, "useDxccSuggestedZones").checked = true
        const list = findChild(picker, "dxccPickerList")
        mouseClick(list.itemAtIndex(0), 10, 10); wait(50)
        compare(findChild(panel, "forcedCqZone").text, "38")
        compare(findChild(panel, "forcedItuZone").text, "67")
        picker.openPicker(); wait(50)
        findChild(picker, "useDxccSuggestedZones").checked = true
        mouseClick(list.itemAtIndex(1), 10, 10); wait(50)
        compare(findChild(panel, "forcedCqZone").text, "")
        compare(findChild(panel, "forcedItuZone").text, "")
        picker.openPicker(); wait(50)
        findChild(picker, "useDxccSuggestedZones").checked = true
        mouseClick(list.itemAtIndex(0), 10, 10); wait(50)
        panel.submit()
        compare(decolog.submitted.cqz, "38"); compare(decolog.submitted.ituz, "67")
        call.text = "3Y0A"
        picker.openPicker(); wait(50)
        findChild(picker, "useDxccSuggestedZones").checked = true
        mouseClick(list.itemAtIndex(1), 10, 10); wait(50)
        compare(panel.forcedDxcc.dxcc, 199)
        compare(findChild(panel, "forcedCqZone").text, "")
        compare(findChild(panel, "forcedItuZone").text, "")
    }

    function test_zConflictingSourcesRequireChoice() {
        decolog.datComparison = true
        const panel = createTemporaryObject(panelComponent, testCase)
        findChild(panel, "manualCallsignField").text = "3Y0A"
        const picker = findChild(panel, "compactDxccPicker")
        picker.openPicker(); wait(50)
        compare(picker.suggestions.length, 2)
        verify(!picker.suggestion.dxcc)
        const choice = findChild(picker, "dxccSuggestionSource")
        verify(choice.visible); choice.currentIndex = 2; choice.activated(2)
        compare(picker.suggestion.source, "CTY.DAT")
        findChild(picker, "useDxccSuggestedZones").checked = true
        mouseClick(findChild(picker, "dxccPickerList").itemAtIndex(0), 10, 10); wait(50)
        compare(findChild(panel, "forcedCqZone").text, "12")
        compare(findChild(panel, "forcedItuZone").text, "72")
        decolog.datComparison = false
    }

    function test_zFullDxccOverrideAB() {
        const form = createTemporaryObject(dialogComponent, testCase, {historicalMode: false})
        form.open(); wait(50)
        const call = findChild(form, "manualCallsignField")
        call.text = "3Y0A"
        const picker = findChild(form, "fullDxccPicker")
        picker.entitySelected(decolog.dxccChoices()[0])
        compare(form.forcedDxcc.name, "Bouvet")
        call.text = "K1ABC"
        verify(!form.forcedDxcc.name)
        form.close()
    }

    function test_serviceHintsDoNotReusePreviousCall() {
        decolog.callInfo = ({call: "K1BOOK", callbook: {lotw: true, eqsl: true, source: "QRZ.com"}})
        const panel = createTemporaryObject(panelComponent, testCase)
        verify(panel !== null)
        const call = findChild(panel, "manualCallsignField")
        const hints = findChild(panel, "manualServiceHints")
        call.text = "K1BOOK"
        wait(50)
        verify(hints.visible); verify(hints.width > 0); verify(hints.height > 0)
        verify(hints.bookLotw); verify(hints.bookEqsl); verify(!hints.listedLotw)
        decolog.qrzProfileState = "available"; decolog.qrzProfileCall = "K1BOOK"
        decolog.hamqthProfileState = "available"; decolog.hamqthProfileCall = "K1BOOK"
        verify(hints.qrzAvailable); verify(hints.hamqthAvailable)
        call.text = "K1ARRL"
        verify(!hints.bookLotw); verify(!hints.bookEqsl); verify(hints.listedLotw)
        verify(!hints.qrzAvailable); verify(!hints.hamqthAvailable)
        decolog.cluster.lotwUsers = 0
        verify(!hints.listedLotw)
        decolog.cluster.lotwUsers = 1
        call.text = "K1UNKNOWN"
        verify(!hints.bookLotw); verify(!hints.bookEqsl); verify(!hints.listedLotw)
        compare(hints.lotwText, "LoTW"); compare(hints.eqslText, "eQSL")
        decolog.callInfo = ({call: ""})
        decolog.qrzProfileState = "unverified"; decolog.hamqthProfileState = "unverified"
    }

    function test_manualEntryRefreshesOnceAndPreservesOverride() {
        decolog.clockDate = "2026-11-02"; decolog.clockTime = "11:30"
        const panel = createTemporaryObject(panelComponent, testCase)
        verify(panel !== null)
        decolog.clockDate = "2026-11-03"; decolog.clockTime = "15:00"
        const call = findChild(panel, "manualCallsignField")
        call.forceActiveFocus(); keyClick(Qt.Key_K)
        panel.submit()
        compare(decolog.submitted.date, "2026-11-03")
        compare(decolog.submitted.time, "15:00")
        decolog.clockTime = "17:00"
        call.forceActiveFocus(); keyClick(Qt.Key_K)
        panel.submit()
        compare(decolog.submitted.time, "17:00")
    }

    function test_manualTimeEditIsNotOverwritten() {
        decolog.clockDate = "2026-11-02"; decolog.clockTime = "11:30"
        const panel = createTemporaryObject(panelComponent, testCase)
        verify(panel !== null)
        const time = findChild(panel, "compactManualTimeUtc")
        time.forceActiveFocus(); time.selectAll(); keyClick(Qt.Key_0); time.text = "09:15"
        decolog.clockTime = "17:00"
        const call = findChild(panel, "manualCallsignField")
        call.forceActiveFocus(); keyClick(Qt.Key_K)
        panel.submit()
        compare(decolog.submitted.time, "09:15")
    }

    function test_otherManualFieldStartsTheClock() {
        decolog.newQsoVisibleFields = ["NAME"]
        decolog.clockTime = "11:30"
        const panel = createTemporaryObject(panelComponent, testCase)
        verify(panel !== null)
        decolog.clockTime = "15:00"
        const name = findChild(panel, "compactManualName")
        name.forceActiveFocus(); keyClick(Qt.Key_A)
        decolog.clockTime = "16:00"
        const call = findChild(panel, "manualCallsignField")
        call.forceActiveFocus(); keyClick(Qt.Key_K)
        panel.submit()
        compare(decolog.submitted.time, "15:00")
        decolog.newQsoVisibleFields = []
    }

    function test_fullManualFormRefreshesAfterIdle() {
        decolog.clockDate = "2026-11-02"; decolog.clockTime = "11:30"
        const form = createTemporaryObject(dialogComponent, testCase, {historicalMode: false})
        verify(form !== null); form.open(); wait(50)
        decolog.clockDate = "2026-11-03"; decolog.clockTime = "15:00"
        const call = findChild(form, "manualCallsignField")
        call.forceActiveFocus(); keyClick(Qt.Key_K)
        compare(findChild(form, "manualDateUtc").text, "2026-11-03")
        compare(findChild(form, "manualTimeUtc").text, "15:00")
        const time = findChild(form, "manualTimeUtc")
        time.forceActiveFocus(); time.selectAll(); keyClick(Qt.Key_0); time.text = "09:15"
        decolog.clockTime = "17:00"
        call.forceActiveFocus(); keyClick(Qt.Key_A)
        compare(time.text, "09:15")
        form.close()
    }

    function test_clusterSpotIgnoresLatePreviousTuning() {
        decolog.rig.connected = true; decolog.clientConnected = false; decolog.tuneCalls = 0
        decolog.shownFrequency = "7.030000"; decolog.shownMode = "CW"
        const panel = createTemporaryObject(panelComponent, testCase)
        verify(panel !== null)
        decolog.qsoPrepared({call: "J51A", mhz: 14.0753, dialMhz: 14.074, mode: "FT8"})
        const mode = findChild(panel, "newQsoMode"), freq = findChild(panel, "newQsoFrequency")
        compare(mode.editText, "FT8"); compare(freq.text, "14.075300")
        decolog.tuningChanged()
        compare(mode.editText, "FT8", "An old CAT notification must not replace the selected spot mode")
        compare(freq.text, "14.075300", "An old CAT notification must not replace the selected spot frequency")
        compare(decolog.tuneCalls, 0, "Preparing a spot must not issue a second tuning command")
        panel.lastQsy = Date.now() - 2600; decolog.shownFrequency = "14.074000"; decolog.shownMode = "USB"; decolog.tuningChanged()
        compare(mode.editText, "FT8", "The radio USB carrier does not mean the FT8 spot became SSB")
        compare(freq.text, "14.075300", "Preserve the spotted signal frequency while the radio remains on its dial")
        decolog.shownFrequency = "14.090000"; decolog.shownMode = "RTTY"; decolog.tuningChanged()
        compare(mode.editText, "RTTY"); compare(freq.text, "14.090000")
        decolog.rig.connected = false; decolog.shownFrequency = "50.318000"; decolog.shownMode = "FT4"
    }

    function test_historicalModeDoesNotTuneOrInheritCurrentTime() {
        decolog.tuneCalls = 0
        decolog.rig.connected = true
        const form = createTemporaryObject(dialogComponent, testCase, {historicalMode: true})
        verify(form !== null)
        form.open()
        compare(findChild(form, "manualDateUtc").text, "")
        compare(findChild(form, "manualTimeUtc").text, "")
        compare(findChild(form, "manualTxFrequency").text, "")
        form.qsyTo("20m", "CW", true)
        compare(decolog.tuneCalls, 0)
        decolog.rig.connected = false
    }

    function test_historicalRolloverRequiresExplicitChoice() {
        decolog.submissions = 0
        const form = createTemporaryObject(dialogComponent, testCase, {historicalMode: true})
        verify(form !== null)
        form.open()
        const call = findChild(form, "manualCallsignField")
        const date = findChild(form, "manualDateUtc")
        const time = findChild(form, "manualTimeUtc")
        const freq = findChild(form, "manualTxFrequency")
        const mode = findChild(form, "manualMode")
        const earlier = findChild(form, "historicalEarlier")
        const profile = findChild(form, "historicalProfile")
        call.text = "K1AAA"; date.text = "2026-12-31"; time.text = "23:58"
        freq.text = "14.050000"; mode.currentIndex = mode.find("CW")
        form.submit(true)
        compare(decolog.submissions, 1)
        compare(decolog.submitted.historical_entry, true)
        compare(decolog.submitted.historical_use_profile, false)
        compare(date.text, "2026-12-31")
        compare(time.text, "")
        compare(freq.text, "14.050000")
        call.text = "K1BBB"; time.text = "00:05"
        form.submit(true)
        compare(decolog.submissions, 1, "Earlier UTC time must require a decision")
        verify(earlier.visible)
        earlier.checked = true
        profile.checked = true
        form.submit(true)
        compare(decolog.submissions, 2)
        compare(decolog.submitted.date, "2026-12-31")
        compare(decolog.submitted.historical_use_profile, true)
        verify(!earlier.checked)
        form.advanceHistoricalDay()
        compare(date.text, "2027-01-01")
        compare(time.text, "")
        call.text = "K1CCC"; time.text = "00:06"
        form.submit(true)
        compare(decolog.submissions, 3)
        compare(decolog.submitted.date, "2027-01-01")
        date.text = "2024-02-28"
        form.advanceHistoricalDay()
        compare(date.text, "2024-02-29")
    }

    function test_satelliteSplitFrequencies() {
        decolog.tuneCalls = 0
        decolog.rig.connected = true
        const form = createTemporaryObject(dialogComponent, testCase)
        verify(form !== null)
        form.open()
        const tx = findChild(form, "manualTxFrequency")
        const rx = findChild(form, "manualRxFrequency")
        const sat = findChild(form, "manualSatellite")
        verify(tx !== null && rx !== null && sat !== null)
        tx.text = "145.900000"
        rx.text = "435.250000"
        sat.text = "FO-29"
        form.submit(true)
        compare(decolog.submitted.freq, "145.900000")
        compare(decolog.submitted.freq_rx, "435.250000")
        compare(decolog.submitted.sat_name, "FO-29")
        compare(decolog.tuneCalls, 0)
        form.close()
        form.open()
        compare(rx.text, "", "A new draft must not inherit a stale receive frequency")
        decolog.rig.connected = false
    }

    function test_trackerModeSelectionDoesNotTuneConnectedRig() {
        decolog.tuneCalls = 0
        decolog.rig.connected = true
        const ordinary = createTemporaryObject(dialogComponent, testCase)
        verify(ordinary !== null); ordinary.open()
        const ordinaryMode = findChild(ordinary, "manualMode")
        ordinaryMode.currentIndex = ordinaryMode.find("CW")
        ordinaryMode.activated(ordinaryMode.currentIndex)
        compare(decolog.tuneCalls, 1, "Ordinary manual mode selection retains rig tuning")
        ordinary.close()
        const tracker = createTemporaryObject(dialogComponent, testCase)
        tracker.initialSatellite = "FO-29"; tracker.initialTxMHz = "145.998596"; tracker.initialRxMHz = "435.004184"
        tracker.open()
        const mode = findChild(tracker, "manualMode")
        mode.currentIndex = mode.find("CW"); mode.activated(mode.currentIndex)
        compare(findChild(tracker, "manualTxFrequency").text, "145.998596", "Changing mode must preserve the tracker TX snapshot")
        const band = findChild(tracker, "manualBand")
        band.currentIndex = band.find("20m"); band.activated(band.currentIndex)
        compare(findChild(tracker, "manualTxFrequency").text, "145.998596", "Changing band must preserve the tracker TX snapshot")
        compare(band.currentText, decolog.bandForFrequency("145.998596"), "Band must match the preserved TX frequency")
        compare(decolog.tuneCalls, 1, "Tracker draft must not tune the connected rig")
        compare(findChild(tracker, "manualRxFrequency").text, "435.004184")
        tracker.close(); tracker.open()
        compare(tracker.trackerPrepared, false, "Reopened ordinary draft must clear tracker state")
        compare(findChild(tracker, "manualRxFrequency").text, "")
        mode.currentIndex = mode.find("CW"); mode.activated(mode.currentIndex)
        compare(decolog.tuneCalls, 2, "Ordinary tuning must work after reopening")
        decolog.rig.connected = false
    }

    function test_trackerDraftDoesNotTuneConnectedRig() {
        decolog.tuneCalls = 0
        decolog.rig.connected = true
        const form = createTemporaryObject(dialogComponent, testCase)
        verify(form !== null)
        form.initialSatellite = "FO-29"
        form.initialTxMHz = "145.998596"
        form.initialRxMHz = "435.004184"
        form.open()
        compare(findChild(form, "manualTxFrequency").text, "145.998596")
        compare(findChild(form, "manualRxFrequency").text, "435.004184")
        compare(findChild(form, "manualSatellite").text, "FO-29")
        compare(decolog.tuneCalls, 0)
        form.submit(true)
        compare(decolog.submitted.prop_mode, "SAT")
        compare(decolog.submitted.freq, "145.998596")
        compare(decolog.submitted.freq_rx, "435.004184")
        decolog.rig.connected = false
    }

    function test_manualLoggingKeys_data() {
        const rows = []
        for (const full of [false, true]) {
            const form = full ? "full" : "compact"
            for (const enabled of [false, true]) {
                const pref = enabled ? "on" : "off"
                for (const key of [Qt.Key_Return, Qt.Key_Enter]) {
                    const keyName = key === Qt.Key_Return ? "return" : "keypad-enter"
                    const mods = key === Qt.Key_Enter ? Qt.KeypadModifier : Qt.NoModifier
                    rows.push({tag: form + "-" + pref + "-" + keyName, full, enabled, key, mods})
                    if (full)
                        rows.push({tag: form + "-" + pref + "-ctrl-" + keyName, full, enabled, key, mods: Qt.ControlModifier | mods})
                }
            }
        }
        return rows
    }

    function test_manualLoggingKeys(data) {
        decolog.submissions = 0
        decolog.enterToLogQso = data.enabled
        const form = createTemporaryObject(data.full ? dialogComponent : panelComponent, testCase)
        verify(form !== null)
        if (data.full)
            form.open()
        else
            testCase.Window.window.requestActivate()
        tryCompare(data.full ? form : testCase.Window.window, "active", true)
        const call = findChild(form, "manualCallsignField")
        verify(call !== null)
        call.text = "HD4W"
        call.forceActiveFocus()
        tryCompare(call, "activeFocus", true)
        keyClick(data.key, data.mods)
        compare(decolog.submissions, data.enabled ? 1 : 0)
        if (!data.enabled) {
            compare(call.text, "HD4W", "Enter should preserve the draft")
            const button = findChild(form, "manualLogButton")
            verify(button !== null && button.enabled)
            if (data.full) {
                const scroll=findChild(form,"manualQsoScroll")
                scroll.contentItem.contentY=Math.max(0,scroll.contentHeight-scroll.availableHeight)
                wait(50)
            }
            mouseClick(button)
            compare(decolog.submissions, 1)
        }
        compare(decolog.submitted.call, "HD4W")
        decolog.enterToLogQso = false
    }

    function test_iotaManualEntry() {
        decolog.newQsoVisibleFields = []
        const panel = createTemporaryObject(panelComponent, testCase)
        verify(panel !== null)
        const iota = findChild(panel, "newQsoIota")
        verify(iota !== null, "The compact panel must offer a dedicated IOTA input")
        compare(iota.visible, false)
        decolog.newQsoVisibleFields = ["IOTA"]
        tryCompare(iota, "visible", true)

        decolog.qsoPrepared({call: "HD4W", mhz: 14.025, mode: "CW"})
        iota.text = "SA-056"
        panel.submit()
        compare(decolog.submitted.call, "HD4W")
        compare(decolog.submitted.iota, "SA-056")
        compare(iota.text, "", "Saving clears the island before the next contact")

        decolog.qsoPrepared({call: "W1AW"})
        iota.text = "NA-031"
        decolog.newQsoVisibleFields = []
        tryCompare(iota, "visible", false)
        panel.submit()
        compare(decolog.submitted.call, "W1AW")
        verify(!decolog.submitted.iota, "A hidden island field must not add a reference")
    }

    function test_trackerSnapshotTimestampOnlyForUnchangedFrequencies() {
        const form=createTemporaryObject(dialogComponent,testCase); verify(form !== null)
        form.initialSatellite="FO-29"; form.initialTxMHz="145.998596"; form.initialRxMHz="435.004184"
        form.initialTrackerReceivedAt="2026-11-24T10:00:00.000Z"; form.open()
        findChild(form,"manualCallsignField").text="K1ABC"
        form.submit(true)
        compare(decolog.submitted.tracker_snapshot_utc,"2026-11-24T10:00:00.000Z")
        findChild(form,"manualCallsignField").text="K2ABC"
        findChild(form,"manualTxFrequency").text="145.999000"
        form.submit(true)
        verify(!decolog.submitted.tracker_snapshot_utc)
        findChild(form,"manualCallsignField").text="K3ABC"
        findChild(form,"manualTxFrequency").text="145.998596"
        findChild(form,"manualRxFrequency").text="435.005000"
        form.submit(true); verify(!decolog.submitted.tracker_snapshot_utc)
        findChild(form,"manualCallsignField").text="K4ABC"
        findChild(form,"manualRxFrequency").text="435.004184"
        findChild(form,"manualSatellite").text="AO-91"
        form.submit(true); verify(!decolog.submitted.tracker_snapshot_utc)
    }

    function test_trackerHorizonOnlyAppliesToOriginalSatellite() {
        const form=createTemporaryObject(dialogComponent,testCase); verify(form !== null)
        form.initialSatellite="FO-29"; form.initialTxMHz="145.998596"; form.initialRxMHz="435.004184"
        form.initialTrackerElevation=-5; form.initialTrackerReceivedAt="2026-11-24T10:00:00.000Z"; form.open()
        verify(form.trackerBelowHorizonForProbe); verify(form.trackerSnapshotMatches)
        findChild(form,"manualSatellite").text="AO-91"
        verify(!form.trackerBelowHorizonForProbe); verify(!form.trackerSnapshotMatches)
        findChild(form,"manualSatellite").text="FO-29"
        verify(form.trackerBelowHorizonForProbe); verify(form.trackerSnapshotMatches)
        findChild(form,"manualTxFrequency").text="145.999000"
        verify(form.trackerBelowHorizonForProbe); verify(!form.trackerSnapshotMatches)
    }

    function test_derivedCustomFieldIsReadOnlyAndNotSubmittedAsInput() {
        decolog.newQsoCustomFields=[{name:"APP_A",label:"A",type:"number"},{name:"APP_B",label:"B",type:"number",formula:"{APP_A} * 2"}]
        const panel=createTemporaryObject(panelComponent,testCase); verify(panel !== null)
        const input=findChild(panel,"customValue_APP_A"), derived=findChild(panel,"customValue_APP_B")
        verify(input !== null && derived !== null); compare(input.readOnly,false); compare(derived.readOnly,true)
        input.text="12"; const values=panel.customAdifValues(); compare(values.APP_A,"12"); verify(values.APP_B === undefined)
        decolog.newQsoCustomFields=[]
    }

    function test_fullManualCustomFieldsAreSubmittedAndCleared() {
        decolog.newQsoCustomFields=[{name:"APP_A",label:"A",type:"number"},{name:"APP_B",label:"B",type:"number",formula:"{APP_A} * 2"}]
        const form=createTemporaryObject(dialogComponent,testCase); verify(form !== null); form.open()
        tryVerify(function() { return form.customFieldAt(0) !== null && form.customFieldAt(1) !== null })
        const input=form.customFieldAt(0), derived=form.customFieldAt(1)
        verify(input !== null && derived !== null); verify(findChild(derived,"manualCustomValue_APP_B").readOnly)
        findChild(form,"manualCallsignField").text="K1ABC"; input.fieldValue="12"; form.submit(true)
        compare(decolog.submitted.custom_fields.APP_A,"12"); verify(decolog.submitted.custom_fields.APP_B === undefined)
        compare(input.fieldValue,"")
        input.fieldValue="23"; form.clearAll(); compare(input.fieldValue,"")
        decolog.newQsoCustomFields=[]
    }

    function test_historicalCustomFieldsRemainScrollable() {
        const definitions=[]
        for (let i=0;i<12;i++) definitions.push({name:"APP_FIELD_"+i,label:"Field "+i,type:"text"})
        decolog.newQsoCustomFields=definitions
        const form=createTemporaryObject(dialogComponent,testCase,{historicalMode:true}); verify(form !== null)
        form.height=400; form.open()
        tryVerify(function() { return form.customFieldAt(11) !== null })
        const scroll=findChild(form,"manualQsoScroll"); verify(scroll !== null)
        tryVerify(function() { return scroll.contentHeight > scroll.availableHeight })
        scroll.contentItem.contentY=scroll.contentHeight-scroll.availableHeight
        verify(scroll.contentItem.contentY > 0)
        form.customFieldAt(11).fieldValue="historical"
        findChild(form,"manualCallsignField").text="K1ABC"
        findChild(form,"manualDateUtc").text="2026-01-01"
        findChild(form,"manualTimeUtc").text="12:00"
        form.submit(true)
        compare(decolog.submitted.custom_fields.APP_FIELD_11,"historical")
        verify(decolog.submitted.historical_entry)
        form.close(); decolog.newQsoCustomFields=[]
    }
    function test_customDefinitionChangesKeepDraftValues() {
        decolog.newQsoCustomFields=[{name:"APP_A",label:"A",type:"number"}]
        const form=createTemporaryObject(dialogComponent,testCase); verify(form !== null); form.open()
        tryVerify(function() { return form.customFieldAt(0) !== null })
        form.customFieldAt(0).fieldValue="12"; verify(!form.customDefinitionsChanged)
        decolog.newQsoCustomFields=[{name:"APP_A",label:"A",type:"number",formula:"1 + 1"}]
        verify(form.customDefinitionsChanged); compare(form.customFieldAt(0).fieldValue,"12")
        findChild(form,"manualCallsignField").text="K1ABC"
        verify(!form.refreshCustomDefinitions()); compare(form.customFieldAt(0).fieldValue,"12")
        decolog.newQsoCustomFields=[{name:"APP_A",label:"Updated",type:"number"},{name:"APP_B",label:"B",type:"text"}]
        verify(form.refreshCustomDefinitions()); tryCompare(form,"customRefreshPending",false)
        compare(form.customFieldAt(0).fieldValue,"12"); verify(!form.customDefinitionsChanged)
        form.submit(true); compare(decolog.submitted.custom_fields.APP_A,"12")
        compare(decolog.submitted.custom_definitions_snapshot[0].label,"Updated")
        form.close(); decolog.newQsoCustomFields=[]
    }
    function test_compactDefinitionRefreshPreservesDraft() {
        decolog.newQsoCustomFields=[{name:"APP_A",label:"A",type:"number"}]
        const panel=createTemporaryObject(panelComponent,testCase); verify(panel !== null)
        const input=findChild(panel,"customValue_APP_A"); verify(input !== null)
        findChild(panel,"manualCallsignField").text="K1ABC"; input.text="12"
        decolog.newQsoCustomFields=[{name:"APP_A",label:"A",type:"number",formula:"1+1"}]
        verify(panel.customDefinitionsChanged); compare(input.text,"12"); verify(!panel.refreshCustomDefinitions())
        compare(input.text,"12")
        decolog.newQsoCustomFields=[{name:"APP_A",label:"Updated",type:"number"}]
        verify(panel.refreshCustomDefinitions()); tryCompare(panel,"customRefreshPending",false)
        const updated=findChild(panel,"customValue_APP_A"); verify(updated !== null); compare(updated.text,"12")
        panel.submit(); compare(decolog.submitted.custom_fields.APP_A,"12")
        compare(decolog.submitted.custom_definitions_snapshot[0].label,"Updated")
        decolog.newQsoCustomFields=[]
    }

    function test_compactKeepsDefinitionsAfterEntryBegins() {
        decolog.newQsoCustomFields = [{name:"APP_A",label:"Original",type:"text"}]
        decolog.newQsoVisibleFields = ["NAME"]
        const panel = createTemporaryObject(panelComponent, testCase)
        compare(panel.customFields[0].label, "Original")
        decolog.newQsoCustomFields = [{name:"APP_A",label:"Before entry",type:"text"}]
        compare(panel.customFields[0].label, "Before entry")
        const name = findChild(panel, "compactManualName")
        verify(name !== null)
        name.forceActiveFocus(); keyClick(Qt.Key_A)
        compare(name.text, "a")
        verify(panel.manualEntryStarted)
        decolog.newQsoCustomFields = [{name:"APP_A",label:"Changed during entry",type:"text"}]
        compare(panel.customFields[0].label, "Before entry")
        verify(panel.customDefinitionsChanged)
        panel.clearForm()
        compare(panel.customFields[0].label, "Changed during entry")
        verify(!panel.customDefinitionsChanged)
        decolog.newQsoCustomFields = []
        decolog.newQsoVisibleFields = []
    }

    function test_selectedFtModeSurvivesUsbCarrier() {
        const panel = createTemporaryObject(panelComponent, testCase)
        verify(panel !== null)
        const mode = findChild(panel, "newQsoMode")
        const freq = findChild(panel, "newQsoFrequency")
        decolog.rig.connected = true
        decolog.shownFrequency = "50.318000"
        decolog.shownMode = "CW"
        mode.currentIndex = mode.find("FT8")
        panel.qsyTo("6m", "FT8", false)
        panel.lastQsy = Date.now() - 2600
        decolog.shownFrequency = "50.313000"
        decolog.shownMode = "USB"
        decolog.tuningChanged()
        compare(mode.currentText, "FT8")
        compare(freq.text, "50.313000")
        decolog.shownFrequency = "50.320000"
        decolog.shownMode = "CW"
        decolog.tuningChanged()
        compare(mode.currentText, "CW")
        decolog.rig.connected = false
        decolog.shownMode = "FT4"
        decolog.shownFrequency = "50.318000"
    }

    function test_disconnectedAndConnectedSources() {
        const panel = createTemporaryObject(panelComponent, testCase)
        verify(panel !== null)
        const mode = findChild(panel, "newQsoMode")
        const freq = findChild(panel, "newQsoFrequency")
        verify(mode !== null && freq !== null)
        mode.currentIndex = mode.find("FT8")
        freq.text = "50.313000"
        // CAT reconnect fails: stale FT4/50.318 data must not overwrite input.
        decolog.tuningChanged()
        compare(mode.currentText, "FT8")
        compare(freq.text, "50.313000")
        // A genuine connected CAT source must still update both fields.
        decolog.rig.connected = true
        decolog.tuningChanged()
        compare(mode.currentText, "FT4")
        compare(freq.text, "50.318000")
        // Decodium without CAT is also a valid live source.
        decolog.rig.connected = false
        decolog.clientConnected = true
        decolog.shownMode = "CW"
        decolog.shownFrequency = "14.025000"
        decolog.tuningChanged()
        compare(mode.currentText, "CW")
        compare(freq.text, "14.025000")
    }
}
