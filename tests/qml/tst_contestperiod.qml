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
        property bool scoringValid: false
        property var ruleSheetOverride: null
        property int geographyReview: 0
        property int duplicateReview: 0
        property int exchangeReview: 0
        property int eligibilityReview: 0
        property var exchangeReviewRows: []
        property string exchangeVersion: "1"
        property var duplicateReviewRows: []
        property string duplicateVersion: "1"
        property int scoreValue: 120
        property var geographyReviewRows: []
        property bool geographyRowCurrent: true
        property int staleReviewId: 0
        property string geographyVersion: "1"
        property string acceptanceError: ""
        property var acceptedRow: ({})
        property string requestedStart: ""
        property bool rowCurrent: true
        property bool operatingSnapshotCurrent: true
        property string firstStatus: "inside"
        property var lastReviews: []
        signal changed()
        function score() { return {valid: scoringValid, ruleSheetAvailable: ruleSheetOverride === null ? scoringValid : ruleSheetOverride, score: scoreValue, contestId: contestId, eligibilityReview: eligibilityReview, geographyReview: geographyReview, geographyReviewRows: geographyReviewRows, duplicateReview: duplicateReview, duplicateReviewRows: duplicateReviewRows, exchangeReview: exchangeReview, exchangeReviewRows: exchangeReviewRows} }
        function cabrilloDefaults() { return {contest:contestId,callsign:"K1ABC"} }
        function isGeographyReviewCurrent(row) { return geographyRowCurrent && row.id !== staleReviewId && (row.id === 42 || row.id === 43) }
        function duplicateReviewPage(offset, version) {
            if (version && version!==duplicateVersion) return {ok:false}
            return {ok:true,rows:duplicateReviewRows.slice(offset,offset+100),offset:offset,total:duplicateReviewRows.length,
                    hasMore:offset+100<duplicateReviewRows.length,version:duplicateVersion}
        }
        function exchangeReviewPage(offset, version) {
            if (version && version!==exchangeVersion) return {ok:false}
            return {ok:true,rows:exchangeReviewRows.slice(offset,offset+100),offset:offset,total:exchangeReviewRows.length,
                    hasMore:offset+100<exchangeReviewRows.length,version:exchangeVersion}
        }
        function acceptContestGeography(row, version) { acceptedRow=row; return version === geographyVersion ? acceptanceError : "changed" }
        function geographyReviewPage(offset, version) {
            if (version && version!==geographyVersion) return {ok:false}
            return {ok:true,rows:geographyReviewRows.slice(offset,offset+100),offset:offset,total:geographyReviewRows.length,
                    hasMore:offset+100<geographyReviewRows.length,version:geographyVersion}
        }
        function arrl10SuggestedStart(year) { return year === 2026 ? "2026-12-12T00:00:00Z" : "" }
        function isArrl10PeriodRowCurrent(row, preview) { return rowCurrent && !!row.id && !!preview.rows }
        function arrl10OperatingReview(preview, intervals, complete) {
            if (!complete || !preview.rows || !operatingSnapshotCurrent) return {error: "Invalid declaration"}
            return {provisional:true,declaredMilliseconds:3600000,countedMilliseconds:4200000,shortBreaks:1,overLimit:false,
                    conflicts:[{id:1,call:"K1AAA",timeUtc:"2026-12-12T12:00:00Z",reason:"ends_outside"}],unknown:1,
                    durationUnknown:1,durationReviews:[{id:2,call:"K1BBB",timeUtc:"2026-12-12T12:00:00Z",reason:"end_missing"}],
                    uncertainRows:[{id:3,call:"K1CCC",timeUtc:"2026-12-12T12:00:00Z",reason:"assignment_uncertain"}]}
        }
        function arrl10ReviewedScoreForMode(preview, reviews, mode) {
            lastReviews = reviews
            const included=reviews.filter(r => r.action !== "exclude").length
            const excluded=reviews.length-included
            return {provisional: true, modeCategory: mode, points: included ? 4 : 0, multipliers: included ? 1 : 0,
                score: included ? 4 : 0, usable: included, review: 3-reviews.length, excluded: excluded, duplicates: 0,
                decisions: [{id:1,status:included ? "usable" : excluded ? "excluded" : "review",points:included ? 4 : 0,multiplier:"CW:US:CT",reason:excluded ? "operator_excluded" : "location_unreviewed"}]}
        }
        function arrl10SessionPeriodPreview(start) {
            requestedStart = start
            if (start !== "2026-12-12T00:00:00Z") return {error: "Invalid UTC"}
            return {inside: 1, outside: 1, review: 0, uncertain: 1, rows: [
                {id: 1, call: "K1AAA", timeUtc: "2026-12-12T00:00:00Z", status: firstStatus, band:"10m", mode:"CW", frequency:"28.025", receiveFrequency:"145.900000", report:"5NN", exchange:"ATT", dxcc:248},
                {id: 2, call: "K1BBB", timeUtc: "2026-12-14T00:00:00Z", status: "outside"},
                {id: 3, call: "K1CCC", timeUtc: "2026-12-13T00:00:00Z", status: "assignment_uncertain"}]}
        }
    }
    Component { id: scorePanel; ContestScorePanel { width: 450; height: 400 } }
    Component { id: submitDialog; ContestSubmitDialog {} }

    function test_arrl10UnavailableExportIsExplained() {
        act.contestId="ARRL-10"; act.scoringValid=false
        const dialog=createTemporaryObject(submitDialog,testCase); dialog.openDialog(); tryCompare(dialog,"visible",true)
        const warning=findChild(dialog,"arrl10ExportUnavailable"), button=findChild(dialog,"contestWriteCabrillo")
        verify(warning); verify(warning.visible); verify(button); verify(!button.enabled)
        act.contestId="UNSUPPORTED"; act.changed(); tryCompare(warning,"visible",true); verify(!button.enabled)
        act.contestId="CQ-WW-CW"; act.scoringValid=true; act.changed(); tryCompare(warning,"visible",false); tryCompare(button,"enabled",true)
        act.scoringValid=false; act.ruleSheetOverride=true; act.changed(); tryCompare(warning,"visible",false); verify(button.enabled)
        dialog.close(); act.contestId="ARRL-10"; act.scoringValid=false; act.ruleSheetOverride=null
    }

    function test_ari4080EligibilityWarning() {
        act.scoringValid=true; act.contestId="ARI-40-80"
        const dialog=createTemporaryObject(submitDialog,testCase); dialog.openDialog()
        tryCompare(dialog,"visible",true)
        const warning=findChild(dialog,"contestSubmitAriEligibilityWarning")
        verify(warning); verify(warning.visible)
        verify(warning.text.indexOf("location")>=0)
        act.contestId="CQ-WW-CW"; act.changed(); tryCompare(warning,"visible",false)
        dialog.close(); act.contestId="ARRL-10"; act.scoringValid=false
    }

    function test_submitOmitsIncompleteScore() {
        act.scoringValid=true; act.geographyReview=1; act.scoreValue=120
        const dialog=createTemporaryObject(submitDialog,testCase); dialog.openDialog()
        tryCompare(dialog,"visible",true)
        const warning=findChild(dialog,"contestSubmitGeographyWarning"); verify(warning.visible)
        compare(dialog.submissionInfo().claimedScore,0)
        act.geographyReview=0; act.changed(); tryCompare(warning,"visible",false)
        compare(dialog.submissionInfo().claimedScore,120)
        act.scoringValid=false; compare(dialog.submissionInfo().claimedScore,0)
        dialog.close(); act.geographyReview=0
    }
    function test_missingExchangeRequiresReview() {
        act.scoringValid=true; act.contestId="CQ-WW-CW"; act.exchangeReview=1
        act.exchangeReviewRows=[{call:"K1AAA",band:"20m",id:7}]
        const panel=createTemporaryObject(scorePanel,testCase)
        const warning=findChild(panel,"contestExchangeReview"); verify(warning.visible); verify(warning.text.indexOf("K1AAA 20m #7")>=0)
        const dialog=createTemporaryObject(submitDialog,testCase); dialog.openDialog(); tryCompare(dialog,"visible",true)
        verify(findChild(dialog,"contestSubmitExchangeWarning").visible); compare(dialog.submissionInfo().claimedScore,0)
        act.exchangeReview=0; act.changed(); tryCompare(warning,"visible",false); compare(dialog.submissionInfo().claimedScore,120)
        dialog.close(); act.exchangeReviewRows=[]; act.contestId="ARRL-10"; act.scoringValid=false
    }
    function test_submitEligibilityReviewOmitsScore() {
        act.scoringValid=true; act.contestId="CQ-WW-CW"; act.eligibilityReview=1
        const dialog=createTemporaryObject(submitDialog,testCase); dialog.openDialog(); tryCompare(dialog,"visible",true)
        const warning=findChild(dialog,"contestSubmitEligibilityWarning"); verify(warning); verify(warning.visible)
        compare(dialog.submissionInfo().claimedScore,0)
        act.eligibilityReview=0; act.changed(); tryCompare(warning,"visible",false)
        compare(dialog.submissionInfo().claimedScore,120)
        dialog.close(); act.contestId="ARRL-10"; act.scoringValid=false
    }
    function test_rttySubmissionCollectsReviewedSentExchange() {
        act.scoringValid=true; act.contestId="CQ-WW-RTTY"
        const dialog=createTemporaryObject(submitDialog,testCase); dialog.openDialog(); tryCompare(dialog,"visible",true)
        const location=findChild(dialog,"rttyExportLocation"); const exchange=findChild(dialog,"rttyExportExchange")
        verify(location.visible); verify(exchange.visible); location.text=" dx "; exchange.text="15 dx"
        compare(dialog.submissionInfo().location,"DX"); compare(dialog.submissionInfo().rttySentExchange,"15 DX")
        act.contestId="CQ-WW-CW"; act.changed(); tryCompare(location,"visible",false)
        dialog.close(); act.contestId="ARRL-10"; act.scoringValid=false
    }
    function test_exchangeReviewPagesAndStaleRows() {
        act.scoringValid=true; act.exchangeReview=101; act.exchangeVersion="1"
        const rows=[]; for (let i=0;i<101;++i) rows.push({id:42,uuid:"u",revision:1,call:"K1ABC",band:"20m"})
        act.exchangeReviewRows=rows
        const panel=createTemporaryObject(scorePanel,testCase)
        findChild(panel,"contestExchangeReviewOpen").clicked(); const dialog=findChild(panel,"contestExchangeDialog"); tryCompare(dialog,"visible",true)
        const list=findChild(dialog,"contestExchangeRows"); compare(list.count,100)
        findChild(dialog,"contestExchangeNext").clicked(); compare(list.count,1)
        act.exchangeVersion="2"; findChild(dialog,"contestExchangePrevious").clicked(); verify(panel.exchangeStale)
        dialog.close(); act.exchangeReview=0; act.exchangeReviewRows=[]; act.exchangeVersion="1"; act.scoringValid=false
    }
    function test_conflictingDuplicateRequiresReview() {
        act.scoringValid=true; act.contestId="ARI-40-80"; act.duplicateReview=1
        act.duplicateReviewRows=[{call:"IK2ABC",band:"40m",mode:"CW",firstId:1,otherId:2,firstExchange:"MI",otherExchange:"RM"}]
        const panel=createTemporaryObject(scorePanel,testCase)
        const warning=findChild(panel,"contestDuplicateReview"); verify(warning.visible); verify(warning.text.indexOf("IK2ABC 40m CW #1/#2 (MI/RM)")>=0)
        const dialog=createTemporaryObject(submitDialog,testCase); dialog.openDialog(); tryCompare(dialog,"visible",true)
        verify(findChild(dialog,"contestSubmitDuplicateWarning").visible); compare(dialog.submissionInfo().claimedScore,0)
        act.duplicateReview=0; act.changed(); tryCompare(warning,"visible",false); compare(dialog.submissionInfo().claimedScore,120)
        dialog.close(); act.duplicateReviewRows=[]; act.contestId="ARRL-10"; act.scoringValid=false
    }
    function test_duplicateReviewPagesAndStaleRows() {
        act.scoringValid=true; act.duplicateReview=101; act.duplicateVersion="1"; act.geographyRowCurrent=true
        const rows=[]; for (let i=0;i<101;++i) rows.push({call:"IK2ABC",band:"40m",mode:"CW",firstId:42,firstUuid:"u",firstRevision:1,otherId:43,otherUuid:"v",otherRevision:1,firstExchange:"MI",otherExchange:"RM"})
        act.duplicateReviewRows=rows
        const panel=createTemporaryObject(scorePanel,testCase); openSpy.target=panel; openSpy.clear()
        mouseClick(findChild(panel,"contestDuplicateReviewOpen")); const dialog=findChild(panel,"contestDuplicateDialog"); tryCompare(dialog,"visible",true)
        const list=findChild(dialog,"contestDuplicateRows"); compare(list.count,100)
        mouseClick(findChild(dialog,"contestDuplicateNext")); compare(list.count,1)
        act.duplicateVersion="2"; const other=findChild(list.itemAtIndex(0),"contestDuplicateOther"); verify(other); mouseClick(other)
        compare(openSpy.count,0); verify(findChild(dialog,"contestDuplicateError").text.indexOf("changed")>=0)
        dialog.close(); act.duplicateReview=0; act.duplicateReviewRows=[]; act.duplicateVersion="1"; act.scoringValid=false
    }
    function test_duplicateReviewOpensBothCurrentQsos() {
        act.scoringValid=true; act.duplicateReview=1; act.duplicateVersion="1"; act.geographyRowCurrent=true; act.staleReviewId=0
        act.duplicateReviewRows=[{call:"IK2ABC",band:"40m",mode:"CW",firstId:42,firstUuid:"u",firstRevision:1,otherId:43,otherUuid:"v",otherRevision:1,firstExchange:"MI",otherExchange:"RM"}]
        const panel=createTemporaryObject(scorePanel,testCase); openSpy.target=panel; openSpy.clear()
        mouseClick(findChild(panel,"contestDuplicateReviewOpen")); const dialog=findChild(panel,"contestDuplicateDialog"); tryCompare(dialog,"visible",true)
        let list=findChild(dialog,"contestDuplicateRows"); tryVerify(function() { return list.itemAtIndex(0)!==null })
        act.staleReviewId=43; mouseClick(findChild(list.itemAtIndex(0),"contestDuplicateFirst")); compare(openSpy.count,0)
        verify(findChild(dialog,"contestDuplicateError").text.indexOf("changed")>=0)
        dialog.close(); act.staleReviewId=0; mouseClick(findChild(panel,"contestDuplicateReviewOpen")); tryCompare(dialog,"visible",true)
        list=findChild(dialog,"contestDuplicateRows"); tryVerify(function() { return list.itemAtIndex(0)!==null })
        mouseClick(findChild(list.itemAtIndex(0),"contestDuplicateFirst")); compare(openSpy.count,1); compare(openSpy.signalArguments[0][0],42)
        mouseClick(findChild(panel,"contestDuplicateReviewOpen")); tryCompare(dialog,"visible",true)
        list=findChild(dialog,"contestDuplicateRows"); tryVerify(function() { return list.itemAtIndex(0)!==null })
        mouseClick(findChild(list.itemAtIndex(0),"contestDuplicateOther")); compare(openSpy.count,2); compare(openSpy.signalArguments[1][0],43)
        act.duplicateReview=0; act.duplicateReviewRows=[]; act.scoringValid=false
    }

    function test_unknownGeographyWarning() {
        act.scoringValid = true; act.geographyReview = 1
        const panel = createTemporaryObject(scorePanel, testCase)
        const warning = findChild(panel, "contestGeographyReview")
        verify(warning.visible)
        verify(warning.text.indexOf("1 QSO need country, continent or zone review") >= 0)
        act.geographyReview = 0; act.changed()
        tryCompare(warning, "visible", false)
        act.scoringValid = false
    }
    SignalSpy { id: openSpy; signalName: "openQso" }

    function test_geographyReviewOpensOnlyCurrentQso() {
        act.scoringValid=true; act.geographyReview=1; act.geographyReviewRows=[{id:42,uuid:"u",revision:1,call:"K1ABC",band:"20m",conflict:true,recordedContinent:"EU",lookupContinent:"NA"}]
        const panel=createTemporaryObject(scorePanel,testCase); openSpy.target=panel; openSpy.clear()
        mouseClick(findChild(panel,"contestGeographyReviewOpen")); const dialog=findChild(panel,"contestGeographyDialog"); tryCompare(dialog,"visible",true)
        const list=findChild(dialog,"contestGeographyRows"); tryVerify(function() { return list.itemAtIndex(0)!==null })
        verify(list.itemAtIndex(0).rowText.indexOf("saved continent: EU; lookup: NA") >= 0)
        act.geographyRowCurrent=false; mouseClick(findChild(list.itemAtIndex(0),"contestGeographyOpenQso"))
        compare(openSpy.count,0); verify(findChild(dialog,"contestGeographyError").text.indexOf("changed")>=0)
        act.geographyRowCurrent=true; mouseClick(findChild(list.itemAtIndex(0),"contestGeographyOpenQso"))
        compare(openSpy.count,1); compare(openSpy.signalArguments[0][0],42)
        act.geographyReview=0; act.geographyReviewRows=[]; act.scoringValid=false
    }

    function test_geographyReviewPagesAndDetectsRecalculation() {
        act.scoringValid=true; act.geographyReview=101; act.geographyVersion="1"
        let rows=[]; for (let i=0;i<101;++i) rows.push({id:i+1,uuid:"u"+i,revision:1,call:"K"+i,band:"20m",conflict:true})
        act.geographyReviewRows=rows
        const panel=createTemporaryObject(scorePanel,testCase); mouseClick(findChild(panel,"contestGeographyReviewOpen"))
        const dialog=findChild(panel,"contestGeographyDialog"); tryCompare(dialog,"visible",true)
        const list=findChild(dialog,"contestGeographyRows"); compare(list.count,100)
        const next=findChild(dialog,"contestGeographyNext"); verify(next.enabled); wait(150); mouseClick(next); tryCompare(list,"count",1)
        tryVerify(function() { return list.itemAtIndex(0)!==null && list.itemAtIndex(0).rowText.indexOf("K100")>=0 })
        act.geographyVersion="2"; mouseClick(findChild(dialog,"contestGeographyPrevious"))
        verify(findChild(dialog,"contestGeographyError").text.indexOf("changed")>=0)
        verify(!findChild(dialog,"contestGeographyPrevious").enabled)
        dialog.close(); act.geographyReview=0; act.geographyReviewRows=[]; act.scoringValid=false
    }

    function test_geographyAcceptanceRequiresConfirmationAndReportsStale() {
        act.scoringValid=true; act.geographyReview=1; act.geographyVersion="1"; act.acceptanceError="changed"
        act.acceptedRow=({}); act.geographyReviewRows=[{id:42,uuid:"u",revision:1,call:"K1ABC",band:"20m",conflict:true,recordedContinent:"EU",lookupContinent:"NA"}]
        const panel=createTemporaryObject(scorePanel,testCase); mouseClick(findChild(panel,"contestGeographyReviewOpen"))
        const dialog=findChild(panel,"contestGeographyDialog"); tryCompare(dialog,"visible",true)
        const list=findChild(dialog,"contestGeographyRows"); tryVerify(function() { return list.itemAtIndex(0)!==null })
        wait(150); mouseClick(findChild(list.itemAtIndex(0),"contestGeographyUseSaved"))
        const confirm=findChild(panel,"contestGeographyAcceptDialog"); tryCompare(confirm,"visible",true)
        verify(!act.acceptedRow.id); wait(150); mouseClick(findChild(confirm,"contestGeographyAccept"))
        compare(act.acceptedRow.id,42); tryCompare(confirm,"visible",false)
        verify(findChild(dialog,"contestGeographyError").text.indexOf("changed")>=0)
        act.acceptanceError=""; mouseClick(findChild(list.itemAtIndex(0),"contestGeographyUseSaved")); tryCompare(confirm,"visible",true)
        wait(150); mouseClick(findChild(confirm,"contestGeographyAccept")); tryCompare(dialog,"visible",false)
        act.geographyReview=0; act.geographyReviewRows=[]; act.scoringValid=false
    }

    function test_propagationReasonsDistinguishExclusionAndReview() {
        const panel = createTemporaryObject(scorePanel, testCase)
        verify(panel.decisionText({status:"excluded",reason:"relayed_contact"}).indexOf("repeater or gateway") >= 0)
        verify(panel.decisionText({status:"review",reason:"internet_path_requires_review"}).indexOf("remote control") >= 0)
        verify(panel.decisionText({status:"review",reason:"propagation_requires_review"}).indexOf("unrecognised propagation") >= 0)
        verify(panel.decisionText({status:"usable",points:4,multiplier:"CT"}).indexOf("4 points") >= 0)
    }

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
        verify(findChild(dialog,"arrl10RecordedPropagation").text.indexOf("145.900000 MHz") >= 0)
        verify(panel.decisionText({status:"review",reason:"invalid_receive_frequency"}).indexOf("receive frequency invalid") >= 0)
        dialog.close(); popup.close()
    }

    function test_recordedEndReviewReasonsAreVisible() {
        const panel = createTemporaryObject(scorePanel, testCase)
        mouseClick(findChild(panel,"arrl10PeriodOpen"))
        const popup=findChild(panel,"arrl10PeriodDialog")
        findChild(popup,"arrl10PeriodStart").text="2026-12-12T00:00:00Z"
        mouseClick(findChild(popup,"arrl10PeriodRun"))
        const list=findChild(popup,"arrl10PeriodRows")
        tryVerify(function() { return list.itemAtIndex(0) !== null })
        panel.provisionalScore={decisions:[{id:1,status:"review",reason:"end_outside_contest_period"}]}
        tryVerify(function() { return list.itemAtIndex(0).text.indexOf("QSO end is at or beyond contest end") >= 0 })
        panel.provisionalScore={decisions:[{id:1,status:"review",reason:"end_time_invalid"}]}
        tryVerify(function() { return list.itemAtIndex(0).text.indexOf("recorded QSO end time is invalid") >= 0 })
        panel.provisionalScore={decisions:[{id:1,status:"usable",points:4,multiplier:"CT"}]}
        tryVerify(function() { return list.itemAtIndex(0).text.indexOf("4 points") >= 0 })
        popup.close()
    }

    function test_contestStartBoundaryCanBeReviewed() {
        act.firstStatus="period_boundary"
        const panel=createTemporaryObject(scorePanel,testCase)
        mouseClick(findChild(panel,"arrl10PeriodOpen")); const popup=findChild(panel,"arrl10PeriodDialog")
        findChild(popup,"arrl10PeriodStart").text="2026-12-12T00:00:00Z"
        mouseClick(findChild(popup,"arrl10PeriodRun")); const list=findChild(popup,"arrl10PeriodRows")
        tryVerify(function() { return list.itemAtIndex(0)!==null })
        verify(list.itemAtIndex(0).text.indexOf("crosses contest start")>=0)
        verify(findChild(list.itemAtIndex(0),"arrl10ReviewRow").enabled)
        panel.provisionalScore={decisions:[{id:1,status:"review",reason:"crosses_period_start"}]}
        tryVerify(function() { return list.itemAtIndex(0).text.indexOf("QSO crosses contest start; review timing")>=0 })
        popup.close(); act.firstStatus="inside"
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
        verify(findChild(popup, "arrl10ScoreMessage").text.indexOf("MIXED") >= 0)
        findChild(popup, "arrl10ScoreMode").currentIndex=1; verify(!panel.provisionalScore.provisional)
        mouseClick(findChild(popup, "arrl10CalculateScore")); compare(panel.provisionalScore.modeCategory,"CW")
        findChild(popup, "arrl10ScoreMode").currentIndex=2; verify(!panel.provisionalScore.provisional)
        mouseClick(findChild(popup, "arrl10CalculateScore")); compare(panel.provisionalScore.modeCategory,"PH")
        verify(panel.reviewReason("outside_category_mode").indexOf("category") >= 0)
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
