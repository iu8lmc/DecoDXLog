import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Decodium.UI

DialogFrame {
    id: root
    title: qsTr("PREDICT satellite tracker")
    dialogKey: "predict-tracker"
    width: 720
    height: 600
    dotColor: Theme.secondaryColor
    info: qsTr("Tracker is read-only. Rotor 1 moves only when you request or enable pointing.")
    readonly property var tracker: decolog.predictTracker
    readonly property var planner: decolog.predictPassPlanner
    readonly property var schedule: decolog.predictPassSchedule
    property bool scheduleVisible: false
    property bool scheduleComplete: false
    property bool probingSchedule: false
    property bool probingScheduleSnapshot: false
    property bool probingSnapshotSchedule: false
    property bool probeSnapshotReady: false
    property bool probingScheduleNext: false
    property var selectedPass: ({})
    readonly property var sample: tracker.snapshot
    property var correction: ({})
    property bool probing: false
    property bool probingList: false
    property bool probingLive: false
    property bool probingPass: false
    property bool probingDraft: false
    property bool probingRigDraft: false
    property bool probingRotor: false
    property bool probingAutoRotor: false
    property bool probingAutoManual: false
    property bool probingAutoFollow: false
    property bool probingAutoLimit: false
    property bool probingAutoLocalLimit: false
    property double lastRotorCommandMs: 0
    property string rotorTrackingTle: ""
    property bool rotorTrackingActive: false
    property string rotorStopNotice: ""
    property double lastRotorAz: NaN
    property double lastRotorEl: NaN
    property bool probingDraftSave: false
    property string probingDraftMode: "CW"
    property string probingDraftMapping: "independent"
    property int probePassCount: 0
    property int probeLiveSuccesses: 0
    property bool listValid: false
    property string listHost: ""
    property string listPort: ""
    property bool resultValid: false
    property bool discardPending: false
    property bool passValid: false
    readonly property var plannedPass: selectedPass
    readonly property double passEpochMs: plannedPass.tleEpoch ? new Date(plannedPass.tleEpoch).getTime() : NaN
    readonly property double passAgeDays: isFinite(passEpochMs) ? (Date.now() - passEpochMs) / 86400000 : NaN
    readonly property double epochMs: sample.tleEpoch ? new Date(sample.tleEpoch).getTime() : NaN
    readonly property double ageDays: isFinite(epochMs) ? (Date.now() - epochMs) / 86400000 : NaN
    function invalidateSample() {
        root.resultValid = false
        root.correction = ({})
        if (correctionStatus) correctionStatus.text = ""
    }
    function probe(host, port, name) {
        probing = true
        hostField.text = host
        portField.text = String(port)
        satelliteField.text = name
        requestButton.clicked()
    }
    function probeList(host, port) {
        probingList = true
        hostField.text = host
        portField.text = String(port)
        listButton.clicked()
    }
    function probeLive(host, port, name) {
        probingLive = true
        probeLiveSuccesses = 0
        hostField.text = host
        portField.text = String(port)
        satelliteField.text = name
        autoRefresh.checked = true
        autoRefresh.toggled()
    }
    function probePass(host, port, name) {
        probingPass = true
        probePassCount = 0
        hostField.text = host
        portField.text = String(port)
        satelliteField.text = name
        firstPassButton.clicked()
    }
    function planningStart(text) {
        const value = String(text).trim()
        if (!value) return Math.floor(Date.now() / 1000)
        if (!/^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}Z$/.test(value)) return 0
        const millis = Date.parse(value)
        if (!isFinite(millis) || millis <= 0 || millis > 4102444800000) return 0
        const parsed = new Date(millis)
        if (parsed.toISOString() !== value.replace("Z", ".000Z")) return 0
        return Math.floor(millis / 1000)
    }
    function requestPlanningStart() {
        const start = planningStart(planningStartField.text)
        if (!start) status.text = qsTr("Enter a valid UTC start in YYYY-MM-DDTHH:MM:SSZ format, or leave it empty for now.")
        return start
    }
    function probeSchedule(host, port, name) {
        probingSchedule = true
        hostField.text = host
        portField.text = String(port)
        satelliteField.text = name
        scheduleCount.value = 3
        planningStartField.text = "2027-02-30T08:00:00Z"
        scheduleButton.clicked()
        console.warn("PROBE schedule invalid rejected=" + (!root.schedule.busy && status.text === qsTr("Enter a valid UTC start in YYYY-MM-DDTHH:MM:SSZ format, or leave it empty for now.")))
        planningStartField.text = "2027-01-15T08:00:00Z"
        console.warn("PROBE schedule start valid=" + planningStart(planningStartField.text) +
                     " invalid=" + (planningStart("2027-02-30T08:00:00Z") === 0 && planningStart("2027-01-15T08:00:00+01:00") === 0))
        scheduleButton.clicked()
    }
    function probeScheduleSnapshot(host, port, name) {
        hostField.text = host; portField.text = String(port); satelliteField.text = name
        scheduleCount.value = 2; planningStartField.text = "2027-01-15T08:00:00Z"
        probingScheduleSnapshot = true; scheduleButton.clicked()
    }
    function probeSnapshotSchedule(host, port, name) {
        hostField.text = host; portField.text = String(port); satelliteField.text = name
        scheduleCount.value = 2; planningStartField.text = "2027-01-15T08:00:00Z"
        probingSnapshotSchedule = true; probeSnapshotReady = false; root.refreshSnapshot()
    }
    function probeDraft(host, port, name, save, mode, mapping) {
        probingDraft = true
        probingDraftSave = !!save
        probingDraftMode = mode || "CW"
        probingDraftMapping = mapping || "independent"
        mappingBox.currentIndex = probingDraftMapping === "inverting" ? 1 : probingDraftMapping === "noninverting" ? 2 : 0
        offsetField.text = probingDraftMapping === "independent" ? "" : "10"
        halfWidthField.text = probingDraftMapping === "independent" ? "" : "50"
        hostField.text = host
        portField.text = String(port)
        satelliteField.text = name
        uplinkField.text = "146.000000"
        downlinkField.text = "435.000000"
        requestButton.clicked()
    }
    function probeRigDraft(host, port, name, save) {
        probingRigDraft = true
        probeDraft(host, port, name, !!save)
    }
    function probeRotor(host, port, name, follow, slow) { probingRotor=true; if (follow) decolog.rotor.followDx=true; hostField.text=host; portField.text=String(port); satelliteField.text=name; rotorProbeStart.interval=slow ? 5000 : 1200; rotorProbeStart.start() }
    function probeRotorAuto(host, port, name, manual, follow, limits, localLimit) { probingAutoRotor=true; probingAutoManual=!!manual; probingAutoFollow=!!follow; probingAutoLimit=!!limits; probingAutoLocalLimit=!!localLimit; hostField.text=host; portField.text=String(port); satelliteField.text=name; rotorProbeStart.interval=1200; rotorProbeStart.start() }
    Timer { id:rotorProbeStart; interval:1200; onTriggered:requestButton.clicked() }
    Timer { id:rotorProbeStop; interval:8000; onTriggered: { console.warn("PROBE satellite auto beforeStop=" + autoRotor.checked + " status=" + status.text); if (autoRotor.checked) { autoRotor.checked=false; autoRotor.toggled() } console.warn("PROBE satellite auto stopNotice=" + root.rotorStopNotice); if (root.probingAutoLimit) { const state=decolog.rotor.state; console.warn("PROBE satellite limit rejected=" + !decolog.rotor.pointSatellite(203.75,10) + " max=" + state.azMax + " invalid=" + state.limitsInvalid); root.probingAutoLimit=false } } }
    Timer { id:rotorProbeManual; interval:3000; onTriggered:decolog.rotor.gotoPosition(300,20) }
    Timer { id:rotorProbeFollow; interval:3000; onTriggered:decolog.rotor.followDx=true }
    Timer { id:rotorProbeLocalLimit; interval:3000; onTriggered:decolog.rotor.setLimit("az_max",180) }
    function pointRotor() {
        if (!root.resultValid) { status.text=qsTr("Read the selected satellite before pointing the rotor."); return false }
        const target=root.tracker.rotorTarget(satelliteField.text)
        if (!target.ok) { status.text=target.error; return false }
        const rotor=decolog.rotor
        if (!rotor.enabled || !rotor.connected || !rotor.state.hasAz || !rotor.state.hasEl || rotor.backend === "arco") {
            status.text=qsTr("Rotor 1 must be connected and support azimuth and elevation."); return false
        }
        if (rotor.followDx) { status.text=qsTr("Turn off Follow DX on rotor 1 before satellite pointing."); return false }
        if (!rotor.pointSatellite(target.azimuth,target.elevation)) { status.text=qsTr("Rotor 1 is no longer ready for satellite pointing."); return false }
        status.text=qsTr("Pointing requested for rotor 1; verify the rotor position.")
        return true
    }
    function stopRotorTracking(message, preserveManualCommand) {
        if (!autoRotor.checked && !rotorTrackingActive) return
        const wasActive=rotorTrackingActive
        const shouldStop=!preserveManualCommand && rotorTrackingActive && decolog.rotor.enabled && decolog.rotor.connected && !decolog.rotor.followDx
        rotorTrackingActive=false
        autoRotor.checked=false; lastRotorCommandMs=0; rotorTrackingTle=""; lastRotorAz=NaN; lastRotorEl=NaN
        if (shouldStop) decolog.rotor.stopNow(false)
        if (wasActive && !preserveManualCommand)
            rotorStopNotice=shouldStop ? qsTr("Stop requested. Verify that rotor 1 has stopped.") : qsTr("No stop command was sent. Rotor 1 may still be moving.")
        if (message && wasActive && !preserveManualCommand) rotorStopNotice=message + " " + rotorStopNotice
        if (message) status.text=message
    }
    function rotorStillAvailable() {
        const rotor=decolog.rotor
        return rotor.enabled && rotor.connected && rotor.state.hasAz && rotor.state.hasEl && !String(rotor.state.error || "").length && rotor.backend !== "arco" && !rotor.followDx
    }
    Connections {
        target:decolog.rotor
        function onStateChanged() { if (autoRotor.checked && !root.rotorStillAvailable()) root.stopRotorTracking(String(decolog.rotor.state.error || "").length ? qsTr("Automatic rotor tracking stopped: the rotor reported an error.") : qsTr("Automatic rotor tracking stopped: rotor unavailable or Follow DX enabled.")) }
        function onChanged() { if (autoRotor.checked && !root.rotorStillAvailable()) root.stopRotorTracking(qsTr("Automatic rotor tracking stopped: rotor unavailable or Follow DX enabled.")) }
        function onManualCommandStarting() { if (autoRotor.checked) root.stopRotorTracking(qsTr("Automatic rotor tracking stopped for another rotor command."),true) }
        function onLimitsChanging() { if (autoRotor.checked) root.stopRotorTracking(qsTr("Automatic rotor tracking stopped because rotor limits are changing.")) }
    }
    function calculateCorrection() {
        if (!root.resultValid || root.sample.satellite !== satelliteField.text.trim()) {
            correction = ({ok: false, error: qsTr("Read the selected satellite first.")})
            return false
        }
        const mapping=["independent", "inverting", "noninverting"][mappingBox.currentIndex]
        if (!mapping) { correction=({ok:false, error:qsTr("Select a transponder model.")}); return false }
        const nominal=root.tracker.nominalTransponderPair(Number(uplinkField.text.replace(",", ".")),
            Number(downlinkField.text.replace(",", ".")), mapping === "independent" ? 0 : Number(offsetField.text.replace(",", ".")),
            mapping === "independent" ? 0 : Number(halfWidthField.text.replace(",", ".")), mapping)
        if (!nominal.ok) { correction=nominal; return false }
        correction = root.tracker.correctedFrequencies(nominal.txMHz,nominal.rxMHz)
        return !!correction.ok
    }
    function prepareDraft() {
        if (satelliteQso.visible) {
            correctionStatus.text = qsTr("Finish or close the existing satellite QSO draft first.")
            satelliteQso.raise()
            return
        }
        if (!root.calculateCorrection()) { correctionStatus.text = root.correction.error; return }
        satelliteQso.initialSatellite = root.sample.satellite
        satelliteQso.initialTxMHz = Number(root.correction.txMHz).toFixed(6)
        satelliteQso.initialRxMHz = Number(root.correction.rxMHz).toFixed(6)
        const received = new Date(root.sample.receivedAt)
        satelliteQso.initialTrackerReceivedAt = isNaN(received.getTime()) ? "" : received.toISOString()
        satelliteQso.initialTrackerElevation = Number(root.sample.elevation)
        satelliteQso.open()
        correctionStatus.text = qsTr("Review the draft before saving; no radio command was sent.")
    }
    function selectSchedulePass(index) {
        if (!root.scheduleVisible || !root.scheduleComplete || root.schedule.busy || index < 0 || index >= root.schedule.passes.length ||
                Number(root.schedule.passes[index].maxElevation) < minimumElevation.value)
            return
        root.selectedPass = root.schedule.passes[index]
        root.passValid = true
        status.text = qsTr("Pass selected for review; no radio command sent.")
    }
    function requestPass(start) {
        autoRefresh.checked = false
        refreshTimer.stop()
        root.passValid = false
        status.text = qsTr("Predicting pass…")
        if (!root.planner.request(hostField.text.trim(), Number(portField.text), satelliteField.text.trim(), start)) {
            status.text = qsTr("Enter a valid server and satellite name for pass prediction.")
            if (root.probingPass) { console.warn("PROBE predictPass success=false invalid=true"); root.probingPass = false }
        }
    }
    function refreshSnapshot() {
        root.discardPending = false
        root.resultValid = false
        status.text = qsTr("Reading…")
        if (!root.tracker.request(hostField.text.trim(), Number(portField.text), satelliteField.text.trim())) {
            autoRefresh.checked = false
            status.text = qsTr("Enter a numeric IP, port and satellite name (up to 25 characters).")
            if (root.probing) { console.warn("PROBE predict success=false invalid=true"); root.probing = false }
        }
    }
    onClosed: {
        root.stopRotorTracking("")
        autoRefresh.checked = false
        refreshTimer.stop()
        root.resultValid = false
        root.discardPending = true
        root.planner.cancel()
        root.schedule.cancel()
        root.scheduleVisible = false
        root.passValid = false
        root.selectedPass = ({})
    }
    Timer {
        id: refreshTimer
        interval: 2500
        repeat: false
        onTriggered: if (root.visible && autoRefresh.checked && !root.tracker.busy) root.refreshSnapshot()
    }
    Timer {
        id: correctionAgeTimer
        interval: 10000
        onTriggered: {
            if (root.correction.ok && !satelliteQso.visible)
                correctionStatus.text = qsTr("Tracker reading expired; read it again.")
            root.correction = ({})
        }
    }
    NewQsoDialog { id: satelliteQso; profileDialogKey: "predict-satellite-qso" }
    Connections {
        target: root.schedule
        function onFinished(success, error) {
            root.scheduleComplete = success
            const snapshotTleChanged = success && root.resultValid && root.schedule.passes.length > 0 &&
                    root.sample.tleFingerprint !== root.schedule.passes[0].tleFingerprint
            if (snapshotTleChanged) { root.invalidateSample(); root.tracker.discardSnapshot() }
            scheduleStatus.text = success ? (snapshotTleChanged ? qsTr("Passes received; orbital data changed, so the previous tracker reading was cleared.") : qsTr("Requested passes received")) : qsTr("Incomplete schedule: %1").arg(error)
            if (root.probingScheduleSnapshot) {
                if (!success) { console.warn("PROBE schedule snapshot setup failed=" + error); root.probingScheduleSnapshot = false }
                else { root.selectSchedulePass(0); root.refreshSnapshot() }
            }
            if (root.probingSnapshotSchedule && root.probeSnapshotReady) {
                console.warn("PROBE snapshot schedule success=" + success + " valid=" + root.resultValid + " visible=" + root.scheduleVisible + " available=" + !!root.tracker.snapshot.satellite)
                root.probingSnapshotSchedule = false
            }
            if (root.probingSchedule) {
                console.warn("PROBE predictSchedule success=" + success + " count=" + root.schedule.passes.length
                             + " rendered=" + scheduleRepeater.count + " old=" + (root.schedule.passes.length > 0 &&
                             (Date.now() - new Date(root.schedule.passes[0].tleEpoch).getTime()) / 86400000 > 14))
                console.warn("PROBE predictSchedule status=" + scheduleStatus.text)
                if (!success && root.schedule.passes.length > 0) {
                    scheduleRepeater.itemAt(0).selectPass()
                    console.warn("PROBE incomplete schedule blocked=" + !root.passValid)
                }
                root.probingSchedule = false
                if (success && root.schedule.passes.length >= 2) {
                    scheduleRepeater.itemAt(1).selectPass()
                    scheduleCount.value = 4
                    console.warn("PROBE schedule count changed cleared=" + (!root.passValid && !root.scheduleVisible && !nextPassButton.enabled))
                    scheduleCount.value = 3
                    root.scheduleVisible = true // restore the fixture to exercise the independent elevation and following-pass cases
                    scheduleRepeater.itemAt(1).selectPass()
                    minimumElevation.value = 31
                    const cleared = !root.passValid
                    root.selectSchedulePass(1)
                    const blocked = !root.passValid
                    let hidden = 0
                    for (let i = 0; i < scheduleRepeater.count; ++i)
                        if (!scheduleRepeater.itemAt(i).visible) ++hidden
                    minimumElevation.value = 30
                    let restored = 0
                    for (let i = 0; i < scheduleRepeater.count; ++i)
                        if (scheduleRepeater.itemAt(i).visible) ++restored
                    console.warn("PROBE schedule filter hidden=" + hidden + " restored=" + restored + " cleared=" + cleared + " blocked=" + blocked)
                    scheduleRepeater.itemAt(1).selectPass()
                    console.warn("PROBE selectedSchedule aos=" + root.plannedPass.aos + " next=" + nextPassButton.enabled)
                    root.probingScheduleNext = true
                    nextPassButton.clicked()
                }
            }
        }
    }
    Connections {
        target: root.planner
        function onFinished(success, error) {
            const scheduleTleChanged = success && root.scheduleVisible && root.scheduleComplete &&
                    root.schedule.passes.length > 0 && root.schedule.passes[0].tleFingerprint !== root.planner.pass.tleFingerprint
            const snapshotTleChanged = success && root.resultValid && root.sample.tleFingerprint !== root.planner.pass.tleFingerprint
            if (scheduleTleChanged) { root.scheduleVisible = false; root.scheduleComplete = false }
            if (snapshotTleChanged) { root.invalidateSample(); root.tracker.discardSnapshot() }
            root.selectedPass = success ? root.planner.pass : ({})
            root.passValid = success && root.visible
            if (root.probingScheduleNext) {
                console.warn("PROBE selectedScheduleNext success=" + success + " aos=" + (root.plannedPass.aos || 0))
                console.warn("PROBE following pass schedule consistent=" + (!root.scheduleVisible || !success || root.schedule.passes[0].tleFingerprint === root.plannedPass.tleFingerprint))
                planningStartField.text = "2027-01-16T08:00:00Z"
                console.warn("PROBE schedule start changed cleared=" + (!root.passValid && !root.scheduleVisible && !nextPassButton.enabled))
                root.probingScheduleNext = false
            }
            status.text = success ? (snapshotTleChanged ? qsTr("Pass received; orbital data changed, so the previous tracker reading was cleared.") : scheduleTleChanged ? qsTr("Pass received; orbital data changed, so the previous schedule was cleared.") : qsTr("Pass received")) : qsTr("Tracker error: %1").arg(error)
            if (root.probingPass) {
                ++root.probePassCount
                if (root.probePassCount === 1 && success) {
                    console.warn("PROBE predictPass success=" + success + " rendered=" + passSummary.visible
                                 + " max=" + (root.plannedPass.maxElevation || 0) + " old=" + (root.passAgeDays > 14))
                    scheduleCount.value = 4
                    console.warn("PROBE single pass count preserved=" + (root.passValid && nextPassButton.enabled))
                    scheduleCount.value = 3
                    Qt.callLater(() => nextPassButton.clicked())
                } else {
                    console.warn("PROBE predictPassNext success=" + success + " rendered=" + passSummary.visible)
                    root.probingPass = false
                }
            }
        }
    }
    Connections {
        target: root.tracker
        function onSatellitesFinished(success, error) {
            root.listValid = success && root.listHost === hostField.text.trim() && root.listPort === portField.text.trim()
            status.text = root.listValid ? qsTr("Satellite list received") : qsTr("Tracker error: %1").arg(error)
            if (root.probingList) {
                if (success && satelliteChoices.count > 0) {
                    satelliteChoices.currentIndex = 0
                    satelliteChoices.activated(0)
                }
                console.warn("PROBE predictList success=" + success + " count=" + satelliteChoices.count
                             + " selected=" + satelliteField.text + " error=" + error)
                root.probingList = false
            }
        }
        function onFinished(success, error) {
            root.resultValid = success && root.visible && !root.discardPending
            const changedSchedule = root.resultValid && root.scheduleVisible && root.scheduleComplete && root.schedule.passes.length > 0 &&
                    root.schedule.passes[0].tleFingerprint !== root.sample.tleFingerprint
            const changedPass = root.resultValid && root.passValid && root.plannedPass.tleFingerprint !== root.sample.tleFingerprint
            if (changedSchedule) { root.scheduleVisible = false; root.scheduleComplete = false }
            if (changedPass) { root.passValid = false; root.selectedPass = ({}) }
            root.correction = ({})
            correctionStatus.text = ""
            if (root.resultValid) correctionAgeTimer.restart()
            else correctionAgeTimer.stop()
            status.text = success ? ((changedSchedule || changedPass) ? qsTr("Snapshot received; orbital data changed, so previous predictions were cleared.") : qsTr("Snapshot received")) : qsTr("Tracker error: %1").arg(error)
            if (autoRotor.checked) {
                const now=Date.now()
                const target=root.tracker.rotorTarget(satelliteField.text)
                if (!root.resultValid || !autoRefresh.checked || changedSchedule || changedPass || !target.ok || !root.rotorStillAvailable() ||
                        !root.rotorTrackingTle || root.rotorTrackingTle !== root.sample.tleFingerprint || now < root.lastRotorCommandMs)
                    root.stopRotorTracking(qsTr("Automatic rotor tracking stopped; review the tracker and rotor."))
                else if (now-root.lastRotorCommandMs >= 5000) {
                    const difference=Math.abs(Number(target.azimuth)-root.lastRotorAz)
                    const azChange=Math.min(difference,360-difference)
                    if (azChange >= 1 || Math.abs(Number(target.elevation)-root.lastRotorEl) >= 1) {
                        if (root.pointRotor()) { root.lastRotorCommandMs=now; root.lastRotorAz=Number(target.azimuth); root.lastRotorEl=Number(target.elevation) }
                        else root.stopRotorTracking(status.text)
                    }
                }
            }
            if (root.probingScheduleSnapshot) {
                console.warn("PROBE schedule snapshot success=" + success + " visible=" + root.scheduleVisible + " pass=" + root.passValid)
                root.probingScheduleSnapshot = false
            }
            if (root.probingSnapshotSchedule && !root.probeSnapshotReady) {
                if (success) { root.probeSnapshotReady = true; scheduleButton.clicked() }
                else { console.warn("PROBE snapshot schedule setup failed=" + error); root.probingSnapshotSchedule = false }
            }
            if (root.resultValid && autoRefresh.checked) refreshTimer.start()
            if (!success) { autoRefresh.checked = false; refreshTimer.stop() }
            if (root.probingLive) {
                if (success) ++root.probeLiveSuccesses
                else {
                    console.warn("PROBE predictLive stopped=" + !autoRefresh.checked + " rendered=" + satelliteStatus.visible
                                 + " successes=" + root.probeLiveSuccesses)
                    root.probingLive = false
                }
            }
            if (root.probing) {
                console.warn("PROBE predict success=" + success + " satellite=" + (root.sample.satellite || "")
                             + " old=" + (root.ageDays > 14) + " rendered=" + satelliteStatus.visible
                             + " warning=" + (staleNotice.visible && root.ageDays > 14) + " error=" + error)
                root.probing = false
            }
            if (root.probingRotor) {
                console.warn("PROBE satellite rotor sent=" + root.pointRotor() + " status=" + status.text)
                root.probingRotor=false
            }
            if (root.probingAutoRotor) {
                root.probingAutoRotor=false
                if (success) {
                    autoRefresh.checked=true; refreshTimer.start(); autoRotor.checked=true; autoRotor.toggled()
                    console.warn("PROBE satellite auto started=" + autoRotor.checked); rotorProbeStop.start()
                    console.warn("PROBE satellite external warning=" + externalRotorNotice.visible + " text=" + externalRotorNotice.text)
                    if (root.probingAutoManual) { root.probingAutoManual=false; rotorProbeManual.start() }
                    if (root.probingAutoFollow) { root.probingAutoFollow=false; rotorProbeFollow.start() }
                    if (root.probingAutoLocalLimit) { root.probingAutoLocalLimit=false; rotorProbeLocalLimit.start() }
                } else console.warn("PROBE satellite auto setup=false")
            }
            if (root.probingDraft) {
                if (success) {
                    if (root.probingDraftMapping !== "independent") {
                        offsetField.text="51"; const rejected=!root.calculateCorrection()
                        console.warn("PROBE predictLinear outside=" + rejected + " draft=" + satelliteQso.visible)
                        offsetField.text="10"
                    }
                    prepareDraftButton.clicked()
                    console.warn("PROBE predictDraft visible=" + satelliteQso.visible + " tx=" + satelliteQso.initialTxForProbe
                                 + " rx=" + satelliteQso.initialRxForProbe + " sat=" + satelliteQso.initialSatelliteForProbe)
                    if (root.probingRigDraft && satelliteQso.visible) {
                        satelliteQso.probeTrackerSelections()
                        root.probingRigDraft = false
                    }
                    prepareDraftButton.clicked()
                    console.warn("PROBE predict horizon tracker=" + belowHorizonNotice.visible + " draft=" + satelliteQso.trackerBelowHorizonForProbe)
                    console.warn("PROBE predictDraftPreserved=" + satelliteQso.visible + " notice=" + (correctionStatus.text.length > 0))
                    if (root.probingDraftSave && satelliteQso.visible) {
                        console.warn("PROBE predictDraftBeforeSave count=" + decolog.currentLogInfo().qsos)
                        satelliteQso.probeTrackerDraftSave(root.probingDraftMode)
                    }
                } else console.warn("PROBE predictDraft failed=" + error)
                root.probingDraft = false
            }
        }
    }
    body: ScrollView {
        id: dialogScroll
        anchors.margins: 16
        clip: true
        contentWidth: availableWidth
        ColumnLayout {
        width: dialogScroll.availableWidth
        spacing: 12
        Text { text: qsTr("PREDICT UDP server"); color: Theme.textPrimary; font.bold: true }
        RowLayout {
            Layout.fillWidth: true
            StyledTextField { id: hostField; text: "127.0.0.1"; placeholderText: qsTr("IP address"); Accessible.name: qsTr("Tracker IP address"); Layout.fillWidth: true; enabled: !root.tracker.busy && !root.planner.busy && !root.schedule.busy && !autoRefresh.checked; onTextChanged: { root.listValid = false; root.invalidateSample(); root.passValid = false; root.scheduleVisible = false } }
            StyledTextField { id: portField; text: "1210"; placeholderText: qsTr("Port"); Accessible.name: qsTr("Tracker port"); validator: IntValidator { bottom: 1; top: 65535 } Layout.preferredWidth: 90; enabled: !root.tracker.busy && !root.planner.busy && !root.schedule.busy && !autoRefresh.checked; onTextChanged: { root.listValid = false; root.invalidateSample(); root.passValid = false; root.scheduleVisible = false } }
            StyledTextField { id: satelliteField; placeholderText: qsTr("Exact satellite name"); Accessible.name: qsTr("Exact satellite name"); Layout.fillWidth: true; enabled: !root.tracker.busy && !root.planner.busy && !root.schedule.busy && !autoRefresh.checked; onTextChanged: { root.invalidateSample(); root.passValid = false; root.scheduleVisible = false } }
            GlassButton {
                id: requestButton
                text: qsTr("Read snapshot")
                enabled: !root.tracker.busy && !root.planner.busy && !root.schedule.busy && !autoRefresh.checked && portField.acceptableInput
                onClicked: root.refreshSnapshot()
            }
        }
        RowLayout {
            Layout.fillWidth: true
            GlassButton {
                id: listButton
                text: qsTr("Load satellites")
                enabled: !root.tracker.busy && !root.planner.busy && !root.schedule.busy && !autoRefresh.checked && portField.acceptableInput
                onClicked: {
                    root.listValid = false
                    satelliteField.text = ""
                    root.listHost = hostField.text.trim()
                    root.listPort = portField.text.trim()
                    status.text = qsTr("Reading…")
                    if (!root.tracker.requestSatellites(hostField.text.trim(), Number(portField.text))) {
                        status.text = qsTr("Enter a numeric IP and a valid port.")
                        if (root.probingList) { console.warn("PROBE predictList success=false invalid=true"); root.probingList = false }
                    }
                }
            }
            StyledComboBox {
                id: satelliteChoices
                Layout.fillWidth: true
                Accessible.name: qsTr("Available tracked satellites")
                enabled: !root.tracker.busy && !root.planner.busy && !root.schedule.busy && !autoRefresh.checked
                model: root.listValid ? root.tracker.satellites : []
                onActivated: if (currentIndex >= 0) satelliteField.text = currentText
            }
        }
        CheckBox {
            id: autoRefresh
            text: qsTr("Refresh automatically (2.5 s after each reading)")
            enabled: root.visible && !root.planner.busy && !root.schedule.busy && (!root.tracker.busy || checked) && portField.acceptableInput
            onToggled: {
                if (checked) root.refreshSnapshot()
                else { refreshTimer.stop(); root.stopRotorTracking(qsTr("Automatic rotor tracking stopped.")) }
            }
        }
        GlassButton {
            text:qsTr("Point rotor 1 to satellite")
            Accessible.name:qsTr("Point rotor 1 to the current satellite position")
            enabled:root.resultValid && !root.tracker.busy
            onClicked:root.pointRotor()
        }
        Text {
            id:externalRotorNotice
            Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.warningColor
            visible:decolog.rotor.enabled && decolog.rotor.backend !== "builtin"
            text:qsTr("Other clients of an external rotor server may issue commands that this tracker cannot detect.")
        }
        Text {
            Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.warningColor
            visible:root.rotorStopNotice.length>0; text:root.rotorStopNotice
        }
        CheckBox {
            id:autoRotor
            text:qsTr("Track satellite with rotor 1 automatically")
            enabled:checked || (root.visible && autoRefresh.checked && root.resultValid && !root.tracker.busy)
            onToggled: {
                if (checked) {
                    if (root.pointRotor()) { root.rotorStopNotice=""; root.rotorTrackingActive=true; root.lastRotorCommandMs=Date.now(); root.rotorTrackingTle=root.sample.tleFingerprint || ""; root.lastRotorAz=Number(root.sample.azimuth); root.lastRotorEl=Number(root.sample.elevation) }
                    else root.stopRotorTracking(status.text)
                } else root.stopRotorTracking(qsTr("Automatic rotor tracking stopped; verify the rotor has stopped."))
            }
        }
        RowLayout {
            Layout.fillWidth:true; spacing:8
            Text { text:qsTr("Transponder model"); color:Theme.textSecondary }
            StyledComboBox { id:mappingBox; Layout.fillWidth:true
                model:[qsTr("Independent frequencies / FM"),qsTr("Linear: inverting"),qsTr("Linear: non-inverting")]
                onActivated:{ root.correction=({}); correctionStatus.text="" } }
        }
        RowLayout {
            Layout.fillWidth:true; spacing:8; visible:mappingBox.currentIndex>0
            StyledTextField { id:offsetField; Layout.fillWidth:true; placeholderText:qsTr("Uplink centre offset (kHz)"); Accessible.name:qsTr("Uplink centre offset in kHz"); onTextChanged:{ root.correction=({}); if (correctionStatus) correctionStatus.text="" } }
            StyledTextField { id:halfWidthField; Layout.fillWidth:true; placeholderText:qsTr("Half bandwidth (kHz)"); Accessible.name:qsTr("Linear half bandwidth in kHz"); onTextChanged:{ root.correction=({}); if (correctionStatus) correctionStatus.text="" } }
        }
        Text { Layout.fillWidth:true; visible:mappingBox.currentIndex>0; wrapMode:Text.WordWrap; color:Theme.warningColor
            text:qsTr("Enter nominal uplink/downlink centre frequencies and half bandwidth for this transponder. This ideal 1:1 mapping is not a satellite catalogue; verify current limits and operating mode.") }
        RowLayout {
            Layout.fillWidth: true
            StyledTextField { id: uplinkField; Layout.fillWidth: true; placeholderText: mappingBox.currentIndex>0 ? qsTr("Uplink centre TX MHz") : qsTr("Nominal uplink TX MHz"); Accessible.name: qsTr("Nominal uplink TX MHz"); onTextChanged: { root.correction = ({}); if (correctionStatus) correctionStatus.text = "" } }
            StyledTextField { id: downlinkField; Layout.fillWidth: true; placeholderText: mappingBox.currentIndex>0 ? qsTr("Downlink centre RX MHz") : qsTr("Nominal downlink RX MHz"); Accessible.name: qsTr("Nominal downlink RX MHz"); onTextChanged: { root.correction = ({}); if (correctionStatus) correctionStatus.text = "" } }
            GlassButton { text: qsTr("Preview Doppler"); enabled: root.resultValid && !root.tracker.busy; onClicked: { root.calculateCorrection(); correctionStatus.text = root.correction.ok ? qsTr("Corrected TX %1 MHz · RX %2 MHz").arg(Number(root.correction.txMHz).toFixed(6)).arg(Number(root.correction.rxMHz).toFixed(6)) : root.correction.error } }
            GlassButton { id: prepareDraftButton; text: qsTr("Prepare QSO…"); enabled: root.resultValid && !root.tracker.busy; onClicked: root.prepareDraft() }
        }
        Text { id: correctionStatus; Layout.fillWidth: true; color: Theme.textSecondary; wrapMode: Text.Wrap }
        StyledTextField {
            id: planningStartField
            Layout.fillWidth: true
            placeholderText: qsTr("Planning start UTC: YYYY-MM-DDTHH:MM:SSZ (empty = now)")
            Accessible.name: qsTr("Optional UTC planning start")
            enabled: !root.planner.busy && !root.schedule.busy
            onTextChanged: { root.passValid = false; root.scheduleVisible = false }
        }
        RowLayout {
            Layout.fillWidth: true
            GlassButton { id: firstPassButton; text: qsTr("Predict next pass"); enabled: !root.tracker.busy && !root.planner.busy && !root.schedule.busy && portField.acceptableInput; onClicked: { const start = root.requestPlanningStart(); if (start) root.requestPass(start) } }
            GlassButton { id: nextPassButton; text: qsTr("Following pass"); enabled: root.passValid && !root.tracker.busy && !root.planner.busy && !root.schedule.busy; onClicked: root.requestPass(Number(root.plannedPass.los) + 1) }
            GlassButton { text: qsTr("Cancel prediction"); visible: root.planner.busy; onClicked: root.planner.cancel() }
        }
        RowLayout {
            Layout.fillWidth: true
            Text { text: qsTr("Minimum sampled elevation (°)"); color: Theme.textSecondary }
            SpinBox {
                id: minimumElevation; from: 0; to: 90; value: 0; editable: true
                Accessible.name: qsTr("Minimum sampled elevation in degrees")
                onValueChanged: {
                    if (root.passValid && Number(root.plannedPass.maxElevation) < value &&
                        root.schedule.passes.some(p => Number(p.aos) === Number(root.plannedPass.aos))) {
                        root.passValid = false
                        root.selectedPass = ({})
                    }
                }
            }
            Text { text: qsTr("Number of passes"); color: Theme.textSecondary }
            SpinBox {
                id: scheduleCount; from: 1; to: 10; value: 3; editable: true; enabled: !root.schedule.busy; Accessible.name: qsTr("Number of predicted passes")
                onValueChanged: if (root.scheduleVisible) { root.scheduleVisible=false; root.passValid=false; root.selectedPass=({}) }
            }
            GlassButton {
                id: scheduleButton
                text: qsTr("Plan passes")
                enabled: !root.tracker.busy && !root.planner.busy && !root.schedule.busy && portField.acceptableInput
                onClicked: {
                    const start = root.requestPlanningStart()
                    if (!start) return
                    autoRefresh.checked = false
                    refreshTimer.stop()
                    root.scheduleVisible = true
                    root.scheduleComplete = false
                    root.passValid = false
                    root.selectedPass = ({})
                    scheduleStatus.text = qsTr("Predicting passes…")
                    if (!root.schedule.request(hostField.text.trim(), Number(portField.text), satelliteField.text.trim(), start, scheduleCount.value)) {
                        root.scheduleVisible = false
                        status.text = qsTr("Enter a valid server and satellite name.")
                    }
                }
            }
            GlassButton { text: qsTr("Cancel plan"); visible: root.schedule.busy; onClicked: root.schedule.cancel() }
        }
        Text { id: scheduleStatus; Layout.fillWidth: true; visible: root.scheduleVisible && !root.schedule.busy; color: Theme.textSecondary; wrapMode: Text.Wrap }
        Text { Layout.fillWidth: true; visible: root.scheduleVisible && root.schedule.busy; color: Theme.textSecondary; wrapMode: Text.Wrap
            text: qsTr("Predicting pass %1 of %2…").arg(root.schedule.passes.length + 1).arg(scheduleCount.value) }
        Text { Layout.fillWidth: true; visible: root.scheduleVisible && root.schedule.passes.length > 0; color: Theme.textSecondary; wrapMode: Text.Wrap
            text: qsTr("Showing %1 of %2 predicted passes at or above the minimum sampled elevation.")
                  .arg(root.schedule.passes.filter(p => Number(p.maxElevation) >= minimumElevation.value).length).arg(root.schedule.passes.length) }
        Text { Layout.fillWidth: true; visible: root.scheduleVisible && root.schedule.passes.length > 0; color: Theme.warningColor; wrapMode: Text.Wrap
            text: qsTr("Predictions use sampled elevations and the same TLE. Check the TLE epoch and current operating conditions before use.") }
        Repeater {
            id: scheduleRepeater
            model: root.scheduleVisible ? root.schedule.passes : []
            RowLayout {
                required property var modelData
                required property int index
                Layout.fillWidth: true
                visible: Number(modelData.maxElevation) >= minimumElevation.value
                function selectPass() { selectPassButton.clicked() }
                Text {
                    Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.textPrimary
                    text: qsTr("UTC %1 – %2 · maximum sampled elevation %3° · TLE epoch %4")
                        .arg(new Date(Number(modelData.aos) * 1000).toISOString())
                        .arg(new Date(Number(modelData.los) * 1000).toISOString())
                        .arg(modelData.maxElevation)
                        .arg(new Date(modelData.tleEpoch).toISOString())
                }
                GlassButton {
                    id: selectPassButton
                    text: root.passValid && Number(root.plannedPass.aos) === Number(modelData.aos) ? qsTr("Selected") : qsTr("Select")
                    Accessible.name: qsTr("Select pass %1").arg(index + 1)
                    enabled: root.scheduleComplete && !root.schedule.busy && !root.planner.busy && !root.tracker.busy
                    onClicked: root.selectSchedulePass(index)
                }
            }
        }
        Text {
            id: passSummary
            Layout.fillWidth: true
            visible: root.passValid
            text: root.passValid ? qsTr("Selected pass UTC: %1 – %2 · maximum sampled elevation %3°")
                  .arg(new Date(Number(root.plannedPass.aos) * 1000).toISOString())
                  .arg(new Date(Number(root.plannedPass.los) * 1000).toISOString())
                  .arg(root.plannedPass.maxElevation) : ""
            color: Theme.textPrimary
            wrapMode: Text.Wrap
        }
        Text {
            Layout.fillWidth: true
            visible: root.passValid
            text: qsTr("Prediction TLE epoch: %1").arg(isFinite(root.passEpochMs) ? new Date(root.passEpochMs).toISOString() : "—")
                  + (root.passAgeDays < 0 || root.passAgeDays > 14 ? " · " + qsTr("Orbital data may be stale; verify before use.") : "")
            color: root.passAgeDays < 0 || root.passAgeDays > 14 ? Theme.warningColor : Theme.textSecondary
            wrapMode: Text.Wrap
        }
        Text { id: status; Layout.fillWidth: true; text: root.tracker.busy ? qsTr("Reading…") : ""; color: Theme.textSecondary; wrapMode: Text.Wrap }
        Text { id: satelliteStatus; visible: root.resultValid && !!root.sample.satellite; text: qsTr("Satellite: %1").arg(root.sample.satellite || ""); color: Theme.textPrimary; font.bold: true }
        Text { visible: root.resultValid && !!root.sample.satellite; text: qsTr("Azimuth: %1° · Elevation: %2°").arg(root.sample.azimuth).arg(root.sample.elevation); color: Theme.textPrimary }
        Text { id:belowHorizonNotice; Layout.fillWidth:true; visible:root.resultValid && !!root.sample.satellite && Number(root.sample.elevation)<0
            text:qsTr("Below the tracker station's horizon at this snapshot. Verify the pass and station location before operating.")
            color:Theme.warningColor; wrapMode:Text.Wrap }
        Text { visible: root.resultValid && !!root.sample.satellite; text: qsTr("Next AOS/LOS (Unix UTC): %1").arg(root.sample.nextEventUnix); color: Theme.textSecondary }
        Text { visible: root.resultValid && !!root.sample.satellite; text: qsTr("Doppler at 100 MHz: %1 Hz").arg(root.sample.doppler100MHz); color: Theme.textSecondary }
        Text { visible: root.resultValid && !!root.sample.satellite; text: qsTr("Received (UTC): %1").arg(root.sample.receivedAt ? new Date(root.sample.receivedAt).toISOString() : "—"); color: Theme.textSecondary }
        Text { visible: root.resultValid && !!root.sample.satellite; text: qsTr("TLE epoch (UTC): %1").arg(isFinite(root.epochMs) ? new Date(root.epochMs).toISOString() : "—"); color: Theme.textSecondary }
        Text {
            id: staleNotice
            Layout.fillWidth: true
            visible: root.resultValid && !!root.sample.satellite
            text: !isFinite(root.ageDays) ? qsTr("TLE age unavailable") : root.ageDays < 0 ? qsTr("TLE epoch is in the future; check clocks.") : root.ageDays > 14 ? qsTr("TLE is %1 days old; update orbital data before use.").arg(Math.floor(root.ageDays)) : qsTr("TLE age: %1 days (check suitability for this satellite).").arg(Math.floor(root.ageDays))
            color: !isFinite(root.ageDays) || root.ageDays < 0 || root.ageDays > 14 ? Theme.warningColor : Theme.textSecondary
            wrapMode: Text.Wrap
        }
        Text { Layout.fillWidth: true; text: qsTr("A received snapshot does not guarantee current tracking. PREDICT must be running and its orbital data must be maintained."); color: Theme.textSecondary; wrapMode: Text.Wrap }
        Item { Layout.fillHeight: true }
        }
    }
}
