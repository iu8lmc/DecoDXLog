// DecoDXLog — Setup (mockup 1e): navigazione a sinistra, pagina a destra.
//
// Le pagine di cose che non esistono ancora (cloud, servizi QSL, callbook) lo
// dicono chiaramente e salvano solo le preferenze che avranno senso quando
// arriveranno: nessuno stato finto.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import Decodium.UI

DialogFrame {
    id: root

    function campaignDetails(json) {
        if (!json) return ""
        let campaign
        try { campaign = JSON.parse(json) } catch (e) { return "" }
        const yes = qsTr("Yes"), no = qsTr("No")
        const goals = (campaign.goals || []).map(g => [g.band, g.mode, g.target].join(" / ")).join(", ")
        return [
            qsTr("Title: %1").arg(campaign.title || ""),
            qsTr("Revision: %1").arg(campaign.revision || ""),
            qsTr("Callsigns: %1").arg((campaign.calls || []).join(", ")),
            qsTr("Dates: %1 – %2").arg(campaign.start || "").arg(campaign.end || ""),
            qsTr("Source: %1").arg(campaign.source || ""),
            qsTr("Verified: %1").arg(campaign.verifiedAt || ""),
            qsTr("Bands: %1").arg((campaign.bands || []).join(", ")),
            qsTr("Modes: %1").arg((campaign.modes || []).join(", ")),
            qsTr("Objectives: %1").arg(goals),
            qsTr("Station profile UUID: %1").arg(campaign.stationProfileUuid || qsTr("All profiles")),
            qsTr("Archived: %1").arg(campaign.archived ? yes : no),
            qsTr("Watch: %1").arg(campaign.watched ? yes : no),
            qsTr("Watch objectives only: %1").arg(campaign.watchGoalsOnly ? yes : no)
        ].join("\n")
    }
    property int page: 3
    property var settingsTransferPreview: ({})
    property var settingsTransferMatches: ({})
    property string importedLinkMessage: ""
    property string importedNetworkMessage: ""
    function importedLinkSummary(service) {
        const row=decolog.importedInterAppLinks[service] || ({})
        const state=row.enabled === undefined ? qsTr("unchanged") : row.enabled ? qsTr("on") : qsTr("off")
        const port=row.port === undefined ? qsTr("unchanged") : String(row.port)
        return qsTr("Imported settings: state %1 · port %2. Applying changes the link immediately.").arg(state).arg(port)
    }
    property int settingsMatchPage: 0
    onSettingsTransferPreviewChanged: settingsMatchPage = 0
    function probeSettingsMatchPages() {
        const rows = []
        for (let i=0; i<11; ++i) rows.push({sourceUuid: "source-" + i, label: "QSO " + i,
            candidates: [{uuid: "target-" + i, label: "Candidate " + i}]})
        settingsTransferMatches = ({})
        settingsTransferPreview = {fingerprint: "synthetic", awardClaimChoices: rows}
        Qt.callLater(function() {
            const first = matchRepeater.itemAt(0)
            if (!first) { console.warn("PROBE match pages missing first page"); return }
            first.selector.currentIndex=1; first.selector.activated(1)
            settingsMatchPage=1
            Qt.callLater(function() {
                const second = matchRepeater.itemAt(0)
                const nextVisible = !!second && second.modelData.sourceUuid === "source-10"
                if (second) { second.selector.currentIndex=1; second.selector.activated(1) }
                settingsMatchPage=0
                Qt.callLater(function() {
                    const restored = matchRepeater.itemAt(0)
                    console.warn("PROBE match pages next=" + nextVisible + " restored=" + (!!restored && restored.selector.currentIndex===1)
                                 + " selections=" + Object.keys(settingsTransferMatches).length)
                })
            })
        })
    }
    function probeSettingsMatch(url, selectCandidate, reviewOnly) {
        settingsTransferMatches = ({})
        settingsTransferFile = url
        settingsTransferPreview = decolog.previewSettingsFile(url)
        Qt.callLater(function() {
            const row = matchRepeater.itemAt(0)
            const shown = !!row && row.selector.count > 1
            const empty = Object.keys(settingsTransferMatches).length === 0
            if (selectCandidate && shown) { row.selector.currentIndex = 1; row.selector.activated(1) }
            const chosen = Object.keys(settingsTransferMatches).length
            if (shown && !reviewOnly) transferPrepare.clicked()
            console.warn("PROBE match shown=" + shown + " empty=" + empty + " selected=" + chosen
                         + " pending=" + !!settingsTransferPending.pending + " message=" + settingsTransferMessage)
        })
    }
    property url settingsTransferFile: ""
    property string settingsTransferMessage: ""
    property var settingsTransferPending: ({})
    function probeImportedN1mmPort() {
        const imported=decolog.importedN1mmPort
        const before=decolog.n1mmPort
        n1mmUseImported.clicked()
        const onlyField=decolog.n1mmPort===before && Number(n1mmField.text)===imported
        apply()
        console.warn("PROBE imported N1MM fieldOnly=" + onlyField + " applied=" + (decolog.n1mmPort===imported)
                     + " listening=" + decolog.n1mmListening + " cleared=" + (decolog.importedN1mmPort<0))
    }
    function probeImportedApiPort() {
        const imported=decolog.importedApiPort
        const before=decolog.apiPort
        apiUseImported.clicked()
        const onlyField=decolog.apiPort===before && Number(apiField.text)===imported
        apply()
        console.warn("PROBE imported API fieldOnly=" + onlyField + " applied=" + (decolog.apiPort===imported)
                     + " listening=" + decolog.apiListening + " cleared=" + (decolog.importedApiPort<0))
    }
    function probeImportedUdpSettings() {
        const values=decolog.importedUdpSettings
        const beforePort=decolog.udpPort, beforeGroup=decolog.multicastGroup, beforeForward=decolog.udpForward
        udpUseImported.clicked()
        const onlyFields=decolog.udpPort===beforePort && decolog.multicastGroup===beforeGroup && decolog.udpForward===beforeForward
        const fields=(values.port===undefined || Number(portField.text)===Number(values.port))
            && (values.multicastGroup===undefined || groupField.text===values.multicastGroup)
            && (values.forward===undefined || forwardField.text===values.forward)
        apply()
        console.warn("PROBE imported UDP fieldOnly=" + onlyFields + " fields=" + fields
                     + " applied=" + ((values.port===undefined || decolog.udpPort===Number(values.port))
                         && (values.multicastGroup===undefined || decolog.multicastGroup===values.multicastGroup)
                         && (values.forward===undefined || decolog.udpForward===values.forward))
                     + " cleared=" + (Object.keys(decolog.importedUdpSettings).length===0))
    }
    function probeImportedInterAppLinks() {
        const before=!decolog.decoLinkEnabled && !decolog.hamHubLinkEnabled
        const available=!!decolog.importedInterAppLinks.decolink && !!decolog.importedInterAppLinks.hamhublink
        decoUseImported.clicked(); hamhubUseImported.clicked()
        console.warn("PROBE imported links beforeOff=" + before + " available=" + available
                     + " decoEnabled=" + decolog.decoLinkEnabled + " decoListening=" + decolog.decoLinkListening
                     + " hamEnabled=" + decolog.hamHubLinkEnabled + " hamHasPassword=" + decolog.hamHubLinkHasPassword
                     + " cleared=" + (Object.keys(decolog.importedInterAppLinks).length===0) + " error=" + importedLinkMessage)
    }
    function probeDiscardImportedInterAppLink() {
        const before=!!decolog.importedInterAppLinks.decolink
        const error=decolog.discardImportedInterAppLink("decolink")
        console.warn("PROBE discard imported link before=" + before + " kept=" + !!decolog.importedInterAppLinks.decolink + " error=" + error)
    }
    function probeDiscardImportedNetwork() {
        const before = Object.keys(decolog.importedUdpSettings).length === 3 && decolog.importedN1mmPort >= 0 && decolog.importedApiPort >= 0
        const udp = decolog.clearImportedUdpSettings(false)
        const n1mm = decolog.clearImportedN1mmPort()
        const api = decolog.clearImportedApiPort()
        console.warn("PROBE discard network before=" + before + " udpKept=" + Object.keys(decolog.importedUdpSettings).length
                     + " n1mmKept=" + (decolog.importedN1mmPort >= 0) + " apiKept=" + (decolog.importedApiPort >= 0)
                     + " errors=" + (!!udp) + "," + (!!n1mm) + "," + (!!api))
    }
    function probeApplyImportedNetwork() {
        const values=decolog.importedUdpSettings
        const beforeUdp=decolog.udpPort, beforeN1mm=decolog.n1mmPort, beforeApi=decolog.apiPort
        portField.text=values.port; groupField.text=values.multicastGroup; forwardField.text=values.forward
        n1mmField.text=decolog.importedN1mmPort; apiField.text=decolog.importedApiPort
        const ok=apply()
        console.warn("PROBE apply network ok=" + ok + " old=" + (decolog.udpPort===beforeUdp && decolog.n1mmPort===beforeN1mm && decolog.apiPort===beforeApi)
                     + " udp=" + decolog.udpPort + " n1mm=" + decolog.n1mmPort + " api=" + decolog.apiPort
                     + " pending=" + Object.keys(decolog.importedUdpSettings).length + "," + (decolog.importedN1mmPort>=0) + "," + (decolog.importedApiPort>=0)
                     + " error=" + root.importedNetworkMessage)
    }
    function probePartialImportedNetwork() {
        const values=decolog.importedUdpSettings
        portField.text=values.port; groupField.text=values.multicastGroup; forwardField.text=values.forward
        n1mmField.text=decolog.importedN1mmPort; apiField.text=0
        const ok=apply()
        console.warn("PROBE partial network ok=" + ok + " udp=" + decolog.udpPort + " n1mm=" + decolog.n1mmPort
                     + " api=" + decolog.apiPort + " pending=" + Object.keys(decolog.importedUdpSettings).length
                     + "," + (decolog.importedN1mmPort>=0) + "," + decolog.importedApiPort)
    }
    function probeRestartedNetwork() {
        console.warn("PROBE restart network udp=" + decolog.udpPort + " group=" + decolog.multicastGroup
                     + " forward=" + decolog.udpForward + " n1mm=" + decolog.n1mmPort + " api=" + decolog.apiPort
                     + " pending=" + Object.keys(decolog.importedUdpSettings).length + "," + decolog.importedN1mmPort + "," + decolog.importedApiPort)
    }
    function probeSettingsScope() {
        root.scrollTo(0)
        console.warn("PROBE settings scope visible=" + settingsScopeNotice.visible + " text=" + settingsScopeNotice.text)
    }
    function probePendingSettingsReview(cancel) {
        root.scrollToBottom()
        console.warn("PROBE pending settings pending=" + !!settingsTransferPending.pending
                     + " errorShown=" + pendingSettingsError.visible + " error=" + pendingSettingsError.text
                     + " cancelShown=" + transferCancel.visible)
        if (cancel && transferCancel.visible) {
            transferCancel.clicked()
            console.warn("PROBE pending settings afterCancel=" + !!settingsTransferPending.pending
                         + " message=" + settingsTransferMessage)
        }
    }
    function probeRadioProfileRecovery(useImported) {
        root.scrollTo(0)
        console.warn("PROBE radio profile recovery warning=" + radioProfileRecoveryNotice.visible
                     + " controlsEnabled=" + radioProfileControls.enabled + " text=" + radioProfileRecoveryNotice.text)
        console.warn("PROBE imported radio available=" + radioProfileRecoveryButton.visible
                     + " names=" + decolog.rig.radioProfiles.importedRecoveryNames.join(", "))
        if (useImported && radioProfileRecoveryButton.visible) {
            radioProfileRecoveryButton.clicked()
            console.warn("PROBE radio profile prepared=" + decolog.rig.radioProfiles.recoveryRestartRequired
                         + " message=" + radioRecoveryResult.text)
        }
    }
    function probeProtectedCredentialControls() {
        root.scrollTo(100)
        const empty=!protectedCredentialsExportButton.enabled && !protectedCredentialsImportButton.enabled
        credentialTransferPassword.text="synthetic-test-password"
        credentialTransferConfirm.text="different"
        const mismatch=!protectedCredentialsExportButton.enabled && protectedCredentialsImportButton.enabled
        credentialTransferConfirm.text=credentialTransferPassword.text
        const matched=protectedCredentialsExportButton.enabled && protectedCredentialsImportButton.enabled
        const masked=credentialTransferPassword.echoMode===TextInput.Password && credentialTransferConfirm.echoMode===TextInput.Password
        const partialOff=!credentialTransferPartial.checked && !credentialTransferPartialNote.visible
        credentialTransferPartial.checked=true
        const partialWarn=credentialTransferPartial.checked && credentialTransferPartialNote.visible
        credentialTransferPartial.checked=false
        credentialTransferPassword.text=""; credentialTransferConfirm.text=""
        console.warn("PROBE credential transfer available=" + decolog.credentialTransfer.available + " empty=" + empty
                     + " mismatch=" + mismatch + " matched=" + matched + " masked=" + masked
                     + " partialOff=" + partialOff + " partialWarn=" + partialWarn
                     + " cloudNotice=" + credentialTransferCloudNote.visible)
    }
    function probeSettingsReview(url) {
        settingsTransferFile = url
        settingsTransferPreview = decolog.previewSettingsFile(url)
        console.warn("PROBE settings review ready=" + !!settingsTransferPreview.fingerprint
                     + " reports=" + (settingsTransferPreview.savedReportCount || 0)
                     + " activity=" + !!settingsTransferPreview.hasActivityReport
                     + " backupNotice=" + backupRetentionNotice.visible
                     + " awardClaims=" + (settingsTransferPreview.awardClaimCount || 0)
                     + " claimNotice=" + awardClaimNotice.visible + " claimText=" + awardClaimNotice.text)
    }
    function probeSettingsExportProtection(logUrl, safeUrl, aliasUrl, walUrl) {
        const blocked = decolog.exportSettingsFile(logUrl)
        const blockedAlias = decolog.exportSettingsFile(aliasUrl)
        const blockedWal = decolog.exportSettingsFile(walUrl)
        const safe = decolog.exportSettingsFile(safeUrl)
        console.warn("PROBE settings export protection blocked=" + (blocked !== "")
                     + " alias=" + (blockedAlias !== "") + " wal=" + (blockedWal !== "")
                     + " safe=" + (safe === "") + " message=" + blocked)
    }
    function probeSettingsTransfer(url) {
        saveSettingsTransfer(url)
        const exportMessage = settingsTransferMessage
        settingsTransferFile = url
        settingsTransferPreview = decolog.previewSettingsFile(url)
        const previewOk = !settingsTransferPreview.error && !!settingsTransferPreview.fingerprint
        if (previewOk) transferPrepare.clicked()
        console.warn("PROBE settings export message=" + exportMessage)
        console.warn("PROBE settings transfer export=" + previewOk
                     + " preview=" + previewOk + " prepared=" + !settingsTransferPreview.fingerprint
                     + " message=" + settingsTransferMessage)
    }
    function saveSettingsTransfer(url) {
        root.flushSettingsForTransfer()
        const error = decolog.exportSettingsFile(url)
        if (error) {
            settingsTransferMessage = error
        } else {
            const review = decolog.previewSettingsFile(url)
            if (review.error) {
                settingsTransferMessage = qsTr("Settings file saved, but its summary could not be read: %1").arg(review.error)
            } else {
                settingsTransferMessage = qsTr("Settings file saved. Excluded: %1 credential-related entries and %2 unclassified entries.")
                    .arg(review.omittedSensitiveCount || 0).arg(review.omittedUnknownCount || 0)
            }
        }
    }
    function probeSettingsExportMessage(url) {
        saveSettingsTransfer(url)
        console.warn("PROBE settings export message=" + settingsTransferMessage)
    }
    function probeSettingsImport(url, includeDevice) {
        settingsTransferFile = url
        settingsTransferPreview = decolog.previewSettingsFile(url)
        settingsTransferMessage = settingsTransferPreview.error || ""
        const previewOk = !settingsTransferPreview.error && !!settingsTransferPreview.fingerprint
        if (includeDevice) transferDevice.checked = true
        if (previewOk) transferPrepare.clicked()
        console.warn("PROBE settings import device=" + !!includeDevice + " preview=" + previewOk
                     + " prepared=" + (previewOk && !settingsTransferPreview.fingerprint)
                     + " error=" + (settingsTransferPreview.error || "")
                     + " messageVisible=" + settingsTransferResult.visible + " message=" + settingsTransferMessage)
    }
    function probeSettingsCancel(url) {
        const exported = decolog.exportSettingsFile(url)
        settingsTransferFile = url
        settingsTransferPreview = decolog.previewSettingsFile(url)
        if (settingsTransferPreview.fingerprint) transferPrepare.clicked()
        const before = !!settingsTransferPending.pending && transferCancel.visible
        if (before) transferCancel.clicked()
        console.warn("PROBE settings cancel export=" + (exported === "")
                     + " before=" + before + " after=" + !!settingsTransferPending.pending
                     + " message=" + settingsTransferMessage)
    }
    onPageChanged: {
        if (pageScroll && pageScroll.contentItem) {
            pageScroll.contentItem.cancelFlick()
            pageScroll.contentItem.contentY = 0
        }
    }
    property var apiDispatchReview: ({})
    property bool apiDispatchShown: false
    property string apiDispatchLogPath: ""
    property string apiDispatchMessage: ""
    property var apiDispatchCursors: [""]
    property int apiDispatchPage: 0
    function loadApiDispatches() { apiDispatchLogPath=String(decolog.currentLogInfo().path || ""); apiDispatchReview=decolog.pendingApiDispatches(apiDispatchCursors[apiDispatchPage]); apiDispatchShown=true }
    property var apiPendingReview: ({})
    property bool apiPendingShown: false
    property var apiPendingCursors: [""]
    property int apiPendingPage: 0
    property string apiReviewMessage: ""
    property string apiPendingLogPath: ""
    property bool probeApiMark: false
    function probePasswordImportReview(approve) {
        root.scrollTo(350)
        Qt.callLater(() => {
            console.warn("PROBE password review before=" + decolog.cloud.passwordImportPending
                         + " visible=" + passwordImportRow.visible + " enabled=" + passwordImportRetry.enabled)
            if (approve && passwordImportRow.visible && passwordImportRetry.enabled) passwordImportRetry.clicked()
            console.warn("PROBE password review after=" + decolog.cloud.passwordImportPending
                         + " visible=" + passwordImportRow.visible)
        })
    }
    function probeExtensionKeys() {
        extensionId.text = "org.example.probe"
        extQso.checked = true; extTracker.checked = false
        extensionCreate.clicked()
        Qt.callLater(() => {
            const row = extensionKeys.itemAt(0), grants = decolog.apiExtensionCredentials
            console.warn("PROBE extension create=" + (grants.length === 1 && !!row && grants[0].permissions.indexOf("qso.read") >= 0) + " error=" + extensionError.text.length)
            if (!row || !grants.length) return
            const token = grants[0].token
            function query(path, callback) {
                const req = new XMLHttpRequest()
                req.onreadystatechange = function() { if (req.readyState === XMLHttpRequest.DONE) callback(req.status) }
                req.open("GET", "http://127.0.0.1:" + decolog.apiPort + path)
                req.setRequestHeader("X-DecoDXLog-Token", token)
                req.send()
            }
            query("/api/v1/qsos", qsoStatus => query("/api/v1/tracker", trackerStatus => {
                row.revokeKey()
                query("/api/v1/qsos", revokedStatus => {
                    console.warn("PROBE extension access=" + qsoStatus + "," + trackerStatus + "," + revokedStatus)
                    console.warn("PROBE extension revoke=" + (decolog.apiExtensionCredentials.length === 0) + " error=" + extensionError.text.length)
                })
            }))
        })
    }
    function loadApiPending() { apiPendingLogPath=String(decolog.currentLogInfo().path || ""); apiPendingReview=decolog.unresolvedApiRequests(apiPendingCursors[apiPendingPage]); apiPendingShown=true }
    function probeApiDispatchReview() {
        apiDispatchButton.clicked()
        Qt.callLater(() => {
            const row=apiDispatchRepeater.itemAt(0)
            console.warn("PROBE API dispatch rows=" + (root.apiDispatchReview.rows || []).length + " row=" + !!row
                         + " contacts=" + (row ? (row.modelData.contacts || []).length : 0)
                         + " canMark=" + (row ? !!row.modelData.reviewToken : false)
                         + " call=" + (row && row.modelData.contacts.length ? row.modelData.contacts[0].call : "")
                         + " state=" + (row && row.modelData.contacts.length ? row.modelData.contacts[0].state : ""))
        })
    }
    function probeApiDispatchPages(confirm) {
        apiDispatchButton.clicked()
        Qt.callLater(() => {
            const row=apiDispatchRepeater.itemAt(0)
            if (!row) { console.warn("PROBE dispatch pages missing"); return }
            row.loadContactPage(0)
            const first=(row.contactPage.contacts || []).length
            const before=row.canMarkLarge
            row.loadContactPage(10)
            console.warn("PROBE dispatch pages first=" + first + " second=" + (row.contactPage.contacts || []).length
                         + " call=" + ((row.contactPage.contacts || [])[0] || {}).call
                         + " canMarkBefore=" + before + " canMarkAfter=" + row.canMarkLarge + " error=" + (row.contactPage.error || ""))
            if (confirm && row.canMarkLarge) {
                apiDispatchConfirm.rowId=row.modelData.rowId
                apiDispatchConfirm.reviewToken=row.contactSnapshot
                apiDispatchConfirm.logPath=root.apiDispatchLogPath
                apiDispatchConfirm.buttonClicked(MessageDialog.No, 0)
                console.warn("PROBE dispatch cancel rows=" + (root.apiDispatchReview.rows || []).length)
                apiDispatchConfirm.buttonClicked(MessageDialog.Yes, 0)
                console.warn("PROBE dispatch confirm rows=" + (root.apiDispatchReview.rows || []).length + " message=" + root.apiDispatchMessage)
            }
        })
    }
    function probeApiPendingReview() {
        apiPendingButton.clicked()
        Qt.callLater(() => {
            const row=apiPendingRepeater.itemAt(0)
            console.warn("PROBE API pending rows=" + (root.apiPendingReview.rows || []).length + " row=" + !!row
                         + " contacts=" + (row ? (row.modelData.contacts || []).length : 0)
                         + " call=" + (row && row.modelData.contacts.length ? row.modelData.contacts[0].call : "")
                         + " truncated=" + (row ? !!row.modelData.truncated : false) + " canMark=" + (row ? row.probeCanMark() : false))
            if (row) console.warn("PROBE API pending contact=" + row.probeContactText())
            if (row) console.warn("PROBE API pending warning=" + row.probeWarningText())
            if (root.probeApiMark && row) {
                row.probeMark(); apiRequestReview.buttonClicked(MessageDialog.No,0); apiRequestReview.close()
                console.warn("PROBE API review cancel count=" + (decolog.unresolvedApiRequests("").rows || []).length)
                row.probeMark(); apiRequestReview.buttonClicked(MessageDialog.Yes,0)
                console.warn("PROBE API review saved count=" + (root.apiPendingReview.rows || []).length + " message=" + root.apiReviewMessage)
                return
            }
            if (apiPendingNext.enabled) {
                apiPendingNext.clicked()
                console.warn("PROBE API pending next rows=" + (root.apiPendingReview.rows || []).length + " page=" + root.apiPendingPage)
                apiPendingPrevious.clicked()
                console.warn("PROBE API pending back rows=" + (root.apiPendingReview.rows || []).length + " page=" + root.apiPendingPage)
            }
        })
    }

    // La pillola «c'e' una versione nuova» apre la finestra dell'aggiornamento,
    // che sta in Main: da qui si chiede e basta.
    signal updateRequested()
    signal flushSettingsForTransfer()
    signal restoreRequested()

    title: qsTr("Setup")
    dotColor: Theme.secondaryColor
    // Larga quanto serve alla pagina piu' fitta: in italiano le etichette sono
    // piu' lunghe, e una pagina stretta finiva sopra la colonna di sinistra.
    dialogKey: "setup"
    minimumBodyWidth: 940
    minimumBodyHeight: 660
    width: 960
    height: 720

    readonly property var pages: [qsTr("General"), qsTr("Theme & density"), qsTr("Decodium link"),
                                  qsTr("Sync & Cloud"), qsTr("QSL services"), qsTr("Callbook"),
                                  qsTr("Radio (CAT)"), qsTr("Rotor"), qsTr("Backup"), qsTr("Callsign lists")]

    MessageDialog {
        id: apiRequestReview
        property string rowId: ""
        property string reviewToken: ""
        property string logPath: ""
        title: qsTr("Mark API request reviewed")
        text: qsTr("Have you checked the original request, the log and any external effects? This records that you reviewed an unknown outcome; it does not modify or resend any QSO. The reviewed key remains blocked without automatic expiry. Do not retry blindly with another key.")
        buttons: MessageDialog.Yes | MessageDialog.No
        onButtonClicked: function(button, role) {
            if (button !== MessageDialog.Yes) return
            const error=decolog.markApiRequestReviewed(rowId,reviewToken,logPath)
            root.apiReviewMessage=error || qsTr("Review recorded; the original outcome remains unknown.")
            root.loadApiPending()
        }
    }

    MessageDialog {
        id: apiDispatchConfirm
        property string rowId: ""
        property string reviewToken: ""
        property string logPath: ""
        title: qsTr("Review uncertain API notifications")
        text: qsTr("Have you checked these contacts and the affected services? The delivery outcome can remain unknown. This clears the warning without sending anything and retains the recorded API response for another 30 days.")
        buttons: MessageDialog.Yes | MessageDialog.No
        onButtonClicked: function(button, role) {
            if (button !== MessageDialog.Yes) return
            const error=decolog.acknowledgeApiDispatch(rowId,reviewToken,logPath)
            root.apiDispatchMessage=error || qsTr("Warning cleared; delivery may still be unknown.")
            root.loadApiDispatches()
        }
    }

    MessageDialog {
        id: lotwCheckpointReview
        property string nonce: ""
        title: qsTr("Review LoTW batch")
        text: qsTr("After an application crash, TQSL may still be running; wait until it stops. Clear this checkpoint only after checking the original batch in LoTW and correcting local QSO statuses. Clearing does not mark any QSO as sent and can allow another upload.")
        buttons: MessageDialog.Yes | MessageDialog.No
        onButtonClicked: function(button, role) { if (button === MessageDialog.Yes) decolog.qsl.acknowledgeLotwPending(nonce) }
    }

    MessageDialog {
        id: hrdLogCheckpointReview
        property string nonce: ""
        title: qsTr("Review HRDLog request")
        text: qsTr("Check the original QSO in HRDLog and correct its local status before clearing this warning. Clearing it does not mark the QSO as sent and can permit another request.")
        buttons: MessageDialog.Yes | MessageDialog.No
        onButtonClicked: function(button, role) { if (button === MessageDialog.Yes) decolog.qsl.acknowledgeHrdLogPending(nonce) }
    }

    MessageDialog {
        id: wavelogCheckpointReview
        property string nonce: ""
        title: qsTr("Review Wavelog request")
        text: qsTr("Check the original QSO in the Wavelog station identified below and correct its local status before clearing this warning. Clearing it does not mark the QSO as sent and can permit another request.")
        buttons: MessageDialog.Yes | MessageDialog.No
        onButtonClicked: function(button, role) { if (button === MessageDialog.Yes) decolog.qsl.acknowledgeWavelogPending(nonce) }
    }

    MessageDialog {
        id: crxCheckpointReview
        property string nonce: ""
        title: qsTr("Review CRX request")
        text: qsTr("Check the original QSO in the remote CRX log and correct its local status before clearing this warning. Clearing it does not mark the QSO as sent and permits another request.")
        buttons: MessageDialog.Yes | MessageDialog.No
        onButtonClicked: function(button, role) { if (button === MessageDialog.Yes) decolog.qsl.acknowledgeCrxPending(nonce) }
    }
    MessageDialog {
        id: crxCheckpointRecovery
        property string nonce: ""
        title: qsTr("Recover CRX request without original log")
        text: qsTr("Use this only if the original log file is unavailable or was replaced. Have you checked the remote CRX log? This records your review, clears the warning and permits another request. It does not update any local QSO; a retry may create a duplicate.")
        buttons: MessageDialog.Yes | MessageDialog.No
        onButtonClicked: function(button, role) { if (button === MessageDialog.Yes) decolog.qsl.recoverCrxPendingWithoutOriginal(nonce) }
    }

    function probeHrdLogCheckpoint() {
        const flick=pageScroll.contentItem
        root.scrollTo(hrdLogCheckpointNote.mapToItem(flick,0,0).y + flick.contentY - 80)
        console.warn("PROBE hrdLogCheckpoint shown=" + hrdLogCheckpointNote.visible + " call=" + hrdLogCheckpointNote.text.includes("K1ABC") + " action=" + hrdLogCheckpointButton.visible + " details=" + (hrdLogCheckpointNote.text.includes("20261101") && hrdLogCheckpointNote.text.includes("1200") && hrdLogCheckpointNote.text.includes("20m")))
        hrdLogCheckpointButton.clicked()
        console.warn("PROBE hrdLogCheckpoint confirm=" + hrdLogCheckpointReview.visible)
        hrdLogCheckpointReview.close()
        console.warn("PROBE hrdLogCheckpoint cancelled=" + !!decolog.qsl.hrdLogPendingInfo.pending)
        hrdLogCheckpointButton.clicked()
        hrdLogCheckpointReview.buttonClicked(MessageDialog.Yes, 0)
        console.warn("PROBE hrdLogCheckpoint cleared=" + !decolog.qsl.hrdLogPendingInfo.pending)
    }
    function probeWavelogCheckpoint() {
        const flick=pageScroll.contentItem
        root.scrollTo(wavelogCheckpointNote.mapToItem(flick,0,0).y + flick.contentY - 80)
        console.warn("PROBE wavelogCheckpoint shown=" + wavelogCheckpointNote.visible + " call=" + wavelogCheckpointNote.text.includes("K1ABC") + " target=" + wavelogCheckpointNote.text.includes("example.test") + " action=" + wavelogCheckpointButton.visible)
        wavelogCheckpointButton.clicked(); console.warn("PROBE wavelogCheckpoint confirm=" + wavelogCheckpointReview.visible)
        wavelogCheckpointReview.close(); console.warn("PROBE wavelogCheckpoint cancelled=" + !!decolog.qsl.wavelogPendingInfo.pending)
        wavelogCheckpointButton.clicked(); wavelogCheckpointReview.buttonClicked(MessageDialog.Yes, 0)
        console.warn("PROBE wavelogCheckpoint cleared=" + !decolog.qsl.wavelogPendingInfo.pending)
    }
    function probeCrxCheckpoint() {
        const flick=pageScroll.contentItem
        root.scrollTo(crxCheckpointNote.mapToItem(flick,0,0).y + flick.contentY - 80)
        console.warn("PROBE crxCheckpoint shown=" + crxCheckpointNote.visible + " call=" + crxCheckpointNote.text.includes("K1ABC") + " action=" + crxCheckpointButton.visible + " ids=" + (crxCheckpointIds.text.includes("123") && crxCheckpointIds.text.includes("457")))
        crxCheckpointButton.clicked()
        console.warn("PROBE crxCheckpoint confirm=" + crxCheckpointReview.visible)
        crxCheckpointReview.close()
        console.warn("PROBE crxCheckpoint cancelled=" + !!decolog.qsl.crxPendingInfo.pending)
        crxCheckpointButton.clicked()
        crxCheckpointReview.buttonClicked(MessageDialog.Yes, 0)
        console.warn("PROBE crxCheckpoint cleared=" + !decolog.qsl.crxPendingInfo.pending)
    }
    function probeCrxRecovery() {
        console.warn("PROBE crxRecovery historyBefore=" + crxRecoveryHistory.visible)
        crxRecoveryButton.clicked()
        console.warn("PROBE crxRecovery confirm=" + crxCheckpointRecovery.visible)
        crxCheckpointRecovery.close()
        console.warn("PROBE crxRecovery cancelled=" + !!decolog.qsl.crxPendingInfo.pending)
        crxRecoveryButton.clicked()
        crxCheckpointRecovery.buttonClicked(MessageDialog.Yes, 0)
        console.warn("PROBE crxRecovery cleared=" + !decolog.qsl.crxPendingInfo.pending)
        console.warn("PROBE crxRecovery historyAfter=" + crxRecoveryHistory.visible + " call=" + crxRecoveryHistoryText.text.includes("K1ABC"))
    }

    function probeLotwCheckpoint(viewOnly) {
        const flick=pageScroll.contentItem
        root.scrollTo(lotwCheckpointNote.mapToItem(flick,0,0).y + flick.contentY - 80)
        if (viewOnly) return
        console.warn("PROBE lotwCheckpoint shown=" + lotwCheckpointNote.visible + " count=" + decolog.qsl.lotwPendingInfo.count
                     + " call=" + lotwCheckpointList.text.includes("K1ABC") + " action=" + lotwCheckpointButton.visible)
        lotwCheckpointButton.clicked()
        console.warn("PROBE lotwCheckpoint confirm=" + lotwCheckpointReview.visible)
        lotwCheckpointReview.close()
        console.warn("PROBE lotwCheckpoint cancelled=" + !!decolog.qsl.lotwPendingInfo.pending)
        lotwCheckpointButton.clicked()
        lotwCheckpointReview.buttonClicked(MessageDialog.Yes, 0)
        console.warn("PROBE lotwCheckpoint cleared=" + !decolog.qsl.lotwPendingInfo.pending)
    }

    // Per le prove: la meta' di sotto di una pagina lunga si vede solo
    // scorrendo, e una prova non ha un dito da passare sulla rotella.
    function scrollToBottom() {
        const flick = pageScroll.contentItem
        flick.contentY = Math.max(0, flick.contentHeight - flick.height)
    }
    // Per le prove: la pagina scorsa di `y` pixel.
    function scrollTo(y) {
        const flick = pageScroll.contentItem
        flick.contentY = Math.max(0, Math.min(y, flick.contentHeight - flick.height))
    }
    function probePageScrollReset() {
        root.page = 4
        Qt.callLater(() => {
            root.scrollToBottom()
            const before = pageScroll.contentItem.contentY
            root.page = 0
            Qt.callLater(() => console.warn("PROBE setup scroll before=" + before + " after=" + pageScroll.contentItem.contentY))
        })
    }
    function probeRoutingControls() {
        const index=decolog.bands.indexOf("2m")
        const radio=radioRouteRepeater.itemAt(index), rotor=rotorRouteRepeater.itemAt(index)
        if (!radio || !rotor) { console.warn("PROBE routeconfig controls=false"); return }
        radio.routeControl.currentIndex=2; radio.routeControl.activated(2)
        rotor.routeControl.currentIndex=2; rotor.routeControl.activated(2)
        rotor.offsetControl.text="30"; rotor.offsetControl.editingFinished()
        console.warn("PROBE routeconfig radio="+decolog.cluster.bandRadioRoutes["2m"]+" rotor="+decolog.cluster.bandRotorRoutes["2m"]+" offset="+decolog.so2r.rotor2Offsets["2m"])
    }

    onOpened: {
        root.settingsTransferPending = decolog.pendingSettingsImport()
        root.apiPendingShown = false; root.apiPendingReview = ({})
        portField.text = decolog.udpPort
        groupField.text = decolog.multicastGroup
        forwardField.text = decolog.udpForward
        n1mmField.text = decolog.n1mmPort
        apiField.text = decolog.apiPort
        serverField.text = decolog.cloud.server
        backupDirField.text = decolog.backupDir
        backupTimeField.text = decolog.backupTime
        keepField.text = decolog.backupKeep
    }

    // Una macro scritta e mai uscita dal suo campo si salva lo stesso.
    onClosed: setupMacros.commit()

    Connections {
        target: decolog
        function onLogChanged() { root.apiPendingShown=false; root.apiPendingReview=({}); root.apiDispatchShown=false; root.apiDispatchReview=({}) }
        function onDxccBatchFinished(historical, changed, failed) {
            ctyNote.text = qsTr("%1 QSO updated, %2 failed; previous versions remain in history.").arg(changed).arg(failed)
        }
    }

    function apply() {
        setupMacros.commit()
        const port = parseInt(portField.text)
        const n1mm = parseInt(n1mmField.text)
        const api = parseInt(apiField.text)
        root.importedNetworkMessage = decolog.applyNetworkSettings(isNaN(port) ? decolog.udpPort : port,
            groupField.text.trim(), forwardField.text.trim(), isNaN(n1mm) ? 0 : n1mm, isNaN(api) ? 0 : api)
        if (root.importedNetworkMessage) return false
        decolog.cloud.server = serverField.text.trim()
        decolog.backupDir = backupDirField.text.trim()
        decolog.backupTime = backupTimeField.text.trim()
        const keep = parseInt(keepField.text)
        if (!isNaN(keep))
            decolog.backupKeep = keep
        return true
    }

    // Cancellare tutto non si fa con un clic: si scrive DELETE, come su GitHub.
    Popup {
        id: purgeCloudDialog
        function openDialog() { purgeWord.text = ""; open(); purgeWord.forceActiveFocus() }
        anchors.centerIn: Overlay.overlay
        modal: true
        padding: 16
        closePolicy: Popup.CloseOnEscape
        background: Rectangle { color: Theme.panelColor; border.color: Theme.errorColor; radius: 6 }
        contentItem: ColumnLayout {
            spacing: 10
            Text {
                text: qsTr("Empty the Cloud of %1").arg(decolog.cloud.callsign || "—")
                color: Theme.errorColor
                font.pixelSize: 14
                font.bold: true
            }
            Text {
                Layout.maximumWidth: 420
                wrapMode: Text.Wrap
                color: Theme.textPrimary
                text: qsTr("Everything this callsign has on the server goes away: QSO, history, station "
                           + "profiles, settings, sealed credentials. It cannot be undone from here. The "
                           + "log on this computer stays where it is.")
            }
            LabeledField {
                label: qsTr("Write DELETE to confirm")
                StyledTextField {
                    id: purgeWord
                    Layout.preferredWidth: 220
                    uppercase: true
                    Keys.onReturnPressed: if (purgeGo.enabled) purgeGo.clicked()
                }
            }
            RowLayout {
                spacing: 8
                Item { Layout.fillWidth: true }
                GlassButton { text: qsTr("Cancel"); onClicked: purgeCloudDialog.close() }
                GlassButton {
                    id: purgeGo
                    text: qsTr("Empty the Cloud")
                    tone: Theme.errorColor
                    filled: true
                    enabled: purgeWord.text.trim() === "DELETE" && !decolog.cloud.busy
                    onClicked: {
                        purgeCloudDialog.close()
                        decolog.cloud.purgeCloud(purgeWord.text.trim())
                    }
                }
            }
        }
    }

    FileDialog {
        id: settingsExportDialog
        title: qsTr("Export settings")
        fileMode: FileDialog.SaveFile
        defaultSuffix: "json"
        nameFilters: [qsTr("JSON files (*.json)")]
        onAccepted: root.saveSettingsTransfer(selectedFile)
    }
    FileDialog {
        id: settingsImportDialog
        title: qsTr("Review settings file")
        nameFilters: [qsTr("JSON files (*.json)")]
        onAccepted: {
            root.settingsTransferMatches = ({})
            root.settingsTransferFile = selectedFile
            root.settingsTransferPreview = decolog.previewSettingsFile(selectedFile)
            root.settingsTransferMessage = root.settingsTransferPreview.error || ""
        }
    }
    FileDialog {
        id: protectedCredentialsExport
        title: qsTr("Export protected credentials")
        fileMode: FileDialog.SaveFile
        defaultSuffix: "json"
        nameFilters: [qsTr("JSON files (*.json)")]
        onAccepted: {
            const password=credentialTransferPassword.text
            credentialTransferPassword.text=""; credentialTransferConfirm.text=""
            if (credentialTransferPartial.checked)
                decolog.credentialTransfer.exportAvailableFile(selectedFile,password)
            else
                decolog.credentialTransfer.exportFile(selectedFile,password)
            credentialTransferPartial.checked=false
        }
        onRejected: { credentialTransferPassword.text=""; credentialTransferConfirm.text="" }
    }
    FileDialog {
        id: protectedCredentialsImport
        title: qsTr("Import protected credentials")
        fileMode: FileDialog.OpenFile
        nameFilters: [qsTr("JSON files (*.json)")]
        onAccepted: {
            const password=credentialTransferPassword.text
            credentialTransferPassword.text=""; credentialTransferConfirm.text=""
            decolog.credentialTransfer.importFile(selectedFile,password)
        }
        onRejected: { credentialTransferPassword.text=""; credentialTransferConfirm.text="" }
    }
    FileDialog {
        id: ctyDialog
        title: qsTr("cty.csv from country-files.com")
        nameFilters: [qsTr("cty.csv (*.csv)")]
        onAccepted: {
            const error = decolog.installCountries(selectedFile)
            ctyNote.text = error.length ? error : qsTr("cty.csv %1 in use.").arg(decolog.countriesVersion)
        }
    }

    FileDialog {
        id: tqslDialog
        title: qsTr("TQSL program")
        nameFilters: [qsTr("Programs (*.exe)"), qsTr("All files (*)")]
        onAccepted: decolog.qsl.tqslPath = decolog.localPath(selectedFile)
    }

    FileDialog {
        id: watchDialog
        title: qsTr("An ADIF log to keep an eye on")
        nameFilters: [qsTr("ADIF logs (*.adi *.adif)"), qsTr("All files (*)")]
        onAccepted: decolog.addAdifWatch(decolog.localPath(selectedFile), "")
    }

    FileDialog {
        id: decodiumLogDialog
        title: qsTr("Decodium log file")
        nameFilters: [qsTr("ADIF logs (*.adi *.adif)"), qsTr("All files (*)")]
        onAccepted: decolog.decodiumLogPath = decolog.localPath(selectedFile)
    }

    FolderDialog {
        id: folderDialog
        title: qsTr("Backup folder")
        onAccepted: backupDirField.text = decolog.localPath(selectedFolder)
    }

    component Tile: StatTile { Layout.fillWidth: true }
    component Note: Text {
        Layout.fillWidth: true
        wrapMode: Text.Wrap
        color: Theme.textSecondary
        font.pixelSize: 12
    }
    body: ColumnLayout {
        spacing: 0

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            // ── Navigazione ─────────────────────────────────────────────────
            ColumnLayout {
                Layout.preferredWidth: 190
                Layout.minimumWidth: 190
                Layout.fillHeight: true
                Layout.margins: 8
                spacing: 2
                Repeater {
                    model: root.pages
                    AbstractButton {
                        id: navItem
                        required property string modelData
                        required property int index
                        readonly property bool active: root.page === index
                        Accessible.name: modelData
                        Accessible.selected: active
                        Layout.fillWidth: true
                        implicitHeight: 30
                        contentItem: Text {
                            leftPadding: 10
                            verticalAlignment: Text.AlignVCenter
                            text: navItem.modelData
                            color: navItem.active ? Theme.primaryColor : Theme.textSecondary
                            font.family: Theme.monoFamily
                            font.pixelSize: 12
                            font.bold: true
                        }
                        background: Rectangle {
                            radius: 4
                            color: navItem.active ? Theme.glassOverlay : navItem.hovered ? Qt.rgba(Theme.primaryColor.r, Theme.primaryColor.g, Theme.primaryColor.b, 0.08) : "transparent"
                            border.width: navItem.visualFocus ? 3 : navItem.active ? 1 : 0
                            border.color: Theme.primaryColor
                        }
                        onClicked: root.page = index
                    }
                }
                Item { Layout.fillHeight: true }
            }
            Rectangle { Layout.fillHeight: true; implicitWidth: 1; color: Theme.borderSoft }

            // La pagina scorre. Senza, una pagina lunga spingeva i pulsanti
            // «Annulla» e «Applica» fuori dalla finestra, e la meta' di sotto
            // non si raggiungeva in nessun modo.
            ScrollView {
                id: pageScroll
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumWidth: 0
                Layout.minimumHeight: 0
                padding: 14
                clip: true
                contentWidth: availableWidth
                ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                ScrollBar.vertical: PanelScrollBar {}

            StackLayout {
                id: pageStack
                // La riga non si allunga all'infinito: su uno schermo largo un
                // campo lungo un metro non si legge meglio, si legge peggio.
                readonly property real pageWidth: Math.min(920, pageScroll.availableWidth)
                readonly property Item current: pageStack.children[root.page] || null
                width: pageWidth
                x: Math.max(0, (pageScroll.availableWidth - pageWidth) / 2)
                height: Math.max(pageScroll.availableHeight,
                                 current ? current.implicitHeight : 0)
                clip: true
                currentIndex: root.page

                // ── General ─────────────────────────────────────────────────
                ColumnLayout {
                    spacing: 12
                    SectionTitle { text: qsTr("This copy of DecoDXLog") }
                    Note {
                        text: qsTr("DecoDXLog %1 · Qt %2 · %3").arg(decolog.version).arg(decolog.qtVersion).arg(decolog.buildInfo)
                    }

                    SectionTitle { text: qsTr("Transfer settings") }
                    Note { text: qsTr("Export portable settings and station profiles to JSON. Passwords are excluded. Some settings and external resources are not yet included; keep a full backup of your log.") }
                    Note { id: settingsScopeNotice; text: qsTr("Contest and activation sessions, their serial numbers, and local API access keys stay with the original log or computer. Keep a log backup and create new API keys on the destination.") }
                    Note { text: qsTr("The settings file can contain identifying details of QSOs referenced by award claims.") }
                    RowLayout {
                        GlassButton { text: qsTr("Export settings…"); onClicked: settingsExportDialog.open() }
                        GlassButton { text: qsTr("Review settings file…"); onClicked: settingsImportDialog.open() }
                    }
                    Note { visible: !!root.settingsTransferPending.pending; text: qsTr("A settings import is pending for: %1").arg(root.settingsTransferPending.logPath || "") }
                    Note { id: pendingSettingsError; visible: !!root.settingsTransferPending.pending && !!root.settingsTransferPending.error; text: root.settingsTransferPending.error || "" }
                    GlassButton {
                        id: transferCancel
                        visible: !!root.settingsTransferPending.pending
                        text: qsTr("Cancel pending settings import")
                        onClicked: {
                            const error = decolog.cancelSettingsImport()
                            root.settingsTransferMessage = error || qsTr("Pending settings import cancelled.")
                            root.settingsTransferPending = decolog.pendingSettingsImport()
                        }
                    }
                    Note { visible: !!root.settingsTransferPreview.fingerprint; text: qsTr("Portable settings: %1 · Device settings: %2 · Station profiles: %3 (%4 new) · Resources: %5. Existing profiles and conflicting resources are kept.").arg(root.settingsTransferPreview.portableCount || 0).arg(root.settingsTransferPreview.deviceCount || 0).arg(root.settingsTransferPreview.profileCount || 0).arg(root.settingsTransferPreview.newProfileCount || 0).arg(root.settingsTransferPreview.resourceCount || 0) }
                    Note { visible: !!root.settingsTransferPreview.fingerprint; text: qsTr("Saved reports: %1 · Contest goals: %2 · DX campaigns: %3 · QSL costs: %4 · QSL selections: %5 · Current activity report: %6. Existing items with the same identity are kept.").arg(root.settingsTransferPreview.savedReportCount || 0).arg(root.settingsTransferPreview.contestGoalCount || 0).arg(root.settingsTransferPreview.campaignCount || 0).arg(root.settingsTransferPreview.qslCostCount || 0).arg(root.settingsTransferPreview.qslSelectionCount || 0).arg(root.settingsTransferPreview.hasActivityReport ? qsTr("yes") : qsTr("no")) }
                    Note { id: awardClaimNotice; visible: !!root.settingsTransferPreview.fingerprint; text: qsTr("Award claims: %1 · ready: %2 · already present: %3 · with missing QSOs: %4. These counts are checked again at import; see the activity log for skipped claims.").arg(root.settingsTransferPreview.awardClaimCount || 0).arg(root.settingsTransferPreview.awardClaimsReady || 0).arg(root.settingsTransferPreview.awardClaimsExisting || 0).arg(root.settingsTransferPreview.awardClaimsMissing || 0) }
                    Note { visible: !!root.settingsTransferPreview.fingerprint && (root.settingsTransferPreview.awardClaimsMissing || 0) > 0; textFormat: Text.PlainText; text: qsTr("Claims with missing QSOs (first five): %1").arg((root.settingsTransferPreview.awardClaimsMissingDetails || []).join(", ")) }
                    Note { visible: !!root.settingsTransferPreview.fingerprint && (root.settingsTransferPreview.awardClaimSuggestions || []).length > 0; textFormat: Text.PlainText; text: qsTr("Possible matching QSOs (candidate count in parentheses): %1. Suggestions are not linked automatically.").arg((root.settingsTransferPreview.awardClaimSuggestions || []).join(", ")) }
                    Note { visible: !!root.settingsTransferPreview.fingerprint && (root.settingsTransferPreview.awardClaimChoices || []).length > 0; text: qsTr("Review each suggested QSO before choosing it. Only selected matches are imported; changed or deleted QSOs stop the import.") }
                    RowLayout {
                        visible: (root.settingsTransferPreview.awardClaimChoices || []).length > 10
                        GlassButton { text: qsTr("Previous"); enabled: root.settingsMatchPage > 0; onClicked: --root.settingsMatchPage }
                        Note { text: qsTr("Page %1 of %2").arg(root.settingsMatchPage + 1).arg(Math.ceil((root.settingsTransferPreview.awardClaimChoices || []).length / 10)) }
                        GlassButton { text: qsTr("Next"); enabled: (root.settingsMatchPage + 1) * 10 < (root.settingsTransferPreview.awardClaimChoices || []).length; onClicked: ++root.settingsMatchPage }
                    }
                    Repeater {
                        id: matchRepeater
                        model: (root.settingsTransferPreview.awardClaimChoices || []).slice(root.settingsMatchPage * 10, (root.settingsMatchPage + 1) * 10)
                        delegate: ColumnLayout {
                            required property var modelData
                            property alias selector: matchSelector
                            Layout.fillWidth: true
                            Note { textFormat: Text.PlainText; text: modelData.label }
                            StyledComboBox {
                                id: matchSelector
                                Layout.fillWidth: true
                                model: [qsTr("Do not associate")].concat(modelData.candidates.map(function(row) { return row.label }))
                                currentIndex: {
                                    const selected = root.settingsTransferMatches[modelData.sourceUuid]
                                    const index = modelData.candidates.findIndex(function(row) { return row.uuid === selected })
                                    return index + 1
                                }
                                onActivated: function(index) {
                                    const next = Object.assign({}, root.settingsTransferMatches)
                                    if (index > 0) next[modelData.sourceUuid] = modelData.candidates[index - 1].uuid
                                    else delete next[modelData.sourceUuid]
                                    root.settingsTransferMatches = next
                                }
                            }
                        }
                    }
                    Note { visible: !!root.settingsTransferPreview.fingerprint && !!root.settingsTransferPreview.hasActivityReport; text: qsTr("The imported activity report replaces the current report filter in this log.") }
                    Note { visible: !!root.settingsTransferPreview.fingerprint; text: qsTr("Excluded from export: %1 credential-related entries and %2 unclassified entries.").arg(root.settingsTransferPreview.omittedSensitiveCount || 0).arg(root.settingsTransferPreview.omittedUnknownCount || 0) }
                    Note { visible: !!root.settingsTransferPreview.fingerprint; text: qsTr("Imported portable settings replace the corresponding settings on this computer when you restart.") }
                    Note {
                        id: backupRetentionNotice
                        visible: !!root.settingsTransferPreview.fingerprint && (root.settingsTransferPreview.portableKeys || []).indexOf("backup/keep") >= 0
                        text: qsTr("This file includes the number of backups to keep. A lower number can remove older backup copies during future cleanup. Check the backup settings after import.")
                    }
                    Note { visible: !!root.settingsTransferPreview.fingerprint; text: qsTr("Saved log filters are merged by name. Existing conflicting filters are kept; filters from older files with an unidentifiable station are skipped.") }
                    Note { visible: !!root.settingsTransferPreview.fingerprint; text: qsTr("Existing CRX logbook and Wavelog station selections are kept when these services are already configured here.") }
                    Note { visible: !!root.settingsTransferPreview.fingerprint; text: qsTr("An existing cloud account keeps its server and synchronization preferences.") }
                    Note { visible: !!root.settingsTransferPreview.fingerprint; text: qsTr("Cluster sources are merged by identity. Login commands are included only in the protected credentials file; restart after importing settings and disable the matching source before restoring commands.") }
                    ToggleSwitch { id: transferDevice; visible: !!root.settingsTransferPreview.fingerprint; checked: false; text: qsTr("Include device settings (review ports and paths after import)") }
                    Note { visible: transferDevice.visible && transferDevice.checked; text: qsTr("Imported watched files and Decodium recovery are disabled until you review their paths. CAT sharing, automatic rotor following and band routing also stay off.") }
                    Note { visible: transferDevice.visible && transferDevice.checked && (root.settingsTransferPreview.deviceKeys || []).indexOf("n1mm/port") >= 0; text: qsTr("The imported N1MM port waits for review in the connection settings; the local port is kept.") }
                    Note { visible: transferDevice.visible && transferDevice.checked && (root.settingsTransferPreview.deviceKeys || []).indexOf("api/port") >= 0; text: qsTr("The imported local API port waits for review in the connection settings; the local port is kept.") }
                    Note { visible: transferDevice.visible && transferDevice.checked && ["udp/port", "udp/multicastGroup", "udp/forward"].some(function(key) { return (root.settingsTransferPreview.deviceKeys || []).indexOf(key) >= 0 }); text: qsTr("Imported UDP addresses and port wait for review in the connection settings; local values are kept.") }
                    Note { visible: transferDevice.visible && transferDevice.checked && ["decolink/enabled", "decolink/port", "hamhublink/enabled", "hamhublink/port"].some(function(key) { return (root.settingsTransferPreview.deviceKeys || []).indexOf(key) >= 0 }); text: qsTr("Imported DecoLink and HamHub settings wait for review in the connection settings; local values are kept.") }
                    Note { visible: transferDevice.visible && transferDevice.checked; text: qsTr("Radio profiles are merged by identity. Existing profiles and the active local selection are kept.") }
                    Note { visible: transferDevice.visible && transferDevice.checked; text: qsTr("Existing window mirrors are kept. Imported mirrors start with mouse forwarding disabled; review their target before enabling it.") }
                    GlassButton {
                        id: transferPrepare
                        visible: !!root.settingsTransferPreview.fingerprint
                        text: qsTr("Prepare import for next start")
                        onClicked: {
                            const error = decolog.stageSettingsFile(root.settingsTransferFile, root.settingsTransferPreview.fingerprint, transferDevice.checked, root.settingsTransferMatches)
                            root.settingsTransferMessage = error || qsTr("Import prepared. Close and reopen DecoDXLog with this log to apply it.")
                            if (!error) { root.settingsTransferPreview = ({}); root.settingsTransferMatches = ({}); root.settingsTransferPending = decolog.pendingSettingsImport() }
                        }
                    }
                    Note { id: settingsTransferResult; visible: !!root.settingsTransferMessage; text: root.settingsTransferMessage }
                    SectionTitle { text: qsTr("Protected service credentials") }
                    Note { text: qsTr("Optional separate encrypted file for service accounts, including station-specific accounts. Import station profiles first. Existing credentials stay unchanged. Automatic QSL uploads are paused during import and can be re-enabled afterwards.") }
                    Note { id: credentialTransferCloudNote; text: qsTr("The DecoDXLog Cloud sign-in is not included. Sign in again on the destination computer after importing.") }
                    Note { text: qsTr("If a HamHub credential is imported, the HamHub link stays off until you enable it again.") }
                    Note { text: qsTr("New cluster sources are imported disabled. Restore their credentials and commands, then enable them when ready. Existing sources are unchanged.") }
                    Note { text: qsTr("The protected file also contains cluster login commands. Import settings and restart first, then disable each matching cluster source before restoring commands. Restored commands are stored in the normal settings file.") }
                    Note { text: qsTr("A restored legacy Club Log application API key is saved in the system keystore. Older existing keys may still be in the normal settings file.") }
                    ToggleSwitch { id: credentialTransferPartial; checked: false; text: qsTr("Export available credentials even if some need review") }
                    Note { id: credentialTransferPartialNote; visible: credentialTransferPartial.checked; text: qsTr("The file will be incomplete if credentials are unavailable. They remain unchanged on this computer; the result reports how many were omitted.") }
                    Note { visible: !decolog.credentialTransfer.available; text: qsTr("Protected credential transfer needs the system keychain and OpenSSL.") }
                    RowLayout {
                        Layout.fillWidth: true
                        StyledTextField { id: credentialTransferPassword; Layout.fillWidth: true; echoMode: TextInput.Password
                            inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoPredictiveText; maximumLength: 1024
                            placeholderText: qsTr("File password (at least 12 characters for export)") }
                        StyledTextField { id: credentialTransferConfirm; Layout.fillWidth: true; echoMode: TextInput.Password
                            inputMethodHints: Qt.ImhSensitiveData | Qt.ImhNoPredictiveText; maximumLength: 1024
                            placeholderText: qsTr("Repeat password for export") }
                    }
                    RowLayout {
                        GlassButton { id: protectedCredentialsExportButton; text: qsTr("Export protected credentials…"); enabled: decolog.credentialTransfer.available && !decolog.credentialTransfer.busy
                            && credentialTransferPassword.text.length >= 12 && credentialTransferPassword.text === credentialTransferConfirm.text
                            onClicked: protectedCredentialsExport.open() }
                        GlassButton { id: protectedCredentialsImportButton; text: qsTr("Import protected credentials…"); enabled: decolog.credentialTransfer.available && !decolog.credentialTransfer.busy
                            && credentialTransferPassword.text.length > 0
                            onClicked: protectedCredentialsImport.open() }
                    }
                    Note { visible: !!decolog.credentialTransfer.message; text: decolog.credentialTransfer.message }

                    SectionTitle { text: qsTr("Log file") }
                    RowLayout {
                        Layout.fillWidth: true
                        StyledTextField { Layout.fillWidth: true; readOnly: true; text: decolog.databasePath }
                        GlassButton { text: qsTr("Open folder"); onClicked: decolog.openDatabaseFolder() }
                    }
                    Note { text: qsTr("SQLite in WAL mode. To use another file start DecoDXLog with --db <path>.") }
                    SectionTitle { text: qsTr("DXCC entities") }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8
                        Tile { label: qsTr("cty.csv"); value: decolog.countriesVersion || "—" }
                        Tile { label: qsTr("Entities"); value: decolog.countriesEntities }
                        Tile {
                            label: qsTr("QSO without DXCC")
                            value: decolog.missingDxccCount
                            valueColor: decolog.missingDxccCount > 0 ? Theme.warningColor : Theme.textPrimary
                        }
                    }
                    RowLayout {
                        spacing: 8
                        GlassButton {
                            text: qsTr("Fill missing DXCC")
                            tone: Theme.primaryColor
                            filled: true
                            enabled: decolog.missingDxccCount > 0 && decolog.bulkProgress < 0 && !decolog.clublogCty.busy
                            onClicked: if (decolog.fillMissingDxccAsync()) ctyNote.text = qsTr("Updating DXCC in the background…")
                        }
                        GlassButton { text: qsTr("Load newer cty.csv…"); onClicked: ctyDialog.open() }
                    }
                    Note { text: qsTr("CTY.DAT: %1. Updated automatically; CTY.CSV supplies DXCC numbers and remains the fallback.").arg(decolog.countriesDatStatus) }
                    Note {
                        id: ctyNote
                        text: qsTr("Source: %1. Updated files: country-files.com (AD1C). New QSOs from Decodium and manual entries get DXCC, country, zones and continent automatically; imported ADIF is kept as it is.").arg(decolog.countriesSource)
                    }
                    // Le entita' con le date: il cty.xml di Club Log.
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8
                        Tile {
                            label: qsTr("Club Log cty.xml")
                            value: decolog.clublogCty.loaded ? decolog.clublogCty.date : "—"
                        }
                        Tile {
                            label: qsTr("QSOs of another entity on that date")
                            value: decolog.entityFixes.count !== undefined ? decolog.entityFixes.count : "—"
                            valueColor: decolog.entityFixes.count > 0 ? Theme.warningColor : Theme.textPrimary
                        }
                    }
                    RowLayout {
                        spacing: 8
                        GlassButton {
                            text: decolog.clublogCty.busy ? qsTr("Working…") : qsTr("Update cty.xml")
                            enabled: !decolog.clublogCty.busy && decolog.bulkProgress < 0 && decolog.clublogCty.hasKey
                            onClicked: decolog.updateClubLogCty()
                        }
                        GlassButton {
                            text: qsTr("Check the entities with the dates")
                            enabled: decolog.clublogCty.loaded && !decolog.clublogCty.busy && decolog.bulkProgress < 0
                            onClicked: decolog.checkEntitiesByDate()
                        }
                        GlassButton {
                            visible: decolog.entityFixes.count > 0
                            text: qsTr("Correct %1 QSO").arg(decolog.entityFixes.count || 0)
                            tone: Theme.warningColor
                            filled: true
                            enabled: decolog.bulkProgress < 0 && !decolog.clublogCty.busy
                            onClicked: if (decolog.applyEntityFixesAsync()) ctyNote.text = qsTr("Updating DXCC in the background…")
                        }
                    }
                    Repeater {
                        model: decolog.entityFixes.examples || []
                        Text {
                            required property var modelData
                            text: "%1 · %2 · %3 → %4 %5%6".arg(modelData.call).arg(decolog.showDate(modelData.date))
                                  .arg(modelData.from || "—").arg(modelData.to).arg(modelData.name)
                                  .arg(modelData.deleted ? " (" + qsTr("deleted") + ")" : "")
                            color: Theme.textSecondary
                            font.family: Theme.monoFamily
                            font.pixelSize: 11
                        }
                    }
                    Note {
                        text: decolog.clublogCty.status.length ? decolog.clublogCty.status
                              : !decolog.clublogCty.hasKey
                                ? qsTr("With a Club Log personal token or legacy API key (QSL services), DecoDXLog downloads Club Log's cty.xml every week: the entities with their dates, so a QSO of 2005 with PJ2 is the Netherlands Antilles and not Curacao, operations the ARRL did not accept do not count for DXCC, and deleted entities are shown but not counted.")
                                : qsTr("Every week from Club Log. New QSOs get the entity of their date; the check compares the log with the dates and corrects only the DXCC that was empty or set by today's cty.csv — the one written by LoTW or by you stays.")
                    }
                    SectionTitle { text: qsTr("Language") }
                    RowLayout {
                        spacing: 12
                        LabeledField {
                            label: qsTr("Interface")
                            StyledComboBox {
                                Layout.preferredWidth: 240
                                // Le quindici lingue di casa Decodium, ognuna
                                // scritta come la scrive chi la parla: chi cerca
                                // la propria la riconosce senza tradurre niente.
                                readonly property var codes: ["auto", "it", "en", "de", "fr", "es", "ca",
                                                              "nl", "da", "hu", "ro", "lv", "ru", "ja",
                                                              "zh", "zh_TW"]
                                model: [qsTr("Like the system"), "Italiano", "English", "Deutsch",
                                        "Français", "Español", "Català", "Nederlands", "Dansk",
                                        "Magyar", "Română", "Latviešu", "Русский", "日本語",
                                        "简体中文", "繁體中文"]
                                currentIndex: Math.max(0, codes.indexOf(decolog.uiLanguage))
                                onActivated: decolog.uiLanguage = codes[currentIndex]
                            }
                        }
                    }
                    Note { text: qsTr("The new language shows up the next time DecoDXLog starts.") }

                    // ── Aggiornamenti ──────────────────────────────────────
                    SectionTitle { text: qsTr("Updates") }
                    ToggleSwitch {
                        text: qsTr("Look for a new version by itself")
                        checked: decolog.updates.automatic
                        onToggled: decolog.updates.automatic = checked
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 10
                        GlassButton {
                            text: decolog.updates.checking ? qsTr("Looking…") : qsTr("Look now")
                            enabled: !decolog.updates.checking
                            onClicked: decolog.updates.checkNow()
                        }
                        Pill {
                            visible: decolog.updates.available
                            text: qsTr("DecoDXLog %1 is out").arg(decolog.updates.latestVersion)
                            tone: Theme.accentColor
                            interactive: true
                            onClicked: root.updateRequested()
                        }
                        Text {
                            Layout.fillWidth: true
                            text: decolog.updates.status
                            color: Theme.textSecondary
                            font.pixelSize: 11
                            elide: Text.ElideRight
                        }
                    }
                    Note {
                        text: qsTr("Once a day DecoDXLog asks GitHub if there is a newer version, and says so "
                                   + "only when there is. Downloading and installing is up to you: nothing "
                                   + "changes under your feet while you are working. Last look: %1")
                               .arg(decolog.updates.lastCheck.length ? decolog.updates.lastCheck : qsTr("never"))
                    }

                    SectionTitle { text: qsTr("Call info") }
                    ToggleSwitch {
                        text: qsTr("Follow the DX call Decodium is working")
                        checked: decolog.followDxCall
                        onToggled: decolog.followDxCall = checked
                    }
                    SectionTitle { text: qsTr("Duplicates") }
                    RowLayout {
                        spacing: 10
                        LabeledField {
                            label: qsTr("Digital (min)")
                            StyledComboBox {
                                Layout.preferredWidth: 110
                                model: [1, 2, 5, 10]
                                currentIndex: Math.max(0, model.indexOf(decolog.dedupDigitalMinutes))
                                onActivated: decolog.dedupDigitalMinutes = model[currentIndex]
                            }
                        }
                        LabeledField {
                            label: qsTr("Manual (min)")
                            StyledComboBox {
                                Layout.preferredWidth: 110
                                model: [5, 10, 15, 30]
                                currentIndex: Math.max(0, model.indexOf(decolog.dedupManualMinutes))
                                onActivated: decolog.dedupManualMinutes = model[currentIndex]
                            }
                        }
                    }
                    Note { text: qsTr("Same call, band and mode/submode within this window counts as the same QSO.") }
                    Item { Layout.fillHeight: true }
                }

                // ── Theme & density ─────────────────────────────────────────
                ColumnLayout {
                    spacing: 12
                    SectionTitle { text: qsTr("Accessibility") }
                    RowLayout {
                        spacing: 14
                        FieldLabel { text: qsTr("Interface size") }
                        StyledComboBox {
                            Layout.preferredWidth: 240
                            Accessible.name: qsTr("Interface size")
                            Accessible.description: scaleNote.text
                            model: [qsTr("Normal (100%)"), qsTr("Large (125%)"), qsTr("Very large (150%)")]
                            currentIndex: [100, 125, 150].indexOf(Theme.interfaceScale)
                            onActivated: index => Theme.interfaceScale = [100, 125, 150][index]
                        }
                    }
                    Note { id: scaleNote; text: qsTr("Restart DecoDXLog to apply the interface size.") }
                    ToggleSwitch {
                        text: qsTr("High contrast")
                        checked: Theme.highContrast
                        onClicked: Theme.highContrast = checked
                    }
                    ToggleSwitch {
                        text: qsTr("Increased spacing")
                        checked: Theme.increasedSpacing
                        onClicked: Theme.increasedSpacing = checked
                    }
                    GridLayout {
                        columns: 2
                        columnSpacing: 14
                        rowSpacing: 10
                        FieldLabel { text: qsTr("Theme") }
                        StyledComboBox {
                            Layout.preferredWidth: 220
                            model: Theme.availableThemes
                            currentIndex: Theme.availableThemes.indexOf(Theme.currentTheme)
                            onActivated: Theme.currentTheme = currentText
                        }
                        FieldLabel { text: qsTr("Accent (Darkcodium)") }
                        StyledComboBox {
                            Layout.preferredWidth: 220
                            enabled: Theme.currentTheme === "Darkcodium"
                            model: Theme.availableVariants
                            currentIndex: Theme.availableVariants.indexOf(Theme.accentVariant)
                            onActivated: Theme.accentVariant = currentText
                        }
                        FieldLabel { text: qsTr("Density") }
                        StyledComboBox {
                            Layout.preferredWidth: 220
                            model: Theme.availableDensities
                            currentIndex: Theme.availableDensities.indexOf(Theme.density)
                            onActivated: Theme.density = currentText
                        }
                        FieldLabel { text: qsTr("Custom colors") }
                        ToggleSwitch {
                            text: qsTr("Background and text over the theme")
                            checked: Theme.customColorsEnabled
                            onToggled: Theme.customColorsEnabled = checked
                        }
                        FieldLabel { text: qsTr("Background") }
                        StyledTextField {
                            Layout.preferredWidth: 220
                            enabled: Theme.customColorsEnabled
                            placeholderText: "#RRGGBB"
                            text: Theme.customBgColor
                            onEditingFinished: Theme.customBgColor = text
                        }
                        FieldLabel { text: qsTr("Text") }
                        StyledTextField {
                            Layout.preferredWidth: 220
                            enabled: Theme.customColorsEnabled
                            placeholderText: "#RRGGBB"
                            text: Theme.customTextColor
                            onEditingFinished: Theme.customTextColor = text
                        }
                    }
                    Note { text: qsTr("Same themes, accents and densities as Decodium: row %1 px · font %2 px · header %3 px.").arg(Theme.rowHeight).arg(Theme.fontSize).arg(Theme.panelHeight) }

                    // I colori delle righe del log, come quelli dei decode di
                    // Decodium 4: il testo e, se si vuole, il fondo.
                    SectionTitle { text: qsTr("Log row colors") }
                    RowLayout {
                        spacing: 12
                        Text { Layout.preferredWidth: 270; text: qsTr("What the QSO brought"); color: Theme.textSecondary; font.pixelSize: 11 }
                        Text { Layout.preferredWidth: 88; text: qsTr("Text"); color: Theme.textSecondary; font.pixelSize: 11 }
                        Text { text: qsTr("Background"); color: Theme.textSecondary; font.pixelSize: 11 }
                    }
                    Repeater {
                        model: decolog.logColorCategories
                        delegate: RowLayout {
                            required property var modelData
                            spacing: 12
                            Text {
                                Layout.preferredWidth: 270
                                text: modelData.label
                                color: modelData.fgOn ? modelData.fg : Theme.textPrimary
                                font.family: Theme.monoFamily
                                font.pixelSize: 12
                                font.bold: modelData.fgOn
                                Rectangle {
                                    z: -1
                                    anchors.fill: parent
                                    anchors.margins: -2
                                    radius: 3
                                    visible: modelData.bgOn
                                    color: modelData.bg
                                }
                            }
                            ToggleSwitch {
                                checked: modelData.fgOn
                                onToggled: decolog.setLogColor(modelData.key, "fgOn", checked)
                            }
                            ColorSwatch {
                                value: modelData.fg
                                onPicked: (v) => decolog.setLogColor(modelData.key, "fg", v)
                            }
                            ToggleSwitch {
                                checked: modelData.bgOn
                                onToggled: decolog.setLogColor(modelData.key, "bgOn", checked)
                            }
                            ColorSwatch {
                                value: modelData.bg
                                withAlpha: true
                                onPicked: (v) => decolog.setLogColor(modelData.key, "bg", v)
                            }
                        }
                    }
                    RowLayout {
                        spacing: 10
                        GlassButton {
                            text: qsTr("Decodium colors")
                            onClicked: decolog.resetLogColors()
                        }
                        Note {
                            Layout.fillWidth: true
                            text: qsTr("Each QSO takes the first switched-on category that applies, in this order: a "
                                       + "new DXCC wins over a new zone, a new zone over a new grid; then the "
                                       + "confirmation (LoTW before the card, the card before eQSL); then B4. The first "
                                       + "check colors the text, the second the background of the row.")
                        }
                    }
                    Item { Layout.fillHeight: true }
                }

                // ── Decodium link ───────────────────────────────────────────
                ColumnLayout {
                    spacing: 12
                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: Math.max(56, children[0].implicitHeight + 24)
                        radius: 5
                        color: decolog.clientConnected ? Theme.rowMatchBg : "transparent"
                        border.width: 1
                        border.color: decolog.clientConnected ? Theme.accentColor : Theme.glassBorder
                        RowLayout {
                            anchors.fill: parent
                            anchors.margins: 12
                            spacing: 12
                            Led { size: 10; glow: decolog.clientConnected; color: decolog.clientConnected ? Theme.accentColor : Theme.textSecondary }
                            Column {
                                Layout.fillWidth: true
                                Text {
                                    text: decolog.clientConnected ? qsTr("%1 · connected").arg(decolog.clientName)
                                                                  : qsTr("No client heard yet")
                                    color: Theme.textPrimary
                                    font.family: Theme.monoFamily
                                    font.pixelSize: 13
                                    font.bold: true
                                }
                                Text {
                                    text: decolog.udpError.length ? decolog.udpError
                                         : decolog.listening ? qsTr("listening on UDP %1").arg(decolog.udpPort) : qsTr("not listening")
                                    color: decolog.udpError.length ? Theme.errorColor : Theme.textSecondary
                                    font.family: Theme.monoFamily
                                    font.pixelSize: 11
                                }
                            }
                        }
                    }
                    SectionTitle { text: qsTr("Decodium / WSJT-X UDP") }
                    Note { visible: Object.keys(decolog.importedUdpSettings).length > 0; text: qsTr("Imported UDP settings are waiting for review. Loading them below does not change the connection until you press Apply.") }
                    RowLayout {
                        visible: Object.keys(decolog.importedUdpSettings).length > 0
                        GlassButton {
                            id: udpUseImported
                            text: qsTr("Use imported UDP settings")
                            onClicked: {
                                const values=decolog.importedUdpSettings
                                if (values.port !== undefined) portField.text=values.port
                                if (values.multicastGroup !== undefined) groupField.text=values.multicastGroup
                                if (values.forward !== undefined) forwardField.text=values.forward
                            }
                        }
                        GlassButton { text: qsTr("Discard imported UDP settings"); onClicked: root.importedNetworkMessage = decolog.clearImportedUdpSettings(false) }
                    }
                    Note { visible: !!root.importedNetworkMessage; text: root.importedNetworkMessage }
                    GridLayout {
                        Layout.fillWidth: true
                        columns: 3
                        columnSpacing: 10
                        LabeledField {
                            Layout.preferredWidth: 100
                            label: qsTr("Port")
                            StyledTextField { id: portField; Layout.fillWidth: true; validator: IntValidator { bottom: 0; top: 65535 } }
                        }
                        LabeledField {
                            Layout.fillWidth: true
                            // Il nome del messaggio non si abbrevia bene: e' quello che
                            // l'operatore cerca nelle impostazioni di Decodium.
                            Layout.horizontalStretchFactor: 3
                            label: qsTr("Primary source")
                            StyledComboBox {
                                Layout.fillWidth: true
                                model: [qsTr("LoggedADIF (lossless)"), qsTr("QSOLogged (structured)")]
                                currentIndex: decolog.preferLoggedAdif ? 0 : 1
                                onActivated: decolog.preferLoggedAdif = currentIndex === 0
                            }
                        }
                        LabeledField {
                            Layout.fillWidth: true
                            Layout.horizontalStretchFactor: 2
                            label: qsTr("Multicast group")
                            StyledTextField { id: groupField; Layout.fillWidth: true; placeholderText: qsTr("empty = unicast") }
                        }
                    }
                    Note { text: qsTr("In Decodium set the UDP server to this address and port. A multicast group (e.g. 239.255.0.1) shares the stream with GridTracker or JTAlert. Duplicate windows are in General.") }
                    // Il ripetitore: Decodium manda qui, e DecoDXLog passa a chi serve.
                    LabeledField {
                        Layout.fillWidth: true
                        label: qsTr("Forward to other programs")
                        StyledTextField {
                            id: forwardField
                            Layout.fillWidth: true
                            placeholderText: qsTr("e.g. 127.0.0.1:2238, 127.0.0.1:2333 — empty = off")
                        }
                    }
                    Note {
                        text: decolog.udpForwardError.length ? decolog.udpForwardError
                              : qsTr("Every packet from Decodium also goes to these programs (JTAlert, GridTracker, HamLog…), and their answers (reply to a caller, halt TX) go back to Decodium. So Decodium sends to one port only and everybody gets it.")
                        color: decolog.udpForwardError.length ? Theme.errorColor : Theme.textSecondary
                    }

                    // ── I QSO rimasti nel log di Decodium ───────────────────
                    SectionTitle { text: qsTr("QSOs left in the Decodium log") }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 12
                        ToggleSwitch {
                            text: qsTr("Recover them every 5 minutes")
                            checked: decolog.decodiumRecovery
                            onToggled: decolog.decodiumRecovery = checked
                        }
                        Item { Layout.fillWidth: true }
                        GlassButton {
                            text: decolog.recoveryBusy ? qsTr("Checking…") : qsTr("Check the last 30 days")
                            enabled: !decolog.recoveryBusy
                            onClicked: decolog.recoverFromDecodium(30)
                        }
                        // Anche i QSO di prima che DecoDXLog ci fosse.
                        GlassButton {
                            text: qsTr("Check the whole file")
                            enabled: !decolog.recoveryBusy
                            onClicked: decolog.recoverFromDecodium(0)
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 10
                        LabeledField {
                            Layout.fillWidth: true
                            label: qsTr("Decodium log file")
                            StyledTextField {
                                Layout.fillWidth: true
                                mono: false
                                text: decolog.decodiumLogPath
                                // Vuoto: quello che Decodium sta usando, e si vede qui.
                                placeholderText: decolog.decodiumLogInUse.length ? decolog.decodiumLogInUse
                                                                                 : qsTr("not found: choose it")
                                onEditingFinished: decolog.decodiumLogPath = text
                            }
                        }
                        GlassButton { text: qsTr("Browse…"); Layout.alignment: Qt.AlignBottom; onClicked: decodiumLogDialog.open() }
                    }
                    Note {
                        visible: decolog.recoveryStatus.length > 0
                        text: decolog.recoveryStatus
                        color: Theme.textPrimary
                    }
                    Note {
                        text: qsTr("Decodium also writes every QSO in its own ADIF log. If DecoDXLog was closed or did not "
                                   + "receive (wrong port, network down), the QSO stays only there: every 5 minutes DecoDXLog "
                                   + "reads the QSOs logged since the last check and saves the ones missing here and in the "
                                   + "other logs of the list. QSOs corrected or deleted here do not come back. The first time "
                                   + "it looks back one week, the buttons further. Empty field = the log Decodium is using.")
                    }

                    // ── Gli altri log ADIF: fldigi, WSJT-X, JTDX... ─────────
                    SectionTitle { text: qsTr("Other ADIF logs to keep an eye on") }
                    Repeater {
                        model: decolog.adifWatches
                        RowLayout {
                            required property var modelData
                            Layout.fillWidth: true
                            spacing: 10
                            ToggleSwitch {
                                checked: modelData.enabled
                                onToggled: decolog.setAdifWatchEnabled(modelData.path, checked)
                            }
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 0
                                Text { text: modelData.label; color: Theme.textPrimary; font.bold: true; font.pixelSize: 12 }
                                Text {
                                    Layout.fillWidth: true
                                    elide: Text.ElideMiddle
                                    text: !modelData.exists ? qsTr("not found: %1").arg(modelData.nativePath)
                                          : modelData.status.length ? modelData.status : modelData.nativePath
                                    color: modelData.exists ? Theme.textSecondary : Theme.warningColor
                                    font.pixelSize: 11
                                }
                            }
                            GlassButton {
                                text: qsTr("Check the whole file")
                                enabled: !decolog.recoveryBusy && modelData.exists
                                onClicked: decolog.checkAdifWatch(modelData.path, 0)
                            }
                            GlassButton {
                                text: qsTr("Remove")
                                tone: Theme.errorColor
                                onClicked: decolog.removeAdifWatch(modelData.path)
                            }
                        }
                    }
                    RowLayout {
                        spacing: 8
                        GlassButton { text: qsTr("Add a file…"); onClicked: watchDialog.open() }
                        // I programmi trovati al loro posto: un clic e basta.
                        Repeater {
                            model: decolog.adifWatchSuggestions
                            GlassButton {
                                required property var modelData
                                text: qsTr("Add %1").arg(modelData.label)
                                onClicked: decolog.addAdifWatch(modelData.path, modelData.label)
                            }
                        }
                    }
                    Note {
                        text: qsTr("The QSOs that other programs (fldigi, WSJT-X, JTDX…) write in these logs and that are missing "
                                   + "here are saved every 5 minutes, from the moment the file is added. For the older ones, "
                                   + "“Check the whole file”.")
                    }

                    // ── N1MM Logger+ ────────────────────────────────────────
                    SectionTitle { text: "N1MM Logger+" }
                    Note { visible: decolog.importedN1mmPort >= 0; text: qsTr("Imported N1MM port %1 is waiting for review. Loading it below does not start the listener until you press Apply.").arg(decolog.importedN1mmPort) }
                    RowLayout {
                        visible: decolog.importedN1mmPort >= 0
                        GlassButton { id: n1mmUseImported; text: qsTr("Use imported port"); onClicked: n1mmField.text = decolog.importedN1mmPort }
                        GlassButton { text: qsTr("Discard imported port"); onClicked: root.importedNetworkMessage = decolog.clearImportedN1mmPort() }
                    }
                    Note { visible: !!root.importedNetworkMessage; text: root.importedNetworkMessage }
                    RowLayout {
                        spacing: 12
                        LabeledField {
                            label: qsTr("UDP port (0 = off)")
                            StyledTextField {
                                id: n1mmField
                                Layout.preferredWidth: 100
                                validator: IntValidator { bottom: 0; top: 65535 }
                            }
                        }
                        Item { Layout.fillWidth: true }
                        Pill {
                            Layout.alignment: Qt.AlignBottom
                            text: decolog.n1mmPort <= 0 ? qsTr("off")
                                : decolog.n1mmListening ? qsTr("listening") : qsTr("error")
                            tone: decolog.n1mmPort <= 0 ? Theme.textSecondary
                                : decolog.n1mmListening ? Theme.accentColor : Theme.errorColor
                        }
                    }
                    Note {
                        text: decolog.n1mmError.length && decolog.n1mmPort > 0 ? decolog.n1mmError
                              : qsTr("N1MM Logger+ sends every contact on this port (Config → Configure Ports → Broadcast Data → "
                                     + "Contacts, usually 12060). A contact corrected or deleted in N1MM is corrected or deleted "
                                     + "here too.")
                        color: decolog.n1mmError.length && decolog.n1mmPort > 0 ? Theme.errorColor : Theme.textSecondary
                    }

                    // ── L'interfaccia HTTP locale ───────────────────────────
                    SectionTitle { text: qsTr("Local interface for other programs") }
                    Note { visible: decolog.importedApiPort >= 0; text: qsTr("Imported API port %1 is waiting for review. Loading it below does not start the interface until you press Apply.").arg(decolog.importedApiPort) }
                    RowLayout {
                        visible: decolog.importedApiPort >= 0
                        GlassButton { id: apiUseImported; text: qsTr("Use imported port"); onClicked: apiField.text = decolog.importedApiPort }
                        GlassButton { text: qsTr("Discard imported port"); onClicked: root.importedNetworkMessage = decolog.clearImportedApiPort() }
                    }
                    Note { visible: !!root.importedNetworkMessage; text: root.importedNetworkMessage }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 12
                        LabeledField {
                            label: qsTr("Port on 127.0.0.1 (0 = off)")
                            StyledTextField {
                                id: apiField
                                Layout.preferredWidth: 100
                                validator: IntValidator { bottom: 0; top: 65535 }
                            }
                        }
                        LabeledField {
                            Layout.fillWidth: true
                            visible: decolog.apiToken.length > 0
                            label: qsTr("Full access key (can log QSO)")
                            StyledTextField {
                                Layout.fillWidth: true
                                readOnly: true
                                selectByMouse: true
                                text: decolog.apiToken
                            }
                        }
                        GlassButton {
                            Layout.alignment: Qt.AlignBottom
                            visible: decolog.apiToken.length > 0
                            text: qsTr("New key")
                            onClicked: decolog.newApiToken()
                        }
                        Pill {
                            Layout.alignment: Qt.AlignBottom
                            text: decolog.apiPort <= 0 ? qsTr("off")
                                : decolog.apiListening ? qsTr("listening") : qsTr("error")
                            tone: decolog.apiPort <= 0 ? Theme.textSecondary
                                : decolog.apiListening ? Theme.accentColor : Theme.errorColor
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true; spacing: 12
                        LabeledField {
                            Layout.fillWidth: true
                            visible: decolog.apiReadOnlyToken.length > 0
                            label: qsTr("Read-only key (cannot log QSO)")
                            StyledTextField { Layout.fillWidth: true; readOnly: true; selectByMouse: true; text: decolog.apiReadOnlyToken }
                        }
                        GlassButton { Layout.alignment: Qt.AlignBottom; text: decolog.apiReadOnlyToken.length ? qsTr("Replace read-only key") : qsTr("Create read-only key"); onClicked: decolog.newApiReadOnlyToken() }
                        GlassButton { Layout.alignment: Qt.AlignBottom; visible: decolog.apiReadOnlyToken.length > 0; text: qsTr("Revoke"); onClicked: decolog.revokeApiReadOnlyToken() }
                    }
                    SectionTitle { text: qsTr("Extension read-only keys") }
                    Note { text: qsTr("Keys are stored in local settings. Give each trusted extension only the reads it needs; removing an extension does not revoke its key automatically.") }
                    RowLayout {
                        Layout.fillWidth: true
                        LabeledField {
                            Layout.fillWidth: true; label: qsTr("Extension ID")
                            StyledTextField { id: extensionId; Layout.fillWidth: true; placeholderText: "org.example.report" }
                        }
                        GlassButton {
                            id: extensionCreate
                            Layout.alignment: Qt.AlignBottom; text: qsTr("Create extension key")
                            onClicked: {
                                let permissions = []
                                if (extQso.checked) permissions.push("qso.read")
                                if (extTracker.checked) permissions.push("tracker.read")
                                if (extWorked.checked) permissions.push("worked.read")
                                if (extStatus.checked) permissions.push("status.read")
                                if (extEvents.checked) permissions.push("qso.events")
                                extensionError.text = decolog.createApiExtensionCredential(extensionId.text, permissions)
                                if (!extensionError.text.length) extensionId.text = ""
                            }
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        ToggleSwitch { id: extQso; text: qsTr("QSO"); checked: true }
                        ToggleSwitch { id: extTracker; text: qsTr("Tracker") }
                        ToggleSwitch { id: extWorked; text: qsTr("Worked status") }
                        ToggleSwitch { id: extStatus; text: qsTr("App status") }
                        ToggleSwitch { id: extEvents; text: qsTr("QSO events") }
                    }
                    Note { id: extensionError; visible: text.length > 0; color: Theme.errorColor }
                    Repeater {
                        id: extensionKeys
                        model: decolog.apiExtensionCredentials
                        delegate: RowLayout {
                            required property var modelData
                            function revokeKey() { revokeExtensionKey.clicked() }
                            Layout.fillWidth: true
                            LabeledField {
                                Layout.fillWidth: true
                                label: modelData.id + " (" + modelData.permissions.join(", ") + ")"
                                StyledTextField { Layout.fillWidth: true; readOnly: true; selectByMouse: true; text: modelData.token }
                            }
                            GlassButton {
                                id: revokeExtensionKey
                                Layout.alignment: Qt.AlignBottom; text: qsTr("Revoke")
                                onClicked: extensionError.text = decolog.revokeApiExtensionCredential(modelData.id)
                            }
                        }
                    }
                    Note {
                        text: decolog.apiError.length && decolog.apiPort > 0 ? decolog.apiError
                              : qsTr("For programs next to DecoDXLog: GET /api/v1/status, /api/v1/worked?call=…&band=…&mode=…, "
                                     + "/api/v1/qsos?call=…&limit=…, and POST /api/v1/qso with an ADIF record to log it. "
                                     + "Only from this computer, and always with the key. Details: docs/API.md.")
                        color: decolog.apiError.length && decolog.apiPort > 0 ? Theme.errorColor : Theme.textSecondary
                    }
                    GlassButton {
                        id: apiPendingButton
                        text: qsTr("Review unresolved API requests")
                        onClicked: { root.apiPendingCursors=[""]; root.apiPendingPage=0; root.loadApiPending() }
                    }
                    Note {
                        visible: root.apiPendingShown
                        color: Theme.warningColor
                        text: root.apiPendingReview.error || qsTr("A request may still be running or may have stopped before or after saving QSO. Check the log before any retry; this view does not clear requests. Showing at most 50 requests per page and 10 contacts each.")
                    }
                    Note { visible: root.apiPendingShown && root.apiReviewMessage.length>0; text: root.apiReviewMessage; color: Theme.warningColor }
                    Note { visible: root.apiPendingShown && !root.apiPendingReview.error && !(root.apiPendingReview.rows || []).length
                        text: root.apiPendingPage === 0 ? qsTr("No unresolved API requests found in this log.") : qsTr("No unresolved requests on this page; refresh the list.") }
                    Repeater {
                        id: apiPendingRepeater
                        model: root.apiPendingShown ? (root.apiPendingReview.rows || []) : []
                        ColumnLayout {
                            required property var modelData
                            function probeMark() { markApiReview.clicked() }
                            function probeCanMark() { return markApiReview.enabled }
                            function probeContactText() { const item=apiPendingContacts.itemAt(0); return item ? item.text : "" }
                            function probeWarningText() { return apiPendingWarning.visible ? apiPendingWarning.text : "" }
                            Layout.fillWidth: true
                            Text { Layout.fillWidth: true; wrapMode: Text.Wrap; textFormat: Text.PlainText; color: Theme.textPrimary
                                text: qsTr("Request %1 · %2 · source %3").arg(modelData.fingerprint).arg(modelData.recordedAt || "—").arg(modelData.source || "—") }
                            Repeater {
                                id: apiPendingContacts
                                model: parent.modelData.contacts || []
                                Text { required property var modelData; Layout.fillWidth: true; wrapMode: Text.Wrap; textFormat: Text.PlainText; color: Theme.textSecondary
                                    text: "%1 · %2 %3 UTC · %4 · %5".arg(modelData.call || "—").arg(modelData.date || "—").arg(modelData.time || "—").arg(modelData.band || "—").arg(modelData.mode || "—")
                                          + " · " + qsTr("Requested serial: %1 · exchange: %2").arg(modelData.sentSerial || qsTr("not supplied")).arg(modelData.sentExchange || qsTr("not supplied"))
                                          + " · " + (modelData.matchState === "possible" ? qsTr("Possible match in log") : modelData.matchState === "none" ? qsTr("No duplicate found") : qsTr("Match not checked")) }
                            }
                            Note { id:apiPendingWarning; visible: modelData.truncated; text: modelData.conflictingField
                                    ? qsTr("Repeated field %1 has conflicting values; inspect the original request.").arg(modelData.conflictingField)
                                    : qsTr("Contact details are incomplete; inspect the original request.") }
                            GlassButton {
                                id: markApiReview
                                text: qsTr("Mark reviewed…")
                                enabled: !!modelData.reviewToken && !modelData.truncated
                                onClicked: {
                                    apiRequestReview.rowId=modelData.rowId
                                    apiRequestReview.reviewToken=modelData.reviewToken
                                    apiRequestReview.logPath=root.apiPendingLogPath
                                    apiRequestReview.open()
                                }
                            }
                        }
                    }
                    Note { visible: root.apiPendingShown && (root.apiPendingReview.rows || []).length > 0
                        text: qsTr("Matches use the duplicate check at review time; verify each contact in the log before acting.") }
                    RowLayout {
                        visible: root.apiPendingShown && !root.apiPendingReview.error && (root.apiPendingPage > 0 || root.apiPendingReview.hasMore)
                        GlassButton { id: apiPendingPrevious; text: qsTr("Previous"); enabled: root.apiPendingPage > 0; onClicked: { root.apiPendingPage--; root.loadApiPending() } }
                        Text { color: Theme.textSecondary; text: qsTr("Page %1").arg(root.apiPendingPage+1) }
                        GlassButton { id: apiPendingNext; text: qsTr("Next"); enabled: !!root.apiPendingReview.hasMore && !!root.apiPendingReview.nextCursor
                            onClicked: { const cursors=root.apiPendingCursors.slice(); cursors[root.apiPendingPage+1]=root.apiPendingReview.nextCursor; root.apiPendingCursors=cursors; root.apiPendingPage++; root.loadApiPending() } }
                    }

                    GlassButton {
                        id: apiDispatchButton
                        text: qsTr("Review uncertain API notifications")
                        onClicked: { root.apiDispatchCursors=[""]; root.apiDispatchPage=0; root.loadApiDispatches() }
                    }
                    Note { visible: root.apiDispatchShown; color: Theme.warningColor
                        text: root.apiDispatchReview.error || qsTr("Notifications may still be in progress or may have stopped. Check the QSO and each service before taking action. Remote delivery is not guaranteed.") }
                    Note { visible: root.apiDispatchShown && root.apiDispatchMessage.length>0; text: root.apiDispatchMessage; color: Theme.warningColor }
                    Note { visible: root.apiDispatchShown && !root.apiDispatchReview.error && !(root.apiDispatchReview.rows || []).length
                        text: qsTr("No uncertain API notifications on this page.") }
                    Repeater {
                        id: apiDispatchRepeater
                        model: root.apiDispatchShown ? (root.apiDispatchReview.rows || []) : []
                        ColumnLayout {
                            id: dispatchRow
                            required property var modelData
                            property var contactPage: ({})
                            property string contactSnapshot: ""
                            property int contactsVisited: 0
                            readonly property bool canMarkLarge: modelData.truncated && !!contactSnapshot && !contactPage.error && contactsVisited === modelData.contactCount
                            function loadContactPage(offset) {
                                if (String(decolog.currentLogInfo().path || "") !== root.apiDispatchLogPath) {
                                    contactPage={error: qsTr("The log changed; reload the notification.")}; return
                                }
                                const result=decolog.pendingApiDispatchContacts(modelData.rowId,offset,contactSnapshot)
                                contactPage=result
                                if (result.error) { contactsVisited=0; return }
                                if (offset === 0 && !contactSnapshot) contactSnapshot=result.snapshot || ""
                                if (offset === contactsVisited) contactsVisited += (result.contacts || []).length
                            }
                            Layout.fillWidth: true
                            Text { Layout.fillWidth: true; wrapMode: Text.Wrap; textFormat: Text.PlainText; color: Theme.textPrimary
                                text: qsTr("Request %1 · %2 · %3 QSO").arg(modelData.fingerprint).arg(modelData.recordedAt || "—").arg(modelData.contactCount) }
                            Repeater {
                                model: dispatchRow.contactPage.contacts || dispatchRow.modelData.contacts || []
                                Text { required property var modelData; Layout.fillWidth: true; wrapMode: Text.Wrap; textFormat: Text.PlainText; color: Theme.textSecondary
                                    text: modelData.state === "missing"
                                        ? qsTr("QSO ID %1 · original contact no longer found · UUID %2").arg(modelData.id).arg(modelData.uuid)
                                        : qsTr("%1 · %2 UTC · %3 · %4 · ID %5 · %6")
                                            .arg(modelData.call || "—").arg(modelData.dateTime || "—").arg(modelData.band || "—").arg(modelData.mode || "—").arg(modelData.id)
                                            .arg(modelData.state === "deleted" ? qsTr("deleted; current log data")
                                                 : modelData.state === "changed" ? qsTr("changed since save; current log data") : qsTr("unchanged since save")) }
                            }
                            Note { visible: !!dispatchRow.contactPage.error; color: Theme.warningColor; text: qsTr("Could not load this page; reload the notification.") }
                            RowLayout {
                                visible: modelData.truncated
                                GlassButton { text: qsTr("Previous"); enabled: (dispatchRow.contactPage.offset || 0) > 0
                                    onClicked: dispatchRow.loadContactPage(Math.max(0,dispatchRow.contactPage.offset-10)) }
                                Text { color: Theme.textSecondary; text: qsTr("QSO page %1").arg(Math.floor((dispatchRow.contactPage.offset || 0)/10)+1) }
                                GlassButton { text: qsTr("Next"); enabled: !dispatchRow.contactPage.error && (dispatchRow.contactPage.contacts ? !!dispatchRow.contactPage.hasMore : true)
                                    onClicked: { if (!dispatchRow.contactSnapshot) dispatchRow.loadContactPage(0); if (!dispatchRow.contactPage.error) dispatchRow.loadContactPage((dispatchRow.contactPage.offset || 0)+10) } }
                            }
                            Note { visible: modelData.truncated && !dispatchRow.canMarkLarge; text: qsTr("View every QSO page before marking this notification reviewed.") }
                            GlassButton {
                                text: qsTr("Mark reviewed…")
                                enabled: modelData.truncated ? dispatchRow.canMarkLarge : !!modelData.reviewToken
                                onClicked: { apiDispatchConfirm.rowId=modelData.rowId; apiDispatchConfirm.reviewToken=modelData.truncated ? dispatchRow.contactSnapshot : modelData.reviewToken; apiDispatchConfirm.logPath=root.apiDispatchLogPath; apiDispatchConfirm.open() }
                            }
                        }
                    }
                    RowLayout {
                        visible: root.apiDispatchShown && !root.apiDispatchReview.error && (root.apiDispatchPage > 0 || root.apiDispatchReview.hasMore)
                        GlassButton { text: qsTr("Previous"); enabled: root.apiDispatchPage > 0; onClicked: { root.apiDispatchPage--; root.loadApiDispatches() } }
                        Text { color: Theme.textSecondary; text: qsTr("Page %1").arg(root.apiDispatchPage+1) }
                        GlassButton { text: qsTr("Next"); enabled: !!root.apiDispatchReview.hasMore && !!root.apiDispatchReview.nextCursor
                            onClicked: { const cursors=root.apiDispatchCursors.slice(); cursors[root.apiDispatchPage+1]=root.apiDispatchReview.nextCursor; root.apiDispatchCursors=cursors; root.apiDispatchPage++; root.loadApiDispatches() } }
                    }

                    SectionTitle { text: qsTr("DecoLink · log towards Decodium") }
                    Note { visible: !!decolog.importedInterAppLinks.decolink; text: root.importedLinkSummary("decolink") }
                    RowLayout {
                        visible: !!decolog.importedInterAppLinks.decolink
                        GlassButton { id: decoUseImported; text: qsTr("Apply imported link settings"); onClicked: root.importedLinkMessage=decolog.applyImportedInterAppLink("decolink") }
                        GlassButton { text: qsTr("Discard imported link settings"); onClicked: root.importedLinkMessage=decolog.discardImportedInterAppLink("decolink") }
                    }
                    Note { visible: !!root.importedLinkMessage; text: root.importedLinkMessage }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 12
                        ToggleSwitch {
                            text: qsTr("Share the log with Decodium")
                            checked: decolog.decoLinkEnabled
                            onToggled: decolog.decoLinkEnabled = checked
                        }
                        LabeledField {
                            label: qsTr("Port (127.0.0.1)")
                            StyledTextField {
                                Layout.preferredWidth: 100
                                text: decolog.decoLinkPort
                                validator: IntValidator { bottom: 1; top: 65535 }
                                onEditingFinished: decolog.decoLinkPort = parseInt(text)
                            }
                        }
                        Item { Layout.fillWidth: true }
                        Pill {
                            text: !decolog.decoLinkEnabled ? qsTr("off")
                                : !decolog.decoLinkListening ? qsTr("error")
                                : decolog.decoLinkClients.length ? qsTr("%n client(s)", "", decolog.decoLinkClients.length)
                                : qsTr("waiting")
                            tone: !decolog.decoLinkEnabled ? Theme.textSecondary
                                : !decolog.decoLinkListening ? Theme.errorColor
                                : decolog.decoLinkClients.length ? Theme.accentColor : Theme.textSecondary
                        }
                    }
                    Repeater {
                        model: decolog.decoLinkClients
                        Text {
                            required property var modelData
                            text: "● " + [modelData.app, modelData.version, modelData.station].filter(s => s).join(" · ")
                            color: Theme.accentColor
                            font.family: Theme.monoFamily
                            font.pixelSize: 12
                        }
                    }
                    Note {
                        text: decolog.decoLinkError.length && decolog.decoLinkEnabled
                              ? decolog.decoLinkError
                              : qsTr("Decodium receives the worked calls, confirmations and FT2 Award status from this log, and a confirmation for every QSO written. Only local connections are accepted. Protocol: docs/DECOLINK.md.")
                        color: decolog.decoLinkError.length && decolog.decoLinkEnabled ? Theme.errorColor : Theme.textSecondary
                    }

                    SectionTitle { text: qsTr("HamHub · QSOs towards HH") }
                    Note { visible: !!decolog.importedInterAppLinks.hamhublink; text: root.importedLinkSummary("hamhublink") }
                    RowLayout {
                        visible: !!decolog.importedInterAppLinks.hamhublink
                        GlassButton { id: hamhubUseImported; text: qsTr("Apply imported link settings"); onClicked: root.importedLinkMessage=decolog.applyImportedInterAppLink("hamhublink") }
                        GlassButton { text: qsTr("Discard imported link settings"); onClicked: root.importedLinkMessage=decolog.discardImportedInterAppLink("hamhublink") }
                    }
                    Note { visible: !!root.importedLinkMessage; text: root.importedLinkMessage }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 12
                        ToggleSwitch {
                            text: qsTr("Send the QSOs to HH over DecoPort")
                            checked: decolog.hamHubLinkEnabled
                            onToggled: decolog.hamHubLinkEnabled = checked
                        }
                        LabeledField {
                            label: qsTr("Port (127.0.0.1)")
                            StyledTextField {
                                Layout.preferredWidth: 100
                                text: decolog.hamHubLinkPort
                                validator: IntValidator { bottom: 1; top: 65535 }
                                onEditingFinished: decolog.hamHubLinkPort = parseInt(text)
                            }
                        }
                        Item { Layout.fillWidth: true }
                        Pill {
                            text: !decolog.hamHubLinkEnabled ? qsTr("off")
                                : !decolog.hamHubLinkHasPassword ? qsTr("no password")
                                : !decolog.hamHubLinkListening ? qsTr("error")
                                : decolog.hamHubLinkClients > 0 ? qsTr("HH connected")
                                : qsTr("waiting")
                            tone: !decolog.hamHubLinkEnabled ? Theme.textSecondary
                                : !decolog.hamHubLinkHasPassword || !decolog.hamHubLinkListening ? Theme.errorColor
                                : decolog.hamHubLinkClients > 0 ? Theme.accentColor : Theme.textSecondary
                        }
                    }
                    Note {
                        text: !decolog.hamHubLinkEnabled ? ""
                              : !decolog.hamHubLinkHasPassword
                                ? qsTr("Set a password below and the same one in HH, under Configure. DecoPort signs every packet: without a password nothing starts.")
                              : decolog.hamHubLinkError.length ? decolog.hamHubLinkError
                              : qsTr("Every QSO logged here also goes to HH, the HamHub Log bridge, signed with DecoPort and only on this computer. %1 sent, %2 confirmed. Protocol: docs/DECOPORT-LOG.md.")
                                    .arg(decolog.hamHubLinkSent).arg(decolog.hamHubLinkAcked)
                        visible: text.length > 0
                        color: decolog.hamHubLinkEnabled && (!decolog.hamHubLinkHasPassword || decolog.hamHubLinkError.length)
                               ? Theme.errorColor : Theme.textSecondary
                    }
                    CredentialsList {
                        Layout.fillWidth: true
                        visible: decolog.hamHubLinkEnabled
                        serviceIds: ["hamhub"]
                    }
                    Item { Layout.fillHeight: true }
                }

                // ── Sync & Cloud ────────────────────────────────────────────
                ColumnLayout {
                    spacing: 14
                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: Math.max(56, children[0].implicitHeight + 24)
                        radius: 5
                        color: "transparent"
                        border.width: 1
                        border.color: Theme.glassBorder
                        RowLayout {
                            anchors.fill: parent
                            anchors.margins: 12
                            spacing: 12
                            Led {
                                size: 10
                                color: decolog.cloud.linked ? Theme.accentColor
                                     : decolog.cloud.server.length ? Theme.warningColor : Theme.textSecondary
                            }
                            Column {
                                Layout.fillWidth: true
                                Text {
                                    text: decolog.cloud.linked
                                          ? qsTr("DecoDXLog Cloud · %1").arg(decolog.cloud.callsign)
                                          : qsTr("DecoDXLog Cloud · not linked")
                                    color: Theme.textPrimary
                                    font.family: Theme.monoFamily
                                    font.pixelSize: 13
                                    font.bold: true
                                }
                                Text {
                                    width: parent.width
                                    wrapMode: Text.Wrap
                                    text: decolog.cloud.status.length ? decolog.cloud.status
                                        : decolog.cloud.linked
                                          ? qsTr("%1 QSO on the server · queue %2")
                                                .arg(decolog.cloud.remote.qsos !== undefined ? decolog.cloud.remote.qsos : "—")
                                                .arg(decolog.cloud.queued)
                                          : qsTr("The log stays yours and works offline: the Cloud is where your devices pass each other the changes.")
                                    color: Theme.textSecondary
                                    font.family: Theme.monoFamily
                                    font.pixelSize: 11
                                }
                                // Mentre il log sale: quanti QSO sono gia' partiti.
                                // Senza totale (si sta ricevendo) la barra scorre e basta.
                                RowLayout {
                                    width: parent.width
                                    visible: decolog.cloud.busy
                                    spacing: 8
                                    ProgressBar {
                                        Layout.fillWidth: true
                                        from: 0
                                        to: 1
                                        indeterminate: decolog.cloud.progress < 0
                                        value: Math.max(0, decolog.cloud.progress)
                                    }
                                    Text {
                                        visible: decolog.cloud.progress >= 0
                                        text: decolog.cloud.progressDone + " / " + decolog.cloud.progressTotal + " QSO"
                                        color: Theme.textSecondary
                                        font.family: Theme.monoFamily
                                        font.pixelSize: 11
                                    }
                                }
                            }
                            GlassButton {
                                text: decolog.cloud.busy ? qsTr("syncing…") : qsTr("Sync now")
                                tone: Theme.primaryColor
                                filled: true
                                enabled: decolog.cloud.linked && !decolog.cloud.busy
                                onClicked: decolog.cloud.syncNow()
                            }
                            GlassButton {
                                text: qsTr("Unlink")
                                visible: decolog.cloud.linked
                                onClicked: decolog.cloud.logout()
                            }
                        }
                    }
                    Rectangle {
                        Layout.fillWidth: true
                        visible: decolog.cloud.pendingSettings.length > 0
                        color: Qt.rgba(Theme.warningColor.r, Theme.warningColor.g, Theme.warningColor.b, 0.10)
                        border.color: Theme.warningColor
                        border.width: 1
                        radius: 8
                        implicitHeight: pendingSettingsRow.implicitHeight + 20
                        RowLayout {
                            id: pendingSettingsRow
                            anchors.fill: parent
                            anchors.margins: 10
                            spacing: 10
                            Text {
                                Layout.fillWidth: true
                                wrapMode: Text.Wrap
                                text: qsTr("Cloud settings waiting for confirmation: %1 change(s)")
                                      .arg(decolog.cloud.pendingSettings.length)
                                      + "\n" + decolog.cloud.pendingSettings.map(function (row) {
                                          return row.key + " · " + row.scope + " · " + row.action
                                      }).join("\n")
                                color: Theme.textPrimary
                                font.family: Theme.monoFamily
                                font.pixelSize: 11
                            }
                            GlassButton {
                                text: qsTr("Apply")
                                tone: Theme.accentColor
                                filled: true
                                onClicked: decolog.cloud.applyPendingSettings()
                            }
                            GlassButton {
                                text: qsTr("Discard")
                                onClicked: decolog.cloud.discardPendingSettings()
                            }
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8
                        Tile { label: qsTr("Last sync"); value: decolog.cloud.lastSync || qsTr("never") }
                        Tile {
                            label: qsTr("On the server")
                            value: decolog.cloud.remote.qsos !== undefined ? decolog.cloud.remote.qsos : "—"
                        }
                        Tile { label: qsTr("Queue (dirty)"); value: decolog.dirtyCount; valueColor: decolog.dirtyCount > 0 ? Theme.warningColor : Theme.textPrimary }
                        Tile { label: qsTr("Conflicts kept"); value: qsTr("%1 in history").arg(decolog.conflictCount) }
                    }
                    GridLayout {
                        Layout.fillWidth: true
                        columns: 2
                        columnSpacing: 10
                        LabeledField {
                            Layout.fillWidth: true
                            label: qsTr("Server")
                            StyledTextField {
                                id: serverField
                                Layout.fillWidth: true
                                mono: false
                                placeholderText: "http://127.0.0.1:8787"
                            }
                        }
                        LabeledField {
                            Layout.fillWidth: true
                            label: qsTr("Auto sync")
                            StyledComboBox {
                                Layout.fillWidth: true
                                readonly property var values: ["qso", "timer", "manual"]
                                model: [qsTr("After every QSO + every 5 min"), qsTr("Every 5 min"), qsTr("Manual only")]
                                currentIndex: Math.max(0, values.indexOf(decolog.cloud.autoMode))
                                onActivated: decolog.cloud.autoMode = values[currentIndex]
                            }
                        }
                    }

                    // ── Accesso ─────────────────────────────────────────────
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 6
                        visible: !decolog.cloud.linked
                        SectionTitle { text: qsTr("Sign in") }
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8
                            LabeledField {
                                label: qsTr("Callsign")
                                StyledTextField {
                                    id: cloudCall
                                    Layout.preferredWidth: 150
                                    uppercase: true
                                    text: decolog.cloud.callsign
                                }
                            }
                            LabeledField {
                                label: qsTr("Password")
                                StyledTextField {
                                    id: cloudPassword
                                    Layout.preferredWidth: 220
                                    mono: false
                                    echoMode: TextInput.Password
                                    // Invio fa quello che fa il tasto: stesso
                                    // indirizzo, stessa pulizia dopo.
                                    Keys.onReturnPressed: {
                                        decolog.cloud.server = serverField.text
                                        decolog.cloud.login(cloudCall.text, cloudPassword.text)
                                        cloudPassword.text = ""
                                    }
                                }
                            }
                            GlassButton {
                                Layout.alignment: Qt.AlignBottom
                                Layout.bottomMargin: 2
                                text: qsTr("Sign in")
                                tone: Theme.primaryColor
                                filled: true
                                // Il nominativo e' quello che e': non c'e' una
                                // lunghezza che valga per tutto il mondo.
                                enabled: !decolog.cloud.busy && cloudCall.text.trim().length > 0
                                         && cloudPassword.text.length >= 8
                                onClicked: {
                                    decolog.cloud.server = serverField.text
                                    decolog.cloud.login(cloudCall.text, cloudPassword.text)
                                    cloudPassword.text = ""
                                }
                            }
                            GlassButton {
                                Layout.alignment: Qt.AlignBottom
                                Layout.bottomMargin: 2
                                text: qsTr("Create account")
                                // Il nominativo e' quello che e': non c'e' una
                                // lunghezza che valga per tutto il mondo.
                                enabled: !decolog.cloud.busy && cloudCall.text.trim().length > 0
                                         && cloudPassword.text.length >= 8
                                onClicked: {
                                    decolog.cloud.server = serverField.text
                                    decolog.cloud.signup(cloudCall.text, cloudPassword.text)
                                    cloudPassword.text = ""
                                }
                            }
                        }
                        Note {
                            text: qsTr("The password travels once and is not kept: DecoDXLog stores only the token the "
                                       + "server gives back, in the system keystore. On the network use HTTPS; at home, "
                                       + "on your own LAN, plain HTTP is fine.")
                        }
                    }
                    ColumnLayout {
                        spacing: 6
                        SectionTitle { text: qsTr("Conflicts") }
                        Text {
                            Layout.fillWidth: true
                            visible: !!decolog.cloud.campaignConflict.id
                            color: Theme.warningColor
                            wrapMode: Text.Wrap
                            textFormat: Text.PlainText
                            text: qsTr("Campaign conflict. Local: %1, revision %2, %3, %4 to %5. Cloud: %6, revision %7, %8, %9 to %10.")
                                .arg(decolog.cloud.campaignConflict.localTitle || "").arg(decolog.cloud.campaignConflict.localRevision || "")
                                .arg(decolog.cloud.campaignConflict.localCalls || "").arg(decolog.cloud.campaignConflict.localStart || "")
                                .arg(decolog.cloud.campaignConflict.localEnd || "").arg(decolog.cloud.campaignConflict.remoteTitle || "")
                                .arg(decolog.cloud.campaignConflict.remoteRevision || "").arg(decolog.cloud.campaignConflict.remoteCalls || "")
                                .arg(decolog.cloud.campaignConflict.remoteStart || "").arg(decolog.cloud.campaignConflict.remoteEnd || "")
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            visible: !!decolog.cloud.campaignConflict.id
                            ColumnLayout {
                                Layout.fillWidth: true
                                SectionTitle { text: qsTr("Local campaign details") }
                                Text { Layout.fillWidth: true; wrapMode: Text.WrapAnywhere; textFormat: Text.PlainText; color: Theme.textSecondary; text: root.campaignDetails(decolog.cloud.campaignConflict.localDetails) }
                            }
                            ColumnLayout {
                                Layout.fillWidth: true
                                SectionTitle { text: qsTr("Cloud campaign details") }
                                Text { Layout.fillWidth: true; wrapMode: Text.WrapAnywhere; textFormat: Text.PlainText; color: Theme.textSecondary; text: root.campaignDetails(decolog.cloud.campaignConflict.remoteDetails) }
                            }
                        }
                        RowLayout {
                            visible: !!decolog.cloud.campaignConflict.id
                            GlassButton { text: qsTr("Keep local campaign"); enabled: !decolog.cloud.busy; onClicked: decolog.cloud.resolveCampaignConflict(true) }
                            GlassButton { text: qsTr("Use Cloud campaign"); enabled: !decolog.cloud.busy; onClicked: decolog.cloud.resolveCampaignConflict(false) }
                        }
                        Text {
                            Layout.fillWidth: true
                            visible: !!decolog.cloud.remoteDeletionConflict.uuid
                            wrapMode: Text.Wrap
                            color: Theme.warningColor
                            text: qsTr("%1 was deleted remotely but has local edits. Keep local to send it again, or accept the remote deletion; the local version remains in history.").arg(decolog.cloud.remoteDeletionConflict.call || "")
                        }
                        RowLayout {
                            visible: !!decolog.cloud.remoteDeletionConflict.uuid
                            spacing: 8
                            GlassButton { text: qsTr("Keep local QSO"); enabled: !decolog.cloud.busy; onClicked: decolog.cloud.resolveRemoteDeletion(true) }
                            GlassButton { text: qsTr("Accept remote deletion"); enabled: !decolog.cloud.busy; onClicked: decolog.cloud.resolveRemoteDeletion(false) }
                        }
                        RowLayout {
                            spacing: 16
                            RadioChoice {
                                text: qsTr("Last edit wins, loser kept in history")
                                checked: decolog.conflictPolicy === "lastEdit"
                                onClicked: decolog.conflictPolicy = "lastEdit"
                            }
                            RadioChoice {
                                text: qsTr("Always ask")
                                checked: decolog.conflictPolicy === "ask"
                                onClicked: decolog.conflictPolicy = "ask"
                            }
                        }
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 0
                        SectionTitle { text: qsTr("Credentials · system keystore") }
                        ToggleSwitch {
                            Layout.topMargin: 4
                            Layout.bottomMargin: 2
                            enabled: decolog.cloud.vaultAvailable
                            text: qsTr("Carry the service passwords to the other devices too")
                            checked: decolog.cloud.syncSecrets && decolog.cloud.vaultAvailable
                            onToggled: decolog.cloud.syncSecrets = checked
                        }
                        RowLayout {
                            id: passwordImportRow
                            Layout.fillWidth: true
                            visible: decolog.cloud.passwordImportPending
                            Text {
                                Layout.fillWidth: true
                                wrapMode: Text.Wrap
                                color: Theme.warningColor
                                text: qsTr("Cloud passwords may replace passwords already on this device, or a previous import was interrupted. Allowing a retry can replace local service passwords with the cloud versions. You can turn password sync off to keep the local values.")
                            }
                            GlassButton {
                                id: passwordImportRetry
                                text: qsTr("Allow cloud retry")
                                enabled: !decolog.cloud.busy
                                onClicked: decolog.cloud.retryPasswordImport()
                            }
                        }
                        // Chi si e' collegato prima che la cassaforte esistesse
                        // ha la chiave mancante: si fa qui, senza scollegarsi.
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8
                            visible: decolog.cloud.linked && decolog.cloud.vaultAvailable
                                     && decolog.cloud.syncSecrets && !decolog.cloud.vaultReady
                            LabeledField {
                                label: qsTr("Cloud password, to open the vault on this device")
                                StyledTextField {
                                    id: vaultPassword
                                    Layout.preferredWidth: 220
                                    mono: false
                                    echoMode: TextInput.Password
                                    Keys.onReturnPressed: {
                                        decolog.cloud.unlockVault(vaultPassword.text)
                                        vaultPassword.text = ""
                                    }
                                }
                            }
                            GlassButton {
                                Layout.alignment: Qt.AlignBottom
                                Layout.bottomMargin: 2
                                text: qsTr("Open the vault")
                                tone: Theme.primaryColor
                                enabled: vaultPassword.text.length >= 8
                                onClicked: {
                                    decolog.cloud.unlockVault(vaultPassword.text)
                                    vaultPassword.text = ""
                                }
                            }
                        }
                        Note {
                            text: decolog.cloud.vaultAvailable
                                  ? qsTr("They travel sealed: DecoDXLog closes them on this computer with AES-256-GCM "
                                         + "and a key made from your Cloud password, which the server only knows as "
                                         + "an Argon2 fingerprint. What reaches the server is a block of bytes that "
                                         + "does not open without that password. Sign in on the other device with "
                                         + "the same password and the services are ready there too.")
                                  : qsTr("This build has no OpenSSL: the service passwords cannot be sealed, so they "
                                         + "stay on this computer.")
                        }
                        CredentialsList {
                            Layout.fillWidth: true
                            serviceIds: ["cloud", "qrz", "qrzlogbook", "lotw", "clublog", "eqsl", "crx", "hrdlog", "hamqth", "on4kst"]
                        }
                    }

                    // ── Log condiviso ────────────────────────────────────
                    // Un club, una gara multi-operatore: un log, piu' operatori,
                    // ognuno con il suo account. Chi tiene il log invita, chi
                    // riceve il codice entra; poi sceglie quale suo file di log
                    // va con quello condiviso.
                    ColumnLayout {
                        id: teamSection
                        Layout.fillWidth: true
                        Layout.topMargin: 10
                        spacing: 6
                        onVisibleChanged: if (visible && decolog.cloud.linked) decolog.cloud.refreshTeam()
                        readonly property var team: decolog.cloud.team
                        SectionTitle { text: qsTr("Shared log") }
                        Note {
                            text: qsTr("A club station, a multi-operator contest: one log, several operators, each "
                                       + "with their own Cloud account — nobody lends a password. The owner of the "
                                       + "log creates an invite, whoever gets the code joins with it. Only QSOs "
                                       + "travel: profiles, settings and service passwords stay with the owner.")
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8
                            Text {
                                text: qsTr("This log syncs with")
                                color: Theme.textSecondary
                                font.pixelSize: 12
                            }
                            StyledComboBox {
                                id: sharedBox
                                Layout.preferredWidth: 280
                                readonly property var logs: {
                                    const list = [""].concat((teamSection.team.memberships || []).map(m => m.log))
                                    // Quello scelto resta in lista anche prima che il server risponda.
                                    if (decolog.cloud.sharedLog.length && list.indexOf(decolog.cloud.sharedLog) < 0)
                                        list.push(decolog.cloud.sharedLog)
                                    return list
                                }
                                model: logs.map(l => l === "" ? qsTr("my own log (%1)").arg(decolog.cloud.callsign || "—")
                                                              : qsTr("the shared log of %1").arg(l))
                                currentIndex: Math.max(0, logs.indexOf(decolog.cloud.sharedLog))
                                enabled: decolog.cloud.linked
                                onActivated: decolog.cloud.sharedLog = logs[currentIndex]
                            }
                            GlassButton {
                                text: qsTr("Refresh")
                                enabled: decolog.cloud.linked
                                onClicked: decolog.cloud.refreshTeam()
                            }
                        }
                        Note {
                            visible: decolog.cloud.sharedLog.length > 0
                            text: qsTr("The QSOs of this log go to the log of %1, and its QSOs come here: keep a log "
                                       + "just for it (Log → New log).").arg(decolog.cloud.sharedLog)
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8
                            StyledTextField {
                                id: joinCode
                                Layout.preferredWidth: 280
                                placeholderText: qsTr("Invite code, e.g. K7Q2-9XMP-D4TA")
                            }
                            GlassButton {
                                text: qsTr("Join with the code")
                                enabled: decolog.cloud.linked && joinCode.text.trim().length >= 6
                                onClicked: {
                                    decolog.cloud.joinWithCode(joinCode.text)
                                    joinCode.text = ""
                                }
                            }
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8
                            StyledComboBox {
                                id: inviteRole
                                Layout.preferredWidth: 280
                                model: [qsTr("operator: sends and gets the QSOs"), qsTr("viewer: only looks")]
                            }
                            GlassButton {
                                text: qsTr("Invite into the log of %1").arg(decolog.cloud.callsign || "—")
                                enabled: decolog.cloud.linked
                                onClicked: decolog.cloud.createInvite(inviteRole.currentIndex === 1 ? "viewer" : "operator")
                            }
                        }
                        TextEdit {
                            visible: !!decolog.cloud.lastInvite.code
                            readOnly: true
                            selectByMouse: true
                            text: decolog.cloud.lastInvite.code
                                  ? qsTr("Code %1 — %2, valid until %3").arg(decolog.cloud.lastInvite.code)
                                    .arg(decolog.cloud.lastInvite.role === "viewer" ? qsTr("viewer") : qsTr("operator"))
                                    .arg(String(decolog.cloud.lastInvite.expiresAt).slice(0, 10))
                                  : ""
                            color: Theme.accentColor
                            font.family: Theme.monoFamily
                            font.pixelSize: 14
                            font.bold: true
                        }
                        Repeater {
                            model: teamSection.team.members || []
                            RowLayout {
                                required property var modelData
                                spacing: 8
                                Text {
                                    Layout.preferredWidth: 110
                                    text: modelData.callsign
                                    color: Theme.textPrimary
                                    font.family: Theme.monoFamily
                                    font.pixelSize: 12
                                }
                                Text {
                                    Layout.preferredWidth: 160
                                    text: modelData.role === "viewer" ? qsTr("viewer in your log") : qsTr("operator in your log")
                                    color: Theme.textSecondary
                                    font.pixelSize: 12
                                }
                                GlassButton {
                                    text: qsTr("Remove")
                                    buttonHeight: 22
                                    fontPixelSize: 11
                                    onClicked: decolog.cloud.removeMember(modelData.callsign)
                                }
                            }
                        }
                        Repeater {
                            model: teamSection.team.memberships || []
                            RowLayout {
                                required property var modelData
                                spacing: 8
                                Text {
                                    Layout.preferredWidth: 110
                                    text: modelData.log
                                    color: Theme.textPrimary
                                    font.family: Theme.monoFamily
                                    font.pixelSize: 12
                                }
                                Text {
                                    Layout.preferredWidth: 160
                                    text: modelData.role === "viewer" ? qsTr("you look at its log") : qsTr("you write in its log")
                                    color: Theme.textSecondary
                                    font.pixelSize: 12
                                }
                                GlassButton {
                                    text: qsTr("Leave")
                                    buttonHeight: 22
                                    fontPixelSize: 11
                                    onClicked: decolog.cloud.leaveLog(modelData.log)
                                }
                            }
                        }
                        Note {
                            visible: decolog.cloud.teamStatus.length > 0
                            text: decolog.cloud.teamStatus
                        }
                    }

                    // ── Zona pericolosa ──────────────────────────────────
                    // Si vede sempre, anche scollegati: una funzione che sparisce
                    // e' una funzione che non c'e', e chi la cerca non la trova.
                    // Scollegati il tasto e' spento e la riga sotto dice perche'.
                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.topMargin: 10
                        spacing: 6
                        SectionTitle { text: qsTr("Danger zone") }
                        Note {
                            text: qsTr("Empty the Cloud of this callsign: QSO, history, station profiles, "
                                       + "settings and sealed credentials go away from the server for good. "
                                       + "The account stays, and the log on this computer is not touched — at "
                                       + "the next sync it all goes back up from scratch. The other devices, "
                                       + "though, will find nothing up there.")
                        }
                        GlassButton {
                            Layout.alignment: Qt.AlignLeft
                            text: qsTr("Empty the Cloud…")
                            tone: Theme.errorColor
                            enabled: decolog.cloud.linked && !decolog.cloud.busy
                            onClicked: purgeCloudDialog.openDialog()
                        }
                        Note {
                            visible: !decolog.cloud.linked
                            text: qsTr("Sign in above first: emptying the Cloud is something only the owner "
                                       + "of this callsign can ask for.")
                        }
                    }
                    Item { Layout.fillHeight: true }
                }

                // ── QSL services ────────────────────────────────────────────
                ColumnLayout {
                    spacing: 12
                    SectionTitle { text: qsTr("LoTW confirmations") }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8
                        Tile { label: qsTr("Last sync"); value: decolog.lotwLastSync || qsTr("never") }
                        Tile { label: qsTr("Confirmations since"); value: decolog.lotwCursor || qsTr("all") }
                        Tile {
                            label: qsTr("Confirmed in log")
                            value: (decolog.qslSummary.find(r => r.service === "lotw") || {}).confirmed || 0
                        }
                    }
                    RowLayout {
                        spacing: 8
                        GlassButton {
                            text: decolog.lotwBusy ? qsTr("Downloading…") : qsTr("Sync now")
                            tone: Theme.accentColor
                            filled: true
                            enabled: !decolog.lotwBusy
                            onClicked: decolog.syncLotw(false)
                        }
                        GlassButton {
                            text: qsTr("Download everything again")
                            enabled: !decolog.lotwBusy
                            onClicked: decolog.syncLotw(true)
                        }
                        GlassButton {
                            visible: decolog.lotwBusy
                            text: qsTr("Cancel")
                            onClicked: decolog.cancelLotw()
                        }
                    }
                    // Solo un periodo: le conferme dei QSO fatti dal … al …
                    LotwRangeRow { }
                    RowLayout {
                        spacing: 8
                        Text { text: qsTr("Automatic sync"); color: Theme.textSecondary; font.pixelSize: 12 }
                        StyledComboBox {
                            Layout.preferredWidth: 150
                            readonly property var hours: [0, 6, 12, 24]
                            model: [qsTr("Off"), qsTr("Every 6 hours"), qsTr("Every 12 hours"), qsTr("Once a day")]
                            currentIndex: Math.max(0, hours.indexOf(decolog.lotwAutoHours))
                            onActivated: decolog.lotwAutoHours = hours[currentIndex]
                        }
                    }
                    Note {
                        visible: decolog.lotwStatus.length > 0
                        text: decolog.lotwStatus
                        color: decolog.lotwStatus.indexOf("LoTW: ") === 0 && /incorrect|error|not available|cancel|HTTP|unexpected|web page/i.test(decolog.lotwStatus)
                               ? Theme.errorColor : Theme.textPrimary
                    }
                    Note {
                        text: qsTr("Confirmations are matched by call, band, mode group (data, CW, phone) and time within 30 minutes, as LoTW does. "
                                   + "A confirmed QSO becomes a new revision; grid, zones, state and county from LoTW update the matched contact. Earlier values remain in its history. "
                                   + "Uploading to LoTW still goes through TQSL.")
                    }

                    // ── Le conferme di eQSL e di QRZ Logbook ────────────────
                    SectionTitle { text: qsTr("eQSL and QRZ Logbook confirmations") }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8
                        Tile { label: qsTr("eQSL last download"); value: decolog.confirmLastSync.eqsl || qsTr("never") }
                        Tile { label: qsTr("QRZ last download"); value: decolog.confirmLastSync.qrz || qsTr("never") }
                    }
                    RowLayout {
                        spacing: 8
                        Repeater {
                            model: [{ id: "eqsl", label: "eQSL" }, { id: "qrz", label: "QRZ" }]
                            GlassButton {
                                required property var modelData
                                text: decolog.confirmBusyService === modelData.id ? qsTr("Downloading…")
                                      : qsTr("%1 confirmations").arg(modelData.label)
                                tone: Theme.accentColor
                                filled: true
                                enabled: !decolog.confirmBusy
                                onClicked: decolog.syncConfirmations(modelData.id, false)
                            }
                        }
                        // Tutto da capo: anche le conferme gia' scaricate.
                        Repeater {
                            model: [{ id: "eqsl", label: "eQSL" }, { id: "qrz", label: "QRZ" }]
                            GlassButton {
                                required property var modelData
                                text: qsTr("%1: everything again").arg(modelData.label)
                                enabled: !decolog.confirmBusy
                                onClicked: decolog.syncConfirmations(modelData.id, true)
                            }
                        }
                        GlassButton {
                            visible: decolog.confirmBusy
                            text: qsTr("Cancel")
                            onClicked: decolog.cancelConfirmations()
                        }
                    }
                    RowLayout {
                        spacing: 8
                        Text { text: qsTr("Automatic sync"); color: Theme.textSecondary; font.pixelSize: 12 }
                        StyledComboBox {
                            Layout.preferredWidth: 150
                            readonly property var hours: [0, 6, 12, 24]
                            model: [qsTr("Off"), qsTr("Every 6 hours"), qsTr("Every 12 hours"), qsTr("Once a day")]
                            currentIndex: Math.max(0, hours.indexOf(decolog.confirmAutoHours))
                            onActivated: decolog.confirmAutoHours = hours[currentIndex]
                        }
                        ToggleSwitch {
                            text: qsTr("Include QRZ Logbook")
                            enabled: decolog.confirmAutoHours > 0
                            checked: decolog.confirmQrzAuto
                            onToggled: decolog.confirmQrzAuto = checked
                        }
                    }
                    Note {
                        visible: decolog.confirmStatus.length > 0
                        text: decolog.confirmStatus
                        color: decolog.confirmFailed ? Theme.errorColor : Theme.textPrimary
                    }
                    Note {
                        text: qsTr("eQSL: the eQSLs received in the Inbox, without the SWL reports. QRZ Logbook: the QSOs of "
                                   + "your logbook on QRZ that the other station confirmed. Only what arrived after the last "
                                   + "download. Auto sync uses credentials from QSL services or a station profile. "
                                   + "Enable QRZ Logbook here to include it in automatic confirmation checks. "
                                   + "Confirmations are matched as for LoTW.")
                    }
                    SectionTitle { text: qsTr("Sending to LoTW (TQSL)") }
                    Note { text: decolog.qsl.tqslStatus }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 10
                        LabeledField {
                            Layout.fillWidth: true
                            label: qsTr("TQSL program")
                            StyledTextField {
                                id: tqslField
                                Layout.fillWidth: true
                                mono: false
                                text: decolog.qsl.tqslPath
                                placeholderText: "C:/Program Files (x86)/TrustedQSL/tqsl.exe"
                                onEditingFinished: decolog.qsl.tqslPath = text
                            }
                        }
                        GlassButton { text: qsTr("Browse…"); Layout.alignment: Qt.AlignBottom; onClicked: tqslDialog.open() }
                        LabeledField {
                            label: qsTr("Station location")
                            StyledComboBox {
                                Layout.preferredWidth: 200
                                readonly property var names: [""].concat(decolog.qsl.tqslLocations)
                                model: [qsTr("From the station profile")].concat(decolog.qsl.tqslLocations)
                                currentIndex: Math.max(0, names.indexOf(decolog.qsl.tqslLocation))
                                onActivated: decolog.qsl.tqslLocation = names[currentIndex]
                            }
                        }
                    }
                    Note {
                        text: qsTr("The certificate stays in TQSL: DecoDXLog writes a temporary ADIF, TQSL signs it and sends it. "
                                   + "Duplicates are not an error, LoTW simply keeps the one it already has. Sending, automatic sending "
                                   + "and the counters are in the QSL tab at the bottom.")
                    }
                    Note {
                        id: lotwCheckpointNote
                        visible: !!decolog.qsl.lotwPendingInfo.pending
                        color: Theme.warningColor
                        text: qsTr("LoTW batch awaiting review: %1 contacts, location %2, log %3. No new LoTW upload can start until reviewed.")
                              .arg(decolog.qsl.lotwPendingInfo.count || 0).arg(decolog.qsl.lotwPendingInfo.location || "—").arg(decolog.qsl.lotwPendingInfo.logPath || "—")
                    }
                    ScrollView {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 130
                        visible: !!decolog.qsl.lotwPendingInfo.pending
                        clip: true
                        TextArea {
                            id: lotwCheckpointList
                            readOnly: true; selectByMouse: true; wrapMode: TextEdit.Wrap; color: Theme.textPrimary
                            text: (decolog.qsl.lotwPendingInfo.contacts || []).map(c =>
                                "#" + c.id + " · " + c.call + " · " + c.date + " " + c.time + " UTC · " + c.band + " · " + (c.submode || c.mode) + " · " + c.uuid + " / r" + c.revision).join("\n")
                        }
                    }
                    GlassButton {
                        id: lotwCheckpointButton
                        visible: !!decolog.qsl.lotwPendingInfo.pending
                        enabled: !decolog.qsl.busy && !!decolog.qsl.lotwPendingInfo.nonce
                        text: qsTr("Acknowledge reviewed LoTW batch…")
                        onClicked: { lotwCheckpointReview.nonce=decolog.qsl.lotwPendingInfo.nonce; lotwCheckpointReview.open() }
                    }
                    SectionTitle { text: "Club Log" }
                    RowLayout {
                        spacing: 12
                        LabeledField {
                            label: qsTr("Legacy API key")
                            StyledTextField {
                                id: clubLogLegacyKeyField
                                Layout.preferredWidth: 280
                                mono: false
                                text: decolog.qsl.clubLogApiKey
                                placeholderText: qsTr("the key Club Log gave you")
                                onEditingFinished: { decolog.qsl.clubLogApiKey = text; text = decolog.qsl.clubLogApiKey }
                                Connections {
                                    target: decolog.qsl
                                    function onChanged() { if (!clubLogLegacyKeyField.activeFocus) clubLogLegacyKeyField.text=decolog.qsl.clubLogApiKey }
                                }
                            }
                        }
                    }
                    Note {
                        text: qsTr("Club Log: enter your personal REST token in the Club Log credential below. "
                                   + "For the legacy API, enter your account email, application password and API key. "
                                   + "REST file uploads are queued and must be reconciled before they are marked as sent.")
                    }
                    GlassButton {
                        text: decolog.qsl.clubLogDownloadBusy ? qsTr("Downloading Club Log…") : qsTr("Download Club Log for import")
                        enabled: !decolog.qsl.clubLogDownloadBusy
                        onClicked: decolog.qsl.downloadClubLog()
                    }
                    Note { text: decolog.qsl.clubLogDownloadStatus }
                    Note {
                        visible: decolog.qsl.clubLogPendingState !== ""
                        text: decolog.qsl.clubLogPendingState === "queued"
                              ? qsTr("Upload %1 for %2 (%3 contacts) is awaiting verification. If upload status is unavailable, DecoDXLog checks whether each contact is present in your Club Log logbook.")
                                    .arg(decolog.qsl.clubLogPendingInfo.uploadId || "—")
                                    .arg(decolog.qsl.clubLogPendingInfo.station || "—")
                                    .arg(decolog.qsl.clubLogPendingInfo.count || 0)
                              : qsTr("A Club Log submission has an unknown outcome. Its contacts are reserved for verification; other contacts can still be sent.")
                    }
                    GlassButton {
                        visible: decolog.qsl.clubLogPendingState !== ""
                        enabled: !decolog.qsl.busy
                        text: qsTr("Resume Club Log upload status")
                        onClicked: decolog.qsl.resumeClubLogPendingUpload()
                    }
                    GlassButton {
                        visible: decolog.qsl.clubLogPendingState !== ""
                        text: qsTr("View Club Log upload history")
                        onClicked: Qt.openUrlExternally("https://clublog.org/viewqueue.php")
                    }
                    GlassButton {
                        enabled: !decolog.qsl.clubLogOqrsBusy
                        text: decolog.qsl.clubLogOqrsBusy ? qsTr("Reading OQRS requests…") : qsTr("Read direct OQRS requests")
                        onClicked: decolog.qsl.fetchClubLogOqrs()
                    }
                    Note {
                        text: decolog.qsl.clubLogOqrsStatus.length ? decolog.qsl.clubLogOqrsStatus
                              : qsTr("Direct OQRS requests for the active station. These requests are not received QSL confirmations.")
                    }
                    ListView {
                        Layout.fillWidth: true
                        Layout.preferredHeight: Math.min(240, count * 28)
                        visible: count > 0
                        clip: true
                        model: decolog.qsl.clubLogOqrsRequests
                        delegate: Text {
                            required property var modelData
                            width: ListView.view.width
                            height: 28
                            color: Theme.textPrimary
                            elide: Text.ElideRight
                            text: "%1  ·  %2  ·  %3  ·  %4".arg(modelData.dxcall || "—")
                                  .arg(modelData.qsodate || "—").arg(modelData.band || "—").arg(modelData.mode || "—")
                        }
                    }
                    // ── CRX Logbook (crx.cloud) ─────────────────────────────
                    SectionTitle { text: "CRX Logbook" }
                    Note {
                        id: crxCheckpointNote
                        visible: !!decolog.qsl.crxPendingInfo.pending
                        color: Theme.warningColor
                        text: qsTr("CRX request awaiting review: %1 · %2 · %3 %4 UTC · %5 · log %6. Check the remote log before retrying.")
                              .arg(decolog.qsl.crxPendingInfo.operation || "—").arg(decolog.qsl.crxPendingInfo.call || "—")
                              .arg(decolog.qsl.crxPendingInfo.date || "—").arg(decolog.qsl.crxPendingInfo.time || "—")
                              .arg(decolog.qsl.crxPendingInfo.band || "—").arg(decolog.qsl.crxPendingInfo.logPath || "—")
                    }
                    Note {
                        id: crxCheckpointIds
                        visible: !!decolog.qsl.crxPendingInfo.pending
                        text: qsTr("CRX log ID: %1 · CRX QSO ID: %2 · Local QSO ID: %3")
                              .arg(Number(decolog.qsl.crxPendingInfo.remoteLogId || 0) > 0 ? decolog.qsl.crxPendingInfo.remoteLogId : "—")
                              .arg(Number(decolog.qsl.crxPendingInfo.remoteQsoId || 0) > 0 ? decolog.qsl.crxPendingInfo.remoteQsoId : "—")
                              .arg(decolog.qsl.crxPendingInfo.qsoId || "—")
                    }
                    GlassButton {
                        id: crxCheckpointButton
                        visible: !!decolog.qsl.crxPendingInfo.pending
                        enabled: !decolog.qsl.busy && !!decolog.qsl.crxPendingInfo.nonce
                        text: qsTr("Acknowledge reviewed CRX request…")
                        onClicked: { crxCheckpointReview.nonce=decolog.qsl.crxPendingInfo.nonce; crxCheckpointReview.open() }
                    }
                    GlassButton {
                        id: crxRecoveryButton
                        visible: !!decolog.qsl.crxPendingInfo.pending
                        enabled: !decolog.qsl.busy && !!decolog.qsl.crxPendingInfo.nonce
                        text: qsTr("Original log unavailable: review CRX request…")
                        onClicked: { crxCheckpointRecovery.nonce=decolog.qsl.crxPendingInfo.nonce; crxCheckpointRecovery.open() }
                    }
                    Note {
                        visible: crxRecoveryHistory.visible
                        text: qsTr("CRX recovery reviews (latest first; retained locally, up to 100)")
                    }
                    ScrollView {
                        id: crxRecoveryHistory
                        Layout.fillWidth: true; Layout.preferredHeight: 110
                        visible: decolog.qsl.crxRecoveryHistory.length > 0
                        clip: true
                        TextArea {
                            id: crxRecoveryHistoryText
                            readOnly: true; selectByMouse: true; wrapMode: TextEdit.Wrap; color: Theme.textPrimary
                            text: decolog.qsl.crxRecoveryHistory.map(r =>
                                (r.reviewedAtUtc || "—") + " · " + (r.operation || "—") + " · " + (r.call || "—") +
                                " · " + (r.logPath || "—") + " · CRX " + (r.remoteLogId || "—") + "/" + (r.remoteQsoId || "—")).join("\n")
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 12
                        LabeledField {
                            label: qsTr("Logbook on CRX")
                            StyledComboBox {
                                id: crxLogBox
                                Layout.preferredWidth: 280
                                readonly property var logs: decolog.qsl.crxLogs
                                model: logs.length > 0 ? logs.map(l => l.name + (l.call ? " · " + l.call : ""))
                                     : [decolog.qsl.crxLogName.length > 0 ? decolog.qsl.crxLogName : qsTr("— load the list —")]
                                currentIndex: {
                                    for (let i = 0; i < logs.length; ++i)
                                        if (logs[i].id === decolog.qsl.crxLogId)
                                            return i
                                    return logs.length > 0 ? -1 : 0
                                }
                                onActivated: if (logs.length > 0) decolog.qsl.crxLogId = logs[currentIndex].id
                            }
                        }
                        GlassButton {
                            Layout.alignment: Qt.AlignBottom
                            text: qsTr("Load my logbooks")
                            onClicked: decolog.qsl.fetchCrxLogs()
                        }
                        LabeledField {
                            label: qsTr("Send QSOs from")
                            StyledTextField {
                                Layout.preferredWidth: 130
                                text: decolog.showDate(decolog.qsl.crxSince)
                                placeholderText: decolog.dateHint
                                onEditingFinished: decolog.qsl.crxSince = decolog.readDate(text)
                            }
                        }
                    }
                    Text {
                        Layout.fillWidth: true
                        visible: decolog.qsl.crxStatus.length > 0
                        text: decolog.qsl.crxStatus
                        color: Theme.textSecondary
                        font.family: Theme.monoFamily
                        font.pixelSize: 11
                        wrapMode: Text.Wrap
                    }
                    Note {
                        text: qsTr("CRX Logbook is the cloud log of crx.cloud. It wants the API key of your account (it starts "
                                   + "with HAM-, below with the other credentials) and the logbook to write in. It starts from "
                                   + "the day you choose the logbook: older QSOs leave only if you move the date back. Each QSO "
                                   + "goes with its date and time and with its DecoDXLog number (custom field 38). CRX "
                                   + "keeps it in step: a QSO corrected here is corrected there, one deleted here is "
                                   + "deleted there, and with the network down they wait in the queue and leave at the "
                                   + "next sending. Sending, automatic sending and the counters are in the QSL tab at the bottom.")
                    }
                    SectionTitle { text: "HRDLog.net" }
                    Note {
                        id: hrdLogCheckpointNote
                        visible: !!decolog.qsl.hrdLogPendingInfo.pending
                        color: Theme.warningColor
                        text: qsTr("HRDLog request awaiting review: %1 · %2 %3 UTC · %4 · local QSO %5 · log %6. Check HRDLog before retrying.")
                              .arg(decolog.qsl.hrdLogPendingInfo.call || "—")
                              .arg(decolog.qsl.hrdLogPendingInfo.date || "—")
                              .arg(decolog.qsl.hrdLogPendingInfo.time || "—")
                              .arg(decolog.qsl.hrdLogPendingInfo.band || "—")
                              .arg(decolog.qsl.hrdLogPendingInfo.qsoId || "—")
                              .arg(decolog.qsl.hrdLogPendingInfo.logPath || "—")
                    }
                    GlassButton {
                        id: hrdLogCheckpointButton
                        visible: !!decolog.qsl.hrdLogPendingInfo.pending
                        enabled: !decolog.qsl.busy && !!decolog.qsl.hrdLogPendingInfo.nonce
                        text: qsTr("Acknowledge reviewed HRDLog request…")
                        onClicked: { hrdLogCheckpointReview.nonce=decolog.qsl.hrdLogPendingInfo.nonce; hrdLogCheckpointReview.open() }
                    }
                    // ── Wavelog (o Cloudlog) ────────────────────────────────
                    SectionTitle { text: "Wavelog" }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 12
                        LabeledField {
                            label: qsTr("Station on Wavelog")
                            StyledComboBox {
                                Layout.preferredWidth: 280
                                readonly property var stations: decolog.qsl.wavelogStations
                                model: stations.length > 0
                                       ? stations.map(s => s.name + (s.call ? " · " + s.call : "") + (s.active ? " ✓" : ""))
                                       : [decolog.qsl.wavelogStationId.length > 0
                                          ? qsTr("station %1").arg(decolog.qsl.wavelogStationId) : qsTr("— load the list —")]
                                currentIndex: {
                                    for (let i = 0; i < stations.length; ++i)
                                        if (stations[i].id === decolog.qsl.wavelogStationId)
                                            return i
                                    return stations.length > 0 ? -1 : 0
                                }
                                onActivated: if (stations.length > 0) decolog.qsl.wavelogStationId = stations[currentIndex].id
                            }
                        }
                        GlassButton {
                            Layout.alignment: Qt.AlignBottom
                            text: qsTr("Load my stations")
                            onClicked: decolog.qsl.fetchWavelogStations()
                        }
                    }
                    Text {
                        Layout.fillWidth: true
                        visible: decolog.qsl.wavelogStatus.length > 0
                        text: decolog.qsl.wavelogStatus
                        color: Theme.textSecondary
                        font.family: Theme.monoFamily
                        font.pixelSize: 11
                        wrapMode: Text.Wrap
                    }
                    Note {
                        text: qsTr("Wavelog (and Cloudlog) is the web log on your own site. Below it wants the address of the "
                                   + "site (for example log.mysite.org) and an API key with read and write rights, made in "
                                   + "Wavelog under Account → API keys; then the station to write in. Sending, automatic "
                                   + "sending and the counters are in the QSL tab at the bottom.")
                    }
                    Note {
                        id: wavelogCheckpointNote
                        visible: !!decolog.qsl.wavelogPendingInfo.pending
                        color: Theme.warningColor
                        text: qsTr("Wavelog request awaiting review: %1 · %2 %3 UTC · %4 · local QSO %5 · log %6 · server %7 · station %8. Check the original Wavelog server before retrying.")
                            .arg(decolog.qsl.wavelogPendingInfo.call || "—").arg(decolog.qsl.wavelogPendingInfo.date || "—")
                            .arg(decolog.qsl.wavelogPendingInfo.time || "—").arg(decolog.qsl.wavelogPendingInfo.band || "—")
                            .arg(decolog.qsl.wavelogPendingInfo.qsoId || "—").arg(decolog.qsl.wavelogPendingInfo.logPath || "—")
                            .arg(decolog.qsl.wavelogPendingInfo.targetLabel || "—").arg(decolog.qsl.wavelogPendingInfo.stationId || "—")
                    }
                    GlassButton {
                        id: wavelogCheckpointButton
                        visible: !!decolog.qsl.wavelogPendingInfo.pending
                        enabled: !decolog.qsl.busy && !!decolog.qsl.wavelogPendingInfo.nonce
                        text: qsTr("Acknowledge reviewed Wavelog request…")
                        onClicked: { wavelogCheckpointReview.nonce=decolog.qsl.wavelogPendingInfo.nonce; wavelogCheckpointReview.open() }
                    }
                    CredentialsList {
                        Layout.fillWidth: true
                        serviceIds: ["lotw", "qrzlogbook", "clublog", "eqsl", "crx", "hrdlog", "wavelog"]
                    }

                    // ── La casella da cui partono le cartoline ─────────────
                    SectionTitle { text: qsTr("QSL by email") }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 12
                        LabeledField {
                            label: qsTr("Who puts the card in the post")
                            StyledComboBox {
                                Layout.preferredWidth: 320
                                readonly property var ids: ["cloud", "mailbox"]
                                model: [qsTr("The Cloud, in my name"), qsTr("My own mailbox")]
                                currentIndex: Math.max(0, ids.indexOf(decolog.cards.mail.route))
                                onActivated: decolog.cards.setMailRoute(ids[currentIndex])
                            }
                        }
                        Text {
                            Layout.fillWidth: true
                            wrapMode: Text.WordWrap
                            font.family: Theme.monoFamily
                            font.pixelSize: 12
                            color: decolog.cards.mail.ready ? Theme.successColor : Theme.textSecondary
                            text: decolog.cards.mail.ready ? qsTr("Ready to send.")
                                 : decolog.cards.mail.route === "cloud"
                                   ? qsTr("Link the Cloud in the Cloud page: without it there is nowhere to send from.")
                                   : qsTr("Fill in the mail server and the password below.")
                        }
                    }
                    Note {
                        text: decolog.cards.mail.route === "cloud"
                              ? qsTr("The card goes to the DecoDXLog Cloud, and the Cloud posts it — so no mailbox "
                                     + "password stays on this computer. It leaves as «%1 via DecoDXLog», and whoever "
                                     + "answers writes to you, not to the service. There is a ceiling of cards per day: "
                                     + "a shared mailbox that sends too much ends up in the spam lists, and it would "
                                     + "end up there for everybody at once.").arg(decolog.cards.stationInfo().call || qsTr("your callsign"))
                              : qsTr("The card goes out from your own mailbox, and the address of whoever gets it comes "
                                     + "from the callbook — QRZ.com or HamQTH. With Gmail it wants an app password, "
                                     + "not the one you sign in with: you make it at myaccount.google.com/apppasswords. "
                                     + "Nothing leaves without you asking: the button is in QSL card → Send by email.")
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8
                        visible: decolog.cards.mail.route !== "cloud"
                        LabeledField {
                            Layout.fillWidth: true
                            label: qsTr("Mail server")
                            StyledTextField {
                                id: mailHost
                                Layout.fillWidth: true
                                text: decolog.cards.mail.host
                                placeholderText: "smtp.gmail.com"
                                onEditingFinished: decolog.cards.setMail({ "host": text })
                            }
                        }
                        LabeledField {
                            Layout.preferredWidth: 90
                            label: qsTr("Port")
                            StyledTextField {
                                id: mailPort
                                Layout.fillWidth: true
                                text: decolog.cards.mail.port
                                onEditingFinished: decolog.cards.setMail({ "port": parseInt(text) })
                            }
                        }
                        LabeledField {
                            Layout.fillWidth: true
                            label: qsTr("Your name in the message")
                            StyledTextField {
                                Layout.fillWidth: true
                                mono: false
                                text: decolog.cards.mail.fromName
                                placeholderText: decolog.cards.stationInfo().call || ""
                                onEditingFinished: decolog.cards.setMail({ "fromName": text })
                            }
                        }
                    }
                    Note {
                        visible: decolog.cards.mail.route !== "cloud"
                        text: qsTr("587 asks for encryption with STARTTLS, 465 is encrypted from the first byte. "
                                   + "A server that offers neither is refused: the password travels through there.")
                    }
                    LabeledField {
                        Layout.fillWidth: true
                        label: qsTr("Subject")
                        StyledTextField {
                            Layout.fillWidth: true
                            mono: false
                            text: decolog.cards.mail.subject
                            onEditingFinished: decolog.cards.setMail({ "subject": text })
                        }
                    }
                    LabeledField {
                        Layout.fillWidth: true
                        label: qsTr("Message")
                        StyledTextArea {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 120
                            text: decolog.cards.mail.body
                            onEditingFinished: decolog.cards.setMail({ "body": text })
                        }
                    }
                    Note {
                        text: qsTr("In the subject and the message: {CALL} {NAME} {DATE} {TIME} {BAND} {MODE} {RST} "
                                   + "for the station you worked, {MYCALL} and {MYNAME} for yourself.")
                    }
                    CredentialsList {
                        Layout.fillWidth: true
                        visible: decolog.cards.mail.route !== "cloud"
                        serviceIds: ["mail"]
                    }
                    Repeater {
                        model: decolog.qslSummary
                        RowLayout {
                            required property var modelData
                            spacing: 10
                            Text { Layout.preferredWidth: 90; text: modelData.label; color: Theme.textPrimary; font.family: Theme.monoFamily; font.pixelSize: 12; font.bold: true }
                            Text {
                                text: qsTr("%1 sent · %2 queued · %3 confirmed").arg(modelData.sent || 0).arg(modelData.queued || 0).arg(modelData.confirmed || 0)
                                color: Theme.textSecondary
                                font.family: Theme.monoFamily
                                font.pixelSize: 12
                            }
                        }
                    }
                    Item { Layout.fillHeight: true }
                }

                // ── Callbook ────────────────────────────────────────────────
                ColumnLayout {
                    spacing: 12
                    SectionTitle { text: qsTr("Callbook") }
                    RowLayout {
                        spacing: 12
                        LabeledField {
                            label: qsTr("Lookup service")
                            StyledComboBox {
                                Layout.preferredWidth: 260
                                readonly property var ids: ["off", "qrz", "hamqth"]
                                model: [qsTr("Off (log and cty.csv only)"), "QRZ.com (XML)", "HamQTH"]
                                currentIndex: Math.max(0, ids.indexOf(decolog.callbookProvider))
                                onActivated: decolog.callbookProvider = ids[currentIndex]
                            }
                        }
                        ToggleSwitch {
                            Layout.alignment: Qt.AlignBottom
                            Layout.bottomMargin: 4
                            text: qsTr("Fill empty name, QTH and grid in New QSO")
                            checked: decolog.callbookAutofill
                            onToggled: decolog.callbookAutofill = checked
                        }
                    }
                    ToggleSwitch {
                        text: qsTr("Complete the QSO just logged (name, QTH, grid, address)")
                        checked: decolog.callbookComplete
                        onToggled: decolog.callbookComplete = checked
                    }
                    ToggleSwitch {
                        text: qsTr("If this callbook doesn't know the callsign, ask the other one")
                        enabled: decolog.callbookProvider !== "off"
                        checked: decolog.callbookFallback
                        onToggled: decolog.callbookFallback = checked
                    }
                    Note {
                        text: qsTr("The two callbooks don't know the same stations: HamQTH has the ones who "
                                   + "signed up there, QRZ has almost everybody. With the fallback on, a "
                                   + "callsign the first one doesn't know is asked to the other — as long as "
                                   + "that one has its user and password here below.")
                    }
                    Note {
                        text: qsTr("Decodium sends callsign, report, band and mode: the rest the callbook knows. "
                                   + "Right after the QSO is written DecoDXLog asks, and what comes back fills only "
                                   + "the empty fields — what you wrote stays. One lookup per callsign, and the "
                                   + "answer is kept for a day. From the log, \"Complete from the callbook\" does "
                                   + "the same on QSOs already written.")
                    }
                    CredentialsList {
                        Layout.fillWidth: true
                        serviceIds: ["qrz", "hamqth"]
                    }
                    SectionTitle { text: qsTr("Try a lookup") }
                    RowLayout {
                        spacing: 8
                        StyledTextField {
                            id: callbookTest
                            Layout.preferredWidth: 160
                            uppercase: true
                            placeholderText: "IU8LMC"
                            Keys.onReturnPressed: testButton.clicked()
                        }
                        GlassButton {
                            id: testButton
                            text: qsTr("Look up")
                            tone: Theme.primaryColor
                            filled: true
                            enabled: decolog.callbookProvider !== "off" && callbookTest.text.trim().length >= 3
                            onClicked: decolog.lookupCall = callbookTest.text
                        }
                    }
                    Text {
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                        readonly property var info: decolog.callInfo
                        readonly property bool mine: callbookTest.text.trim().toUpperCase() === (info.call || "")
                        text: decolog.callbookBusy ? qsTr("Looking up…")
                            : mine && info.callbook ? [info.callbook.call, info.callbook.name, info.callbook.qth,
                                                        info.callbook.grid, info.callbook.country].filter(s => s).join(" · ")
                            : mine && info.callbookError ? info.callbookError
                            : decolog.callbookStatus
                        color: mine && info.callbookError ? Theme.warningColor : Theme.textPrimary
                        font.family: Theme.monoFamily
                        font.pixelSize: 12
                    }
                    Note { text: qsTr("QRZ.com needs an XML data subscription; HamQTH is free. Results are kept in memory for a day, so moving through the log does not use up lookups.") }
                    Item { Layout.fillHeight: true }
                }

                //  Radio (CAT)
                ColumnLayout {
                    spacing: 10

                    SectionTitle {
                        text: decolog.rig.link === "tci" ? qsTr("Radio via TCI")
                            : decolog.rig.link === "flrig" ? qsTr("Radio via flrig")
                            : decolog.rig.link === "omnirig" ? qsTr("Radio via OmniRig")
                            : qsTr("Radio via Hamlib (rigctld)")
                    }
                    SectionTitle { text: qsTr("CAT profiles") }
                    Note {
                        id: radioProfileRecoveryNotice
                        visible: decolog.rig.radioProfiles.recoveryRequired
                        text: qsTr("Radio profiles could not be read. The original settings were kept; restore a settings backup before changing radio profiles.")
                    }
                    Note {
                        visible: decolog.rig.radioProfiles.importedRecoveryAvailable
                        text: qsTr("Imported radio profiles: %1. You can use them while keeping the unreadable original locally. Restart DecoDXLog to apply them; the radio remains disconnected.").arg(decolog.rig.radioProfiles.importedRecoveryNames.join(", "))
                    }
                    GlassButton {
                        id: radioProfileRecoveryButton
                        visible: decolog.rig.radioProfiles.importedRecoveryAvailable
                        text: qsTr("Use imported radio profiles")
                        onClicked: {
                            radioRecoveryResult.text = decolog.rig.radioProfiles.restoreImportedProfiles()
                                ? qsTr("Imported profiles are ready. Restart DecoDXLog to use them.")
                                : qsTr("Could not prepare radio profile recovery. The original settings are still kept.")
                        }
                    }
                    Note {
                        id: radioRecoveryResult
                        visible: text.length > 0
                        text: ""
                    }
                    RowLayout {
                        id: radioProfileControls
                        spacing: 12
                        enabled: !decolog.rig.radioProfiles.recoveryRequired
                        LabeledField {
                            label: qsTr("Radio profile")
                            StyledComboBox {
                                id: radioProfileBox
                                Layout.preferredWidth: 260
                                model: decolog.rig.radioProfiles
                                textRole: "name"
                                currentIndex: Math.max(0, decolog.rig.radioProfiles.rowForId(decolog.rig.radioProfiles.activeId))
                                onActivated: {
                                    const selected = decolog.rig.radioProfiles.get(currentIndex)
                                    if (selected.id)
                                        decolog.rig.selectRadioProfile(selected.id)
                                }
                                Connections {
                                    target: decolog.rig.radioProfiles
                                    function onActiveChanged() {
                                        radioProfileBox.currentIndex = Math.max(0,
                                            decolog.rig.radioProfiles.rowForId(decolog.rig.radioProfiles.activeId))
                                        radioProfileName.text = decolog.rig.radioProfiles.activeName
                                    }
                                }
                            }
                        }
                        StyledTextField {
                            id: radioProfileName
                            Layout.preferredWidth: 180
                            placeholderText: qsTr("Profile name")
                            text: decolog.rig.radioProfiles.activeName
                        }
                        GlassButton {
                            text: qsTr("New")
                            onClicked: {
                                const id = decolog.rig.createRadioProfile(radioProfileName.text)
                                if (id.length > 0)
                                    radioProfileName.text = decolog.rig.radioProfiles.activeName
                            }
                        }
                        GlassButton {
                            text: qsTr("Rename")
                            enabled: radioProfileName.text.trim().length > 0
                            onClicked: decolog.rig.renameRadioProfile(decolog.rig.radioProfiles.activeId,
                                                                       radioProfileName.text)
                        }
                        GlassButton {
                            text: qsTr("Delete")
                            tone: Theme.errorColor
                            enabled: decolog.rig.radioProfiles.count > 1
                            onClicked: decolog.rig.removeRadioProfile(decolog.rig.radioProfiles.activeId)
                        }
                    }
                    Note {
                        text: qsTr("Each profile stores the CAT link, radio model, serial parameters, PTT/keyer ports and decoder audio device. Changes are saved automatically. The selected profile is restored when DecoDXLog starts again.")
                    }
                    Note {
                        visible: decolog.rig.link === "network" || decolog.rig.link === "serial"
                        text: qsTr("Every radio is spoken to by Hamlib, not by DecoDXLog. With the serial cable "
                                   + "pick the model and the port and DecoDXLog starts rigctld by itself; if you "
                                   + "already run rigctld (for a contest program, or on another computer) just "
                                   + "give host and port. From there DecoDXLog reads frequency and mode, can tune "
                                   + "the radio, and hands the CW macros to the rig's own keyer.")
                    }
                    RowLayout {
                        spacing: 12
                        ToggleSwitch {
                            text: qsTr("Talk to the radio")
                            checked: decolog.rig.enabled
                            onToggled: decolog.rig.enabled = checked
                        }
                        LabeledField {
                            label: qsTr("How")
                            StyledComboBox {
                                Layout.preferredWidth: 270
                                readonly property var ids: decolog.rig.omniRigAvailable ? ["network", "serial", "tci", "flrig", "omnirig"]
                                                                                        : ["network", "serial", "tci", "flrig"]
                                model: [qsTr("rigctld already running"), qsTr("Serial cable to the radio"),
                                        qsTr("TCI (SDR, as in Decodium)"), qsTr("flrig (XML-RPC)")]
                                       .concat(decolog.rig.omniRigAvailable ? [qsTr("OmniRig")] : [])
                                currentIndex: Math.max(0, ids.indexOf(decolog.rig.link))
                                onActivated: decolog.rig.link = ids[currentIndex]
                            }
                        }
                    }

                    //  La radio sul cavo: si scelgono modello, porta e velocita',
                    //  e rigctld lo avvia DecoDXLog.
                    RowLayout {
                        spacing: 12
                        visible: decolog.rig.link === "serial"
                        LabeledField {
                            label: qsTr("Radio (Hamlib)")
                            StyledComboBox {
                                id: modelBox
                                Layout.preferredWidth: 320
                                mono: false
                                editable: true
                                // L'elenco arriva da Hamlib su un processo a parte: la finestra non
                                // lo aspetta, e quando e' pronto la lista si riempie da sola.
                                readonly property var models: decolog.rig.rigModelList
                                model: models.map(m => m.name)
                                onActivated: decolog.rig.rigModel = models[currentIndex].id
                                function syncIndex() {
                                    for (let i = 0; i < models.length; ++i) {
                                        if (models[i].id === decolog.rig.rigModel) {
                                            currentIndex = i
                                            break
                                        }
                                    }
                                }
                                onModelsChanged: Qt.callLater(syncIndex)
                                Component.onCompleted: {
                                    syncIndex()
                                    // Hamlib descrive le opzioni disponibili modello per modello.
                                    Qt.callLater(decolog.rig.refreshSerialCapabilities)
                                }
                            }
                        }
                        LabeledField {
                            label: qsTr("Serial port")
                            StyledComboBox {
                                id: serialPortBox
                                Layout.preferredWidth: 140
                                popupMinimumWidth: 380
                                editable: true
                                model: decolog.rig.serialPorts()
                                // La porta scelta si scrive solo quando la
                                // sceglie l'operatore: legandola al testo si
                                // riscriveva da sola sulla prima della lista
                                // appena si apriva la pagina, e la radio
                                // finiva sulla porta sbagliata.
                                Component.onCompleted: editText = decolog.rig.serialPort
                                onActivated: decolog.rig.serialPort = currentText
                                onEditTextChanged: if (activeFocus) decolog.rig.serialPort = editText
                                Connections {
                                    target: decolog.rig
                                    function onChanged() {
                                        if (!serialPortBox.activeFocus)
                                            serialPortBox.editText = decolog.rig.serialPort
                                    }
                                }
                            }
                        }
                        LabeledField {
                            label: qsTr("Baud")
                            StyledComboBox {
                                Layout.preferredWidth: 110
                                readonly property var speeds: [4800, 9600, 19200, 38400, 57600, 115200]
                                model: speeds.map(String)
                                currentIndex: Math.max(0, speeds.indexOf(decolog.rig.baud))
                                onActivated: decolog.rig.baud = speeds[currentIndex]
                            }
                        }
                    }

                    //  Le modifiche alla seriale si applicano da sole un attimo dopo; qui si
                    //  collega subito, o si lascia cercare la radio.
                    RowLayout {
                        spacing: 12
                        visible: decolog.rig.link === "serial"
                        GlassButton {
                            text: qsTr("Connect now")
                            tone: Theme.primaryColor
                            onClicked: decolog.rig.reconnectSerial()
                        }
                        GlassButton {
                            text: decolog.rig.probing ? qsTr("Looking…") : qsTr("Find the radio")
                            enabled: !decolog.rig.probing
                            onClicked: decolog.rig.probeRadio()
                        }
                        Pill {
                            text: decolog.rig.connected ? qsTr("radio connected") : qsTr("radio not connected")
                            tone: decolog.rig.connected ? Theme.accentColor : Theme.warningColor
                        }
                    }

                    //  Le porte di un altro programma: una seriale la apre uno solo, e se
                    //  DecoDXLog prende quella di Decodium, Decodium resta senza radio.
                    ToggleSwitch {
                        visible: decolog.rig.link === "serial"
                        text: decolog.rig.decodiumCatPort().length > 0
                              ? qsTr("Never open the port Decodium uses for the CAT (%1)").arg(decolog.rig.decodiumCatPort())
                              : qsTr("Never open the port Decodium uses for the CAT")
                        checked: decolog.rig.leaveDecodiumPort
                        onToggled: decolog.rig.leaveDecodiumPort = checked
                    }
                    RowLayout {
                        spacing: 12
                        visible: decolog.rig.link === "serial"
                        LabeledField {
                            label: qsTr("Other ports DecoDXLog never opens")
                            StyledTextField {
                                Layout.preferredWidth: 260
                                placeholderText: qsTr("for instance COM5, COM9")
                                Component.onCompleted: text = decolog.rig.reservedPorts
                                onEditingFinished: decolog.rig.reservedPorts = text
                            }
                        }
                    }
                    Note {
                        visible: decolog.rig.link === "serial" && decolog.rig.rigModel === 2031
                        text: qsTr("TS-590S: CAT DATA SEND selects the radio's USB/ACC2 data input for generic CAT PTT commands, independently of mode. Explicit microphone or data requests from a CAT client are respected. Select the input in the radio's menu 63. For generic front-microphone PTT, select The CAT itself (RIG).")
                    }
                    Note {
                        visible: decolog.rig.link === "serial"
                        text: qsTr("Reserved ports are not offered in the lists, are skipped when looking for the radio and are never opened for the CAT, the PTT, the CW key, the rotor or the SO2R box. To share the radio with Decodium, use its shared virtual port (DecoPort, a COM pair created by com0com): pick that port here, the same radio model as Decodium and its speed, or press Find the radio.")
                    }
                    Note {
                        visible: decolog.rig.link === "serial" && decolog.rig.isPortReserved(decolog.rig.serialPort)
                        text: qsTr("The port chosen above is reserved: DecoDXLog will not open it. Pick another one.")
                    }

                    //  Il PTT: chi ha due porte tiene il CAT su una e il PTT
                    //  sull'altra, ed e' la maniera che funziona sempre.
                    RowLayout {
                        spacing: 12
                        visible: decolog.rig.link === "serial"
                        LabeledField {
                            label: qsTr("PTT")
                            StyledComboBox {
                                Layout.preferredWidth: 220
                                readonly property var kinds: ["RIG", "RTS", "DTR", "NONE"].concat(decolog.rig.rigModel === 2031 ? ["RIGDATA"] : [])
                                model: [qsTr("The CAT itself (RIG)"), qsTr("RTS on another port"),
                                        qsTr("DTR on another port"), qsTr("None")]
                                       .concat(decolog.rig.rigModel === 2031 ? [qsTr("CAT DATA SEND (USB/ACC2)")] : [])
                                currentIndex: Math.max(0, kinds.indexOf(decolog.rig.pttType))
                                onActivated: decolog.rig.pttType = kinds[currentIndex]
                            }
                        }
                        LabeledField {
                            label: qsTr("PTT port")
                            StyledComboBox {
                                id: pttPortBox
                                Layout.preferredWidth: 140
                                popupMinimumWidth: 380
                                editable: true
                                enabled: decolog.rig.pttType === "RTS" || decolog.rig.pttType === "DTR"
                                model: decolog.rig.serialPorts()
                                Component.onCompleted: editText = decolog.rig.pttPort
                                onActivated: decolog.rig.pttPort = currentText
                                onEditTextChanged: if (activeFocus) decolog.rig.pttPort = editText
                                Connections {
                                    target: decolog.rig
                                    function onChanged() {
                                        if (!pttPortBox.activeFocus)
                                            pttPortBox.editText = decolog.rig.pttPort
                                    }
                                }
                            }
                        }
                        GlassButton {
                            Layout.alignment: Qt.AlignBottom
                            Layout.bottomMargin: 2
                            text: qsTr("Test the PTT")
                            tone: Theme.warningColor
                            enabled: decolog.rig.connected
                            onClicked: decolog.rig.testPtt(900)
                        }
                    }
                    Note {
                        visible: decolog.rig.link === "serial"
                        text: qsTr("Two ports is the usual setup: the CAT reads the frequency on one, the "
                                   + "PTT raises RTS or DTR on the other — so the radio transmits while "
                                   + "DecoDXLog keeps reading. With a single cable leave \"the CAT itself\": "
                                   + "the radio goes into transmit on the CAT command, if it can.")
                    }

                    // Stessi parametri CAT di Decodium4.  I campi compaiono
                    // soltanto quando `rigctld -L` li dichiara per la radio
                    // selezionata: nessuna configurazione inventata.
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 8
                        visible: decolog.rig.link === "serial" && decolog.rig.serialCapabilities.length > 0
                        SectionTitle { text: qsTr("Advanced serial parameters") }
                        Note {
                            text: qsTr("Leave a value at Default to let the radio driver choose it. DTR/RTS here are fixed line states, not the separate PTT selection above.")
                        }
                        RowLayout {
                            spacing: 12
                            visible: decolog.rig.serialCapabilities.indexOf("data_bits") >= 0
                            LabeledField {
                                label: qsTr("Data bits")
                                StyledComboBox {
                                    Layout.preferredWidth: 110
                                    readonly property var values: ["Default", "8", "7"]
                                    model: values
                                    currentIndex: Math.max(0, values.indexOf(decolog.rig.dataBits))
                                    onActivated: decolog.rig.dataBits = values[currentIndex]
                                }
                            }
                            LabeledField {
                                visible: decolog.rig.serialCapabilities.indexOf("stop_bits") >= 0
                                label: qsTr("Stop bits")
                                StyledComboBox {
                                    Layout.preferredWidth: 110
                                    readonly property var values: ["Default", "1", "2"]
                                    model: values
                                    currentIndex: Math.max(0, values.indexOf(decolog.rig.stopBits))
                                    onActivated: decolog.rig.stopBits = values[currentIndex]
                                }
                            }
                            LabeledField {
                                visible: decolog.rig.serialCapabilities.indexOf("serial_parity") >= 0
                                label: qsTr("Parity")
                                StyledComboBox {
                                    Layout.preferredWidth: 130
                                    readonly property var values: ["Default", "None", "Even", "Odd", "Mark", "Space"]
                                    model: values
                                    currentIndex: Math.max(0, values.indexOf(decolog.rig.parity))
                                    onActivated: decolog.rig.parity = values[currentIndex]
                                }
                            }
                            LabeledField {
                                visible: decolog.rig.serialCapabilities.indexOf("serial_handshake") >= 0
                                label: qsTr("Handshake")
                                StyledComboBox {
                                    Layout.preferredWidth: 145
                                    readonly property var values: ["Default", "None", "XONXOFF", "Hardware"]
                                    model: values
                                    currentIndex: Math.max(0, values.indexOf(decolog.rig.handshake))
                                    onActivated: decolog.rig.handshake = values[currentIndex]
                                }
                            }
                            LabeledField {
                                visible: decolog.rig.serialCapabilities.indexOf("civaddr") >= 0
                                label: qsTr("CI-V address")
                                StyledTextField {
                                    Layout.preferredWidth: 120
                                    placeholderText: qsTr("e.g. 0x94")
                                    text: decolog.rig.civAddress
                                    onEditingFinished: decolog.rig.civAddress = text
                                }
                            }
                        }
                        RowLayout {
                            spacing: 12
                            visible: decolog.rig.serialCapabilities.indexOf("dtr_state") >= 0
                                     || decolog.rig.serialCapabilities.indexOf("rts_state") >= 0
                            LabeledField {
                                visible: decolog.rig.serialCapabilities.indexOf("dtr_state") >= 0
                                label: qsTr("DTR state")
                                StyledComboBox {
                                    Layout.preferredWidth: 120
                                    readonly property var values: ["Unset", "ON", "OFF"]
                                    model: values
                                    currentIndex: Math.max(0, values.indexOf(decolog.rig.dtrState))
                                    onActivated: decolog.rig.dtrState = values[currentIndex]
                                }
                            }
                            LabeledField {
                                visible: decolog.rig.serialCapabilities.indexOf("rts_state") >= 0
                                label: qsTr("RTS state")
                                StyledComboBox {
                                    Layout.preferredWidth: 120
                                    readonly property var values: ["Unset", "ON", "OFF"]
                                    model: values
                                    currentIndex: Math.max(0, values.indexOf(decolog.rig.rtsState))
                                    onActivated: decolog.rig.rtsState = values[currentIndex]
                                }
                            }
                        }
                    }

                    RowLayout {
                        spacing: 12
                        visible: decolog.rig.link === "network"
                        LabeledField {
                            label: qsTr("Host")
                            StyledTextField {
                                Layout.preferredWidth: 180
                                text: decolog.rig.host
                                onEditingFinished: decolog.rig.host = text
                            }
                        }
                        LabeledField {
                            label: qsTr("Port")
                            StyledTextField {
                                Layout.preferredWidth: 90
                                text: String(decolog.rig.port)
                                onEditingFinished: decolog.rig.port = parseInt(text) || 4532
                            }
                        }
                        GlassButton {
                            Layout.alignment: Qt.AlignBottom
                            Layout.bottomMargin: 2
                            text: qsTr("Connect now")
                            tone: Theme.primaryColor
                            onClicked: decolog.rig.connectNow()
                        }
                        // Se non si sa quale porta e' quella giusta, la cerca lui.
                        GlassButton {
                            Layout.alignment: Qt.AlignBottom
                            Layout.bottomMargin: 2
                            text: decolog.rig.probing ? qsTr("Looking…") : qsTr("Find the radio")
                            tone: Theme.accentColor
                            enabled: !decolog.rig.probing
                            onClicked: decolog.rig.probeRadio()
                        }
                    }
                    // TCI: il WebSocket del programma della radio (ExpertSDR,
                    // Thetis, SDR Console…), come in Decodium.
                    RowLayout {
                        spacing: 12
                        visible: decolog.rig.link === "tci"
                        LabeledField {
                            label: qsTr("TCI server")
                            StyledTextField {
                                Layout.preferredWidth: 200
                                text: decolog.rig.tciAddress
                                placeholderText: "127.0.0.1:40001"
                                onEditingFinished: decolog.rig.tciAddress = text
                            }
                        }
                        LabeledField {
                            label: qsTr("Receiver")
                            StyledComboBox {
                                Layout.preferredWidth: 110
                                model: ["RX1", "RX2"]
                                currentIndex: Math.min(1, decolog.rig.tciTrx)
                                onActivated: decolog.rig.tciTrx = currentIndex
                            }
                        }
                        GlassButton {
                            Layout.alignment: Qt.AlignBottom
                            Layout.bottomMargin: 2
                            text: qsTr("Connect now")
                            tone: Theme.primaryColor
                            onClicked: decolog.rig.connectNow()
                        }
                    }
                    // flrig: il suo server XML-RPC.
                    RowLayout {
                        spacing: 12
                        visible: decolog.rig.link === "flrig"
                        LabeledField {
                            label: qsTr("flrig server")
                            StyledTextField {
                                Layout.preferredWidth: 200
                                text: decolog.rig.flrigAddress
                                placeholderText: "127.0.0.1:12345"
                                onEditingFinished: decolog.rig.flrigAddress = text
                            }
                        }
                        GlassButton {
                            Layout.alignment: Qt.AlignBottom
                            Layout.bottomMargin: 2
                            text: qsTr("Connect now")
                            tone: Theme.primaryColor
                            onClicked: decolog.rig.connectNow()
                        }
                    }
                    Note {
                        visible: decolog.rig.link === "flrig"
                        text: qsTr("flrig keeps the radio and shares it over XML-RPC (in flrig: Config → Setup → "
                                   + "Server, usually port 12345). DecoDXLog reads frequency and mode every second, "
                                   + "tunes the radio, uses its PTT and sends CW with flrig's keyer when the radio "
                                   + "has one. fldigi can stay connected to flrig at the same time.")
                    }
                    // OmniRig: Rig1 o Rig2.
                    RowLayout {
                        spacing: 12
                        visible: decolog.rig.link === "omnirig"
                        LabeledField {
                            label: qsTr("OmniRig radio")
                            StyledComboBox {
                                Layout.preferredWidth: 110
                                model: ["Rig 1", "Rig 2"]
                                currentIndex: decolog.rig.omniRigNumber === 2 ? 1 : 0
                                onActivated: decolog.rig.omniRigNumber = currentIndex + 1
                            }
                        }
                        GlassButton {
                            Layout.alignment: Qt.AlignBottom
                            Layout.bottomMargin: 2
                            text: qsTr("Connect now")
                            tone: Theme.primaryColor
                            onClicked: decolog.rig.connectNow()
                        }
                    }
                    Note {
                        visible: decolog.rig.link === "omnirig"
                        text: qsTr("OmniRig (by VE3NEA) keeps the serial port and shares the radio with every "
                                   + "program that asks: configure the radio in OmniRig itself (Rig 1 or Rig 2). "
                                   + "DecoDXLog reads frequency and mode, tunes the radio and uses its PTT. OmniRig "
                                   + "does not send CW: use the serial keyer below or another link for that.")
                    }
                    Note {
                        visible: decolog.rig.link === "tci"
                        text: qsTr("TCI is the protocol of Expert Electronics SDRs (SunSDR, ColibriNANO with "
                                   + "ExpertSDR) and of the programs that speak it: turn TCI on in the SDR "
                                   + "program (usually port 40001). DecoDXLog reads frequency and mode as soon as "
                                   + "they change, tunes the radio, uses its PTT and sends the CW macros with the "
                                   + "SDR's own keyer. Decodium can be connected at the same time: TCI accepts "
                                   + "more than one program.")
                    }

                    RowLayout {
                        spacing: 10
                        Pill {
                            text: decolog.rig.connected ? qsTr("radio connected") : qsTr("radio not connected")
                            tone: decolog.rig.connected ? Theme.accentColor : Theme.warningColor
                        }
                        Text {
                            Layout.fillWidth: true
                            text: decolog.rig.connected
                                  ? "%1 %2".arg(decolog.rig.frequencyLabel).arg(decolog.rig.mode)
                                  : decolog.rig.status
                            color: Theme.textSecondary
                            font.family: Theme.monoFamily
                            font.pixelSize: 12
                            elide: Text.ElideRight
                        }
                    }

                    //  La CAT condivisa, come in Decodium 4: la radio che tiene
                    //  DecoDXLog la usano anche gli altri programmi.
                    SectionTitle { text: qsTr("Shared CAT") }
                    RowLayout {
                        spacing: 12
                        ToggleSwitch {
                            id: shareOn
                            Layout.alignment: Qt.AlignBottom
                            text: qsTr("Share the CAT")
                            checked: decolog.rig.shareEnabled
                            onToggled: decolog.rig.configureShare(checked, parseInt(sharePortField.text) || 4533,
                                                                  shareControl.checked, sharePtt.checked)
                        }
                        LabeledField {
                            label: qsTr("Shared port")
                            StyledTextField {
                                id: sharePortField
                                Layout.preferredWidth: 90
                                text: String(decolog.rig.sharePort)
                                onEditingFinished: decolog.rig.configureShare(shareOn.checked, parseInt(text) || 4533,
                                                                              shareControl.checked, sharePtt.checked)
                            }
                        }
                        ToggleSwitch {
                            id: shareControl
                            Layout.alignment: Qt.AlignBottom
                            text: qsTr("Allow control")
                            enabled: shareOn.checked
                            checked: decolog.rig.shareControl
                            onToggled: decolog.rig.configureShare(shareOn.checked, parseInt(sharePortField.text) || 4533,
                                                                  checked, sharePtt.checked)
                        }
                        ToggleSwitch {
                            id: sharePtt
                            Layout.alignment: Qt.AlignBottom
                            text: qsTr("Allow transmit")
                            enabled: shareOn.checked && shareControl.checked
                            checked: decolog.rig.sharePtt
                            onToggled: decolog.rig.configureShare(shareOn.checked, parseInt(sharePortField.text) || 4533,
                                                                  shareControl.checked, checked)
                        }
                    }
                    ToggleSwitch {
                        text: qsTr("Allow connections from the local network")
                        checked: decolog.rig.shareLan
                        onToggled: decolog.rig.setShareLan(checked)
                    }
                    Text {
                        Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.warningColor
                        visible: decolog.rig.shareLan
                        text: qsTr("Local network clients can connect without a password. Control and transmit permissions apply to all connected clients. Protect this port with your firewall and never forward it to the Internet.")
                    }
                    Text {
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                        font.pixelSize: 12
                        color: decolog.rig.shareListening ? Theme.accentColor
                             : decolog.rig.shareEnabled ? Theme.errorColor : Theme.textSecondary
                        text: decolog.rig.shareListening
                              ? (decolog.rig.shareLan ? qsTr("Listening on the local network, port %1 · connected programs: %2") : qsTr("Listening on 127.0.0.1:%1 · connected programs: %2 · in the other programs choose \"Hamlib NET rigctl\" with 127.0.0.1:%1"))
                                    .arg(decolog.rig.sharePort).arg(decolog.rig.shareClients)
                              : decolog.rig.shareEnabled
                                ? qsTr("Sharing not started: %1").arg(decolog.rig.shareError)
                                : qsTr("Not shared: while DecoDXLog holds the radio, the other programs cannot use it.")
                    }
                    Note {
                        text: qsTr("As in Decodium 4: the radio DecoDXLog holds (serial, TCI, flrig, OmniRig) is offered "
                                   + "to the other programs on this computer with the rigctld protocol. By default they "
                                   + "only read frequency and mode; changing them needs \"Allow control\", transmitting "
                                   + "also needs \"Allow transmit\". If Decodium already shares its CAT on the same "
                                   + "port, give DecoDXLog another one.")
                    }
                    // Il contrario: la radio la tiene Decodium, e la condivide.
                    RowLayout {
                        spacing: 12
                        LabeledField {
                            label: qsTr("Use a shared CAT")
                            StyledTextField {
                                id: sharedAddress
                                Layout.preferredWidth: 160
                                text: "127.0.0.1:4533"
                            }
                        }
                        GlassButton {
                            Layout.alignment: Qt.AlignBottom
                            Layout.bottomMargin: 2
                            text: qsTr("Connect")
                            tone: Theme.primaryColor
                            onClicked: {
                                const parts = sharedAddress.text.trim().split(":")
                                decolog.rig.useSharedCat(parts[0] || "127.0.0.1", parseInt(parts[1]) || 4533)
                            }
                        }
                        Text {
                            Layout.fillWidth: true
                            wrapMode: Text.Wrap
                            text: qsTr("When Decodium holds the radio and shares it (Settings → CAT → Shared CAT), "
                                       + "DecoDXLog connects to it here: the link becomes \"rigctld already running\" on that address.")
                            color: Theme.textSecondary
                            font.pixelSize: 11
                        }
                    }

                    SectionTitle { text: qsTr("CW keyer") }
                    RowLayout {
                        spacing: 10
                        Text {
                            text: qsTr("Speed")
                            color: Theme.textSecondary
                            font.pixelSize: 12
                        }
                        Slider {
                            Layout.preferredWidth: 260
                            from: 10
                            to: 45
                            stepSize: 1
                            value: decolog.rig.wpm
                            onMoved: decolog.rig.wpm = Math.round(value)
                        }
                        Text {
                            text: qsTr("%1 wpm").arg(decolog.rig.wpm)
                            color: Theme.textPrimary
                            font.family: Theme.monoFamily
                            font.pixelSize: 13
                            font.bold: true
                        }
                    }
                    // Le macro si scrivono qui, senza passare dal contest: "+" ne
                    // aggiunge una, "−" la toglie.
                    SectionTitle { text: qsTr("CW macros") }
                    Note {
                        text: qsTr("On the left what the key shows, on the right what goes on air ({CALL}, {MYCALL}, "
                                   + "{RST}, {NR}, {EXCH}). The first twelve go on the F1-F12 keys, Esc stops. They are "
                                   + "also in the CW panel (Macros…, or right click on a key).")
                    }
                    CwMacroList {
                        id: setupMacros
                        Layout.fillWidth: true
                    }

                    //  Il manipolatore su una porta tutta sua: e' la via per
                    //  chi tiene Decodium aperto, che il CAT ce l'ha gia' lui.
                    SectionTitle { text: qsTr("Keying on a serial port") }
                    RowLayout {
                        spacing: 12
                        LabeledField {
                            label: qsTr("Keyer port")
                            StyledComboBox {
                                id: keyerPortBox
                                Layout.preferredWidth: 160
                                editable: true
                                model: [qsTr("none")].concat(decolog.rig.serialPorts())
                                Component.onCompleted: editText = decolog.rig.keyerPort
                                onActivated: decolog.rig.keyerPort = currentIndex === 0 ? "" : currentText
                                onEditTextChanged: if (activeFocus) decolog.rig.keyerPort = editText
                                Connections {
                                    target: decolog.rig
                                    function onChanged() {
                                        if (!keyerPortBox.activeFocus)
                                            keyerPortBox.editText = decolog.rig.keyerPort
                                    }
                                }
                            }
                        }
                        LabeledField {
                            label: qsTr("Keyer")
                            StyledComboBox {
                                Layout.preferredWidth: 170
                                readonly property var lines: ["DTR", "RTS", "WINKEYER"]
                                model: [qsTr("DTR pin"), qsTr("RTS pin"), qsTr("K1EL WinKeyer")]
                                currentIndex: Math.max(0, lines.indexOf(decolog.rig.keyerLine))
                                onActivated: decolog.rig.keyerLine = lines[currentIndex]
                            }
                        }
                        GlassButton {
                            Layout.alignment: Qt.AlignBottom
                            Layout.bottomMargin: 2
                            visible: decolog.rig.keyerNeedsReview && decolog.rig.keyerPort.length > 0
                            text: qsTr("Enable reviewed keyer")
                            onClicked: decolog.rig.enableKeyerAfterReview()
                        }
                        GlassButton {
                            Layout.alignment: Qt.AlignBottom
                            Layout.bottomMargin: 2
                            text: qsTr("Send VVV")
                            enabled: decolog.rig.keyerOn
                            onClicked: decolog.rig.testKeyer()
                        }
                        Pill {
                            Layout.alignment: Qt.AlignBottom
                            Layout.bottomMargin: 6
                            visible: decolog.rig.keyerPort.length > 0
                            text: decolog.rig.keyerNeedsReview ? qsTr("review port before opening")
                                  : !decolog.rig.keyerOn ? qsTr("port not open")
                                  : decolog.rig.keyerLine === "WINKEYER"
                                    ? (decolog.rig.winKeyerVersion > 0 ? qsTr("WinKeyer v%1 ready").arg(decolog.rig.winKeyerVersion)
                                                                       : qsTr("WinKeyer does not answer"))
                                    : qsTr("keyer ready")
                            tone: decolog.rig.keyerOn ? Theme.accentColor : Theme.errorColor
                        }
                    }
                    Note {
                        text: qsTr("With Decodium open the radio's CAT port is already taken, and a CAT "
                                   + "bridge cannot key. Here DecoDXLog keys by itself: it raises DTR or "
                                   + "RTS on a port of its own — the one wired to the keying circuit — so "
                                   + "Decodium keeps the CAT and the macros go on air anyway. Leave the "
                                   + "port on \"none\" to key through the CAT as before.")
                    }

                    //  SO2R: la seconda radio e la scatola OTRSP.
                    SectionTitle { text: qsTr("SO2R · two radios") }
                    Note { text: qsTr("Spot routing by band. Routed spots tune only the selected radio and do not change the active entry, transmit focus or Decodium. Unavailable radios are not substituted.") }
                    ToggleSwitch { text: qsTr("Apply radio rules to band changes too"); checked: decolog.cluster.routeBandChanges; onToggled: decolog.cluster.routeBandChanges=checked }
                    Note { text: qsTr("Routed tuning requires the selected radio to report RX. A transmission reported by Decodium also blocks tuning.") }
                    Flow {
                        Layout.fillWidth: true; spacing: 8
                        Repeater {
                            id: radioRouteRepeater
                            model: decolog.bands
                            Row {
                                required property string modelData
                                property alias routeControl: radioRouteControl
                                spacing: 4
                                Text { text: parent.modelData; color: Theme.textSecondary; anchors.verticalCenter: parent.verticalCenter }
                                StyledComboBox {
                                    id: radioRouteControl
                                    width: 110
                                    model: [qsTr("Default"), qsTr("Radio 1"), qsTr("Radio 2")]
                                    currentIndex: Number(decolog.cluster.bandRadioRoutes[parent.modelData] || 0)
                                    onActivated: decolog.cluster.setBandRadioRoute(parent.modelData,currentIndex)
                                }
                            }
                        }
                    }
                    SectionTitle { text: qsTr("Second rotor") }
                    RowLayout {
                        Layout.fillWidth: true
                        ToggleSwitch { text: qsTr("Second rotor"); checked: decolog.so2r.rotor2Enabled; onToggled: decolog.so2r.rotor2Enabled=checked }
                        LabeledField { label: qsTr("Protocol"); StyledComboBox { readonly property var ids:["rotctld","decorotor","arco"]; model:["rotctld","DecoRotor","ARCO TCP"]; currentIndex:Math.max(0,ids.indexOf(decolog.so2r.rotor2Backend)); onActivated:decolog.so2r.rotor2Backend=ids[currentIndex] } }
                        Pill { text: decolog.so2r.rotor2Connected ? qsTr("rotor 2 connected") : qsTr("rotor 2 not connected"); tone: decolog.so2r.rotor2Connected ? Theme.accentColor : Theme.warningColor }
                        Text { visible: decolog.so2r.rotor2AzimuthKnown; text: Math.round(decolog.so2r.rotor2Azimuth) + "°"; color: Theme.textSecondary }
                        Item { Layout.fillWidth: true }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        LabeledField { label: qsTr("Host"); StyledTextField { Layout.preferredWidth: 180; text: decolog.so2r.rotor2Host; onEditingFinished: decolog.so2r.rotor2Host=text } }
                        LabeledField { label: qsTr("Port"); StyledTextField { Layout.preferredWidth: 80; text: String(decolog.so2r.rotor2Port); onEditingFinished: decolog.so2r.rotor2Port=Number(text) } }
                        GlassButton { text: qsTr("Stop rotor 2"); enabled: decolog.so2r.rotor2Connected; onClicked: decolog.so2r.stopRotor2() }
                        Item { Layout.fillWidth: true }
                    }
                    ToggleSwitch { text: qsTr("Automatically point the assigned rotor when tuning a routed spot"); checked: decolog.cluster.autoPointRotor; onToggled: decolog.cluster.autoPointRotor=checked }
                    Note { text: qsTr("Rotor 2 antenna offsets are in degrees; zero means the antenna follows the rotor heading.") }
                    Flow {
                        Layout.fillWidth: true; spacing: 8
                        Repeater {
                            id: rotorRouteRepeater
                            model: decolog.bands
                            Row {
                                required property string modelData; spacing: 4
                                property alias routeControl: rotorRouteControl
                                property alias offsetControl: rotorOffsetControl
                                Text { text: parent.modelData; color: Theme.textSecondary; anchors.verticalCenter: parent.verticalCenter }
                                StyledComboBox { id: rotorRouteControl; width: 110; model: [qsTr("None"),qsTr("Rotor 1"),qsTr("Rotor 2")]
                                    currentIndex: Number(decolog.cluster.bandRotorRoutes[parent.modelData] || 0)
                                    onActivated: decolog.cluster.setBandRotorRoute(parent.modelData,currentIndex) }
                                StyledTextField { id: rotorOffsetControl; width: 54; placeholderText: "0°"; text: String(decolog.so2r.rotor2Offsets[parent.modelData] || 0)
                                    validator: IntValidator { bottom:-180; top:180 }
                                    onEditingFinished: if (acceptableInput) decolog.so2r.setRotor2Offset(parent.modelData,Number(text)) }
                            }
                        }
                    }
                    RowLayout {
                        spacing: 12
                        ToggleSwitch {
                            Layout.alignment: Qt.AlignBottom
                            text: qsTr("Second radio")
                            checked: decolog.so2r.enabled
                            onToggled: decolog.so2r.enabled = checked
                        }
                        LabeledField {
                            label: qsTr("How")
                            StyledComboBox {
                                Layout.preferredWidth: 190
                                readonly property var ids: decolog.rig.omniRigAvailable ? ["network", "tci", "flrig", "omnirig"]
                                                                                        : ["network", "tci", "flrig"]
                                model: [qsTr("rigctld (host:port)"), qsTr("TCI (RX2)"), qsTr("flrig")]
                                       .concat(decolog.rig.omniRigAvailable ? [qsTr("OmniRig")] : [])
                                currentIndex: Math.max(0, ids.indexOf(decolog.so2r.link))
                                onActivated: decolog.so2r.link = ids[currentIndex]
                            }
                        }
                        LabeledField {
                            label: decolog.so2r.link === "omnirig" ? qsTr("OmniRig radio (1 or 2)") : qsTr("Address")
                            StyledTextField {
                                Layout.preferredWidth: 170
                                text: decolog.so2r.address
                                placeholderText: "127.0.0.1:4533"
                                onEditingFinished: decolog.so2r.address = text
                            }
                        }
                    }
                    // Su due righe: tutte e cinque le cose in fila erano piu' larghe
                    // della finestra, e la pagina intera finiva tagliata a destra.
                    RowLayout {
                        spacing: 12
                        LabeledField {
                            label: qsTr("SO2R box (OTRSP)")
                            StyledComboBox {
                                Layout.preferredWidth: 130
                                model: [qsTr("none")].concat(decolog.so2r.serialPorts())
                                currentIndex: Math.max(0, model.indexOf(decolog.so2r.otrspPort))
                                onActivated: decolog.so2r.otrspPort = currentIndex === 0 ? "" : currentText
                            }
                        }
                        GlassButton {
                            Layout.alignment: Qt.AlignBottom
                            Layout.bottomMargin: 2
                            text: qsTr("Connect now")
                            enabled: decolog.so2r.enabled
                            onClicked: decolog.so2r.connectRadio2()
                        }
                    }
                    RowLayout {
                        visible: decolog.so2r.enabled
                        spacing: 10
                        Pill {
                            text: decolog.so2r.radio2Connected ? qsTr("radio 2 connected") : qsTr("radio 2 not connected")
                            tone: decolog.so2r.radio2Connected ? Theme.accentColor : Theme.warningColor
                        }
                        Pill {
                            visible: decolog.so2r.otrspPort.length > 0
                            text: decolog.so2r.otrspOpen ? qsTr("SO2R box ready") : qsTr("SO2R box port not open")
                            tone: decolog.so2r.otrspOpen ? Theme.accentColor : Theme.errorColor
                        }
                        Text {
                            text: decolog.so2r.radio2Status
                            color: Theme.textSecondary
                            font.family: Theme.monoFamily
                            font.pixelSize: 11
                        }
                    }
                    Note {
                        text: qsTr("Radio 1 is the one above; radio 2 is connected here. In the contest entry the "
                                   + "radio with the focus gets the band, the tuning and the CW: Ctrl+← and Ctrl+→ "
                                   + "choose radio 1 or 2, Pause swaps them, ` (backquote) toggles stereo listening. "
                                   + "The SO2R box (MK2R, SO2RDuino, YCCC…) follows through OTRSP: TX1/TX2 for the "
                                   + "transmitter, RX1/RX2 or RX1S/RX2S for the headphones. "
                                   + "Software focus is not an RF interlock: use the hardware interlock and verify the "
                                   + "actual station wiring before transmitting.")
                    }
                    Item { Layout.fillHeight: true }
                }

                // ── Rotore ──────────────────────────────────────────────────
                ColumnLayout {
                    spacing: 12
                    ToggleSwitch {
                        text: qsTr("Antenna rotor")
                        checked: decolog.rotor.enabled
                        onToggled: decolog.rotor.enabled = checked
                    }
                    RowLayout {
                        spacing: 12
                        LabeledField {
                            label: qsTr("Talks to")
                            StyledComboBox {
                                Layout.preferredWidth: 380
                                readonly property var ids: ["builtin", "decorotor", "rotctld", "arco"]
                                model: [qsTr("The control box, directly (built-in gateway)"),
                                        qsTr("DecoRotor (WebSocket)"), qsTr("rotctld (Hamlib) — any program")]
                                       .concat([qsTr("MicroHAM ARCO / Yaesu GS-232")])
                                currentIndex: Math.max(0, ids.indexOf(decolog.rotor.backend))
                                onActivated: decolog.rotor.backend = ids[currentIndex]
                            }
                        }
                        LabeledField {
                            visible: decolog.rotor.backend !== "builtin" && !(decolog.rotor.backend === "arco" && decolog.rotor.arcoTransport === "serial")
                            label: decolog.rotor.backend === "arco" ? qsTr("ARCO IP address") : qsTr("Host")
                            StyledTextField {
                                Layout.preferredWidth: 180
                                text: decolog.rotor.host
                                placeholderText: "127.0.0.1"
                                onEditingFinished: decolog.rotor.host = text
                            }
                        }
                        LabeledField {
                            visible: decolog.rotor.backend !== "builtin" && !(decolog.rotor.backend === "arco" && decolog.rotor.arcoTransport === "serial")
                            label: decolog.rotor.backend === "arco" ? qsTr("GS-232 TCP port") : qsTr("Port")
                            StyledTextField {
                                Layout.preferredWidth: 100
                                text: decolog.rotor.port
                                onEditingFinished: decolog.rotor.port = parseInt(text) || 0
                            }
                        }
                        LabeledField {
                            label: qsTr("Beamwidth")
                            StyledComboBox {
                                Layout.preferredWidth: 120
                                readonly property var values: [20, 30, 45, 60, 90, 120]
                                model: values.map(v => v + "°")
                                currentIndex: Math.max(0, values.indexOf(decolog.rotor.beamwidth))
                                onActivated: decolog.rotor.beamwidth = values[currentIndex]
                            }
                        }
                    }
                    RowLayout {
                        spacing: 12
                        visible: decolog.rotor.backend === "arco"
                        LabeledField {
                            label: qsTr("Connection")
                            StyledComboBox {
                                Layout.preferredWidth: 180
                                readonly property var ids: ["tcp", "serial"]
                                model: [qsTr("Network (TCP)"), qsTr("USB / RS-232 serial")]
                                currentIndex: Math.max(0, ids.indexOf(decolog.rotor.arcoTransport))
                                onActivated: decolog.rotor.arcoTransport = ids[currentIndex]
                            }
                        }
                        LabeledField {
                            visible: decolog.rotor.arcoTransport === "serial"
                            label: qsTr("ARCO serial port")
                            StyledComboBox {
                                Layout.preferredWidth: 300
                                editable: true
                                model: decolog.rotor.serialPorts()
                                Component.onCompleted: editText = decolog.rotor.arcoSerialPort
                                onActivated: decolog.rotor.arcoSerialPort = currentText
                                onEditTextChanged: if (activeFocus) decolog.rotor.arcoSerialPort = editText
                            }
                        }
                        LabeledField {
                            visible: decolog.rotor.arcoTransport === "serial"
                            label: qsTr("Baud")
                            StyledComboBox {
                                Layout.preferredWidth: 120
                                readonly property var values: [1200, 2400, 4800, 9600, 19200, 38400, 57600, 115200]
                                model: values.map(String)
                                currentIndex: Math.max(0, values.indexOf(decolog.rotor.arcoSerialBaud))
                                onActivated: decolog.rotor.arcoSerialBaud = values[currentIndex]
                            }
                        }
                    }
                    // Il gateway integrato: DecoDXLog apre la seriale del control
                    // box e fa da DecoRotor per l'app e per gli altri programmi.
                    RowLayout {
                        spacing: 12
                        visible: decolog.rotor.backend === "builtin"
                        LabeledField {
                            label: qsTr("Control box port")
                            StyledComboBox {
                                id: rotorPortBox
                                Layout.preferredWidth: 130
                                property var ports: []
                                model: ports
                                // "—" in cima: finche' non si sceglie, nessuna porta.
                                Component.onCompleted: {
                                    const list = decolog.rotor.serialPorts()
                                    const now = decolog.rotor.gatewaySerialPort
                                    if (now.length > 0 && list.indexOf(now) < 0)
                                        list.unshift(now)
                                    list.unshift("—")
                                    ports = list
                                    currentIndex = Math.max(0, list.indexOf(now))
                                }
                                onActivated: decolog.rotor.gatewaySerialPort = currentIndex > 0 ? ports[currentIndex] : ""
                            }
                        }
                        LabeledField {
                            label: qsTr("Control box")
                            StyledComboBox {
                                Layout.preferredWidth: 260
                                readonly property var models: decolog.rotor.gatewayModels()
                                model: models.map(m => m.label)
                                currentIndex: Math.max(0, models.findIndex(m => m.key === decolog.rotor.gatewayModel))
                                onActivated: decolog.rotor.gatewayModel = models[currentIndex].key
                            }
                        }
                        ToggleSwitch {
                            Layout.alignment: Qt.AlignBottom
                            text: qsTr("Simulated")
                            checked: decolog.rotor.gatewaySimulate
                            onToggled: decolog.rotor.gatewaySimulate = checked
                        }
                    }
                    Note {
                        visible: decolog.rotor.backend === "builtin" && decolog.rotor.gatewayModel === "yaesu_gs232"
                        text: qsTr("Yaesu G-450 (GS-232 protocol): azimuth only, 9600 baud. It is not detected by itself, so it is chosen here. "
                                   + "It turns up to 450°: set the azimuth maximum to 450 in the rotator window settings to use the whole overlap.")
                    }
                    RowLayout {
                        spacing: 12
                        visible: decolog.rotor.backend === "builtin"
                        LabeledField {
                            label: qsTr("App port (WebSocket)")
                            StyledTextField {
                                Layout.preferredWidth: 90
                                text: decolog.rotor.gatewayWsPort
                                onEditingFinished: decolog.rotor.gatewayWsPort = parseInt(text) || 8765
                            }
                        }
                        LabeledField {
                            label: qsTr("Web page port")
                            StyledTextField {
                                Layout.preferredWidth: 90
                                text: decolog.rotor.httpPort
                                onEditingFinished: { decolog.rotor.httpPort = parseInt(text) || 8080; decolog.rotor.reconnect() }
                            }
                        }
                        LabeledField {
                            label: qsTr("rotctld port")
                            StyledTextField {
                                Layout.preferredWidth: 90
                                text: decolog.rotor.gatewayRotctldPort
                                onEditingFinished: decolog.rotor.gatewayRotctldPort = parseInt(text) || 0
                            }
                        }
                        GlassButton {
                            Layout.alignment: Qt.AlignBottom
                            Layout.bottomMargin: 2
                            text: qsTr("Take them from DecoRotor")
                            tone: Theme.primaryColor
                            onClicked: {
                                decolog.rotor.importDecoRotor("")
                                const list = decolog.rotor.serialPorts()
                                const now = decolog.rotor.gatewaySerialPort
                                if (now.length > 0 && list.indexOf(now) < 0)
                                    list.unshift(now)
                                list.unshift("—")
                                rotorPortBox.ports = list
                                rotorPortBox.currentIndex = Math.max(0, list.indexOf(now))
                            }
                        }
                    }
                    Text {
                        Layout.fillWidth: true
                        visible: decolog.rotor.backend === "builtin" && decolog.rotor.gatewayProblems.length > 0
                        wrapMode: Text.Wrap
                        text: qsTr("Ports in use by another program (is DecoRotor still running?): %1")
                              .arg(decolog.rotor.gatewayProblems.join(" · "))
                        color: Theme.warningColor
                        font.family: Theme.monoFamily
                        font.pixelSize: 11
                    }
                    Note {
                        visible: decolog.rotor.backend === "builtin"
                        text: qsTr("DecoDXLog itself opens the serial port of the PRO.SIS.TEL control box and does "
                                   + "what DecoRotor did: the phone app, the web page and the station programs "
                                   + "(rotctld: N1MM+, Log4OM, PstRotator…) connect to this computer on the same "
                                   + "ports as before. Close DecoRotor first: the serial port and the ports can "
                                   + "have only one owner. The stations on the app map come from Decodium and "
                                   + "the cluster, through DecoDXLog.")
                    }
                    ToggleSwitch {
                        text: qsTr("Follow the call Decodium is working")
                        checked: decolog.rotor.followDx
                        onToggled: decolog.rotor.followDx = checked
                    }
                    RowLayout {
                        spacing: 8
                        GlassButton {
                            text: qsTr("Connect again")
                            enabled: decolog.rotor.enabled
                            onClicked: decolog.rotor.reconnect()
                        }
                        Text {
                            Layout.fillWidth: true
                            wrapMode: Text.Wrap
                            text: decolog.rotor.status
                            color: decolog.rotor.connected ? Theme.accentColor : Theme.warningColor
                            font.family: Theme.monoFamily
                            font.pixelSize: 12
                        }
                    }
                    Note {
                        visible: decolog.rotor.backend !== "builtin"
                        text: decolog.rotor.backend === "arco"
                              ? qsTr("ARCO must be set to Yaesu GS-232. Its LAN page must be enabled before using TCP; "
                                     + "the standard ARCO control port shown in its setup is 4001. USB and RS-232 use 8/N/1; "
                                     + "USB baud rate is ignored by ARCO, while RS-232 uses the rate configured on ARCO.")
                              : qsTr("DecoRotor is the gateway of the family: it reads the Prosistel control box on the "
                                   + "serial port and publishes it on the network (WebSocket 8765). With rotctld any "
                                   + "other rotor program works too — DecoRotor itself answers on 4532. DecoDXLog never "
                                   + "touches the serial port: it only says where to point, and the control box keeps "
                                   + "its own limits.")
                    }
                    Note {
                        text: qsTr("Where a bearing is known — a cluster spot, the call being worked, a QSO with a "
                                   + "grid — the rotor menu points there. The panel is in the right column, with the "
                                   + "compass and the STOP.")
                    }

                    // Le antenne per banda: sullo stesso palo un'antenna puo'
                    // guardare di lato rispetto al rotore (il dipolo dei 40 a
                    // croce sulla direttiva dei 20). Sulla banda della radio il
                    // quadrante mostra dove guarda lei, e i puntamenti la seguono.
                    SectionTitle { text: qsTr("Antennas per band") }
                    Note {
                        text: qsTr("For each band, the antenna you use and how many degrees it looks away from the "
                                   + "rotor (for example +90 for a 40 m dipole mounted across the 20 m beam). On that "
                                   + "band the compass shows where that antenna looks, and pointing at a bearing turns "
                                   + "the rotor so that it is that antenna looking there. Bands not listed: the antenna "
                                   + "looks where the rotor looks.")
                    }
                    Repeater {
                        model: decolog.rotor.bandAntennas
                        RowLayout {
                            id: antennaRow
                            required property var modelData
                            required property int index
                            spacing: 8
                            function save(band, name, off) {
                                decolog.rotor.setBandAntenna(index, band, name, off)
                            }
                            StyledComboBox {
                                id: antennaBand
                                Layout.preferredWidth: 100
                                readonly property var bands: ["160m", "80m", "60m", "40m", "30m", "20m", "17m", "15m",
                                                              "12m", "10m", "6m", "4m", "2m", "70cm", "23cm"]
                                model: [qsTr("— band —")].concat(bands)
                                currentIndex: Math.max(0, bands.indexOf(antennaRow.modelData.band) + 1)
                                onActivated: antennaRow.save(currentIndex > 0 ? bands[currentIndex - 1] : "",
                                                             antennaName.text, antennaOffset.value)
                            }
                            StyledTextField {
                                id: antennaName
                                Layout.preferredWidth: 220
                                mono: false
                                placeholderText: qsTr("Antenna (e.g. 40 m rotary dipole)")
                                text: antennaRow.modelData.antenna
                                onEditingFinished: if (text !== antennaRow.modelData.antenna)
                                    antennaRow.save(antennaRow.modelData.band, text, antennaOffset.value)
                            }
                            StyledTextField {
                                id: antennaOffset
                                readonly property int value: parseInt(text) || 0
                                Layout.preferredWidth: 70
                                horizontalAlignment: TextInput.AlignRight
                                validator: IntValidator { bottom: -180; top: 180 }
                                text: String(antennaRow.modelData.offset)
                                onEditingFinished: if (value !== antennaRow.modelData.offset)
                                    antennaRow.save(antennaRow.modelData.band, antennaName.text, value)
                            }
                            Text {
                                text: qsTr("degrees")
                                color: Theme.textSecondary
                                font.pixelSize: 11
                            }
                            GlassButton {
                                text: "−"
                                tone: Theme.errorColor
                                minimumWidth: 30
                                implicitWidth: 30
                                fontPixelSize: 14
                                onClicked: decolog.rotor.removeBandAntenna(antennaRow.index)
                            }
                        }
                    }
                    RowLayout {
                        spacing: 10
                        GlassButton {
                            text: qsTr("+ Add a band")
                            tone: Theme.accentColor
                            onClicked: decolog.rotor.addBandAntenna()
                        }
                        Text {
                            visible: decolog.rotor.activeAntenna.antenna !== undefined
                            text: qsTr("Now: %1 · %2 (%3°)").arg(decolog.rotor.activeAntenna.band || "")
                                                           .arg(decolog.rotor.activeAntenna.antenna || "—")
                                                           .arg(decolog.rotor.activeAntenna.offset > 0
                                                                ? "+" + decolog.rotor.activeAntenna.offset
                                                                : decolog.rotor.activeAntenna.offset)
                            color: Theme.accentColor
                            font.family: Theme.monoFamily
                            font.pixelSize: 12
                        }
                    }
                    Item { Layout.fillHeight: true }
                }

                // ── Backup ──────────────────────────────────────────────────
                ColumnLayout {
                    spacing: 12
                    ToggleSwitch {
                        text: qsTr("Nightly backup")
                        checked: decolog.backupEnabled
                        onToggled: decolog.backupEnabled = checked
                    }
                    GridLayout {
                        Layout.fillWidth: true
                        columns: 3
                        columnSpacing: 10
                        LabeledField {
                            Layout.columnSpan: 3
                            Layout.fillWidth: true
                            label: qsTr("Folder")
                            RowLayout {
                                Layout.fillWidth: true
                                StyledTextField { id: backupDirField; Layout.fillWidth: true }
                                GlassButton { text: qsTr("Browse…"); onClicked: folderDialog.open() }
                            }
                        }
                        LabeledField {
                            label: qsTr("Time (local)")
                            StyledTextField { id: backupTimeField; Layout.preferredWidth: 100; placeholderText: "02:00" }
                        }
                        LabeledField {
                            label: qsTr("Keep copies")
                            StyledTextField { id: keepField; Layout.preferredWidth: 100; validator: IntValidator { bottom: 1; top: 365 } }
                        }
                    }
                    RowLayout {
                        spacing: 8
                        Tile { label: qsTr("Last backup"); value: decolog.lastBackup.length ? decolog.lastBackup : qsTr("never") }
                        Tile { label: qsTr("File"); value: decolog.lastBackupInfo.length ? decolog.lastBackupInfo : "—" }
                    }
                    RowLayout {
                        spacing: 8
                        GlassButton {
                            text: qsTr("Back up now")
                            tone: Theme.primaryColor
                            filled: true
                            onClicked: { if (root.apply()) decolog.backupNow() }
                        }
                        // Una copia che non si sa rimettere non serve a niente.
                        GlassButton {
                            text: qsTr("Restore a backup…")
                            tone: Theme.warningColor
                            onClicked: { if (root.apply()) root.restoreRequested() }
                        }
                    }
                    Note { text: qsTr("A consistent copy made with SQLite VACUUM INTO, even while DecoDXLog is logging. If the PC is off at the chosen time, the copy is made as soon as DecoDXLog is open.") }
                    Item { Layout.fillHeight: true }
                }
                CallListSettings { controller: decolog.callLists }
            }
            }
        }

        Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.borderSoft }
        RowLayout {
            Layout.fillWidth: true
            Layout.margins: 12
            spacing: 10
            Text {
                text: decolog.lastBackup.length
                      ? qsTr("Backup nightly %1 → %2 · last %3").arg(decolog.backupTime).arg(decolog.backupDir).arg(decolog.lastBackup)
                      : qsTr("Backup nightly %1 → %2").arg(decolog.backupTime).arg(decolog.backupDir)
                Layout.fillWidth: true
                elide: Text.ElideMiddle
                color: Theme.textSecondary
                font.family: Theme.monoFamily
                font.pixelSize: 11
            }
            Text { visible: !!root.importedNetworkMessage; text: root.importedNetworkMessage; color: Theme.errorColor; wrapMode: Text.Wrap; Layout.maximumWidth: 350 }
            GlassButton { text: qsTr("Cancel"); onClicked: root.reject() }
            GlassButton {
                text: qsTr("Apply")
                tone: Theme.accentColor
                filled: true
                onClicked: { if (root.apply()) root.accept() }
            }
        }
    }
}
