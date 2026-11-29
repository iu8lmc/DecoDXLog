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
        case "location_unreviewed": return qsTr("station origin not reviewed")
        case "invalid_serial": return qsTr("received serial invalid")
        case "dxcc_unverified_or_conflicting": return qsTr("DXCC not verified or conflicts with origin")
        case "invalid_exchange": return qsTr("received exchange invalid")
        case "period_unreviewed": return qsTr("contest period not reviewed")
        case "time_unavailable": return qsTr("QSO time unavailable")
        case "outside_contest_period": return qsTr("outside contest period")
        case "identity_unreviewed": return qsTr("contest-call identity not reviewed")
        case "duplicate_conflicting_multiplier": return qsTr("duplicate contacts have different multipliers; review both")
        case "operator_excluded": return qsTr("excluded by operator from this preview")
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
        function onLogChanged() { root.revision++; root.invalidatePeriodReview() }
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
                          + (modelData.status === "inside" ? qsTr("inside") : modelData.status === "outside" ? qsTr("outside") : modelData.status === "assignment_uncertain" ? qsTr("uncertain assignment") : qsTr("check time"))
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
                        text: qsTr("Review"); buttonHeight: 26; enabled: modelData.status === "inside"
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
                    ? qsTr("Provisional: %1 points × %2 multipliers = %3 · usable %4 · review %5 · excluded %6 · duplicates %7. Not an official score.")
                        .arg(root.provisionalScore.points).arg(root.provisionalScore.multipliers).arg(root.provisionalScore.score).arg(root.provisionalScore.usable).arg(root.provisionalScore.review).arg(root.provisionalScore.excluded).arg(root.provisionalScore.duplicates)
                    : qsTr("Reviews are temporary. Only explicitly reviewed QSO can contribute; category, operating time and official eligibility are not checked.")) }
            Text { objectName: "arrl10OperatingSummary"; Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.textSecondary; font.pixelSize: 11
                text: root.operatingResult.provisional
                    ? qsTr("Declared-time review: %1 conflicts, %2 uncertain QSO, %3 durations to review, %4 short breaks; over 36 h: %5. It does not change the candidate score; category and eligibility remain unchecked.")
                        .arg((root.operatingResult.conflicts || []).length).arg(root.operatingResult.unknown).arg(root.operatingResult.durationUnknown)
                        .arg(root.operatingResult.shortBreaks).arg(root.operatingResult.overLimit ? qsTr("yes") : qsTr("no"))
                    : qsTr("Declared operating time not reviewed. Category and eligibility remain unchecked.") }
            RowLayout {
                Layout.fillWidth: true
                GlassButton { objectName: "arrl10CalculateScore"; text: qsTr("Calculate provisional score")
                    enabled: root.periodResult.rows !== undefined
                    onClicked: root.provisionalScore=root.act.arrl10ReviewedScore(root.periodResult,Object.values(root.reviewedContacts)) }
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
                  ? qsTr("The rules of %1 are not in the program: QSO remain in the log, but scoring and Cabrillo export require a verified rule sheet.")
                        .arg(root.scoring.contestId)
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
