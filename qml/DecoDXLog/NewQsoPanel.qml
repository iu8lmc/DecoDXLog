// DecoDXLog — a sinistra: il QSO appena arrivato da Decodium e la scheda compatta
// per quelli a voce (mockup 1a). La scheda completa e' NewQsoDialog.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Window
import QtCore
import Decodium.UI

GlassPanel {
    id: root

    signal expandRequested()

    readonly property var last: decolog.incoming.length > 0 ? decolog.incoming[0] : null
    property var balloonIncoming: null
    readonly property alias incomingBalloonItem: incomingCard
    readonly property alias incomingBalloonWindow: incomingWindow
    readonly property alias incomingBalloonPosition: incomingPosition
    function persistIncomingPosition() {
        incomingPosition.screenX = incomingWindow.x
        incomingPosition.screenY = incomingWindow.y
        incomingPosition.hasScreenPosition = true
        incomingPosition.setValue("screenX", incomingPosition.screenX)
        incomingPosition.setValue("screenY", incomingPosition.screenY)
        incomingPosition.setValue("hasScreenPosition", true)
        incomingPosition.sync()
    }
    function probeIncomingPositionTransfer(second) {
        incomingWindow.x = second ? 1400 : -800
        incomingWindow.y = second ? 200 : 100
        root.persistIncomingPosition()
    }
    Settings { id: queueSettings; category: "newQsoQueue"; property bool shown: true }
    Settings {
        id: incomingPosition
        category: "incomingBalloon"
        property real xFraction: -1
        property real yFraction: -1
        property int screenX: 0
        property int screenY: 0
        property bool hasScreenPosition: false
    }
    Timer { id: incomingBalloonTimer; interval: 4800; repeat: false; onTriggered: root.balloonIncoming = null }
    Connections {
        target: decolog
        function onIncomingChanged() {
            const item = decolog.incoming.length > 0 ? decolog.incoming[0] : null
            if (!item) return
            root.balloonIncoming = Object.assign({}, item)
            incomingBalloonTimer.restart()
            // A tool window can be behind other applications on another screen.
            // Raising it does not transfer keyboard focus to the notification.
            Qt.callLater(function() { if (root.balloonIncoming) incomingWindow.raise() })
        }
    }
    readonly property var visibleFields: decolog.newQsoVisibleFields
    readonly property var liveCustomFields: decolog.newQsoCustomFields
    property var customFields: []
    property bool customRefreshPending: false
    readonly property bool customDefinitionsChanged: JSON.stringify(customFields) !== JSON.stringify(liveCustomFields)
    onLiveCustomFieldsChanged: {
        if (!root.manualEntryStarted && !callField.text.trim().length && Object.keys(root.customAdifValues()).length === 0)
            root.customFields=JSON.parse(JSON.stringify(root.liveCustomFields))
    }
    property var experimentalSelection: ({})
    property var forcedDxcc: ({})
    property string forcedDxccCall: ""
    property var appliedZoneSuggestion: ({})
    DxccPicker {
        id: dxccPicker
        callsign: callField.text
        objectName: "compactDxccPicker"
        onEntitySelected: (entity) => {
            if (root.forcedDxcc.dxcc && Number(root.forcedDxcc.dxcc) !== Number(entity.dxcc)) {
                if (root.appliedZoneSuggestion.cq && forcedCqZone.text === root.appliedZoneSuggestion.cq) forcedCqZone.text = ""
                if (root.appliedZoneSuggestion.itu && forcedItuZone.text === root.appliedZoneSuggestion.itu) forcedItuZone.text = ""
                root.appliedZoneSuggestion = ({})
            }
            root.forcedDxcc = entity
            root.forcedDxccCall = callField.text.trim().toUpperCase()
            if (entity.zoneSuggestion) {
                forcedCqZone.text = entity.zoneSuggestion.cqZone > 0 ? String(entity.zoneSuggestion.cqZone) : ""
                forcedItuZone.text = entity.zoneSuggestion.ituZone > 0 ? String(entity.zoneSuggestion.ituZone) : ""
                root.appliedZoneSuggestion = {cq: forcedCqZone.text, itu: forcedItuZone.text}
            }
        }
    }
    property bool manualEntryStarted: false
    function beginManualEntry(isDateOrTime) {
        if (manualEntryStarted) return
        manualEntryStarted = true
        if (!isDateOrTime) resetTime()
    }
    component EntryTextField: StyledTextField {
        property bool trackManualEntry: true
        property bool dateOrTime: false
        onTextEdited: if (trackManualEntry) root.beginManualEntry(dateOrTime)
    }
    readonly property var experimentalGrant: {
        if (!decolog.net || !decolog.net.durableSerialGrantForQso) return ({})
        const status = decolog.net.durableSerialStatus
        return decolog.net.durableSerialGrantForQso()
    }

    function fieldVisible(name) { return root.visibleFields.indexOf(name) >= 0 }
    function defaultTxPower() {
        const power = decolog.stationProfiles.activeProfile.defaultTxPwr
        return power > 0 ? String(power) : ""
    }
    function customAdifValues() {
        const values = ({})
        for (let i = 0; i < customFieldRepeater.count; ++i) {
            const item = customFieldRepeater.itemAt(i)
            if (item && item.fieldValue.trim().length > 0)
                values[item.adifName] = item.fieldValue.trim()
        }
        return values
    }
    function clearCustomFields() {
        for (let i = 0; i < customFieldRepeater.count; ++i) {
            const item = customFieldRepeater.itemAt(i)
            if (item)
                item.fieldValue = ""
        }
    }
    function refreshCustomDefinitions() {
        if (root.customRefreshPending) return false
        const values=({})
        for (let i=0; i<customFieldRepeater.count; ++i) {
            const item=customFieldRepeater.itemAt(i)
            if (item && item.fieldValue.length) values[item.adifName]=item.fieldValue
        }
        const next=JSON.parse(JSON.stringify(root.liveCustomFields))
        for (const name of Object.keys(values)) {
            const field=next.find(x => String(x.name) === name)
            if (!field || field.formula) {
                formError.text=qsTr("Cannot refresh while %1 contains a value and is removed or calculated. Copy or clear that value first.").arg(name)
                return false
            }
        }
        root.customRefreshPending=true; root.customFields=next
        Qt.callLater(function() {
            for (let i=0; i<customFieldRepeater.count; ++i) {
                const item=customFieldRepeater.itemAt(i)
                if (item && values[item.adifName] !== undefined) item.fieldValue=values[item.adifName]
            }
            root.customRefreshPending=false; formError.text=""
        })
        return true
    }
    // Entry point shared by the header button and the isolated UI smoke test.
    function loadNextQueuedCall() {
        if (callField.text.trim().length) {
            queueError.text = qsTr("Clear the current callsign before loading the queue.")
            return false
        }
        const next = decolog.net.takeQueuedCall()
        if (!next) return false
        root.beginManualEntry(false)
        callField.text = next
        callField.forceActiveFocus()
        queueError.text = ""
        return true
    }
    function probeCallQueue() {
        callField.text = "K1BUSY"
        const a=decolog.net.queueCall("K1ABC"), b=decolog.net.queueCall("DL1XYZ/P")
        const duplicate=decolog.net.queueCall("k1abc")
        const blocked=!root.loadNextQueuedCall()
        console.warn("PROBE callqueue blocked=" + blocked + " current=" + callField.text + " count=" + decolog.net.queuedCalls.length + " duplicate=" + (duplicate.length>0))
        decolog.net.moveQueuedCall(1,-1); callField.text=""
        const loaded=root.loadNextQueuedCall()
        console.warn("PROBE callqueue loaded=" + loaded + " current=" + callField.text + " next=" + decolog.net.queuedCalls.join(",") + " qsos=" + decolog.currentLogInfo().qsos)
    }
    function showFieldSettings() { fieldsDialog.open() }
    function probeTypedSetup() { fieldsDialog.open(); fieldsDialog.probeTyped() }
    function probeStaleFieldsSetup(name) { fieldsDialog.open(); fieldsDialog.probeStaleDefinitions(name) }
    function probeRepairFieldsSetup() { fieldsDialog.open(); fieldsDialog.probeRepairDefinitions() }
    function probeRecoveryFieldsSetup() { fieldsDialog.open(); fieldsDialog.probeRecoveryArchive() }
    function probeCompactCustomRefresh() {
        const input=customFieldRepeater.itemAt(0), note=customFieldRepeater.itemAt(1)
        if (!input || !note) { console.warn("PROBE compact custom fields missing"); return }
        callField.text="K1TYP"; freqField.text="14.050"; modeBox.editText="CW"
        input.fieldValue="12"; note.fieldValue="portable"
        const revised=JSON.parse(JSON.stringify(root.customFields)); revised[0].label="Updated power"
        const updateError=decolog.saveNewQsoPanelSettings(decolog.newQsoVisibleFields,revised)
        root.submit(); const stale=formError.text
        const refreshed=root.refreshCustomDefinitions()
        Qt.callLater(function() {
            const preserved=root.customAdifValues(); root.submit()
            console.warn("PROBE compact custom " + JSON.stringify({updateError:updateError, stale:stale,
                refreshed:refreshed, preserved:preserved, saved:formError.text}))
        })
    }
    property bool probeExternalCustomRetry: false
    function probeExternalCustomChange(retry) {
        probeExternalCustomRetry=!!retry
        const input = customFieldRepeater.itemAt(0)
        if (!input) { console.warn("PROBE external custom missing"); return }
        callField.text = "K1TYP"; freqField.text = "14.050"; modeBox.editText = "CW"
        input.fieldValue = "12"
        console.warn("PROBE external custom ready")
        externalCustomSubmit.start()
    }
    Timer {
        id: externalCustomSubmit; interval: 2500
        onTriggered: { root.submit(); console.warn("PROBE external custom result " + formError.text); if (root.probeExternalCustomRetry) externalCustomRetry.start() }
    }
    Timer { id:externalCustomRetry; interval:3000; onTriggered: { const before={call:callField.text, fields:root.customAdifValues()}; root.submit(); console.warn("PROBE external custom retry " + JSON.stringify({before:before,error:formError.text})) } }

    title: qsTr("New QSO")
    dotColor: Theme.accentColor
    padding: 0
    headerTools: [
        Text {
            anchors.verticalCenter: parent.verticalCenter
            text: qsTr("manual")
            color: Theme.textSecondary
            font.family: Theme.monoFamily
            font.pixelSize: 11
        },
        Text {
            anchors.verticalCenter: parent.verticalCenter
            text: "⚙"
            color: settingsArea.containsMouse ? Theme.primaryColor : Theme.textSecondary
            font.pixelSize: Theme.fontSize + 1
            MouseArea {
                id: settingsArea
                anchors.fill: parent
                anchors.margins: -4
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                Accessible.name: qsTr("Configure New QSO fields")
                onClicked: root.showFieldSettings()
            }
            ToolTip.visible: settingsArea.containsMouse
            ToolTip.text: qsTr("Choose fields")
        },
        Text {
            anchors.verticalCenter: parent.verticalCenter
            text: "⤢"
            color: expandArea.containsMouse ? Theme.primaryColor : Theme.textSecondary
            font.pixelSize: Theme.fontSize + 2
            MouseArea {
                id: expandArea
                anchors.fill: parent
                anchors.margins: -4
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: root.expandRequested()
            }
            ToolTip.visible: expandArea.containsMouse
            ToolTip.text: qsTr("Full form (Ctrl+N)")
        }
    ]

    // Per le schermate di prova: apre la tendina dei modi.
    function showModes() { modeBox.popup.open() }
    function probeSpotSnapshot() { return {call:callField.text, mode:modeBox.editText, freq:freqField.text} }
    function probeSharedSerialWarning() { return { visible: sharedSerialWarning.visible, text: sharedSerialWarning.text, width: sharedSerialWarning.width, height: sharedSerialWarning.height, implicitHeight: sharedSerialWarning.implicitHeight } }
    // Per le prove: i rapporti che il modulo mette passando da un modo all'altro.
    function probeReports(modes) {
        const out = []
        for (const m of modes) {
            const i = modeBox.find(m)
            if (i >= 0) modeBox.currentIndex = i
            out.push(m + "=" + sentField.text + "/" + rcvdField.text)
        }
        // Scritto a mano: non si tocca piu'.
        sentField.text = "57"
        modeBox.currentIndex = modeBox.find("CW")
        out.push("manual CW=" + sentField.text + "/" + rcvdField.text)
        return out.join(" ")
    }

    // La radio va dove si sceglie, come nell'inserimento della gara: una
    // banda nuova porta la radio li' (dove la si era lasciata in quel modo, o
    // all'inizio del segmento del modo), un modo nuovo cambia il modo. Senza
    // radio e senza Decodium la frequenza si scrive lo stesso nel campo.
    property var bandMemory: ({})
    property double lastQsy: 0
    property string clusterDigitalMode: ""
    property double clusterDigitalDial: 0
    function memoryKey(band, mode) {
        const m = ["LSB", "USB", "AM", "FM", "SSB"].indexOf(mode) >= 0 ? "SSB"
                : mode === "CW-R" || mode === "CWR" ? "CW" : mode
        return band + "|" + m
    }
    function qsyTo(band, mode, bandChanged) {
        if (!band || band === "—")
            return
        const m = String(mode || "").toUpperCase()
        const here = parseFloat(decolog.shownFrequency || "0")
        const hereBand = here > 0 ? decolog.bandForFrequency(String(here)) : ""
        const hereMode = String(decolog.shownMode || "").toUpperCase()
        if (hereBand.length > 0 && hereMode.length > 0)
            root.bandMemory[root.memoryKey(hereBand, hereMode)] = here
        let mhz = 0
        if (bandChanged || band !== hereBand)
            mhz = root.bandMemory[root.memoryKey(band, m)] || decolog.bandFrequency(band, m)
        // I digitali hanno la loro frequenza di chiamata anche restando in banda.
        else if (["FT8", "FT4", "FT2"].indexOf(m) >= 0)
            mhz = decolog.bandFrequency(band, m)
        if (mhz > 0)
            freqField.text = Number(mhz).toFixed(6)
        if (decolog.rig.connected || decolog.decoLinkClients.length > 0) {
            root.lastQsy = Date.now()
            root.clusterDigitalMode = ["FT8", "FT4", "FT2"].indexOf(m) >= 0 && mhz > 0 ? m : ""
            root.clusterDigitalDial = root.clusterDigitalMode ? mhz : 0
            decolog.tuneTo(mhz, m)
        }
    }

    // E al contrario: girando la manopola, o cambiando modo sulla radio,
    // frequenza, banda e modo qui seguono — tranne mentre si scrive la
    // frequenza a mano, e subito dopo aver mandato la radio da qualche parte.
    Connections {
        target: decolog
        function onTuningChanged() {
            // Un errore o un tentativo CAT fallito emette comunque un cambio
            // di stato. Non usare l'ultima frequenza/modo di Decodium rimasti
            // in memoria quando nessuna sorgente e' realmente collegata.
            if (!decolog.rig.connected && !decolog.clientConnected)
                return
            if (Date.now() - root.lastQsy < 2500 || freqField.activeFocus)
                return
            const f = decolog.shownFrequency || ""
            const raw = String(decolog.shownMode || "").toUpperCase()
            // A digital spot's CAT carrier can be USB while its log mode is
            // FT8/FT4/FT2. Keep the signal frequency while the rig remains on
            // the chosen dial; a different dial or mode resumes normal follow.
            if (root.clusterDigitalMode && root.clusterDigitalDial > 0 && Number(f) > 0
                    && Math.abs(Number(f) - root.clusterDigitalDial) < 0.000020
                    && (raw === "USB" || raw === "PKTUSB" || raw === root.clusterDigitalMode))
                return
            root.clusterDigitalMode = ""; root.clusterDigitalDial = 0
            if (f.length > 0 && f !== freqField.text)
                freqField.text = f
            const m = raw === "LSB" || raw === "USB" ? "SSB" : raw === "CW-R" || raw === "CWR" ? "CW" : raw
            const i = modeBox.find(m)
            if (i >= 0 && modeBox.currentIndex !== i && !modeBox.activeFocus)
                modeBox.currentIndex = i
        }
    }

    // Il rapporto di partenza secondo il modo: 59 in fonia, 599 in CW, RTTY e
    // PSK, i dB nei modi di WSJT (FT8, FT4, FT2…), dove 59 non vuol dire niente.
    // Si cambia da solo solo se nel campo c'e' ancora un valore di partenza:
    // quello scritto dall'operatore non si tocca.
    readonly property var defaultReports: ["", "59", "599", "-10"]
    function defaultReport(mode) {
        const m = String(mode || "").toUpperCase()
        if (["FT8", "FT4", "FT2", "JT65", "JT9", "JT4", "Q65", "MSK144", "FST4", "FST4W", "JS8", "WSPR"].indexOf(m) >= 0)
            return "-10"
        if (["SSB", "USB", "LSB", "AM", "FM", "DIGITALVOICE", "C4FM", "DSTAR", "DMR"].indexOf(m) >= 0)
            return "59"
        return "599"
    }
    function applyDefaultReports() {
        const want = root.defaultReport(modeBox.editText || modeBox.currentText)
        if (root.defaultReports.indexOf(sentField.text.trim()) >= 0)
            sentField.text = want
        if (root.defaultReports.indexOf(rcvdField.text.trim()) >= 0)
            rcvdField.text = want
    }

    function resetTime() {
        const now = decolog.utcNow()
        dateField.text = decolog.showDate(now.date)
        timeField.text = now.time
    }
    Connections { target: modeBox.contentItem; function onTextEdited() { root.beginManualEntry(false) } }
    Connections { target: propModeBox.contentItem; function onTextEdited() { root.beginManualEntry(false) } }

    function clearForm() {
        root.manualEntryStarted = false
        root.forcedDxcc = ({}); root.forcedDxccCall = ""; root.appliedZoneSuggestion = ({}); forcedCqZone.text = ""; forcedItuZone.text = ""
        root.clusterDigitalMode = ""; root.clusterDigitalDial = 0
        callField.text = ""
        nameField.text = ""
        qthField.text = ""
        gridField.text = ""
        iotaField.text = ""
        stateField.text = ""
        txPwrField.text = root.defaultTxPower()
        commentField.text = ""
        propModeBox.currentIndex = 0
        satNameField.text = ""
        satModeField.text = ""
        srxField.text = ""
        rttyExchangeField.text = ""
        rttyTxBox.currentIndex = 0
        sentField.text = root.defaultReport(modeBox.editText || modeBox.currentText)
        rcvdField.text = root.defaultReport(modeBox.editText || modeBox.currentText)
        root.clearCustomFields()
        root.customFields = JSON.parse(JSON.stringify(root.liveCustomFields))
        formError.text = ""
        resetTime()
        callField.forceActiveFocus()
    }

    // Segnala al cluster la stazione del modulo: nominativo, frequenza in kHz, modo e rapporto.
    function spotCurrent() {
        const mhz = Number(freqField.text.replace(",", "."))
        const rcvd = rcvdField.text.trim()
        // Un rapporto con il segno (-10) e' in dB; 599 e' un RST.
        const report = /^[-+]\d+$/.test(rcvd) ? rcvd + " dB" : rcvd
        spotDialog.openFor(callField.text.trim(), mhz > 0 ? (mhz * 1000).toFixed(1) : "",
                           (modeBox.editText || modeBox.currentText) + (report ? " " + report : ""))
    }
    SpotDialog { id: spotDialog }
    NewQsoFieldsDialog {
        id: fieldsDialog
        queueVisible: queueSettings.shown
        onQueueVisibilitySaved: function(shown) {
            queueSettings.shown = shown
            // Settings property writes can be deferred past an immediate export.
            queueSettings.setValue("shown", shown)
        }
        transientParent: root.Window.window
    }
    function probeQueueTransferVisibility(shown) { fieldsDialog.queueVisibilitySaved(shown) }

    function submitOnEnter(event) {
        if (decolog.enterToLogQso && !event.isAutoRepeat && (event.modifiers & ~Qt.KeypadModifier) === 0)
            root.submit()
    }

    function submit() {
        if (root.customRefreshPending) return
        const error = decolog.logManualQso({
            call: callField.text, date: dateField.text, time: timeField.text,
            freq: freqField.text, band: bandBox.currentIndex > 0 ? bandBox.currentText : "",
            mode: modeBox.editText, rst_sent: sentField.text, rst_rcvd: rcvdField.text,
            gridsquare: gridField.text, name: nameField.text, qth: qthField.text, comment: commentField.text,
            iota: root.fieldVisible("IOTA") ? iotaField.text : "",
            state: stateField.text, tx_pwr: txPwrField.text,
            country: root.forcedDxcc.name || "", dxcc: root.forcedDxcc.dxcc || "", cont: root.forcedDxcc.continent || "",
            force_dxcc: !!root.forcedDxcc.name, cqz: root.forcedDxcc.name ? forcedCqZone.text : "", ituz: root.forcedDxcc.name ? forcedItuZone.text : "",
            prop_mode: propModeBox.editText, sat_name: satNameField.text, sat_mode: satModeField.text,
            srx: String(decolog.activation.state.contestId || "").toUpperCase() === "CQ-WW-RTTY" && decolog.activation.state.active ? "" : srxField.text, rtty_received_exchange: rttyExchangeField.text,
            rtty_transmitter: rttyTxBox.currentIndex === 1 ? "0" : rttyTxBox.currentIndex === 2 ? "1" : "",
            custom_fields: root.customAdifValues(), custom_definitions_snapshot: root.customFields, experimental_serial: useExperimentalSerial.checked,
            experimental_serial_grant: root.experimentalSelection
        })
        formError.text = error
        if (error.length === 0) {
            useExperimentalSerial.checked = false
            clearForm()
        }
    }

    // Used only by the isolated, explicitly enabled 20k-log UI probe.
    function probeManualSubmit() {
        callField.text = "K1MANUAL"
        dateField.text = decolog.showDate("20000102")
        timeField.text = "12:00:00"
        freqField.text = "14.074"
        modeBox.editText = "FT8"
        submit()
        return formError.text
    }
    function probeRttyContestEntry(assigned, exportPath) {
        callField.text="K1RRT"; freqField.text="14.080"; modeBox.editText="RTTY"
        const shown=rttyExchangeField.visible && rttyTxBox.visible
        rttyExchangeField.text="05 MA"; rttyTxBox.currentIndex=assigned === false ? 0 : 2; submit()
        console.warn("PROBE rtty entry visible=" + shown + " error=" + formError.text)
        if (exportPath) {
            const result=decolog.activation.exportCabrillo("file://" + exportPath, {callsign:"9H1SR", location:"DX", rttySentExchange:"15 DX", categoryOperator:"MULTI-OP", categoryTransmitter:"TWO", automaticScore:true})
            console.warn("PROBE rtty end-to-end exported=" + (result.length === 0) + " error=" + result)
        }
    }
    function probeWpxTransmitter(assigned, exportPath) {
        callField.text="K1WPX"; freqField.text="14.025"; modeBox.editText="CW"; srxField.text="123"
        const shown=rttyTxBox.visible, other=rttyExchangeField.visible
        rttyTxBox.currentIndex=assigned ? 2 : 0; submit()
        console.warn("PROBE wpx entry transmitter=" + shown + " location=" + other + " error=" + formError.text)
        if (exportPath) {
            const result=decolog.activation.exportCabrillo("file://" + exportPath, {callsign:"9H1SR", operators:"9H1SR", categoryOperator:"MULTI-OP", categoryTransmitter:"TWO", automaticScore:true})
            console.warn("PROBE wpx end-to-end exported=" + (result.length === 0) + " error=" + result)
        }
    }

    function probeExperimentalSerialSubmit() {
        callField.text = "K1PROBE"
        dateField.text = decolog.showDate("20260101")
        timeField.text = "12:00:00"
        freqField.text = "14.070"
        modeBox.editText = "CW"
        const shown = root.experimentalGrant.serial || 0
        const available = useExperimentalSerial.visible
        useExperimentalSerial.checked = true
        submit()
        return { shown: shown, available: available, checkedAfter: useExperimentalSerial.checked, error: formError.text }
    }
    function probeBandGrantLabel() {
        useExperimentalSerial.checked=true
        const result={visible:useExperimentalSerial.visible,text:useExperimentalSerial.text,selectedBand:root.experimentalSelection.band || ""}
        useExperimentalSerial.checked=false
        return result
    }

    Component.onCompleted: {
        root.customFields=JSON.parse(JSON.stringify(root.liveCustomFields))
        resetTime()
        txPwrField.text = root.defaultTxPower()
    }

    Shortcut {
        sequence: "Alt+W"
        enabled: root.visible
        autoRepeat: false
        onActivated: root.clearForm()
    }

    // Uno spot scelto nel cluster: il DX finisce qui, pronto da registrare.
    // Il nominativo si sostituisce sempre — cliccare uno spot vuol dire "adesso
    // lavoro questo" — ma quello che l'operatore ha scritto di suo (nome, QTH,
    // rapporti, commento) non si tocca: lo aggiorna semmai il callbook, e solo
    // dove e' vuoto.
    Connections {
        target: decolog
        function onQsoPrepared(fields) {
            if (!fields || !fields.call)
                return
            if ((fields.mhz > 0 || fields.mode) && (decolog.rig.connected || decolog.clientConnected))
                root.lastQsy = Date.now()
            if (callField.text.trim().toUpperCase() !== String(fields.call).toUpperCase()) {
                root.clearForm()
                root.manualEntryStarted = true
                callField.text = fields.call
            }
            const spotMode=String(fields.mode || "").toUpperCase()
            root.clusterDigitalMode = ["FT8", "FT4", "FT2"].indexOf(spotMode) >= 0 && Number(fields.dialMhz) > 0 ? spotMode : ""
            root.clusterDigitalDial = root.clusterDigitalMode ? Number(fields.dialMhz) : 0
            if (fields.mhz > 0)
                freqField.text = Number(fields.mhz).toFixed(6)
            if (fields.mode) {
                const i = modeBox.find(fields.mode)
                if (i >= 0) modeBox.currentIndex = i
                else modeBox.editText = fields.mode
            }
            if (fields.grid && gridField.text.length === 0)
                gridField.text = fields.grid
        }
    }

    // Come nella scheda completa: il callbook riempie solo i campi vuoti.
    Connections {
        target: decolog
        function onLookupChanged() {
            const cb = decolog.callInfo.callbook
            if (!decolog.callbookAutofill || !cb || callField.text.trim().toUpperCase() !== decolog.callInfo.call)
                return
            if (nameField.text.length === 0) nameField.text = cb.name
            if (qthField.text.length === 0) qthField.text = cb.qth
            if (gridField.text.length === 0) gridField.text = cb.grid
            if (stateField.text.length === 0 && cb.state) stateField.text = cb.state
        }
    }

    // Finestra autonoma, così la notifica può raggiungere anche altri monitor.
    Window {
        id: incomingWindow
        width: 340
        height: incomingCard.implicitHeight + 12
        flags: Qt.Tool | Qt.FramelessWindowHint | Qt.WindowDoesNotAcceptFocus | Qt.WindowStaysOnTopHint
        transientParent: root.Window.window
        color: "transparent"
        visible: root.balloonIncoming !== null
        function restorePosition() {
            const main = root.Window.window
            const fallbackX = main ? Math.round(main.x + (main.width - width) / 2) : 0
            const fallbackY = main ? Math.round(main.y + (main.height - height) / 2) : 0
            const pos = decolog.visibleNotificationPosition(incomingPosition.hasScreenPosition ? incomingPosition.screenX : fallbackX,
                incomingPosition.hasScreenPosition ? incomingPosition.screenY : fallbackY, width, height, fallbackX, fallbackY)
            x = pos.x; y = pos.y
        }
        onVisibleChanged: if (visible) restorePosition()
    Rectangle {
        id: incomingCard
        objectName: "incomingBalloon"
        width: incomingWindow.width
        height: implicitHeight
        implicitHeight: incomingColumn.implicitHeight + 16
        radius: 12
        readonly property color tone: !root.balloonIncoming ? Theme.accentColor
                                     : root.balloonIncoming.status === "logged" ? Theme.accentColor
                                     : root.balloonIncoming.status === "duplicate" ? Theme.warningColor : Theme.errorColor
        readonly property color balloonBackground: Theme.panelColor
        color: Qt.rgba(balloonBackground.r, balloonBackground.g, balloonBackground.b, 0.88)
        border.width: 1
        border.color: tone

        // La piccola punta distingue la notifica da una scheda del pannello.
        Canvas {
            id: balloonTail
            width: 22; height: 12
            anchors.top: parent.bottom
            anchors.right: parent.right
            anchors.rightMargin: 24
            onPaint: {
                const ctx = getContext("2d")
                ctx.reset()
                ctx.beginPath()
                ctx.moveTo(0, 0)
                ctx.lineTo(12, 10)
                ctx.lineTo(20, 0)
                ctx.closePath()
                ctx.fillStyle = incomingCard.color
                ctx.fill()
                ctx.beginPath()
                ctx.moveTo(0, 0)
                ctx.lineTo(12, 10)
                ctx.lineTo(20, 0)
                ctx.strokeStyle = incomingCard.tone
                ctx.lineWidth = 1
                ctx.stroke()
            }
            Connections { target: incomingCard; function onToneChanged() { balloonTail.requestPaint() } }
        }

        ColumnLayout {
            id: incomingColumn
            anchors.fill: parent
            anchors.margins: 8
            anchors.leftMargin: 10
            spacing: 4
            RowLayout {
                spacing: 8
                Led { color: incomingCard.tone; glow: true }
                Text {
                    text: root.balloonIncoming ? qsTr("INCOMING · %1").arg(root.balloonIncoming.message) : ""
                    color: incomingCard.tone
                    font.family: Theme.monoFamily
                    font.pixelSize: 11
                    font.bold: true
                }
            }
            Text {
                text: root.balloonIncoming ? root.balloonIncoming.call + "  <font color=\"" + Theme.textSecondary + "\" size=\"2\">"
                                  + root.balloonIncoming.grid + "</font>" : ""
                textFormat: Text.StyledText
                color: Theme.textPrimary
                font.family: Theme.monoFamily
                font.pixelSize: 16
                font.bold: true
            }
            QslServiceHints {
                objectName: "incomingServiceHints"
                eqslDirectory: decolog
                callsign: root.balloonIncoming ? root.balloonIncoming.call : ""
                info: decolog.callInfo || ({})
                cluster: decolog.cluster
                qrzState: decolog.qrzProfileState || ""
                qrzCall: decolog.qrzProfileCall || ""
                hamqthState: decolog.hamqthProfileState || ""
                hamqthCall: decolog.hamqthProfileCall || ""
            }
            Text {
                Layout.fillWidth: true
                elide: Text.ElideRight
                text: {
                    if (!root.balloonIncoming)
                        return ""
                    const state = root.balloonIncoming.status === "logged" ? qsTr("saved ✓")
                                : root.balloonIncoming.status === "duplicate" ? qsTr("duplicate") : qsTr("not saved")
                    return [root.balloonIncoming.freq, root.balloonIncoming.mode].filter(s => s).join(" ")
                           + " · " + root.balloonIncoming.rstSent + " / " + root.balloonIncoming.rstRcvd
                           + " · " + root.balloonIncoming.time + "Z · " + state
                }
                color: Theme.textSecondary
                font.family: Theme.monoFamily
                font.pixelSize: 11
            }
        }
        MouseArea {
            anchors.fill: parent
            cursorShape: Qt.OpenHandCursor
            property point pressGlobal
            property point originalPosition
            property bool moved: false
            onPressed: function(mouse) {
                pressGlobal = mapToGlobal(mouse.x, mouse.y)
                originalPosition = Qt.point(incomingWindow.x, incomingWindow.y)
                moved = false
            }
            onPositionChanged: function(mouse) {
                if (!pressed) return
                const point = mapToGlobal(mouse.x, mouse.y)
                const dx = point.x - pressGlobal.x
                const dy = point.y - pressGlobal.y
                if (Math.abs(dx) + Math.abs(dy) < 5 && !moved) return
                moved = true
                incomingWindow.x = originalPosition.x + dx
                incomingWindow.y = originalPosition.y + dy
                incomingPosition.screenX = incomingWindow.x
                incomingPosition.screenY = incomingWindow.y
                incomingPosition.hasScreenPosition = true
            }
            onReleased: if (moved) {
                root.persistIncomingPosition()
            }
            onClicked: if (!moved && root.balloonIncoming) decolog.lookupCall = root.balloonIncoming.call
        }
    }
    }


    ScrollView {
        anchors.fill: parent
        contentWidth: availableWidth
        clip: true
        ScrollBar.vertical: PanelScrollBar {}

        ColumnLayout {
            width: parent.width
            spacing: 0

            ColumnLayout {
                Layout.fillWidth: true
                Layout.margins: 10
                spacing: 8
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    LabeledField {
                        Layout.preferredWidth: 1
                        Layout.horizontalStretchFactor: 6
                        Layout.fillWidth: true
                        label: qsTr("Callsign")
                        EntryTextField {
                            id: callField
                            objectName: "manualCallsignField"
                            Layout.fillWidth: true
                            fieldHeight: 36
                            uppercase: true
                            font.pixelSize: 18
                            font.bold: true
                            font.letterSpacing: 1
                            onTextChanged: {
                                if (root.forcedDxccCall.length && text.trim().toUpperCase() !== root.forcedDxccCall) {
                                    root.forcedDxcc = ({}); root.forcedDxccCall = ""
                                    root.appliedZoneSuggestion = ({})
                                    forcedCqZone.text = ""; forcedItuZone.text = ""
                                }
                                decolog.lookupCall = text
                            }
                            Keys.onReturnPressed: (event) => root.submitOnEnter(event)
                            Keys.onEnterPressed: (event) => root.submitOnEnter(event)
                        }
                    }
                }
                QslServiceHints {
                    objectName: "manualServiceHints"
                    eqslDirectory: decolog
                    callsign: callField.text
                    info: decolog.callInfo || ({})
                    cluster: decolog.cluster
                    qrzState: decolog.qrzProfileState || ""
                    qrzCall: decolog.qrzProfileCall || ""
                    hamqthState: decolog.hamqthProfileState || ""
                    hamqthCall: decolog.hamqthProfileCall || ""
                }
                RowLayout {
                    Layout.fillWidth: true
                    GlassButton { objectName: "manualForceDxcc"; text: qsTr("Force DXCC…"); enabled: callField.text.trim().length > 0; onClicked: dxccPicker.openPicker() }
                    Text { Layout.fillWidth: true; elide: Text.ElideRight; color: Theme.textSecondary
                        text: root.forcedDxcc.name ? qsTr("Selected: %1 (%2)").arg(root.forcedDxcc.name).arg(root.forcedDxcc.dxcc) : "" }
                }
                RowLayout {
                    Layout.fillWidth: true; visible: !!root.forcedDxcc.name; spacing: 8
                    LabeledField { Layout.fillWidth: true; label: qsTr("CQ zone (verify)")
                        EntryTextField { id: forcedCqZone; objectName: "forcedCqZone"; Layout.fillWidth: true; placeholderText: "1–40"; inputMethodHints: Qt.ImhDigitsOnly } }
                    LabeledField { Layout.fillWidth: true; label: qsTr("ITU zone (verify)")
                        EntryTextField { id: forcedItuZone; objectName: "forcedItuZone"; Layout.fillWidth: true; placeholderText: "1–90"; inputMethodHints: Qt.ImhDigitsOnly } }
                }
                RowLayout {
                    objectName: "localQueueEntry"
                    Layout.fillWidth: true; spacing: 6; visible: queueSettings.shown
                    EntryTextField { id: queueInput; trackManualEntry: false; Layout.fillWidth: true; uppercase: true; placeholderText: qsTr("Call for local queue (not saved)")
                        onAccepted: { queueError.text=decolog.net.queueCall(text); if (!queueError.text) text="" } }
                    GlassButton { text: qsTr("Queue"); enabled: queueInput.text.trim().length>0
                        onClicked: { queueError.text=decolog.net.queueCall(queueInput.text); if (!queueError.text) queueInput.text="" } }
                }
                RowLayout {
                    Layout.fillWidth: true; spacing: 6
                    visible: queueSettings.shown && decolog.net.queuedCalls.length>0
                    StyledComboBox { id: queueChoice; Layout.fillWidth: true; model: decolog.net.queuedCalls }
                    GlassButton { text: qsTr("Remove"); enabled: queueChoice.currentIndex>=0; onClicked: decolog.net.removeQueuedCall(queueChoice.currentIndex) }
                }
                RowLayout {
                    Layout.fillWidth: true; spacing: 6
                    visible: queueSettings.shown && decolog.net.queuedCalls.length>0
                    GlassButton { text: "↑"; Accessible.name: qsTr("Move queued call up"); enabled: queueChoice.currentIndex>0
                        onClicked: { const i=queueChoice.currentIndex; if (decolog.net.moveQueuedCall(i,-1)) queueChoice.currentIndex=i-1 } }
                    GlassButton { text: "↓"; Accessible.name: qsTr("Move queued call down"); enabled: queueChoice.currentIndex>=0 && queueChoice.currentIndex<decolog.net.queuedCalls.length-1
                        onClicked: { const i=queueChoice.currentIndex; if (decolog.net.moveQueuedCall(i,1)) queueChoice.currentIndex=i+1 } }
                    Item { Layout.fillWidth: true }
                    GlassButton { text: qsTr("Load next"); onClicked: root.loadNextQueuedCall() }
                }
                Text { id: queueError; Layout.fillWidth: true; visible: queueSettings.shown && text.length>0; color: Theme.warningColor; wrapMode: Text.WordWrap; font.pixelSize: 11 }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    LabeledField {
                        Layout.preferredWidth: 1
                        Layout.horizontalStretchFactor: 3
                        Layout.fillWidth: true
                        label: qsTr("Date UTC")
                        EntryTextField {
                            id: dateField
                            objectName: "compactManualDateUtc"
                            dateOrTime: true
                            Layout.fillWidth: true
                            placeholderText: decolog.dateHint
                            invalid: text.length > 0 && decolog.readDate(text).length === 0
                            onEditingFinished: {
                                const iso = decolog.readDate(text)
                                if (iso.length > 0)
                                    text = decolog.showDate(iso)
                            }
                        }
                    }
                    LabeledField {
                        Layout.preferredWidth: 1
                        Layout.horizontalStretchFactor: 3
                        Layout.fillWidth: true
                        label: qsTr("Time on")
                        EntryTextField {
                            id: timeField
                            objectName: "compactManualTimeUtc"
                            dateOrTime: true
                            Layout.fillWidth: true
                            rightPadding: nowButton.width + 10
                            Text {
                                id: nowButton
                                anchors.right: parent.right
                                anchors.rightMargin: 8
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("NOW")
                                color: Theme.secondaryColor
                                font.family: Theme.monoFamily
                                font.pixelSize: 10
                                font.bold: true
                                MouseArea {
                                    anchors.fill: parent
                                    anchors.margins: -4
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: { root.resetTime(); root.manualEntryStarted = true }
                                }
                            }
                        }
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    LabeledField {
                        Layout.preferredWidth: 1
                        Layout.horizontalStretchFactor: 2
                        Layout.fillWidth: true
                        label: qsTr("Band")
                        StyledComboBox {
                            id: bandBox
                            Layout.fillWidth: true
                            model: ["—"].concat(decolog.bands)
                            onActivated: { root.clusterDigitalMode=""; root.qsyTo(currentText, modeBox.editText, true) }
                        }
                    }
                    LabeledField {
                        Layout.preferredWidth: 1
                        Layout.horizontalStretchFactor: 2
                        Layout.fillWidth: true
                        label: qsTr("Mode")
                        StyledComboBox {
                            id: modeBox
                            objectName: "newQsoMode"
                            onEditTextChanged: root.applyDefaultReports()
                            Layout.fillWidth: true
                            editable: true
                            model: ["SSB", "CW", "FM", "AM", "RTTY", "JTTY", "FT8", "FT4", "FT2", "PSK31"]
                            onActivated: { root.clusterDigitalMode=""; root.qsyTo(bandBox.currentText, currentText, false) }
                        }
                    }
                    LabeledField {
                        Layout.preferredWidth: 1
                        Layout.horizontalStretchFactor: 2
                        Layout.fillWidth: true
                        label: qsTr("Freq")
                        EntryTextField {
                            id: freqField
                            objectName: "newQsoFrequency"
                            Layout.fillWidth: true
                            text: decolog.shownFrequency
                            onTextEdited: { root.beginManualEntry(false); root.clusterDigitalMode = "" }
                            onTextChanged: {
                                const i = bandBox.find(decolog.bandForFrequency(text))
                                if (i >= 0) bandBox.currentIndex = i
                            }
                        }
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    LabeledField {
                        Layout.preferredWidth: 1
                        Layout.horizontalStretchFactor: 2
                        Layout.fillWidth: true
                        label: qsTr("RST S")
                        EntryTextField { id: sentField; Layout.fillWidth: true; text: root.defaultReport(modeBox.currentText) }
                    }
                    LabeledField {
                        Layout.preferredWidth: 1
                        Layout.horizontalStretchFactor: 2
                        Layout.fillWidth: true
                        label: qsTr("RST R")
                        EntryTextField { id: rcvdField; Layout.fillWidth: true; text: root.defaultReport(modeBox.currentText) }
                    }
                    LabeledField {
                        Layout.preferredWidth: 1
                        Layout.horizontalStretchFactor: 2
                        Layout.fillWidth: true
                        visible: root.fieldVisible("GRIDSQUARE")
                        label: qsTr("Grid")
                        EntryTextField { id: gridField; Layout.fillWidth: true; uppercase: true }
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    visible: root.fieldVisible("NAME") || root.fieldVisible("QTH")
                             || root.fieldVisible("STATE") || root.fieldVisible("TX_PWR") || !!root.forcedDxcc.name
                    spacing: 8
                    LabeledField {
                        Layout.preferredWidth: 1
                        Layout.horizontalStretchFactor: 3
                        Layout.fillWidth: true
                        visible: root.fieldVisible("NAME")
                        label: qsTr("Name")
                        EntryTextField { id: nameField; objectName: "compactManualName"; Layout.fillWidth: true; mono: false }
                    }
                    LabeledField {
                        Layout.preferredWidth: 1
                        Layout.horizontalStretchFactor: 3
                        Layout.fillWidth: true
                        visible: root.fieldVisible("QTH")
                        label: qsTr("QTH")
                        EntryTextField { id: qthField; Layout.fillWidth: true; mono: false }
                    }
                    LabeledField {
                        Layout.preferredWidth: 1
                        Layout.horizontalStretchFactor: 2
                        Layout.fillWidth: true
                        visible: root.fieldVisible("STATE") || !!root.forcedDxcc.name
                        label: qsTr("State")
                        EntryTextField { id: stateField; objectName: "compactManualState"; Layout.fillWidth: true; uppercase: true; placeholderText: "—" }
                    }
                    LabeledField {
                        Layout.preferredWidth: 1
                        Layout.horizontalStretchFactor: 2
                        Layout.fillWidth: true
                        visible: root.fieldVisible("TX_PWR")
                        label: qsTr("TX pwr W")
                        EntryTextField { id: txPwrField; Layout.fillWidth: true }
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    visible: root.fieldVisible("PROP_MODE") || root.fieldVisible("SAT_NAME")
                             || root.fieldVisible("SAT_MODE")
                    spacing: 8
                    LabeledField {
                        Layout.preferredWidth: 1
                        Layout.horizontalStretchFactor: 2
                        Layout.fillWidth: true
                        visible: root.fieldVisible("PROP_MODE")
                        label: qsTr("Prop")
                        StyledComboBox {
                            id: propModeBox
                            Layout.fillWidth: true
                            editable: true
                            model: ["", "SAT", "AUR", "AUE", "BS", "ECH", "EME", "ES", "F2", "FAI", "GWAVE", "ION", "IRL", "MS", "RPT", "RS", "TEP", "TR"]
                        }
                    }
                    LabeledField {
                        Layout.preferredWidth: 1
                        Layout.horizontalStretchFactor: 2
                        Layout.fillWidth: true
                        visible: root.fieldVisible("SAT_NAME")
                        label: qsTr("Sat")
                        EntryTextField { id: satNameField; Layout.fillWidth: true; uppercase: true; placeholderText: "—" }
                    }
                    LabeledField {
                        Layout.preferredWidth: 1
                        Layout.horizontalStretchFactor: 2
                        Layout.fillWidth: true
                        visible: root.fieldVisible("SAT_MODE")
                        label: qsTr("Sat mode")
                        EntryTextField { id: satModeField; Layout.fillWidth: true; uppercase: true; placeholderText: "—" }
                    }
                }
                Text {
                    id: sharedSerialWarning
                    Layout.fillWidth: true
                    visible: decolog.activation.state.serialEnabled === true && decolog.activation.state.sharedSerial === true
                    text: qsTr("Shared serial is assigned on save. Without a received grant, a local number may be used and may duplicate another station's number. Check the saved QSO before transmitting.")
                    color: Theme.warningColor
                    wrapMode: Text.WordWrap
                    font.pixelSize: 11
                }
                CheckBox {
                    id: useExperimentalSerial
                    objectName: "useExperimentalSerial"
                    Layout.fillWidth: true
                    visible: decolog.activation.state.serialEnabled === true && !!decolog.net && (decolog.net.durableSerialStatus || "").length > 0
                    property var shownGrant: checked ? root.experimentalSelection : root.experimentalGrant
                    onCheckedChanged: root.experimentalSelection = checked ? Object.assign({}, root.experimentalGrant) : ({})
                    text: shownGrant.serial
                          ? (shownGrant.bandEvent ? qsTr("Use experimental serial %1 · band %2 · event %3 · authority %4").arg(shownGrant.serial).arg(shownGrant.band).arg(shownGrant.bandEvent).arg(shownGrant.authority) : qsTr("Use experimental serial %1 (scope %2, authority %3) for this QSO").arg(shownGrant.serial).arg(shownGrant.scope).arg(shownGrant.authority))
                          : qsTr("Use experimental serial: no grant available")
                    contentItem: Text { text: useExperimentalSerial.text; color: Theme.warningColor; wrapMode: Text.WordWrap; leftPadding: useExperimentalSerial.indicator.width + 6 }
                }
                Text {
                    Layout.fillWidth: true; visible: useExperimentalSerial.visible && useExperimentalSerial.checked
                    text: qsTr("UDP IDs are unauthenticated; multiple authorities can issue the same number. Verify before transmitting.")
                    color: Theme.warningColor; wrapMode: Text.WordWrap; font.pixelSize: 11
                }
                RowLayout {
                    Layout.fillWidth: true
                    visible: decolog.activation.state.serialEnabled === true || root.fieldVisible("COMMENT")
                    spacing: 8
                    LabeledField {
                        // Durante un contest il numero che arriva e' il campo piu'
                        // battuto: sta prima del commento.
                        visible: decolog.activation.state.serialEnabled === true && String(decolog.activation.state.contestId || "").toUpperCase() !== "CQ-WW-RTTY"
                        label: qsTr("Nr rcvd")
                        EntryTextField {
                            id: srxField
                            Layout.preferredWidth: 70
                            validator: IntValidator { bottom: 0; top: 99999 }
                            Keys.onReturnPressed: (event) => root.submitOnEnter(event)
                            Keys.onEnterPressed: (event) => root.submitOnEnter(event)
                        }
                    }
                    LabeledField {
                        visible: decolog.activation.state.serialEnabled === true
                        label: qsTr("Nr sent")
                        EntryTextField {
                            Layout.preferredWidth: 70
                            readOnly: true
                            text: useExperimentalSerial.checked ? (root.experimentalSelection.serial || qsTr("Unavailable"))
                                  : decolog.activation.state.sharedSerial ? qsTr("On save") : decolog.activation.nextSerial
                        }
                    }
                    LabeledField {
                        Layout.preferredWidth: 1
                        Layout.horizontalStretchFactor: 6
                        Layout.fillWidth: true
                        visible: root.fieldVisible("COMMENT")
                        label: qsTr("Comment")
                        EntryTextField {
                            id: commentField
                            Layout.fillWidth: true
                            mono: false
                            Keys.onReturnPressed: (event) => root.submitOnEnter(event)
                            Keys.onEnterPressed: (event) => root.submitOnEnter(event)
                        }
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    visible: !!decolog.activation.state.active && ["CQ-WW-RTTY", "CQ-WPX-CW", "CQ-WPX-SSB", "CQ-WPX-RTTY"].includes(String(decolog.activation.state.contestId || "").toUpperCase())
                    LabeledField {
                        label: qsTr("Received zone and location")
                        visible: String(decolog.activation.state.contestId || "").toUpperCase() === "CQ-WW-RTTY"
                        Layout.fillWidth: true
                        EntryTextField { id: rttyExchangeField; objectName: "rttyReceivedExchange"; Layout.fillWidth: true; placeholderText: "05 MA"; Keys.onReturnPressed: (event) => root.submitOnEnter(event) }
                    }
                    LabeledField {
                        label: qsTr("Contest transmitter")
                        StyledComboBox { id: rttyTxBox; objectName: "rttyEntryTransmitter"; Layout.preferredWidth: 140; model: [qsTr("Not assigned"), "0", "1"] }
                    }
                }
                GridLayout {
                    Layout.fillWidth: true
                    visible: root.fieldVisible("IOTA") || root.customFields.length > 0
                    columns: root.width >= 520 ? 2 : 1
                    columnSpacing: 8
                    rowSpacing: 8

                    LabeledField {
                        Layout.fillWidth: true
                        visible: root.fieldVisible("IOTA")
                        label: "IOTA"
                        EntryTextField {
                            id: iotaField
                            objectName: "newQsoIota"
                            Layout.fillWidth: true
                            uppercase: true
                            placeholderText: "SA-056"
                            Accessible.name: "IOTA"
                            Keys.onReturnPressed: (event) => root.submitOnEnter(event)
                            Keys.onEnterPressed: (event) => root.submitOnEnter(event)
                        }
                    }
                    Repeater {
                        id: customFieldRepeater
                        model: root.customFields
                        delegate: LabeledField {
                            required property var modelData
                            property string adifName: String(modelData.name)
                            property alias fieldValue: customInput.text
                            Layout.fillWidth: true
                            label: String(modelData.label || modelData.name) + (modelData.unit ? " (" + modelData.unit + ")" : "")
                                   + (modelData.requiredIf ? " · " + qsTr("required if %1 = %2").arg(modelData.requiredIf.field).arg(modelData.requiredIf.equals) : "")
                                   + (modelData.formula ? " · " + qsTr("calculated: %1").arg(modelData.formula) : "")
                            EntryTextField {
                                id: customInput
                                objectName: "customValue_" + String(modelData.name)
                                Layout.fillWidth: true
                                readOnly:!!modelData.formula
                                placeholderText: modelData.formula ? qsTr("Calculated when logging") : modelData.type === "date" ? qsTr("YYYY-MM-DD") : modelData.type === "boolean" ? qsTr("Y or N") : modelData.type === "list" ? (modelData.choices || []).join(" / ") : ""
                                Accessible.name: qsTr("%1 (%2) value").arg(String(modelData.label || modelData.name)).arg(String(modelData.name))
                            }
                        }
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    visible: root.customDefinitionsChanged
                    Text { Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.warningColor
                        text: qsTr("Custom field settings changed. Refresh the fields and review their values before saving.") }
                    GlassButton { text: qsTr("Refresh fields"); enabled: !root.customRefreshPending; onClicked: root.refreshCustomDefinitions() }
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    Text {
                        Layout.preferredWidth: 1
                        id: formError
                        Layout.horizontalStretchFactor: 6
                        Layout.fillWidth: true
                        visible: text.length > 0
                        color: Theme.errorColor
                        wrapMode: Text.Wrap
                        font.pixelSize: 11
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    RowLayout {
                        Layout.preferredWidth: 1
                        Layout.horizontalStretchFactor: 6
                        Layout.fillWidth: true
                        Layout.topMargin: 4
                        spacing: 8
                        GlassButton {
                            Layout.fillWidth: true
                            objectName: "manualLogButton"
                            text: "✎ " + qsTr("LOG QSO")
                            tone: Theme.accentColor
                            filled: true
                            buttonHeight: 34
                            fontPixelSize: 13
                            enabled: callField.text.length > 2
                            onClicked: root.submit()
                        }
                        GlassButton {
                            text: qsTr("SPOT")
                            tone: Theme.primaryColor
                            buttonHeight: 34
                            enabled: callField.text.length > 2
                            onClicked: root.spotCurrent()
                        }
                        GlassButton {
                            text: qsTr("CLEAR")
                            tone: Theme.warningColor
                            buttonHeight: 34
                            onClicked: root.clearForm()
                        }
                    }
                }
            }
        }
    }
}
