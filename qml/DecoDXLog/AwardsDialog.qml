// DecoDXLog — award: elenco a sinistra con lavorati/confermati, tabella a destra
// con un elemento per riga e una colonna per banda (● confermato, ○ lavorato),
// i totali per banda in fondo e, per i locatori, una mappa.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import QtQuick.Window
import QtCore
import Decodium.UI

DialogFrame {
    id: root
    function probeLocalFileUrl(path) { const p=String(path).replace(/\\/g,"/"); return "file://" + (p.startsWith("/") ? "" : "/") + encodeURI(p).replace(/#/g,"%23").replace(/\?/g,"%3F") }

    signal openQso(var id)
    signal openPaperQueue()

    function showEntityQsos(key, name, band) {
        entityQsos.requestToken = Date.now().toString() + Math.random().toString()
        entityQsos.rows = []; entityQsos.loading = true; entityQsos.failed = false
        entityQsos.title = (current.title || awardId) + " · " + (name || key) + (band ? " · " + band : "")
        entityQsos.show(); entityQsos.raise()
        decolog.requestAwardEntityQsos(entityQsos.requestToken, awardId, key, band || "")
    }
    Window {
        id: entityQsos
        width: 720; height: 440; minimumWidth: 420; minimumHeight: 240
        transientParent: root
        flags: Qt.Window | Qt.WindowTitleHint | Qt.WindowCloseButtonHint | Qt.WindowSystemMenuHint
        color: Theme.bgDeep
        property string requestToken: ""
        property var rows: []
        property bool loading: false
        property bool failed: false
        Connections {
            target: decolog
            function onAwardEntityQsosReady(token, rows, ok) {
                if (token !== entityQsos.requestToken) return
                entityQsos.rows = rows; entityQsos.loading = false; entityQsos.failed = !ok
            }
        }
        ColumnLayout {
            anchors.fill: parent; anchors.margins: 14; spacing: 8
            Text {
                Layout.fillWidth: true
                text: entityQsos.loading ? qsTr("Loading QSOs…") : entityQsos.failed ? qsTr("Could not load QSOs; the log may have changed. Try again.")
                      : qsTr("%n QSO(s) with the current award filters · click a row to open", "", entityQsos.rows.length)
                color: Theme.textSecondary; wrapMode: Text.Wrap
            }
            ListView {
                id: entityRows
                Layout.fillWidth: true; Layout.fillHeight: true; clip: true
                model: entityQsos.rows
                ScrollBar.vertical: ScrollBar {}
                delegate: Rectangle {
                    required property var modelData
                    readonly property string probeCredit: creditText.visible ? creditText.text : ""
                    readonly property int probeCreditFormat: creditText.textFormat
                    width: ListView.view.width; height: Math.max(36, evidenceRow.implicitHeight + 8)
                    color: rowHover.hovered ? Theme.bgMedium : "transparent"
                    ColumnLayout {
                        id: evidenceRow; anchors.fill: parent; anchors.leftMargin: 8; anchors.rightMargin: 8; spacing: 2
                        RowLayout {
                            Layout.fillWidth: true; spacing: 10
                            Text { text: modelData.call; Layout.preferredWidth: 85; color: Theme.accentColor; font.bold: true }
                            Text { text: modelData.date + " " + modelData.time; Layout.fillWidth: true; color: Theme.textSecondary }
                            Text { text: modelData.band + " " + modelData.mode; Layout.preferredWidth: 90; color: Theme.textSecondary }
                            Text { text: modelData.services || qsTr("No received QSL"); Layout.preferredWidth: 140; elide: Text.ElideRight; color: Theme.textSecondary }
                        }
                        Text { id: creditText; Layout.fillWidth: true; visible: !!modelData.creditGranted; wrapMode: Text.Wrap; textFormat: Text.PlainText; color: Theme.textSecondary
                            text: qsTr("Recorded ADIF credits: %1").arg(modelData.creditGranted || "") }
                    }
                    HoverHandler { id: rowHover; cursorShape: Qt.PointingHandCursor }
                    TapHandler { onTapped: { const id = modelData.id; entityQsos.close(); Qt.callLater(() => root.openQso(id)) } }
                }
            }
        }
    }

    property string awardId: "dxcc"
    property string search: ""
    // "all", "unconfirmed", "missing"
    property string view: "all"
    property bool showMap: false
    property var selectedQsoIds: []
    property string claimNote: ""
    property string claimEvidence: ""
    property string externalResultJson: ""
    property string externalResultMessage: ""
    // Si ricalcola quando cambiano log, filtri o selezione.
    property int revision: 0
    // Solo a finestra aperta: chiusa, ricalcolava tutti i diplomi del log a ogni QSO.
    readonly property var summary: visible ? decolog.awardSummary : []
    readonly property var current: summary.find(a => a.id === awardId) || ({})
    readonly property bool hasMissing: decolog.awardHasMissing(awardId)
    readonly property string effectiveView: view === "missing" && !hasMissing ? "all" : view
    readonly property bool mapView: showMap && awardId === "grids"
    readonly property bool entityAward: ["dxcc", "dxcc_sat", "ft2", "waac"].indexOf(awardId) >= 0
    readonly property var items: {
        revision
        const rows = decolog.awardItems(awardId, search, effectiveView)
        if (!entityAward) return rows
        const byPrefix = awardSortSettings.dxccOrder === "prefix"
        return rows.slice().sort((a, b) => {
            const first = byPrefix ? (a.prefix || "") : (a.name || "")
            const second = byPrefix ? (b.prefix || "") : (b.name || "")
            if (!first && second) return 1
            if (first && !second) return -1
            return first.localeCompare(second) || (a.name || "").localeCompare(b.name || "")
                || String(a.key).localeCompare(String(b.key))
        })
    }
    readonly property var totals: { revision; return decolog.awardBandTotals(awardId) }
    readonly property var grids: { revision; return awardId === "grids" ? decolog.awardGrids() : [] }
    readonly property var bands: decolog.awardBands
    readonly property var claims: { revision; return decolog.awardClaims() }
    property int marathonProfile: 0
    onMarathonProfileChanged: marathonPreview=({})
    property int marathonYear: new Date().getUTCFullYear()
    property string marathonCategory: "mixed"
    property string marathonBand: ""
    property int marathonMaxPerEntity: 1
    property var marathonPreview: ({})
    property var marathonWorkingEntities: []
    property var marathonWorkingZones: []
    property string marathonExportMessage: ""
    property string marathonImportNotice: ""
    onMarathonYearChanged: { marathonPreview=({}); if (marathonYear===2026) marathonMaxPerEntity=1 }
    onMarathonCategoryChanged: marathonPreview=({})
    onMarathonBandChanged: marathonPreview=({})
    onMarathonMaxPerEntityChanged: marathonPreview=({})
    property string marathonAdifMessage: ""
    property int marathonAdifYear: 0
    property double marathonAdifProfile: 0
    property bool marathonAdifProbe: false
    property string vuccBand: "6m"
    property string vuccAccount: ""
    property string vuccSite: ""
    property string vuccScope: "terrestrial"
    property int vuccTarget: 100
    property var vuccResult: ({})
    property var vuccChoices: ({})
    property var vuccGrounded: ({})
    property var vuccOffsets: ({})
    property string vuccExportMessage: ""
    readonly property int vuccInitial: decolog.vuccInitialThreshold(vuccScope,vuccBand)
    onVuccBandChanged: { vuccResult=({}); vuccChoices=({}); vuccOffsets=({}) }
    onVuccAccountChanged: { vuccResult=({}); vuccChoices=({}); vuccOffsets=({}) }
    onVuccSiteChanged: { vuccResult=({}); vuccChoices=({}); vuccOffsets=({}) }
    onVuccTargetChanged: { vuccResult=({}); vuccChoices=({}); vuccOffsets=({}) }
    onVuccScopeChanged: { vuccResult=({}); vuccChoices=({}); vuccOffsets=({}) }
    property var plannerGoals: ["dxcc"]
    property bool plannerSelectionDirty: false
    property bool plannerLoading: false
    property string plannerScope: ""
    property string plannerToken: ""
    property string plannerSaveError: ""
    property int accountListRevision: 0
    property bool plannerExternalProbe: false
    property bool plannerExternalSawStale: false
    Settings { id: plannerSettings; category: "qslPlanner"; property string goalsJson: '["dxcc"]' }
    Connections {
        target: plannerSettings
        function onGoalsJsonChanged() { plannerSettings.setValue("goalsJson", plannerSettings.goalsJson) }
    }
    Settings { id: awardSortSettings; category: "awards"; property string dxccOrder: "name" }
    Connections {
        target: awardSortSettings
        function onDxccOrderChanged() { awardSortSettings.setValue("dxccOrder", awardSortSettings.dxccOrder) }
    }

    function probeImmediateTransferSort(value) { awardSortSettings.dxccOrder = value }
    function probeImmediateTransferPlanner(second) { plannerSettings.goalsJson = second ? '["waz"]' : '["dxcc"]' }

    function probeDxccSort() {
        openAt("dxcc")
        search = ""; view = "all"; awardSortSettings.dxccOrder = "name"
        dxccSortProbeTimer.start()
    }
    Timer {
        id: dxccSortProbeTimer; interval: 1200
        onTriggered: {
            const names = items.map(row => row.name + ":" + row.prefix + ":" + row.key)
            const keysA = items.map(row => row.key).sort().join(",")
            awardSortSettings.dxccOrder = "prefix"
            Qt.callLater(() => {
                const prefixes = items.map(row => row.prefix + ":" + row.key)
                const keysB = items.map(row => row.key).sort().join(",")
                const searchRows = decolog.awardItems("dxcc", "JA", "all")
                const missing = decolog.awardItems("dxcc", "EA8", "missing")
                const unconfirmed = decolog.awardItems("dxcc", "", "unconfirmed")
                console.log("PROBE dxcc sort names=" + names.join("|") + " prefixes=" + prefixes.join("|")
                            + " sameKeys=" + (keysA === keysB) + " prefixSearch=" + searchRows.some(r => r.prefix === "JA")
                            + " missingPrefix=" + missing.some(r => r.prefix === "EA8") + " unconfirmed=" + unconfirmed.length)
                const row = items.find(r => r.key === "291") || items[0]
                const delegate = row ? table.itemAtIndex(items.indexOf(row)) : null
                const cell = delegate ? delegate.bandCell("20m") : null
                console.log("PROBE dxcc cell available=" + !!cell + " call=" + (cell ? cell.call : ""))
                if (cell) cell.openQsos()
                dxccDetailProbeTimer.start()
            })
        }
    }
    Timer { id: dxccDetailProbeTimer; interval: 500; onTriggered: {
        console.log("PROBE dxcc detail loaded=" + (!entityQsos.loading && !entityQsos.failed) + " rows=" + entityQsos.rows.length
                    + " only20=" + entityQsos.rows.every(r => r.band === "20m"))
        entityQsos.close()
    } }

    Component.onCompleted: {
        try {
            const saved = JSON.parse(plannerSettings.goalsJson)
            if (Array.isArray(saved) && saved.every(v => typeof v === "string")) plannerGoals = saved
        } catch (error) { plannerGoals = ["dxcc"] }
        Qt.callLater(function() { root.loadPlannerScope(true) })
    }

    function loadPlannerScope(force) {
        const saved = decolog.qslGoalSelection()
        if (saved.error) { plannerSaveError=saved.error; plannerScope=""; plannerToken=""; return }
        if (!force && saved.scope === plannerScope) return
        plannerLoading=true
        plannerScope=saved.scope
        plannerToken=saved.token || ""
        plannerSaveError=""
        if (saved.found) plannerGoals=saved.goals
        else {
            try {
                const legacy=JSON.parse(plannerSettings.goalsJson)
                plannerGoals=Array.isArray(legacy) && legacy.every(v => typeof v === "string") ? legacy : ["dxcc"]
            } catch (error) { plannerGoals=["dxcc"] }
        }
        plannerLoading=false
        plannerSelectionDirty=true
        alternativesDialog.close(); paperConfirm.close()
        schedulePlannerRefresh()
    }
    function persistPlannerGoals() {
        if (!plannerScope) { plannerSaveError=qsTr("Open a log before saving goals"); return false }
        plannerSaveError=decolog.saveQslGoalSelection(plannerGoals,plannerToken)
        if (!plannerSaveError) {
            const saved=decolog.qslGoalSelection()
            if (saved.error || saved.scope !== plannerScope || !saved.found || JSON.stringify(saved.goals) !== JSON.stringify(plannerGoals))
                plannerSaveError=qsTr("The saved QSL goals changed. Reload them before saving.")
            else plannerToken=saved.token || ""
        }
        return !plannerSaveError
    }

    property string plannerPendingService: ""
    property bool plannerRecoveryProbe: false
    property bool plannerRecoverySawError: false
    property bool plannerUnverified: false
    property string plannerServiceStatus: ""
    function plannerCandidateRows() {
        if (decolog.qslPlan.stale || plannerSelectionDirty) return []
        const rows = decolog.qslPlan.candidates || []
        if (!plannerPendingService) return rows
        return rows.filter(c => (plannerUnverified ? (c.pending || []).indexOf(plannerPendingService) < 0 && (c.received || []).indexOf(plannerPendingService) < 0
                                                  : (c.pending || []).indexOf(plannerPendingService) >= 0) &&
                                (!plannerServiceStatus || (c[plannerServiceStatus] || []).indexOf(plannerPendingService) >= 0) &&
                                (c.benefits || []).some(b => (b.services || []).indexOf(plannerPendingService) >= 0))
    }
    function schedulePlannerRefresh() {
        if (qslPlanner.visible && plannerGoals.length > 0) plannerRefresh.restart()
    }
    Timer {
        id: plannerRefresh; interval: 500
        onTriggered: {
            if (!qslPlanner.visible || root.plannerGoals.length === 0) return
            root.plannerSelectionDirty = false
            decolog.buildQslPlan(root.plannerGoals)
        }
    }
    Connections {
        target: decolog
        function onQslPlanChanged() {
            if (root.plannerRecoveryProbe && decolog.qslPlan.error) root.plannerRecoverySawError=true
            if (root.plannerRecoveryProbe && root.plannerRecoverySawError && !decolog.qslPlanBusy && !decolog.qslPlan.stale && !decolog.qslPlan.error && (decolog.qslPlan.candidates || []).length) {
                console.warn("PROBE qsl recovery " + JSON.stringify(decolog.qslPlan)); root.plannerRecoveryProbe=false
            }
            if (root.plannerExternalProbe && decolog.qslPlan.error) console.warn("PROBE qslExternal error "+decolog.qslPlan.error)
            if (root.plannerExternalProbe && decolog.qslPlan.stale) { root.plannerExternalSawStale=true; console.warn("PROBE qslExternal stale"); console.warn("PROBE qslExternal guard "+JSON.stringify(decolog.qslPlanAlternativePage(1,"dxcc","291",0))) }
            if (root.plannerExternalProbe && root.plannerExternalSawStale && !decolog.qslPlanBusy && !decolog.qslPlan.stale && decolog.qslPlan.candidates) {
                console.warn("PROBE qslExternal refreshed "+JSON.stringify(decolog.qslPlan)); root.plannerExternalProbe=false
            }
            if (decolog.qslPlanBusy || decolog.qslPlan.stale) { alternativesDialog.close(); paperConfirm.close() }
            if (decolog.qslPlan.stale) root.schedulePlannerRefresh()
        }
    }

    function togglePlannerGoal(id, enabled) {
        if (plannerLoading) return
        let selected = plannerGoals.slice()
        const at = selected.indexOf(id)
        if (enabled && at < 0) selected.push(id)
        if (!enabled && at >= 0) selected.splice(at, 1)
        plannerGoals = selected
        alternativesDialog.close()
        paperConfirm.close()
        if (!persistPlannerGoals()) { plannerSelectionDirty = true; plannerRefresh.stop(); return }
        plannerSelectionDirty = true
        schedulePlannerRefresh()
    }

    function probeQslScopes(restore) {
        openAt("dxcc")
        decolog.awardProfile=1
        qslPlanner.open()
        loadPlannerScope(true)
        if (!restore) { plannerGoals=["dxcc","waz"]; persistPlannerGoals() }
        const first=plannerGoals.slice()
        decolog.awardProfile=2
        loadPlannerScope(false)
        const secondInitial=plannerGoals.slice()
        if (!restore) { plannerGoals=["vucc"]; persistPlannerGoals() }
        const second=plannerGoals.slice()
        decolog.awardProfile=1
        loadPlannerScope(false)
        console.warn("PROBE qslscopes " + JSON.stringify({first:first,secondInitial:secondInitial,second:second,back:plannerGoals,error:plannerSaveError}))
    }
    function probeQslAccounts(restore) {
        openAt("dxcc"); decolog.awardProfile=1; accountPicker.activated(accountPicker.accountOptions.indexOf("account-A")); qslPlanner.open(); loadPlannerScope(true)
        const firstInitial=plannerGoals.slice()
        if (!restore) { plannerGoals=["waz"]; persistPlannerGoals() }
        const first=plannerGoals.slice()
        accountPicker.activated(accountPicker.accountOptions.indexOf("account-B")); loadPlannerScope(false)
        const secondInitial=plannerGoals.slice()
        if (!restore) { plannerGoals=["vucc"]; persistPlannerGoals() }
        const second=plannerGoals.slice()
        accountInput.text="manual-X"; accountInput.editingFinished()
        const manual=decolog.awardAccount
        accountPicker.activated(accountPicker.accountOptions.indexOf("account-A")); loadPlannerScope(false)
        console.warn("PROBE qslaccounts " + JSON.stringify({firstInitial:firstInitial,first:first,secondInitial:secondInitial,second:second,back:plannerGoals,error:plannerSaveError,label:plannerAccountLabel.text,options:accountPicker.accountOptions,field:accountInput.text,manual:manual}))
    }
    function probeQslGoalConflict() {
        openAt("dxcc"); decolog.awardProfile=1; qslPlanner.open(); loadPlannerScope(true)
        const remote=decolog.qslGoalSelection()
        const otherError=decolog.saveQslGoalSelection(["waz"],remote.token)
        plannerGoals=["vucc"]; const staleSaved=persistPlannerGoals(); const conflict=plannerSaveError
        const retained=decolog.qslGoalSelection().goals
        reloadGoalsButton.clicked(); const reloaded=plannerGoals.slice()
        plannerGoals=["vucc"]; const retry=persistPlannerGoals(); const finalGoals=decolog.qslGoalSelection().goals
        console.warn("PROBE qslgoal conflict " + JSON.stringify({otherError:otherError,staleSaved:staleSaved,conflict:conflict,retained:retained,reloaded:reloaded,retry:retry,finalGoals:finalGoals,error:plannerSaveError}))
    }
    function probeExternalQslGoalConflict() {
        openAt("dxcc"); decolog.awardProfile=1; qslPlanner.open(); loadPlannerScope(true)
        plannerRefresh.stop(); console.warn("PROBE qslgoal external ready"); qslGoalExternalWait.start()
    }
    Timer { id:qslGoalExternalWait; interval:50; repeat:true; property int tries:0
        onTriggered: {
            const current=decolog.qslGoalSelection()
            if (!current.error && current.token===root.plannerToken && ++tries<120) return
            stop(); root.plannerGoals=["vucc"]; const staleSaved=root.persistPlannerGoals(); const conflict=root.plannerSaveError
            const retained=decolog.qslGoalSelection().goals; reloadGoalsButton.clicked(); const reloaded=root.plannerGoals.slice()
            root.plannerGoals=["vucc"]; const retry=root.persistPlannerGoals()
            console.warn("PROBE qslgoal external result " + JSON.stringify({staleSaved:staleSaved,conflict:conflict,retained:retained,reloaded:reloaded,retry:retry,finalGoals:decolog.qslGoalSelection().goals}))
        }
    }
    function probeQslPlan() { openAt("dxcc"); plannerProbeStart.start() }
    function probeQslPlanNarrow() { openAt("dxcc"); plannerNarrowStart.start() }
    Timer { id:plannerNarrowStart; interval:1000; onTriggered: {
        openPlannerButton.clicked(); qslPlanner.width=420; root.plannerGoals=["dxcc"]; root.plannerSelectionDirty=false; buildPlannerButton.clicked(); plannerNarrowCheck.start()
    } }
    Timer { id:plannerNarrowCheck; interval:150; repeat:true; property int tries:0; onTriggered: {
        if ((decolog.qslPlanBusy || !unverifiedRoutes.count) && ++tries<30) return
        stop(); const route=unverifiedRoutes.itemAt(0)
        console.warn("PROBE qsl narrow " + (route ? JSON.stringify(route.probeGeometry()) : "missing"))
    } }
    function probeQslCostRepair() { openAt("dxcc"); plannerCostRepairStart.start() }
    Timer { id:plannerCostRepairStart; interval:1000; onTriggered: {
        openPlannerButton.clicked(); root.plannerGoals=["dxcc"]; root.plannerSelectionDirty=false; buildPlannerButton.clicked(); plannerCostRepairCheck.start()
    } }
    Timer { id:plannerCostRepairCheck; interval:200; repeat:true; property int tries:0; onTriggered: {
        const plan=decolog.qslPlan
        if ((!decolog.qslPlanCurrent() || !(plan.paperRoutes || []).length || !paperRoutes.itemAtIndex(0)) && ++tries<40) return
        stop(); const row=paperRoutes.itemAtIndex(0)
        console.warn("PROBE cost repair row " + (row ? row.probeText : "missing"))
        if (!row) return
        costEditor.edit(plan.paperRoutes[0]); clearCostButton.clicked()
        console.warn("PROBE cost repair cleared " + !costEditor.visible + " " + costError.text)
    } }
    function probeDxccFacet() { openAt("dxcc"); dxccFacetProbe.start() }
    function probeSatelliteDxccFacet() { openAt("dxcc_sat"); dxccFacetProbe.start() }
    function probeWasFacet() { openAt("was"); dxccFacetProbe.start() }
    function probeDxccEvidence() { openAt("dxcc"); dxccEvidenceStart.start() }
    function probeEntityEvidence(id, key) { openAt(id); dxccEvidenceStart.entityKey=key; dxccEvidenceStart.start() }
    Timer { id: dxccEvidenceStart; property string entityKey: "291"; interval: 1000; onTriggered: { showEntityQsos(entityKey,entityKey); dxccEvidenceProbe.start() } }
    Timer { id: dxccEvidenceProbe; interval: 100; repeat: true; property int tries: 0
        onTriggered: { if ((entityQsos.loading || (!entityQsos.failed && !entityRows.itemAtIndex(0))) && ++tries<25) return; stop();
            const texts=[], formats=[]; for (let i=0; i<entityRows.count; ++i) { const item=entityRows.itemAtIndex(i); if (item && item.probeCredit) { texts.push(item.probeCredit); formats.push(item.probeCreditFormat) } }
            console.warn("PROBE dxcc evidence " + JSON.stringify({failed:entityQsos.failed, rows:entityQsos.rows, creditTexts:texts, creditFormats:formats})) } }
    Timer { id: dxccFacetProbe; interval: 1000
        onTriggered: console.warn("PROBE dxcc facet " + JSON.stringify({summary:root.current, items:root.items, totals:root.totals, error:decolog.awardCalculationError || "", errorVisible:awardCalculationErrorLabel.visible, errorText:awardCalculationErrorLabel.text})) }
    property bool probePlanLocalChange: false
    function probeVerifiedCard(onlyCard,localChange) { probePlanLocalChange=!!localChange; openAt("dxcc"); decolog.awardConfirmCard=!!onlyCard; if (onlyCard) { decolog.awardConfirmLotw=false; decolog.awardConfirmEqsl=false } verifiedCardStart.start() }
    Timer { id: verifiedCardStart; interval: 1000
        onTriggered: { openPlannerButton.clicked(); root.plannerGoals=["dxcc"]; root.plannerSelectionDirty=false; decolog.buildQslPlan(root.plannerGoals); verifiedCardReady.start() } }
    Timer { id: verifiedCardReady; interval: 100; repeat: true; property int tries: 0
        onTriggered: { if ((decolog.qslPlanBusy || !decolog.qslPlan.candidates || !decolog.qslPlan.candidates.length) && ++tries<30) return
            stop(); const row=qslPlanCandidates.itemAtIndex(0); console.warn("PROBE verified card " + JSON.stringify({plan:decolog.qslPlan, route:row ? row.probeRoute : "missing", ignored:row ? row.probeIgnored : "missing", ignoredVisible:row ? row.probeIgnoredVisible : false, ignoredSent:row ? row.probeIgnoredSent : "missing", ignoredSentVisible:row ? row.probeIgnoredSentVisible : false, queueEnabled:row ? row.probeQueueEnabled : false, priority:row ? row.probePriority : "missing"}))
            if (root.probePlanLocalChange) { const before=decolog.qslPlanCurrent(); const error=decolog.saveActivityReportSettings(2026,"20m"); console.warn("PROBE qsl local before="+before+" after="+decolog.qslPlanCurrent()+" error="+error); planLocalChangedProbe.start() } } }
    Timer { id:planLocalChangedProbe; interval:3000; onTriggered:console.warn("PROBE qsl local stale="+!!decolog.qslPlan.stale) }
    function probeQslPlanError() { openAt("dxcc"); plannerErrorStart.start() }
    function probeQslRecovery() { plannerRecoveryProbe=true; probeQslPlanError() }
    Timer { id: plannerErrorStart; interval: 1000
        onTriggered: { openPlannerButton.clicked(); plannerRefresh.stop(); root.plannerGoals=["dxcc"]; root.plannerSelectionDirty=false; decolog.buildQslPlan(root.plannerGoals); plannerErrorReady.start() } }
    Timer { id: plannerErrorReady; interval: 100; repeat: true; property int tries: 0
        onTriggered: { if ((decolog.qslPlanBusy || !decolog.qslPlan.error) && ++tries<20) return
            stop(); console.warn("PROBE qsl plan error status " + qslPlanStatus.text + " visible=" + qslPlanStatus.visible + " candidates=" + (decolog.qslPlan.candidates || []).length) } }
    function probeQslStaleCost() { openAt("dxcc"); staleCostStart.start() }
    property bool costFileProbe: false
    property bool costLocalWriteProbe: false
    function probeQslCostLocalWrite() { costLocalWriteProbe=true; openAt("dxcc"); staleCostStart.start() }
    function probeQslCostFile() { costFileProbe=true; openAt("dxcc"); staleCostStart.start() }
    Timer { id: staleCostStart; interval: 1000; onTriggered: { openPlannerButton.clicked(); plannerRefresh.stop(); root.plannerGoals=["dxcc"]; root.plannerSelectionDirty=false; decolog.buildQslPlan(root.plannerGoals); staleCostReady.start() } }
    Timer { id: staleCostReady; interval: 100; repeat: true; property int tries: 0
        onTriggered: { if ((!decolog.qslPlanCurrent() || !(decolog.qslPlan.paperRoutes || []).length) && ++tries<60) return
            stop(); if (!decolog.qslPlanCurrent() || !(decolog.qslPlan.paperRoutes || []).length) { console.warn("PROBE stale cost no plan"); return }
            costEditor.edit(decolog.qslPlan.paperRoutes[0]); amountField.text="12.50"; currencyField.text="EUR"
            console.warn("PROBE stale cost opened " + !!costEditor.reviewToken)
            if (root.costFileProbe) { console.warn("PROBE cost file ready"); costFileWait.start(); return }
            if (root.costLocalWriteProbe) {
                const writeError=decolog.saveActivityReportSettings(2026,"20m")
                const stillCurrent=decolog.qslPlanCurrent()
                saveCostButton.clicked()
                console.warn("PROBE cost local write=" + (writeError === "") + " current=" + stillCurrent + " open=" + costEditor.visible + " error=" + costError.text)
                return
            }
            decolog.buildQslPlan(root.plannerGoals); staleCostRebuilt.start() } }
    Timer { id: costFileWait; interval: 50; repeat: true
        onTriggered: { if (decolog.qslPlanCurrent()) return; stop(); plannerRefresh.stop()
            saveCostButton.clicked(); console.warn("PROBE cost file save " + costEditor.visible + " " + costError.text)
            clearCostButton.clicked(); console.warn("PROBE cost file clear " + costEditor.visible + " " + costError.text) } }
    Timer { id: staleCostRebuilt; interval: 100; repeat: true; property int tries: 0
        onTriggered: { if (!decolog.qslPlanCurrent() && ++tries<60) return; stop()
            saveCostButton.clicked(); console.warn("PROBE stale cost save " + costEditor.visible + " " + costError.text)
            clearCostButton.clicked(); console.warn("PROBE stale cost clear " + costEditor.visible + " " + costError.text) } }
    function probeQslExternal() { openAt("dxcc"); plannerExternalStart.start() }
    Timer { id:plannerExternalStart; interval:1000
        onTriggered: { openPlannerButton.clicked(); plannerRefresh.stop(); root.plannerGoals=["dxcc"]; root.plannerSelectionDirty=false; buildPlannerButton.clicked(); plannerExternalReady.start() } }
    Timer { id:plannerExternalReady; interval:100; repeat:true; property int tries:0
        onTriggered: { if ((decolog.qslPlanBusy || !decolog.qslPlan.candidates) && ++tries<60) return
            stop(); root.plannerExternalProbe=true; plannerExternalGuard.start(); console.warn("PROBE qslExternal ready "+JSON.stringify(decolog.qslPlan)) } }
    Timer { id:plannerExternalGuard; interval:50; repeat:true
        onTriggered: { if (!root.plannerExternalProbe) { stop(); return }
            if (!decolog.qslPlanCurrent()) { stop(); console.warn("PROBE qslExternal guard "+JSON.stringify(decolog.qslPlanAlternativePage(1,"dxcc","291",0))) } } }
    function pendingDetailText(p) { return p.service + ": " + (p.dateStatus === "valid" ? qsTr("recorded sent %1 · %2 days ago (UTC)").arg(p.date).arg(p.days) : p.dateStatus === "future" ? qsTr("recorded sent date %1 is in the future; verify").arg(p.date) : p.dateStatus === "missing" ? qsTr("sent date not recorded") : qsTr("invalid sent date: %1").arg(p.rawDate)) }
    function probeQslPlanRestore() { openAt("dxcc"); plannerProbeRestore.start() }
    function probeAlternativePages() { openAt("dxcc"); plannerPagesStart.start() }
    Timer {
        id: plannerPagesStart; interval: 1000
        onTriggered: { openPlannerButton.clicked(); plannerRefresh.stop(); root.plannerGoals=["dxcc"]; root.plannerSelectionDirty=false; buildPlannerButton.clicked(); plannerPagesReady.start() }
    }
    Timer {
        id: plannerPagesReady; interval: 200; repeat: true; property int tries: 0
        onTriggered: {
            if ((decolog.qslPlanBusy || !decolog.qslPlan.candidates || !decolog.qslPlan.candidates.length) && ++tries<30) return
            stop(); alternativesDialog.showCandidate(decolog.qslPlan.candidates[0])
            console.warn("PROBE qslpages first " + JSON.stringify(alternativesDialog.page))
            nextAlternatives.clicked(); console.warn("PROBE qslpages next " + JSON.stringify(alternativesDialog.page))
            nextAlternatives.clicked(); console.warn("PROBE qslpages last " + JSON.stringify(alternativesDialog.page))
            decolog.awardBand="40m"
            console.warn("PROBE qslpages invalidated " + !alternativesDialog.visible + " " + JSON.stringify(decolog.qslPlanAlternativePage(1,"dxcc","291",0)))
        }
    }
    Timer {
        id: plannerProbeRestore; interval: 1000
        onTriggered: { console.warn("PROBE qslplan restored " + JSON.stringify(root.plannerGoals)); openPlannerButton.clicked(); plannerProbeRestoreResult.start() }
    }
    Timer {
        id: plannerProbeRestoreResult; interval: 250; repeat: true; property int tries: 0
        onTriggered: {
            if ((!decolog.qslPlan.candidates || decolog.qslPlanBusy || decolog.qslPlan.stale) && ++tries < 20) return
            stop(); console.warn("PROBE qslplan restored result " + JSON.stringify(decolog.qslPlan))
        }
    }
    Timer {
        id: plannerProbeStart; interval: 1000
        onTriggered: { openPlannerButton.clicked(); root.plannerGoals = ["dxcc", "waz"]; root.plannerSelectionDirty = false; buildPlannerButton.clicked(); plannerProbeCheck.start() }
    }
    Timer {
        id: plannerProbeCheck; interval: 100; repeat: true; property int tries: 0
        onTriggered: {
            if (decolog.qslPlanBusy && ++tries < 80) return
            stop()
            const plan = decolog.qslPlan
            console.warn("PROBE qslplan " + JSON.stringify(plan))
            for (const c of plan.candidates) { if ((c.pendingDetails || []).length) { console.warn("PROBE qslplan pending " + root.pendingDetailText(c.pendingDetails[0])); break } }
            console.warn("PROBE qslplan status " + qslPlanStatus.text)
            const first = qslPlanCandidates.itemAtIndex(0)
            console.warn("PROBE qslplan row " + (first ? first.probeText : "missing"))
            console.warn("PROBE qslplan route " + (first ? first.probeRoute : "missing"))
            console.warn("PROBE qslplan states " + (first ? first.probeStates : "missing"))
            const electronic = electronicRoutes.itemAt(0)
            console.warn("PROBE qslplan unverified notice " + unverifiedNotice.text)
            console.warn("PROBE qslplan electronic " + (electronic ? electronic.probeText : "missing"))
            if (electronic) {
                electronic.probeFilter()
                console.warn("PROBE qslplan filtered count=" + qslPlanCandidates.count + " id=" + (qslPlanCandidates.count ? qslPlanCandidates.model[0].id : 0))
                root.plannerPendingService = ""
                console.warn("PROBE qslplan all count=" + qslPlanCandidates.count)
            }
            for (let i=0;i<unverifiedRoutes.count;++i) {
                const route=unverifiedRoutes.itemAt(i)
                if (route) console.warn("PROBE qslplan unverified route " + route.probeText)
                if (route && route.service === "lotw") {
                    route.probeFilter()
                    console.warn("PROBE qslplan unverified count=" + qslPlanCandidates.count + " first=" + (qslPlanCandidates.count ? qslPlanCandidates.model[0].id : 0))
                    route.probeStatus("queued"); console.warn("PROBE qslplan queued count=" + qslPlanCandidates.count)
                    route.probeStatus("requested"); console.warn("PROBE qslplan requested count=" + qslPlanCandidates.count)
                    root.plannerPendingService=""
                }
            }
            const grouped = paperRoutes.itemAtIndex(0)
            console.warn("PROBE qslplan group " + (grouped ? grouped.probeText : "missing"))
            costEditor.edit(plan.paperRoutes[0]); amountField.text = "12.50"; currencyField.text = "EUR"; saveCostButton.clicked()
            plannerProbeCost.start()
        }
    }
    Timer {
        id: plannerProbeCost; interval: 200; repeat: true; property int tries: 0
        onTriggered: {
            const p=decolog.qslPlan
            if ((decolog.qslPlanBusy || p.stale || !p.paperRoutes || !p.paperRoutes.length || !p.paperRoutes[0].cost) && ++tries < 20) return
            stop(); console.warn("PROBE qslplan saved cost " + JSON.stringify(p.paperRoutes || []))
            const row=paperRoutes.itemAtIndex(0); console.warn("PROBE qslplan cost row " + (row ? row.probeText : "missing"))
            const first=qslPlanCandidates.itemAtIndex(0)
            if (!first) { console.warn("PROBE qslplan queue candidate missing"); return }
            first.probeOpenQueue(); cancelPaperQueue.clicked()
            console.warn("PROBE qslplan queue cancelled " + (!paperConfirm.visible && !decolog.cards.operationBusy))
            first.probeOpenQueue(); confirmPaperQueue.clicked(); plannerProbeQueue.start()
        }
    }
    Timer {
        id: plannerProbeQueue; interval: 200; repeat: true; property int tries: 0
        onTriggered: {
            if (decolog.cards.operationBusy && ++tries < 20) return
            stop(); console.warn("PROBE qslplan enqueue " + decolog.cards.status)
            paperQueueButton.clicked(); decolog.cards.markReceived(2, true); plannerProbeConfirm.start()
        }
    }
    Timer {
        id: plannerProbeConfirm; interval: 200; repeat: true; property int tries: 0
        onTriggered: {
            const p = decolog.qslPlan
            if ((decolog.qslPlanBusy || p.stale || p.uniqueBenefits !== 1) && ++tries < 25) return
            stop(); console.warn("PROBE qslplan confirmation " + JSON.stringify(p))
            decolog.awardBand = "40m"
            console.warn("PROBE qslplan stale " + decolog.qslPlan.stale)
            plannerProbeBand.start()
        }
    }
    Timer {
        id: plannerProbeBand; interval: 200; repeat: true; property int tries: 0
        onTriggered: {
            const p = decolog.qslPlan
            if ((decolog.qslPlanBusy || p.stale || p.uniqueBenefits !== 0) && ++tries < 20) return
            stop(); console.warn("PROBE qslplan band result " + JSON.stringify(p))
        }
    }

    DialogFrame {
        id: qslPlanner
        objectName: "qslPlannerWindow"
        transientParent: root
        title: qsTr("Potential QSL plan")
        info: qsTr("Review before requesting; no messages are sent")
        dialogKey: "qslPlanner"
        onVisibleChanged: { if (visible) root.loadPlannerScope(true); else root.plannerPendingService = "" }
        width: 960; height: 650
        body: ColumnLayout {
            spacing: 8
            Text {
                Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.textSecondary
                text: qsTr("Potential benefits use current award filters and rules. Candidates are shown by QSO ID; priority greedily covers new benefits, with ties favouring sent/unconfirmed accepted services, then QSO ID. Costs and success probabilities are not ranked. Review before action.")
            }
            Text {
                id: plannerAccountLabel
                Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.textSecondary
                text: qsTr("Station: %1 · award account (exact local match): %2")
                    .arg(decolog.awardProfile > 0 ? (decolog.stationProfiles.byId(decolog.awardProfile).name || qsTr("unknown")) : qsTr("all stations"))
                    .arg(decolog.awardAccount || qsTr("all accounts"))
            }
            RowLayout {
                Layout.fillWidth: true
                ScrollView {
                    Layout.fillWidth: true; Layout.preferredHeight: 95; clip: true
                    Flow {
                        width: qslPlanner.width - 50; spacing: 6
                        Repeater {
                            model: root.summary
                            CheckBox {
                                required property var modelData
                                text: modelData.title; checked: root.plannerGoals.indexOf(modelData.id) >= 0
                                onToggled: root.togglePlannerGoal(modelData.id, checked)
                            }
                        }
                    }
                }
                GlassButton {
                    id: buildPlannerButton
                    objectName: "buildQslPlanButton"
                    text: decolog.qslPlanBusy ? qsTr("Calculating…") : qsTr("Build plan")
                    enabled: !decolog.qslPlanBusy && root.plannerGoals.length > 0
                    onClicked: { if (!root.persistPlannerGoals()) return; root.plannerSelectionDirty = false; decolog.buildQslPlan(root.plannerGoals) }
                }
                GlassButton {
                    text: qsTr("Clear")
                    enabled: root.plannerGoals.length > 0
                    onClicked: { root.plannerGoals = []; alternativesDialog.close(); plannerSettings.goalsJson = "[]"; root.plannerSelectionDirty = true; plannerRefresh.stop() }
                }
            }
            Text { Layout.fillWidth: true; visible: !!root.plannerSaveError; color: Theme.textSecondary; wrapMode: Text.Wrap; text: root.plannerSaveError }
            GlassButton { id: reloadGoalsButton; visible: !!root.plannerSaveError; text: qsTr("Reload saved goals"); onClicked: root.loadPlannerScope(true) }
            Text {
                id: qslPlanStatus
                objectName: "qslPlanStatus"
                Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.textSecondary
                text: root.plannerGoals.length === 0 ? qsTr("Select at least one award.")
                      : decolog.qslPlanBusy ? qsTr("Calculating from a log snapshot…")
                      : (decolog.qslPlan.stale || root.plannerSelectionDirty) ? qsTr("The log or award settings changed. Updating the plan…")
                      : decolog.qslPlan.error ? decolog.qslPlan.error
                      : decolog.qslPlan.candidates ? qsTr("%1 potential benefits · %2 candidate QSO")
                          .arg(decolog.qslPlan.uniqueBenefits).arg(decolog.qslPlan.candidates.length)
                      : qsTr("Select awards and build a plan.")
            }
            Text {
                Layout.fillWidth: true; color: Theme.textSecondary; wrapMode: Text.Wrap
                visible: !decolog.qslPlan.stale && !root.plannerSelectionDirty && !!decolog.qslPlan.paperRoutes
                text: qsTr("Paper routes by recorded QSL via text and channel; group benefits can overlap · %1 candidate(s) missing one or both")
                    .arg((decolog.qslPlan.ungroupedPaperQsoIds || []).length)
            }
            Text {
                Layout.fillWidth: true; color: Theme.textSecondary; wrapMode: Text.Wrap
                visible: !decolog.qslPlan.stale && !root.plannerSelectionDirty && (decolog.qslPlan.pendingElectronic || []).length > 0
                text: qsTr("Recorded electronic requests awaiting confirmation; potential benefits may overlap between services.")
            }
            Repeater {
                id: electronicRoutes
                model: (decolog.qslPlan.stale || root.plannerSelectionDirty) ? [] : (decolog.qslPlan.pendingElectronic || [])
                RowLayout {
                    required property var modelData
                    readonly property string probeText: electronicLabel.text
                    function probeFilter() { electronicFilter.clicked() }
                    Layout.fillWidth: true
                    Text {
                        id: electronicLabel
                        Layout.fillWidth: true; color: Theme.textPrimary; wrapMode: Text.Wrap
                        text: qsTr("%1: %2 QSO · %3 potential benefits").arg(modelData.service.toUpperCase()).arg(modelData.qsoCount).arg(modelData.uniqueBenefits)
                    }
                    GlassButton {
                        id: electronicFilter
                        text: qsTr("Show QSO")
                        Accessible.name: qsTr("Show QSO awaiting %1").arg(modelData.service.toUpperCase())
                        onClicked: { root.plannerServiceStatus=""; root.plannerUnverified=false; root.plannerPendingService = modelData.service }
                    }
                }
            }
            Text {
                id:unverifiedNotice
                Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.textSecondary
                visible: !decolog.qslPlan.stale && !root.plannerSelectionDirty && (decolog.qslPlan.unverifiedElectronic || []).length > 0
                text:qsTr("Potential benefits without a recorded sent or received confirmation; some may be queued. Station use of these services is unknown: verify independently. Benefits can overlap across services.")
            }
            Repeater {
                id:unverifiedRoutes
                model:(decolog.qslPlan.stale || root.plannerSelectionDirty) ? [] : (decolog.qslPlan.unverifiedElectronic || [])
                delegate:ColumnLayout {
                    required property var modelData
                    readonly property string service:modelData.service
                    readonly property string probeText:unverifiedLabel.text
                    function probeFilter() { unverifiedFilter.clicked() }
                    function probeStatus(status) { if (status==="queued") queuedFilter.clicked(); else requestedFilter.clicked() }
                    function probeGeometry() {
                        const buttons=[unverifiedFilter,queuedFilter,requestedFilter].filter(b => b.visible)
                        return {windowWidth:qslPlanner.width, width:width, fits:buttons.every(b => b.mapToItem(this,0,0).x >= 0 && b.mapToItem(this,0,0).x + b.width <= width + 1),
                                label:unverifiedLabel.text, buttonTexts:buttons.map(b => b.text), buttons:buttons.length}
                    }
                    Layout.fillWidth:true
                    Text { id:unverifiedLabel; Layout.fillWidth:true; color:Theme.textPrimary; wrapMode:Text.Wrap
                        text:qsTr("%1: %2 QSO · %3 potential benefits").arg(modelData.service.toUpperCase()).arg(modelData.qsoCount).arg(modelData.uniqueBenefits)
                             + ((modelData.queuedCount || modelData.requestedCount) ? qsTr(" · queued %1 · requested by you %2").arg(modelData.queuedCount || 0).arg(modelData.requestedCount || 0) : "") }
                    RowLayout {
                    Layout.fillWidth:true
                    GlassButton { id:unverifiedFilter; text:qsTr("Show QSO"); Accessible.name:qsTr("Show unverified QSO for %1").arg(modelData.service.toUpperCase())
                        onClicked:{ root.plannerServiceStatus=""; root.plannerUnverified=true; root.plannerPendingService=modelData.service } }
                    GlassButton { id:queuedFilter; text:qsTr("Queued"); visible:(modelData.queuedCount || 0)>0
                        Accessible.name:qsTr("Show queued QSO for %1").arg(modelData.service.toUpperCase())
                        onClicked:{ root.plannerServiceStatus="queued"; root.plannerUnverified=true; root.plannerPendingService=modelData.service } }
                    GlassButton { id:requestedFilter; text:qsTr("Requested"); visible:(modelData.requestedCount || 0)>0
                        Accessible.name:qsTr("Show requested QSO for %1").arg(modelData.service.toUpperCase())
                        onClicked:{ root.plannerServiceStatus="requested"; root.plannerUnverified=true; root.plannerPendingService=modelData.service } }
                    }
                }
            }
            RowLayout {
                Layout.fillWidth: true
                visible: root.plannerPendingService.length > 0
                Text { Layout.fillWidth: true; color: Theme.textSecondary; text: root.plannerServiceStatus==="queued" ? qsTr("Showing queued QSO for %1").arg(root.plannerPendingService.toUpperCase()) : root.plannerServiceStatus==="requested" ? qsTr("Showing requested QSO for %1").arg(root.plannerPendingService.toUpperCase()) : root.plannerUnverified ? qsTr("Showing unverified QSO for %1").arg(root.plannerPendingService.toUpperCase()) : qsTr("Showing QSO awaiting %1").arg(root.plannerPendingService.toUpperCase()) }
                GlassButton { text: qsTr("Show all candidates"); onClicked: root.plannerPendingService = "" }
            }
            ListView {
                id: paperRoutes; Layout.fillWidth: true; Layout.preferredHeight: Math.min(90, contentHeight)
                clip: true; spacing: 3
                model: (decolog.qslPlan.stale || root.plannerSelectionDirty) ? [] : (decolog.qslPlan.paperRoutes || [])
                delegate: RowLayout {
                    required property var modelData
                    readonly property string probeText: routeLabel.text
                    width: ListView.view.width
                    Text {
                        id: routeLabel; Layout.fillWidth: true; color: modelData.costError ? Theme.warningColor : Theme.textPrimary; wrapMode: Text.Wrap
                        text: modelData.manager + " · " + (modelData.channel === "B" ? qsTr("bureau") : qsTr("direct"))
                            + " · " + qsTr("QSO: %1 · potential benefits: %2").arg(modelData.qsoIds.join(", ")).arg(modelData.uniqueBenefits)
                            + " · " + (modelData.costError ? qsTr("Cost error: %1 — edit or clear it").arg(modelData.costError) : !modelData.cost ? qsTr("cost unknown")
                                : qsTr("%1 %2 · %3").arg(modelData.cost.amount).arg(modelData.cost.currency)
                                    .arg(modelData.cost.basis === "estimate" ? qsTr("operator estimate") : qsTr("operator-supplied source: %1 (%2)").arg(modelData.cost.source).arg(modelData.cost.observedDate)))
                    }
                    GlassButton { text: qsTr("Edit cost"); onClicked: costEditor.edit(modelData) }
                }
            }
            ListView {
                id: qslPlanCandidates
                objectName: "qslPlanCandidates"
                Layout.fillWidth: true; Layout.fillHeight: true; clip: true; spacing: 4
                model: root.plannerCandidateRows()
                delegate: Rectangle {
                    required property var modelData
                    readonly property string probeText: candidateHeading.text + " " + candidatePriority.text + " " + candidateBenefits.text
                    readonly property string probeRoute: candidateRoute.text
                    readonly property string probeStates: candidateStates.text
                    readonly property string probeIgnored: candidateIgnored.text
                    readonly property bool probeIgnoredVisible: candidateIgnored.visible
                    readonly property string probeIgnoredSent: candidateIgnoredSent.text
                    readonly property bool probeIgnoredSentVisible: candidateIgnoredSent.visible
                    readonly property bool probeQueueEnabled: reviewQueueButton.enabled
                    readonly property string probePriority: candidatePriority.text
                    function probeOpenQueue() { reviewQueueButton.clicked() }
                    width: ListView.view.width; height: row.implicitHeight + 14; radius: 4
                    color: Theme.glassOverlay; border.color: Theme.borderSoft
                    ColumnLayout {
                        id: row; anchors.fill: parent; anchors.margins: 7
                        Text { id: candidateHeading; Layout.fillWidth: true; color: Theme.textPrimary; font.bold: true
                            text: modelData.call + "  #" + modelData.id + "  ·  " + (modelData.manager || qsTr("manager unknown")) }
                        Text { id: candidatePriority; Layout.fillWidth: true; color: Theme.textSecondary; wrapMode: Text.Wrap
                            text: modelData.priorityRank > 0
                                  ? qsTr("Priority %1 · adds %2 · %3 already sent/unconfirmed").arg(modelData.priorityRank)
                                      .arg(modelData.marginalBenefits.join(", ")).arg(modelData.pendingMarginalCount)
                                  : (modelData.usableBenefitCount || 0) === 0
                                    ? qsTr("Review required: no accepted confirmation route is available")
                                    : qsTr("Alternative: its benefits are covered by higher-priority candidates") }
                        Text { id: candidateBenefits; Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.textSecondary
                            text: modelData.benefits.map(b => b.award.toUpperCase() + " " + b.key + " [" + b.services.join(", ") + "] · "
                                + qsTr("alternatives: %1").arg(b.alternatives.join(", ") || qsTr("none"))
                                + (b.alternativeCount > b.alternatives.length ? qsTr(" (first %1 of %2)").arg(b.alternatives.length).arg(b.alternativeCount) : "")
                                + (b.pendingAlternatives.length ? " · " + qsTr("sent/unconfirmed alternatives: %1").arg(b.pendingAlternatives.join(", ")) : "")
                                + (b.pendingAlternativeCount > b.pendingAlternatives.length ? qsTr(" (first %1 of %2)").arg(b.pendingAlternatives.length).arg(b.pendingAlternativeCount) : "")).join("\n") }
                        Text { id: candidateRoute; Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.textSecondary
                            text: qsTr("Sent/unconfirmed services: %1 · route source: %2 · observed: %3 · %4")
                                .arg(modelData.pending.join(", ") || qsTr("none recorded"))
                                .arg(modelData.managerSource || qsTr("unknown"))
                                .arg(modelData.managerObservedAt || qsTr("unknown"))
                                .arg(!modelData.managerObservedAt ? qsTr("route age unknown")
                                    : Date.now() - Date.parse(modelData.managerObservedAt) > 180 * 86400000
                                      ? qsTr("route evidence older than 180 days; verify") : qsTr("verify route")) }
                        Text { id: candidateStates; Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.textSecondary
                            visible:(modelData.queued || []).length>0 || (modelData.requested || []).length>0 || (modelData.requestedByStation || []).length>0
                            text:qsTr("Queued to send: %1 · Requested by you: %2 · Requested by the contacted station: %3")
                                .arg((modelData.queued || []).join(", ") || qsTr("none"))
                                .arg((modelData.requested || []).join(", ") || qsTr("none"))
                                .arg((modelData.requestedByStation || []).join(", ") || qsTr("none")) }
                        Text { Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.textSecondary; visible:(modelData.pendingDetails || []).length>0
                            text:(modelData.pendingDetails || []).map(p => root.pendingDetailText(p)).join("\n") }
                        Text { id:candidateIgnored; Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.warningColor; visible:(modelData.ignoredReceived || []).length>0
                            text:qsTr("Confirmation marked ignored or invalid: %1. Review its QSL status before using this route.").arg((modelData.ignoredReceived || []).join(", ")) }
                        Text { id:candidateIgnoredSent; Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.warningColor; visible:(modelData.ignoredSent || []).length>0
                            text:qsTr("Sending marked ignored or invalid: %1. Review its QSL status before queueing.").arg((modelData.ignoredSent || []).join(", ")) }
                        RowLayout {
                            GlassButton { text: qsTr("Open QSO"); onClicked: root.openQso(modelData.id) }
                            GlassButton { text: qsTr("View all alternatives"); onClicked: alternativesDialog.showCandidate(modelData) }
                            GlassButton {
                                id: reviewQueueButton
                                text: qsTr("Review paper queue")
                                enabled: !decolog.cards.operationBusy && (modelData.ignoredReceived || []).indexOf("card") < 0 && (modelData.ignoredSent || []).indexOf("card") < 0
                                         && (modelData.pending || []).indexOf("card") < 0 && (modelData.queued || []).indexOf("card") < 0 && (modelData.received || []).indexOf("card") < 0
                                         && ((modelData.requested || []).indexOf("card") < 0 || (modelData.requestedByStation || []).indexOf("card") >= 0)
                                         && modelData.benefits.some(b => b.services.indexOf("card") >= 0)
                                onClicked: paperConfirm.review(modelData,decolog.qslPlan.logPath)
                            }
                        }
                    }
                }
            }
            GlassButton { id: paperQueueButton; text: qsTr("Open paper QSL queue"); onClicked: root.openPaperQueue() }
            Text { Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.textSecondary; text: decolog.cards.status || "" }
        }
    }

    DialogFrame {
        id: paperConfirm
        transientParent: qslPlanner
        title: qsTr("Review paper QSL queue")
        info: qsTr("No QSL will be sent")
        width: 600; height: 290
        property var candidate: ({})
        property string logPath: ""
        function review(c,path) { candidate=c; logPath=path || ""; paperChannel.currentIndex=c.paperChannel === "D" ? 1 : 0; paperError.text=""; open() }
        body: ColumnLayout {
            spacing: 10
            Text { Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.textPrimary
                text: qsTr("Add %1 · QSO #%2 to the paper queue?").arg(paperConfirm.candidate.call || "").arg(paperConfirm.candidate.id || "") }
            Text { Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.textSecondary
                text: qsTr("Review the QSO and route first. Already queued, sent, confirmed, ignored, edited or changed-route records are left unchanged. A request from the contacted station can be queued. This does not send a request.") }
            StyledComboBox { id: paperChannel; Layout.preferredWidth: 180; model: [qsTr("Bureau"),qsTr("Direct")] }
            Text { id: paperError; Layout.fillWidth: true; color: Theme.warningColor; wrapMode: Text.Wrap }
            Item { Layout.fillHeight: true }
            RowLayout {
                GlassButton {
                    id: confirmPaperQueue
                    text: qsTr("Confirm queue")
                    enabled: !decolog.cards.operationBusy
                    onClicked: {
                        const c=paperConfirm.candidate
                        if (root.plannerSelectionDirty || !decolog.qslPlanCurrent() || !paperConfirm.logPath || paperConfirm.logPath !== decolog.qslPlan.logPath) { paperError.text=qsTr("The plan changed. Rebuild and review the QSO."); return }
                        if (!decolog.cards.enqueueIfUnsent(c.id,c.uuid,c.revision,paperChannel.currentIndex === 0 ? "B" : "D",paperConfirm.logPath)) {
                            paperError.text=qsTr("The operation could not be started. Check the log and queue status."); return
                        }
                        paperConfirm.close()
                    }
                }
                GlassButton { id: cancelPaperQueue; text: qsTr("Cancel"); onClicked: paperConfirm.close() }
            }
        }
    }

    DialogFrame {
        id: alternativesDialog
        transientParent: qslPlanner
        title: qsTr("QSO alternatives")
        info: qsTr("Potential alternatives for one benefit")
        width: 650; height: 430
        property var candidate: ({})
        property var page: ({})
        property int offset: 0
        function showCandidate(c) { candidate=c; offset=0; benefitChoice.currentIndex=0; open(); refresh() }
        function refresh() {
            const benefits=candidate.benefits || []
            const choice=benefitChoice.currentIndex
            if (choice < 0 || choice >= benefits.length) { page=({}); return }
            const benefit=benefits[choice]
            page=decolog.qslPlanAlternativePage(candidate.id,benefit.award,benefit.key,offset)
        }
        body: ColumnLayout {
            spacing: 8
            Text { Layout.fillWidth: true; color: Theme.textSecondary; text: qsTr("Alternatives for %1").arg(alternativesDialog.candidate.call || "") }
            StyledComboBox {
                id: benefitChoice; Layout.fillWidth: true
                model: (alternativesDialog.candidate.benefits || []).map(b => b.award.toUpperCase() + " " + b.key)
                onActivated: { alternativesDialog.offset=0; alternativesDialog.refresh() }
            }
            Text { Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.textSecondary
                text: alternativesDialog.page.error || (!alternativesDialog.page.total ? qsTr("No alternatives")
                    : qsTr("%1 alternatives · page starts at %2").arg(alternativesDialog.page.total).arg((alternativesDialog.page.offset || 0) + 1)) }
            ListView {
                Layout.fillWidth: true; Layout.fillHeight: true; clip: true
                model: alternativesDialog.page.ids || []
                delegate: RowLayout {
                    required property var modelData
                    width: ListView.view.width
                    Text { Layout.fillWidth: true; color: Theme.textPrimary; text: qsTr("QSO #%1").arg(modelData.id) + (modelData.pending ? " · " + qsTr("sent/unconfirmed on an accepted service") : "") }
                    GlassButton { text: qsTr("Open QSO"); onClicked: root.openQso(modelData.id) }
                }
            }
            RowLayout {
                GlassButton { text: qsTr("Previous"); enabled: alternativesDialog.offset > 0; onClicked: { alternativesDialog.offset=Math.max(0,alternativesDialog.offset-50); alternativesDialog.refresh() } }
                GlassButton { id: nextAlternatives; text: qsTr("Next"); enabled: alternativesDialog.offset+50 < (alternativesDialog.page.total || 0); onClicked: { alternativesDialog.offset+=50; alternativesDialog.refresh() } }
            }
        }
    }

    DialogFrame {
        id: costEditor
        transientParent: qslPlanner
        title: qsTr("Paper route cost")
        info: qsTr("User supplied; not independently verified")
        width: 600; height: 370
        property var route: ({})
        property string logPath: ""
        property string reviewToken: ""
        function edit(selected) {
            route = selected
            logPath = decolog.currentLogInfo().path || ""
            reviewToken = decolog.beginQslRouteCostReview()
            const c = selected.cost || ({})
            amountField.text = c.amount || ""; currencyField.text = c.currency || "EUR"
            basisField.currentIndex = c.basis === "sourced" ? 1 : 0
            sourceField.text = c.source || ""; observedField.text = c.observedDate || ""
            costError.text = reviewToken ? "" : qsTr("The reviewed log or plan changed; reopen the cost editor."); open()
        }
        body: ColumnLayout {
            spacing: 8
            Text { Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.textSecondary
                text: qsTr("%1 · %2. Amount is per route as entered; no currency conversion or source verification is performed.")
                    .arg(costEditor.route.manager || "").arg(costEditor.route.channel === "B" ? qsTr("bureau") : qsTr("direct")) }
            RowLayout {
                StyledTextField { id: amountField; Layout.fillWidth: true; placeholderText: qsTr("Amount, e.g. 12.50"); Accessible.name: qsTr("Route cost amount") }
                StyledTextField { id: currencyField; Layout.preferredWidth: 100; placeholderText: qsTr("Currency"); Accessible.name: qsTr("Route cost currency") }
                StyledComboBox { id: basisField; Layout.preferredWidth: 180; model: [qsTr("Estimate"), qsTr("Source supplied")] }
            }
            StyledTextField { id: sourceField; Layout.fillWidth: true; placeholderText: qsTr("Source or note (required for source supplied)"); Accessible.name: qsTr("Cost source") }
            StyledTextField { id: observedField; Layout.fillWidth: true; placeholderText: qsTr("Observation date YYYY-MM-DD (required for source supplied)"); Accessible.name: qsTr("Cost observation date") }
            Text { id: costError; Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.warningColor }
            Item { Layout.fillHeight: true }
            RowLayout {
                GlassButton {
                    id: saveCostButton
                    text: qsTr("Save cost")
                    onClicked: {
                        if (!costEditor.logPath || costEditor.logPath !== decolog.currentLogInfo().path) { costError.text=qsTr("The open log changed. Reopen this editor."); return }
                        const error=decolog.changeReviewedQslRouteCost(costEditor.reviewToken,costEditor.route.manager,costEditor.route.channel,
                            {amount: amountField.text, currency: currencyField.text, basis: basisField.currentIndex === 0 ? "estimate" : "sourced", source: sourceField.text, observedDate: observedField.text},false)
                        if (error.length) costError.text=error; else costEditor.close()
                    }
                }
                GlassButton {
                    id: clearCostButton
                    text: qsTr("Clear cost")
                    onClicked: { if (!costEditor.logPath || costEditor.logPath !== decolog.currentLogInfo().path) { costError.text=qsTr("The open log changed. Reopen this editor."); return }; const error=decolog.changeReviewedQslRouteCost(costEditor.reviewToken,costEditor.route.manager,costEditor.route.channel,{},true); if (error.length) costError.text=error; else costEditor.close() }
                }
                GlassButton { text: qsTr("Cancel"); onClicked: costEditor.close() }
            }
        }
    }

    function toggleQso(id) {
        if (!id || id <= 0) return
        let next = selectedQsoIds.slice()
        const at = next.indexOf(id)
        if (at >= 0) next.splice(at, 1)
        else next.push(id)
        selectedQsoIds = next
    }

    function createClaim() {
        if (!selectedQsoIds.length) return
        if (decolog.createAwardClaim(root.awardId, root.current.ruleVersion || "computed", selectedQsoIds)) {
            selectedQsoIds = []
            revision++
        }
    }

    function reconcileExternalResult() {
        const result = decolog.reconcileAwardResult(root.externalResultJson)
        root.externalResultMessage = result.length ? result : qsTr("External result reconciled")
        if (!result.length) { root.externalResultJson = ""; revision++ }
    }

    function openAt(id) {
        if (id)
            awardId = id
        revision++
        open()
    }

    function refreshMarathon() {
        marathonExportMessage = ""
        marathonPreview = decolog.cqMarathonPreview(marathonYear, marathonCategory,
                                                     marathonMaxPerEntity, marathonProfile, marathonBand)
        marathonWorkingEntities = (marathonPreview.selected || []).slice()
        marathonWorkingZones = (marathonPreview.zoneCandidates || []).slice()
    }
    function cycleMarathonCandidate(kind, index) {
        const entity = kind === "entity"
        const selected = (entity ? marathonWorkingEntities : marathonWorkingZones).slice()
        const current = selected[index]
        if (!current) return false
        const alternatives = (entity ? marathonPreview.entityAlternatives : marathonPreview.zoneAlternatives) || []
        const key = entity ? "entityCode" : "cqZone"
        const options = alternatives.filter(x => x[key] === current[key])
        const start = options.findIndex(x => x.qsoId === current.qsoId)
        for (let offset = 1; offset < options.length; ++offset) {
            const candidate = options[(start + offset) % options.length]
            if (selected.some((x, i) => i !== index && x.qsoId === candidate.qsoId)) continue
            selected[index] = candidate
            if (entity) marathonWorkingEntities = selected; else marathonWorkingZones = selected
            return true
        }
        return false
    }
    function probeMarathonReview(profile) {
        openMarathon(); marathonProfile=Number(profile); marathonYear=2026; marathonCategory="mixed"
        marathonReviewProbeTimer.attempts = 0
        marathonReviewProbeTimer.started = false
        marathonReviewProbeTimer.restart()
    }
    function marathonReviewMessage(message) {
        const m = /^QSO ([0-9]+): unrecognised propagation (.*); review recorded path$/.exec(message)
        return m ? qsTr("QSO %1: unrecognised propagation %2; review recorded path").arg(m[1]).arg(m[2]) : message
    }
    Timer {
        id: marathonReviewProbeTimer
        property int attempts: 0
        property bool started: false
        interval: 50; repeat: true
        onTriggered: {
            if (!started || (!marathonReview.visible && root.marathonPreview.valid !== true)) {
                started = true
                refreshMarathon()
                marathonReview.open()
            }
            const z = marathonZoneRows.itemAtIndex(0), e = marathonExcludedRows.itemAtIndex(0), c = marathonEntityRows.itemAtIndex(0)
            const ready = marathonReview.visible && (marathonZoneRows.count === 0 || z) &&
                          (marathonExcludedRows.count === 0 || e) && (marathonEntityRows.count === 0 || c)
            attempts++
            if (!ready && attempts < 30) return
            stop()
            console.warn("PROBE marathonReview open="+marathonReview.visible+" zone="+(z ? z.text : "missing")+" excluded="+(e ? e.text : "missing")+" entity="+(c ? c.text : "missing")+" location="+marathonLocationSummary.text)
        }
    }
    function probeMarathonAlternatives(profile) {
        openMarathon(); marathonProfile=Number(profile); marathonYear=2026; marathonCategory="mixed"; refreshMarathon(); marathonReview.open()
        const beforeEntity=marathonWorkingEntities[0].qsoId, beforeZone=marathonWorkingZones[0].qsoId
        const entityChanged=cycleMarathonCandidate("entity",0), zoneAfterEntity=marathonWorkingZones[0].qsoId
        const zoneChanged=cycleMarathonCandidate("zone",0)
        Qt.callLater(function() { const e=marathonEntityRows.itemAtIndex(0), z=marathonZoneRows.itemAtIndex(0)
            console.warn("PROBE marathonAlternatives before="+beforeEntity+","+beforeZone+" entityChanged="+entityChanged+" zoneAfterEntity="+zoneAfterEntity+" zoneChanged="+zoneChanged+" entity="+(e?e.text:"missing")+" zone="+(z?z.text:"missing")) })
    }
    function saveMarathonReviewed(file, snapshot) {
        if (marathonPreview.valid !== true || marathonPreview.stationProfileId !== marathonProfile ||
            marathonPreview.edition !== marathonYear || marathonPreview.category !== marathonCategory ||
            marathonPreview.band !== marathonBand ||
            marathonPreview.maxPerEntity !== marathonMaxPerEntity || !marathonPreview.snapshot)
            return qsTr("The preview changed; refresh it before exporting")
        return decolog.saveReviewedCqMarathonExport(file, marathonPreview.edition, marathonPreview.category,
                 marathonPreview.maxPerEntity, marathonPreview.stationProfileId, snapshot,
                 marathonWorkingEntities.map(x => x.qsoId), marathonWorkingZones.map(x => x.qsoId), marathonBand)
    }
    function loadMarathonReviewed(file) {
        if (marathonPreview.valid !== true || marathonPreview.stationProfileId !== marathonProfile ||
            marathonPreview.edition !== marathonYear || marathonPreview.category !== marathonCategory ||
            marathonPreview.band !== marathonBand ||
            marathonPreview.maxPerEntity !== marathonMaxPerEntity || !marathonPreview.snapshot)
            return qsTr("The preview changed; refresh it before importing")
        const result=decolog.loadReviewedCqMarathonExport(file,marathonPreview.edition,marathonPreview.category,
                     marathonPreview.maxPerEntity,marathonPreview.stationProfileId,marathonPreview.snapshot,marathonBand)
        if (result.error) return result.error
        marathonWorkingEntities=result.selected; marathonWorkingZones=result.zoneCandidates
        marathonImportNotice=result.notice || ""
        return ""
    }
    function probeMarathonReviewedRoundTrip(path,profile) {
        openMarathon(); marathonProfile=Number(profile); marathonYear=2026; marathonCategory="mixed"; refreshMarathon()
        cycleMarathonCandidate("entity",0); cycleMarathonCandidate("zone",0)
        const saved=saveMarathonReviewed(root.probeLocalFileUrl(path),marathonPreview.snapshot)
        refreshMarathon(); const before=marathonWorkingEntities[0].qsoId+","+marathonWorkingZones[0].qsoId
        const loaded=loadMarathonReviewed(root.probeLocalFileUrl(path))
        console.warn("PROBE marathonReviewedRoundTrip saved="+saved+" before="+before+" loaded="+loaded+" after="+marathonWorkingEntities[0].qsoId+","+marathonWorkingZones[0].qsoId)
    }
    function probeMarathonSingleBand(path,profile) {
        openMarathon(); marathonProfile=Number(profile); marathonYear=2026; marathonCategory="cw"; marathonBand="20m"; refreshMarathon()
        const count=marathonWorkingEntities.length, zones=marathonWorkingZones.length
        const saved=saveMarathonReviewed(root.probeLocalFileUrl(path),marathonPreview.snapshot)
        const loaded=loadMarathonReviewed(root.probeLocalFileUrl(path))
        console.warn("PROBE marathonSingleBand band="+marathonPreview.band+" count="+count+" zones="+zones+" saved="+saved+" loaded="+loaded+" exclusions="+marathonPreview.exclusions.join("|"))
    }
    function probeMarathonEntityLimit(profile) {
        openMarathon(); marathonProfile=Number(profile); marathonYear=2025; marathonMaxPerEntity=2
        const before=marathonMaxPerEntity+","+marathonEntityLimit.enabled
        marathonYear=2026; refreshMarathon()
        console.warn("PROBE marathonEntityLimit before="+before+" after="+marathonMaxPerEntity+","+marathonEntityLimit.enabled+" entities="+marathonWorkingEntities.length+" zones="+marathonWorkingZones.length)
    }
    function probeMarathonUnknownMode(profile) {
        openMarathon(); marathonProfile=Number(profile); marathonYear=2026; marathonCategory="digital"; refreshMarathon()
        const digital=marathonWorkingZones.length, excluded=marathonPreview.exclusions.join("|")
        marathonCategory="mixed"; refreshMarathon()
        console.warn("PROBE marathonUnknownMode digital="+digital+" excluded="+excluded+" mixed="+marathonWorkingZones.length+" warnings="+marathonPreview.warnings.join("|"))
    }
    function probeMarathonReviewedImport(path,profile) {
        openMarathon(); marathonProfile=Number(profile); marathonYear=2026; marathonCategory="mixed"; refreshMarathon()
        const before=marathonWorkingEntities[0].qsoId+","+marathonWorkingZones[0].qsoId
        const error=loadMarathonReviewed(root.probeLocalFileUrl(path))
        console.warn("PROBE marathonReviewedImport error="+error+" before="+before+" after="+marathonWorkingEntities[0].qsoId+","+marathonWorkingZones[0].qsoId+" notice="+marathonImportNotice)
    }
    function probeMarathonReviewedExport(path,profile,dbPath) {
        openMarathon(); marathonProfile=Number(profile); marathonYear=2026; marathonCategory="mixed"; refreshMarathon()
        cycleMarathonCandidate("entity",0); cycleMarathonCandidate("zone",0)
        const success=saveMarathonReviewed(root.probeLocalFileUrl(path),marathonPreview.snapshot)
        const stale=saveMarathonReviewed(root.probeLocalFileUrl(path),"stale")
        const protectedPath=saveMarathonReviewed(root.probeLocalFileUrl(dbPath),marathonPreview.snapshot)
        const oldProtected=decolog.saveCqMarathonExport(root.probeLocalFileUrl(dbPath),marathonPreview.edition,marathonPreview.category,marathonPreview.maxPerEntity,marathonPreview.stationProfileId)
        marathonYear=2025
        const changed=saveMarathonReviewed(root.probeLocalFileUrl(path),"")
        console.warn("PROBE marathonReviewedExport success="+success+" stale="+stale+" protected="+protectedPath+" oldProtected="+oldProtected+" changed="+changed)
    }
    function beginMarathonAdif(file,year,profile) {
        marathonAdifMessage=decolog.exportCqMarathonReviewAdif(file,year,profile)
        if (marathonAdifProbe && marathonAdifMessage.length) console.warn("PROBE marathonAdif start="+marathonAdifMessage)
    }
    function probeMarathonAdif(path,profile) { openMarathon(); marathonAdifProbe=true; beginMarathonAdif(root.probeLocalFileUrl(path),2026,Number(profile)) }
    Connections { target:decolog
        function onCqMarathonAdifFinished(success,count,invalidTimestamp,error) {
            root.marathonAdifMessage=success ? qsTr("Exported %1 QSO; %2 invalid UTC timestamps skipped. Review before uploading.").arg(count).arg(invalidTimestamp) : qsTr("Export failed: %1").arg(error)
            if (root.marathonAdifProbe) console.warn("PROBE marathonAdif success="+success+" count="+count+" invalid="+invalidTimestamp+" error="+error)
        }
    }

    function refreshVucc() {
        vuccResult = decolog.vuccPreview(vuccBand, vuccAccount, vuccSite, vuccTarget, vuccScope, vuccChoices, vuccOffsets, vuccGrounded)
    }
    function vuccPage(grid,offset) {
        const pages=Object.assign({},vuccOffsets); pages[grid]=offset
        vuccOffsets=pages; refreshVucc()
    }
    function applyVuccGrounded(updated,rowIndex) {
        vuccGrounded=updated; refreshVucc()
        Qt.callLater(function() { vuccAirRows.positionViewAtIndex(rowIndex,ListView.Contain) })
    }
    function openVuccHistory(row) {
        vuccHistory.qso=row; vuccHistory.generation=String(vuccResult.logGeneration || "");
        vuccHistory.cursors=[""]; vuccHistory.page=0; vuccHistory.load(); vuccHistory.open()
    }
    Connections { target:decolog; function onLogChanged() { root.vuccResult=({}); root.vuccChoices=({}); root.vuccOffsets=({}); root.vuccGrounded=({}); vuccReview.close(); vuccHistory.close(); root.marathonPreview=({}); marathonReview.close() } }
    function probeVuccIntegrity() {
        openAt("dxcc")
        root.refreshVucc()
        vuccReview.open()
        Qt.callLater(() => console.warn("PROBE vucc integrity valid=" + root.vuccResult.valid + " visible=" + vuccIntegrityError.visible + " error=" + (root.vuccResult.error || "")))
    }
    function probeVuccReview(satellite) {
        openAt("dxcc"); vuccBand=satellite ? "2m" : "6m"; vuccScopePicker.currentIndex=satellite ? 1 : 0; refreshVucc(); vuccReview.open()
        Qt.callLater(function() { const row=vuccCandidateRows.itemAtIndex(0); const excluded=vuccExcludedRows.itemAtIndex(0); console.warn("PROBE vuccReview open="+vuccReview.visible+" row="+(row ? row.text : "missing")+" excluded="+(excluded ? excluded.text : "missing")+" gridEvidence="+((root.vuccResult.eligible || [])[0] || {}).gridEvidence+" notice="+vuccGridEvidenceNotice.text)
            console.warn("PROBE vucc exclusions " + JSON.stringify(root.vuccResult.exclusions || []))
            const air=(root.vuccResult.aeronauticalReview || [])[0]
            if (air) {
                const approved={}; approved[String(air.qsoId)]={qsoUuid:air.qsoUuid,qsoRevision:air.qsoRevision}
                const accepted=decolog.vuccPreview(vuccBand,vuccAccount,vuccSite,vuccTarget,vuccScope,{}, {},approved)
                const acceptedRow=(accepted.eligible || []).find(x => x.qsoId === air.qsoId)
                approved[String(air.qsoId)]={qsoUuid:air.qsoUuid,qsoRevision:air.qsoRevision+1}
                const stale=decolog.vuccPreview(vuccBand,vuccAccount,vuccSite,vuccTarget,vuccScope,{}, {},approved)
                console.warn("PROBE vucc grounded listed=true accepted="+((accepted.eligible || []).some(x => x.qsoId === air.qsoId))+" stale="+(stale.valid === false))
                console.warn("PROBE vucc ground provenance="+!!(acceptedRow && acceptedRow.groundedReview))
            }
            console.warn("PROBE vucc sites distant=" + root.vuccResult.siteDistantCount + " missing=" + root.vuccResult.siteMissingCount + " anchor=" + root.vuccResult.siteAnchorGrid)
            if (row && row.modelData.alternativeCount > 0 && !satellite) {
                const option=row.modelData.alternatives[0], grid=row.modelData.grid4
                const stale={}; stale[grid]={qsoId:option.qsoId,qsoUuid:option.qsoUuid,qsoRevision:option.qsoRevision+1}
                const rejected=decolog.vuccPreview(vuccBand,vuccAccount,vuccSite,vuccTarget,vuccScope,stale)
                console.warn("PROBE vucc stale rejected=" + (rejected.valid === false))
                if (row.modelData.alternativeCount>10) {
                    row.probeNextAlternatives()
                    Qt.callLater(function() { const page=vuccCandidateRows.itemAtIndex(0); console.warn("PROBE vucc next offset="+(page ? page.modelData.alternativeOffset : -1)); if (page) page.probeAlternative()
                        Qt.callLater(function() { const chosen=vuccCandidateRows.itemAtIndex(0); console.warn("PROBE vucc chosen="+(chosen ? chosen.modelData.qsoId : "missing")+" count="+(root.vuccResult.eligible || []).length) }) })
                } else {
                    row.probeAlternative()
                    Qt.callLater(function() { const chosen=vuccCandidateRows.itemAtIndex(0); console.warn("PROBE vucc chosen="+(chosen ? chosen.modelData.qsoId : "missing")+" count="+(root.vuccResult.eligible || []).length) })
                }
            }
            if (row && row.modelData.lotwGridObservationCount > 50) { row.probeHistory(); console.warn("PROBE vuccHistory first="+(vuccHistory.result.rows || []).length+" next="+vuccHistory.result.hasMore); Qt.callLater(function() { const item=vuccHistoryRows.itemAtIndex(0); console.warn("PROBE vuccHistoryContext "+(item ? item.text : "missing")); vuccHistoryNext.clicked(); console.warn("PROBE vuccHistory second="+(vuccHistory.result.rows || []).length+" next="+vuccHistory.result.hasMore) }) }
            if (air) Qt.callLater(function() { const item=vuccAirRows.itemAtIndex(0); if (item) {
                console.warn("PROBE vucc ground identity="+item.probeIdentity()); item.probeConfirm(); console.warn("PROBE vucc ground button="+!!root.vuccGrounded[String(air.qsoId)])
                const reviewed=(root.vuccResult.eligible || []).find(x => x.qsoId===air.qsoId)
                if (reviewed) { const choices=Object.assign({},root.vuccChoices); choices[reviewed.grid4]=reviewed; root.vuccChoices=choices; root.refreshVucc()
                    Qt.callLater(function() { const current=vuccAirRows.itemAtIndex(0); if (current) { current.probeConfirm(); console.warn("PROBE vucc ground revoke valid="+(root.vuccResult.valid===true)+" selection="+!!root.vuccChoices[reviewed.grid4]) } }) }
            } }) })
    }
    function probeVuccManyAir() {
        openAt("dxcc"); vuccBand="6m"; vuccScopePicker.currentIndex=0; vuccChoices=({}); vuccGrounded=({}); refreshVucc(); vuccReview.open()
        console.warn("PROBE vucc localized="+vuccReviewNotice.text+" | "+vuccSiteNotice.text)
        Qt.callLater(function() { const total=vuccAirRows.count; const first=vuccAirRows.itemAtIndex(0)
            if (!first) { console.warn("PROBE vucc many first=false"); return }
            const firstId=String(first.modelData.qsoId); first.probeConfirm()
            Qt.callLater(function() { const candidate=vuccCandidateRows.itemAtIndex(0); console.warn("PROBE vucc ground candidate="+(candidate ? candidate.text : "missing")); vuccAirRows.positionViewAtEnd()
                Qt.callLater(function() { const last=vuccAirRows.itemAtIndex(total-1)
                    if (!last) { console.warn("PROBE vucc many last=false count="+total); return }
                    const lastId=String(last.modelData.qsoId), scrolled=vuccAirRows.contentY>0; last.probeConfirm()
                    Qt.callLater(function() { console.warn("PROBE vucc many count="+total+" scroll="+scrolled+" first="+!!vuccGrounded[firstId]+" last="+!!vuccGrounded[lastId]+" valid="+(vuccResult.valid===true)+" retained="+(vuccAirRows.contentY>0)) })
                })
            })
        })
    }
    function probeVuccCsv(path,dbPath) {
        vuccBand="6m"; vuccScope="terrestrial"; vuccChoices=({}); vuccOffsets=({}); refreshVucc()
        const candidate=(vuccResult.eligible || []).find(row => row.grid4 === "EM11")
        if (candidate && (candidate.alternatives || []).length) {
            const choices={}; choices[candidate.grid4]=candidate.alternatives[0]; vuccChoices=choices; refreshVucc()
        }
        const file=root.probeLocalFileUrl(path), log=root.probeLocalFileUrl(dbPath)
        const saved=decolog.exportVuccReviewCsv(file,vuccBand,vuccAccount,vuccSite,vuccTarget,vuccScope,vuccChoices,vuccOffsets,vuccResult.snapshot || "")
        const stale=decolog.exportVuccReviewCsv(file,vuccBand,vuccAccount,vuccSite,vuccTarget,vuccScope,vuccChoices,vuccOffsets,"stale")
        const protectedLog=decolog.exportVuccReviewCsv(log,vuccBand,vuccAccount,vuccSite,vuccTarget,vuccScope,vuccChoices,vuccOffsets,vuccResult.snapshot || "")
        console.warn("PROBE vucc csv saved="+(saved.length===0)+" stale="+(stale.length>0)+" protected="+(protectedLog.length>0))
    }
    function probeVuccSave(path,dbPath) {
        vuccBand="6m"; vuccScope="terrestrial"; vuccChoices=({}); vuccOffsets=({}); refreshVucc()
        const row=(vuccResult.eligible || []).find(r => r.grid4 === "EM11")
        if (row && (row.alternatives || []).length) { const chosen={}; chosen[row.grid4]=row.alternatives[0]; vuccChoices=chosen; refreshVucc() }
        const air=(vuccResult.aeronauticalReview || [])[0]
        if (air) { const reviewed={}; reviewed[String(air.qsoId)]={qsoUuid:air.qsoUuid,qsoRevision:air.qsoRevision}; vuccGrounded=reviewed; refreshVucc() }
        const saved=decolog.saveVuccReview(root.probeLocalFileUrl(path),vuccBand,vuccAccount,vuccSite,vuccTarget,vuccScope,vuccChoices,vuccOffsets,vuccResult.snapshot || "",vuccGrounded)
        if (air) { const csv=decolog.exportVuccReviewCsv(root.probeLocalFileUrl(path+".csv"),vuccBand,vuccAccount,vuccSite,vuccTarget,vuccScope,vuccChoices,vuccOffsets,vuccResult.snapshot || "",vuccGrounded); console.warn("PROBE vucc grounded csv="+(csv.length===0)) }
        const stale=decolog.saveVuccReview(root.probeLocalFileUrl(path),vuccBand,vuccAccount,vuccSite,vuccTarget,vuccScope,vuccChoices,vuccOffsets,"stale")
        const protectedLog=decolog.saveVuccReview(root.probeLocalFileUrl(dbPath),vuccBand,vuccAccount,vuccSite,vuccTarget,vuccScope,vuccChoices,vuccOffsets,vuccResult.snapshot || "")
        console.warn("PROBE vucc review save="+(saved.length===0)+" stale="+(stale.length>0)+" protected="+(protectedLog.length>0))
    }
    function probeVuccLoad(path) {
        const loaded=decolog.loadVuccReview(root.probeLocalFileUrl(path))
        console.warn("PROBE vucc review load="+(!loaded.error)+" selected="+((loaded.choices || {}).EM11 || {}).qsoId+" grounded="+Object.keys(loaded.groundedAeronautical || {}).length)
    }
    function probeVuccThreshold() {
        openAt("dxcc"); vuccScopePicker.currentIndex=0; vuccBand="70cm"; vuccTarget=125
        console.warn("PROBE vuccThreshold before="+vuccTarget+" minimum="+vuccInitial+" label="+vuccThresholdLabel.text)
        vuccUseMinimum.clicked(); vuccBand="13cm"; console.warn("PROBE vuccThreshold applied="+vuccTarget+" next="+vuccInitial+" field="+vuccTargetField.text)
        vuccBand="4m"; console.warn("PROBE vuccThreshold unsupported="+vuccInitial+" enabled="+vuccUseMinimum.enabled)
        vuccScopePicker.currentIndex=1; console.warn("PROBE vuccThreshold satellite="+vuccInitial+" target="+vuccTarget)
    }

    FileDialog { id:vuccSaveReview; parentWindow:vuccReview; title:qsTr("Save VUCC review"); fileMode:FileDialog.SaveFile
        currentFile:StandardPaths.writableLocation(StandardPaths.DocumentsLocation) + "/decodxlog-vucc-review.json"; nameFilters:[qsTr("JSON files (*.json)"),qsTr("All files (*)")]
        onAccepted: {
            const error=decolog.saveVuccReview(selectedFile,root.vuccBand,root.vuccAccount,root.vuccSite,root.vuccTarget,root.vuccScope,root.vuccChoices,root.vuccOffsets,root.vuccResult.snapshot || "",root.vuccGrounded)
            root.vuccExportMessage=error.length ? qsTr("Save failed: %1").arg(error) : qsTr("Review saved locally; it is not an ARRL application.")
        }
    }
    FileDialog { id:vuccLoadReview; parentWindow:vuccMain; title:qsTr("Open VUCC review"); fileMode:FileDialog.OpenFile
        nameFilters:[qsTr("JSON files (*.json)"),qsTr("All files (*)")]
        onAccepted: {
            const saved=decolog.loadVuccReview(selectedFile)
            if (saved.error) { root.vuccExportMessage=qsTr("Open failed: %1").arg(saved.error); return }
            root.vuccScope=saved.scope; vuccScopePicker.currentIndex=saved.scope === "satellite" ? 1 : 0
            root.vuccBand=saved.band; root.vuccAccount=saved.account; root.vuccSite=saved.site; root.vuccTarget=saved.target
            root.vuccChoices=saved.choices || ({}); root.vuccGrounded=saved.groundedAeronautical || ({}); root.vuccOffsets=({}); root.refreshVucc()
            root.vuccExportMessage=root.vuccResult.valid === true ? qsTr("Review restored; verify current evidence before applying.") : qsTr("The review changed; refresh and check it.")
            if (root.vuccResult.valid === true) vuccReview.open()
        }
    }
    FileDialog { id:vuccReviewCsv; parentWindow:vuccReview; title:qsTr("Export VUCC working list"); fileMode:FileDialog.SaveFile
        currentFile:StandardPaths.writableLocation(StandardPaths.DocumentsLocation) + "/decodxlog-vucc-working-list.csv"; nameFilters:[qsTr("CSV files (*.csv)"),qsTr("All files (*)")]
        onAccepted: {
            const error=decolog.exportVuccReviewCsv(selectedFile,root.vuccBand,root.vuccAccount,root.vuccSite,root.vuccTarget,root.vuccScope,root.vuccChoices,root.vuccOffsets,root.vuccResult.snapshot || "",root.vuccGrounded)
            root.vuccExportMessage=error.length ? qsTr("Export failed: %1").arg(error) : qsTr("Working list exported. It is not an ARRL application.")
        }
    }
    DialogFrame {
        id:vuccReview; transientParent:vuccMain; title:qsTr("VUCC candidate review"); dialogKey:"vuccReview"; width:720; height:600; dotColor:Theme.secondaryColor
        body:ColumnLayout { anchors.margins:12; spacing:6
            Text { id:vuccReviewNotice; Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.warningColor; font.pixelSize:12
                text:qsTr("Local LoTW or paper confirmation status only. Non-satellite contacts without propagation data are assumed non-satellite and require review. Verify confirmation, propagation, grids, location, band and account with ARRL; these candidates are not award credit.") }
            Text { id:vuccIntegrityError; Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.warningColor; visible:root.vuccResult.valid === false
                text:qsTr("Cannot preview: %1").arg(root.vuccResult.error || qsTr("invalid request")) }
            GlassButton { visible:root.vuccResult.valid === false; text:qsTr("Reset selections and refresh"); onClicked:{ root.vuccChoices=({}); root.vuccGrounded=({}); root.refreshVucc() } }
            Text { Layout.fillWidth:true; visible:(root.vuccResult.aeronauticalReview || []).length>0; wrapMode:Text.Wrap; color:Theme.warningColor
                text:qsTr("Aeronautical calls need review. Confirm only if the other station was on the ground; contacts with aircraft in flight do not count.") }
            ListView { id:vuccAirRows; Layout.fillWidth:true; Layout.preferredHeight:Math.min(100,contentHeight); visible:count>0; clip:true; model:root.vuccResult.aeronauticalReview || []
                ScrollBar.vertical:PanelScrollBar {}
                delegate:RowLayout { required property var modelData; required property int index; width:ListView.view.width
                    function probeConfirm() { groundButton.clicked() }
                    function probeIdentity() { return groundIdentity.text }
                    Text { id:groundIdentity; Layout.fillWidth:true; Layout.minimumWidth:0; elide:Text.ElideRight; color:Theme.textSecondary
                        text:qsTr("%1 · QSO %2 · %3").arg(modelData.call).arg(modelData.qsoId).arg(modelData.qsoUtc) }
                    GlassButton { id:groundButton; text:modelData.groundedReview ? qsTr("Undo ground confirmation") : qsTr("Confirm on ground")
                        onClicked: { const rowIndex=index; const updated=Object.assign({},root.vuccGrounded); const key=String(modelData.qsoId)
                            if (modelData.groundedReview) {
                                delete updated[key]
                                const choices=Object.assign({},root.vuccChoices)
                                for (const grid of Object.keys(choices)) if (String(choices[grid].qsoId)===key) delete choices[grid]
                                root.vuccChoices=choices
                            } else updated[key]={qsoUuid:modelData.qsoUuid,qsoRevision:modelData.qsoRevision}
                            root.applyVuccGrounded(updated,rowIndex) } }
                }
            }
            Text { id:vuccSiteNotice; Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.warningColor; font.pixelSize:12; visible:root.vuccResult.valid === true
                text:qsTr("Operating-site screen: %1 QSO without usable location; %2 with incomplete, invalid or conflicting coordinates; %3 location pairs exceed %4 km under the assumptions below. Compared %5 of %6 unique locations; showing up to ten warnings. Coordinates are assumed WGS84 and accurate within 10 m; locator cells are broad. All positions and eligibility require review.%7")
                    .arg(root.vuccResult.siteMissingCount || 0).arg(root.vuccResult.siteCoordinateProblemCount || 0).arg(root.vuccResult.siteDistantCount || 0).arg(root.vuccResult.siteDistanceLimitKm || 0)
                    .arg(root.vuccResult.siteComparedLocators || 0).arg(root.vuccResult.siteUniqueLocators || 0)
                    .arg(root.vuccResult.siteScreenTruncated ? qsTr(" The screen is incomplete because there are too many locations.") : "") }
            Text { Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.warningColor; visible:(root.vuccResult.siteDistanceWarnings || []).length>0
                text:(root.vuccResult.siteDistanceWarnings || []).join("\n") }
            Text { id:vuccGridEvidenceNotice; Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.warningColor
                text:qsTr("Grids shown come from the local QSO; their presence on the confirmation has not been verified.") }
            Text { color:Theme.textPrimary; font.bold:true; text:qsTr("Candidate grids and recorded evidence") }
            ListView { id:vuccCandidateRows; Layout.fillWidth:true; Layout.fillHeight:true; clip:true; model:root.vuccResult.eligible || []
                ScrollBar.vertical:PanelScrollBar {}
                delegate:RowLayout { required property var modelData; width:vuccCandidateRows.width
                    readonly property string text: candidateText.text
                    function probeHistory() { historyButton.clicked() }
                    function probeAlternative() { alternativePicker.activated(1) }
                    function probeNextAlternatives() { nextAlternatives.clicked() }
                    Text { id:candidateText; Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.textSecondary
                    text:qsTr("%1 · %7 · QSO %2 · local confirmation: %3%4 · %5 · %6").arg(modelData.grid4).arg(modelData.qsoId).arg(modelData.evidence).arg(modelData.otherEvidence ? qsTr(" · other recorded: %1").arg(modelData.otherEvidence) : "").arg(modelData.classification === "terrestrial-unreported" ? qsTr("propagation unreported; verify") : modelData.classification === "satellite-name-missing" ? qsTr("satellite name missing; verify") : modelData.classification === "satellite" ? qsTr("satellite %1 · TX %2 / RX %3").arg(modelData.satName).arg(modelData.band).arg(modelData.rxBand || qsTr("unknown")) : qsTr("propagation %1").arg(modelData.propMode)).arg(modelData.qsoUtc).arg(modelData.call || qsTr("callsign missing"))
                        + (modelData.groundedReview ? qsTr(" · on ground: operator confirmed") : "")
                        + (modelData.alternativeCount > 0 ? qsTr(" · Alternatives (showing %1 of %2): %3").arg((modelData.alternatives || []).length).arg(modelData.alternativeCount).arg((modelData.alternatives || []).map(a => "#" + a.qsoId + " · " + a.qsoUtc + " · " + a.evidence).join("; ")) : "")
                        + (modelData.lotwGridObservationCount > 0 ? qsTr(" · LoTW observations (match unverified; showing %1 of %2): %3").arg(modelData.lotwGridObservations.length).arg(modelData.lotwGridObservationCount).arg(modelData.lotwGridObservations.map(o => (o.grid || "—") + " [" + (o.vuccGrids || "—") + "] @ " + o.observedAt + " (" + (o.comparison === "included" ? qsTr("local grid listed") : o.comparison === "different" ? qsTr("different grid") : qsTr("grid data unusable")) + ")" + (String(o.sourceQsoId) !== String(modelData.qsoId) ? qsTr(" · from previously merged QSO %1").arg(o.sourceQsoId) : "")).join("; ")) : "") }
                    GlassButton { visible:modelData.alternativeCount>10; text:qsTr("‹"); enabled:modelData.alternativeOffset>0
                        Accessible.name:qsTr("Previous alternatives for %1").arg(modelData.grid4)
                        onClicked:root.vuccPage(modelData.grid4,Math.max(0,modelData.alternativeOffset-10)) }
                    Text { visible:modelData.alternativeCount>10; color:Theme.textSecondary
                        text:qsTr("%1/%2").arg(Math.floor(modelData.alternativeOffset/10)+1).arg(Math.ceil(modelData.alternativeCount/10)) }
                    GlassButton { id:nextAlternatives; visible:modelData.alternativeCount>10; text:qsTr("›"); enabled:modelData.alternativeOffset+10<modelData.alternativeCount
                        Accessible.name:qsTr("Next alternatives for %1").arg(modelData.grid4)
                        onClicked:root.vuccPage(modelData.grid4,modelData.alternativeOffset+10) }
                    ComboBox {
                        id: alternativePicker; visible:modelData.alternativeCount > 0
                        Layout.preferredWidth: 150
                        model: [qsTr("Choose QSO…")].concat((modelData.alternatives || []).map(a => "#" + a.qsoId + " · " + a.evidence))
                        onActivated: function(index) {
                            if (index<=0) return
                            const selected=modelData.alternatives[index-1]
                            const choices=Object.assign({},root.vuccChoices); choices[modelData.grid4]=selected
                            root.vuccChoices=choices; root.refreshVucc()
                        }
                    }
                    GlassButton { id:historyButton; visible:modelData.lotwGridObservationCount > 0; text:qsTr("History…"); onClicked:root.openVuccHistory(modelData) }
                }
            }
            Text { color:Theme.textPrimary; font.bold:true; text:qsTr("Excluded or duplicate candidates") }
            ListView { id:vuccExcludedRows; Layout.fillWidth:true; Layout.fillHeight:true; clip:true; model:root.vuccResult.exclusions || []
                ScrollBar.vertical:PanelScrollBar {}
                delegate:Text { required property var modelData; width:vuccExcludedRows.width; wrapMode:Text.Wrap; color:Theme.textSecondary; text:modelData }
            }
            Text { Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.textSecondary
                text:qsTr("Use this working list to review grid/callsign pairs against the ARRL record sheet or LoTW. It is not an application or proof of award credit.") }
            Text { Layout.fillWidth:true; visible:root.vuccExportMessage.length>0; wrapMode:Text.Wrap; color:Theme.textSecondary; text:root.vuccExportMessage }
            RowLayout {
                GlassButton { text:qsTr("Save review…"); enabled:root.vuccResult.valid === true; onClicked:vuccSaveReview.open() }
                GlassButton { text:qsTr("Export working CSV…"); enabled:root.vuccResult.valid === true && (root.vuccResult.eligible || []).length>0; onClicked:vuccReviewCsv.open() }
                GlassButton { text:qsTr("Close"); onClicked:vuccReview.close() }
            }
        }
    }

    property var vuccOwner: null
    function openVucc() { vuccMain.open() }
    function probeVuccMain() {
        root.refreshVucc()
        console.warn("PROBE vucc standalone=" + vuccMain.visible + " awards=" + root.visible
                     + " valid=" + root.vuccResult.valid + " target=" + root.vuccTarget)
        if (root.vuccResult.valid === true) {
            vuccReview.open()
            console.warn("PROBE vucc review=" + vuccReview.visible + " owner=" + (vuccReview.transientParent === vuccMain))
            console.warn("PROBE vucc files loadOwner=" + (vuccLoadReview.parentWindow === vuccMain)
                         + " saveOwner=" + (vuccSaveReview.parentWindow === vuccReview)
                         + " csvOwner=" + (vuccReviewCsv.parentWindow === vuccReview))
            vuccReview.close()
        }
    }
    DialogFrame {
        id: vuccMain
        title: qsTr("VUCC")
        dialogKey: "vuccMain"
        transientParent: root.vuccOwner
        width: 780; height: 420; minimumWidth: 560; minimumHeight: 330
        dotColor: Theme.secondaryColor
        body: ColumnLayout {
            anchors.margins: 14; spacing: 10
            Text { Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.textSecondary
                text: qsTr("VUCC is an ARRL award for confirmed grids on eligible VHF and higher bands. This local preview is not official award credit.") }
            RowLayout {
                Layout.fillWidth: true
                StyledComboBox { id:vuccScopePicker; Layout.preferredWidth:145; Accessible.name:qsTr("VUCC category"); model:[qsTr("Non-satellite"),qsTr("Satellite")]; onCurrentIndexChanged:root.vuccScope=currentIndex===1 ? "satellite" : "terrestrial" }
                StyledTextField { Layout.preferredWidth: 80; enabled:root.vuccScope === "terrestrial"; Accessible.name:qsTr("VUCC band"); text:root.vuccBand; onEditingFinished:root.vuccBand=text }
                StyledTextField { Layout.fillWidth:true; Accessible.name:qsTr("VUCC award account"); placeholderText:qsTr("Award account"); text:root.vuccAccount; onEditingFinished:root.vuccAccount=text }
                StyledTextField { Layout.fillWidth:true; Accessible.name:qsTr("VUCC operating site"); placeholderText:qsTr("Operating site"); text:root.vuccSite; onEditingFinished:root.vuccSite=text }
                StyledTextField { id:vuccTargetField; Layout.preferredWidth:65; Accessible.name:qsTr("VUCC target"); text:String(root.vuccTarget); inputMethodHints:Qt.ImhDigitsOnly; onEditingFinished:root.vuccTarget=Math.max(1,parseInt(text)||1) }
            }
            RowLayout {
                Layout.fillWidth: true
                GlassButton { Accessible.name:qsTr("Preview VUCC selection"); text:qsTr("Preview"); onClicked:root.refreshVucc() }
                GlassButton { text:qsTr("Open review…"); onClicked:vuccLoadReview.open() }
                GlassButton { Accessible.name:qsTr("Review VUCC candidates"); text:qsTr("Review"); enabled:root.vuccResult.valid === true; onClicked:vuccReview.open() }
                Item { Layout.fillWidth:true }
                GlassButton { id:vuccUseMinimum; text:qsTr("Use initial threshold"); enabled:root.vuccInitial>0; onClicked:root.vuccTarget=root.vuccInitial }
            }
            Text { id:vuccThresholdLabel; Layout.fillWidth:true; color:Theme.textSecondary; wrapMode:Text.Wrap; font.pixelSize:11
                text:root.vuccInitial ? qsTr("ARRL initial threshold: %1 grids (January 2026); your target remains editable.").arg(root.vuccInitial) : qsTr("No supported initial threshold for this selection.") }
            Text {
                Layout.fillWidth:true; wrapMode:Text.Wrap
                text:root.vuccResult.valid === undefined ? qsTr("Confirmed evidence is required; configure the band/account/site and preview.")
                    : root.vuccResult.valid === false ? qsTr("Cannot preview: %1").arg(root.vuccResult.error || qsTr("invalid request"))
                    : qsTr("Candidate GRID4: %1 / %2 · excluded: %3 · external rules verified: %4")
                        .arg(root.vuccResult.eligible.length || 0).arg(root.vuccTarget).arg(root.vuccResult.exclusions.length || 0)
                        .arg(root.vuccResult.officialRulesVerified ? qsTr("yes") : qsTr("no"))
                color:root.vuccResult.valid === false ? Theme.warningColor : Theme.textSecondary; font.pixelSize:11
            }
            Text { Layout.fillWidth:true; wrapMode:Text.Wrap; visible:root.vuccExportMessage.length>0; color:Theme.warningColor; text:root.vuccExportMessage }
            Item { Layout.fillHeight:true }
            RowLayout {
                Layout.fillWidth:true
                Item { Layout.fillWidth:true }
                GlassButton { text:qsTr("Close"); onClicked:vuccMain.close() }
            }
        }
    }

    DialogFrame {
        id:vuccHistory; transientParent:vuccReview; title:qsTr("LoTW grid observation history"); dialogKey:"vuccLotwHistory"; width:680; height:480; dotColor:Theme.secondaryColor
        property var qso:({}); property string generation:""; property var cursors:[""]; property int page:0; property var result:({})
        function load() { result=decolog.vuccLotwObservationPage(qso.qsoId,qso.qsoUuid,qso.qsoRevision,generation,cursors[page]) }
        body:ColumnLayout { anchors.margins:12; spacing:6
            Text { Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.warningColor; text:qsTr("Stored observations are based on a local heuristic match and are not proof of award credit.") }
            Text { Layout.fillWidth:true; visible:!!vuccHistory.result.error; wrapMode:Text.Wrap; color:Theme.warningColor; text:vuccHistory.result.error || "" }
            ListView { id:vuccHistoryRows; Layout.fillWidth:true; Layout.fillHeight:true; clip:true; model:vuccHistory.result.rows || []; ScrollBar.vertical:PanelScrollBar {}
                delegate:Text { required property var modelData; width:ListView.view.width; wrapMode:Text.Wrap; color:Theme.textSecondary
                    text:qsTr("%1 · grid %2 · boundary grids %3").arg(modelData.observedAt).arg(modelData.grid || "—").arg(modelData.vuccGrids || "—")
                        + (String(modelData.sourceQsoId) !== String(vuccHistory.qso.qsoId) ? qsTr(" · from previously merged QSO %1").arg(modelData.sourceQsoId) : "")
                        + (modelData.contextCount > 0 ? qsTr(" · latest match: %1 seconds apart, station %2, LoTW update %3 (%4 contexts)")
                           .arg(modelData.distanceSeconds).arg(modelData.stationCall || "—").arg(modelData.rxqsl || "—").arg(modelData.contextCount) : "") } }
            RowLayout {
                GlassButton { text:qsTr("Previous"); enabled:vuccHistory.page>0; onClicked:{vuccHistory.page--; vuccHistory.load()} }
                Text { color:Theme.textSecondary; text:qsTr("Page %1").arg(vuccHistory.page+1) }
                GlassButton { id:vuccHistoryNext; text:qsTr("Next"); enabled:!!vuccHistory.result.hasMore; onClicked:{vuccHistory.cursors=vuccHistory.cursors.slice(0,vuccHistory.page+1).concat([vuccHistory.result.nextBeforeId]); vuccHistory.page++; vuccHistory.load()} }
                Item { Layout.fillWidth:true }
                GlassButton { text:qsTr("Close"); onClicked:vuccHistory.close() }
            }
        }
    }

    function openMarathon() {
        if (marathonProfile <= 0 && decolog.stationProfiles.activeProfileId > 0)
            marathonProfile = decolog.stationProfiles.activeProfileId
        marathonMain.open()
    }
    function probeMarathonMain(profile) {
        const oldAwardProfile=decolog.awardProfile
        if (Number(profile)>0) root.marathonProfile=Number(profile)
        console.warn("PROBE marathon standalone=" + marathonMain.visible + " awards=" + root.visible
                     + " profile=" + root.marathonProfile + " category=" + root.marathonCategory)
        console.warn("PROBE marathon files jsonOwner=" + (marathonFileDialog.parentWindow === marathonMain)
                     + " importOwner=" + (marathonImportDialog.parentWindow === marathonMain)
                     + " adifOwner=" + (marathonAdifDialog.parentWindow === marathonMain))
        if (root.marathonProfile>0) {
            root.marathonYear=2026; root.marathonCategory="mixed"; root.marathonBand=""; root.refreshMarathon()
            const mixedEntities=(root.marathonPreview.selected || []).length, mixedZones=root.marathonPreview.zoneCandidateCount || 0
            root.marathonCategory="mode:ft8"; root.marathonBand="20m"; root.refreshMarathon()
            console.warn("PROBE marathon counts mixed=" + mixedEntities + "/" + mixedZones
                         + " ft8=" + (root.marathonPreview.selected || []).length + "/" + (root.marathonPreview.zoneCandidateCount || 0)
                         + " independent=" + (oldAwardProfile === decolog.awardProfile) + " valid=" + root.marathonPreview.valid)
            if (root.marathonPreview.valid === true) {
                marathonReview.open()
                console.warn("PROBE marathon review=" + marathonReview.visible + " owner=" + (marathonReview.transientParent === marathonMain))
                marathonReview.close()
            }
        }
    }
    DialogFrame {
        id: marathonMain
        title: qsTr("CQ DX Marathon")
        dialogKey: "cqDxMarathon"
        transientParent: root.vuccOwner
        width: 900; height: 520; minimumWidth: 620; minimumHeight: 420
        dotColor: Theme.secondaryColor
        body: ColumnLayout {
            anchors.margins: 14; spacing: 10
            Text { Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.textSecondary
                text:qsTr("Annual UTC programme: 1 January to 31 December. This local preview is not an official result.") }
            RowLayout {
                Layout.fillWidth:true
                StyledComboBox {
                    id:marathonProfilePicker; Layout.fillWidth:true; Accessible.name:qsTr("CQ DX Marathon station profile")
                    readonly property var ids: {
                        const list=[0]
                        for (let i=0;i<decolog.stationProfiles.count;++i) {
                            const profile=decolog.stationProfiles.get(i)
                            if (!profile.deleted) list.push(profile.id)
                        }
                        return list
                    }
                    model:ids.map(id => id===0 ? qsTr("Choose station profile") : decolog.stationProfiles.byId(id).name)
                    currentIndex:Math.max(0,ids.indexOf(root.marathonProfile))
                    onActivated:root.marathonProfile=ids[currentIndex]
                }
                StyledTextField { Layout.preferredWidth:85; Accessible.name:qsTr("CQ DX Marathon edition year"); text:String(root.marathonYear); inputMethodHints:Qt.ImhDigitsOnly; onEditingFinished:root.marathonYear=parseInt(text)||0 }
                StyledComboBox { Layout.preferredWidth:130; Accessible.name:qsTr("CQ DX Marathon category")
                    model:[qsTr("Mixed"),"CW",qsTr("Phone"),qsTr("Digital"),"FT8","FT4","FT2","RTTY","SSB"]
                    readonly property var values:["mixed","cw","phone","digital","mode:ft8","mode:ft4","mode:ft2","mode:rtty","mode:ssb"]
                    currentIndex:Math.max(0,values.indexOf(root.marathonCategory)); onActivated:root.marathonCategory=values[currentIndex] }
                StyledComboBox { Accessible.name:qsTr("CQ DX Marathon band filter"); Layout.preferredWidth:140
                    model:[qsTr("All bands"),"160m","80m","60m","40m","30m","20m","17m","15m","12m","10m","6m"]
                    readonly property var values:["","160m","80m","60m","40m","30m","20m","17m","15m","12m","10m","6m"]
                    currentIndex:Math.max(0,values.indexOf(root.marathonBand)); onActivated:root.marathonBand=values[currentIndex] }
                StyledTextField { id:marathonEntityLimit; Layout.preferredWidth:60; Accessible.name:qsTr("CQ DX Marathon maximum contacts per entity")
                    enabled:root.marathonYear !== 2026; text:String(root.marathonMaxPerEntity); inputMethodHints:Qt.ImhDigitsOnly
                    onEditingFinished:root.marathonMaxPerEntity=Math.max(1,parseInt(text)||1) }
            }
            RowLayout {
                Layout.fillWidth:true
                GlassButton { Accessible.name:qsTr("Preview CQ DX Marathon selection"); text:qsTr("Preview"); enabled:root.marathonProfile>0; onClicked:root.refreshMarathon() }
                GlassButton { text:qsTr("Review candidates"); enabled:root.marathonPreview.valid === true && root.marathonPreview.stationProfileId === root.marathonProfile && root.marathonPreview.edition === root.marathonYear && root.marathonPreview.category === root.marathonCategory && root.marathonPreview.band === root.marathonBand && root.marathonPreview.maxPerEntity === root.marathonMaxPerEntity; onClicked:marathonReview.open() }
                GlassButton { Accessible.name:qsTr("Export CQ DX Marathon JSON"); text:qsTr("Export JSON"); enabled:root.marathonPreview.valid === true && root.marathonPreview.stationProfileId === root.marathonProfile && root.marathonPreview.edition === root.marathonYear && root.marathonPreview.category === root.marathonCategory && root.marathonPreview.band === root.marathonBand && root.marathonPreview.maxPerEntity === root.marathonMaxPerEntity; onClicked:marathonFileDialog.open() }
                GlassButton { text:qsTr("Open reviewed JSON"); enabled:root.marathonPreview.valid === true && root.marathonPreview.stationProfileId === root.marathonProfile && root.marathonPreview.edition === root.marathonYear && root.marathonPreview.category === root.marathonCategory && root.marathonPreview.band === root.marathonBand && root.marathonPreview.maxPerEntity === root.marathonMaxPerEntity; onClicked:marathonImportDialog.open() }
                GlassButton { text:qsTr("Export review ADIF"); enabled:root.marathonProfile>0 && !decolog.exportBusy; onClicked:{ root.marathonAdifYear=root.marathonYear; root.marathonAdifProfile=root.marathonProfile; marathonAdifDialog.open() } }
            }
            Text { visible:root.marathonYear===2026; Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.textSecondary
                text:qsTr("2026: one candidate per entity; zones are selected separately.") }
            Text { Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.textSecondary
                text:qsTr("Confirm that this station profile's QSOs are from one operating location; the profile alone does not verify this.") }
            Text { Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.textSecondary; visible:root.marathonCategory.indexOf("mode:")===0
                text:qsTr("A specific mode is a local analysis filter, not an official entry category.") }
            Text { Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.textSecondary; font.pixelSize:11
                text:qsTr("Review ADIF contains all QSO for the selected profile and year, including alternatives and stored fields. Inspect it and review eligibility in the official submission tool; exporting does not submit an entry.") }
            Text { Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.textSecondary; visible:root.marathonAdifMessage.length>0; text:root.marathonAdifMessage }
            Text { Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.textSecondary; visible:root.marathonExportMessage.length>0; text:root.marathonExportMessage }
            Text { Layout.fillWidth:true; wrapMode:Text.Wrap; color:root.marathonPreview.valid === false ? Theme.warningColor : Theme.textPrimary
                text:root.marathonPreview.valid === undefined ? qsTr("Configure edition, category and entity limit, then preview.")
                    : root.marathonPreview.valid === false ? qsTr("Cannot preview: %1").arg(root.marathonPreview.error || qsTr("invalid request"))
                    : qsTr("DXCC / Marathon entities: %1 · WAZ zones: %2 · total: %3 · excluded: %4")
                        .arg((root.marathonPreview.selected || []).length).arg(root.marathonPreview.zoneCandidateCount || 0)
                        .arg((root.marathonPreview.selected || []).length + (root.marathonPreview.zoneCandidateCount || 0))
                        .arg((root.marathonPreview.exclusions || []).length) }
            Item { Layout.fillHeight:true }
            RowLayout {
                Layout.fillWidth:true
                Item { Layout.fillWidth:true }
                GlassButton { text:qsTr("Close"); onClicked:marathonMain.close() }
            }
        }
    }

    FileDialog {
        id: marathonFileDialog
        parentWindow: marathonMain
        title: qsTr("Export CQ DX Marathon JSON")
        fileMode: FileDialog.SaveFile
        currentFile: StandardPaths.writableLocation(StandardPaths.DocumentsLocation) + "/decodxlog-cq-marathon-" + root.marathonPreview.edition + ".json"
        nameFilters: [qsTr("JSON files (*.json)"), qsTr("All files (*)")]
        onAccepted: { const error=root.saveMarathonReviewed(selectedFile,root.marathonPreview.snapshot)
            root.marathonExportMessage=error.length ? qsTr("Export failed: %1").arg(error) : qsTr("Reviewed JSON exported") }
    }
    FileDialog { id:marathonImportDialog; parentWindow:marathonMain; title:qsTr("Open CQ DX Marathon reviewed JSON"); fileMode:FileDialog.OpenFile
        nameFilters:[qsTr("JSON files (*.json)"),qsTr("All files (*)")]
        onAccepted: { const error=root.loadMarathonReviewed(selectedFile)
            root.marathonExportMessage=error.length ? qsTr("Import failed: %1").arg(error) : (root.marathonImportNotice || qsTr("Reviewed choices restored")) } }
    DialogFrame { id:marathonReview; transientParent:marathonMain; title:qsTr("CQ DX Marathon candidate review"); dialogKey:"marathonReview"; width:740; height:650; dotColor:Theme.secondaryColor
        body:ColumnLayout { anchors.margins:12; spacing:6
            Text { Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.warningColor
                text:qsTr("Preliminary data, not official credit. The 2026 list v1.1 is described as of 2023. Missing propagation does not prove a direct contact. JSON includes reviewed choices; review ADIF includes all alternatives. Review the entry in the official tool.") }
            Text { id:marathonLocationSummary; Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.textSecondary
                text:qsTr("Recorded own grid squares: %1 · missing: %2 · invalid: %3. Different squares require review; matching squares do not prove a single location.")
                    .arg((root.marathonPreview.locationGrids || []).join(", ") || qsTr("none"))
                    .arg(root.marathonPreview.locationMissing || 0).arg(root.marathonPreview.locationInvalid || 0) }
            Text { color:Theme.textPrimary; font.bold:true; text:qsTr("Entity candidates") }
            ListView { id:marathonEntityRows; Layout.fillWidth:true; Layout.fillHeight:true; clip:true; model:root.marathonWorkingEntities; ScrollBar.vertical:PanelScrollBar {}
                delegate:RowLayout { required property var modelData; required property int index; width:marathonEntityRows.width
                    readonly property string text: qsTr("QSO %1 · %2 · Marathon entity %3 · DXCC %4 · REGION %5 · %6 · CQ zone %7 · %8 %9 · %10").arg(modelData.qsoId).arg(modelData.call).arg(modelData.entityCode).arg(modelData.dxcc || qsTr("unknown")).arg(modelData.region || qsTr("not recorded")).arg(modelData.entityBasis).arg(modelData.cqZone || qsTr("unknown")).arg(modelData.band).arg(modelData.submode || modelData.mode).arg(modelData.timestamp) + (modelData.frequencyMhz ? qsTr(" · %1 MHz").arg(modelData.frequencyMhz) : "")
                    Text { Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.textSecondary; text:parent.text }
                    GlassButton { text:qsTr("Next alternative"); onClicked:root.cycleMarathonCandidate("entity",index) } } }
            Text { color:Theme.textPrimary; font.bold:true; text:qsTr("Independent zone candidates") }
            ListView { id:marathonZoneRows; Layout.fillWidth:true; Layout.fillHeight:true; clip:true; model:root.marathonWorkingZones; ScrollBar.vertical:PanelScrollBar {}
                delegate:RowLayout { required property var modelData; required property int index; width:marathonZoneRows.width
                    readonly property string text: qsTr("QSO %1 · %2 · CQ zone %3 · DXCC %4 · %5 %6 · %7").arg(modelData.qsoId).arg(modelData.call).arg(modelData.cqZone).arg(modelData.dxcc || qsTr("unknown")).arg(modelData.band).arg(modelData.submode || modelData.mode).arg(modelData.timestamp)
                    Text { Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.textSecondary; text:parent.text }
                    GlassButton { text:qsTr("Next alternative"); onClicked:root.cycleMarathonCandidate("zone",index) } } }
            Text { color:Theme.textPrimary; font.bold:true; text:qsTr("Automatic selection exclusions and review warnings") }
            ListView { id:marathonExcludedRows; Layout.fillWidth:true; Layout.fillHeight:true; clip:true; model:(root.marathonPreview.exclusions || []).concat(root.marathonPreview.warnings || []); ScrollBar.vertical:PanelScrollBar {}
                delegate:Text { required property var modelData; width:marathonExcludedRows.width; wrapMode:Text.Wrap; color:Theme.textSecondary; text:root.marathonReviewMessage(modelData) } }
            GlassButton { text:qsTr("Close"); onClicked:marathonReview.close() }
        }
    }
    FileDialog { id:marathonAdifDialog; parentWindow:marathonMain; title:qsTr("Export CQ DX Marathon review ADIF"); fileMode:FileDialog.SaveFile
        defaultSuffix:"adi"; nameFilters:[qsTr("ADIF files (*.adi *.adif)")]
        onAccepted: { if (root.marathonAdifYear!==root.marathonYear || root.marathonAdifProfile!==root.marathonProfile) root.marathonAdifMessage=qsTr("Year or profile changed; select the file again."); else root.beginMarathonAdif(selectedFile,root.marathonAdifYear,root.marathonAdifProfile) }
    }

    title: qsTr("Awards")
    dotColor: Theme.accentColor
    info: qsTr("computed from the log · confirmations: %1")
          .arg([decolog.awardConfirmLotw ? "LoTW" : "", decolog.awardConfirmCard ? qsTr("card") : "",
                decolog.awardConfirmEqsl ? "eQSL" : ""].filter(s => s).join(" + ") || qsTr("none"))
    dialogKey: "awards"
    width: 1240
    height: 720

    Connections {
        target: decolog.stationProfiles
        function onProfilesChanged() { root.accountListRevision++ }
    }
    Connections {
        target: decolog
        function onAwardsChanged() { root.revision++; if (qslPlanner.visible) root.loadPlannerScope(false) }
        function onLogChanged() { if (qslPlanner.visible) root.loadPlannerScope(false) }
    }

    body: RowLayout {
        spacing: 0

        // ── Elenco degli award ──────────────────────────────────────────────
        ListView {
            Layout.preferredWidth: 250
            Layout.fillHeight: true
            Layout.margins: 8
            clip: true
            spacing: 4
            model: root.summary
            delegate: Rectangle {
                id: card
                required property var modelData
                readonly property bool active: modelData.id === root.awardId
                width: ListView.view.width
                implicitHeight: cardColumn.implicitHeight + 16
                radius: 5
                color: active ? Theme.glassOverlay : cardArea.containsMouse ? Qt.rgba(Theme.primaryColor.r, Theme.primaryColor.g, Theme.primaryColor.b, 0.06) : "transparent"
                border.width: 1
                border.color: active ? Theme.primaryColor : Theme.borderSoft

                ColumnLayout {
                    id: cardColumn
                    anchors.fill: parent
                    anchors.margins: 8
                    spacing: 4
                    RowLayout {
                        Layout.fillWidth: true
                        Text {
                            text: card.modelData.title
                            color: card.active ? Theme.primaryColor : Theme.textPrimary
                            font.family: Theme.monoFamily
                            font.pixelSize: 13
                            font.bold: true
                        }
                        Item { Layout.fillWidth: true }
                        Text {
                            text: card.modelData.worked + (card.modelData.total > 0 ? " / " + card.modelData.total : "")
                            color: Theme.textPrimary
                            font.family: Theme.monoFamily
                            font.pixelSize: 12
                            font.bold: true
                        }
                    }
                    MeterBar {
                        Layout.fillWidth: true
                        readonly property int goal: card.modelData.total > 0 ? card.modelData.total
                                                    : card.modelData.target > 0 ? card.modelData.target : 0
                        visible: goal > 0
                        label: qsTr("confirmed %1").arg(card.modelData.confirmed)
                        valueText: card.modelData.target > 0 && card.modelData.confirmed >= card.modelData.target
                                   ? qsTr("base award ✓") : card.modelData.target > 0 ? qsTr("goal %1").arg(card.modelData.target) : ""
                        fraction: goal > 0 ? card.modelData.confirmed / goal : 0
                        barColor: card.modelData.id === "ft2" ? Theme.accentColor : Theme.primaryColor
                    }
                    Text {
                        visible: !parent.children[1].visible
                        text: qsTr("confirmed %1").arg(card.modelData.confirmed)
                        color: Theme.textSecondary
                        font.family: Theme.monoFamily
                        font.pixelSize: 11
                    }
                }
                MouseArea {
                    id: cardArea
                    anchors.fill: parent
                    hoverEnabled: true
                    onClicked: root.awardId = card.modelData.id
                }
            }
        }

        Rectangle { Layout.fillHeight: true; implicitWidth: 1; color: Theme.borderSoft }

        // ── Dettaglio ───────────────────────────────────────────────────────
        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.margins: 12
            spacing: 8

            Text {
                id: awardCalculationErrorLabel
                Layout.fillWidth: true
                visible: decolog.awardCalculationError.length > 0
                text: qsTr("Could not calculate awards: %1").arg(decolog.awardCalculationError)
                textFormat: Text.PlainText
                color: Theme.warningColor
                wrapMode: Text.Wrap
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                visible: !decolog.awardCalculationError
                Text {
                    text: root.current.title || ""
                    color: Theme.textPrimary
                    font.family: Theme.monoFamily
                    font.pixelSize: 20
                    font.bold: true
                }
                Pill {
                    visible: root.current.officialRules === false
                    text: qsTr("statistics · rules not verified")
                    tone: Theme.warningColor
                }
                GlassButton {
                    visible: !root.mapView && root.selectedQsoIds.length > 0
                    text: qsTr("Create claim (%1)").arg(root.selectedQsoIds.length)
                    tone: Theme.accentColor
                    onClicked: root.createClaim()
                }
                Pill { text: qsTr("worked %1").arg(root.current.worked || 0); tone: Theme.secondaryColor }
                Pill { text: qsTr("confirmed %1").arg(root.current.confirmed || 0); tone: Theme.accentColor }
                Pill {
                    visible: !!(root.current.official60m || root.current.personal60m)
                    text: root.current.official60m ? qsTr("official rules") : qsTr("personal · 60 m")
                    tone: root.current.official60m ? Theme.primaryColor : Theme.warningColor
                }
                Pill {
                    visible: root.bands.length > 1
                    text: qsTr("band slots %1 / %2").arg(root.current.slotsWorked || 0).arg(root.current.slotsConfirmed || 0)
                    tone: Theme.primaryColor
                }
                Item { Layout.fillWidth: true }
                GlassButton { id: openPlannerButton; objectName: "openQslPlannerButton"; text: qsTr("QSL plan"); onClicked: qslPlanner.open() }
                StyledComboBox {
                    visible: !root.mapView
                    Layout.preferredWidth: 150
                    readonly property var views: ["all", "unconfirmed", "missing"]
                    model: root.hasMissing ? [qsTr("All worked"), qsTr("Not confirmed"), qsTr("Never worked")]
                                           : [qsTr("All worked"), qsTr("Not confirmed")]
                    currentIndex: Math.max(0, views.indexOf(root.effectiveView))
                    onActivated: root.view = views[currentIndex]
                }
                GlassButton {
                    visible: root.awardId === "grids"
                    text: root.showMap ? qsTr("Table") : qsTr("Map")
                    tone: Theme.primaryColor
                    onClicked: root.showMap = !root.showMap
                }
                StyledTextField {
                    Layout.preferredWidth: 180
                    placeholderText: qsTr("Search…")
                    onTextChanged: root.search = text
                }
            }

            // Quello che il regolamento chiede oltre al numero: il DCI vuole
            // anche cinque regioni e un castello di Cuneo, e il conto va fatto
            // da qualche parte -- meglio qui che a mano.
            Text {
                Layout.fillWidth: true
                visible: (root.current.requirement || "").length > 0
                text: root.current.requirement || ""
                wrapMode: Text.Wrap
                color: Theme.textSecondary
                font.pixelSize: 12
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                StyledComboBox {
                    Layout.preferredWidth: 120
                    model: [qsTr("All bands")].concat(root.bands)
                    currentIndex: decolog.awardBand.length ? Math.max(0, root.bands.indexOf(decolog.awardBand) + 1) : 0
                    onActivated: decolog.awardBand = currentIndex === 0 ? "" : currentText
                }
                StyledComboBox {
                    Layout.preferredWidth: 140
                    readonly property var groups: ["", "FT2", "FT8", "DIGITAL", "CW", "PHONE"]
                    model: [qsTr("All modes"), "FT2", "FT8", qsTr("Digital"), "CW", qsTr("Phone")]
                    currentIndex: Math.max(0, groups.indexOf(decolog.awardModeGroup))
                    onActivated: decolog.awardModeGroup = groups[currentIndex]
                }
                Rectangle { implicitWidth: 1; implicitHeight: 20; color: Theme.borderSoft }
                Text { text: qsTr("Confirmed by"); color: Theme.textSecondary; font.pixelSize: 11 }
                ToggleSwitch { text: "LoTW"; checked: decolog.awardConfirmLotw; onToggled: decolog.awardConfirmLotw = checked }
                ToggleSwitch { text: qsTr("Card"); checked: decolog.awardConfirmCard; onToggled: decolog.awardConfirmCard = checked }
                ToggleSwitch { text: "eQSL"; checked: decolog.awardConfirmEqsl; onToggled: decolog.awardConfirmEqsl = checked }
                Item { Layout.fillWidth: true }
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                StyledComboBox {
                    id: profileBox
                    Layout.preferredWidth: 180
                    readonly property var ids: {
                        const list = [0]
                        for (let i = 0; i < decolog.stationProfiles.count; ++i) {
                            const p = decolog.stationProfiles.get(i)
                            if (!p.deleted) list.push(p.id)
                        }
                        return list
                    }
                    model: ids.map(id => id === 0 ? qsTr("All stations") : decolog.stationProfiles.byId(id).name)
                    currentIndex: Math.max(0, ids.indexOf(decolog.awardProfile))
                    onActivated: decolog.awardProfile = ids[currentIndex]
                }
                StyledComboBox {
                    id: accountPicker
                    Layout.preferredWidth: 175
                    popupMinimumWidth: 220
                    Accessible.name: qsTr("Select recorded award account")
                    readonly property var accountOptions: {
                        root.accountListRevision
                        const values=[""]
                        for (let i=0; i<decolog.stationProfiles.count; ++i) {
                            const profile=decolog.stationProfiles.get(i)
                            const value=(profile.awardAccount || "").trim()
                            if (!profile.deleted && value && values.indexOf(value)<0) values.push(value)
                        }
                        return [""].concat(values.slice(1).sort())
                    }
                    model: accountOptions.map(v => v || qsTr("All accounts"))
                    displayText: qsTr("Choose account")
                    onActivated: index => { if (index>=0 && index<accountOptions.length) decolog.awardAccount=accountOptions[index] }
                }
                StyledTextField {
                    id: accountInput
                    Layout.preferredWidth: 200
                    Accessible.name: qsTr("Award account (exact)")
                    placeholderText: qsTr("Account (exact match)")
                    text: decolog.awardAccount
                    maximumLength: 256
                    onEditingFinished: decolog.awardAccount = text.trim()
                    Connections {
                        target: decolog
                        function onAwardsChanged() { if (!accountInput.activeFocus) accountInput.text=decolog.awardAccount }
                    }
                }
                StyledComboBox {
                    Layout.preferredWidth: 160
                    readonly property var tags: { root.revision; return [""].concat(decolog.qsoModel.tagsInLog().map(t => t.key)) }
                    model: tags.map(t => t.length ? "#" + t : qsTr("All tags"))
                    currentIndex: Math.max(0, tags.findIndex(t => t.toLowerCase() === decolog.awardTag.toLowerCase()))
                    onActivated: decolog.awardTag = tags[currentIndex]
                }
                Text { visible: root.entityAward; text: qsTr("Sort by"); color: Theme.textSecondary; font.pixelSize: 11 }
                StyledComboBox {
                    id: dxccSort
                    objectName: "dxccSort"
                    visible: root.entityAward
                    Layout.preferredWidth: 130
                    model: [qsTr("Name"), qsTr("Prefix")]
                    currentIndex: awardSortSettings.dxccOrder === "prefix" ? 1 : 0
                    onActivated: awardSortSettings.dxccOrder = currentIndex === 1 ? "prefix" : "name"
                }
            }

            Rectangle {
                Layout.fillWidth: true
                visible: root.claims.length > 0 || root.selectedQsoIds.length > 0
                implicitHeight: claimsColumn.implicitHeight + 12
                color: Theme.glassOverlay
                radius: 4
                ColumnLayout {
                    id: claimsColumn
                    anchors.fill: parent
                    anchors.margins: 6
                    spacing: 4
                    Text {
                        text: qsTr("Claims")
                        color: Theme.secondaryColor
                        font.family: Theme.monoFamily
                        font.bold: true
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        StyledTextField {
                            Layout.fillWidth: true
                            placeholderText: qsTr("Outcome / note")
                            text: root.claimNote
                            onTextChanged: root.claimNote = text
                        }
                        StyledTextField {
                            Layout.fillWidth: true
                            placeholderText: qsTr("Evidence or external reference")
                            text: root.claimEvidence
                            onTextChanged: root.claimEvidence = text
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        TextArea {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 48
                            placeholderText: qsTr("Paste verified external result JSON")
                            text: root.externalResultJson
                            wrapMode: TextEdit.Wrap
                            onTextChanged: root.externalResultJson = text
                        }
                        GlassButton {
                            text: qsTr("Reconcile result")
                            enabled: root.externalResultJson.trim().length > 0
                            onClicked: root.reconcileExternalResult()
                        }
                    }
                    Text {
                        visible: root.externalResultMessage.length > 0
                        text: root.externalResultMessage
                        color: root.externalResultMessage === qsTr("External result reconciled")
                               ? Theme.accentColor : Theme.warningColor
                        wrapMode: Text.Wrap
                        Layout.fillWidth: true
                    }
                    Repeater {
                        model: root.claims
                        RowLayout {
                            required property var modelData
                            Layout.fillWidth: true
                            Text {
                                Layout.fillWidth: true
                                text: modelData.awardId + " · " + modelData.state + " · " + modelData.qsoIds.length + " QSO"
                                color: Theme.textPrimary
                                font.pixelSize: 11
                            }
                            Text {
                                text: modelData.outcome || ""
                                color: Theme.textSecondary
                                font.pixelSize: 11
                                elide: Text.ElideRight
                            }
                            GlassButton {
                                visible: modelData.state === "Draft"
                                text: qsTr("Submit")
                                onClicked: decolog.transitionAwardClaim(modelData.id, "Submitted", root.claimNote, root.claimEvidence)
                            }
                            GlassButton {
                                visible: modelData.state === "Submitted"
                                text: qsTr("Verify")
                                onClicked: decolog.transitionAwardClaim(modelData.id, "Verified", root.claimNote, root.claimEvidence)
                            }
                            GlassButton {
                                visible: modelData.state === "Submitted"
                                text: qsTr("Reject")
                                tone: Theme.warningColor
                                onClicked: decolog.transitionAwardClaim(modelData.id, "Rejected", root.claimNote, root.claimEvidence)
                            }
                            GlassButton {
                                visible: modelData.state === "Verified"
                                text: qsTr("Credit")
                                onClicked: decolog.transitionAwardClaim(modelData.id, "Credited", root.claimNote, root.claimEvidence)
                            }
                        }
                    }
                }
            }

            // Le conferme valide per questo diploma: quelle del regolamento
            // (il DXCC e il WAS solo LoTW e cartolina), quelle generali, o
            // quelle scelte a mano.
            RowLayout {
                Layout.fillWidth: true
                spacing: 10
                readonly property var credits: { root.revision; return decolog.awardCredits(root.awardId) }
                Text {
                    text: qsTr("Valid for %1").arg(root.current.title || root.awardId)
                    color: Theme.textSecondary
                    font.pixelSize: 11
                }
                Repeater {
                    model: [{ id: "lotw", label: "LoTW" }, { id: "card", label: qsTr("Card") },
                            { id: "eqsl", label: "eQSL" }, { id: "qrz", label: "QRZ" }]
                    ToggleSwitch {
                        required property var modelData
                        text: modelData.label
                        checked: parent.credits.services.indexOf(modelData.id) >= 0
                        onToggled: decolog.setAwardCredit(root.awardId, modelData.id, checked)
                    }
                }
                // I 60 metri nel DXCC, nel Challenge e nel WAS: l'ARRL non li
                // accetta. Si vede solo su quei diplomi; vale per tutti e tre.
                Rectangle {
                    visible: count60.visible
                    implicitWidth: 1
                    implicitHeight: 20
                    color: Theme.borderSoft
                }
                ToggleSwitch {
                    id: count60
                    visible: ["dxcc", "challenge", "was"].indexOf(root.awardId) >= 0
                    text: decolog.awardCount60m ? qsTr("60 m · personal") : qsTr("60 m · official")
                    checked: decolog.awardCount60m
                    onToggled: decolog.awardCount60m = checked
                    HoverHandler { id: count60Hover }
                    ToolTip.visible: count60Hover.hovered
                    ToolTip.text: qsTr("The official ARRL count excludes 60 m. Enable it only for a personal count.")
                }
                Text {
                    Layout.fillWidth: true
                    elide: Text.ElideRight
                    text: parent.credits.custom ? qsTr("chosen by you")
                        : parent.credits.official.length ? qsTr("the rules of the award")
                        : qsTr("the general choice above")
                    color: Theme.textSecondary
                    font.pixelSize: 11
                    font.italic: true
                }
                GlassButton {
                    visible: parent.credits.custom
                    text: qsTr("Back to the rules")
                    onClicked: decolog.resetAwardCredits(root.awardId)
                }
            }

            GridSquareMap {
                visible: root.mapView
                Layout.fillWidth: true
                Layout.fillHeight: true
                grids: root.grids
            }

            Flickable {
                id: awardTableHorizontal
                visible: !root.mapView
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumWidth: 0
                clip: true
                contentWidth: Math.max(width, 550 + root.bands.length * 108)
                contentHeight: height
                flickableDirection: Flickable.HorizontalFlick
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.horizontal: ScrollBar { policy: awardTableHorizontal.contentWidth > awardTableHorizontal.width ? ScrollBar.AlwaysOn : ScrollBar.AlwaysOff }
                ColumnLayout {
                width: awardTableHorizontal.contentWidth
                height: awardTableHorizontal.height - (awardTableHorizontal.contentWidth > awardTableHorizontal.width ? 12 : 0)
                spacing: 0
            // Intestazione della tabella.
            Rectangle {
                visible: !root.mapView
                Layout.fillWidth: true
                implicitHeight: Theme.rowHeight
                color: Theme.panelHeader
                radius: 4
                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 10
                    anchors.rightMargin: 10
                    spacing: 8
                    component Head: Text {
                        color: Theme.secondaryColor
                        font.family: Theme.monoFamily
                        font.pixelSize: Theme.fontSize
                        font.bold: true
                    }
                    Head {
                        Layout.preferredWidth: 80
                        text: root.entityAward ? qsTr("Prefix")
                            : root.awardId === "was" ? qsTr("State")
                            : root.awardId === "waz" ? qsTr("Zone")
                            : root.awardId === "jcc" || root.awardId === "jcg" ? qsTr("JARL number")
                            : qsTr("Key")
                    }
                    Head { Layout.preferredWidth: 252; text: qsTr("Name / first QSO") }
                    Repeater {
                        model: root.bands
                        Head {
                            required property string modelData
                            Layout.preferredWidth: 100
                            horizontalAlignment: Text.AlignHCenter
                            text: modelData
                        }
                    }
                    Head { Layout.preferredWidth: 40; horizontalAlignment: Text.AlignRight; text: "QSO" }
                    Head { Layout.preferredWidth: 90; text: qsTr("Last") }
                }
            }

            ListView {
                id: table
                visible: !root.mapView
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                model: root.items
                ScrollBar.vertical: ScrollBar {}
                boundsBehavior: Flickable.StopAtBounds

                delegate: Rectangle {
                    id: line
                    required property var modelData
                    required property int index
                    function bandCell(band) { const i = root.bands.indexOf(band); return i >= 0 ? bandCells.itemAt(i) : null }
                    width: ListView.view.width
                    height: Theme.rowHeight
                    color: lineArea.containsMouse ? Theme.glassOverlay : "transparent"
                    Rectangle { anchors { left: parent.left; right: parent.right; bottom: parent.bottom } height: 1; color: Theme.borderSoft }

                    MouseArea {
                        id: lineArea
                        anchors.fill: parent
                        hoverEnabled: true
                        onClicked: if (!line.modelData.missing) root.showEntityQsos(line.modelData.key, line.modelData.name)
                    }

                    RowLayout {
                        z: 1
                        anchors.fill: parent
                        anchors.leftMargin: 10
                        anchors.rightMargin: 10
                        spacing: 8
                        Text {
                            Layout.preferredWidth: 80
                            text: root.entityAward ? (line.modelData.prefix || "—") : line.modelData.key
                            color: line.modelData.confirmed ? Theme.accentColor : Theme.textPrimary
                            font.family: Theme.monoFamily
                            font.pixelSize: Theme.fontSize
                            font.bold: true
                        }
                        CheckBox {
                            Layout.preferredWidth: 28
                            checked: root.selectedQsoIds.indexOf(line.modelData.firstQsoId) >= 0
                            enabled: line.modelData.firstQsoId > 0
                            onToggled: root.toggleQso(line.modelData.firstQsoId)
                        }
                        Text {
                            Layout.preferredWidth: 216
                            elide: Text.ElideRight
                            textFormat: Text.StyledText
                            text: (line.modelData.name.length ? line.modelData.name + "  " : "")
                                  + "<font color=\"" + Theme.textSecondary + "\">"
                                  + (line.modelData.missing ? "· " + qsTr("never worked") : line.modelData.firstCall + " · " + line.modelData.first)
                                  + "</font>"
                            color: line.modelData.missing ? Theme.textSecondary : Theme.textPrimary
                            font.pixelSize: Theme.fontSize
                        }
                        Repeater {
                            id: bandCells
                            model: root.bands
                            Item {
                                required property string modelData
                                readonly property bool conf: line.modelData.bandsConfirmed.indexOf(modelData) >= 0
                                readonly property bool work: line.modelData.bandsWorked.indexOf(modelData) >= 0
                                readonly property string call: (line.modelData.bandCalls || {})[modelData] || ""
                                function openQsos() { if (work) root.showEntityQsos(line.modelData.key, line.modelData.name, modelData) }
                                Layout.preferredWidth: 100
                                Layout.fillHeight: true
                                Text {
                                    anchors.fill: parent
                                    verticalAlignment: Text.AlignVCenter
                                    horizontalAlignment: Text.AlignHCenter
                                    elide: Text.ElideRight
                                    text: parent.call ? parent.call : parent.conf ? "●" : parent.work ? "○" : "·"
                                    color: parent.conf ? Theme.accentColor : parent.work ? Theme.warningColor : Theme.borderSoft
                                    font.pixelSize: Theme.fontSize
                                    font.underline: parent.work
                                }
                                MouseArea {
                                    anchors.fill: parent
                                    enabled: parent.work
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: parent.openQsos()
                                    ToolTip.visible: containsMouse
                                    ToolTip.text: parent.call + " · " + parent.modelData + " · " + (parent.conf ? qsTr("Confirmed") : qsTr("Worked"))
                                }
                            }
                        }
                        Text {
                            Layout.preferredWidth: 40
                            horizontalAlignment: Text.AlignRight
                            text: line.modelData.missing ? "" : line.modelData.qsoCount
                            color: Theme.textSecondary
                            font.family: Theme.monoFamily
                            font.pixelSize: Theme.fontSize
                        }
                        Text {
                            Layout.preferredWidth: 90
                            text: line.modelData.last
                            color: Theme.textSecondary
                            font.family: Theme.monoFamily
                            font.pixelSize: Theme.fontSize
                        }
                    }
                }

                Text {
                    anchors.centerIn: parent
                    visible: table.count === 0
                    width: parent.width - 40
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                    text: root.effectiveView === "missing" && root.search.length === 0 ? qsTr("Everything worked. Well done.")
                        : root.search.length || root.effectiveView !== "all" ? qsTr("Nothing matches.")
                        : root.awardId === "was" ? qsTr("No QSO with a US state (STATE field) in the log.")
                        : root.awardId === "jcc" || root.awardId === "jcg"
                          ? qsTr("No QSO with a JARL number (CNTY field) in the log. The callbook fills it in when it knows it, otherwise it goes in by hand in the QSO card.")
                        : qsTr("No QSO counts for this award with the current filters.")
                    color: Theme.textSecondary
                }
            }

            Rectangle {
                visible: !root.mapView && root.bands.length > 0
                Layout.fillWidth: true
                implicitHeight: Theme.rowHeight + 4
                color: Theme.panelHeader
                radius: 4
                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 10
                    anchors.rightMargin: 10
                    spacing: 8
                    Text {
                        Layout.preferredWidth: 80
                        text: qsTr("Per band")
                        color: Theme.secondaryColor
                        font.family: Theme.monoFamily
                        font.pixelSize: Theme.fontSize
                        font.bold: true
                    }
                    Text {
                        Layout.preferredWidth: 252
                        text: qsTr("worked / confirmed")
                        color: Theme.textSecondary
                        font.pixelSize: 11
                    }
                    Repeater {
                        model: root.totals
                        Column {
                            required property var modelData
                            Layout.preferredWidth: 100
                            Text {
                                width: parent.width
                                horizontalAlignment: Text.AlignHCenter
                                text: modelData.worked
                                color: modelData.worked ? Theme.warningColor : Theme.textSecondary
                                font.family: Theme.monoFamily
                                font.pixelSize: 10
                            }
                            Text {
                                width: parent.width
                                horizontalAlignment: Text.AlignHCenter
                                text: modelData.confirmed
                                color: modelData.confirmed ? Theme.accentColor : Theme.textSecondary
                                font.family: Theme.monoFamily
                                font.pixelSize: 10
                                font.bold: true
                            }
                        }
                    }
                    Item { Layout.preferredWidth: 40 }
                    Item { Layout.preferredWidth: 90 }
                }
            }
                }
            }

            Text {
                Layout.fillWidth: true
                text: qsTr("Green: confirmed · amber: worked. Click a callsign to see the QSOs for that band; click the row for all bands.")
                wrapMode: Text.Wrap
                color: Theme.textSecondary
                font.pixelSize: 11
            }
        }
    }
}
