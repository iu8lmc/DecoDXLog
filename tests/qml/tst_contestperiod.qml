import QtQuick
import QtTest
import "../../qml/DecoDXLog"

TestCase {
    id: testCase
    name: "ContestPeriod"
    when: windowShown
    width: 800; height: 700; visible: true
    property var decolog: fake
    QtObject {
        id: fake
        property var activation: act
        signal logChanged()
    }
    QtObject {
        id: act
        property string contestId: "ARRL-10"
        property string requestedStart: ""
        property bool rowCurrent: true
        property bool operatingSnapshotCurrent: true
        property var lastReviews: []
        signal changed()
        function score() { return {valid: false, contestId: contestId} }
        function arrl10SuggestedStart(year) { return year === 2026 ? "2026-12-12T00:00:00Z" : "" }
        function isArrl10PeriodRowCurrent(row, preview) { return rowCurrent && !!row.id && !!preview.rows }
        function arrl10OperatingReview(preview, intervals, complete) {
            if (!complete || !preview.rows || !operatingSnapshotCurrent) return {error: "Invalid declaration"}
            return {provisional:true,declaredMilliseconds:3600000,countedMilliseconds:4200000,shortBreaks:1,overLimit:false,
                    conflicts:[{id:1,call:"K1AAA",timeUtc:"2026-12-12T12:00:00Z",reason:"ends_outside"}],unknown:1,
                    durationUnknown:1,durationReviews:[{id:2,call:"K1BBB",timeUtc:"2026-12-12T12:00:00Z",reason:"end_missing"}],
                    uncertainRows:[{id:3,call:"K1CCC",timeUtc:"2026-12-12T12:00:00Z",reason:"assignment_uncertain"}]}
        }
        function arrl10ReviewedScore(preview, reviews) {
            lastReviews = reviews
            const included=reviews.filter(r => r.action !== "exclude").length
            const excluded=reviews.length-included
            return {provisional: true, points: included ? 4 : 0, multipliers: included ? 1 : 0,
                score: included ? 4 : 0, usable: included, review: 3-reviews.length, excluded: excluded, duplicates: 0,
                decisions: [{id:1,status:included ? "usable" : excluded ? "excluded" : "review",points:included ? 4 : 0,multiplier:"CW:US:CT",reason:excluded ? "operator_excluded" : "location_unreviewed"}]}
        }
        function arrl10SessionPeriodPreview(start) {
            requestedStart = start
            if (start !== "2026-12-12T00:00:00Z") return {error: "Invalid UTC"}
            return {inside: 1, outside: 1, review: 0, uncertain: 1, rows: [
                {id: 1, call: "K1AAA", timeUtc: "2026-12-12T00:00:00Z", status: "inside", band:"10m", mode:"CW", frequency:"28.025", report:"5NN", exchange:"ATT", dxcc:248},
                {id: 2, call: "K1BBB", timeUtc: "2026-12-14T00:00:00Z", status: "outside"},
                {id: 3, call: "K1CCC", timeUtc: "2026-12-13T00:00:00Z", status: "assignment_uncertain"}]}
        }
    }
    Component { id: scorePanel; ContestScorePanel { width: 450; height: 400 } }
    SignalSpy { id: openSpy; signalName: "openQso" }

    function test_operatingDeclarationMustBeExplicit() {
        const panel = createTemporaryObject(scorePanel, testCase)
        mouseClick(findChild(panel, "arrl10PeriodOpen"))
        const popup=findChild(panel, "arrl10PeriodDialog")
        findChild(popup, "arrl10PeriodStart").text="2026-12-12T00:00:00Z"
        mouseClick(findChild(popup, "arrl10PeriodRun"))
        const summary=findChild(popup, "arrl10OperatingSummary")
        verify(summary.text.indexOf("not reviewed")>=0)
        mouseClick(findChild(popup, "arrl10OperatingOpen"))
        const dialog=findChild(panel, "arrl10OperatingDialog")
        tryCompare(dialog,"visible",true)
        const input=findChild(dialog, "arrl10OperatingIntervals")
        const check=findChild(dialog, "arrl10OperatingComplete")
        const run=findChild(dialog, "arrl10OperatingRun")
        input.text="2026-12-12T11:00:00Z / 2026-12-12T12:00:00Z"
        verify(!run.enabled); check.checked=true; verify(run.enabled); mouseClick(run)
        verify(findChild(dialog, "arrl10OperatingMessage").text.indexOf("Breaks under 30 min: 1")>=0)
        verify(findChild(dialog, "arrl10OperatingMessage").text.indexOf("Counted including short breaks: 1.167 h")>=0)
        compare(panel.operatingResult.conflicts.length,1)
        verify(summary.text.indexOf("1 conflicts")>=0)
        verify(summary.text.indexOf("does not change the candidate score")>=0)
        dialog.close(); tryCompare(dialog,"visible",false)
        mouseClick(findChild(popup,"arrl10OperatingOpen")); tryCompare(dialog,"visible",true)
        compare(input.text,"2026-12-12T11:00:00Z / 2026-12-12T12:00:00Z")
        verify(check.checked); verify(panel.operatingResult.provisional)
        input.text="2026-12-12T11:00:00Z / 2026-12-12T13:00:00Z"
        verify(!check.checked); verify(!panel.operatingResult.provisional)
        verify(summary.text.indexOf("not reviewed")>=0)
        fake.logChanged(); compare(input.text,""); verify(!check.checked)
        dialog.close(); popup.close()
    }

    function test_reopeningOperatingReviewRejectsExternalChanges() {
        const panel=createTemporaryObject(scorePanel,testCase)
        act.operatingSnapshotCurrent=true
        mouseClick(findChild(panel,"arrl10PeriodOpen"))
        const popup=findChild(panel,"arrl10PeriodDialog")
        findChild(popup,"arrl10PeriodStart").text="2026-12-12T00:00:00Z"
        mouseClick(findChild(popup,"arrl10PeriodRun"))
        const open=findChild(popup,"arrl10OperatingOpen")
        mouseClick(open)
        const dialog=findChild(panel,"arrl10OperatingDialog")
        tryCompare(dialog,"visible",true)
        findChild(dialog,"arrl10OperatingIntervals").text="2026-12-12T11:00:00Z / 2026-12-12T13:00:00Z"
        findChild(dialog,"arrl10OperatingComplete").checked=true
        mouseClick(findChild(dialog,"arrl10OperatingRun"))
        verify(panel.operatingResult.provisional)
        dialog.close(); tryCompare(dialog,"visible",false)
        act.operatingSnapshotCurrent=false
        mouseClick(open)
        verify(!dialog.visible); verify(!!panel.periodResult.error)
        verify(!panel.operatingResult.provisional)
        compare(findChild(dialog,"arrl10OperatingIntervals").text,"")
        act.operatingSnapshotCurrent=true; popup.close()
    }

    function test_openOperatingReviewChecksSnapshot() {
        const panel=createTemporaryObject(scorePanel,testCase)
        openSpy.target=panel; openSpy.clear(); act.rowCurrent=true
        mouseClick(findChild(panel,"arrl10PeriodOpen"))
        const popup=findChild(panel,"arrl10PeriodDialog")
        findChild(popup,"arrl10PeriodStart").text="2026-12-12T00:00:00Z"
        mouseClick(findChild(popup,"arrl10PeriodRun"))
        mouseClick(findChild(popup,"arrl10OperatingOpen"))
        const dialog=findChild(panel,"arrl10OperatingDialog")
        tryCompare(dialog,"visible",true)
        findChild(dialog,"arrl10OperatingComplete").checked=true
        mouseClick(findChild(dialog,"arrl10OperatingRun"))
        const list=findChild(dialog,"arrl10OperatingRows")
        compare(list.count,3)
        verify(findChild(dialog,"arrl10OperatingMessage").text.indexOf("Duration needs review: 1")>=0)
        mouseClick(findChild(list.itemAtIndex(1),"arrl10OperatingRowOpen"))
        compare(openSpy.count,1); compare(openSpy.signalArguments[0][0],2)
        tryCompare(popup,"visible",false)
        mouseClick(findChild(panel,"arrl10PeriodOpen"))
        tryCompare(popup,"visible",true)
        findChild(popup,"arrl10PeriodStart").text="2026-12-12T00:00:00Z"
        mouseClick(findChild(popup,"arrl10PeriodRun"))
        mouseClick(findChild(popup,"arrl10OperatingOpen"))
        tryCompare(dialog,"visible",true)
        findChild(dialog,"arrl10OperatingComplete").checked=true
        mouseClick(findChild(dialog,"arrl10OperatingRun"))
        act.rowCurrent=false
        mouseClick(findChild(list.itemAtIndex(0),"arrl10OperatingRowOpen"))
        compare(openSpy.count,1); verify(!!panel.periodResult.error)
        act.rowCurrent=true; popup.close()
    }

    function test_reportReviewAndRecordedCutNumbersAreVisible() {
        const panel = createTemporaryObject(scorePanel, testCase)
        mouseClick(findChild(panel, "arrl10PeriodOpen"))
        const popup = findChild(panel, "arrl10PeriodDialog")
        findChild(popup, "arrl10PeriodStart").text = "2026-12-12T00:00:00Z"
        mouseClick(findChild(popup, "arrl10PeriodRun"))
        panel.provisionalScore = {decisions:[{id:1, status:"review", reason:"signal_report_needs_review"}]}
        const list=findChild(popup,"arrl10PeriodRows")
        tryVerify(function() { return list.itemAtIndex(0) !== null })
        verify(list.itemAtIndex(0).text.indexOf("received report needs review") >= 0)
        mouseClick(findChild(list.itemAtIndex(0),"arrl10ReviewRow"))
        const dialog=findChild(panel,"arrl10ContactReview"); tryCompare(dialog,"visible",true)
        const recorded=findChild(dialog,"arrl10RecordedFields").text
        verify(recorded.indexOf("report 5NN") >= 0); verify(recorded.indexOf("exchange ATT") >= 0)
        dialog.close(); popup.close()
    }

    function test_explicitReviewAndProvisionalScore() {
        const panel = createTemporaryObject(scorePanel, testCase)
        mouseClick(findChild(panel, "arrl10PeriodOpen"))
        const popup = findChild(panel, "arrl10PeriodDialog")
        findChild(popup, "arrl10PeriodStart").text = "2026-12-12T00:00:00Z"
        mouseClick(findChild(popup, "arrl10PeriodRun"))
        const list = findChild(popup, "arrl10PeriodRows")
        verify(!findChild(list.itemAtIndex(2), "arrl10ReviewRow").enabled)
        const row = list.itemAtIndex(0)
        const rowButton = findChild(row, "arrl10ReviewRow")
        verify(!!rowButton && rowButton.enabled); mouseClick(rowButton)
        const review = findChild(panel, "arrl10ContactReview")
        tryCompare(review, "visible", true)
        const save = findChild(review, "arrl10ReviewSave")
        verify(!save.enabled)
        findChild(review, "arrl10ReviewOrigin").currentIndex = 1
        findChild(review, "arrl10ReviewIdentity").text = "K1AAA"
        verify(!save.enabled)
        findChild(review, "arrl10ReviewConfirmed").checked = true
        findChild(review, "arrl10ReviewOrigin").currentIndex = 4
        verify(!save.enabled, "DXCC must be explicitly verified")
        findChild(review, "arrl10ReviewDxcc").checked = true
        verify(save.enabled)
        findChild(review, "arrl10ReviewOrigin").currentIndex = 1
        verify(save.enabled); mouseClick(save)
        compare(Object.keys(panel.reviewedContacts).length, 1)
        compare(panel.reviewedContacts["1"].origin, "US")
        mouseClick(findChild(popup, "arrl10CalculateScore"))
        compare(act.lastReviews.length, 1); compare(panel.provisionalScore.score, 4)
        verify(findChild(popup, "arrl10ScoreMessage").text.indexOf("Not an official score") >= 0)
        verify(list.itemAtIndex(0).text.indexOf("candidate:") >= 0)
        mouseClick(findChild(list.itemAtIndex(0), "arrl10ReviewRow"))
        const excludeSave=findChild(review, "arrl10ExcludeSave")
        verify(!excludeSave.enabled)
        findChild(review, "arrl10ReviewExclude").checked=true
        verify(excludeSave.enabled); mouseClick(excludeSave)
        compare(panel.reviewedContacts["1"].action,"exclude")
        verify(!panel.provisionalScore.provisional)
        mouseClick(findChild(popup, "arrl10CalculateScore"))
        compare(panel.provisionalScore.score,0); compare(panel.provisionalScore.excluded,1)
        verify(list.itemAtIndex(0).text.indexOf("excluded by you") >= 0)
        mouseClick(findChild(list.itemAtIndex(0), "arrl10ReviewRow"))
        mouseClick(findChild(review, "arrl10RemoveReview"))
        compare(Object.keys(panel.reviewedContacts).length,0)
        verify(!panel.provisionalScore.provisional)
        fake.logChanged()
        compare(Object.keys(panel.reviewedContacts).length, 0)
        verify(!panel.provisionalScore.provisional)
        popup.close()
    }

    function test_openCurrentAndRejectStale() {
        const panel = createTemporaryObject(scorePanel, testCase)
        openSpy.target = panel; openSpy.clear(); act.rowCurrent = true
        mouseClick(findChild(panel, "arrl10PeriodOpen"))
        const popup = findChild(panel, "arrl10PeriodDialog")
        findChild(popup, "arrl10PeriodStart").text = "2026-12-12T00:00:00Z"
        mouseClick(findChild(popup, "arrl10PeriodRun"))
        const list = findChild(popup, "arrl10PeriodRows")
        mouseClick(list.itemAtIndex(0))
        compare(openSpy.count, 1); compare(openSpy.signalArguments[0][0], 1)
        mouseClick(findChild(panel, "arrl10PeriodOpen"))
        findChild(popup, "arrl10PeriodStart").text = "2026-12-12T00:00:00Z"
        mouseClick(findChild(popup, "arrl10PeriodRun"))
        act.rowCurrent = false
        mouseClick(list.itemAtIndex(1))
        compare(openSpy.count, 1)
        verify(panel.periodResult.error.indexOf("changed") >= 0)
        popup.close(); act.rowCurrent = true
    }

    function test_reviewAndInvalidateAB() {
        const panel = createTemporaryObject(scorePanel, testCase)
        verify(panel.reviewReason("duplicate_conflicting_multiplier").indexOf("different multipliers") >= 0)
        const openButton = findChild(panel, "arrl10PeriodOpen")
        verify(openButton.visible); mouseClick(openButton)
        const popup = findChild(panel, "arrl10PeriodDialog")
        tryCompare(popup, "visible", true)
        const input = findChild(popup, "arrl10PeriodStart")
        const run = findChild(popup, "arrl10PeriodRun")
        findChild(popup, "arrl10PeriodYear").text = "2026"
        mouseClick(findChild(popup, "arrl10SuggestPeriod"))
        compare(input.text, "2026-12-12T00:00:00Z")
        input.text = "invalid"; mouseClick(run)
        compare(panel.periodResult.error, "Invalid UTC")
        input.text = "2026-12-12T00:00:00Z"; mouseClick(run)
        compare(act.requestedStart, input.text)
        compare(panel.periodResult.inside, 1); compare(panel.periodResult.outside, 1)
        compare(findChild(popup, "arrl10PeriodRows").count, 3)
        verify(findChild(popup, "arrl10PeriodMessage").text.indexOf("Uncertain assignment: 1") >= 0)
        const uncertainRow = findChild(popup, "arrl10PeriodRows").itemAtIndex(2)
        verify(!!uncertainRow); verify(uncertainRow.text.indexOf("uncertain assignment") >= 0)
        input.text = "2026-12-19T00:00:00Z"
        verify(!!panel.periodResult.error, "A changed start must invalidate the review")
        compare(findChild(popup, "arrl10PeriodRows").count, 0)
        input.text = "2026-12-12T00:00:00Z"; mouseClick(run)
        fake.logChanged()
        verify(!!panel.periodResult.error, "A changed log must invalidate the review")
        verify(panel.periodResult.error.indexOf("changed") >= 0)
        compare(findChild(popup, "arrl10PeriodRows").count, 0)
        mouseClick(run); act.changed()
        verify(!!panel.periodResult.error, "A changed session must invalidate the review")
        compare(findChild(popup, "arrl10PeriodRows").count, 0)
        popup.close()
    }
}
