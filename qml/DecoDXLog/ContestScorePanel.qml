// DecoDXLog — punteggio e moltiplicatori del contest, in un pannello suo.
//
// Punti, moltiplicatori e totale secondo il regolamento della gara, e sotto la
// riga delle bande: nei contest i moltiplicatori si contano per banda, e sapere
// dove mancano e' quello che dice dove andare.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Decodium.UI

GlassPanel {
    id: root

    property int revision: 0
    readonly property var act: decolog.activation
    readonly property var scoring: { revision; return act.score() }
    property string band: ""
    property var periodResult: ({})
    property var reviewedContacts: ({})
    property var provisionalScore: ({})
    property var selectedReview: ({})
    property var operatingResult: ({})
    property var geographyPage: ({rows:[],offset:0,total:0,hasMore:false,version:""})
    property bool geographyStale: false
    property var duplicatePage: ({rows:[],offset:0,total:0,hasMore:false,version:""})
    property bool duplicateStale: false
    property var exchangePage: ({rows:[],offset:0,total:0,hasMore:false,version:""})
    property bool exchangeStale: false
    property var eligibilityPage: ({rows:[],offset:0,total:0,hasMore:false,version:""})
    property bool eligibilityStale: false
    function loadEligibilityPage(offset, version) {
        const page=root.act.eligibilityReviewPage(offset,version)
        if (!page.ok) { eligibilityStale=true; eligibilityError.text=qsTr("The contest score changed. Reopen this list to refresh it."); return }
        eligibilityPage=page; eligibilityStale=false; eligibilityError.text=""
    }
    function openEligibilityQso(row) {
        if (root.eligibilityStale || !root.act.eligibilityReviewPage(root.eligibilityPage.offset,root.eligibilityPage.version).ok || !root.act.isGeographyReviewCurrent(row)) {
            root.eligibilityStale=true; eligibilityError.text=qsTr("The QSO or session changed. Refresh the contest score."); return
        }
        eligibilityDialog.close(); root.openQso(row.id)
    }
    function probeEligibilityPages() {
        root.loadEligibilityPage(0,"")
        const first=(root.eligibilityPage.rows || []).length, version=root.eligibilityPage.version
        root.loadEligibilityPage(100,version)
        console.warn("PROBE eligibilityPages first=" + first + " second=" + (root.eligibilityPage.rows || []).length + " total=" + root.eligibilityPage.total + " stale=" + root.eligibilityStale)
    }
    function loadExchangePage(offset, version) {
        const page=root.act.exchangeReviewPage(offset,version)
        if (!page.ok) { exchangeStale=true; exchangeError.text=qsTr("The contest score changed. Reopen this list to refresh it."); return }
        exchangePage=page; exchangeStale=false; exchangeError.text=""
    }
    function openExchangeQso(row) {
        if (root.exchangeStale || !root.act.exchangeReviewPage(root.exchangePage.offset,root.exchangePage.version).ok || !root.act.isGeographyReviewCurrent(row)) {
            root.exchangeStale=true; exchangeError.text=qsTr("The QSO or session changed. Refresh the contest score."); return
        }
        exchangeDialog.close(); root.openQso(row.id)
    }
    function loadDuplicatePage(offset, version) {
        const page=root.act.duplicateReviewPage(offset,version)
        if (!page.ok) { duplicateStale=true; duplicateError.text=qsTr("The contest score changed. Reopen this list to refresh it."); return }
        duplicatePage=page; duplicateStale=false; duplicateError.text=""
    }
    function openDuplicateQso(row, first) {
        const item={id:first ? row.firstId : row.otherId, uuid:first ? row.firstUuid : row.otherUuid,
                    revision:first ? row.firstRevision : row.otherRevision}
        const counterpart={id:first ? row.otherId : row.firstId, uuid:first ? row.otherUuid : row.firstUuid,
                           revision:first ? row.otherRevision : row.firstRevision}
        if (root.duplicateStale || !root.act.duplicateReviewPage(root.duplicatePage.offset,root.duplicatePage.version).ok ||
            !root.act.isGeographyReviewCurrent(item) || !root.act.isGeographyReviewCurrent(counterpart)) {
            root.duplicateStale=true; duplicateError.text=qsTr("The QSO or session changed. Refresh the contest score."); return
        }
        duplicateDialog.close(); root.openQso(item.id)
    }
    function probeDuplicateReview() {
        console.warn("PROBE duplicateReview count=" + Number(root.scoring.duplicateReview || 0) + " visible=" + contestDuplicateReview.visible + " text=" + contestDuplicateReview.text)
    }
    property var geographyAcceptance: ({})
    function loadGeographyPage(offset, version) {
        const page=root.act.geographyReviewPage(offset,version)
        if (!page.ok) { geographyStale=true; geographyError.text=qsTr("The contest score changed. Reopen this list to refresh it."); return }
        geographyPage=page; geographyStale=false; geographyError.text=""
    }
    function clearReviews() {
        reviewedContacts = ({}); provisionalScore = ({}); selectedReview = ({}); operatingResult = ({})
        operatingIntervals.text = ""; operatingComplete.checked = false
    }
    function invalidateOperatingReview() {
        operatingDialog.close()
        clearReviews()
        periodResult = ({error: qsTr("The QSO or log changed. Run the review again.")})
    }
    function decisionFor(id) {
        const decisions=provisionalScore.decisions || []
        for (let i=0;i<decisions.length;++i) if (String(decisions[i].id) === String(id)) return decisions[i]
        return null
    }
    function reviewReason(reason) {
        switch (reason) {
        case "missing_call": return qsTr("callsign missing")
        case "missing_band": return qsTr("band missing")
        case "wrong_band": return qsTr("not on 10 metres")
        case "missing_mode": return qsTr("mode missing")
        case "unsupported_mode": return qsTr("mode not eligible")
        case "missing_signal_report": return qsTr("received report missing")
        case "signal_report_needs_review": return qsTr("received report needs review")
        case "invalid_frequency": return qsTr("frequency invalid")
        case "missing_frequency": return qsTr("frequency missing")
        case "frequency_outside_band": return qsTr("frequency outside 10 metres")
        case "cw_above_limit": return qsTr("CW frequency outside contest limit")
        case "cross_band": return qsTr("cross-band contact")
        case "invalid_receive_frequency": return qsTr("receive frequency invalid; review the contact")
        case "relayed_contact": return qsTr("contact through a repeater or gateway")
        case "internet_path_requires_review": return qsTr("internet-assisted path requires review; remote control alone may be permitted")
        case "propagation_requires_review": return qsTr("unrecognised propagation requires review")
        case "satellite_requires_rule_review": return qsTr("satellite contact requires rule review")
        case "location_unreviewed": return qsTr("station origin not reviewed")
        case "invalid_serial": return qsTr("received serial invalid")
        case "dxcc_unverified_or_conflicting": return qsTr("DXCC not verified or conflicts with origin")
        case "invalid_exchange": return qsTr("received exchange invalid")
        case "period_unreviewed": return qsTr("contest period not reviewed")
        case "time_unavailable": return qsTr("QSO time unavailable")
        case "outside_contest_period": return qsTr("outside contest period")
        case "crosses_period_start": return qsTr("QSO crosses contest start; review timing")
        case "end_time_invalid": return qsTr("recorded QSO end time is invalid")
        case "end_outside_contest_period": return qsTr("QSO end is at or beyond contest end; review timing")
        case "identity_unreviewed": return qsTr("contest-call identity not reviewed")
        case "duplicate_conflicting_multiplier": return qsTr("duplicate contacts have different multipliers; review both")
        case "operator_excluded": return qsTr("excluded by operator from this preview")
        case "outside_category_mode": return qsTr("outside the selected mode category")
        default: return qsTr("needs review")
        }
    }
    function decisionText(decision) {
        if (!decision) return ""
        if (decision.status === "usable") return qsTr("candidate: %1 points, %2").arg(decision.points).arg(decision.multiplier)
        if (decision.status === "duplicate") return qsTr("duplicate candidate")
        if (decision.status === "excluded") return qsTr("excluded: %1").arg(reviewReason(decision.reason))
        return qsTr("check: %1").arg(reviewReason(decision.reason))
    }
    function invalidatePeriodReview() {
        if (periodResult.rows !== undefined) {
            periodResult = ({error: qsTr("The log or session changed. Run the review again.")})
            clearReviews()
        }
    }
    function probeUnsupportedContest() {
        console.warn("PROBE contestUnsupported valid=" + root.scoring.valid + " warning=" + unsupportedRules.visible + " text=" + unsupportedRules.text)
    }

    Connections {
        target: decolog
        function onLogChanged() { root.revision++; geographyDialog.close(); duplicateDialog.close(); exchangeDialog.close(); root.invalidatePeriodReview() }
    }
    Connections {
        target: decolog.activation
        function onChanged() { root.revision++; root.invalidatePeriodReview() }
    }

    // Cabrillo e ADIF stanno nella finestra unica del contest: di qui ci si
    // arriva, invece di tenersi aperta anche quella per due pulsanti.
    signal contestRequested()
    signal openQso(var id)

    title: qsTr("Score")
    dotColor: root.scoring.valid ? Theme.accentColor : Theme.textSecondary

    Popup {
        id: operatingDialog; objectName: "arrl10OperatingDialog"
        parent: Overlay.overlay; anchors.centerIn: parent
        width: Math.min(650, parent ? parent.width - 20 : 650)
        height: Math.min(520, parent ? parent.height - 20 : 520)
        modal: true; focus: true; padding: 12; closePolicy: Popup.CloseOnEscape
        background: Rectangle { color: Theme.panelColor; border.color: Theme.glassBorder; radius: 6 }
        contentItem: ColumnLayout {
            spacing: 8
            Text { text: qsTr("Declared operating time"); color: Theme.textPrimary; font.bold: true }
            Text { Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.textSecondary; font.pixelSize: 11
                text: qsTr("Enter every operating interval within the contest period, one UTC start/end pair per line. Silence between logged QSO does not establish an off period. Times and completeness are your declaration.") }
            ScrollView {
                Layout.fillWidth: true; Layout.preferredHeight: 110; clip: true
                TextArea { id: operatingIntervals; objectName: "arrl10OperatingIntervals"; wrapMode: TextEdit.NoWrap
                    color: Theme.textPrimary; selectByMouse: true
                    placeholderText: "2026-12-12T00:00:00Z / 2026-12-12T12:00:00Z"
                    onTextChanged: { root.operatingResult=({}); if (operatingComplete) operatingComplete.checked=false }
                    background: Rectangle { color: Theme.bgDeep; border.color: Theme.borderSoft; radius: 4 }
                }
            }
            CheckBox { id: operatingComplete; objectName: "arrl10OperatingComplete"
                text: qsTr("I included all operating intervals for this period")
                onCheckedChanged: root.operatingResult=({}) }
            RowLayout {
                Layout.fillWidth: true
                GlassButton { objectName: "arrl10OperatingRun"; text: qsTr("Check declared time"); enabled: operatingComplete.checked
                    onClicked: root.operatingResult=root.act.arrl10OperatingReview(root.periodResult,operatingIntervals.text,operatingComplete.checked) }
                Item { Layout.fillWidth: true }
            }
            Text { objectName: "arrl10OperatingMessage"; Layout.fillWidth: true; wrapMode: Text.Wrap
                color: root.operatingResult.error || root.operatingResult.overLimit || (root.operatingResult.shortBreaks || 0)>0 || (root.operatingResult.conflicts || []).length>0 ? Theme.errorColor : Theme.textSecondary
                text: root.operatingResult.error || (root.operatingResult.provisional
                    ? qsTr("Declared: %1 h · Counted including short breaks: %2 h · Over 36 h: %3 · Breaks under 30 min: %4 · QSO outside declared intervals: %5 · Uncertain QSO: %6 · Duration needs review: %7. Verify the declaration and rules.")
                        .arg((root.operatingResult.declaredMilliseconds/3600000).toFixed(3)).arg((root.operatingResult.countedMilliseconds/3600000).toFixed(3)).arg(root.operatingResult.overLimit ? qsTr("yes") : qsTr("no"))
                        .arg(root.operatingResult.shortBreaks).arg(root.operatingResult.conflicts.length).arg(root.operatingResult.unknown).arg(root.operatingResult.durationUnknown)
                    : qsTr("No declaration checked yet.")) }
            ListView {
                objectName: "arrl10OperatingRows"
                Layout.fillWidth: true; Layout.fillHeight: true; clip: true; model: (root.operatingResult.conflicts || []).concat(root.operatingResult.durationReviews || [], root.operatingResult.uncertainRows || [])
                ScrollBar.vertical: PanelScrollBar {}
                delegate: Item {
                    required property var modelData
                    width: ListView.view.width; height: 30
                    Text { anchors.fill: parent; verticalAlignment: Text.AlignVCenter; elide: Text.ElideRight; color: Theme.textPrimary
                        text: (modelData.call || "—") + " · " + (modelData.timeUtc || "—") + " · " + (modelData.reason === "crosses_period_start" ? qsTr("Begins before contest; ends after start") : modelData.reason === "ends_outside" ? qsTr("Ends outside operation") : modelData.reason === "start_outside" ? qsTr("Starts outside operation") : modelData.reason === "end_invalid" ? qsTr("Invalid end time") : modelData.reason === "zero_duration" ? qsTr("Start and end are identical") : modelData.reason === "assignment_uncertain" ? qsTr("Uncertain session assignment") : modelData.reason === "time_unavailable" ? qsTr("Start time unavailable") : qsTr("End time unavailable"))
                        ToolTip.visible: operatingRowMouse.containsMouse; ToolTip.text: text
                    }
                    MouseArea {
                        id: operatingRowMouse; objectName: "arrl10OperatingRowOpen"; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            const rows = root.periodResult.rows || []
                            const row = rows.find(r => String(r.id) === String(modelData.id))
                            if (!row || !root.act.isArrl10PeriodRowCurrent(row, root.periodResult)) {
                                root.invalidateOperatingReview(); return
                            }
                            const id = row.id
                            operatingDialog.close(); periodDialog.close(); root.openQso(id)
                        }
                    }
                }
            }
            GlassButton { Layout.alignment: Qt.AlignRight; text: qsTr("Close"); onClicked: operatingDialog.close() }
        }
    }

    Popup {
        id: contactReviewDialog; objectName: "arrl10ContactReview"
        parent: Overlay.overlay; anchors.centerIn: parent
        width: Math.min(580, parent ? parent.width - 20 : 580)
        height: Math.min(540, parent ? parent.height - 20 : 540)
        modal: true; focus: true; padding: 12; closePolicy: Popup.CloseOnEscape
        background: Rectangle { color: Theme.panelColor; border.color: Theme.glassBorder; radius: 6 }
        contentItem: ColumnLayout {
            spacing: 8
            Text { text: qsTr("Review QSO: %1").arg(root.selectedReview.call || "—"); color: Theme.textPrimary; font.bold: true }
            Text { objectName: "arrl10RecordedFields"; Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.textSecondary
                text: qsTr("Recorded: %1 · %2 · %3 MHz · report %4 · exchange %5 · DXCC %6")
                    .arg(root.selectedReview.band || "—").arg(root.selectedReview.mode || "—")
                    .arg(root.selectedReview.frequency || "—").arg(root.selectedReview.report || "—")
                    .arg(root.selectedReview.exchange || "—").arg(root.selectedReview.dxcc || "—") }
            Text { objectName: "arrl10RecordedPropagation"; Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.textSecondary
                text: qsTr("Propagation: %1 · satellite: %2 · receive band: %3 · receive frequency: %4 MHz")
                    .arg(root.selectedReview.propagationMode || "—").arg(root.selectedReview.satelliteName || "—")
                    .arg(root.selectedReview.receiveBand || "—").arg(root.selectedReview.receiveFrequency || "—") }
            Text { Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.textSecondary; font.pixelSize: 11
                text: qsTr("Review the station's actual operating location and its contest-call identity. These are your assertions, not automatic verification. Edit the QSO separately if recorded data is wrong.") }
            StyledComboBox { id: reviewOrigin; objectName: "arrl10ReviewOrigin"; Layout.fillWidth: true
                model: [qsTr("Select station origin…"), qsTr("United States (including Alaska and Hawaii)"), qsTr("Canada"), qsTr("Mexico"), qsTr("Other DX entity"), qsTr("Maritime mobile")]
            }
            StyledTextField { id: reviewIdentity; objectName: "arrl10ReviewIdentity"; Layout.fillWidth: true
                placeholderText: qsTr("Reviewed contest-call identity without portable suffix") }
            CheckBox { id: reviewConfirmed; objectName: "arrl10ReviewConfirmed"
                text: qsTr("I reviewed the station origin and contest-call identity") }
            CheckBox { id: reviewDxcc; objectName: "arrl10ReviewDxcc"; visible: reviewOrigin.currentIndex === 4
                text: qsTr("I verified this DXCC entity is eligible") }
            CheckBox { id: reviewExclude; objectName: "arrl10ReviewExclude"
                text: qsTr("Exclude this QSO from this preview only") }
            Item { Layout.fillHeight: true }
            RowLayout {
                Layout.fillWidth: true
                GlassButton { objectName: "arrl10RemoveReview"; text: qsTr("Remove review"); visible: !!root.reviewedContacts[String(root.selectedReview.id || "")]
                    onClicked: { const next=Object.assign({},root.reviewedContacts); delete next[String(root.selectedReview.id)]; root.reviewedContacts=next; root.provisionalScore=({}); contactReviewDialog.close() } }
                GlassButton { objectName: "arrl10ExcludeSave"; text: qsTr("Exclude"); enabled: reviewExclude.checked
                    onClicked: {
                        if (!root.act.isArrl10PeriodRowCurrent(root.selectedReview,root.periodResult)) {
                            root.periodResult=({error:qsTr("The QSO or log changed. Run the review again.")}); root.clearReviews(); contactReviewDialog.close(); return
                        }
                        const next=Object.assign({},root.reviewedContacts)
                        next[String(root.selectedReview.id)]={id:root.selectedReview.id,confirmed:true,action:"exclude"}
                        root.reviewedContacts=next; root.provisionalScore=({}); contactReviewDialog.close()
                    }
                }
                Item { Layout.fillWidth: true }
                GlassButton { text: qsTr("Cancel"); onClicked: contactReviewDialog.close() }
                GlassButton { objectName: "arrl10ReviewSave"; text: qsTr("Use review")
                    enabled: reviewOrigin.currentIndex > 0 && /^[A-Za-z0-9]{2,24}$/.test(reviewIdentity.text.trim()) && reviewConfirmed.checked && (reviewOrigin.currentIndex !== 4 || reviewDxcc.checked)
                    onClicked: {
                        if (!root.act.isArrl10PeriodRowCurrent(root.selectedReview,root.periodResult)) {
                            root.periodResult=({error:qsTr("The QSO or log changed. Run the review again.")}); root.clearReviews(); contactReviewDialog.close(); return
                        }
                        const codes=["", "US", "CA", "MX", "DX", "MM"]
                        const next=Object.assign({},root.reviewedContacts)
                        next[String(root.selectedReview.id)]={id:root.selectedReview.id, confirmed:true, origin:codes[reviewOrigin.currentIndex], identity:reviewIdentity.text.trim().toUpperCase(), dxccVerified:reviewOrigin.currentIndex === 4 && reviewDxcc.checked}
                        root.reviewedContacts=next; root.provisionalScore=({}); contactReviewDialog.close()
                    }
                }
            }
        }
    }

    Popup {
        id: periodDialog
        objectName: "arrl10PeriodDialog"
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(650, parent ? parent.width - 20 : 650)
        height: Math.min(590, parent ? parent.height - 20 : 590)
        modal: true; focus: true; padding: 12
        closePolicy: Popup.CloseOnEscape
        background: Rectangle { color: Theme.panelColor; border.color: Theme.glassBorder; radius: 6 }
        contentItem: ColumnLayout {
            spacing: 8
            Text { text: qsTr("ARRL 10-Meter · period review"); color: Theme.textPrimary; font.bold: true }
            Text { Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.textSecondary; font.pixelSize: 11
                text: qsTr("Enter the official edition start in UTC. Reviews up to 1,000 tracked session QSO; uncertain assignments require separate review. Period counts are a snapshot; the provisional score is not official or an eligibility check.") }
            RowLayout {
                Layout.fillWidth: true
                StyledTextField { id: periodYear; objectName: "arrl10PeriodYear"; Layout.preferredWidth: 100; placeholderText: qsTr("Year"); inputMethodHints: Qt.ImhDigitsOnly; maximumLength: 4 }
                GlassButton { objectName: "arrl10SuggestPeriod"; text: qsTr("Suggest start"); enabled: /^[0-9]{4}$/.test(periodYear.text)
                    onClicked: {
                        const candidate = root.act.arrl10SuggestedStart(Number(periodYear.text))
                        if (candidate.length) periodStart.text = candidate
                        else root.periodResult = ({error: qsTr("Enter a year between 1900 and 9998.")})
                    }
                }
                Item { Layout.fillWidth: true }
            }
            Text { Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.textSecondary; font.pixelSize: 11
                text: qsTr("Suggestion follows the recurring ARRL 10-Meter rule v1.3b. Verify the official calendar for the edition; you can edit the start.") }
            RowLayout {
                Layout.fillWidth: true
                StyledTextField { id: periodStart; objectName: "arrl10PeriodStart"; Layout.fillWidth: true; placeholderText: "2026-12-12T00:00:00Z"
                    onTextChanged: if (root.periodResult.rows !== undefined) { root.periodResult = ({error: qsTr("The start changed. Run the review again.")}); root.clearReviews() } }
                GlassButton { objectName: "arrl10PeriodRun"; text: qsTr("Review"); enabled: periodStart.text.trim().length > 0
                    onClicked: { root.clearReviews(); root.periodResult = root.act.arrl10SessionPeriodPreview(periodStart.text) } }
            }
            Text { objectName: "arrl10PeriodMessage"; Layout.fillWidth: true; wrapMode: Text.Wrap; color: root.periodResult.error ? Theme.errorColor : Theme.textSecondary
                text: root.periodResult.error || (root.periodResult.rows !== undefined
                      ? qsTr("Inside: %1 · Outside: %2 · Check time: %3 · Uncertain assignment: %4").arg(root.periodResult.inside).arg(root.periodResult.outside).arg(root.periodResult.review).arg(root.periodResult.uncertain || 0)
                      : qsTr("No review run yet.")) }
            ListView {
                objectName: "arrl10PeriodRows"; Layout.fillWidth: true; Layout.fillHeight: true; clip: true
                model: root.periodResult.rows || []; ScrollBar.vertical: PanelScrollBar {}
                delegate: Item {
                    required property var modelData
                    width: ListView.view.width; height: 34
                    property string text: (modelData.call || "—") + " · " + (modelData.timeUtc || qsTr("time unavailable")) + " · "
                          + (modelData.status === "inside" ? qsTr("inside") : modelData.status === "outside" ? qsTr("outside") : modelData.status === "period_boundary" ? qsTr("crosses contest start") : modelData.status === "assignment_uncertain" ? qsTr("uncertain assignment") : qsTr("check time"))
                          + (root.reviewedContacts[String(modelData.id)] ? " · " + (root.reviewedContacts[String(modelData.id)].action === "exclude" ? qsTr("excluded by you") : qsTr("reviewed")) : "")
                          + (root.decisionFor(modelData.id) ? " · " + root.decisionText(root.decisionFor(modelData.id)) : "")
                    Text { anchors.left: parent.left; anchors.right: reviewButton.left; anchors.verticalCenter: parent.verticalCenter
                        text: parent.text; color: Theme.textPrimary; elide: Text.ElideRight
                    ToolTip.visible: rowMouse.containsMouse
                    ToolTip.text: text
                    MouseArea {
                        id: rowMouse; anchors.fill: parent; cursorShape: Qt.PointingHandCursor; hoverEnabled: true
                        onClicked: {
                            if (!root.act.isArrl10PeriodRowCurrent(modelData, root.periodResult)) {
                                root.clearReviews()
                                root.periodResult = ({error: qsTr("The QSO or log changed. Run the review again.")})
                                return
                            }
                            const id = modelData.id
                            periodDialog.close(); root.openQso(id)
                        }
                    }
                    }
                    GlassButton {
                        id: reviewButton; objectName: "arrl10ReviewRow"; anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter
                        text: qsTr("Review"); buttonHeight: 26; enabled: modelData.status === "inside" || modelData.status === "period_boundary"
                        onClicked: {
                            if (!root.act.isArrl10PeriodRowCurrent(modelData,root.periodResult)) {
                                root.clearReviews(); root.periodResult=({error:qsTr("The QSO or log changed. Run the review again.")}); return
                            }
                            root.selectedReview=modelData; reviewOrigin.currentIndex=0; reviewIdentity.text=""; reviewConfirmed.checked=false; reviewDxcc.checked=false; reviewExclude.checked=false
                            contactReviewDialog.open()
                        }
                    }
                }
            }
            Text { objectName: "arrl10ScoreMessage"; Layout.fillWidth: true; wrapMode: Text.Wrap; color: root.provisionalScore.error ? Theme.errorColor : Theme.textSecondary; font.pixelSize: 11
                text: root.provisionalScore.error || (root.provisionalScore.provisional
                    ? qsTr("Provisional %1 score: %2 points × %3 multipliers = %4 · usable %5 · review %6 · excluded %7 · duplicates %8. Not an official score.")
                        .arg(root.provisionalScore.modeCategory).arg(root.provisionalScore.points).arg(root.provisionalScore.multipliers).arg(root.provisionalScore.score).arg(root.provisionalScore.usable).arg(root.provisionalScore.review).arg(root.provisionalScore.excluded).arg(root.provisionalScore.duplicates)
                    : qsTr("Reviews are temporary. Only explicitly reviewed QSO can contribute; category, operating time and official eligibility are not checked.")) }
            Text { objectName: "arrl10OperatingSummary"; Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.textSecondary; font.pixelSize: 11
                text: root.operatingResult.provisional
                    ? qsTr("Declared-time review: %1 conflicts, %2 uncertain QSO, %3 durations to review, %4 short breaks; over 36 h: %5. It does not change the candidate score; category and eligibility remain unchecked.")
                        .arg((root.operatingResult.conflicts || []).length).arg(root.operatingResult.unknown).arg(root.operatingResult.durationUnknown)
                        .arg(root.operatingResult.shortBreaks).arg(root.operatingResult.overLimit ? qsTr("yes") : qsTr("no"))
                    : qsTr("Declared operating time not reviewed. Category and eligibility remain unchecked.") }
            RowLayout {
                Layout.fillWidth: true
                StyledComboBox { id: arrl10Mode; objectName: "arrl10ScoreMode"; model: [qsTr("Mixed"), qsTr("CW only"), qsTr("Phone only")]
                    onCurrentIndexChanged: root.provisionalScore=({}) }
                GlassButton { objectName: "arrl10CalculateScore"; text: qsTr("Calculate provisional score")
                    enabled: root.periodResult.rows !== undefined
                    onClicked: root.provisionalScore=root.act.arrl10ReviewedScoreForMode(root.periodResult,Object.values(root.reviewedContacts),["MIXED","CW","PH"][arrl10Mode.currentIndex]) }
                GlassButton { objectName: "arrl10OperatingOpen"; text: qsTr("Operating time…")
                    enabled: root.periodResult.rows !== undefined
                    onClicked: {
                        if (root.operatingResult.provisional) {
                            const fresh=root.act.arrl10OperatingReview(root.periodResult,operatingIntervals.text,operatingComplete.checked)
                            if (fresh.error) { root.invalidateOperatingReview(); return }
                            root.operatingResult=fresh
                        }
                        operatingDialog.open()
                    } }
                Item { Layout.fillWidth: true }
                GlassButton { text: qsTr("Close"); onClicked: periodDialog.close() }
            }
        }
    }

    DialogFrame {
        id: duplicateDialog; objectName: "contestDuplicateDialog"; title: qsTr("Repeated QSO with conflicting details")
        dialogKey: "contest-duplicate-review"; width: 650; height: 440
        body: ColumnLayout {
            anchors.margins: 12
            Text { Layout.fillWidth: true; color: Theme.textSecondary; wrapMode: Text.Wrap
                text: qsTr("Showing %1 of %2 conflicts. Open either QSO to review its exchange.").arg((root.duplicatePage.rows || []).length).arg(root.duplicatePage.total || 0) }
            ListView {
                objectName: "contestDuplicateRows"; Layout.fillWidth: true; Layout.fillHeight: true; clip: true
                model: root.duplicatePage.rows || []; ScrollBar.vertical: PanelScrollBar {}
                delegate: Item {
                    required property var modelData
                    width: ListView.view.width; height: Math.max(42,duplicateLabel.implicitHeight+8)
                    Text { id: duplicateLabel; anchors.left: parent.left; anchors.right: firstButton.left; anchors.rightMargin: 8; anchors.verticalCenter: parent.verticalCenter
                        color: Theme.textPrimary; wrapMode: Text.Wrap
                        text: (modelData.call || "—") + " · " + (modelData.band || "—") + " · " + (modelData.mode || "—") + " · " + (modelData.firstExchange || "—") + "/" + (modelData.otherExchange || "—") }
                    GlassButton { id:firstButton; objectName:"contestDuplicateFirst"; anchors.right: secondButton.left; anchors.rightMargin: 8; anchors.verticalCenter: parent.verticalCenter
                        text: "#" + modelData.firstId; onClicked: root.openDuplicateQso(modelData,true) }
                    GlassButton { id:secondButton; objectName:"contestDuplicateOther"; anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter
                        text: "#" + modelData.otherId; onClicked: root.openDuplicateQso(modelData,false) }
                }
            }
            Text { id:duplicateError; objectName:"contestDuplicateError"; Layout.fillWidth:true; color:Theme.errorColor; wrapMode:Text.Wrap }
            RowLayout { Layout.fillWidth:true
                GlassButton { objectName:"contestDuplicatePrevious"; text:qsTr("Previous"); enabled:!root.duplicateStale && root.duplicatePage.offset>0
                    onClicked:root.loadDuplicatePage(Math.max(0,root.duplicatePage.offset-100),root.duplicatePage.version) }
                GlassButton { objectName:"contestDuplicateNext"; text:qsTr("Next"); enabled:!root.duplicateStale && !!root.duplicatePage.hasMore
                    onClicked:root.loadDuplicatePage(root.duplicatePage.offset+100,root.duplicatePage.version) }
                Item { Layout.fillWidth:true } GlassButton { text:qsTr("Close"); onClicked:duplicateDialog.close() }
            }
        }
    }

    DialogFrame {
        id: eligibilityDialog; objectName: "contestEligibilityDialog"; title: qsTr("QSO outside contest rules")
        dialogKey: "contest-eligibility-review"; width: 580; height: 440
        body: ColumnLayout {
            anchors.margins: 12
            Text { Layout.fillWidth: true; color: Theme.textSecondary; wrapMode: Text.Wrap
                text: qsTr("Showing %1 of %2 QSO. Review the mode, band and date/time in each QSO.").arg((root.eligibilityPage.rows || []).length).arg(root.eligibilityPage.total || 0) }
            ListView {
                objectName: "contestEligibilityRows"; Layout.fillWidth: true; Layout.fillHeight: true; clip: true
                model: root.eligibilityPage.rows || []; ScrollBar.vertical: PanelScrollBar {}
                delegate: RowLayout {
                    required property var modelData
                    width: ListView.view.width; height: 40
                    Text { Layout.fillWidth: true; color: Theme.textPrimary; text: (modelData.call || "—") + " · " + (modelData.band || "—") + " · " + (modelData.mode || "—") + " · #" + modelData.id + (modelData.invalidTime ? " · " + qsTr("invalid date/time") : "") }
                    GlassButton { text: qsTr("Open QSO"); onClicked: root.openEligibilityQso(modelData) }
                }
            }
            Text { id: eligibilityError; Layout.fillWidth: true; color: Theme.errorColor; wrapMode: Text.Wrap }
            RowLayout { Layout.fillWidth: true
                GlassButton { text: qsTr("Previous"); enabled: !root.eligibilityStale && root.eligibilityPage.offset>0; onClicked: root.loadEligibilityPage(Math.max(0,root.eligibilityPage.offset-100),root.eligibilityPage.version) }
                GlassButton { text: qsTr("Next"); enabled: !root.eligibilityStale && !!root.eligibilityPage.hasMore; onClicked: root.loadEligibilityPage(root.eligibilityPage.offset+100,root.eligibilityPage.version) }
                Item { Layout.fillWidth: true } GlassButton { text: qsTr("Close"); onClicked: eligibilityDialog.close() }
            }
        }
    }

    DialogFrame {
        id: exchangeDialog; objectName: "contestExchangeDialog"; title: qsTr("QSO needing exchange review")
        dialogKey: "contest-exchange-review"; width: 580; height: 440
        body: ColumnLayout {
            anchors.margins: 12
            Text { Layout.fillWidth: true; color: Theme.textSecondary; wrapMode: Text.Wrap
                text: qsTr("Showing %1 of %2 QSO. Review the received exchange in each QSO.").arg((root.exchangePage.rows || []).length).arg(root.exchangePage.total || 0) }
            ListView {
                objectName: "contestExchangeRows"; Layout.fillWidth: true; Layout.fillHeight: true; clip: true
                model: root.exchangePage.rows || []; ScrollBar.vertical: PanelScrollBar {}
                delegate: RowLayout {
                    required property var modelData
                    width: ListView.view.width; height: 40
                    Text { Layout.fillWidth: true; color: Theme.textPrimary; text: (modelData.call || "—") + " · " + (modelData.band || "—") + " · #" + modelData.id }
                    GlassButton { text: qsTr("Open QSO"); onClicked: root.openExchangeQso(modelData) }
                }
            }
            Text { id: exchangeError; Layout.fillWidth: true; color: Theme.errorColor; wrapMode: Text.Wrap }
            RowLayout { Layout.fillWidth: true
                GlassButton { objectName: "contestExchangePrevious"; text: qsTr("Previous"); enabled: !root.exchangeStale && root.exchangePage.offset>0; onClicked: root.loadExchangePage(Math.max(0,root.exchangePage.offset-100),root.exchangePage.version) }
                GlassButton { objectName: "contestExchangeNext"; text: qsTr("Next"); enabled: !root.exchangeStale && !!root.exchangePage.hasMore; onClicked: root.loadExchangePage(root.exchangePage.offset+100,root.exchangePage.version) }
                Item { Layout.fillWidth: true } GlassButton { text: qsTr("Close"); onClicked: exchangeDialog.close() }
            }
        }
    }

    DialogFrame {
        id: geographyDialog; objectName: "contestGeographyDialog"; title: qsTr("QSO needing geography review")
        dialogKey: "contest-geography-review"; width: 580; height: 440
        body: ColumnLayout {
            anchors.margins: 12
            Text { Layout.fillWidth: true; color: Theme.textSecondary; wrapMode: Text.Wrap
                text: qsTr("Showing %1 of %2 QSO. Review the saved data and lookup; neither is automatically assumed correct.")
                    .arg((root.geographyPage.rows || []).length).arg(root.geographyPage.total || 0) }
            ListView {
                objectName: "contestGeographyRows"; Layout.fillWidth: true; Layout.fillHeight: true; clip: true
                model: root.geographyPage.rows || []; ScrollBar.vertical: PanelScrollBar {}
                delegate: Item {
                    required property var modelData
                    width: ListView.view.width; height: Math.max(38, rowLabel.implicitHeight + 8)
                    property string rowText: (modelData.call || "—") + " · " + (modelData.band || "—") + " · " +
                              (modelData.conflict ? qsTr("saved continent: %1; lookup: %2").arg(modelData.recordedContinent || "—").arg(modelData.lookupContinent || "—") : qsTr("country, continent or zone needs review"))
                    Text { id: rowLabel; anchors.left: parent.left; anchors.right: useSaved.left; anchors.rightMargin: 8; anchors.verticalCenter: parent.verticalCenter
                        color: Theme.textPrimary; wrapMode: Text.Wrap
                        text: parent.rowText }
                    GlassButton { id: useSaved; objectName: "contestGeographyUseSaved"; anchors.right: openButton.left; anchors.rightMargin: 8; anchors.verticalCenter: parent.verticalCenter
                        visible: !!modelData.conflict; text: qsTr("Use saved…"); onClicked: {
                            root.geographyAcceptance=modelData; geographyAcceptDialog.open()
                        } }
                    GlassButton { id: openButton; objectName: "contestGeographyOpenQso"; anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter
                        text: qsTr("Open QSO"); onClicked: {
                            if (!root.act.isGeographyReviewCurrent(modelData)) { geographyError.text=qsTr("The QSO or session changed. Refresh the contest score."); return }
                            geographyDialog.close(); root.openQso(modelData.id)
                        } }
                }
            }
            Text { id: geographyError; objectName: "contestGeographyError"; Layout.fillWidth: true; color: Theme.errorColor; wrapMode: Text.Wrap }
            RowLayout { Layout.fillWidth: true
                GlassButton { objectName: "contestGeographyPrevious"; text: qsTr("Previous"); enabled: !root.geographyStale && root.geographyPage.offset>0
                    onClicked: root.loadGeographyPage(Math.max(0,root.geographyPage.offset-100),root.geographyPage.version) }
                GlassButton { objectName: "contestGeographyNext"; text: qsTr("Next"); enabled: !root.geographyStale && !!root.geographyPage.hasMore
                    onClicked: root.loadGeographyPage(root.geographyPage.offset+100,root.geographyPage.version) }
                Item { Layout.fillWidth: true } GlassButton { text: qsTr("Close"); onClicked: geographyDialog.close() } }
        }
    }

    DialogFrame {
        id: geographyAcceptDialog; objectName: "contestGeographyAcceptDialog"
        title: qsTr("Confirm saved continent"); width: 540; height: 230
        body: ColumnLayout {
            anchors.margins: 12
            Text { Layout.fillWidth: true; Layout.fillHeight: true; wrapMode: Text.Wrap; color: Theme.textPrimary
                text: qsTr("Use the saved continent %1 for %2 in this contest, despite lookup suggesting %3? Confirm only after checking the contact. This affects the provisional score.")
                    .arg(root.geographyAcceptance.recordedContinent || "—").arg(root.geographyAcceptance.call || "—").arg(root.geographyAcceptance.lookupContinent || "—") }
            RowLayout { Layout.alignment: Qt.AlignRight
                GlassButton { text: qsTr("Cancel"); onClicked: geographyAcceptDialog.close() }
                GlassButton { objectName: "contestGeographyAccept"; text: qsTr("Confirm saved continent"); onClicked: {
                    const error=root.act.acceptContestGeography(root.geographyAcceptance,root.geographyPage.version)
                    geographyAcceptDialog.close()
                    if (error) geographyError.text=error
                    else geographyDialog.close()
                } }
            }
        }
    }
    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 10
        spacing: 8

        // Il contest che non ha una scheda non ha punteggio, e si dice:
        // un numero inventato sarebbe peggio di nessun numero.
        Text {
            id: unsupportedRules
            Layout.fillWidth: true
            visible: !root.scoring.valid
            wrapMode: Text.Wrap
            text: root.scoring.contestId
                  ? (String(root.scoring.contestId || "").toUpperCase() === "ARRL-10"
                     ? qsTr("ARRL 10-Meter scoring is provisional. The Cabrillo header offers a provisional export for operator review.")
                     : qsTr("The rules of %1 are not in the program: QSO remain in the log, but scoring and Cabrillo export require a verified rule sheet.").arg(root.scoring.contestId))
                  : qsTr("No contest session open.")
            color: Theme.textSecondary
            font.pixelSize: 12
        }

        GlassButton {
            objectName: "arrl10PeriodOpen"
            visible: !root.scoring.valid && String(root.scoring.contestId || "").toUpperCase() === "ARRL-10"
            text: qsTr("Review contest period…")
            onClicked: { root.periodResult = ({}); root.clearReviews(); periodStart.text = ""; periodDialog.open() }
        }

        Text {
            objectName: "contestEligibilityReview"
            Layout.fillWidth: true
            visible: root.scoring.valid && Number(root.scoring.eligibilityReview || 0) > 0
            wrapMode: Text.Wrap; color: Theme.warningColor
            text: qsTr("%1 QSO excluded from the score need mode, band or date/time review: %2")
                  .arg(root.scoring.eligibilityReview || 0)
                  .arg((root.scoring.eligibilityReviewRows || []).map(r => r.call + " " + r.band + " " + r.mode + " #" + r.id).join(", "))
        }
        GlassButton {
            objectName: "contestEligibilityReviewOpen"; visible: root.scoring.valid && Number(root.scoring.eligibilityReview || 0)>0
            text: qsTr("Review QSO…"); onClicked: { root.loadEligibilityPage(0,""); eligibilityDialog.open() }
        }
        Text {
            objectName: "contestExchangeReview"
            Layout.fillWidth: true
            visible: root.scoring.valid && Number(root.scoring.exchangeReview || 0) > 0
            wrapMode: Text.Wrap; color: Theme.warningColor
            text: qsTr("%1 QSO have a missing or invalid received exchange; review them in the log: %2")
                  .arg(root.scoring.exchangeReview || 0)
                  .arg((root.scoring.exchangeReviewRows || []).map(r => r.call + " " + r.band + " #" + r.id).join(", "))
        }
        GlassButton {
            objectName: "contestExchangeReviewOpen"; visible: root.scoring.valid && Number(root.scoring.exchangeReview || 0)>0
            text: qsTr("Review QSO…"); onClicked: { root.loadExchangePage(0,""); exchangeDialog.open() }
        }
        Text {
            objectName: "contestGeographyReview"
            Layout.fillWidth: true
            visible: root.scoring.valid && Number(root.scoring.geographyReview || 0) > 0
            wrapMode: Text.Wrap
            color: Theme.warningColor
            text: qsTr("%1 QSO need country, continent or zone review; their points are not included.")
                  .arg(root.scoring.geographyReview || 0)
        }
        GlassButton {
            objectName: "contestGeographyReviewOpen"; visible: root.scoring.valid && Number(root.scoring.geographyReview || 0)>0
            text: qsTr("Review QSO…"); onClicked: { root.loadGeographyPage(0,""); geographyDialog.open() }
        }
        Text {
            id: contestDuplicateReview
            objectName: "contestDuplicateReview"
            Layout.fillWidth: true
            visible: root.scoring.valid && Number(root.scoring.duplicateReview || 0)>0
            wrapMode: Text.Wrap; color: Theme.warningColor
            text: qsTr("%1 repeated QSO have conflicting details; review them in the log: %2")
                  .arg(root.scoring.duplicateReview || 0)
                  .arg((root.scoring.duplicateReviewRows || []).slice(0,3).map(r =>
                      r.call + " " + r.band + " " + r.mode + " #" + r.firstId + "/#" + r.otherId + " (" + r.firstExchange + "/" + r.otherExchange + ")").join(", "))
        }
        GlassButton {
            objectName:"contestDuplicateReviewOpen"; visible:root.scoring.valid && Number(root.scoring.duplicateReview || 0)>0
            text:qsTr("Review conflicting QSO…"); onClicked:{ root.loadDuplicatePage(0,""); duplicateDialog.open() }
        }

        RowLayout {
            Layout.fillWidth: true
            visible: root.scoring.valid
            spacing: 8
            Repeater {
                model: [
                    { label: qsTr("Points"), value: String(root.scoring.points || 0), tone: Theme.primaryColor },
                    { label: qsTr("Mult"), value: String(root.scoring.multipliers || 0), tone: Theme.warningColor },
                    { label: qsTr("Score"), value: String(root.scoring.score || 0), tone: Theme.accentColor },
                ]
                Rectangle {
                    required property var modelData
                    Layout.fillWidth: true
                    Layout.preferredHeight: 62
                    radius: 5
                    color: Theme.bgDeep
                    border.color: Theme.borderSoft
                    ColumnLayout {
                        anchors.centerIn: parent
                        spacing: 2
                        Text {
                            Layout.alignment: Qt.AlignHCenter
                            text: modelData.label
                            color: Theme.textSecondary
                            font.family: Theme.monoFamily
                            font.pixelSize: 10
                        }
                        Text {
                            Layout.alignment: Qt.AlignHCenter
                            text: modelData.value
                            color: modelData.tone
                            font.family: Theme.monoFamily
                            font.pixelSize: 24
                            font.bold: true
                        }
                    }
                }
            }
        }

        Text {
            Layout.fillWidth: true
            visible: root.scoring.valid
            text: qsTr("Band by band · QSO, points, multipliers")
            color: Theme.textSecondary
            font.family: Theme.monoFamily
            font.pixelSize: 11
        }

        // Le bande in colonna: il pannello e' stretto, e una riga sola le
        // taglierebbe.
        ListView {
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: root.scoring.valid
            clip: true
            model: root.scoring.bands || []
            spacing: 2
            ScrollBar.vertical: PanelScrollBar {}
            delegate: Rectangle {
                required property var modelData
                width: ListView.view.width
                height: 30
                radius: 4
                color: modelData.band === root.band ? Theme.rowMatchBg : "transparent"
                border.color: modelData.band === root.band ? Theme.accentColor : Theme.borderSoft

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 10
                    anchors.rightMargin: 10
                    spacing: 8
                    Text {
                        Layout.preferredWidth: 52
                        text: modelData.band
                        color: Theme.textPrimary
                        font.family: Theme.monoFamily
                        font.pixelSize: 12
                        font.bold: true
                    }
                    Text {
                        Layout.fillWidth: true
                        text: qsTr("%1 QSO").arg(modelData.qsos || 0)
                        color: Theme.textSecondary
                        font.pixelSize: 11
                    }
                    Text {
                        text: String(modelData.points || 0)
                        color: Theme.primaryColor
                        font.family: Theme.monoFamily
                        font.pixelSize: 12
                    }
                    Text {
                        Layout.preferredWidth: 40
                        horizontalAlignment: Text.AlignRight
                        text: String(modelData.multipliers || 0)
                        color: Theme.warningColor
                        font.family: Theme.monoFamily
                        font.pixelSize: 12
                        font.bold: true
                    }
                }
            }
        }

        // Il tempo in aria: il WPX da singolo ne concede 36 ore su 48, e una
        // pausa conta solo se dura almeno un'ora.
        Text {
            Layout.fillWidth: true
            visible: root.scoring.valid && (root.scoring.onMinutes || 0) > 0
            readonly property string on: Math.floor((root.scoring.onMinutes || 0) / 60) + ":"
                                         + String((root.scoring.onMinutes || 0) % 60).padStart(2, "0")
            readonly property string max: Math.floor((root.scoring.maxMinutes || 0) / 60) + ":00"
            text: (root.scoring.maxMinutes || 0) > 0
                  ? qsTr("On the air %1 of %2 · %n break(s)", "", root.scoring.breaks || 0).arg(on).arg(max)
                  : qsTr("On the air %1 · %n break(s)", "", root.scoring.breaks || 0).arg(on)
            color: root.scoring.overTime ? Theme.errorColor : Theme.textSecondary
            font.family: Theme.monoFamily
            font.pixelSize: 11
            wrapMode: Text.Wrap
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 6
            GlassButton {
                text: qsTr("Export…")
                buttonHeight: 24
                onClicked: root.contestRequested()
            }
            Item { Layout.fillWidth: true }
        }

        Text {
            Layout.fillWidth: true
            visible: root.scoring.valid && (root.scoring.source || "").length > 0
            text: qsTr("Rules: %1").arg(root.scoring.source)
            color: Theme.textDim !== undefined ? Theme.textDim : Theme.textSecondary
            wrapMode: Text.Wrap
            font.pixelSize: 10
        }
    }
}
