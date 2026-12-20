// DecoDXLog — scheda del QSO, lettura e modifica (mockup 1c).
//
// Si modifica una copia dei campi ADIF; "Save" la riscrive come nuova revisione
// e la versione di prima va nello storico, da cui si puo' rimettere in vigore.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import Decodium.UI

DialogFrame {
    id: root
    DxccPicker {
        id: detailDxccPicker
        callsign: String(root.field("CALL"))
        onEntitySelected: (entity) => {
            if (root.suggestedZoneDxcc && root.suggestedZoneDxcc !== Number(entity.dxcc)) {
                if (root.appliedZoneSuggestion.cq && String(root.field("CQZ")) === root.appliedZoneSuggestion.cq) root.setField("CQZ", "")
                if (root.appliedZoneSuggestion.itu && String(root.field("ITUZ")) === root.appliedZoneSuggestion.itu) root.setField("ITUZ", "")
                root.appliedZoneSuggestion = ({}); root.suggestedZoneDxcc = 0
            }
            root.setField("COUNTRY", entity.name)
            root.setField("DXCC", String(entity.dxcc))
            root.setField("CONT", entity.continent)
            if (entity.zoneSuggestion) {
                root.setField("CQZ", entity.zoneSuggestion.cqZone > 0 ? String(entity.zoneSuggestion.cqZone) : "")
                root.setField("ITUZ", entity.zoneSuggestion.ituZone > 0 ? String(entity.zoneSuggestion.ituZone) : "")
                root.appliedZoneSuggestion = {cq: String(root.field("CQZ")), itu: String(root.field("ITUZ"))}
                root.suggestedZoneDxcc = Number(entity.dxcc)
            }
        }
    }

    property var qsoId: 0
    property var appliedZoneSuggestion: ({})
    property int suggestedZoneDxcc: 0
    property var detail: ({})
    property var serialRepairReview: ({})
    DialogFrame {
        id: serialRepairDialog
        transientParent: root
        title: qsTr("Review contest serial association")
        width: 690; height: 360
        body: ColumnLayout {
            spacing: 12
            Text { Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.warningColor
                text:qsTr("Verify this association against your contest records. The request will be linked to this QSO; the QSO and serial will not be changed. Other conflicts can still prevent the repair.") }
            Text { Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.textPrimary
                text:qsTr("QSO %1 · serial %2 · band %3 · event %4\nSession %5\nAuthority %6 · station %7\nRequest %8")
                    .arg(root.serialRepairReview.call || "—").arg(root.serialRepairReview.serial || "—").arg(root.serialRepairReview.band || "—")
                    .arg(root.serialRepairReview.event || "—").arg(root.serialRepairReview.session || "—").arg(root.serialRepairReview.authority || "—")
                    .arg(root.serialRepairReview.requester || "—").arg(root.serialRepairReview.requestId || "—") }
            Item { Layout.fillHeight:true }
            RowLayout { Item { Layout.fillWidth:true }
                GlassButton { text:qsTr("Cancel"); onClicked:serialRepairDialog.close() }
                GlassButton { id:serialRepairConfirm; text:qsTr("Restore association"); onClicked: {
                    const error=decolog.restoreReviewedBandSerial(root.serialRepairReview)
                    serialRepairDialog.close()
                    if (error) errorText.text=error
                    else root.reload()
                } }
            }
        }
    }
    function probeBandSerialRepair() {
        const visible=serialRepairButton.visible
        serialRepairButton.clicked()
        const opened=serialRepairDialog.visible
        const review=root.serialRepairReview
        const stale=Object.assign({}, review, {serial:Number(review.serial)+1})
        const rejected=decolog.restoreReviewedBandSerial(stale)
        serialRepairConfirm.clicked()
        Qt.callLater(function() {
            const pos=errorText.mapToItem(root.contentItem,0,0), footer=detailFooter.mapToItem(root.contentItem,0,0)
            console.warn("PROBE band serial repair " + JSON.stringify({visible:visible,opened:opened,serial:review.serial,band:review.band,event:review.event,rejected:rejected,error:errorText.text,grant:root.detail.bandSerialGrant,errorWidth:errorText.width,errorHeight:errorText.height,errorImplicitHeight:errorText.implicitHeight,errorX:pos.x,errorY:pos.y,footerY:footer.y,viewportWidth:root.contentItem.width}))
        })
    }
    function probeBandSerialNotice() {
        const notice=bandGrantNotice.mapToItem(root.contentItem,0,0), footer=detailFooter.mapToItem(root.contentItem,0,0)
        return {visible:bandGrantNotice.visible, text:bandGrantNotice.text, width:bandGrantNotice.width, height:bandGrantNotice.height,
                noticeY:notice.y,footerY:footer.y,footerHeight:detailFooter.height,viewport:root.contentItem.height}
    }
    property var fields: ({})
    property var touchedFields: ({})
    property int formRev: 0
    property bool edited: false
    property bool recalculationApplied: false
    property bool activationReviewApplied: false
    property string activationReviewToken: ""
    property string detailLogPath: ""
    // Cresce a ogni tasto scritto in un campo: chi guarda cosa e' cambiato lo rilegge.
    property int editRev: 0
    property int currentTab: 0
    property var profileId: 0
    property var enrichments: []
    function latestEnrichmentIndex(field) {
        for (let i = enrichments.length - 1; i >= 0; --i)
            if (enrichments[i].field === field) return i
        return -1
    }
    function probeStateProvenance() { provenanceProbeTimer.restart() }
    Timer {
        id: provenanceProbeTimer
        interval: 1000
        onTriggered: {
        qslSideScroll.contentItem.contentY = Math.max(0, qslSideScroll.contentHeight - qslSideScroll.availableHeight)
        const idx = latestEnrichmentIndex("STATE")
        const item = idx >= 0 ? provenanceRepeater.itemAt(idx) : null
        console.warn("PROBE provenance scroll=" + (qslSideScroll.contentHeight > qslSideScroll.availableHeight)
                     + " stateButton=" + (!!item && item.probeConfirmVisible()))
        if (item && item.probeConfirmVisible()) provenanceClickTimer.restart()
        }
    }
    Timer {
        id: provenanceClickTimer
        interval: 300
        onTriggered: {
            const item = provenanceRepeater.itemAt(root.latestEnrichmentIndex("STATE"))
            if (!item) return
            const button = item.probeConfirmButton()
            const at = button.mapToItem(null, button.width / 2, button.height / 2)
            decolog.testPointer(button.Window.window, "press", at.x, at.y)
            decolog.testPointer(button.Window.window, "release", at.x, at.y)
            console.warn("PROBE provenance confirmed=" + (root.enrichments.filter(e => e.field === "STATE").slice(-1)[0] || {}).kind)
        }
    }
    property var attachments: []
    property var managerSuggestion: ({})
    property var conflictChoices: ({})
    function probeAmbiguousFields() {
        root.setField("COMMENT", "probe")
        root.currentTab=3
        Qt.callLater(() => {
            const row=conflictList.itemAtIndex(0)
            console.warn("PROBE ambiguous warning=" + integrityWarning.visible + " save=" + detailSave.enabled + " export=" + detailExport.enabled + " history=" + repairHistoryButton.enabled + " variants=" + JSON.stringify(root.detail.ambiguousFields || []) + " rendered=" + (row ? row.probeText : "none"))
            console.warn("PROBE repeated extra warning=" + repeatedExtraWarning.visible + " repair=" + resolveConflictButton.visible)
        })
    }
    function probeResolveAmbiguous() {
        root.currentTab=3
        Qt.callLater(() => {
            const row=conflictList.itemAtIndex(0)
            const before=resolveConflictButton.enabled
            if (row) row.probeSelect(0)
            const withoutConfirm=resolveConflictButton.enabled
            conflictConfirm.checked=true
            const ready=resolveConflictButton.enabled
            resolveConflictButton.clicked()
            console.warn("PROBE repair before=" + before + " withoutConfirm=" + withoutConfirm + " ready=" + ready + " ambiguous=" + !!root.detail.ambiguousExtra + " error=" + errorText.text)
        })
    }
    function probeResolveMultiple() {
        root.currentTab=3
        Qt.callLater(() => {
            const first=conflictList.itemAtIndex(0), second=conflictList.itemAtIndex(1)
            conflictConfirm.checked=true
            if (first) first.probeSelect(0)
            const partial=resolveConflictButton.enabled
            if (second) second.probeSelect(1)
            const complete=resolveConflictButton.enabled
            if (complete) resolveConflictButton.clicked()
            console.warn("PROBE multiple first=" + !!first + " second=" + !!second + " partial=" + partial + " complete=" + complete + " ambiguous=" + !!root.detail.ambiguousExtra + " error=" + errorText.text)
        })
    }
    function probeStaleRepair() {
        root.currentTab=3
        Qt.callLater(() => {
            const row=conflictList.itemAtIndex(0)
            if (row) row.probeSelect(0)
            conflictConfirm.checked=true
            console.warn("PROBE stale repair ready=" + resolveConflictButton.enabled)
            staleRepairTimer.start()
        })
    }
    function probeStaleCustomEdit() {
        setField("COMMENT", "stale draft")
        console.warn("PROBE custom edit ready=" + edited)
        staleCustomEditTimer.start()
    }
    function probeContestTransmitter() {
        root.currentTab=3
        Qt.callLater(() => {
            const shown=contestTransmitterRow.visible, exchangeShown=contestReceivedExchange.visible
            if (shown) { contestTransmitter.currentIndex=2; contestTransmitter.activated(2); if (exchangeShown) { contestReceivedExchange.text="05 MA"; contestReceivedExchange.applyText() } root.save() }
            console.warn("PROBE contest transmitter visible=" + shown + " exchangeVisible=" + exchangeShown + " error=" + errorText.text + " value=" + root.field("APP_DECOLOG_CONTEST_TX_ID"))
        })
    }
    function probeClearContestExchange() {
        root.currentTab=3
        Qt.callLater(() => { contestReceivedExchange.text=""; contestReceivedExchange.applyText(); root.save(); console.warn("PROBE contest exchange clear error=" + errorText.text) })
    }
    function probeConcurrentQsl() {
        setField("EQSL_QSL_RCVD", "N")
        console.warn("PROBE qsl edit ready=" + edited)
        concurrentQslTimer.start()
    }
    Timer {
        id: concurrentQslTimer; interval: 100; repeat: true; property int tries: 0
        onTriggered: {
            const current=decolog.qsoDetail(root.qsoId)
            if (String((current.fields || {}).EQSL_QSL_RCVD || "") !== "Y" && ++tries<70) return
            stop(); root.save()
            console.warn("PROBE qsl edit rejected=" + (errorText.text.length>0) + " error=" + errorText.text)
        }
    }
    Timer {
        id: staleCustomEditTimer; interval: 100; repeat: true; property int tries: 0
        onTriggered: {
            const current=decolog.qsoDetail(root.qsoId)
            if (current.revision === root.detail.revision && ++tries<70) return
            stop(); root.save()
            console.warn("PROBE custom edit rejected=" + (errorText.text.length>0) + " error=" + errorText.text)
        }
    }
    Timer {
        id: staleRepairTimer; interval: 100; repeat: true; property int tries: 0
        onTriggered: {
            const current=decolog.qsoDetail(root.qsoId)
            if (current.ambiguousRaw === root.detail.ambiguousRaw && ++tries<70) return
            stop(); resolveConflictButton.clicked()
            console.warn("PROBE stale repair rejected=" + (errorText.text.length>0) + " stillAmbiguous=" + !!root.detail.ambiguousExtra)
        }
    }
    function probeExtraRepairHistory() {
        root.currentTab=4; repairHistory.open()
        Qt.callLater(() => console.warn("PROBE repair history visible=" + repairHistory.visible + " count=" + (root.detail.extraRepairs || []).length + " text=" + repairHistoryText.text))
    }
    DialogFrame {
        id: repairHistory
        title: qsTr("ADIF repair history")
        transientParent: root
        width: 720; height: 560
        body: ColumnLayout {
            Text { Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.textSecondary; text: qsTr("Most recent 20 repairs. Original values are kept for review; this view does not restore them.") }
            StyledComboBox {
                id: repairHistoryIndex; Layout.fillWidth: true
                model: (root.detail.extraRepairs || []).map(r => qsTr("Revision %1 · %2").arg(r.revision).arg(r.recordedAt))
            }
            ScrollView {
                Layout.fillWidth: true; Layout.fillHeight: true; clip: true
                TextArea {
                    id: repairHistoryText; readOnly: true; textFormat: TextEdit.PlainText; wrapMode: TextEdit.Wrap
                    color: Theme.textPrimary; selectByMouse: true
                    readonly property var entry: (root.detail.extraRepairs || [])[repairHistoryIndex.currentIndex] || ({})
                    text: qsTr("Original:") + "\n" + (entry.original || "") + (entry.originalTruncated ? "\n" + qsTr("(truncated)") : "")
                          + "\n\n" + qsTr("Kept keys:") + "\n" + (entry.choices || "") + (entry.choicesTruncated ? "\n" + qsTr("(truncated)") : "")
                          + "\n\n" + qsTr("After repair:") + "\n" + (entry.resolved || "") + (entry.resolvedTruncated ? "\n" + qsTr("(truncated)") : "")
                }
            }
            GlassButton { text: qsTr("Close"); onClicked: repairHistory.close() }
        }
    }
    QslOcrDialog { id: qslOcrDialog; onAcquired: root.attachments = decolog.qsoDetail(root.qsoId).attachments || [] }
    QslOcrHistoryDialog { id: qslOcrHistory; onHistoryChanged: root.attachments = decolog.qsoDetail(root.qsoId).attachments || [] }
    function probeOcr(url, match, acquire, filtered, similar, selection) { qslOcrDialog.open(); qslOcrDialog.probe(url, match, acquire, filtered, similar, selection) }
    function probeOcrReset(url) { qslOcrDialog.probeCallReset=1; probeOcr(url) }
    function probeOcrHistory() { qslOcrHistory.openFor(root.qsoId, true) }
    function probeOcrReview() { qslOcrHistory.openFor(root.qsoId, false, true) }
    function probeOcrRevisions() { qslOcrHistory.openFor(root.qsoId, false, false, true) }
    function showOcrHistory() { qslOcrHistory.openFor(root.qsoId, false) }
    function openActivationReview() {
        activationReview.keys = ["MY_POTA_REF", "MY_SOTA_REF", "MY_WWFF_REF", "MY_IOTA", "MY_GRIDSQUARE", "STATION_CALLSIGN", "OPERATOR"]
        activationReview.values = activationReview.keys.map(k => String(root.field(k)))
        removeActivationLink.checked = false
        activationReview.selectedUuid = ""
        activationReview.selectedToken = ""
        activationReview.cursors = [0]; activationReview.page = 0; activationReview.loadSessions()
        activationReview.open()
    }
    function probeActivationReview() {
        console.warn("PROBE activation review shown " + activationWarning.visible)
        root.openActivationReview(); activationReview.close()
        console.warn("PROBE activation review cancel " + root.field("APP_DECOLOG_ACTIVATION_REVIEW"))
        root.openActivationReview(); activationReview.values = ["IT-0002", "", "", "", "JM76", "", ""]
        activationReview.applyDraft(); decolog.editQsoField(root.qsoId,"comment","concurrent review edit"); root.save()
        console.warn("PROBE activation review stale " + (errorText.text.length > 0 && decolog.qsoDetail(root.qsoId).fields.APP_DECOLOG_ACTIVATION_REVIEW === "PERIOD_UNCERTAIN"))
        root.reload(); root.openActivationReview(); activationReview.values = ["IT-0002", "", "", "", "JM76", "", ""]
        removeActivationLink.checked = true
        activationReview.applyDraft(); root.save()
        console.warn("PROBE activation review saved " + (root.field("APP_DECOLOG_ACTIVATION_REVIEW") === "" && root.field("MY_POTA_REF") === "IT-0002" && !errorText.text))
    }
    function probeResolveUncertainActivation() {
        root.openActivationReview(); activationReview.applyDraft(); root.save()
        return root.field("APP_DECOLOG_ACTIVATION_REVIEW") === "" && !errorText.text
    }
    function probeActivationAssignment() {
        root.openActivationReview()
        console.warn("PROBE activation assignment sessions " + activationReview.sessionRows.length)
        if (activationReview.sessionRows.length > 1) sessionChoice.activated(1)
        activationHistory.start(); console.warn("PROBE activation history rows " + activationHistory.rows.length + " reference=" + (activationHistory.rows.length ? activationHistory.rows[0].reference : "")); activationHistory.close()
        activationReview.values = ["IT-0002", "", "", "", "JM76", "", ""]
        activationReview.applyDraft(); root.save()
        console.warn("PROBE activation assignment saved " + (root.field("APP_DECOLOG_ACTIVATION_UUID") === "tracked-session" && !errorText.text))
    }
    function probeActivationPagination() {
        root.openActivationReview()
        console.warn("PROBE activation page first " + activationReview.sessionRows.length + " next=" + activationNextPage.enabled)
        activationNextPage.clicked()
        console.warn("PROBE activation page second " + activationReview.sessionRows.length + " next=" + activationNextPage.enabled)
        sessionChoice.activated(activationReview.sessionRows.length-1)
        activationPreviousPage.clicked()
        console.warn("PROBE activation page retained " + activationReview.selectedUuid + " page=" + activationReview.page)
        activationReview.applyDraft(); root.save()
        console.warn("PROBE activation page saved " + root.field("APP_DECOLOG_ACTIVATION_UUID") + " error=" + errorText.text)
    }
    function probeActivationHistoryPages(capture) {
        root.openActivationReview(); sessionChoice.activated(1); activationHistory.start()
        console.warn("PROBE activation events first " + activationHistory.rows.length + " next=" + activationHistoryNext.enabled)
        activationHistoryNext.clicked()
        console.warn("PROBE activation events second " + activationHistory.rows.length + " next=" + activationHistoryNext.enabled)
        activationHistoryPrevious.clicked()
        console.warn("PROBE activation events back " + activationHistory.rows.length + " first=" + (activationHistory.rows[0] || {}).reference)
        if (capture) Qt.callLater(function() { activationHistory.contentItem.grabToImage(function(image) { console.warn("PROBE activation history image " + image.saveToFile(capture)) }) })
    }

    title: qsTr("QSO detail")
    dotColor: Theme.primaryColor
    info: detail.uuid ? "#" + qsoId + " · rev " + detail.revision + " · " + detail.uuid.substring(0, 6) + "…"
                        + detail.uuid.slice(-2) : ""
    dialogKey: "qso"
    width: 820
    height: 700

    // Campi ADIF degli stati QSL per servizio: [inviato, data, ricevuto, data].
    readonly property var qslFields: ({
        lotw: ["LOTW_QSL_SENT", "LOTW_QSLSDATE", "LOTW_QSL_RCVD", "LOTW_QSLRDATE"],
        qrz: ["QRZCOM_QSO_UPLOAD_STATUS", "QRZCOM_QSO_UPLOAD_DATE", "QRZCOM_QSO_DOWNLOAD_STATUS", "QRZCOM_QSO_DOWNLOAD_DATE"],
        clublog: ["CLUBLOG_QSO_UPLOAD_STATUS", "CLUBLOG_QSO_UPLOAD_DATE", "", ""],
        eqsl: ["EQSL_QSL_SENT", "EQSL_QSLSDATE", "EQSL_QSL_RCVD", "EQSL_QSLRDATE"],
        card: ["QSL_SENT", "QSLSDATE", "QSL_RCVD", "QSLRDATE"]
    })
    readonly property var derivedInspection: { root.formRev; root.editRev; return decolog.inspectDerivedQso(root.fields) }
    function probeDerivedEdit() {
        console.warn("PROBE derived before " + root.derivedInspection.state)
        root.setField("APP_A","6")
        Qt.callLater(function() {
            console.warn("PROBE derived editing " + root.derivedInspection.state + " " + derivedWarning.visible + " " + (root.derivedInspection.affected || []).join(","))
            root.save()
            console.warn("PROBE derived saved " + root.derivedInspection.state + " " + derivedWarning.visible + " " + errorText.text)
        })
    }
    function probeDerivedRestore() { console.warn("PROBE derived restored " + root.derivedInspection.state + " " + derivedWarning.visible + " " + (root.derivedInspection.affected || []).join(",")) }
    function probeDerivedUnknown() { console.warn("PROBE derived unknown " + root.derivedInspection.state + " warning=" + derivedWarning.visible + " review=" + derivedReviewButton.visible + " text=" + derivedWarning.text) }
    function previewDerived() {
        const result=decolog.previewDerivedQso(root.fields)
        if (result.error) { errorText.text=result.error; return }
        derivedPreview.data=result; derivedPreview.editRevision=root.editRev; derivedPreview.formRevision=root.formRev; derivedPreview.qso=root.qsoId
        errorText.text=""; derivedPreview.open()
    }
    function probeDerivedRecalculate() {
        root.previewDerived()
        console.warn("PROBE derived preview " + derivedPreview.visible + " " + JSON.stringify(derivedPreview.data.changes || []) + " db=" + decolog.qsoDetail(root.qsoId).fields.APP_B)
        derivedPreview.close(); console.warn("PROBE derived cancelled " + root.field("APP_B"))
        root.previewDerived(); root.setField("COMMENT","probe note"); applyDerivedPreview.clicked()
        console.warn("PROBE derived stale preview " + errorText.text + " " + root.field("APP_B"))
        root.previewDerived(); const edit=decolog.editQsoField(root.qsoId,"comment","external edit"); applyDerivedPreview.clicked()
        console.warn("PROBE derived changed QSO " + edit + " " + errorText.text + " " + root.field("APP_B")); root.reload()
        root.previewDerived(); applyDerivedPreview.clicked()
        console.warn("PROBE derived draft " + root.field("APP_B") + " " + root.field("APP_C") + " " + root.derivedInspection.state + " db=" + decolog.qsoDetail(root.qsoId).fields.APP_B)
        const late=decolog.editQsoField(root.qsoId,"comment","late edit"); root.save()
        console.warn("PROBE derived guarded save " + late + " " + errorText.text + " db=" + decolog.qsoDetail(root.qsoId).fields.APP_B)
        root.reload(); root.previewDerived(); applyDerivedPreview.clicked()
        root.save(); console.warn("PROBE derived recalculated " + root.derivedInspection.state + " " + root.field("APP_B") + " " + root.field("APP_C") + " " + errorText.text)
    }
    function probeDerivedPreview(path) {
        root.previewDerived(); console.warn("PROBE derived visual preview " + derivedPreview.visible + " " + (derivedPreview.data.changes || []).length)
        Qt.callLater(function() { derivedPreview.contentItem.grabToImage(function(image) { console.warn("PROBE derived image " + image.saveToFile(path)) }) })
    }

    function openFor(id) {
        qsoId = id
        currentTab = 0
        reload()
        open()
    }

    function reload() {
        root.appliedZoneSuggestion = ({}); root.suggestedZoneDxcc = 0
        let started = Date.now()
        detail = decolog.qsoDetail(qsoId)
        conflictChoices = ({})
        conflictConfirm.checked = false
        detailLogPath = decolog.currentLogInfo().path || ""
        recalculationApplied = false
        activationReviewApplied = false
        activationReviewToken = ""
        decolog.recordUiLatency("qso.detail.record", Date.now() - started)
        started = Date.now()
        fields = Object.assign({}, detail.fields || {})
        touchedFields = ({})
        profileId = detail.stationProfileId || 0
        enrichments = decolog.qsoEnrichments(qsoId)
        attachments = detail.attachments || []
        decolog.recordUiLatency("qso.detail.fields", Date.now() - started)
        started = Date.now()
        managerSuggestion = decolog.qslManagerSuggestion(qsoId)
        edited = false
        errorText.text = ""
        formRev++
        decolog.recordUiLatency("qso.detail.bindings", Date.now() - started)
    }

    function field(key) { return fields[key] !== undefined ? fields[key] : "" }
    function setField(key, value) {
        if (!key)
            return
        touchedFields[key] = true
        if (value === "" || value === undefined)
            delete fields[key]
        else
            fields[key] = value
        edited = true
        editRev++
    }
    // Il nominativo e' stato corretto, non ancora salvato.
    readonly property bool callChanged: {
        root.editRev; root.formRev
        return !!detail.fields && String(fields.CALL || "").trim().toUpperCase()
                                  !== String(detail.fields.CALL || "").trim().toUpperCase()
    }

    // Le date si leggono e si scrivono nella forma della lingua (in italiano
    // 25/09/2026); nel QSO restano ADIF, 20260925.
    function adifDate(d) { return d && d.length === 8 ? decolog.showDate(d) : d }
    function adifTime(t) { return t && t.length >= 4 ? t.substring(0, 2) + ":" + t.substring(2, 4) + (t.length === 6 ? ":" + t.substring(4, 6) : "") : t }
    function toAdifDate(s) {
        const iso = decolog.readDate(s)
        return iso.length > 0 ? iso.replace(/-/g, "") : s.replace(/[^0-9]/g, "")
    }
    function toAdifTime(s) { return s.replace(/:/g, "").trim() }

    function modeLabel() {
        const sub = field("SUBMODE")
        return sub.length ? sub : field("MODE")
    }

    function save() {
        // Un'ora di fine senza data di fine vale per lo stesso giorno.
        if (fields.TIME_OFF && !fields.QSO_DATE_OFF && fields.QSO_DATE)
            fields.QSO_DATE_OFF = fields.QSO_DATE
        const error = activationReviewToken
            ? decolog.saveQsoActivationGuarded(qsoId, fields, profileId, Object.keys(touchedFields), detail.uuid, detail.revision, detailLogPath, activationReviewToken, detail.fields || {})
            : decolog.saveQsoGuarded(qsoId, fields, profileId, Object.keys(touchedFields), detail.uuid, detail.revision, detailLogPath, detail.fields || {})
        errorText.text = error
        if (error.length === 0)
            reload()
    }

    FileDialog {
        id: exportOne
        title: qsTr("Export QSO as ADIF")
        fileMode: FileDialog.SaveFile
        defaultSuffix: "adi"
        nameFilters: [qsTr("ADIF files (*.adi)")]
        onAccepted: decolog.exportQsos([root.qsoId], selectedFile)
    }
    function probeCloudHistoryUi() {
        root.currentTab=4
        Qt.callLater(() => {
            console.warn("PROBE cloud history open enabled=" + cloudHistoryOpen.enabled)
            if (cloudHistoryOpen.enabled) { cloudHistoryOpen.clicked(); cloudHistoryProbeTimer.start() }
        })
    }
    Timer {
        id: cloudHistoryProbeTimer; interval: 600; repeat: true
        property int stage: 0
        onTriggered: {
            const result = cloudQsoHistory.result
            if (result.busy) return
            const rows = result.history || []
            if (stage === 0) {
                const row = cloudHistoryList.itemAtIndex(0)
                console.warn("PROBE cloud history first rows=" + rows.length + " more=" + !!result.more
                             + " visible=" + cloudQsoHistory.visible + " plain=" + (!!row && row.probePlain())
                             + " truncated=" + (!!row && row.probeTruncated()))
                if (!rows.length || !cloudHistoryNext.enabled) { stop(); return }
                stage=1; cloudHistoryNext.clicked()
            } else if (stage === 1) {
                const row = cloudHistoryList.itemAtIndex(0)
                console.warn("PROBE cloud history second rows=" + rows.length + " page=" + cloudQsoHistory.page
                             + " legacy=" + (!!row && row.probeUnknown()) + " previous=" + cloudHistoryPrevious.enabled)
                if (!cloudHistoryPrevious.enabled) { stop(); return }
                stage=2; cloudHistoryPrevious.clicked()
            } else {
                const row = cloudHistoryList.itemAtIndex(0)
                console.warn("PROBE cloud history returned rows=" + rows.length + " page=" + cloudQsoHistory.page
                             + " plain=" + (!!row && row.probePlain()) + " more=" + !!result.more)
                stop()
            }
        }
    }
    Popup {
        id: cloudQsoHistory
        anchors.centerIn: Overlay.overlay; modal: true; padding: 16; width: 740; height: 500
        property var cursors: [0]
        property int page: 0
        readonly property var result: decolog.cloud.qsoCloudHistory || ({})
        readonly property bool matches: result.uuid === root.detail.uuid
        function safeJson(value) {
            const text = JSON.stringify(value || {})
            return text.length > 4096 ? text.slice(0, 4096) + " … " + qsTr("(truncated)") : text
        }
        function load() { decolog.cloud.requestQsoCloudHistory(root.qsoId, cursors[page]) }
        function start() { cursors=[0]; page=0; open(); load() }
        background: Rectangle { color: Theme.panelColor; border.color: Theme.warningColor; radius: 6 }
        contentItem: ColumnLayout {
            Text { Layout.fillWidth: true; color: Theme.textPrimary; font.bold: true; text: qsTr("Cloud conflict history · read only") }
            Text { Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.textSecondary; text: qsTr("These are versions retained by the cloud server. They do not change the local QSO.") }
            Text { Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.warningColor
                text: cloudQsoHistory.result.error || (cloudQsoHistory.result.busy ? qsTr("Loading cloud history…") : (cloudQsoHistory.matches && !(cloudQsoHistory.result.history || []).length ? qsTr("No cloud conflict history for this QSO.") : "")) }
            ListView {
                id: cloudHistoryList
                Layout.fillWidth: true; Layout.fillHeight: true; clip: true; spacing: 6
                model: cloudQsoHistory.matches ? (cloudQsoHistory.result.history || []) : []
                ScrollBar.vertical: ScrollBar {}
                delegate: Rectangle {
                    required property var modelData
                    function probePlain() { return historyText.textFormat === Text.PlainText }
                    function probeTruncated() { return historyText.text.indexOf("(truncated)") >= 0 || historyText.text.indexOf("(troncato)") >= 0 }
                    function probeUnknown() { return modelData.deleted === null || modelData.deleted === undefined }
                    width: ListView.view.width - 12; height: historyText.implicitHeight + 16; radius: 4; color: Theme.bgMedium; border.color: Theme.borderSoft
                    Text {
                        id: historyText; anchors.fill: parent; anchors.margins: 8; wrapMode: Text.Wrap; textFormat: Text.PlainText; color: Theme.textPrimary; font.pixelSize: 11
                        text: qsTr("Revision %1 · %2 · deleted: %3").arg(modelData.revision).arg(modelData.recordedAt || "—")
                            .arg(modelData.deleted === null || modelData.deleted === undefined ? qsTr("unknown") : (modelData.deleted ? qsTr("yes") : qsTr("no")))
                            + "\n" + cloudQsoHistory.safeJson(modelData.fields) + "\n" + (modelData.metadata ? cloudQsoHistory.safeJson(modelData.metadata) : qsTr("Older history: metadata unavailable"))
                    }
                }
            }
            RowLayout {
                GlassButton { id: cloudHistoryPrevious; text: qsTr("Previous"); enabled: cloudQsoHistory.page > 0 && !cloudQsoHistory.result.busy; onClicked: { cloudQsoHistory.page--; cloudQsoHistory.load() } }
                Text { color: Theme.textSecondary; text: qsTr("Page %1").arg(cloudQsoHistory.page+1) }
                GlassButton { id: cloudHistoryNext; text: qsTr("Next"); enabled: cloudQsoHistory.matches && !!cloudQsoHistory.result.more && !cloudQsoHistory.result.busy; onClicked: {
                    const cursors=cloudQsoHistory.cursors.slice(); cursors[cloudQsoHistory.page+1]=cloudQsoHistory.result.nextAfterId
                    cloudQsoHistory.cursors=cursors; cloudQsoHistory.page++; cloudQsoHistory.load()
                } }
                Item { Layout.fillWidth: true }
                GlassButton { text: qsTr("Close"); onClicked: cloudQsoHistory.close() }
            }
        }
    }
    Popup {
        id: activationHistory
        anchors.centerIn: Overlay.overlay; modal: true; padding: 16; width: 700; height: 440
        property var rows: []
        property var cursors: [0]
        property int page: 0
        property bool hasMore: false
        property string failure: ""
        function start() { cursors=[0]; page=0; load(); open() }
        function load() {
            const result=decolog.activation.sessionReviewHistory(activationReview.selectedUuid,activationReview.selectedToken,cursors[page])
            rows=result.rows || []; hasMore=!!result.hasMore; failure=result.error || ""
        }
        background: Rectangle { color: Theme.panelColor; border.color: Theme.warningColor; radius: 6 }
        contentItem: ColumnLayout {
            Text { Layout.fillWidth: true; color: Theme.textPrimary; font.bold: true; text: qsTr("Recorded activation changes") }
            Text { Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.warningColor
                text: activationHistory.failure || qsTr("These are application-recorded changes, not proof of the physical site or operator. Profile IDs refer to the recorded selection, not historical profile contents. Long values may be shortened.") }
            ScrollView { id: activationHistoryScroll; Layout.fillWidth: true; Layout.fillHeight: true; clip: true; contentWidth: availableWidth
                ColumnLayout { width: activationHistoryScroll.availableWidth
                    Repeater { model: activationHistory.rows
                        Text { required property var modelData; Layout.fillWidth: true; Layout.preferredWidth: 1; Layout.maximumWidth: activationHistoryScroll.availableWidth; wrapMode: Text.Wrap; textFormat: Text.PlainText; color: Theme.textPrimary
                            text: modelData.valid ? qsTr("%1 · %2 · programme %3 · reference %4 · grid %5 · profile ID %6\nAdditional references: %7")
                                .arg(modelData.at || "—").arg(modelData.event || "—").arg(modelData.kind || "—").arg(modelData.reference || "—").arg(modelData.grid || "—").arg(modelData.profileId || "—").arg(modelData.programs || "—")
                                : qsTr("%1 · %2 · recorded state is invalid or too large to display").arg(modelData.at || "—").arg(modelData.event || "—") }
                    }
                }
            }
            RowLayout {
                GlassButton { id: activationHistoryPrevious; text: qsTr("Previous"); enabled: activationHistory.page > 0; onClicked: { activationHistory.page--; activationHistory.load() } }
                Text { color: Theme.textSecondary; text: qsTr("Page %1").arg(activationHistory.page+1) }
                GlassButton { id: activationHistoryNext; text: qsTr("Next"); enabled: activationHistory.hasMore && activationHistory.rows.length > 0; onClicked: {
                    const cursors=activationHistory.cursors.slice(); cursors[activationHistory.page+1]=activationHistory.rows[activationHistory.rows.length-1].id
                    activationHistory.cursors=cursors; activationHistory.page++; activationHistory.load()
                } }
                Item { Layout.fillWidth: true }
                GlassButton { text: qsTr("Close"); onClicked: activationHistory.close() }
            }
        }
    }
    Popup {
        id: activationReview
        anchors.centerIn: Overlay.overlay; modal: true; padding: 16; width: 700; height: 650
        property var keys: []
        property var values: []
        property var cursors: [0]
        property int page: 0
        property var sessionRows: []
        property bool hasNextPage: false
        property string selectedUuid: ""
        property string selectedToken: ""
        function loadSessions() {
            const runs = decolog.activation.closedRuns(cursors[page])
            hasNextPage = runs.length > 100
            const rows = [{label: qsTr("Keep the existing association"), uuid: ""}]
            if (page === 0 && decolog.activation.active && decolog.activation.state.sessionUuid)
                rows.push({label: qsTr("Active session: %1").arg(decolog.activation.title), uuid: String(decolog.activation.state.sessionUuid), summary: decolog.activation.sessionReviewSummary(decolog.activation.state.sessionUuid)})
            for (const run of runs.slice(0,100)) rows.push({label: (run.title || run.uuid) + " · " + run.startedAt + " → " + run.endedAt, uuid: String(run.uuid), summary: run.reviewSummary, rowid: run.rowid})
            sessionRows = rows; sessionChoice.currentIndex = 0
        }
        background: Rectangle { color: Theme.panelColor; border.color: Theme.warningColor; radius: 6 }
        function applyDraft() {
            if (!removeActivationLink.checked && selectedUuid && !selectedToken) { errorText.text=qsTr("The session could not be checked; reload and review it before saving."); return }
            for (let i=0; i<keys.length; ++i) root.setField(keys[i], String(values[i]).trim().toUpperCase())
            if (removeActivationLink.checked) root.setField("APP_DECOLOG_ACTIVATION_UUID", "")
            else if (selectedUuid) root.setField("APP_DECOLOG_ACTIVATION_UUID", selectedUuid)
            root.setField("APP_DECOLOG_ACTIVATION_REVIEW", "")
            root.setField("APP_DECOLOG_ACTIVATION_REVIEWED_AT", new Date().toISOString())
            root.activationReviewToken = !removeActivationLink.checked && selectedUuid ? selectedToken : ""
            root.activationReviewApplied=true; root.formRev++; close()
        }
        contentItem: ColumnLayout {
            spacing: 7
            Text { Layout.fillWidth: true; color: Theme.textPrimary; font.bold: true; text: qsTr("Review recovered activation") }
            Text { Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.warningColor
                text: qsTr("The QSO overlaps an uncertain activation period. Check the original records and enter only known values. Review any existing session association below. Applying changes the draft; save the QSO separately.") }
            Text { Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.textPrimary
                text: qsTr("Existing session identifier: %1").arg(root.field("APP_DECOLOG_ACTIVATION_UUID") || "—") }
            CheckBox { id: removeActivationLink; visible: !!root.field("APP_DECOLOG_ACTIVATION_UUID"); text: qsTr("Remove this session association") }
            Text { Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.warningColor; text: qsTr("Optional: choose a recorded session only after checking its dates and your records. Selection does not prove the QSO belongs to it.") }
            ComboBox { id: sessionChoice; Layout.fillWidth: true; model: activationReview.sessionRows; textRole: "label"
                onActivated: {
                    const row=activationReview.sessionRows[index]; activationReview.selectedUuid=row.uuid; activationReview.selectedToken=""
                    if (row.uuid) {
                        removeActivationLink.checked=false
                        const current=decolog.activation.sessionReviewTokens(row.uuid)
                        if (row.summary && current.summary === row.summary) activationReview.selectedToken=current.token || ""
                        else errorText.text=qsTr("The session could not be checked; reload and review it before saving.")
                    }
                } }
            Text { Layout.fillWidth: true; visible: !!activationReview.selectedUuid && !activationReview.selectedToken; wrapMode: Text.Wrap; color: Theme.warningColor
                text: qsTr("The session could not be checked; reload and review it before saving.") }
            GlassButton { text: qsTr("Review recorded changes…"); enabled: !!activationReview.selectedToken; onClicked: activationHistory.start() }
            RowLayout {
                GlassButton { id: activationPreviousPage; text: qsTr("Previous sessions"); enabled: activationReview.page > 0; onClicked: { activationReview.page--; activationReview.loadSessions() } }
                Text { text: qsTr("Page %1").arg(activationReview.page + 1); color: Theme.textSecondary }
                GlassButton { id: activationNextPage; text: qsTr("Next sessions"); enabled: activationReview.hasNextPage; onClicked: {
                    const rows=activationReview.sessionRows; const cursors=activationReview.cursors.slice(); cursors[activationReview.page+1]=rows[rows.length-1].rowid
                    activationReview.cursors=cursors; activationReview.page++; activationReview.loadSessions()
                } }
                Text { Layout.fillWidth: true; elide: Text.ElideMiddle; color: Theme.textSecondary; text: activationReview.selectedUuid ? qsTr("Selected: %1").arg(activationReview.selectedUuid) : "" }
            }
            GridLayout {
                columns: 2; Layout.fillWidth: true
                Repeater {
                    model: [qsTr("My POTA reference"), qsTr("My SOTA reference"), qsTr("My WWFF reference"), qsTr("My IOTA reference"), qsTr("My grid"), qsTr("Station call"), qsTr("Operator")]
                    delegate: RowLayout {
                        required property string modelData; required property int index
                        Layout.fillWidth: true
                        Text { Layout.preferredWidth: 135; text: modelData; color: Theme.textPrimary; wrapMode: Text.Wrap }
                        TextField { Layout.fillWidth: true; text: activationReview.values[index] || ""; onTextEdited: { let a=activationReview.values.slice(); a[index]=text; activationReview.values=a } }
                    }
                }
            }
            Item { Layout.fillHeight: true }
            RowLayout { Layout.alignment: Qt.AlignRight
                GlassButton { text: qsTr("Cancel"); onClicked: activationReview.close() }
                GlassButton { text: qsTr("Apply reviewed values"); onClicked: activationReview.applyDraft() }
            }
        }
    }
    Popup {
        id:derivedPreview; anchors.centerIn:Overlay.overlay; modal:true; padding:16; width:620; height:420
        property var data:({}); property int editRevision:0; property int formRevision:0; property var qso:0
        background:Rectangle { color:Theme.panelColor; border.color:Theme.warningColor; radius:6 }
        contentItem:ColumnLayout {
            spacing:8
            Text { Layout.fillWidth:true; color:Theme.textPrimary; font.bold:true; text:qsTr("Review derived values") }
            Text { Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.warningColor
                text:qsTr("Uses the formulas and numeric locale recorded with this QSO (%1). Review the proposed values; applying changes the draft only. Save the QSO separately.").arg(derivedPreview.data.inputLocale || "") }
            ScrollView {
                Layout.fillWidth:true; Layout.fillHeight:true; clip:true
                ColumnLayout {
                    width:parent.width
                    Repeater {
                        model:derivedPreview.data.changes || []
                        Text { required property var modelData; Layout.fillWidth:true; wrapMode:Text.Wrap; textFormat:Text.PlainText; color:Theme.textPrimary
                            text:modelData.field + ": " + (modelData.before || "—") + " → " + modelData.after + "\n" + modelData.formula }
                    }
                }
            }
            RowLayout { Layout.alignment:Qt.AlignRight
                GlassButton { text:qsTr("Cancel"); onClicked:derivedPreview.close() }
                GlassButton { id:applyDerivedPreview; text:qsTr("Apply to draft"); onClicked:{
                    const live=decolog.qsoDetail(root.qsoId)
                    if (derivedPreview.qso!==root.qsoId || derivedPreview.editRevision!==root.editRev || derivedPreview.formRevision!==root.formRev || !live.uuid || live.uuid!==root.detail.uuid || live.revision!==root.detail.revision || decolog.currentLogInfo().path!==root.detailLogPath) {
                        derivedPreview.close(); errorText.text=qsTr("The QSO or draft changed; review the calculation again."); return
                    }
                    const values=derivedPreview.data.values || ({})
                    for (const key of Object.keys(values)) root.setField(key,String(values[key]))
                    root.setField("APP_DECOLOG_DERIVED_V1",String(derivedPreview.data.trace)); root.recalculationApplied=true; root.formRev++; derivedPreview.close()
                } }
            }
        }
    }

    function probeAttachmentImport(file) {
        const error = decolog.importQslAttachment([root.qsoId], file)
        errorText.text = error
        if (!error.length) root.reload()
        console.warn("PROBE qslAttachment error=" + errorText.text)
    }
    FileDialog {
        id: attachmentPicker
        title: qsTr("Import received QSL scan or image")
        fileMode: FileDialog.OpenFile
        nameFilters: [qsTr("Images and documents (*.png *.jpg *.jpeg *.webp *.pdf)"), qsTr("All files (*)")]
        onAccepted: {
            const error = decolog.importQslAttachment([root.qsoId], selectedFile)
            errorText.text = error
            if (!error.length)
                root.reload()
        }
    }

    Popup {
        id: confirmDelete
        anchors.centerIn: Overlay.overlay
        modal: true
        padding: 14
        background: Rectangle { color: Theme.panelColor; border.color: Theme.errorColor; radius: 6 }
        ColumnLayout {
            spacing: 10
            Text {
                text: qsTr("Delete %1? The QSO stays in the history and can be recovered.").arg(root.field("CALL"))
                color: Theme.textPrimary
                font.pixelSize: 13
            }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                GlassButton { text: qsTr("Cancel"); onClicked: confirmDelete.close() }
                GlassButton {
                    text: qsTr("Delete")
                    tone: Theme.errorColor
                    filled: true
                    onClicked: {
                        confirmDelete.close()
                        if (decolog.deleteQso(root.qsoId))
                            root.close()
                    }
                }
            }
        }
    }

    // Un campo ADIF con etichetta. `transform` e `untransform` convertono fra il
    // formato ADIF e quello mostrato (date e ore).
    component AdifInput: LabeledField {
        id: input
        property string key: ""
        property bool mono: true
        property bool upper: false
        property var display: (v) => v
        property var store: (v) => v
        property color accent: Theme.primaryColor
        property bool highlight: false
        Layout.fillWidth: true
        StyledTextField {
            Layout.fillWidth: true
            mono: input.mono
            uppercase: input.upper
            accentBorder: input.accent
            font.bold: input.highlight
            color: input.highlight ? input.accent : Theme.textPrimary
            text: { root.formRev; return input.display(root.field(input.key)) }
            onTextEdited: root.setField(input.key, input.store(input.upper ? text.toUpperCase() : text))
            background: Rectangle {
                radius: 4
                color: Theme.bgMedium
                border.width: 1
                border.color: parent.activeFocus || input.highlight ? input.accent : Theme.glassBorder
            }
        }
    }

    body: ColumnLayout {
        spacing: 0
        RowLayout {
            Layout.fillWidth: true; Layout.leftMargin: 14; Layout.rightMargin: 14; Layout.topMargin: 6
            visible: { root.formRev; root.editRev; return root.field("APP_DECOLOG_ACTIVATION_REVIEW") === "PERIOD_UNCERTAIN" }
            Text { id: activationWarning; Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.warningColor
                text: qsTr("Recovered activation period is uncertain. Review the site, references and operator against your records.") }
            GlassButton { text: qsTr("Review activation…"); onClicked: root.openActivationReview() }
        }
        RowLayout {
            visible:root.derivedInspection.state !== "none"
            Layout.fillWidth:true; Layout.leftMargin:14; Layout.rightMargin:14; Layout.topMargin:6
            Text {
                id:derivedWarning; objectName:"derivedProvenanceWarning"
                Layout.fillWidth:true; visible:root.derivedInspection.state === "stale" || root.derivedInspection.state === "unknown"
                wrapMode:Text.Wrap; color:Theme.warningColor
                text:root.derivedInspection.state === "stale" ? qsTr("Derived values may be stale: %1. Recorded inputs or results may have changed, or the calculation may be inconsistent; values are not recalculated automatically.").arg((root.derivedInspection.affected || []).join(", ")) : qsTr("Derived-field provenance cannot be checked for this QSO. Review the stored values and formula manually.")
            }
            GlassButton { id:derivedReviewButton; text:qsTr("Review calculation…"); visible:root.derivedInspection.state === "stale" || root.derivedInspection.state === "matches"; onClicked:root.previewDerived() }
        }

        // ── Intestazione: nominativo, dove, come ────────────────────────────
        RowLayout {
            Layout.fillWidth: true
            Layout.margins: 14
            Layout.topMargin: 12
            Layout.bottomMargin: 12
            spacing: 14
            Text {
                text: { root.formRev; return root.field("CALL") }
                color: Theme.textPrimary
                font.family: Theme.monoFamily
                font.pixelSize: 26
                font.bold: true
                font.letterSpacing: 1.5
            }
            Column {
                Layout.fillWidth: true
                Text {
                    text: { root.formRev; return [root.field("NAME"), root.field("QTH"), root.field("GRIDSQUARE")].filter(s => s).join(" · ") }
                    color: Theme.textPrimary
                    font.pixelSize: 12
                }
                Text {
                    text: {
                        root.formRev
                        const parts = []
                        if (root.field("COUNTRY")) parts.push(root.field("COUNTRY"))
                        if (root.field("DXCC")) parts.push("DXCC " + root.field("DXCC"))
                        if (root.field("CQZ")) parts.push("CQ " + root.field("CQZ"))
                        if (root.field("ITUZ")) parts.push("ITU " + root.field("ITUZ"))
                        if (root.detail.distanceKm !== undefined) parts.push(root.detail.distanceKm.toLocaleString(Qt.locale("en_US"), "f", 0) + " km")
                        if (root.detail.azimuth !== undefined) parts.push(root.detail.azimuth + "°")
                        return parts.join(" · ")
                    }
                    color: Theme.textSecondary
                    font.family: Theme.monoFamily
                    font.pixelSize: 11
                }
            }
            Pill {
                text: { root.formRev; return root.modeLabel() }
                detail: { root.formRev; return root.field("SUBMODE").length ? root.field("MODE") + "/" + root.field("SUBMODE") : "" }
                tone: root.modeLabel() === "FT2" ? Theme.accentColor : Theme.primaryColor
                pillHeight: 24
            }
            Pill { text: root.detail.source || ""; tone: Theme.secondaryColor; pillHeight: 24 }
            Pill { visible: root.detail.dirty === true || root.edited; text: root.edited ? qsTr("edited") : "dirty"; tone: Theme.warningColor; pillHeight: 24 }
        }
        Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.borderSoft }

        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 14
            Layout.topMargin: 8
            spacing: 2
            TabChip { text: qsTr("General"); active: root.currentTab === 0; onClicked: root.currentTab = 0 }
            TabChip { text: qsTr("Location"); active: root.currentTab === 1; onClicked: root.currentTab = 1 }
            TabChip { text: qsTr("QSL"); active: root.currentTab === 2; onClicked: root.currentTab = 2 }
            TabChip {
                text: qsTr("ADIF extra")
                badge: String((root.detail.extra || []).length)
                active: root.currentTab === 3
                onClicked: root.currentTab = 3
            }
            TabChip {
                text: qsTr("History")
                badge: String((root.detail.history || []).length)
                active: root.currentTab === 4
                onClicked: root.currentTab = 4
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.margins: 14
            Layout.topMargin: 12
            Layout.fillHeight: true
            Layout.minimumHeight: 0
            spacing: 14

            StackLayout {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                Layout.alignment: Qt.AlignTop
                Layout.preferredHeight: 360
                currentIndex: root.currentTab

                // ── General ─────────────────────────────────────────────────
                ColumnLayout {
                    Layout.alignment: Qt.AlignTop
                    spacing: 10
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 10
                        // Il nominativo sbagliato si corregge qui: nazione, DXCC e zone si rifanno.
                        AdifInput {
                            Layout.preferredWidth: 1; Layout.horizontalStretchFactor: 5; key: "CALL"; label: qsTr("Call"); upper: true; highlight: true }
                        AdifInput {
                            Layout.preferredWidth: 1; Layout.horizontalStretchFactor: 4; key: "QSO_DATE"; label: qsTr("Date on UTC"); display: root.adifDate; store: root.toAdifDate }
                        AdifInput {
                            Layout.preferredWidth: 1; Layout.horizontalStretchFactor: 4; key: "TIME_ON"; label: qsTr("Time on"); display: root.adifTime; store: root.toAdifTime }
                        AdifInput {
                            Layout.preferredWidth: 1; Layout.horizontalStretchFactor: 4; key: "TIME_OFF"; label: qsTr("Time off"); display: root.adifTime; store: root.toAdifTime }
                    }
                    Text {
                        Layout.fillWidth: true
                        visible: root.callChanged
                        wrapMode: Text.Wrap
                        color: Theme.warningColor
                        font.pixelSize: 11
                        text: qsTr("The call changes: country, DXCC and zones are worked out again from the new call, and "
                                   + "the services that already have this QSO unconfirmed will get it again.")
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 10
                        AdifInput {
                            Layout.preferredWidth: 1; Layout.horizontalStretchFactor: 2; key: "BAND"; label: qsTr("Band") }
                        AdifInput {
                            Layout.preferredWidth: 1; Layout.horizontalStretchFactor: 4; key: "FREQ"; label: qsTr("Freq MHz") }
                        AdifInput {
                            Layout.preferredWidth: 1; Layout.horizontalStretchFactor: 3; key: "MODE"; label: qsTr("Mode"); upper: true }
                        AdifInput {
                            Layout.preferredWidth: 1
                            Layout.horizontalStretchFactor: 3; key: "SUBMODE"; label: qsTr("Submode"); upper: true
                            highlight: { root.formRev; return root.field("SUBMODE") === "FT2" }
                            accent: Theme.accentColor
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 10
                        AdifInput {
                            Layout.preferredWidth: 1; Layout.horizontalStretchFactor: 3; key: "RST_SENT"; label: qsTr("RST sent") }
                        AdifInput {
                            Layout.preferredWidth: 1; Layout.horizontalStretchFactor: 3; key: "RST_RCVD"; label: qsTr("RST rcvd") }
                        AdifInput {
                            Layout.preferredWidth: 1; Layout.horizontalStretchFactor: 3; key: "GRIDSQUARE"; label: qsTr("Grid"); upper: true }
                        AdifInput {
                            Layout.preferredWidth: 1; Layout.horizontalStretchFactor: 3; key: "TX_PWR"; label: qsTr("TX pwr W") }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 10
                        AdifInput {
                            Layout.preferredWidth: 1; Layout.horizontalStretchFactor: 6; key: "NAME"; label: qsTr("Name"); mono: false }
                        AdifInput {
                            Layout.preferredWidth: 1; Layout.horizontalStretchFactor: 6; key: "QTH"; label: qsTr("QTH"); mono: false }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 10
                        AdifInput {
                            Layout.preferredWidth: 1; Layout.horizontalStretchFactor: 7; key: "COMMENT"; label: qsTr("Comment"); mono: false }
                        LabeledField {
                            Layout.preferredWidth: 1
                            Layout.horizontalStretchFactor: 4
                            Layout.fillWidth: true
                            label: qsTr("Station profile")
                            StyledComboBox {
                                Layout.fillWidth: true
                                model: decolog.stationProfiles
                                textRole: "name"
                                currentIndex: decolog.stationProfiles.rowForId(root.profileId)
                                displayText: currentIndex >= 0 ? currentText : qsTr("none")
                                onActivated: (index) => {
                                    root.profileId = decolog.stationProfiles.get(index).id
                                    root.edited = true
                                }
                            }
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 10
                        Rectangle {
                            Layout.preferredWidth: 1
                            Layout.horizontalStretchFactor: 12
                            Layout.fillWidth: true
                            implicitHeight: originText.implicitHeight + 16
                            radius: 4
                            color: Theme.bgMedium
                            border.width: 1
                            border.color: Theme.borderSoft
                            Text {
                                id: originText
                                anchors.fill: parent
                                anchors.margins: 8
                                wrapMode: Text.Wrap
                                textFormat: Text.StyledText
                                text: "<b><font color=\"" + Theme.secondaryColor + "\">ORIGIN</font></b>  "
                                + "source_app = " + (root.detail.sourceApp || "—")
                                + " · created_at " + decolog.showDate(root.detail.createdAt || "")
                                + " · updated_at " + decolog.showDate(root.detail.updatedAt || "")
                                color: Theme.textSecondary
                                font.family: Theme.monoFamily
                                font.pixelSize: 11
                            }
                        }
                    }
                }

                // ── Location ────────────────────────────────────────────────
                ColumnLayout {
                    Layout.alignment: Qt.AlignTop
                    spacing: 10
                    GlassButton { text: qsTr("Force DXCC…"); onClicked: detailDxccPicker.openPicker() }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 10
                        AdifInput {
                            Layout.preferredWidth: 1; Layout.horizontalStretchFactor: 6; key: "COUNTRY"; label: qsTr("Country"); mono: false }
                        AdifInput {
                            Layout.preferredWidth: 1; Layout.horizontalStretchFactor: 2; key: "DXCC"; label: "DXCC" }
                        AdifInput {
                            Layout.preferredWidth: 1; Layout.horizontalStretchFactor: 2; key: "CQZ"; label: qsTr("CQ zone") }
                        AdifInput {
                            Layout.preferredWidth: 1; Layout.horizontalStretchFactor: 2; key: "ITUZ"; label: qsTr("ITU zone") }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 10
                        AdifInput {
                            Layout.preferredWidth: 1; Layout.horizontalStretchFactor: 2; key: "CONT"; label: qsTr("Cont"); upper: true }
                        AdifInput {
                            Layout.preferredWidth: 1; Layout.horizontalStretchFactor: 4; key: "STATE"; label: qsTr("State"); upper: true }
                        AdifInput {
                            Layout.preferredWidth: 1; Layout.horizontalStretchFactor: 6; key: "CNTY"; label: qsTr("County"); mono: false }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 10
                        AdifInput {
                            Layout.preferredWidth: 1; Layout.horizontalStretchFactor: 8; key: "ADDRESS"; label: qsTr("Address"); mono: false }
                        AdifInput {
                            Layout.preferredWidth: 1; Layout.horizontalStretchFactor: 5; key: "EMAIL"; label: qsTr("E-mail"); mono: false }
                        AdifInput {
                            Layout.preferredWidth: 1; Layout.horizontalStretchFactor: 4; key: "QSL_VIA"; label: qsTr("QSL via"); upper: true }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 10
                        AdifInput {
                            Layout.preferredWidth: 1; Layout.horizontalStretchFactor: 3; key: "POTA_REF"; label: "POTA"; upper: true }
                        AdifInput {
                            Layout.preferredWidth: 1; Layout.horizontalStretchFactor: 3; key: "SOTA_REF"; label: "SOTA"; upper: true }
                        AdifInput {
                            Layout.preferredWidth: 1; Layout.horizontalStretchFactor: 3; key: "IOTA"; label: "IOTA"; upper: true }
                        AdifInput {
                            Layout.preferredWidth: 1; Layout.horizontalStretchFactor: 3; key: "WWFF_REF"; label: "WWFF"; upper: true }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 10
                        // SIG e SIG_INFO: il programma di un QSO e il suo
                        // riferimento. "DCI" e "NA015" per i castelli d'Italia.
                        AdifInput {
                            Layout.preferredWidth: 1; Layout.horizontalStretchFactor: 3
                            key: "SIG"; label: qsTr("Program"); upper: true }
                        AdifInput {
                            Layout.preferredWidth: 1; Layout.horizontalStretchFactor: 9
                            key: "SIG_INFO"; label: qsTr("Reference (DCI, GMA…)"); upper: true }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 10
                        AdifInput {
                            Layout.preferredWidth: 1; Layout.horizontalStretchFactor: 3; key: "PROP_MODE"; label: qsTr("Prop mode"); upper: true }
                        AdifInput {
                            Layout.preferredWidth: 1; Layout.horizontalStretchFactor: 3; key: "SAT_NAME"; label: qsTr("Satellite"); upper: true }
                        AdifInput {
                            Layout.preferredWidth: 1; Layout.horizontalStretchFactor: 3; key: "SAT_MODE"; label: qsTr("Sat mode"); upper: true }
                        AdifInput {
                            Layout.preferredWidth: 1; Layout.horizontalStretchFactor: 3; key: "MY_GRIDSQUARE"; label: qsTr("My grid"); upper: true }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 10
                        AdifInput {
                            Layout.preferredWidth: 1; Layout.horizontalStretchFactor: 4; key: "STATION_CALLSIGN"; label: qsTr("Station call"); upper: true }
                        AdifInput {
                            Layout.preferredWidth: 1; Layout.horizontalStretchFactor: 4; key: "OPERATOR"; label: qsTr("Operator"); upper: true }
                        AdifInput {
                            Layout.preferredWidth: 1; Layout.horizontalStretchFactor: 4; key: "BAND_RX"; label: qsTr("Band RX") }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 10
                        AdifInput {
                            Layout.preferredWidth: 1; Layout.horizontalStretchFactor: 8; key: "NOTES"; label: qsTr("Notes"); mono: false }
                        AdifInput {
                            Layout.preferredWidth: 1; Layout.horizontalStretchFactor: 4; key: "APP_DECOLOG_TAGS"; label: qsTr("Tags (comma separated)"); mono: false }
                    }
                }

                // ── QSL ─────────────────────────────────────────────────────
                ColumnLayout {
                    spacing: 6
                    Layout.alignment: Qt.AlignTop
                    RowLayout {
                        spacing: 10
                        Repeater {
                            model: [[qsTr("Service"), 80], [qsTr("Sent"), 90], [qsTr("Sent date"), 120], [qsTr("Rcvd"), 90], [qsTr("Rcvd date"), 120]]
                            FieldLabel {
                                required property var modelData
                                Layout.preferredWidth: modelData[1]
                                text: modelData[0]
                            }
                        }
                    }
                    Repeater {
                        model: root.detail.qsl || []
                        RowLayout {
                            id: qslRow
                            required property var modelData
                            readonly property var keys: root.qslFields[modelData.service]
                            spacing: 10
                            Text {
                                Layout.preferredWidth: 80
                                text: qslRow.modelData.label
                                color: Theme.textPrimary
                                font.family: Theme.monoFamily
                                font.pixelSize: 12
                                font.bold: true
                            }
                            StyledComboBox {
                                Layout.preferredWidth: 90
                                model: qslRow.modelData.service === "clublog" || qslRow.modelData.service === "qrz"
                                       ? ["N", "Y", "M"] : ["N", "Y", "R", "Q", "I"]
                                currentIndex: { root.formRev; return Math.max(0, model.indexOf(root.field(qslRow.keys[0]) || "N")) }
                                onActivated: root.setField(qslRow.keys[0], currentText === "N" ? "" : currentText)
                            }
                            StyledTextField {
                                Layout.preferredWidth: 120
                                placeholderText: decolog.dateHint
                                text: { root.formRev; return root.adifDate(root.field(qslRow.keys[1])) }
                                onTextEdited: root.setField(qslRow.keys[1], root.toAdifDate(text))
                            }
                            StyledComboBox {
                                Layout.preferredWidth: 90
                                enabled: qslRow.keys[2].length > 0
                                model: ["N", "Y", "R", "I", "V"]
                                currentIndex: { root.formRev; return Math.max(0, model.indexOf(root.field(qslRow.keys[2]) || "N")) }
                                onActivated: root.setField(qslRow.keys[2], currentText === "N" ? "" : currentText)
                            }
                            StyledTextField {
                                Layout.preferredWidth: 120
                                enabled: qslRow.keys[3].length > 0
                                placeholderText: enabled ? decolog.dateHint : ""
                                text: { root.formRev; return root.adifDate(root.field(qslRow.keys[3])) }
                                onTextEdited: root.setField(qslRow.keys[3], root.toAdifDate(text))
                            }
                        }
                    }
                    Text {
                        Layout.topMargin: 6
                        text: qsTr("Y yes · N no · R requested · Q queued · I ignore · M modified · V verified")
                        color: Theme.textSecondary
                        font.family: Theme.monoFamily
                        font.pixelSize: 11
                    }
                }

                // ── ADIF extra ──────────────────────────────────────────────
                ColumnLayout {
                    spacing: 6
                    Layout.alignment: Qt.AlignTop
                    RowLayout {
                        id: contestTransmitterRow
                        visible: { root.formRev; root.editRev; const id=String(root.field("CONTEST_ID")).trim().toUpperCase(); return id === "CQ-WW-RTTY" || ["CQ-WPX-CW", "CQ-WPX-SSB", "CQ-WPX-RTTY"].includes(id) }
                        Layout.fillWidth: true
                        Text { text: qsTr("Contest transmitter"); color: Theme.textSecondary }
                        StyledComboBox {
                            id: contestTransmitter
                            objectName: "contestTransmitterSelector"
                            Layout.preferredWidth: 200
                            model: { root.formRev; root.editRev; const v=String(root.field("APP_DECOLOG_CONTEST_TX_ID")); const items=[qsTr("Not assigned"), "0", "1"]; if (v !== "" && v !== "0" && v !== "1") items.push(qsTr("Invalid saved value: %1").arg(v)); return items }
                            currentIndex: { root.formRev; root.editRev; const v=String(root.field("APP_DECOLOG_CONTEST_TX_ID")); return v === "0" ? 1 : v === "1" ? 2 : v === "" ? 0 : 3 }
                            onActivated: index => { if (index < 3) root.setField("APP_DECOLOG_CONTEST_TX_ID", index === 1 ? "0" : index === 2 ? "1" : "") }
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        visible: String(root.field("CONTEST_ID")).trim().toUpperCase() === "CQ-WW-RTTY"
                        Text { text: qsTr("Received zone and location"); color: Theme.textSecondary }
                        StyledTextField {
                            id: contestReceivedExchange
                            objectName: "contestReceivedExchange"
                            Layout.fillWidth: true
                            placeholderText: "05 MA"
                            text: { root.formRev; root.editRev; return root.field("SRX_STRING") || root.field("SRX") }
                            function applyText() { const v=text; root.setField("SRX_STRING", v); if (v.trim().length === 0 && root.field("SRX")) root.setField("SRX", "") }
                            onTextEdited: applyText()
                        }
                    }
                    Text {
                        Layout.fillWidth: true; wrapMode: Text.Wrap
                        visible: { root.formRev; root.editRev; return String(root.field("CONTEST_ID")).trim().toUpperCase() === "CQ-WW-RTTY" && !!root.field("SRX") }
                        color: Theme.textSecondary; font.pixelSize: 11
                        text: qsTr("Clearing the received exchange also clears its saved numeric SRX value.")
                    }
                    Text {
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                        text: qsTr("Fields without a column of their own, kept exactly as they arrived (adif_extra). They go back out on export.")
                        color: Theme.textSecondary
                        font.pixelSize: 11
                    }
                    ScrollView {
                        Layout.fillWidth: true; Layout.preferredHeight: Math.min(120, conflictList.contentHeight)
                        visible: (root.detail.ambiguousFields || []).length > 0; clip: true
                        ListView {
                            id: conflictList; model: root.detail.ambiguousFields || []; spacing: 6
                            delegate: RowLayout {
                                required property var modelData
                                readonly property string probeText: modelData.field + ": " + (modelData.variants || []).map(v => v.name + " = " + v.value).join(" · ")
                                function probeSelect(i) { conflictSelector.currentIndex=i; conflictSelector.activated(i) }
                                width: ListView.view.width
                                Text { Layout.preferredWidth: 180; elide: Text.ElideRight; color: Theme.errorColor; text: modelData.field }
                                StyledComboBox {
                                    id: conflictSelector
                                    Layout.fillWidth: true
                                    model: (modelData.variants || []).map(v => v.name + " = " + (v.value || qsTr("(empty)")))
                                    currentIndex: -1
                                    onActivated: { const c=Object.assign({},root.conflictChoices); c[modelData.field]=modelData.variants[currentIndex].name; root.conflictChoices=c }
                                }
                            }
                        }
                    }
                    Text {
                        id: repeatedExtraWarning
                        Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.errorColor
                        visible: !!root.detail.repeatedExactExtraNames
                        text: qsTr("This QSO contains repeated identical ADIF field names. The guided repair cannot safely choose between them. Keep a backup and ask for assistance before changing this QSO.")
                    }
                    CheckBox { id: conflictConfirm; visible: !!root.detail.ambiguousExtra && !root.detail.repeatedExactExtraNames; text: qsTr("I reviewed the selected original values"); onToggled: root.formRev++ }
                    GlassButton {
                        id: resolveConflictButton; visible: !!root.detail.ambiguousExtra && !root.detail.repeatedExactExtraNames; text: qsTr("Resolve conflicting fields")
                        enabled: visible && conflictConfirm.checked && Object.keys(root.conflictChoices).length === (root.detail.ambiguousFields || []).length && (root.detail.ambiguousFields || []).length > 0
                        onClicked: {
                            const error=decolog.resolveQsoExtraConflicts(root.qsoId,root.detail.uuid,root.detail.revision,root.detail.logGeneration,root.detail.ambiguousRaw,root.conflictChoices)
                            errorText.text=error
                            if (!error) root.reload()
                        }
                    }
                    ListView {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 260
                        clip: true
                        spacing: 6
                        model: root.detail.extra || []
                        ScrollBar.vertical: ScrollBar {}
                        delegate: RowLayout {
                            id: extraRow
                            required property var modelData
                            width: ListView.view.width - 12
                            spacing: 10
                            Text {
                                Layout.preferredWidth: 200
                                text: extraRow.modelData.name
                                color: Theme.secondaryColor
                                font.family: Theme.monoFamily
                                font.pixelSize: 12
                                elide: Text.ElideRight
                            }
                            StyledTextField {
                                Layout.fillWidth: true
                                text: { root.formRev; return root.field(extraRow.modelData.name) }
                                onTextEdited: root.setField(extraRow.modelData.name, text)
                            }
                        }
                    }
                    RowLayout {
                        spacing: 8
                        StyledTextField { id: newKey; Layout.preferredWidth: 200; uppercase: true; placeholderText: qsTr("FIELD_NAME") }
                        StyledTextField { id: newValue; Layout.fillWidth: true; placeholderText: qsTr("value") }
                        GlassButton {
                            text: qsTr("+ Add")
                            tone: Theme.primaryColor
                            enabled: /^[A-Za-z][A-Za-z0-9_]*$/.test(newKey.text) && newValue.text.length > 0
                            onClicked: {
                                root.setField(newKey.text.toUpperCase(), newValue.text)
                                const extra = (root.detail.extra || []).slice()
                                extra.push({ name: newKey.text.toUpperCase(), value: newValue.text })
                                root.detail = Object.assign({}, root.detail, { extra: extra })
                                newKey.text = ""
                                newValue.text = ""
                                root.formRev++
                            }
                        }
                    }
                }

                // ── History ─────────────────────────────────────────────────
                ColumnLayout {
                    spacing: 6
                    Layout.alignment: Qt.AlignTop
                    GlassButton { id: cloudHistoryOpen; text: qsTr("Cloud conflict history…"); enabled: decolog.cloud.linked && !!root.detail.uuid; onClicked: cloudQsoHistory.start() }
                    GlassButton { id:repairHistoryButton; text: qsTr("ADIF repair history…"); enabled: (root.detail.extraRepairs || []).length > 0; onClicked: repairHistory.open() }
                    Text { Layout.fillWidth: true; visible: !!root.detail.extraRepairError; text: root.detail.extraRepairError || ""; color: Theme.errorColor; wrapMode: Text.Wrap }
                    Text {
                        visible: (root.detail.history || []).length === 0 && (root.detail.extraRepairs || []).length === 0 && !root.detail.extraRepairError
                        text: qsTr("No earlier revisions: this QSO has never been edited.")
                        color: Theme.textSecondary
                        font.pixelSize: 12
                    }
                    ListView {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 320
                        clip: true
                        spacing: 4
                        model: root.detail.history || []
                        ScrollBar.vertical: ScrollBar {}
                        delegate: Rectangle {
                            id: histRow
                            required property var modelData
                            width: ListView.view.width - 12
                            implicitHeight: 40
                            radius: 4
                            color: Theme.bgMedium
                            border.width: 1
                            border.color: Theme.borderSoft
                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 10
                                anchors.rightMargin: 8
                                spacing: 10
                                Pill { text: "rev " + histRow.modelData.revision; tone: Theme.primaryColor; pillHeight: 20; fontPixelSize: 10 }
                                Pill {
                                    text: histRow.modelData.reason
                                    tone: histRow.modelData.reason === "delete" ? Theme.errorColor
                                        : histRow.modelData.reason === "conflict_lost" ? Theme.warningColor : Theme.textSecondary
                                    pillHeight: 20
                                    fontPixelSize: 10
                                }
                                Text {
                                    text: histRow.modelData.recordedAt + "Z"
                                    color: Theme.textSecondary
                                    font.family: Theme.monoFamily
                                    font.pixelSize: 11
                                }
                                Text {
                                    Layout.fillWidth: true
                                    elide: Text.ElideRight
                                    text: histRow.modelData.summary
                                    color: Theme.textPrimary
                                    font.family: Theme.monoFamily
                                    font.pixelSize: 11
                                }
                                GlassButton {
                                    text: qsTr("Restore")
                                    buttonHeight: 24
                                    fontPixelSize: 11
                                    onClicked: {
                                        const error = decolog.restoreRevision(root.qsoId, histRow.modelData.id)
                                        errorText.text = error
                                        if (error.length === 0)
                                            root.reload()
                                    }
                                }
                            }
                        }
                    }
                }
            }

            // ── Colonna QSL e award ─────────────────────────────────────────
            ScrollView {
                id: qslSideScroll
                Layout.preferredWidth: 250
                Layout.maximumWidth: 250
                Layout.minimumWidth: 0
                Layout.fillHeight: true
                Layout.minimumHeight: 0
                clip: true
                contentWidth: availableWidth
                contentHeight: qslSideContent.implicitHeight
                ScrollBar.vertical: PanelScrollBar {}
              ColumnLayout {
                id: qslSideContent
                width: qslSideScroll.availableWidth
                spacing: 6

                SectionTitle { text: qsTr("QSL status · per service") }
                RowLayout {
                    Layout.fillWidth: true
                    FieldLabel { Layout.preferredWidth: 70; text: "" }
                    FieldLabel { Layout.fillWidth: true; text: qsTr("Sent") }
                    FieldLabel { Layout.fillWidth: true; text: qsTr("Rcvd") }
                }
                Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.glassBorder }
                Repeater {
                    model: root.detail.qsl || []
                    ColumnLayout {
                        id: statusRow
                        required property var modelData
                        function stateText(flag, date) {
                            if (flag === "N" || !flag) return "N"
                            if (flag === "R" || flag === "Q") return flag + " queued"
                            return flag + (date ? " · " + decolog.showDate(date) : "")
                        }
                        function stateColor(flag) {
                            return flag === "Y" ? Theme.accentColor : (flag === "R" || flag === "Q") ? Theme.warningColor : Theme.textSecondary
                        }
                        Layout.fillWidth: true
                        spacing: 0
                        RowLayout {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 28
                            Text { Layout.preferredWidth: 70; text: statusRow.modelData.label; color: Theme.textPrimary; font.family: Theme.monoFamily; font.pixelSize: 12; font.bold: true }
                            Text {
                                Layout.fillWidth: true
                                text: statusRow.stateText(statusRow.modelData.sent, statusRow.modelData.sentDate)
                                color: statusRow.stateColor(statusRow.modelData.sent)
                                font.family: Theme.monoFamily
                                font.pixelSize: 12
                            }
                            Text {
                                Layout.fillWidth: true
                                text: statusRow.modelData.hasRcvd ? statusRow.stateText(statusRow.modelData.rcvd, statusRow.modelData.rcvdDate) : "—"
                                color: statusRow.stateColor(statusRow.modelData.rcvd)
                                font.family: Theme.monoFamily
                                font.pixelSize: 12
                            }
                        }
                        Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.borderSoft }
                    }
                }
                SectionTitle { text: qsTr("Received QSL archive") }
                Rectangle {
                    visible: !!root.managerSuggestion.available
                    Layout.fillWidth: true
                    implicitHeight: managerText.implicitHeight + 14
                    radius: 4
                    color: "transparent"
                    border.width: 1
                    border.color: root.managerSuggestion.stale ? Theme.warningColor : Theme.glassBorder
                    Text {
                        id: managerText
                        anchors.fill: parent
                        anchors.margins: 7
                        wrapMode: Text.Wrap
                        text: qsTr("QSL manager: %1 · %2 · %3")
                              .arg(root.managerSuggestion.manager)
                              .arg(root.managerSuggestion.source || qsTr("unknown source"))
                              .arg(root.managerSuggestion.message || "")
                        color: root.managerSuggestion.stale ? Theme.warningColor : Theme.textSecondary
                        font.pixelSize: 10
                    }
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    GlassButton {
                        text: qsTr("Import scan or image…")
                        buttonHeight: 24
                        fontPixelSize: 11
                        onClicked: attachmentPicker.open()
                    }
                    GlassButton {
                        text: qsTr("Read image with local OCR…")
                        buttonHeight: 24
                        fontPixelSize: 11
                        onClicked: qslOcrDialog.open()
                    }
                    GlassButton {
                        text: qsTr("OCR acquisition history…")
                        buttonHeight: 24
                        fontPixelSize: 11
                        enabled: !decolog.qslOcrAcquisition.busy
                        onClicked: qslOcrHistory.openFor(root.qsoId, false)
                    }
                    Text { Layout.fillWidth: true; text: qsTr("Not a confirmation by itself"); color: Theme.textSecondary; font.pixelSize: 10; wrapMode: Text.Wrap }
                }
                Repeater {
                    model: root.attachments
                    RowLayout {
                        required property var modelData
                        Layout.fillWidth: true
                        Text { Layout.fillWidth: true; text: modelData.filename + " · " + modelData.mime; color: Theme.textPrimary; elide: Text.ElideRight; font.pixelSize: 11 }
                        Text { text: qsTr("%1 KB").arg(Math.max(1, Math.round((modelData.size || 0) / 1024))); color: Theme.textSecondary; font.pixelSize: 10 }
                    }
                }
                Repeater {
                    model: (root.detail.qsl || []).filter(q => q.lastError)
                    Rectangle {
                        required property var modelData
                        Layout.fillWidth: true
                        implicitHeight: errText.implicitHeight + 16
                        radius: 4
                        color: "transparent"
                        border.width: 1
                        border.color: Theme.errorColor
                        Text {
                            id: errText
                            anchors.fill: parent
                            anchors.margins: 8
                            wrapMode: Text.Wrap
                            text: modelData.label + " last_error: " + modelData.lastError
                            textFormat: Text.PlainText
                            color: Theme.errorColor
                            font.family: Theme.monoFamily
                            font.pixelSize: 11
                        }
                    }
                }

                SectionTitle { text: qsTr("Data provenance") }
                Rectangle {
                    Layout.fillWidth: true
                    visible: root.enrichments.length > 0
                    implicitHeight: provenanceColumn.implicitHeight + 16
                    radius: 4
                    color: Theme.glassOverlay
                    border.width: 1
                    border.color: Theme.borderSoft
                    ColumnLayout {
                        id: provenanceColumn
                        anchors.fill: parent
                        anchors.margins: 8
                        spacing: 4
                        Repeater {
                            id: provenanceRepeater
                            model: root.enrichments
                            ColumnLayout {
                                required property var modelData
                                required property int index
                                Layout.fillWidth: true
                                function probeConfirmVisible() { return confirmStateButton.visible }
                                function probeConfirmButton() { return confirmStateButton }
                                Text {
                                    Layout.fillWidth: true
                                    Layout.minimumWidth: 0
                                    text: modelData.field + ": " + (modelData.previousValue || qsTr("empty"))
                                          + " → " + modelData.value + " · " + modelData.source
                                          + " · " + modelData.acquiredAt
                                    color: Theme.textSecondary
                                    font.pixelSize: 11
                                    wrapMode: Text.WrapAnywhere
                                }
                                GlassButton {
                                    id: confirmStateButton
                                    text: qsTr("Confirm state")
                                    visible: modelData.field === "STATE" && modelData.kind === "inferred"
                                             && root.latestEnrichmentIndex("STATE") === index
                                    enabled: !root.edited
                                    buttonHeight: 24
                                    onClicked: {
                                        if (decolog.confirmInferredState(root.qsoId)) root.reload()
                                    }
                                }
                                GlassButton {
                                    text: qsTr("Undo")
                                    visible: modelData.kind === "inferred"
                                             && root.latestEnrichmentIndex(modelData.field) === index
                                    buttonHeight: 24
                                    onClicked: {
                                        if (decolog.undoQsoEnrichment(root.qsoId, modelData.field))
                                            root.reload()
                                    }
                                }
                            }
                        }
                        Text {
                            visible: root.enrichments.length === 0
                            text: qsTr("No enriched fields recorded.")
                            color: Theme.textSecondary
                            font.pixelSize: 11
                        }
                    }
                }

                SectionTitle { text: qsTr("Award impact") }
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: impactColumn.implicitHeight + 16
                    radius: 4
                    readonly property bool newDxcc: root.detail.firstFt2Dxcc === true
                    color: newDxcc ? Theme.rowMatchBg : "transparent"
                    border.width: 1
                    border.color: newDxcc ? Theme.accentColor : Theme.borderSoft
                    Column {
                        id: impactColumn
                        anchors.fill: parent
                        anchors.margins: 8
                        spacing: 2
                        Text {
                            width: parent.width
                            wrapMode: Text.Wrap
                            text: parent.parent.newDxcc
                                  ? qsTr("FT2 Award: new DXCC %1").arg(root.field("COUNTRY") || root.field("DXCC"))
                                  : root.modeLabel() === "FT2" ? qsTr("FT2 Award: DXCC already worked")
                                  : qsTr("Not an FT2 QSO")
                            color: parent.parent.newDxcc ? Theme.accentColor : Theme.textSecondary
                            font.family: Theme.monoFamily
                            font.pixelSize: 11
                            font.bold: parent.parent.newDxcc
                        }
                        Text {
                            visible: root.modeLabel() === "FT2" && root.field("DXCC").length === 0
                            width: parent.width
                            wrapMode: Text.Wrap
                            text: qsTr("No DXCC entity on this QSO: it does not count yet")
                            color: Theme.warningColor
                            font.family: Theme.monoFamily
                            font.pixelSize: 11
                        }
                        Text {
                            visible: parent.parent.newDxcc
                            text: qsTr("%1 DXCC worked on FT2 · %2").arg(root.visible ? decolog.ft2Award.dxccWorked : 0)
                                  .arg(root.field("LOTW_QSL_RCVD") === "Y" ? qsTr("confirmed") : qsTr("unconfirmed"))
                            color: Theme.textSecondary
                            font.family: Theme.monoFamily
                            font.pixelSize: 11
                        }
                    }
                }
              }
            }
        }

        Text {
            id: integrityWarning
            Layout.fillWidth: true; Layout.leftMargin: 14; Layout.rightMargin: 14
            visible: !!root.detail.integrityError
            wrapMode: Text.Wrap; color: Theme.errorColor
            text: root.detail.ambiguousExtra
                  ? qsTr("This QSO contains conflicting ADIF fields. Some displayed values may be incomplete. Saving and exporting this QSO are disabled until the conflict is resolved.")
                  : qsTr("This QSO could not be read safely. Some displayed values may be incomplete. Saving and exporting are disabled; keep a backup and ask for assistance.")
        }
        Text {
            id: errorText
            Layout.fillWidth: true
            Layout.leftMargin: 14
            Layout.rightMargin: 14
            Layout.bottomMargin: 6
            visible: text.length > 0
            wrapMode: Text.Wrap
            color: Theme.errorColor
            font.pixelSize: 12
        }

        Text {
            id: bandGrantNotice
            Layout.fillWidth: true; Layout.leftMargin: 14; Layout.rightMargin: 14; wrapMode: Text.Wrap
            visible: !!(root.detail.bandSerialGrant && (root.detail.bandSerialGrant.event || root.detail.bandSerialGrant.error))
            color: Theme.warningColor; font.pixelSize: 12
            text: root.detail.bandSerialGrant && root.detail.bandSerialGrant.error
                  ? qsTr("Could not read the contest serial association; review before changing this QSO.")
                  : qsTr("Contest serial: %1 · %2 · event %3 · authority %4. Band, session and sent serial are locked; a correction workflow is not yet available.")
                      .arg((root.detail.bandSerialGrant || {}).serial || "—").arg((root.detail.bandSerialGrant || {}).band || "—")
                      .arg((root.detail.bandSerialGrant || {}).event || "—").arg((root.detail.bandSerialGrant || {}).authority || "—")
        }
        GlassButton {
            id: serialRepairButton
            Layout.leftMargin:14; Layout.rightMargin:14
            visible: !!(root.detail.bandSerialGrant && root.detail.bandSerialGrant.error)
            enabled: !root.edited
            text: qsTr("Review serial association…")
            onClicked: {
                root.serialRepairReview=decolog.reviewBandSerialRepair(root.qsoId)
                if (root.serialRepairReview.id) serialRepairDialog.open()
                else errorText.text=root.serialRepairReview.error || qsTr("No unambiguous missing association was found.")
            }
        }
        Rectangle {
            id: detailFooter
            Layout.fillWidth: true
            implicitHeight: 52
            color: Theme.bgMedium
            radius: 6
            Rectangle { anchors { left: parent.left; right: parent.right; top: parent.top } height: 6; color: parent.color }
            Rectangle { anchors { left: parent.left; right: parent.right; top: parent.top } height: 1; color: Theme.borderSoft }
            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 14
                anchors.rightMargin: 14
                spacing: 10
                GlassButton { text: qsTr("Delete"); tone: Theme.errorColor; buttonHeight: 30; onClicked: confirmDelete.open() }
                Text {
                    text: qsTr("soft delete · kept in history")
                    color: Theme.textSecondary
                    font.family: Theme.monoFamily
                    font.pixelSize: 11
                }
                Item { Layout.fillWidth: true }
                GlassButton { text: qsTr("Revert"); buttonHeight: 30; enabled: root.edited; onClicked: root.reload() }
                GlassButton { id:detailExport; text: qsTr("Export ADIF"); buttonHeight: 30; enabled: !root.detail.integrityError; onClicked: exportOne.open() }
                GlassButton {
                    id:detailSave
                    text: qsTr("Save · rev %1").arg((root.detail.revision || 0) + 1)
                    tone: Theme.accentColor
                    filled: true
                    buttonHeight: 30
                    enabled: root.edited && !root.detail.integrityError
                    onClicked: root.save()
                }
            }
        }
    }
}
