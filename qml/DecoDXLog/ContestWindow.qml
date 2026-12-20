// DecoDXLog — il contest, con le mani sulla tastiera.
//
// In un contest non si usa il mouse: si scrive il nominativo, si va avanti con
// Tab o con la barra, si registra con Invio, si pulisce con Esc. Tutto quello che
// serve sapere sta a schermo mentre si scrive: se e' un duplicato, che ritmo si
// tiene, quanti moltiplicatori sono entrati, e gli ultimi QSO fatti.
import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import QtCore
import Decodium.UI

RoundedWindow {
    id: root
    property int serialReviewProbeStage: 0
    property string serialReviewProbeBefore: ""
    property bool serialReviewProbeCleared: false
    property string serialReviewProbeSave: ""
    Timer { id: serialLayoutProbe; interval: 200; onTriggered: console.warn("PROBE wpx serial layout limited=" + (serialReviewScroll.height<=100) + " scrollable=" + (serialReviewScroll.contentHeight>serialReviewScroll.height) + " height=" + serialReviewScroll.height + " content=" + serialReviewScroll.contentHeight) }
    function probeWpxSerialReview() {
        const now=decolog.utcNow(), date=decolog.showDate(now.date)
        const a=decolog.logManualQso({call:"K1AAA",date:date,time:now.time,band:"20m",mode:"CW"})
        const b=decolog.logManualQso({call:"K1BBB",date:date,time:now.time,band:"20m",mode:"CW"})
        cabrilloDialog.openDialog(); contestField.text="CQ-WPX-CW"; opBox.currentIndex=1
        Qt.callLater(function() {
            transmitterBox.currentIndex=1
            Qt.callLater(function() {
                serialReviewProbeStage=1
                serialReviewButton.clicked()
            })
        })
    }
    function probeWpxUnlimited() {
        cabrilloDialog.openDialog()
        contestField.text = "CQ-WPX-CW"; opBox.currentIndex = 1
        Qt.callLater(function() {
            const available = transmitterBox.model.indexOf("UNLIMITED")
            transmitterBox.currentIndex = available
            Qt.callLater(function() {
                console.warn("PROBE wpx unlimited index=" + available + " selected=" + cabrilloDialog.values().categoryTransmitter + " warning=" + unlimitedSerialWarning.visible)
                opBox.currentIndex = 0
                Qt.callLater(function() { console.warn("PROBE wpx single unlimited=" + transmitterBox.model.indexOf("UNLIMITED") + " warning=" + unlimitedSerialWarning.visible) })
            })
        })
    }
    function probeLocalFileUrl(path) { const p=String(path).replace(/\\/g,"/"); return "file://" + (p.startsWith("/") ? "" : "/") + encodeURI(p).replace(/#/g,"%23").replace(/\?/g,"%3F") }
    function probeArrl10Layout() {
        cabrilloDialog.openDialog(); cabrilloDialog.width=400; cabrilloDialog.height=360; contestField.text="ARRL-10"; cabrilloDialog.uncertainQso=1
        Qt.callLater(function() {
            const scroller=cabrilloDialog.body.contentItem
            if (scroller && scroller.contentHeight>scroller.height) scroller.contentY=scroller.contentHeight-scroller.height
            Qt.callLater(function() {
                const p=arrl10Write.mapToItem(cabrilloDialog.contentItem,0,0)
                const field=callField2.mapToItem(cabrilloDialog.contentItem,0,0)
                const review=arrl10OpenUncertain.mapToItem(cabrilloDialog.contentItem,0,0)
                console.warn("PROBE arrl10 compact layout button="+(p.y>=0 && p.y+arrl10Write.height<=cabrilloDialog.contentItem.height)+" scroll="+(!!scroller && scroller.contentHeight>scroller.height)+" width="+(field.x>=0 && field.x+callField2.width<=cabrilloDialog.contentItem.width)+" actions="+(review.x>=0 && review.x+arrl10OpenUncertain.width<=cabrilloDialog.contentItem.width && review.y>=0 && review.y+arrl10OpenUncertain.height<=cabrilloDialog.contentItem.height && p.x>=0 && p.x+arrl10Write.width<=cabrilloDialog.contentItem.width))
            })
        })
    }
    function probeArrl10Uncertain(path) {
        cabrilloDialog.openDialog(); callField2.text="K1XYZ"; arrl10ExportStart.text="2020-12-12T00:00:00Z"; arrl10Reviewed.checked=true
        const first=cabrilloDialog.completeExport(probeLocalFileUrl(path))
        const visible=arrl10OpenUncertain.visible; arrl10OpenUncertain.clicked()
        Qt.callLater(function() {
            const opened=window.probeQsoDialogOpen(1), resolved=window.probeResolveUncertainActivation()
            cabrilloDialog.openDialog(); callField2.text="K1XYZ"; arrl10ExportStart.text="2020-12-12T00:00:00Z"; arrl10Reviewed.checked=true
            const retry=cabrilloDialog.completeExport(probeLocalFileUrl(path))
            console.warn("PROBE arrl10 uncertain " + JSON.stringify({first:first,visible:visible,opened:opened,resolved:resolved,retry:retry}))
        })
    }
    function probeArrl10Export(path) {
        const now=decolog.utcNow(), date=decolog.showDate(now.date)
        const logged=decolog.logManualQso({call:"K1AAA",date:date,time:now.time,band:"10m",mode:"CW"})
        const detail=decolog.qsoDetail(1)
        const fields=Object.assign({},detail.fields,{FREQ:"28.025",RST_SENT:"599",RST_RCVD:"599",STX_STRING:"001",SRX_STRING:"CT"})
        const saved=decolog.saveQso(1,fields,-1,["FREQ","RST_SENT","RST_RCVD","STX_STRING","SRX_STRING"])
        cabrilloDialog.openDialog(); callField2.text="K1XYZ"
        arrl10ExportYear.text="2023"; arrl10SuggestExport.clicked(); const suggestionA=arrl10ExportStart.text
        arrl10ExportYear.text="0000"; arrl10SuggestExport.clicked(); const invalidCleared=arrl10ExportStart.text.length===0 && cabrilloDialog.error.length>0
        arrl10ExportYear.text="2026"; arrl10SuggestExport.clicked(); const suggestionB=arrl10ExportStart.text
        arrl10ExportStart.text=new Date().toISOString().slice(0,10)+"T00:00:00Z"
        Qt.callLater(function() {
            const before=arrl10Write.enabled
            arrl10Reviewed.checked=true
            const after=arrl10Write.enabled
            modeBox2.currentIndex=1
            const headerReset=!arrl10Reviewed.checked
            arrl10Reviewed.checked=true
            const error=decolog.activation.exportCabrillo(probeLocalFileUrl(path),cabrilloDialog.values())
            const next=decolog.qsoDetail(1)
            const edited=decolog.saveQso(1,Object.assign({},next.fields,{COMMENT:"changed"}),-1,["COMMENT"])
            const reset=!arrl10Reviewed.checked
            const crossDetail=decolog.qsoDetail(1)
            const crossSave=decolog.saveQso(1,Object.assign({},crossDetail.fields,{BAND_RX:"20m"}),-1,["BAND_RX"])
            arrl10Reviewed.checked=true
            const crossError=decolog.activation.exportCabrillo(probeLocalFileUrl(path),cabrilloDialog.values())
            const corrected=decolog.qsoDetail(1)
            const correctSave=decolog.saveQso(1,Object.assign({},corrected.fields,{BAND_RX:"10m"}),-1,["BAND_RX"])
            arrl10Reviewed.checked=true
            const retry=decolog.activation.exportCabrillo(probeLocalFileUrl(path),cabrilloDialog.values())
            console.warn("PROBE arrl10 provisional " + JSON.stringify({logged:logged,saved:saved,suggestionA:suggestionA,suggestionB:suggestionB,invalidCleared:invalidCleared,before:before,after:after,headerReset:headerReset,error:error,edited:edited,reset:reset,crossSave:crossSave,crossError:crossError,correctSave:correctSave,retry:retry}))
        })
    }

    property int revision: 0
    property int comparisonLogRevision: 0
    property bool reportProbe: false
    property bool reportProbeSave: false
    property bool reportProbeFind: false
    property bool reportProbeOpen: false
    property bool reportProbeWindow: false
    property bool reportHistoryProbe: false
    property string reportExportProbePath: ""
    function probeReportHistory() { reportHistory.openHistory() }
    function probeContestGoals(mode) {
        contestComparison.open()
        comparisonContest.text="CQ-WW-CW"
        comparisonA.setTexts(decolog.showDate("2024-11-23"),decolog.showDate("2024-11-23"))
        comparisonB.setTexts(decolog.showDate("2025-11-22"),decolog.showDate("2025-11-22"))
        contestComparison.probingGoals=mode
        comparisonLoadGoals.clicked()
    }
    function probeContestComparison(stale) {
        contestComparison.open()
        comparisonContest.text="CQ-WW-CW"
        comparisonA.setTexts(decolog.showDate("2024-11-23"),decolog.showDate("2024-11-23"))
        comparisonB.setTexts(decolog.showDate("2025-11-22"),decolog.showDate("2025-11-22"))
        comparisonGoalA.value=5; comparisonGoalB.value=1
        comparisonButton.clicked()
        contestComparison.probing=true
        contestComparison.probingStale=!!stale
        if (stale) comparisonContest.text="OTHER"
    }
    function probeContestFindings(folder,stale) {
        contestComparison.open(); comparisonContest.text="CQ-WW-CW"
        comparisonA.setTexts(decolog.showDate("2024-11-23"),decolog.showDate("2024-11-23"))
        comparisonB.setTexts(decolog.showDate("2025-11-22"),decolog.showDate("2025-11-22"))
        comparisonFindings.fileA=root.probeLocalFileUrl(folder+"/a.rpt"); comparisonFindings.fileB=root.probeLocalFileUrl(folder+"/b.rpt")
        comparisonFindings.probing=true; comparisonFindings.probingStale=stale; comparisonFindings.open(); findingsCompare.clicked()
        if (stale) comparisonContest.text="OTHER"
    }
    function probeContestAudio(folder) {
        contestAudioDialog.open()
        contestAudioDialog.folder=folder
        const index=decolog.contestAudio.inputs.indexOf("BlackHole 2ch")
        if (index < 0) { console.warn("PROBE contestAudio inputMissing"); return }
        decolog.contestAudio.chooseInput(index)
        contestAudioStart.clicked()
        console.warn("PROBE contestAudio started=" + decolog.contestAudio.recording + " dialog=" + contestAudioDialog.visible)
        if (decolog.contestAudio.recording) audioProbeStop.start()
    }
    function openAudioForQso(row) {
        contestAudioDialog.qsoUtc=row.utc || ""
        contestAudioDialog.qsoCall=row.call || ""
        contestAudioDialog.open()
        Qt.callLater(() => { if (contestAudioDialog.visible && contestAudioDialog.qsoUtc.length && String(contestAudioDialog.folder).length && !decolog.contestAudio.searchBusy) contestAudioFind.clicked() })
    }
    function probeContestAudioStale(folder) {
        contestAudioDialog.open(); contestAudioDialog.folder=folder
        contestAudioDialog.qsoUtc="2026-11-23T12:00:01Z"; contestAudioDialog.probingFind=true
        contestAudioFind.clicked()
        contestAudioDialog.qsoUtc="2026-11-23T12:00:00.500Z"
    }
    function probeContestAudioDevices() {
        contestAudioDialog.open()
        const i=decolog.contestAudio.inputIndex, o=decolog.contestAudio.outputIndex
        console.warn("PROBE contestDevices input=" + (i>=0 ? decolog.contestAudio.inputs[i] : "missing") + " output=" + (o>=0 ? decolog.contestAudio.outputs[o] : "missing"))
    }
    function probeContestAudioRestore() {
        contestAudioDialog.probingFind=true
        console.warn("PROBE contestAudio restored=" + (String(contestAudioDialog.folder).length>0))
        openAudioForQso({utc:"2026-11-23T12:00:01Z",call:"K1ABC"})
    }
    function probeContestAudioPartials(folder) {
        contestAudioDialog.folder=folder
        contestAudioDialog.probingPartials=true
        contestAudioDialog.open()
    }
    function probeContestAudioRecovery(path) {
        contestAudioDialog.open()
        contestAudioDialog.recoverPartial(path)
        console.warn("PROBE contestRecover success=" + (decolog.contestAudio.lastPath.length > 0) + " path=" + decolog.contestAudio.lastPath)
    }
    function probeContestAudioFind(folder) {
        openAudioForQso({utc:"2026-11-23T12:00:01Z", call:"K1ABC"})
        contestAudioDialog.folder=folder
        contestAudioDialog.probingFind=true
        contestAudioFind.clicked()
    }
    function probeContestAudioPlayback(path) {
        openAudioForQso({utc:"2026-11-23T12:00:01Z", call:"K1ABC"})
        contestAudioDialog.playbackFile=path
        const index=decolog.contestAudio.outputs.indexOf("BlackHole 2ch")
        if (index < 0) { console.warn("PROBE contestPlayback outputMissing"); return }
        decolog.contestAudio.chooseOutput(index)
        contestAudioPlay.clicked()
        console.warn("PROBE contestPlayback playing=" + decolog.contestAudio.playing + " qso=" + contestAudioDialog.qsoCall)
        if (decolog.contestAudio.playing) {
            contestAudioForward.clicked()
            const advanced=decolog.contestAudio.playbackPositionMs>0
            contestAudioBack.clicked()
            console.warn("PROBE contestSeek advanced=" + advanced + " rewound=" + (decolog.contestAudio.playbackPositionMs<100))
            audioPlaybackProbeStop.start()
        }
    }
    Timer { id:audioPlaybackProbeStop; interval:700; onTriggered: {
        contestAudioStopPlayback.clicked()
        console.warn("PROBE contestPlayback stopped=" + !decolog.contestAudio.playing)
    } }
    Timer { id:audioProbeStop; interval:1100; onTriggered: {
        contestAudioStop.clicked()
        console.warn("PROBE contestAudio stopped=" + !decolog.contestAudio.recording + " path=" + decolog.contestAudio.lastPath)
    } }
    function inspectContestReport(url, probe) {
        reportProbe = !!probe
        reportReview.result = ({})
        reportReview.entries = []
        reportReview.errorText = ""
        reportReview.saveMessage = ""
        reportReview.open()
        if (!decolog.activation.startContestReportPreview(url)) reportReview.errorText = qsTr("Cannot start report review.")
    }
    Connections {
        target: decolog.activation
        function onContestGoalsFinished(result) {
            if (result.error) { contestComparison.goalsLoaded=false; contestComparison.goalMessage=result.error; return }
            if (result.contest!==comparisonContest.text.trim() || result.fromA!==comparisonA.fromIso || result.toA!==comparisonA.toIso || result.fromB!==comparisonB.fromIso || result.toB!==comparisonB.toIso) {
                contestComparison.goalsLoaded=false; contestComparison.goalMessage=qsTr("Selection changed; load goals again. A save may have completed for the previous selection."); return
            }
            contestComparison.goalRevisionA=result.revisionA; contestComparison.goalRevisionB=result.revisionB; contestComparison.goalsLoaded=true
            comparisonGoalA.value=result.targetA; comparisonGoalB.value=result.targetB
            contestComparison.goalMessage=result.removed ? qsTr("Saved goals removed from this log.") : result.saved ? qsTr("Goals saved in this log.") : qsTr("Goals loaded; edit and save explicitly.")
            if (contestComparison.probingGoals === "save" && !result.saved) {
                comparisonGoalA.value=5; comparisonGoalB.value=1
                Qt.callLater(() => comparisonSaveGoals.clicked())
            } else if (contestComparison.probingGoals === "remove" && !result.removed) {
                Qt.callLater(() => comparisonRemoveGoals.clicked())
            } else if (contestComparison.probingGoals.length) {
                console.warn("PROBE savedContestGoals saved=" + result.saved + " a=" + result.targetA + " b=" + result.targetB + " removed=" + result.removed)
                contestComparison.probingGoals=""
            }
        }
        function onContestComparisonFinished(result) {
            if (!result.error && (contestComparison.startLogRevision!==root.comparisonLogRevision || result.contest!==comparisonContest.text.trim() || result.fromA!==comparisonA.fromIso || result.toA!==comparisonA.toIso || result.fromB!==comparisonB.fromIso || result.toB!==comparisonB.toIso)) {
                contestComparison.result=({}); contestComparison.errorText=qsTr("The selection changed; compare again.")
                if (contestComparison.probingStale) { console.warn("PROBE contestComparison stale=true"); contestComparison.probingStale=false; contestComparison.probing=false }
                return
            }
            contestComparison.result=result
            contestComparison.errorText=result.error || ""
            if (contestComparison.probing) {
                console.warn("PROBE contestComparison a=" + result.totalA + " b=" + result.totalB + " rows=" + (result.rows || []).length + " error=" + contestComparison.errorText)
                const day=(result.rows || []).find(row => row.dimension === "day" && row.day === 1)
                console.warn("PROBE contestDay " + (day ? contestComparison.dayLabel(day) + " a=" + day.a + " b=" + day.b : "missing"))
                const a=contestComparison.goal(result.totalA,comparisonGoalA.value), b=contestComparison.goal(result.totalB,comparisonGoalB.value)
                console.warn("PROBE contestGoals a=" + result.totalA + "/" + comparisonGoalA.value + ":" + a.percent + ":" + a.remaining + " b=" + result.totalB + "/" + comparisonGoalB.value + ":" + b.percent + ":" + b.remaining)
                comparisonGoalB.value=0; comparisonGoalA.value=1
                console.warn("PROBE contestGoals edge=" + (goalAStatus.visible && goalAStatus.text.indexOf("200%")>=0 && !goalBStatus.visible))
                contestComparison.probing=false
            }
        }
        function onContestReportFinished(result) {
            reportReview.result = result
            reportReview.errorText = result.error || ""
            const entries = (result.entries || []).map(e => ({line:e.line, text:e.original, kind:e.kind, row:e}))
            const unknown = (result.unknown || []).map(e => ({line:e.line, text:e.text, kind:"unrecognised"}))
            reportReview.entries = entries.concat(unknown)
            if (root.reportHistoryProbe) console.warn("PROBE lcr reopened " + result.total + " " + result.unknownTotal + " " + reportReview.errorText)
            if (root.reportProbe) console.warn("PROBE lcr ready " + result.total + " " + result.unknownTotal + " " + reportReview.entries.length + " " + reportReview.errorText)
            if (root.reportProbeSave && result.archiveReady) reportReview.saveSnapshot()
            if (root.reportProbeFind && (result.entries || []).length) reportReview.findCandidates(result.entries[0])
        }
        function onContestReportCandidatesFinished(result) {
            reportCandidates.result=result
            reportCandidates.errorText=result.error || ""
            if (root.reportProbeFind) console.warn("PROBE lcr candidates " + (result.candidates || []).length + " " + reportCandidates.errorText)
            if (root.reportProbeFind && (result.candidates || []).length) console.warn("PROBE lcr basis " + result.candidates[0].matchBasis + " call " + result.candidates[0].call)
            if (root.reportProbeWindow && result.toleranceMinutes === 0) {
                console.warn("PROBE lcr exact " + (result.candidates || []).length)
                candidateTolerance.value=1
                Qt.callLater(() => retryCandidateSearch.clicked())
                return
            }
            if (root.reportProbeWindow) {
                console.warn("PROBE lcr window " + result.toleranceMinutes + " count " + (result.candidates || []).length)
                if ((result.candidates || []).length) console.warn("PROBE lcr closest " + result.candidates[0].utc + " truncated " + result.truncated)
            }
            if ((root.reportProbeOpen || root.reportProbeWindow) && (result.candidates || []).length) {
                const id=result.candidates[0].id
                reportCandidates.openCandidate(result.candidates[0])
                Qt.callLater(() => console.warn("PROBE lcr opened " + window.probeQsoDialogOpen(id)))
            }
        }
        function onContestReportHistoryFinished(result) {
            reportHistory.result = result
            reportHistory.errorText = result.error || ""
            if (root.reportHistoryProbe) {
                console.warn("PROBE lcr history " + (result.reports || []).length + " " + reportHistory.errorText)
                if ((result.reports || []).length) {
                    if (root.reportExportProbePath) reportHistory.exportSelected(result.reports[0], root.probeLocalFileUrl(root.reportExportProbePath))
                    else reportHistory.openSelected(result.reports[0])
                }
            }
        }
        function onContestReportExportFinished(success, message) {
            reportHistory.statusText = message
            reportHistory.statusSuccess = success
            if (root.reportExportProbePath) console.warn("PROBE lcr exported " + success + " " + message)
        }
        function onContestReportArchiveFinished(success, message) {
            reportReview.saveMessage = message
            reportReview.saveSuccess = success
            if (root.reportProbeSave) console.warn("PROBE lcr archive " + success + " " + message)
        }
    }
    readonly property var session: { revision; return decolog.activation.state }
    readonly property var recent: { revision; return decolog.activation.recentQsos(14) }
    readonly property var rate: { revision; return decolog.activation.rate() }
    // Punti, moltiplicatori e punteggio secondo il regolamento del contest.
    readonly property var scoring: { revision; return decolog.activation.score() }
    readonly property bool running: decolog.activation.active
    property var experimentalSelection: ({})
    readonly property var experimentalGrant: { const status=decolog.net.durableSerialStatus; return decolog.net.durableSerialGrantForQso() }
    function serialForExchange() { return useExperimentalSerial.checked ? String(experimentalSelection.serial || "") : String(root.session.nextSerial || 1) }
    function bandGrantMatchesTuning(grantBand, entryBand, connected, frequencyHz, secondFocus) {
        if (secondFocus) return false
        if (!grantBand || !entryBand || grantBand.toLowerCase()!==entryBand.toLowerCase()) return false
        if (!connected) return true
        const actual=frequencyHz>0 ? decolog.bandForFrequency(String(frequencyHz/1000000)) : ""
        return !!actual && actual.toLowerCase()===grantBand.toLowerCase()
    }
    function selectedGrantCurrent() {
        if (!useExperimentalSerial.checked) return true
        const current=decolog.net.durableSerialGrantForQso(), selected=root.experimentalSelection
        const second=decolog.so2r.enabled && decolog.so2r.focus===2
        return !!selected.serial && current.serial===selected.serial && current.scope===selected.scope && current.authority===selected.authority && current.requester===selected.requester && current.requestId===selected.requestId && current.bandEvent===selected.bandEvent && current.band===selected.band && (!current.bandEvent || root.bandGrantMatchesTuning(current.band,root.band,decolog.rig.connected,decolog.rig.frequencyHz,second))
    }
    function sendContestMacro(index,direct) {
        if (useExperimentalSerial.checked && experimentalSelection.bandEvent && decolog.so2r.enabled && decolog.so2r.focus===2) {
            message.text=qsTr("Band-scoped serial macros are unavailable while radio 2 has focus; select radio 1."); return
        }
        if (!selectedGrantCurrent()) { message.text=qsTr("The selected serial grant changed; review it before transmitting."); return }
        if (direct) decolog.rig.sendMacro(index,cwPanel.cwContext()); else decolog.functionKey(index,cwPanel.cwContext())
    }
    function probeBandGrantGuard() {
        useExperimentalSerial.checked=true
        root.band="40m"; const wrong=root.selectedGrantCurrent()
        root.band="20m"; const correct=root.selectedGrantCurrent()
        useExperimentalSerial.checked=false
        return {wrong:wrong,correct:correct,grantText:useExperimentalSerial.text,rigMatch:root.bandGrantMatchesTuning("20m","20m",true,14050000,false),rigMismatch:root.bandGrantMatchesTuning("20m","20m",true,7050000,false),rigUnknown:root.bandGrantMatchesTuning("20m","20m",true,0,false),offline:root.bandGrantMatchesTuning("20m","20m",false,0,false),secondFocus:root.bandGrantMatchesTuning("20m","20m",true,14050000,true)}
    }
    function probeExperimentalSerial() {
        useExperimentalSerial.checked=true
        const macro=cwPanel.cwContext().nr, saved=root.experimentalSelection
        root.experimentalSelection=Object.assign({},saved,{serial:11})
        root.sendContestMacro(0,false)
        const staleRejected=message.text.indexOf("selected serial grant changed")>=0
        root.experimentalSelection=saved; callField.text="K1CONTEST"; rcvdNr.text="5"; root.logQso()
        return {macro:macro,staleRejected:staleRejected,error:message.text}
    }

    property string band: ""
    property string mode: ""

    width: 1080
    height: 660
    minimumWidth: 820
    minimumHeight: 520
    visible: true
    title: qsTr("DecoDXLog — Contest")
    surfaceColor: Theme.bgDeep
    transientParent: null
    modality: Qt.NonModal

    OnScreen { target: root }

    // Niente barra di Windows: la testata e' la nostra, piu' bassa, con gli
    // stessi comandi. Si sposta dalla testata e si ridimensiona dai bordi.
    flags: Qt.Window | Qt.FramelessWindowHint | Qt.WindowMinimizeButtonHint | Qt.WindowMaximizeButtonHint
    header: WindowTitleBar { window: root; cornerRadius: root.frameRadius }
    WindowChrome {
        window: root
        parent: root.contentItem.parent
        dragHeight: Theme.panelHeight
        cornerRadius: root.frameRadius
    }

    Settings {
        id: windowSettings
        category: "contestWindow"
        property alias width: root.width
        property alias height: root.height
        // Anche la posizione: se la finestra sta sul secondo schermo, e' li'
        // che deve riaprirsi.
        property alias windowX: root.x
        property alias windowY: root.y
        property alias band: root.band
        property alias mode: root.mode
        property alias audioFolder: contestAudioDialog.folder
    }
    function persistTransferPlacement() {
        windowSettings.setValue("width", root.width); windowSettings.setValue("height", root.height)
        windowSettings.setValue("windowX", root.x); windowSettings.setValue("windowY", root.y)
        windowSettings.setValue("band", root.band); windowSettings.setValue("mode", root.mode)
        windowSettings.setValue("audioFolder", contestAudioDialog.folder)
        windowSettings.sync()
    }

    Connections {
        target: decolog
        function onLogChanged() {
            root.revision++; root.comparisonLogRevision++; contestComparison.result=({})
            if (contestComparison.goalsLoaded) { contestComparison.invalidateGoals(); contestComparison.goalMessage=qsTr("Log changed; load goals again before saving.") }
        }
    }
    Connections {
        target: decolog.activation
        function onChanged() { root.revision++ }
    }
    Timer {
        running: root.running
        interval: 15000
        repeat: true
        onTriggered: root.revision++
    }

    // Il modo di partenza: quello della sessione, o quello che dice il nome
    // della gara (CQ-WW-SSB e' in fonia), o quello della radio. Prima partiva
    // sempre in CW, anche in una gara in SSB, con il 599 al posto del 59.
    function startingMode() {
        if (root.session.mode)
            return root.session.mode
        const id = String(root.session.contestId || "").toUpperCase()
        if (id.endsWith("-SSB") || id.endsWith("-PH") || id.endsWith("-PHONE"))
            return "SSB"
        if (id.endsWith("-RTTY"))
            return "RTTY"
        if (id.endsWith("-CW"))
            return "CW"
        const rig = String(decolog.shownMode || "").toUpperCase()
        if (rig === "LSB" || rig === "USB" || rig === "SSB" || rig === "AM" || rig === "FM")
            return "SSB"
        if (rig === "CW" || rig === "CW-R" || rig === "RTTY" || rig === "JTTY" || rig === "FT8" || rig === "FT4" || rig === "FT2")
            return rig === "CW-R" ? "CW" : rig
        return "CW"
    }

    Component.onCompleted: {
        if (root.band.length === 0)
            root.band = root.session.band || "20m"
        if (root.mode.length === 0)
            root.mode = root.startingMode()
        sentRst.text = root.mode === "SSB" ? "59" : "599"
        rcvdRst.text = sentRst.text
        callField.forceActiveFocus()
    }

    // Quello che non va nello scambio ricevuto, mentre lo si scrive: vuoto
    // finche' il campo e' vuoto, perche' avvisare prima che si scriva e' rumore.
    readonly property string exchangeProblem: {
        revision
        if (!running || rcvdNr.text.trim().length === 0)
            return ""
        return decolog.activation.checkExchange(rcvdNr.text)
    }
    readonly property bool duplicate: callField.text.trim().length > 0
                                      && decolog.activation.wouldDuplicate(callField.text, root.band, root.mode)

    function openCabrillo() { cabrilloDialog.openDialog() }

    // Un clic su uno spot del cluster riempie l'inserimento, come nel banco.
    Connections {
        target: decolog.cluster
        function onSpotPicked(call, band, mode, freqKhz) {
            if (!call || call.length === 0)
                return
            callField.text = call.toUpperCase()
            const b = bandBox.bands.indexOf(band)
            if (b >= 0) {
                root.band = band
                bandBox.currentIndex = b
            }
            const m = mode === "LSB" || mode === "USB" || mode === "AM" || mode === "FM" ? "SSB" : mode
            const mi = modeBox.modes.indexOf(m)
            if (mi >= 0 && m !== root.mode) {
                root.mode = m
                modeBox.currentIndex = mi
                sentRst.text = m === "SSB" ? "59" : "599"
                rcvdRst.text = sentRst.text
            }
            root.raise()
            root.requestActivate()
            root.goToExchange()
        }
    }

    // Lo scambio che la stazione mandera', scritto da solo mentre si batte il
    // nominativo: la zona dal paese, o quello che ha mandato l'ultima volta
    // (la provincia, la sezione, la zona di una HQ). Si sostituisce solo un
    // campo vuoto o gia' riempito da qui: quello scritto a mano non si tocca.
    // Il progressivo non si puo' sapere prima, e resta da scrivere.
    property string autoFrom: ""
    property bool settingAuto: false
    function suggestExchange() {
        if (!root.running)
            return
        if (rcvdNr.text.length > 0 && root.autoFrom === "")
            return
        const s = decolog.activation.suggestExchange(callField.text.trim())
        root.settingAuto = true
        rcvdNr.text = s.value || ""
        root.settingAuto = false
        root.autoFrom = rcvdNr.text.length > 0 ? s.from : ""
    }
    Timer { id: suggestTimer; interval: 200; onTriggered: root.suggestExchange() }
    // Il nome del campo dice da dove viene quello che c'e' dentro.
    function exchangeLabelText() {
        const base = root.scoring.exchangeLabel || qsTr("Nr r")
        return root.autoFrom === "log" ? qsTr("%1 · log").arg(base)
             : root.autoFrom === "history" ? qsTr("%1 · history").arg(base)
             : root.autoFrom === "cty" ? qsTr("%1 · country").arg(base)
             : base
    }
    // Si passa allo scambio con tutto selezionato: se il suggerimento va bene
    // si preme Invio, se no si scrive sopra.
    function goToExchange() {
        suggestTimer.stop()
        root.suggestExchange()
        rcvdNr.forceActiveFocus()
        rcvdNr.selectAll()
    }

    // La radio va dove si sceglie: cambiando banda, sulla frequenza di quella
    // banda (l'ultima usata li', o l'inizio del segmento del modo); cambiando
    // modo, il modo — e per i digitali anche la frequenza di chiamata. E al
    // contrario, se si gira la manopola della radio l'inserimento la segue.
    property var bandMemory: ({})
    // Subito dopo un cambio chiesto da qui la radio ci mette un attimo: nel
    // frattempo non si segue quello che dice, se no il menu tornerebbe indietro.
    property double lastQsy: 0
    // La memoria e' per banda e modo, come il tasto band stack delle radio:
    // tornando sui 20 metri in SSB si ritrova la frequenza lasciata li' in
    // SSB, non quella del CW.
    function memoryKey(band, mode) {
        const m = ["LSB", "USB", "AM", "FM"].indexOf(mode) >= 0 ? "SSB" : mode
        return band + "|" + m
    }
    function qsyTo(band, mode) {
        root.lastQsy = Date.now()
        const here = parseFloat(decolog.shownFrequency || "0")
        const hereBand = here > 0 ? decolog.bandForFrequency(String(here)) : ""
        const hereMode = String(decolog.shownMode || "").toUpperCase()
        if (hereBand.length > 0 && hereMode.length > 0)
            root.bandMemory[root.memoryKey(hereBand, hereMode)] = here
        let mhz = root.bandMemory[root.memoryKey(band, mode)] || decolog.bandFrequency(band, mode)
        if (mhz <= 0)
            mhz = here
        decolog.tuneTo(mhz, mode)
    }
    Connections {
        target: decolog
        function onTuningChanged() {
            if (Date.now() - root.lastQsy < 2500)
                return
            const f = parseFloat(decolog.shownFrequency || "0")
            const b = f > 0 ? decolog.bandForFrequency(String(f)) : ""
            if (b.length > 0 && b !== root.band && bandBox.bands.indexOf(b) >= 0) {
                root.band = b
                bandBox.currentIndex = bandBox.bands.indexOf(b)
            }
            const raw = String(decolog.shownMode || "").toUpperCase()
            const m = raw === "LSB" || raw === "USB" || raw === "AM" || raw === "FM" ? "SSB"
                    : raw === "CW-R" ? "CW" : raw
            const i = modeBox.modes.indexOf(m)
            if (i >= 0 && m !== root.mode) {
                root.mode = m
                modeBox.currentIndex = i
                sentRst.text = m === "SSB" ? "59" : "599"
                rcvdRst.text = sentRst.text
            }
        }
    }

    function clearEntry() {
        callField.text = ""
        rcvdRst.text = root.mode === "SSB" ? "59" : "599"
        rcvdNr.text = ""
        message.text = ""
        callField.forceActiveFocus()
    }

    function logQso() {
        const call = callField.text.trim()
        if (call.length < 3) {
            message.text = qsTr("The callsign is too short")
            return
        }
        const now = decolog.utcNow()
        const error = decolog.logManualQso({
            call: call, date: now.date, time: now.time,
            band: root.band, mode: root.mode,
            rst_sent: sentRst.text, rst_rcvd: rcvdRst.text,
            srx: rcvdNr.text, experimental_serial:useExperimentalSerial.checked, experimental_serial_grant:root.experimentalSelection
        })
        // Lo scambio storto non ferma il QSO — la stazione e' gia' passata — ma
        // si dice, cosi' si corregge adesso invece che a spoglio fatto.
        if (root.exchangeProblem.length > 0)
            message.text = root.exchangeProblem
        if (error.length > 0) {
            message.text = error
            return
        }
        useExperimentalSerial.checked=false
        root.clearEntry()
    }

    component Tile: Rectangle {
        property string label: ""
        property string value: ""
        property color tone: Theme.textPrimary
        implicitWidth: 120
        implicitHeight: 52
        radius: 5
        color: Theme.bgMedium
        border.width: 1
        border.color: Theme.borderSoft
        Column {
            anchors.centerIn: parent
            spacing: 2
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                text: parent.parent.label
                color: Theme.textSecondary
                font.family: Theme.monoFamily
                font.pixelSize: 10
            }
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                text: parent.parent.value
                color: parent.parent.tone
                font.family: Theme.monoFamily
                font.pixelSize: 18
                font.bold: true
            }
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 12
        spacing: 10

        // ── Sessione ────────────────────────────────────────────────────────
        RowLayout {
            Layout.fillWidth: true
            spacing: 10
            Text {
                text: root.running ? root.session.title || qsTr("Session") : qsTr("No session open")
                color: root.running ? Theme.textPrimary : Theme.warningColor
                font.family: Theme.monoFamily
                font.pixelSize: 15
                font.bold: true
            }
            Text {
                visible: root.running
                text: "· " + (root.session.elapsed || "") + " · " + qsTr("next number %1").arg(root.serialForExchange() || qsTr("Unavailable"))
                color: Theme.textSecondary
                font.pixelSize: 12
            }
            Item { Layout.fillWidth: true }
            GlassButton {
                visible: !root.running
                text: qsTr("Open a session…")
                tone: Theme.primaryColor
                filled: true
                buttonHeight: 26
                fontPixelSize: 12
                onClicked: window.openActivation()
            }
        }

        // ── Contatori ───────────────────────────────────────────────────────
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Tile { label: qsTr("QSO"); value: String(root.session.qsoCount || 0); tone: Theme.primaryColor }
            Tile { label: qsTr("Calls"); value: String(root.session.uniqueCalls || 0) }
            Tile { label: qsTr("DXCC"); value: String(root.rate.dxcc || 0); tone: Theme.accentColor }
            Tile { label: qsTr("Grids"); value: String(root.rate.grids || 0) }
            Tile { label: qsTr("Last 10 min"); value: String(root.rate.last10 || 0) }
            Tile {
                label: qsTr("QSO/h")
                value: String(root.rate.perHour10 || 0)
                tone: (root.rate.perHour10 || 0) >= 60 ? Theme.accentColor : Theme.textPrimary
            }
            Tile { label: qsTr("Last hour"); value: String(root.rate.last60 || 0) }
            Tile {
                visible: root.scoring.valid
                label: qsTr("Points")
                value: String(root.scoring.points || 0)
            }
            Tile {
                visible: root.scoring.valid
                label: qsTr("Mult")
                value: String(root.scoring.multipliers || 0)
                tone: Theme.warningColor
            }
            Tile {
                visible: root.scoring.valid
                label: qsTr("Score")
                value: String(root.scoring.score || 0)
                tone: Theme.accentColor
            }
            Item { Layout.fillWidth: true }
        }

        // ── Riga di battitura ───────────────────────────────────────────────
        GlassPanel {
            Layout.fillWidth: true
            Layout.preferredHeight: 130
            title: qsTr("New QSO · Enter logs · Esc clears · Tab moves")
            dotColor: root.duplicate ? Theme.errorColor : Theme.accentColor

            RowLayout {
                anchors.fill: parent
                spacing: 12

                LabeledField {
                    label: qsTr("Band")
                    StyledComboBox {
                        id: bandBox
                        Layout.preferredWidth: 110
                        readonly property var bands: ["160m", "80m", "60m", "40m", "30m", "20m", "17m",
                                                      "15m", "12m", "10m", "6m", "2m", "70cm"]
                        model: bands
                        currentIndex: Math.max(0, bands.indexOf(root.band))
                        onActivated: {
                            root.band = bands[currentIndex]
                            root.qsyTo(root.band, root.mode)
                        }
                    }
                }
                LabeledField {
                    label: qsTr("Mode")
                    StyledComboBox {
                        id: modeBox
                        Layout.preferredWidth: 110
                        readonly property var modes: ["CW", "SSB", "RTTY", "JTTY", "FT2", "FT8", "FT4", "PSK31"]
                        model: modes
                        currentIndex: Math.max(0, modes.indexOf(root.mode))
                        onActivated: {
                            root.mode = modes[currentIndex]
                            sentRst.text = root.mode === "SSB" ? "59" : "599"
                            rcvdRst.text = sentRst.text
                            root.qsyTo(root.band, root.mode)
                        }
                    }
                }
                LabeledField {
                    label: qsTr("Callsign")
                    StyledTextField {
                        id: callField
                        Layout.preferredWidth: 190
                        uppercase: true
                        fieldHeight: 38
                        font.pixelSize: 20
                        accentBorder: root.duplicate ? Theme.errorColor : Theme.primaryColor
                        onTextChanged: {
                            decolog.lookupCall = text
                            suggestTimer.restart()
                        }
                        Keys.onSpacePressed: rcvdRst.forceActiveFocus()
                    }
                }
                LabeledField {
                    label: qsTr("RST s")
                    StyledTextField {
                        id: sentRst
                        Layout.preferredWidth: 80
                        fieldHeight: 38
                        text: "599"
                    }
                }
                LabeledField {
                    label: qsTr("Nr s")
                    StyledTextField {
                        Layout.preferredWidth: 90
                        fieldHeight: 38
                        readOnly: true
                        text: root.session.serialEnabled ? (root.serialForExchange() || qsTr("Unavailable")) : "—"
                    }
                }
                LabeledField {
                    label: qsTr("RST r")
                    StyledTextField {
                        id: rcvdRst
                        Layout.preferredWidth: 80
                        fieldHeight: 38
                        text: "599"
                    }
                }
                LabeledField {
                    // Il nome del campo lo decide il contest: zona, provincia,
                    // sezione o numero. Scrivere "59 14" dove ci vuole una
                    // provincia e' l'errore che si scopre a spoglio fatto.
                    label: root.exchangeLabelText()
                    StyledTextField {
                        id: rcvdNr
                        Layout.preferredWidth: 130
                        onTextChanged: if (!root.settingAuto) root.autoFrom = ""
                        color: root.autoFrom.length > 0 ? Theme.accentColor : Theme.textPrimary
                        fieldHeight: 38
                        uppercase: true
                        accentBorder: root.exchangeProblem.length > 0 ? Theme.warningColor
                                                                      : Theme.primaryColor
                    }
                }
                GlassButton {
                    Layout.alignment: Qt.AlignBottom
                    Layout.bottomMargin: 2
                    text: qsTr("Log")
                    tone: Theme.accentColor
                    filled: true
                    buttonHeight: 38
                    // Un nominativo scritto e' un nominativo buono: la lunghezza
                    // non la decide il log.
                    enabled: root.running && callField.text.trim().length > 0
                    onClicked: root.logQso()
                }
                Item { Layout.fillWidth: true }
            }
        }

        CheckBox {
            id:useExperimentalSerial
            Layout.fillWidth:true
            visible:root.session.serialEnabled && (decolog.net.durableSerialStatus || "").length>0
            property var shownGrant: checked ? root.experimentalSelection : root.experimentalGrant
            onCheckedChanged:root.experimentalSelection=checked ? Object.assign({},root.experimentalGrant) : ({})
            text:shownGrant.serial ? (shownGrant.bandEvent ? qsTr("Use experimental serial %1 · band %2 · event %3 · authority %4").arg(shownGrant.serial).arg(shownGrant.band).arg(shownGrant.bandEvent).arg(shownGrant.authority) : qsTr("Use experimental serial %1 · scope %2 · authority %3").arg(shownGrant.serial).arg(shownGrant.scope).arg(shownGrant.authority)) : qsTr("Use experimental serial: no grant available")
            contentItem:Text { text:useExperimentalSerial.text; color:Theme.warningColor; wrapMode:Text.WordWrap; leftPadding:useExperimentalSerial.indicator.width+6 }
        }
        Text { Layout.fillWidth:true; visible:useExperimentalSerial.visible && useExperimentalSerial.checked; color:Theme.warningColor; wrapMode:Text.WordWrap; font.pixelSize:11
            text:qsTr("UDP IDs are unauthenticated; multiple authorities can issue the same number. Verify before transmitting.") }

        //  Macro CW: il manipolatore lo fa la radio, via Hamlib.
        GlassPanel {
            id: cwPanel
            Layout.fillWidth: true
            Layout.preferredHeight: 112
            visible: decolog.rig.enabled
            title: qsTr("CW macros")
            dotColor: decolog.rig.connected ? Theme.accentColor : Theme.textSecondary

            // Quello che serve alle macro per riempire i buchi.
            function cwContext() {
                return {
                    call: callField.text.trim(),
                    rst: sentRst.text.trim(),
                    nr: root.session.serialEnabled ? root.serialForExchange() : "",
                    exch: rcvdNr.text.trim()
                }
            }

            headerTools: [
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: decolog.rig.connected
                          ? "%1 %2".arg(decolog.rig.frequencyLabel).arg(decolog.rig.mode)
                          : decolog.rig.status
                    color: decolog.rig.connected ? Theme.textSecondary : Theme.warningColor
                    font.family: Theme.monoFamily
                    font.pixelSize: 11
                },
                GlassButton {
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("Stop")
                    tone: Theme.errorColor
                    buttonHeight: 22
                    fontPixelSize: 11
                    onClicked: decolog.rig.stop()
                },
                GlassButton {
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("Edit macros")
                    buttonHeight: 22
                    fontPixelSize: 11
                    onClicked: oneMacroEditor.openAll()
                }
            ]

            ColumnLayout {
                anchors.fill: parent
                spacing: 6

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 6
                    Repeater {
                        model: decolog.rig.macros
                        CwMacroKey {
                            required property var modelData
                            required property int index
                            macroIndex: index
                            Layout.fillWidth: true
                            Layout.preferredWidth: 1
                            Layout.minimumWidth: 0
                            macro: modelData
                            keyHeight: 30
                            fontPixelSize: 12
                            sendEnabled: (decolog.rig.connected || decolog.rig.keyerOn) && decolog.rig.canKeyCw
                            tone: decolog.rig.activeMacroIndex === index ? Theme.accentColor : "transparent"
                            onSendRequested: (i) => root.sendContestMacro(i,true)
                            onEditRequested: (i) => oneMacroEditor.openFor(i)
                        }
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    Text {
                        text: qsTr("Speed")
                        color: Theme.textSecondary
                        font.pixelSize: 11
                    }
                    // La manopola della velocita': il manipolatore e' quello della
                    // radio, qui si dice solo quanto deve andare svelto.
                    Slider {
                        Layout.fillWidth: true
                        from: 10
                        to: 45
                        stepSize: 1
                        value: decolog.rig.wpm
                        enabled: decolog.rig.connected
                        onMoved: decolog.rig.wpm = Math.round(value)
                    }
                    Text {
                        text: qsTr("%1 wpm").arg(decolog.rig.wpm)
                        color: Theme.textPrimary
                        font.family: Theme.monoFamily
                        font.pixelSize: 12
                        font.bold: true
                    }
                }
            }
        }

        // I tasti funzione mandano le macro, come in ogni log da contest.
        Repeater {
            model: 8
            Item {
                required property int index
                Shortcut {
                    sequence: "F" + (index + 1)
                    enabled: decolog.rig.enabled && decolog.rig.connected && decolog.rig.canKeyCw
                    onActivated: root.sendContestMacro(index,false)
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 10
            Rectangle {
                visible: root.duplicate
                implicitWidth: 90
                implicitHeight: 24
                radius: 4
                color: Qt.alpha(Theme.errorColor, 0.2)
                border.width: 1
                border.color: Theme.errorColor
                Text {
                    anchors.centerIn: parent
                    text: qsTr("DUPE")
                    color: Theme.errorColor
                    font.family: Theme.monoFamily
                    font.pixelSize: 13
                    font.bold: true
                }
            }
            Text {
                readonly property var info: decolog.callInfo
                text: info.call === callField.text.trim().toUpperCase()
                      ? [info.country,
                         (info.count || 0) > 0 ? qsTr("worked %1×").arg(info.count) : qsTr("new station"),
                         info.distanceKm ? qsTr("%1 km · %2°").arg(Math.round(info.distanceKm)).arg(Math.round(info.bearing || 0)) : ""
                        ].filter(s => s).join(" · ")
                      : ""
                color: (decolog.callInfo.count || 0) > 0 ? Theme.textSecondary : Theme.accentColor
                font.pixelSize: 12
                elide: Text.ElideRight
                Layout.fillWidth: true
            }
            Text {
                id: message
                color: Theme.errorColor
                font.pixelSize: 12
                elide: Text.ElideRight
                Layout.maximumWidth: 380
            }
        }

        // ── Come va, banda per banda ────────────────────────────────────────
        //
        // Nei contest i moltiplicatori si contano per banda: sapere che sui 20
        // ce ne sono trenta e sugli 80 due e' quello che dice dove andare.
        GlassPanel {
            Layout.fillWidth: true
            Layout.preferredHeight: 92
            visible: root.scoring.valid && (root.scoring.bands || []).length > 0
            title: qsTr("Band by band · QSO, points, multipliers")

            RowLayout {
                anchors.fill: parent
                anchors.margins: 8
                spacing: 8
                Repeater {
                    model: root.scoring.bands || []
                    Rectangle {
                        required property var modelData
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        radius: 4
                        color: modelData.band === root.band ? Theme.rowMatchBg : Theme.bgDeep
                        border.color: modelData.band === root.band ? Theme.accentColor : Theme.borderSoft

                        ColumnLayout {
                            anchors.centerIn: parent
                            spacing: 1
                            Text {
                                Layout.alignment: Qt.AlignHCenter
                                text: modelData.band
                                color: Theme.textPrimary
                                font.family: Theme.monoFamily
                                font.pixelSize: 13
                                font.bold: true
                            }
                            Text {
                                Layout.alignment: Qt.AlignHCenter
                                text: qsTr("%1 QSO").arg(modelData.qsos || 0)
                                color: Theme.textSecondary
                                font.pixelSize: 11
                            }
                            Text {
                                Layout.alignment: Qt.AlignHCenter
                                text: qsTr("%1 pt · %2 mult").arg(modelData.points || 0)
                                                             .arg(modelData.multipliers || 0)
                                color: Theme.primaryColor
                                font.family: Theme.monoFamily
                                font.pixelSize: 11
                            }
                        }
                    }
                }
                Item { Layout.fillWidth: true; visible: (root.scoring.bands || []).length < 3 }
            }
        }

        // ── Ultimi QSO ──────────────────────────────────────────────────────
        GlassPanel {
            Layout.fillWidth: true
            Layout.fillHeight: true
            title: qsTr("Last QSOs of the session")

            ListView {
                anchors.fill: parent
                clip: true
                model: root.recent
                ScrollBar.vertical: ScrollBar {}
                delegate: RowLayout {
                    required property var modelData
                    width: ListView.view.width
                    spacing: 0
                    Repeater {
                        model: [{ v: modelData.time, w: 70 }, { v: modelData.call, w: 130, bold: true },
                                { v: modelData.band, w: 70 }, { v: modelData.mode, w: 80 },
                                { v: modelData.rstSent, w: 60 }, { v: modelData.rstRcvd, w: 60 }]
                        Text {
                            required property var modelData
                            Layout.preferredWidth: modelData.w
                            text: modelData.v || "—"
                            color: modelData.bold ? Theme.textPrimary : Theme.textSecondary
                            font.family: Theme.monoFamily
                            font.pixelSize: 13
                            font.bold: modelData.bold === true
                        }
                    }
                    GlassButton { text:qsTr("Audio…"); buttonHeight:24; fontPixelSize:11
                        onClicked:root.openAudioForQso(modelData) }
                    Text {
                        Layout.fillWidth: true
                        text: modelData.country || ""
                        color: Theme.textSecondary
                        font.pixelSize: 12
                        elide: Text.ElideRight
                    }
                }

                Text {
                    anchors.centerIn: parent
                    visible: root.recent.length === 0
                    text: qsTr("No QSO in this session yet.")
                    color: Theme.textSecondary
                    font.pixelSize: 12
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            GlassButton {
                text: qsTr("Cabrillo…")
                tone: Theme.primaryColor
                filled: true
                buttonHeight: 26
                fontPixelSize: 12
                enabled: root.running && (root.session.qsoCount || 0) > 0
                onClicked: cabrilloDialog.openDialog()
            }
            GlassButton {
                text: qsTr("ADIF of the session…")
                buttonHeight: 26
                fontPixelSize: 12
                enabled: root.running && (root.session.qsoCount || 0) > 0
                onClicked: adifDialog.open()
            }
            GlassButton {
                text: qsTr("Review CQ WW report…"); buttonHeight: 26; fontPixelSize: 12
                enabled: !decolog.activation.contestReportBusy
                onClicked: contestReportFile.open()
            }
            GlassButton { text:qsTr("Compare periods…"); buttonHeight:26; fontPixelSize:12
                enabled:!decolog.activation.contestReportBusy
                onClicked: { comparisonContest.text=root.session.contestId || ""; contestComparison.open() } }
            GlassButton { text:qsTr("Report history…"); buttonHeight:26; fontPixelSize:12
                enabled:!decolog.activation.contestReportBusy
                onClicked:reportHistory.openHistory() }
            GlassButton { text: decolog.contestAudio.recording ? qsTr("Audio recording…") : qsTr("Session audio…"); buttonHeight:26; fontPixelSize:12
                onClicked: contestAudioDialog.open() }
            Item { Layout.fillWidth: true }
            Text {
                text: qsTr("Enter logs · Esc clears · space moves to the report")
                color: Theme.textSecondary
                font.pixelSize: 11
            }
        }
    }

    // Invio e Esc valgono ovunque nella finestra.
    Shortcut { sequence: "Return"; enabled: !contestComparison.visible && !contestAudioDialog.visible && !contestAudioFolder.visible && !contestAudioPlaybackFile.visible && !contestAudioRecoveryFile.visible && !partialAudioDialog.visible && !reportReview.visible && !reportHistory.visible && !contestReportFile.visible && !contestReportExportFile.visible; onActivated: root.logQso() }
    Shortcut { sequence: "Enter"; enabled: !contestComparison.visible && !contestAudioDialog.visible && !contestAudioFolder.visible && !contestAudioPlaybackFile.visible && !contestAudioRecoveryFile.visible && !partialAudioDialog.visible && !reportReview.visible && !reportHistory.visible && !contestReportFile.visible && !contestReportExportFile.visible; onActivated: root.logQso() }
    Shortcut { sequence: "Esc"; enabled: !contestComparison.visible && !contestAudioDialog.visible && !contestAudioFolder.visible && !contestAudioPlaybackFile.visible && !contestAudioRecoveryFile.visible && !partialAudioDialog.visible && !reportReview.visible && !reportHistory.visible && !contestReportFile.visible && !contestReportExportFile.visible; onActivated: root.clearEntry() }

    FileDialog {
        id: contestReportExportFile
        property var selectedReport: ({})
        title:qsTr("Export original report")
        fileMode:FileDialog.SaveFile
        defaultSuffix:"rpt"
        nameFilters:[qsTr("Text reports (*.rpt *.txt)"),qsTr("All files (*)")]
        onAccepted:reportHistory.exportSelected(selectedReport, selectedFile)
    }
    FileDialog {
        id: contestReportFile
        title: qsTr("Choose a CQ WW log checking report")
        fileMode: FileDialog.OpenFile
        nameFilters: [qsTr("Text reports (*.rpt *.txt)"), qsTr("All files (*)")]
        onAccepted: root.inspectContestReport(selectedFile, false)
    }
    DialogFrame {
        id: reportHistory
        property var result: ({})
        property var previousPages: []
        property real beforeId: 0
        property string errorText: ""
        property string statusText: ""
        property bool statusSuccess: false
        function exportSelected(row, destination) {
            statusText=""
            if (!decolog.activation.startContestReportExport(row.id,row.sha256,destination)) {
                statusSuccess=false; statusText=qsTr("Cannot export: reload history and choose a destination other than the log database.")
            }
        }
        dialogKey:"contestReportHistory"; width:760; height:520
        title:qsTr("Archived CQ WW reports"); dotColor:Theme.primaryColor
        function loadPage(before) {
            result=({}); errorText=""; beforeId=before
            if (!decolog.activation.startContestReportHistory(before)) errorText=qsTr("Cannot load report history.")
        }
        function openHistory() { previousPages=[]; statusText=""; open(); loadPage(0) }
        function openSelected(row) {
            reportReview.result=({}); reportReview.entries=[]; reportReview.errorText=""; reportReview.saveMessage=""
            if (!decolog.activation.startArchivedContestReportPreview(row.id,row.sha256)) {
                errorText=qsTr("The log or report changed; reload the history."); return
            }
            close(); reportReview.open()
        }
        ColumnLayout {
            anchors.fill:parent; spacing:8
            Text { Layout.fillWidth:true; wrapMode:Text.WordWrap; color:Theme.textSecondary
                text:qsTr("Original report copies in the current log. Opening a copy does not change QSO.") }
            Text { Layout.fillWidth:true; wrapMode:Text.WordWrap; color:Theme.errorColor; visible:reportHistory.errorText.length>0; text:reportHistory.errorText }
            Text { visible:decolog.activation.contestReportBusy; color:Theme.textSecondary; text:qsTr("Loading…") }
            ListView {
                id:historyRows; Layout.fillWidth:true; Layout.fillHeight:true; clip:true; model:reportHistory.result.reports || []
                ScrollBar.vertical:PanelScrollBar {}
                delegate:RowLayout {
                    required property var modelData; width:historyRows.width; spacing:8
                    Text { Layout.fillWidth:true; color:Theme.textPrimary; elide:Text.ElideRight
                        text:modelData.importedAt + " · " + modelData.ownCall + " · " + modelData.contest + " · " + modelData.filename }
                    GlassButton { text:qsTr("Export"); enabled:!decolog.activation.contestReportBusy
                        onClicked:{ contestReportExportFile.selectedReport=modelData; contestReportExportFile.open() } }
                    GlassButton { text:qsTr("Review"); enabled:!decolog.activation.contestReportBusy; onClicked:reportHistory.openSelected(modelData) }
                }
            }
            Text { Layout.fillWidth:true; wrapMode:Text.WordWrap; visible:reportHistory.statusText.length>0
                color:reportHistory.statusSuccess ? Theme.accentColor : Theme.errorColor; text:reportHistory.statusText }
            RowLayout {
                Layout.fillWidth:true
                GlassButton { text:qsTr("Previous"); enabled:reportHistory.previousPages.length>0 && !decolog.activation.contestReportBusy
                    onClicked:{ const pages=reportHistory.previousPages.slice(); const before=pages.pop(); reportHistory.previousPages=pages; reportHistory.loadPage(before) } }
                GlassButton { text:qsTr("Next"); enabled:!!reportHistory.result.hasMore && !decolog.activation.contestReportBusy && (reportHistory.result.reports || []).length>0
                    onClicked:{ const rows=reportHistory.result.reports; const pages=reportHistory.previousPages.slice(); pages.push(reportHistory.beforeId); reportHistory.previousPages=pages; reportHistory.loadPage(rows[rows.length-1].id) } }
                Item { Layout.fillWidth:true }
                GlassButton { text:qsTr("Close"); onClicked:reportHistory.close() }
            }
        }
    }
    DialogFrame {
        id: reportReview
        property var result: ({})
        property var entries: []
        property string errorText: ""
        property string saveMessage: ""
        property bool saveSuccess: false
        function findCandidates(row) {
            reportCandidates.row=row
            candidateTolerance.value=0
            reportCandidates.open()
            reportCandidates.search()
        }
        function saveSnapshot() {
            saveMessage = ""
            if (!decolog.activation.archiveContestReportPreview()) {
                saveSuccess = false
                saveMessage = qsTr("The log changed or the reviewed copy is unavailable; review the report again.")
            }
        }
        dialogKey: "contestReportReview"; width: 800; height: 600
        title: qsTr("CQ WW report review"); dotColor: Theme.primaryColor
        ColumnLayout {
            anchors.fill: parent; spacing: 8
            Text { Layout.fillWidth:true; wrapMode:Text.WordWrap; color:Theme.textSecondary
                text:qsTr("Read-only review. Only three own-log error sections are interpreted; line previews are limited to 1024 characters. The original file and QSO are unchanged.") }
            Text { Layout.fillWidth:true; wrapMode:Text.WordWrap; color:Theme.errorColor; visible:reportReview.errorText.length>0; text:reportReview.errorText }
            Text { Layout.fillWidth:true; color:Theme.textPrimary; wrapMode:Text.WordWrap
                text:decolog.activation.contestReportBusy ? qsTr("Reading report…") : reportReview.result.contest ?
                    qsTr("%1 · %2 · NIL %3 · calls %4 · exchanges %5 · unrecognised %6").arg(reportReview.result.contest).arg(reportReview.result.ownCall).arg(reportReview.result.nil).arg(reportReview.result.incorrectCall).arg(reportReview.result.incorrectExchange).arg(reportReview.result.unknownTotal) : "" }
            Text { Layout.fillWidth:true; color:Theme.warningColor; wrapMode:Text.WordWrap
                visible:(reportReview.result.total || 0)>500 || (reportReview.result.unknownTotal || 0)>200
                text:qsTr("Showing up to 500 findings and 200 unrecognised lines; review the original file for the complete text.") }
            ListView {
                id: reportRows; Layout.fillWidth:true; Layout.fillHeight:true; clip:true; model:reportReview.entries
                ScrollBar.vertical: PanelScrollBar {}
                delegate: RowLayout { required property var modelData; width:reportRows.width; spacing:6
                    Text { Layout.fillWidth:true; wrapMode:Text.WrapAnywhere
                        color:modelData.kind === "unrecognised" ? Theme.warningColor : Theme.textPrimary
                        font.family:Theme.monoFamily; font.pixelSize:11
                        text:qsTr("Line %1 · %2 · %3").arg(modelData.line).arg(modelData.kind).arg(modelData.text) }
                    GlassButton { text:qsTr("Find QSO"); visible:!!modelData.row; enabled:!decolog.activation.contestReportBusy
                        onClicked:reportReview.findCandidates(modelData.row) }
                }
            }
            Text { Layout.fillWidth:true; wrapMode:Text.WordWrap; visible:reportReview.saveMessage.length>0
                color:reportReview.saveSuccess ? Theme.accentColor : Theme.errorColor; text:reportReview.saveMessage }
            RowLayout { Layout.alignment:Qt.AlignRight
                GlassButton { text:qsTr("Save reviewed copy to log"); enabled:!!reportReview.result.archiveReady && !decolog.activation.contestReportBusy
                    onClicked:reportReview.saveSnapshot() }
                GlassButton { text:qsTr("Close"); onClicked:reportReview.close() }
            }
        }
    }

    DialogFrame {
        id:contestComparison; dialogKey:"contestComparison"; width:760; height:620
        title:qsTr("Compare contest periods"); dotColor:Theme.primaryColor
        property var result:({}); property string errorText:""; property bool probing:false; property bool probingStale:false; property int startLogRevision:0
        property bool goalsLoaded:false; property int goalRevisionA:-1; property int goalRevisionB:-1
        property string goalMessage:""; property string probingGoals:""
        function invalidateGoals() { goalsLoaded=false; goalRevisionA=-1; goalRevisionB=-1; goalMessage="" }
        function validGoalPeriods() { return comparisonContest.text.trim().length>0 && comparisonA.hasFrom && comparisonA.hasTo && comparisonB.hasFrom && comparisonB.hasTo && comparisonA.valid && comparisonB.valid }
        function requestGoals(save,remove) {
            goalMessage=""
            if (!validGoalPeriods()) { goalMessage=qsTr("Enter the contest ID and both dates for each period."); return }
            if (!decolog.activation.requestContestGoals(comparisonContest.text.trim(),comparisonA.fromIso,comparisonA.toIso,comparisonB.fromIso,comparisonB.toIso,save,comparisonGoalA.value,comparisonGoalB.value,(save || remove) ? goalRevisionA : 0,(save || remove) ? goalRevisionB : 0,!!remove))
                { goalsLoaded=false; goalMessage=qsTr("Cannot save or load these goals; reload them for the current log.") }
        }
        function goal(total,target) { return {percent:target>0 ? Math.round(total*100/target) : 0, remaining:Math.max(0,target-total)} }
        function dayLabel(row) { return qsTr("Day %1 · A %2 · B %3").arg(row.day).arg(row.dateA || "—").arg(row.dateB || "—") }
        Connections { target:comparisonA; function onFromIsoChanged() { contestComparison.result=({}); contestComparison.invalidateGoals(); comparisonGoalA.value=0 } function onToIsoChanged() { contestComparison.result=({}); contestComparison.invalidateGoals(); comparisonGoalA.value=0 } }
        Connections { target:comparisonB; function onFromIsoChanged() { contestComparison.result=({}); contestComparison.invalidateGoals(); comparisonGoalB.value=0 } function onToIsoChanged() { contestComparison.result=({}); contestComparison.invalidateGoals(); comparisonGoalB.value=0 } }
        ColumnLayout {
            anchors.fill:parent; spacing:8
            Text { Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.warningColor
                text:qsTr("Counts QSO with the recorded contest ID in each inclusive UTC date range. Days align by position in the selected ranges; only days with activity are listed. Counts do not measure operating time. Missing operator or own radio stays unknown. Overlapping dates count in both periods. QSO goals are optional; load and save them explicitly in this log. These are logged activity counts, not scores, credit or eligibility.") }
            RowLayout { Layout.fillWidth:true
                Text { text:qsTr("Contest ID"); color:Theme.textSecondary }
                StyledTextField { id:comparisonContest; Layout.fillWidth:true; enabled:!decolog.activation.contestReportBusy; placeholderText:qsTr("Recorded CONTEST_ID"); onTextChanged: { contestComparison.result=({}); contestComparison.invalidateGoals(); comparisonGoalA.value=0; comparisonGoalB.value=0 } }
            }
            DatePeriodFields { id:comparisonA; enabled:!decolog.activation.contestReportBusy; fromLabel:qsTr("Period A from") }
            DatePeriodFields { id:comparisonB; enabled:!decolog.activation.contestReportBusy; fromLabel:qsTr("Period B from") }
            RowLayout {
                Text { color:Theme.textSecondary; text:qsTr("QSO goals (0 = unset)") }
                Text { color:Theme.textSecondary; text:qsTr("A") }
                SpinBox { id:comparisonGoalA; from:0; to:100000; value:0; editable:true; enabled:!decolog.activation.contestReportBusy; Accessible.name:qsTr("Period A QSO goal") }
                Text { color:Theme.textSecondary; text:qsTr("B") }
                SpinBox { id:comparisonGoalB; from:0; to:100000; value:0; editable:true; enabled:!decolog.activation.contestReportBusy; Accessible.name:qsTr("Period B QSO goal") }
            }
            RowLayout {
                GlassButton { id:comparisonLoadGoals; text:qsTr("Load goals"); enabled:!decolog.activation.contestReportBusy; onClicked:contestComparison.requestGoals(false,false) }
                GlassButton { id:comparisonSaveGoals; text:qsTr("Save goals"); enabled:contestComparison.goalsLoaded && !decolog.activation.contestReportBusy; onClicked:contestComparison.requestGoals(true,false) }
                GlassButton { id:comparisonRemoveGoals; text:qsTr("Remove saved A and B"); enabled:contestComparison.goalsLoaded && (contestComparison.goalRevisionA>0 || contestComparison.goalRevisionB>0) && !decolog.activation.contestReportBusy; onClicked:contestComparison.requestGoals(false,true) }
                Text { Layout.fillWidth:true; color:Theme.textSecondary; wrapMode:Text.Wrap; text:contestComparison.goalMessage }
            }
            RowLayout {
                GlassButton { id:comparisonButton; text:qsTr("Compare"); enabled:!decolog.activation.contestReportBusy
                    onClicked: {
                        contestComparison.result=({}); contestComparison.errorText=""
                        if (!comparisonA.hasFrom || !comparisonA.hasTo || !comparisonB.hasFrom || !comparisonB.hasTo || !comparisonA.valid || !comparisonB.valid) { contestComparison.errorText=qsTr("Enter both dates for each period."); return }
                        contestComparison.startLogRevision=root.comparisonLogRevision
                        if (!decolog.activation.startContestComparison(comparisonContest.text.trim(),comparisonA.fromIso,comparisonA.toIso,comparisonB.fromIso,comparisonB.toIso)) contestComparison.errorText=qsTr("Cannot compare this log now.")
                    }
                }
                GlassButton { text:qsTr("Compare CQ WW reports"); enabled:!decolog.activation.contestReportBusy; onClicked: { comparisonFindings.result=({}); comparisonFindings.errorText=""; comparisonFindings.open() } }
                Text { color:Theme.textPrimary; text:decolog.activation.contestReportBusy ? qsTr("Comparing…") : qsTr("A: %1 QSO · B: %2 QSO").arg(contestComparison.result.totalA || 0).arg(contestComparison.result.totalB || 0) }
            }
            Text { id:goalAStatus; Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.textSecondary
                visible:contestComparison.result.totalA !== undefined && comparisonGoalA.value>0
                text:qsTr("Goal A: %1 / %2 · %3% · %4 remaining").arg(contestComparison.result.totalA || 0).arg(comparisonGoalA.value).arg(contestComparison.goal(contestComparison.result.totalA || 0,comparisonGoalA.value).percent).arg(contestComparison.goal(contestComparison.result.totalA || 0,comparisonGoalA.value).remaining) }
            Text { id:goalBStatus; Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.textSecondary
                visible:contestComparison.result.totalB !== undefined && comparisonGoalB.value>0
                text:qsTr("Goal B: %1 / %2 · %3% · %4 remaining").arg(contestComparison.result.totalB || 0).arg(comparisonGoalB.value).arg(contestComparison.goal(contestComparison.result.totalB || 0,comparisonGoalB.value).percent).arg(contestComparison.goal(contestComparison.result.totalB || 0,comparisonGoalB.value).remaining) }
            Text { Layout.fillWidth:true; color:Theme.errorColor; wrapMode:Text.Wrap; visible:contestComparison.errorText.length>0; text:contestComparison.errorText }
            Text { Layout.fillWidth:true; color:Theme.warningColor; wrapMode:Text.Wrap; visible:(contestComparison.result.invalidTimestamp || 0)>0
                text:qsTr("%1 records have an invalid UTC timestamp and were excluded.").arg(contestComparison.result.invalidTimestamp) }
            ListView {
                id:comparisonRows; Layout.fillWidth:true; Layout.fillHeight:true; clip:true; model:contestComparison.result.rows || []
                ScrollBar.vertical:PanelScrollBar {}
                delegate:RowLayout { required property var modelData; width:comparisonRows.width
                    Text { Layout.fillWidth:true; color:Theme.textPrimary; text:modelData.dimension === "day" ? contestComparison.dayLabel(modelData) : (modelData.dimension === "radio" ? qsTr("Own radio") : modelData.dimension === "operator" ? qsTr("Operator") : modelData.dimension === "hour" ? qsTr("UTC hour") : qsTr("Band")) + ": " + (modelData.value || qsTr("unknown")) }
                    Text { color:Theme.textSecondary; text:modelData.dimension === "day" && (!modelData.dateA || !modelData.dateB) ? qsTr("A %1 · B %2 · Δ —").arg(modelData.dateA ? modelData.a : "—").arg(modelData.dateB ? modelData.b : "—") : qsTr("A %1 · B %2 · Δ %3").arg(modelData.a).arg(modelData.b).arg(modelData.delta) }
                }
            }
        }
    }

    FileDialog { id:findingsFileA; title:qsTr("Choose CQ WW report for period A"); fileMode:FileDialog.OpenFile; onAccepted: { comparisonFindings.fileA=selectedFile; comparisonFindings.result=({}) } }
    FileDialog { id:findingsFileB; title:qsTr("Choose CQ WW report for period B"); fileMode:FileDialog.OpenFile; onAccepted: { comparisonFindings.fileB=selectedFile; comparisonFindings.result=({}) } }
    DialogFrame {
        id:comparisonFindings; dialogKey:"comparisonFindings"; width:700; height:480; title:qsTr("Compare CQ WW report findings"); dotColor:Theme.primaryColor
        property url fileA:""; property url fileB:""; property var result:({}); property string errorText:""; property int startRevision:0; property bool probing:false; property bool probingStale:false
        Connections { target:root; function onComparisonLogRevisionChanged() { comparisonFindings.result=({}) } }
        Connections { target:comparisonContest; function onTextChanged() { comparisonFindings.result=({}) } }
        Connections { target:comparisonA; function onFromIsoChanged() { comparisonFindings.result=({}) } function onToIsoChanged() { comparisonFindings.result=({}) } }
        Connections { target:comparisonB; function onFromIsoChanged() { comparisonFindings.result=({}) } function onToIsoChanged() { comparisonFindings.result=({}) } }
        Connections { target:decolog.activation
            function onContestFindingsFinished(r) {
                if (!r.error && (comparisonFindings.startRevision!==root.comparisonLogRevision || r.fileA!==comparisonFindings.fileA.toString() || r.fileB!==comparisonFindings.fileB.toString() || r.contest!==comparisonContest.text.trim() || r.fromA!==comparisonA.fromIso || r.toA!==comparisonA.toIso || r.fromB!==comparisonB.fromIso || r.toB!==comparisonB.toIso)) {
                    comparisonFindings.result=({}); comparisonFindings.errorText=qsTr("The selection changed; compare again."); if (comparisonFindings.probingStale) console.warn("PROBE contestFindings stale=true"); return
                }
                comparisonFindings.result=r.error ? ({}) : r; comparisonFindings.errorText=r.error || ""
                if (comparisonFindings.probing) console.warn("PROBE contestFindings nilA="+r.nilA+" callA="+r.callA+" callB="+r.callB+" unknownA="+r.unknownA+" error="+comparisonFindings.errorText)
            }
        }
        ColumnLayout { anchors.fill:parent; spacing:10
            Text { Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.warningColor
                text:qsTr("Uses the contest ID and UTC periods in the comparison window. Only NIL, incorrect call and incorrect exchange sections are counted. Unrecognised lines and unsupported sections are not evidence of no errors. Findings are not matched to QSO, scores or eligibility; verify station and edition.") }
            RowLayout { GlassButton { text:qsTr("Select report A"); onClicked:findingsFileA.open() } Text { Layout.fillWidth:true; elide:Text.ElideMiddle; color:Theme.textSecondary; text:comparisonFindings.fileA.toString() } }
            RowLayout { GlassButton { text:qsTr("Select report B"); onClicked:findingsFileB.open() } Text { Layout.fillWidth:true; elide:Text.ElideMiddle; color:Theme.textSecondary; text:comparisonFindings.fileB.toString() } }
            GlassButton { id:findingsCompare; text:qsTr("Compare findings"); enabled:!decolog.activation.contestReportBusy
                onClicked: {
                    comparisonFindings.result=({}); comparisonFindings.errorText=""
                    if (!contestComparison.validGoalPeriods()) { comparisonFindings.errorText=qsTr("Enter the contest ID and both dates for each period."); return }
                    comparisonFindings.startRevision=root.comparisonLogRevision
                    if (!decolog.activation.startContestFindings(comparisonFindings.fileA,comparisonFindings.fileB,comparisonContest.text.trim(),comparisonA.fromIso,comparisonA.toIso,comparisonB.fromIso,comparisonB.toIso)) comparisonFindings.errorText=qsTr("Select two local report files.")
                }
            }
            Text { Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.errorColor; text:comparisonFindings.errorText }
            Text { Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.textPrimary; visible:comparisonFindings.result.contestA !== undefined
                text:qsTr("A: %1 · %2 · %3\nNIL %4 · incorrect call %5 · incorrect exchange %6\nUnrecognised lines %7 · findings outside period %8").arg(comparisonFindings.result.nameA).arg(comparisonFindings.result.contestA).arg(comparisonFindings.result.ownCallA).arg(comparisonFindings.result.nilA).arg(comparisonFindings.result.callA).arg(comparisonFindings.result.exchangeA).arg(comparisonFindings.result.unknownA).arg(comparisonFindings.result.outsideA) }
            Text { Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.textPrimary; visible:comparisonFindings.result.contestB !== undefined
                text:qsTr("B: %1 · %2 · %3\nNIL %4 · incorrect call %5 · incorrect exchange %6\nUnrecognised lines %7 · findings outside period %8").arg(comparisonFindings.result.nameB).arg(comparisonFindings.result.contestB).arg(comparisonFindings.result.ownCallB).arg(comparisonFindings.result.nilB).arg(comparisonFindings.result.callB).arg(comparisonFindings.result.exchangeB).arg(comparisonFindings.result.unknownB).arg(comparisonFindings.result.outsideB) }
            Item { Layout.fillHeight:true }
            GlassButton { text:qsTr("Close"); onClicked:comparisonFindings.close() }
        }
    }

    DialogFrame {
        id:contestAudioDialog
        dialogKey:"contestAudio"; width:700; height:620; title:qsTr("Contest session audio"); dotColor:Theme.primaryColor
        property url folder: ""
        property url playbackFile: ""
        property string qsoUtc: ""
        property string qsoCall: ""
        property var foundRecordings: []
        property string findMessage: ""
        property bool probingFind: false
        property bool probingPartials: false
        property var partials: []
        property string partialMessage: ""
        function scanPartials() { if (String(folder).length && !decolog.contestAudio.partialSearchBusy) decolog.contestAudio.findPartials(folder) }
        onOpened: scanPartials()
        onFolderChanged: { foundRecordings=[]; findMessage=""; partials=[]; partialMessage=""; if (visible) scanPartials() }
        onQsoUtcChanged: { foundRecordings=[]; findMessage="" }
        Connections {
            target:decolog.contestAudio
            function onPartialsFound(result) {
                if (String(result.folder)!==String(contestAudioDialog.folder)) { if (contestAudioDialog.visible) Qt.callLater(() => contestAudioDialog.scanPartials()); return }
                contestAudioDialog.partials=result.files || []
                contestAudioDialog.partialMessage=result.error ? result.error : qsTr("%1 interrupted recordings%2").arg(contestAudioDialog.partials.length).arg(result.truncated ? qsTr(" · scan limited") : "")
                if (contestAudioDialog.probingPartials) {
                    contestAudioDialog.probingPartials=false
                    partialAudioDialog.open()
                    Qt.callLater(() => {
                        const row=partialAudioRows.itemAtIndex(0)
                        if (row) row.recoverFromList()
                        console.warn("PROBE contestPartials count=" + contestAudioDialog.partials.length + " recovered=" + (decolog.contestAudio.lastPath.length>0))
                    })
                }
            }
            function onRecordingsFound(result) {
                if (String(result.folder)!==String(contestAudioDialog.folder) || result.qsoUtc!==contestAudioDialog.qsoUtc) {
                    if (contestAudioDialog.visible && contestAudioDialog.qsoUtc.length && String(contestAudioDialog.folder).length)
                        Qt.callLater(() => { if (!decolog.contestAudio.searchBusy) contestAudioFind.clicked() })
                    return
                }
                contestAudioDialog.foundRecordings=result.matches || []
                contestAudioDialog.findMessage=result.error ? result.error : qsTr("%1 possible recordings · %2 files checked%3").arg(contestAudioDialog.foundRecordings.length).arg(result.inspected).arg(result.truncated ? qsTr(" · search limited") : "")
                if (contestAudioDialog.probingFind) {
                    if (contestAudioDialog.foundRecordings.length && audioMatches.itemAt(0)) audioMatches.itemAt(0).selectRecording()
                    console.warn("PROBE contestFind count=" + contestAudioDialog.foundRecordings.length + " selected=" + (String(contestAudioDialog.playbackFile).length>0) + " qso=" + result.qsoUtc)
                    contestAudioDialog.probingFind=false
                }
            }
        }
        function recoverPartial(path) { decolog.contestAudio.recoverFile(path) }
        ColumnLayout {
            anchors.fill:parent; spacing:10
            Text { Layout.fillWidth:true; wrapMode:Text.WordWrap; color:Theme.warningColor
                text:qsTr("Optional local audio recording. The folder limit counts contest WAV and partial files and never deletes them. Select the receiving input and a folder; this does not control the radio or PTT. Recording continues if this window is closed.") }
            RowLayout {
                Layout.fillWidth:true
                Text { text:qsTr("Input"); color:Theme.textSecondary }
                StyledComboBox { Layout.fillWidth:true; model:decolog.contestAudio.inputs; currentIndex:decolog.contestAudio.inputIndex
                    enabled:!decolog.contestAudio.recording; onActivated:decolog.contestAudio.chooseInput(currentIndex) }
            }
            Text { Layout.fillWidth:true; visible:decolog.contestAudio.inputIndex<0; color:Theme.warningColor; wrapMode:Text.Wrap
                text:qsTr("The saved audio input is unavailable. Choose an input before recording.") }
            RowLayout {
                Layout.fillWidth:true
                GlassButton { text:qsTr("Choose folder…"); enabled:!decolog.contestAudio.recording; onClicked:contestAudioFolder.open() }
                Text { Layout.fillWidth:true; text:contestAudioDialog.folder ? String(contestAudioDialog.folder) : qsTr("No folder selected"); color:Theme.textSecondary; elide:Text.ElideMiddle }
            }
            RowLayout {
                Text { text:qsTr("Total contest audio folder limit (MiB)"); color:Theme.textSecondary }
                SpinBox { id:contestAudioLimit; from:1; to:1024; value:128; editable:true; enabled:!decolog.contestAudio.recording }
                GlassButton { id:contestAudioStart; text:qsTr("Start recording"); enabled:!decolog.contestAudio.recording && String(contestAudioDialog.folder).length>0
                    onClicked:decolog.contestAudio.start(contestAudioDialog.folder,contestAudioLimit.value) }
                GlassButton { id:contestAudioStop; text:qsTr("Stop"); enabled:decolog.contestAudio.recording; onClicked:decolog.contestAudio.stop() }
            }
            Text { Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.textPrimary
                text:decolog.contestAudio.message + (decolog.contestAudio.recording ? qsTr(" · %1 bytes").arg(decolog.contestAudio.bytesWritten) : "") }
            RowLayout {
                Layout.fillWidth:true
                GlassButton { text:qsTr("Interrupted recordings…"); enabled:String(contestAudioDialog.folder).length>0; onClicked: { contestAudioDialog.scanPartials(); partialAudioDialog.open() } }
                GlassButton { text:qsTr("Choose partial…"); enabled:!decolog.contestAudio.recording && !decolog.contestAudio.playing; onClicked:contestAudioRecoveryFile.open() }
                Text { color:Theme.warningColor; text:contestAudioDialog.partialMessage; wrapMode:Text.Wrap }
                Text { Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.textSecondary; text:decolog.contestAudio.lastPath }
            }
            Text { Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.warningColor
                text:qsTr("Review QSO %1 at %2. Choose the recording covering its UTC time; playback starts up to 10 seconds earlier. Timing is approximate and does not prove an association.").arg(contestAudioDialog.qsoCall || "—").arg(contestAudioDialog.qsoUtc || "—") }
            RowLayout {
                Layout.fillWidth:true
                GlassButton { id:contestAudioFind; text:qsTr("Find recordings in folder"); enabled:!decolog.contestAudio.searchBusy && contestAudioDialog.qsoUtc.length>0 && String(contestAudioDialog.folder).length>0
                    onClicked: { contestAudioDialog.foundRecordings=[]; contestAudioDialog.findMessage=qsTr("Searching…"); if (!decolog.contestAudio.findRecordings(contestAudioDialog.folder,contestAudioDialog.qsoUtc)) contestAudioDialog.findMessage=qsTr("Choose a folder and a valid UTC QSO time.") } }
                Text { Layout.fillWidth:true; color:Theme.textSecondary; text:contestAudioDialog.findMessage; wrapMode:Text.Wrap }
            }
            ScrollView {
                Layout.fillWidth:true; Layout.preferredHeight:90; visible:contestAudioDialog.foundRecordings.length>0; clip:true
                ColumnLayout {
                    width:parent.availableWidth
                    Repeater {
                        id:audioMatches
                        model:contestAudioDialog.foundRecordings
                        RowLayout { required property var modelData; Layout.fillWidth:true
                            function selectRecording() { audioSelect.clicked() }
                            Text { Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.textSecondary
                                text:qsTr("Start %1 · duration %2 s · QSO offset %3 s").arg(modelData.startUtc).arg((modelData.durationMs/1000).toFixed(1)).arg((modelData.offsetMs/1000).toFixed(1)) }
                            GlassButton { id:audioSelect; text:qsTr("Select"); enabled:!decolog.contestAudio.recording && !decolog.contestAudio.playing; onClicked:contestAudioDialog.playbackFile=modelData.url }
                        }
                    }
                }
            }
            RowLayout {
                Layout.fillWidth:true
                GlassButton { text:qsTr("Choose recording…"); enabled:!decolog.contestAudio.recording && !decolog.contestAudio.playing; onClicked:contestAudioPlaybackFile.open() }
                Text { Layout.fillWidth:true; text:contestAudioDialog.playbackFile ? String(contestAudioDialog.playbackFile) : qsTr("No recording selected"); color:Theme.textSecondary; elide:Text.ElideMiddle }
            }
            RowLayout {
                Layout.fillWidth:true
                Text { text:qsTr("Playback output"); color:Theme.textSecondary }
                StyledComboBox { Layout.fillWidth:true; model:decolog.contestAudio.outputs; currentIndex:decolog.contestAudio.outputIndex
                    enabled:!decolog.contestAudio.playing; onActivated:decolog.contestAudio.chooseOutput(currentIndex) }
                GlassButton { id:contestAudioPlay; text:qsTr("Play for QSO"); enabled:!decolog.contestAudio.recording && !decolog.contestAudio.playing && String(contestAudioDialog.playbackFile).length>0 && contestAudioDialog.qsoUtc.length>0
                    onClicked:decolog.contestAudio.playForQso(contestAudioDialog.playbackFile,contestAudioDialog.qsoUtc) }
                GlassButton { id:contestAudioStopPlayback; text:qsTr("Stop playback"); enabled:decolog.contestAudio.playing; onClicked:decolog.contestAudio.stopPlayback() }
            }
            Text { Layout.fillWidth:true; visible:decolog.contestAudio.outputIndex<0; color:Theme.warningColor; wrapMode:Text.Wrap
                text:qsTr("The saved audio output is unavailable. Choose an output before playback.") }
            RowLayout {
                Layout.fillWidth:true
                GlassButton { id:contestAudioBack; text:qsTr("−10 s"); enabled:decolog.contestAudio.playbackDurationMs>0 && !decolog.contestAudio.recording; onClicked:decolog.contestAudio.seekPlayback(-10) }
                GlassButton { id:contestAudioForward; text:qsTr("+10 s"); enabled:decolog.contestAudio.playbackDurationMs>0 && !decolog.contestAudio.recording; onClicked:decolog.contestAudio.seekPlayback(10) }
                Text { Layout.fillWidth:true; color:Theme.textSecondary
                    text:qsTr("Approx. %1 s / %2 s").arg((decolog.contestAudio.playbackPositionMs/1000).toFixed(1)).arg((decolog.contestAudio.playbackDurationMs/1000).toFixed(1)) }
            }
        }
    }
    DialogFrame {
        id:partialAudioDialog; dialogKey:"contestAudioPartials"; width:680; height:400
        title:qsTr("Interrupted contest recordings"); dotColor:Theme.warningColor
        ColumnLayout {
            anchors.fill:parent; spacing:8
            Text { Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.warningColor
                text:qsTr("Review partial files before recovery. A file being recorded by another instance cannot be recovered. No file is recovered automatically.") }
            Text { Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.textSecondary; text:contestAudioDialog.partialMessage }
            ListView {
                id:partialAudioRows; Layout.fillWidth:true; Layout.fillHeight:true; clip:true; model:contestAudioDialog.partials
                ScrollBar.vertical:PanelScrollBar {}
                delegate:RowLayout { required property var modelData; width:partialAudioRows.width
                    function recoverFromList() { recoverPartialButton.clicked() }
                    Text { Layout.fillWidth:true; wrapMode:Text.WrapAnywhere; color:modelData.valid ? Theme.textPrimary : Theme.warningColor
                        text:modelData.name + " · " + modelData.bytes + " B" + (modelData.valid ? "" : " · " + modelData.error) }
                    GlassButton { id:recoverPartialButton; text:qsTr("Recover"); enabled:modelData.valid && !decolog.contestAudio.recording && !decolog.contestAudio.playing
                        onClicked: { if (decolog.contestAudio.recoverFile(modelData.url)) contestAudioDialog.scanPartials() } }
                }
            }
            Text { Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.textSecondary; text:decolog.contestAudio.message }
            GlassButton { Layout.alignment:Qt.AlignRight; text:qsTr("Close"); onClicked:partialAudioDialog.close() }
        }
    }
    FileDialog { id:contestAudioRecoveryFile; title:qsTr("Choose interrupted contest recording"); fileMode:FileDialog.OpenFile; nameFilters:[qsTr("Partial contest audio (*.wav.part)")]; onAccepted:contestAudioDialog.recoverPartial(selectedFile) }
    FileDialog { id:contestAudioPlaybackFile; title:qsTr("Choose contest recording"); fileMode:FileDialog.OpenFile; nameFilters:[qsTr("WAV audio (*.wav)")]; onAccepted:contestAudioDialog.playbackFile=selectedFile }
    FolderDialog { id:contestAudioFolder; title:qsTr("Choose audio recording folder"); onAccepted:contestAudioDialog.folder=selectedFolder }

    DialogFrame {
        id:reportCandidates
        property var result:({})
        property string errorText:""
        property var row:({})
        function search() {
            result=({}); errorText=""
            if (!decolog.activation.startContestReportCandidates(row, candidateTolerance.value)) errorText=qsTr("Cannot search this log now.")
        }
        function openCandidate(candidate) {
            if (!decolog.activation.isContestReportCandidateCurrent(candidate.id,candidate.uuid,candidate.revision)) {
                errorText=qsTr("This QSO or log changed; search again before opening."); return
            }
            close(); reportReview.close(); window.openQso(candidate.id); window.raise(); window.requestActivate()
        }
        dialogKey:"contestReportCandidates"; width:650; height:400
        title:qsTr("Possible local QSO"); dotColor:Theme.primaryColor
        ColumnLayout {
            anchors.fill:parent; spacing:8
            Text { Layout.fillWidth:true; wrapMode:Text.WordWrap; color:Theme.warningColor
                text:qsTr("Suggestions share the reported or suggested corrected call, band and mode family within the selected UTC minute window. Ordered by time proximity, then call basis. Check time, station, frequency, exchange and context; current profile data may have changed. No QSO is changed.") }
            RowLayout {
                Text { text:qsTr("Additional minutes before and after"); color:Theme.textSecondary }
                SpinBox { id:candidateTolerance; from:0; to:5; value:0; enabled:!decolog.activation.contestReportBusy; Accessible.name:qsTr("Additional minutes before and after") }
                GlassButton { id:retryCandidateSearch; text:qsTr("Search again"); enabled:!decolog.activation.contestReportBusy; onClicked:reportCandidates.search() }
            }
            Text { Layout.fillWidth:true; wrapMode:Text.WordWrap; color:Theme.errorColor; visible:reportCandidates.errorText.length>0; text:reportCandidates.errorText }
            Text { Layout.fillWidth:true; color:Theme.textSecondary
                text:decolog.activation.contestReportBusy ? qsTr("Searching…") : qsTr("Line %1 · %2 · ±%3 min · %4 shown%5").arg(reportCandidates.result.line || "—").arg(reportCandidates.result.call || "").arg(reportCandidates.result.toleranceMinutes || 0).arg((reportCandidates.result.candidates || []).length).arg(reportCandidates.result.truncated ? qsTr(" · more matches exist") : "") }
            ListView {
                id:candidateRows; Layout.fillWidth:true; Layout.fillHeight:true; clip:true; model:reportCandidates.result.candidates || []
                ScrollBar.vertical:PanelScrollBar {}
                delegate:RowLayout { required property var modelData; width:candidateRows.width; spacing:6
                    Text { Layout.fillWidth:true; wrapMode:Text.WordWrap; color:Theme.textPrimary; font.family:Theme.monoFamily
                        text:qsTr("QSO #%1 · %2 · station %3 (%4)\nFrequency: QSO %5 kHz / report %6 kHz · received: QSO %7 / report %8 · contest %9")
                            .arg(modelData.id).arg(modelData.utc).arg(modelData.stationCall || qsTr("unknown")).arg(modelData.stationSource)
                            .arg(modelData.frequency || qsTr("unknown")).arg(reportCandidates.result.reportFrequency || qsTr("unknown"))
                            .arg(modelData.receivedExchange || qsTr("unknown")).arg(reportCandidates.result.reportExchange || qsTr("unknown"))
                            .arg(modelData.contestId || qsTr("unknown")) + "\n" + qsTr("Call: %1 (%2)").arg(modelData.call || qsTr("unknown")).arg(modelData.matchBasis === "corrected" ? qsTr("report correction") : qsTr("as reported")) }
                    GlassButton { text:qsTr("Open QSO"); onClicked:reportCandidates.openCandidate(modelData) }
                }
            }
            GlassButton { Layout.alignment:Qt.AlignRight; text:qsTr("Close"); onClicked:reportCandidates.close() }
        }
    }

    FileDialog {
        id: adifDialog
        title: qsTr("ADIF of the session")
        fileMode: FileDialog.SaveFile
        defaultSuffix: "adi"
        nameFilters: [qsTr("ADIF files (*.adi)")]
        onAccepted: decolog.activation.exportAdif(selectedFile)
    }

    FileDialog {
        id: cabrilloFile
        title: qsTr("Cabrillo log")
        fileMode: FileDialog.SaveFile
        defaultSuffix: "log"
        nameFilters: [qsTr("Cabrillo files (*.log *.cbr)"), qsTr("All files (*)")]
        onAccepted: cabrilloDialog.completeExport(selectedFile)
    }

    CwMacroEditor { id: oneMacroEditor }


    // ── Testata Cabrillo ────────────────────────────────────────────────────
    DialogFrame {
        id: cabrilloDialog
        property string error: ""
        property var uncertainQso: 0
        property string serialReview: ""
        property var arrl10Snapshot: ({})
        function completeExport(url) {
            const result=decolog.activation.exportCabrillo(url,values())
            error=result; uncertainQso=result.length ? decolog.activation.firstArrl10UncertainQso() : 0
            if (result.length && arrl10Reviewed.visible) arrl10Reviewed.checked=false
            if (!result.length) close()
            return result
        }
        Connections { target: contestField; function onTextChanged() { arrl10Reviewed.checked = false } }
        Connections { target: callField2; function onTextChanged() { arrl10Reviewed.checked = false } }
        Connections { target: gridField; function onTextChanged() { arrl10Reviewed.checked = false } }
        Connections { target: locationField; function onTextChanged() { arrl10Reviewed.checked = false } }
        Connections { target: operatorsField; function onTextChanged() { arrl10Reviewed.checked = false } }
        Connections { target: clubField; function onTextChanged() { arrl10Reviewed.checked = false } }
        Connections { target: soapboxField; function onTextChanged() { arrl10Reviewed.checked = false } }
        Connections { target: opBox; function onCurrentIndexChanged() { arrl10Reviewed.checked = false } }
        Connections { target: powerBox; function onCurrentIndexChanged() { arrl10Reviewed.checked = false } }
        Connections { target: modeBox2; function onCurrentIndexChanged() { arrl10Reviewed.checked = false } }
        Connections { target: assistedBox; function onCurrentIndexChanged() { arrl10Reviewed.checked = false } }
        Connections { target: transmitterBox; function onCurrentIndexChanged() { arrl10Reviewed.checked = false } }
        Connections { target: decolog; function onLogChanged() { cabrilloDialog.serialReview = ""; arrl10Reviewed.checked = false } }
        Connections { target: decolog.activation; function onChanged() { cabrilloDialog.serialReview = ""; arrl10Reviewed.checked = false } }
        Connections {
            target: decolog.activation
            function onWpxSerialReviewFinished(review) {
                if (!cabrilloDialog.visible) return
                if (review.error) cabrilloDialog.serialReview = review.error
                else {
                    const rows = review.issues || []
                    cabrilloDialog.serialReview = rows.length ? qsTr("Repeated sent serials (band / serial / count): %1").arg(rows.slice(0,50).map(x => x.band + " / " + x.serial + " / " + x.count).join(", ")) : qsTr("No repeated valid sent serials found on the same band. Check missing values, sequence and source log before submission.")
                    if (rows.length > 50) cabrilloDialog.serialReview += " " + qsTr("%1 additional findings are not shown.").arg(rows.length-50)
                    const regressions = review.regressions || []
                    if (regressions.length) cabrilloDialog.serialReview += "\n" + qsTr("Sent serials decreasing over time (band / earlier maximum / later / call): %1").arg(regressions.slice(0,50).map(x => x.band + " / " + x.earlier + " / " + x.later + " / " + x.call).join(", "))
                    if (regressions.length > 50) cabrilloDialog.serialReview += " " + qsTr("%1 additional findings are not shown.").arg(regressions.length-50)
                    cabrilloDialog.serialReview += "\n" + qsTr("Review is advisory: check missing or invalid values, equal timestamps and the source log.")
                }
                if (root.serialReviewProbeStage===1) {
                    root.serialReviewProbeBefore=cabrilloDialog.serialReview
                    const detail=decolog.qsoDetail(2), fields=Object.assign({},detail.fields,{STX_STRING:"1"})
                    root.serialReviewProbeSave=decolog.saveQso(2,fields,-1,["STX_STRING"])
                    root.serialReviewProbeCleared=cabrilloDialog.serialReview.length===0
                    root.serialReviewProbeStage=2
                    serialReviewButton.clicked()
                } else if (root.serialReviewProbeStage===2) {
                    console.warn("PROBE wpx serial review " + JSON.stringify({before:root.serialReviewProbeBefore,saved:root.serialReviewProbeSave,cleared:root.serialReviewProbeCleared,after:cabrilloDialog.serialReview}))
                    const first=decolog.qsoDetail(1), second=decolog.qsoDetail(2)
                    const savedA=decolog.saveQso(1,Object.assign({},first.fields,{STX_STRING:"2",TIME_ON:"000001"}),-1,["STX_STRING","TIME_ON"])
                    const savedB=decolog.saveQso(2,Object.assign({},second.fields,{STX_STRING:"1",TIME_ON:"000002"}),-1,["STX_STRING","TIME_ON"])
                    root.serialReviewProbeSave=String(savedA)+String(savedB)
                    root.serialReviewProbeStage=3
                    serialReviewButton.clicked()
                } else if (root.serialReviewProbeStage===3) {
                    console.warn("PROBE wpx serial regression " + JSON.stringify({saved:root.serialReviewProbeSave,review:cabrilloDialog.serialReview}))
                    root.serialReviewProbeStage=0
                    cabrilloDialog.serialReview = ("20m / 123 / 2, ").repeat(100)
                    serialLayoutProbe.start()
                }
            }
        }
        dialogKey: "cabrillo"
        width: 680
        height: 640
        title: qsTr("Cabrillo header")
        dotColor: Theme.primaryColor

        function openDialog() {
            const d = decolog.activation.cabrilloDefaults()
            contestField.text = d.contest || ""
            callField2.text = d.callsign || ""
            gridField.text = d.gridLocator || ""
            operatorsField.text = d.operators || ""
            locationField.text = d.location || ""
            error = ""
            uncertainQso = 0
            serialReview = ""
            arrl10Reviewed.checked = false
            arrl10ExportStart.text = ""
            arrl10ExportYear.text = String(new Date().getUTCFullYear())
            open()
        }
        function values() {
            return {
                contest: contestField.text, callsign: callField2.text,
                gridLocator: gridField.text, location: locationField.text,
                operators: operatorsField.text, club: clubField.text,
                categoryOperator: opBox.currentText, categoryPower: powerBox.currentText,
                categoryMode: modeBox2.currentText, categoryAssisted: assistedBox.currentText,
                categoryTransmitter: transmitterBox.currentText, rttySentExchange: rttySentField.text,
                claimedScore: contestField.text.trim().toUpperCase() === "ARRL-10" ? 0 : scoreField.text, soapbox: soapboxField.text,
                arrl10ProvisionalExport: contestField.text.trim().toUpperCase() === "ARRL-10" && arrl10Reviewed.checked,
                arrl10ReviewSnapshot: arrl10Snapshot, arrl10ContestStart: arrl10ExportStart.text
            }
        }

        body: ScrollView {
            id: cabrilloScroll
            clip: true
            contentWidth: availableWidth
            contentHeight: cabrilloContent.implicitHeight + 28
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
            ColumnLayout {
            id: cabrilloContent
            x: 14; y: 14
            width: Math.max(0, cabrilloScroll.availableWidth - 28)
            spacing: 10

            GridLayout {
                Layout.fillWidth: true
                columns: cabrilloContent.width < 560 ? 1 : 2
                columnSpacing: 12
                rowSpacing: 8

                LabeledField {
                    label: qsTr("Contest (CONTEST)")
                    StyledTextField {
                        id: contestField
                        Layout.preferredWidth: 260
                        uppercase: true
                        placeholderText: "CQ-WW-CW"
                    }
                }
                LabeledField {
                    label: qsTr("Callsign")
                    StyledTextField { id: callField2; Layout.preferredWidth: 260; uppercase: true }
                }
                LabeledField {
                    label: qsTr("Grid")
                    StyledTextField { id: gridField; Layout.preferredWidth: 260; uppercase: true }
                }
                LabeledField {
                    label: qsTr("Location (section, zone)")
                    StyledTextField { id: locationField; Layout.preferredWidth: 260; uppercase: true }
                }
                LabeledField {
                    visible: contestField.text.trim().toUpperCase() === "CQ-WW-RTTY"
                    label: qsTr("Sent zone and location")
                    StyledTextField { id: rttySentField; Layout.preferredWidth: 260; uppercase: true; placeholderText: "15 DX" }
                }
                LabeledField {
                    label: qsTr("Operators")
                    StyledTextField { id: operatorsField; Layout.preferredWidth: 260; uppercase: true }
                }
                LabeledField {
                    label: qsTr("Club")
                    StyledTextField { id: clubField; Layout.preferredWidth: 260; mono: false }
                }
                LabeledField {
                    label: qsTr("Category")
                    StyledComboBox {
                        id: opBox
                        Layout.preferredWidth: 260
                        model: ["SINGLE-OP", "MULTI-OP", "CHECKLOG"]
                    }
                }
                LabeledField {
                    visible: opBox.currentText === "MULTI-OP"
                    label: qsTr("Transmitters")
                    StyledComboBox { id: transmitterBox; Layout.preferredWidth: 260; model: contestField.text.trim().toUpperCase().startsWith("CQ-WPX-") && opBox.currentText === "MULTI-OP" ? ["ONE", "TWO", "UNLIMITED"] : ["ONE", "TWO"] }
                }
                Text {
                    visible: opBox.currentText === "MULTI-OP" && transmitterBox.currentText === "UNLIMITED"
                    id: unlimitedSerialWarning
                    Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.warningColor
                    text: qsTr("Review sent serial numbers separately for each band before export. Automatic serial allocation does not manage unlimited-transmitter sequences.")
                }
                LabeledField {
                    label: qsTr("Power")
                    StyledComboBox {
                        id: powerBox
                        Layout.preferredWidth: 260
                        model: ["LOW", "HIGH", "QRP"]
                    }
                }
                LabeledField {
                    label: qsTr("Mode")
                    StyledComboBox {
                        id: modeBox2
                        Layout.preferredWidth: 260
                        model: contestField.text.trim().toUpperCase() === "ARRL-10" ? ["MIXED", "CW", "SSB"] : ["MIXED", "CW", "SSB", "RTTY", "DIGI", "FM"]
                    }
                }
                LabeledField {
                    label: qsTr("Assisted")
                    StyledComboBox {
                        id: assistedBox
                        Layout.preferredWidth: 260
                        model: ["NON-ASSISTED", "ASSISTED"]
                    }
                }
                LabeledField {
                    label: qsTr("Claimed score")
                    visible: contestField.text.trim().toUpperCase() !== "ARRL-10"
                    StyledTextField { id: scoreField; Layout.preferredWidth: 260 }
                }
                LabeledField {
                    label: qsTr("Soapbox")
                    StyledTextField { id: soapboxField; Layout.preferredWidth: 260; mono: false }
                }
            }

            Text {
                visible: contestField.text.trim().toUpperCase() === "ARRL-10"
                Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.warningColor
                text: qsTr("Provisional ARRL 10-Meter export: review all QSO, category, dates and exchanges before submission. No score is claimed. SSB is the phone category and may include FM contacts.")
            }
            RowLayout {
                visible: contestField.text.trim().toUpperCase() === "ARRL-10"
                Layout.fillWidth: true
                StyledTextField { id: arrl10ExportYear; objectName: "arrl10ExportYear"; Layout.preferredWidth: 100
                    placeholderText: qsTr("Year"); maximumLength: 4; inputMethodHints: Qt.ImhDigitsOnly }
                GlassButton { id: arrl10SuggestExport; objectName: "arrl10SuggestExport"; text: qsTr("Suggest start")
                    enabled: /^[0-9]{4}$/.test(arrl10ExportYear.text)
                    onClicked: {
                        const suggestion=decolog.activation.arrl10SuggestedStart(Number(arrl10ExportYear.text))
                        if (suggestion.length) { arrl10ExportStart.text=suggestion; cabrilloDialog.error="" }
                        else { arrl10ExportStart.text=""; arrl10Reviewed.checked=false; cabrilloDialog.error=qsTr("Enter a year between 1900 and 9998.") }
                    } }
                Item { Layout.fillWidth: true }
            }
            StyledTextField {
                id: arrl10ExportStart; objectName: "arrl10ExportStart"
                visible: contestField.text.trim().toUpperCase() === "ARRL-10"
                Layout.fillWidth: true
                placeholderText: qsTr("Verified contest start UTC, e.g. 2026-12-12T00:00:00Z")
                onTextChanged: arrl10Reviewed.checked=false
            }
            CheckBox {
                id: arrl10Reviewed
                objectName: "arrl10ProvisionalExportReview"
                visible: contestField.text.trim().toUpperCase() === "ARRL-10"
                Layout.fillWidth: true
                text: qsTr("I will review the provisional log before submission")
                onCheckedChanged: cabrilloDialog.arrl10Snapshot = checked ? decolog.activation.arrl10ExportSnapshot() : ({})
            }

            Text {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                text: cabrilloDialog.error.length > 0
                      ? cabrilloDialog.error
                      : qsTr("The exchange sent is the serial number of the session; the received one is what "
                             + "was typed in “Nr r”. Frequencies go out in kHz, VHF and up as the band number.")
                color: cabrilloDialog.error.length > 0 ? Theme.errorColor : Theme.textSecondary
                font.pixelSize: 11
            }

            ScrollView {
                id: serialReviewScroll
                Layout.fillWidth: true; Layout.preferredHeight: Math.min(100, serialReviewText.implicitHeight)
                visible: cabrilloDialog.serialReview.length > 0; clip: true
                contentWidth: availableWidth
                contentHeight: serialReviewText.implicitHeight
                ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                Text { id: serialReviewText; width: serialReviewScroll.availableWidth; wrapMode: Text.Wrap; color: Theme.warningColor; text: cabrilloDialog.serialReview }
            }

            GlassButton {
                    id: arrl10OpenUncertain
                    objectName: "arrl10OpenUncertainQso"
                    visible: cabrilloDialog.uncertainQso > 0
                    text: qsTr("Open QSO to review")
                    Layout.alignment: Qt.AlignLeft
                    onClicked: {
                        const id=decolog.activation.firstArrl10UncertainQso()
                        if (id !== cabrilloDialog.uncertainQso) { cabrilloDialog.uncertainQso=id; return }
                        if (id > 0) { cabrilloDialog.close(); window.openQso(id); window.raise(); window.requestActivate() }
                    }
            }
            RowLayout {
                Layout.fillWidth: true
                GlassButton {
                    id: serialReviewButton
                    visible: contestField.text.trim().toUpperCase().startsWith("CQ-WPX-") && opBox.currentText === "MULTI-OP" && (transmitterBox.currentText === "TWO" || transmitterBox.currentText === "UNLIMITED")
                    text: decolog.activation.wpxSerialReviewBusy ? qsTr("Reviewing sent serials…") : qsTr("Review sent serials")
                    buttonHeight: 28
                    enabled: !decolog.activation.wpxSerialReviewBusy
                    onClicked: {
                        cabrilloDialog.serialReview = ""
                        if (!decolog.activation.requestWpxSerialReview()) cabrilloDialog.serialReview = qsTr("Cannot start serial review; reopen the log and retry.")
                    }
                }
                Item { Layout.fillWidth: true }
                GlassButton {
                    text: qsTr("Close")
                    buttonHeight: 28
                    onClicked: cabrilloDialog.close()
                }
                GlassButton {
                    id: arrl10Write
                    text: qsTr("Write the file…")
                    tone: Theme.primaryColor
                    filled: true
                    buttonHeight: 28
                    enabled: contestField.text.trim().length > 0 && callField2.text.trim().length > 0 && (!arrl10Reviewed.visible || arrl10Reviewed.checked)
                    onClicked: cabrilloFile.open()
                }
            }
            }
        }
    }
}
