// DecoDXLog — la finestra principale (mockup 1a).
//
// La stessa grammatica di Decodium: barra superiore a blocchi, pannelli su
// SplitView ridimensionabili con le misure che restano da una sessione
// all'altra, barra di stato con le pillole dei servizi.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import QtCore
import Decodium.UI

RoundedWindow {
    id: window
    MessageDialog {
        id: missingDefaultLogDialog
        title: qsTr("Default log unavailable")
        text: qsTr("The default log could not be found: %1. A log at the original location was opened instead. Reconnect the drive or choose a log in the Log window.").arg(missingDefaultLog)
        buttons: MessageDialog.Ok
        onAccepted: logsDialog.openDialog()
    }
    function probeLocalFileUrl(path) { const p=String(path).replace(/\\/g,"/"); return "file://" + (p.startsWith("/") ? "" : "/") + encodeURI(p).replace(/#/g,"%23").replace(/\?/g,"%3F") }

    Timer {
        id: marathonAdifContextProbe
        interval: 4500
        repeat: false
        property string outputPath: ""
        property string profileId: ""
        onTriggered: awardsDialog.probeMarathonAdif(outputPath,profileId)
    }

    Timer {
        id: rigSplitProbeTimer
        interval: 100
        repeat: true
        onTriggered: {
            if (decolog.rig.connected && decolog.rig.split && decolog.rig.txFrequencyHz > 0) {
                stop()
                newQsoDialog.open()
                newQsoDialog.probeRigSplit()
            }
        }
    }
    Timer {
        id: trackerRigProbeTimer
        interval: 100
        repeat: true
        onTriggered: {
            if (decolog.rig.connected) {
                stop()
                const parts=startupShow.split(":")
                predictDialog.open()
                Qt.callLater(() => predictDialog.probeRigDraft(parts[1],parts[2],parts[3],parts[0] === "trackerrigsaveprobe"))
            }
        }
    }
    Timer {
        id: historicalRigProbeTimer
        interval: 100
        repeat: true
        onTriggered: {
            if (decolog.rig.connected && decolog.rig.split && decolog.rig.txFrequencyHz > 0) {
                stop()
                historicalQsoDialog.open()
                historicalQsoDialog.probeHistoricalEntry()
            }
        }
    }

    width: 1440
    height: 900
    // Su uno schermo piccolo la finestra non puo' chiedere piu' di quello che c'e':
    // la barra in alto va a capo, e il resto si stringe.
    minimumWidth: Math.min(1100, Screen.desktopAvailableWidth > 0 ? Screen.desktopAvailableWidth : 1100)
    minimumHeight: Math.min(640, Screen.desktopAvailableHeight || 640)
    visible: true
    title: "DecoDXLog " + decolog.version
           + (decolog.stationProfiles.activeProfile.stationCallsign
              ? " — " + decolog.stationProfiles.activeProfile.stationCallsign : "")
    // La cornice principale resta nelle mani del sistema operativo: su macOS
    // questo significa angoli e ombra nativi, senza alterare fullscreen,
    // spostamento o snapping su Windows e Linux.
    // The classic theme keeps the native macOS surface.  Liquid Glass opts
    // into the existing rounded/masked frame on every platform; Linux still
    // uses the compositor-independent opaque fallback in RoundedWindow.
    transparentFrame: Theme.isGlassTheme
    surfaceColor: Theme.bgDeep
    font.pixelSize: Theme.fontSize

    // La X della finestra principale chiude DecoDXLog per davvero. Senza questo,
    // con un pannello in finestra propria il programma restava in piedi: Qt
    // aspetta che si chiuda l'ultima finestra, e quella staccata era ancora li'.
    onClosing: {
        window.quitting = true
        window.persistDetachedWindowState()
        Qt.quit()
    }

    // Le impostazioni arrivate da un altro computer valgono subito: il tema si
    // ridipinge senza aspettare il riavvio.
    Connections {
        target: decolog.cloud
        function onSettingsApplied() { Theme.reload() }
    }

    // Se lo schermo dove stava non c'e' piu', si torna su questo.
    OnScreen { id: windowOnScreen; target: window }

    Settings {
        id: layout
        category: "layout"
        property alias windowWidth: window.width
        property alias windowHeight: window.height
        // Anche dove sta, non solo quanto e' grande: chi lavora con due monitor
        // mette DecoDXLog su quello di destra e vuole ritrovarlo li'. Le
        // finestre staccate la posizione se la ricordavano da sempre; questa,
        // che e' la principale, no — e si riapriva dove decideva Windows.
        property alias windowX: window.x
        property alias windowY: window.y
        property real leftWidth: 300
        property real rightWidth: 300
        property real bottomHeight: 280
        // Il cluster tiene un'altezza sua: chi guarda gli spot vuole la fascia
        // alta, chi guarda il registro la vuole bassa, e nessuno dei due deve
        // rifarla ogni volta che cambia scheda.
        property real clusterBottomHeight: 340
        property real mapWidth: 308
        // I pannelli chiusi e quelli in finestra propria, come liste di chiavi
        // separate da virgola. Restano da una sessione all'altra.
        property string hiddenPanels: "cw,bandmap,decodium,decfull,decsig,dxcalendar"
        property string detachedPanels: ""
        // Il Cluster fuori dal Contest vive sempre in una finestra propria.
        // Fa quindi parte dello stato dei pannelli esattamente come quelli
        // elencati in detachedPanels.
        property alias clusterWindowOpen: clusterWindow.active
        // La band map e' arrivata dopo: a chi aveva gia' la sua lavagna si
        // presenta chiusa, la apre da Pannelli quando vuole.
        property bool dxCalendarIntroduced: false
        property bool bandMapIntroduced: false
        // Lo stesso per il pannello Decodium (Full Spectrum e Signal RX).
        property bool decodiumIntroduced: false
        // E per le due finestre vere di Decodium (specchio).
        property bool decodiumWindowsIntroduced: false
        // La modalita' contest, e com'era la finestra principale prima di
        // entrarci: all'uscita si rimette tutto uguale.
        property bool contestModeOn: false
        property string preContestHidden: ""
        property string preContestDetached: ""
        property int preContestVisibility: 2
        // Disposizione bloccata: le maniglie non si tirano e i pannelli non si
        // spostano. Si mette e si toglie col tasto destro sulla testata di un
        // pannello qualsiasi.
        property bool layoutLocked: false
        property bool firstRunGuideSeen: false
        // Chi sta in quale casella: "casella=pannello", separati da virgola.
        // Vuoto vuol dire la disposizione di partenza.
        property string panelSlots: ""
    }

    function flushDashboardForTransfer() {
        // QtCore Settings may defer property writes until after this event
        // turn; write the current layout explicitly before exporting.
        for (const key of ["windowWidth", "windowHeight", "windowX", "windowY",
                           "leftWidth", "rightWidth", "bottomHeight", "clusterBottomHeight", "mapWidth",
                           "hiddenPanels", "detachedPanels", "clusterWindowOpen", "dxCalendarIntroduced",
                           "bandMapIntroduced", "decodiumIntroduced", "decodiumWindowsIntroduced",
                           "contestModeOn", "preContestHidden", "preContestDetached", "preContestVisibility",
                           "layoutLocked", "firstRunGuideSeen", "panelSlots"])
            layout.setValue(key, layout[key])
        layout.sync()
        mainBoard.flushSettingsForTransfer()
        contestLayout.flushSettingsForTransfer()
        window.persistDetachedWindowState()
        for (const loader of [statsWindow, cardsWindow, chatWindow, popWindow, contestWindow])
            if (loader.item && loader.item.persistTransferPlacement)
                loader.item.persistTransferPlacement()
    }

    readonly property real defaultLeftWidth: 300
    readonly property real defaultRightWidth: 300
    readonly property real defaultBottomHeight: 280
    readonly property real defaultClusterBottomHeight: 340
    readonly property real defaultMapWidth: 308

    // ── I pannelli: chi sono, dove stanno ───────────────────────────────────
    //
    // Ogni pannello ha una chiave. Con quella si sa come si chiama, da quale
    // file nasce quando lo si stacca, e se adesso e' agganciato, in finestra o
    // chiuso. Chiuso vuol dire chiuso davvero: lo spazio non resta vuoto.
    readonly property var panelKeys: ["newqso", "logbook", "callinfo", "cw", "rotor", "ft2", "tabs", "map", "bandmap", "decodium", "decfull", "decsig", "dxcalendar",
                                      "contest", "score", "rate", "cluster", "net", "dvk", "mults"]
    // Gli ultimi quattro vivono solo in finestra: nel contest ognuno se li
    // mette dove vuole, e nella disposizione agganciata non hanno un posto.
    readonly property var windowOnlyPanels: ["contest", "score", "rate", "cluster", "net", "dvk", "mults"]
    function isWindowOnly(key) { return window.windowOnlyPanels.indexOf(key) >= 0 }

    function panelTitle(key) {
        switch (key) {
        case "newqso":   return qsTr("New QSO")
        case "logbook":  return qsTr("Logbook")
        case "callinfo": return qsTr("Callsign card")
        case "cw":       return qsTr("CW")
        case "rotor":    return qsTr("Rotator")
        case "ft2":      return qsTr("FT2 Award")
        case "tabs":     return qsTr("Awards, statistics, QSL, activity")
        case "map":      return qsTr("Map")
        case "bandmap":  return qsTr("Band map")
        case "dxcalendar": return qsTr("DXpedition calendar")
        case "decodium": return qsTr("Decodium")
        case "decfull":  return qsTr("Full Spectrum (Decodium window)")
        case "decsig":   return qsTr("Signal RX (Decodium window)")
        case "net":      return qsTr("Station network")
        case "dvk":      return qsTr("Voice keyer")
        case "mults":    return qsTr("Multipliers")
        case "contest":  return qsTr("Contest entry")
        case "score":    return qsTr("Score and multipliers")
        case "rate":     return qsTr("How it is going")
        case "cluster":  return qsTr("DX Cluster")
        }
        return key
    }
    function panelSource(key) {
        switch (key) {
        case "newqso":   return "NewQsoPanel.qml"
        case "logbook":  return "LogbookPanel.qml"
        case "callinfo": return "CallInfoPanel.qml"
        case "cw":       return "CwPanel.qml"
        case "rotor":    return "RotorPanel.qml"
        case "ft2":      return "Ft2AwardPanel.qml"
        case "tabs":     return "BottomTabs.qml"
        case "map":      return "MapPanel.qml"
        case "bandmap":  return "BandMapPanel.qml"
        case "dxcalendar": return "DxCalendarPanel.qml"
        case "decodium": return "DecodiumPanel.qml"
        case "decfull":  return "DecodiumWindowPanel.qml"
        case "decsig":   return "DecodiumWindowPanel.qml"
        case "net":      return "ContestNetPanel.qml"
        case "dvk":      return "DvkPanel.qml"
        case "mults":    return "ContestMultipliersPanel.qml"
        case "contest":  return "ContestEntryPanel.qml"
        case "score":    return "ContestScorePanel.qml"
        case "rate":     return "ContestRatePanel.qml"
        case "cluster":  return "ClusterPanel.qml"
        }
        return ""
    }

    // ── La lavagna ──────────────────────────────────────────────────────────
    //
    // Fuori dalla gara la finestra e' una lavagna magnetica come quella della
    // gara (mainBoard): ogni pannello si sposta per la testata, si
    // ridimensiona dai bordi, si attacca ai bordi vicini, si stacca e si
    // chiude. Chi e' chiuso o staccato lo tengono hiddenPanels e
    // detachedPanels, come prima; posizioni e misure la lavagna.
    readonly property var boardKeys: ["newqso", "logbook", "callinfo", "cw", "rotor", "ft2", "tabs", "map", "bandmap", "decodium", "decfull", "decsig", "dxcalendar"]

    // Il pannello sulla lavagna, con la stessa faccia delle caselle di prima
    // (item, currentTab, setTab, showMenu…).
    function panelItem(key) { return mainBoard.panelFor(key) }
    readonly property int tabsTab: {
        const it = window.panelItem("tabs")
        return it ? it.currentTab : -1
    }

    function panelListOf(text) {
        const out = []
        const parts = String(text || "").split(",")
        for (let i = 0; i < parts.length; ++i) {
            const k = parts[i].trim()
            if (k.length > 0 && window.panelKeys.indexOf(k) >= 0 && out.indexOf(k) < 0)
                out.push(k)
        }
        return out
    }
    readonly property var hiddenPanels: window.panelListOf(layout.hiddenPanels)
    readonly property var detachedPanels: window.panelListOf(layout.detachedPanels)

    function isPanelHidden(key) { return window.hiddenPanels.indexOf(key) >= 0 }
    function isPanelDetached(key) { return window.detachedPanels.indexOf(key) >= 0 }
    function isPanelDocked(key) { return !window.isPanelHidden(key) && !window.isPanelDetached(key) }
    function panelShows(key) {
        return window.isPanelDocked(key)
    }
    function panelState(key) {
        if (key === "cluster")
            return clusterWindow.active ? qsTr("window") : qsTr("closed")
        // I pannelli senza una casella sulla lavagna normale (per ora il
        // Voice keyer) esistono soltanto nella loro finestra. Non devono
        // apparire come "docked" quando in realta' non sono aperti.
        if (!window.contestModeOn && window.isWindowOnly(key))
            return window.isPanelDetached(key) ? qsTr("window") : qsTr("closed")
        return window.isPanelHidden(key) ? qsTr("closed")
             : window.isPanelDetached(key) ? qsTr("window") : qsTr("docked")
    }

    // Queste quattro leggono sempre layout.hiddenPanels / layout.detachedPanels,
    // mai le liste calcolate qui sopra: una property che dipende da un'altra si
    // rifa' quando le pare, e due chiamate di fila — stacca questo, stacca
    // quello — leggevano ancora la lista di prima e si cancellavano a vicenda.
    // Il pannello staccato per primo spariva dall'elenco con la finestra
    // ancora aperta, e da li' venivano le finestre orfane.
    function showPanel(key) {
        if (key === "cluster") {
            window.openCluster(0)
            return
        }
        // Il Voice keyer non ha una casella nella lavagna dell'uso normale:
        // aprirlo da Pannelli crea quindi direttamente la sua finestra. In
        // Contest Mode resta invece parte della lavagna del contest.
        if (!window.contestModeOn && window.isWindowOnly(key)) {
            const detached = window.panelListOf(layout.detachedPanels)
            layout.hiddenPanels = window.panelListOf(layout.hiddenPanels)
                                        .filter(function (k) { return k !== key }).join(",")
            if (detached.indexOf(key) < 0)
                layout.detachedPanels = detached.concat([key]).join(",")
            else
                Qt.callLater(function () { window.raisePanel(key) })
            return
        }
        // Riaperto, sta davanti agli altri.
        if (window.boardKeys.indexOf(key) >= 0)
            mainBoard.raiseKey(key)
        layout.hiddenPanels = window.panelListOf(layout.hiddenPanels)
                                    .filter(function (k) { return k !== key }).join(",")
    }
    function closePanel(key) {
        if (window.panelStateTransition)
            return
        window.panelStateTransition = true
        // Chiuso e' chiuso: se era in finestra, la finestra sparisce.
        layout.detachedPanels = window.panelListOf(layout.detachedPanels)
                                      .filter(function (k) { return k !== key }).join(",")
        if (key === "rotor")
            rotorWindow.active = false
        if (key === "cluster")
            clusterWindow.active = false
        const hidden = window.panelListOf(layout.hiddenPanels)
        if (hidden.indexOf(key) < 0)
            layout.hiddenPanels = hidden.concat([key]).join(",")
        window.finishPanelStateTransition()
    }
    function detachPanel(key) {
        if (!window.contestModeOn && window.isWindowOnly(key)) {
            window.showPanel(key)
            return
        }
        if (window.panelStateTransition)
            return
        window.panelStateTransition = true
        window.showPanel(key)
        const detached = window.panelListOf(layout.detachedPanels)
        if (detached.indexOf(key) < 0)
            layout.detachedPanels = detached.concat([key]).join(",")
        if (key === "rotor")
            window.openRotor()
        window.finishPanelStateTransition()
    }
    function attachPanel(key) {
        if (!window.contestModeOn && window.isWindowOnly(key)) {
            window.closePanel(key)
            return
        }
        if (window.panelStateTransition)
            return
        window.panelStateTransition = true
        layout.detachedPanels = window.panelListOf(layout.detachedPanels)
                                      .filter(function (k) { return k !== key }).join(",")
        if (key === "rotor")
            rotorWindow.active = false
        window.showPanel(key)
        window.finishPanelStateTransition()
    }
    function togglePanel(key) {
        if (key === "cluster") {
            if (clusterWindow.active) window.closePanel(key)
            else window.showPanel(key)
            return
        }
        if (!window.contestModeOn && window.isWindowOnly(key)) {
            if (window.isPanelDetached(key)) window.closePanel(key)
            else window.showPanel(key)
            return
        }
        if (window.isPanelHidden(key)) window.showPanel(key)
        else window.closePanel(key)
    }
    function resetPanels() {
        if (window.panelStateTransition)
            return
        window.panelStateTransition = true
        layout.hiddenPanels = ""
        layout.detachedPanels = ""
        layout.layoutLocked = false
        mainBoard.resetLayout()
        window.syncDetachedWindows()
        window.finishPanelStateTransition()
    }

    // Preset operativi: non vengono applicati automaticamente. Sono profili
    // di visibilita' verificabili e reversibili, utili alla prima
    // configurazione senza cancellare la disposizione personale dell'utente.
    readonly property var operationalPresets: [
        { key: "beginner", title: qsTr("Beginner"), panels: ["newqso", "logbook", "callinfo", "tabs", "map"] },
        { key: "dx", title: qsTr("DX"), panels: ["newqso", "logbook", "callinfo", "rotor", "map", "tabs"] },
        { key: "digital", title: qsTr("Digital"), panels: ["newqso", "logbook", "callinfo", "ft2", "tabs", "decfull", "decsig"] },
        { key: "contest", title: qsTr("Contest"), panels: ["newqso", "logbook", "callinfo", "cw", "tabs", "map"] },
        { key: "portable", title: qsTr("Portable"), panels: ["newqso", "logbook", "tabs"] }
    ]
    function applyOperationalPreset(preset) {
        if (!preset || !preset.panels)
            return
        if (window.contestModeOn) {
            contestLayout.resetLayout()
            for (const key of contestLayout.allKeys)
                contestLayout.setShown(key, preset.panels.indexOf(key) >= 0)
            return
        }
        window.panelStateTransition = true
        layout.detachedPanels = ""
        layout.hiddenPanels = window.boardKeys.filter(function (key) {
            return preset.panels.indexOf(key) < 0
        }).join(",")
        mainBoard.resetLayout()
        window.syncDetachedWindows()
        window.finishPanelStateTransition()
    }

    // ── Azioni comuni a barra, scorciatoie e pannelli ───────────────────────
    function openQso(id) {
        if (id > 0)
            qsoDialog.openFor(id)
    }
    function probeQsoDialogOpen(id) { return qsoDialog.visible && qsoDialog.qsoId === id }
    function probeResolveUncertainActivation() { return qsoDialog.probeResolveUncertainActivation() }
    function focusSearch() { topBar.focusSearch() }
    function openStats() {
        statsWindow.active = true
        if (statsWindow.item) {
            statsWindow.item.raise()
            statsWindow.item.requestActivate()
        }
    }
    function openActivation() { activationDialog.openDialog() }
    function openContest() {
        contestWindow.active = true
        if (contestWindow.item) {
            contestWindow.item.raise()
            contestWindow.item.requestActivate()
        }
    }
    // La modalita' contest, come nei programmi da gara: la finestra principale
    // smette di essere il log di tutti i giorni e mostra, agganciati nel suo
    // corpo, i pannelli della gara (ContestLayout). Si entra e si esce dal menu
    // Contest Mode in alto, o chiudendo la sessione; all'uscita la finestra
    // torna com'era.
    readonly property bool contestModeOn: layout.contestModeOn

    // Una lista di pannelli senza quelli che vivevano solo nelle finestre del
    // banco di prima (inserimento, punteggio, ritmo, cluster): adesso stanno
    // agganciati in gara, e fuori dalla gara non devono tornare a galla.
    function withoutContestWindows(text) {
        return window.panelListOf(text).filter(k => !window.isWindowOnly(k)).join(",")
    }

    // In gara non ci sono finestre staccate: tutto sta nella disposizione
    // della gara. Serve anche all'avvio, per chi arriva dalla 1.15.6 o prima
    // con il programma chiuso in gara: le finestre del banco di allora
    // restavano aperte sopra i pannelli agganciati, e i pannelli chiusi con la
    // loro X risultavano chiusi anche nella finestra di tutti i giorni.
    function settleContestMode() {
        if (!layout.contestModeOn)
            return
        if (layout.detachedPanels.length > 0)
            layout.detachedPanels = ""
        layout.preContestDetached = window.withoutContestWindows(layout.preContestDetached)
        layout.preContestHidden = window.withoutContestWindows(layout.preContestHidden)
    }

    function openContestDesk() {
        if (!layout.contestModeOn) {
            // Com'era prima: la si rimette uguale quando la gara finisce. I
            // pannelli staccati tornano dentro, perche' in gara ci sono gia'
            // quelli agganciati, e due log aperti confondono.
            layout.preContestDetached = window.withoutContestWindows(layout.detachedPanels)
            layout.preContestHidden = window.withoutContestWindows(layout.hiddenPanels)
            layout.preContestVisibility = window.visibility
            layout.detachedPanels = ""
            layout.contestModeOn = true
            // Solo entrando: chi poi chiude la CW la trova chiusa.
            contestLayout.prepare(decolog.activation.isCwContest())
        }
        if (window.visibility !== Window.Maximized && window.visibility !== Window.FullScreen)
            window.showMaximized()
    }

    function exitContestMode() {
        if (!layout.contestModeOn)
            return
        layout.contestModeOn = false
        layout.detachedPanels = window.withoutContestWindows(layout.preContestDetached)
        layout.hiddenPanels = window.withoutContestWindows(layout.preContestHidden)
        if (layout.preContestVisibility === Window.Windowed)
            window.showNormal()
    }

    Timer { id: exitProbe; interval: 900; onTriggered: window.exitContestMode() }
    Timer {
        id: maintenanceAfterRepair
        property string logPath: ""
        interval: 100
        repeat: true
        onTriggered: {
            if (decolog.bulkProgress < 0) {
                stop()
                if (decolog.databasePath === logPath)
                    decolog.completeMissingFromCallbook()
            }
        }
    }
    // Il tempo fra due fotogrammi disegnati, mentre si trascina.
    QtObject {
        id: frameGap
        property double last: 0
        property int worst: 0
        property int frames: 0
    }
    Connections {
        target: dragBench.running && dragBench.n > 0 ? window : null
        function onFrameSwapped() {
            const now = Date.now()
            if (frameGap.last > 0)
                frameGap.worst = Math.max(frameGap.worst, now - frameGap.last)
            frameGap.last = now
            frameGap.frames++
        }
    }
    Timer {
        id: dragBench
        property string key: ""
        property var board: null
        property string mode: "move"
        property int n: 0
        property var p0: null
        property int worst: 0
        property int total: 0
        interval: 16
        repeat: true
        onTriggered: {
            // Un secondo di attesa perche' tutto sia disegnato.
            if (n < 0) { n++; return }
            const p = board.panelFor(key)
            if (!p) { stop(); return }
            const t0 = Date.now()
            if (n === 45)
                console.warn("DRAG a meta': " + Math.round(p.x) + "," + Math.round(p.y) + " " + Math.round(p.width) + "x" + Math.round(p.height) + " live=" + p.live)
            if (n === 0) {
                console.warn("DRAG prima: " + Math.round(p.x) + "," + Math.round(p.y) + " " + Math.round(p.width) + "x" + Math.round(p.height))
                p0 = mode === "resize" ? p.mapToItem(null, p.width - 1, p.height - 1)
                                       : p.mapToItem(null, 90, Theme.panelHeight / 2)
                benchWatch.worst = 0
                decolog.testPointer(window, "press", p0.x, p0.y)
            } else if (n <= 90) {
                const k = n <= 45 ? n : 90 - n
                decolog.testPointer(window, "move", p0.x + k * 4, p0.y + k * 2)
            } else {
                decolog.testPointer(window, "release", p0.x, p0.y)
                console.warn("DRAG " + mode + " " + key + ": movimento peggiore " + worst + " ms, medio "
                             + (total / 90).toFixed(1) + " ms, scatto piu' lungo " + benchWatch.worst + " ms"
                             + " | pannello " + Math.round(p.x) + "," + Math.round(p.y) + " " + Math.round(p.width) + "x" + Math.round(p.height)
                             + " live=" + p.live + " | fotogrammi " + frameGap.frames + ", buco piu' lungo fra due " + frameGap.worst + " ms")
                stop()
                return
            }
            const dt = Date.now() - t0
            worst = Math.max(worst, dt)
            total += dt
            n++
        }
    }
    Timer {
        id: idleWatch
        property int left: 0
        interval: 1000
        repeat: true
        onTriggered: {
            console.warn("IDLE scatto piu' lungo: " + benchWatch.worst + " ms")
            benchWatch.worst = 0
            if (--left <= 0) stop()
        }
    }
    Timer {
        id: frameCounter
        property int frames: 0
        property int round: 0
        interval: 5000
        repeat: true
        onTriggered: {
            if (round > 0)
                console.warn("FRAMES in 5 s: " + frames)
            frames = 0
            if (++round > 3) stop()
        }
    }
    Connections {
        target: frameCounter.running ? window : null
        function onFrameSwapped() { frameCounter.frames++ }
    }
    // Per misurare i passaggi fra finestre e pannelli: ogni passo si cronometra
    // (quanto blocca subito) e si guarda lo scatto piu' lungo che segue.
    Timer {
        id: switchBench
        property int step: 0
        property string pending: ""
        readonly property var steps: [
            ["tab awards", () => window.panelItem("tabs").setTab(0)],
            ["tab stats", () => window.panelItem("tabs").setTab(1)],
            ["tab qsl", () => window.panelItem("tabs").setTab(2)],
            ["tab activity", () => window.panelItem("tabs").setTab(3)],
            ["tab cluster", () => window.panelItem("tabs").setTab(4)],
            ["tab propagation", () => window.panelItem("tabs").setTab(5)],
            ["raise logbook", () => mainBoard.raiseKey("logbook")],
            ["raise map", () => mainBoard.raiseKey("map")],
            ["raise newqso", () => mainBoard.raiseKey("newqso")],
            ["open cluster window", () => window.openCluster(0)],
            ["activate main", () => { window.raise(); window.requestActivate() }],
            ["activate cluster", () => { clusterWindow.item.raise(); clusterWindow.item.requestActivate() }],
            ["activate main 2", () => { window.raise(); window.requestActivate() }],
            ["activate cluster 2", () => { clusterWindow.item.raise(); clusterWindow.item.requestActivate() }],
            ["activate main 3", () => { window.raise(); window.requestActivate() }],
            ["close cluster window", () => { clusterWindow.active = false }],
            ["open stats window", () => window.openStats()],
            ["close stats window", () => { statsWindow.active = false }],
            ["open awards", () => awardsDialog.openAt("dxcc")],
            ["close awards", () => awardsDialog.close()],
            ["open setup", () => setupDialog.open()],
            ["close setup", () => setupDialog.close()],
            ["open world clock", () => worldClockWindow.open()],
            ["close world clock", () => worldClockWindow.close()],
            ["detach callinfo", () => window.detachPanel("callinfo")],
            ["attach callinfo", () => window.attachPanel("callinfo")],
            ["enter contest", () => window.openContestDesk()],
            ["exit contest", () => window.exitContestMode()],
            ["enter contest 2", () => window.openContestDesk()],
            ["exit contest 2", () => window.exitContestMode()]
        ]
        interval: 1800
        repeat: true
        onTriggered: {
            if (pending.length)
                console.warn("SWITCH " + pending + " | scatto piu' lungo dopo: " + benchWatch.worst + " ms")
            if (step >= steps.length) { stop(); console.warn("SWITCH fine"); return }
            const s = steps[step++]
            benchWatch.worst = 0
            const t0 = Date.now()
            s[1]()
            pending = s[0] + ": " + (Date.now() - t0) + " ms subito"
        }
    }
    Timer {
        id: qsyProbe
        property int step: 0
        interval: 1500
        repeat: true
        onTriggered: {
            const entry = contestLayout.panelFor("contest").item
            ++step
            if (step === 1) {
                entry.band = "40m"
                entry.qsyTo("40m", entry.mode)
            } else if (step === 2) {
                entry.mode = "SSB"
                entry.qsyTo(entry.band, "SSB")
            } else if (step === 3) {
                entry.band = "20m"
                entry.qsyTo("20m", entry.mode)
            } else {
                console.warn("PROBE qsy radio=" + decolog.shownFrequency + " " + decolog.shownMode
                             + " entry=" + entry.band + " " + entry.mode)
                stop()
            }
        }
    }
    // UI responsiveness probe, only started by --show bulkcheck. It measures
    // the event loop until several ticks after the controller reports done.
    Timer {
        id: bulkCheckHeartbeat
        interval: 10; repeat: true
        property bool sawRunning: false
        property bool mergeStarted: false
        property int settledTicks: 0
        property int heartbeatTicks: 0
        property double startedAt: 0
        property double lastAt: 0
        property double maxGap: 0
        property int rows: 0
        property string mode: ""
        onTriggered: {
            const now = Date.now()
            maxGap = Math.max(maxGap, now - lastAt)
            lastAt = now
            if ((mode === "tag" || mode === "tagremove") && ++heartbeatTicks % 500 === 0)
                console.warn("PROBE heartbeat mode=" + mode + " elapsed=" + (now - startedAt) + " progress=" + decolog.bulkProgress)
            const done = mode === "udp" ? !decolog.udpResendBusy
                       : mode === "export" || mode === "export-fail" ? !decolog.exportBusy
                       : mode === "import" ? decolog.importProgress < 0
                       : mode === "callbookscan" ? (now - startedAt >= 1000 && decolog.callbookQueued === 0)
                       : decolog.bulkProgress < 0
            if (sawRunning && done && !window.panelItem("logbook").item.model.busy && ++settledTicks >= 5) {
                if (mode === "paperqsl") console.warn("PROBE bulk result " + window.panelItem("logbook").item.bulkProbeResult())
                if (mode === "manual") console.warn("PROBE manual-model-count=" + window.panelItem("logbook").item.model.count)
                console.warn("PROBE bulkcheck mode=" + mode + " rows=" + rows + " maxgap=" + maxGap
                             + " elapsed=" + (now - startedAt))
                stop()
                Qt.quit()
            }
        }
    }
    Connections {
        target: decolog
        function onBulkChanged() {
            if (bulkCheckHeartbeat.running && decolog.bulkProgress >= 0) {
                if (!bulkCheckHeartbeat.sawRunning && (bulkCheckHeartbeat.mode === "paperqsl" || bulkCheckHeartbeat.mode === "tag" || bulkCheckHeartbeat.mode === "delete"))
                    console.warn("PROBE " + bulkCheckHeartbeat.mode + " running")
                bulkCheckHeartbeat.sawRunning = true
            }
        }
        function onDuplicatesChanged() {
            if (!bulkCheckHeartbeat.running || bulkCheckHeartbeat.mode !== "merge" || bulkCheckHeartbeat.mergeStarted || decolog.duplicates.busy) return
            if (decolog.duplicates.error) { console.warn("PROBE bulkcheck error=duplicate search failed"); Qt.quit(); return }
            if (!decolog.duplicates.searched) return
            bulkCheckHeartbeat.mergeStarted=true
            if (!decolog.mergeDuplicatesAsync([{keep: 1, ids: [1, 2]}, {keep: 3, ids: [3, 4]}]))
                console.warn("PROBE bulkcheck error=merge refused")
        }
        function onImportChanged() {
            if (bulkCheckHeartbeat.running && bulkCheckHeartbeat.mode === "import" && decolog.importProgress >= 0)
                bulkCheckHeartbeat.sawRunning = true
        }
        function onImportPreviewReady(file, result) {
            if (!bulkCheckHeartbeat.running || bulkCheckHeartbeat.mode !== "import") return
            if (!result.ok) { console.warn("PROBE bulkcheck error=import preview failed"); Qt.quit(); return }
            Qt.callLater(function() { importPreviewDialog.accept() })
        }
    }
    Timer {
        id: pointerProbe
        property var args: []
        property int step: 0
        property var start0: null
        property bool filteredPrepared: false
        // Le prove "mboard…" lavorano sulla lavagna di tutti i giorni.
        property bool useMain: false
        interval: 60
        repeat: true
        function send(win, kind, pt) { decolog.testPointer(win, kind, pt.x, pt.y) }
        function bulkFixtureUrl(name) {
            const args = Qt.application.arguments
            const at = args.indexOf("--db")
            const db = at >= 0 ? String(args[at + 1]) : ""
            const slash = db.lastIndexOf("/")
            const path = db.slice(0, slash + 1) + name
            return "file://" + (path.startsWith("/") ? "" : "/") + encodeURI(path)
        }
        // Il comando della testata con questo simbolo, cercato fra i figli.
        function findGlyph(item, glyph) {
            if (!item)
                return null
            if ((item.glyph === glyph || (item.text === glyph && item.glyph === undefined)) && item.visible)
                return item
            for (let i = 0; i < item.children.length; ++i) {
                const found = findGlyph(item.children[i], glyph)
                if (found)
                    return found
            }
            return null
        }
        onTriggered: {
            const kind = args[0]
            const key = args[1]
            // Si aspetta che la lavagna abbia preso le misure.
            if (step++ < 10)
                return
            if (kind === "bulkcheck") {
                const lp = window.panelItem("logbook").item
                if (step === 11) {
                    bulkCheckHeartbeat.mode = key
                    if (key === "filtered" || key === "paperqsl") {
                        lp.model.filterText = key === "paperqsl" ? "J51A" : "K123"
                        lp.model.setSort("call", true)
                    } else if (key === "one" || key === "all" || key === "noop") {
                        bulkCheckHeartbeat.rows = lp.prepareBulkProbe(key !== "one", "COMMENT", "BULK-TEST", false)
                    } else {
                        pointerProbe.args = args.concat([lp.bulkProbeIds(key === "tag" || key === "tagremove" || key === "delete" || key === "udp" || key === "repair" || key === "dxcc" || key === "bulk-close")])
                    }
                    return
                }
                if ((key === "filtered" || key === "paperqsl") && !pointerProbe.filteredPrepared) {
                    if (lp.model.busy) return
                    bulkCheckHeartbeat.rows = key === "paperqsl" ? lp.prepareSelectedBulkProbe("QSL_RCVD", "Y", true) : lp.prepareBulkProbe(true, "NOTES", "FILTER-TEST", false)
                    pointerProbe.filteredPrepared = true
                    return
                }
                if (key === "inline" || key.indexOf("inline-") === 0 || key === "restore" || key === "tag" || key === "tagremove"
                    || key === "delete" || key === "delete-one" || key === "detail" || key.indexOf("qsl-") === 0
                    || key === "export" || key === "export-fail" || key === "export-close" || key === "attachment" || key === "undo" || key === "merge" || key === "udp" || key === "repair" || key === "dxcc" || key === "import" || key === "callbookscan" || key === "manual" || key === "bulk-close") {
                    const ids = args[args.length - 1]
                    bulkCheckHeartbeat.rows = ids.length
                    bulkCheckHeartbeat.startedAt = bulkCheckHeartbeat.lastAt = Date.now()
                    bulkCheckHeartbeat.start()
                    if (key === "bulk-close") {
                        decolog.completeMissingFromCallbook()
                        decolog.bulkEdit(ids, "NOTES", "CLOSE-TEST", false)
                        console.warn("PROBE bulk-close started=" + (decolog.bulkProgress >= 0))
                        Qt.quit()
                        stop()
                        return
                    } else if (key === "manual") {
                        bulkCheckHeartbeat.sawRunning = true
                        const error = window.panelItem("newqso").item.probeManualSubmit()
                        if (error) console.warn("PROBE bulkcheck error=" + error)
                    } else if (key === "inline") {
                        bulkCheckHeartbeat.sawRunning = true
                        const error = decolog.editQsoField(ids[0], "comment", "INLINE-TEST")
                        if (error) console.warn("PROBE bulkcheck error=" + error)
                    } else if (key.indexOf("inline-") === 0) {
                        bulkCheckHeartbeat.sawRunning = true
                        const field = key.slice(7)
                        const values = {call: "K1NEW", rst_sent: "58", rst_rcvd: "57", grid: "JN58AA",
                                        name: "INLINE-NAME", qth: "INLINE-QTH", comment: "INLINE-COMMENT", bad: ""}
                        const error = decolog.editQsoField(ids[0], field === "bad" ? "call" : field, values[field])
                        if ((field === "bad" && !error) || (field !== "bad" && error))
                            console.warn("PROBE bulkcheck error=" + (error || "invalid value accepted"))
                    } else if (key === "restore") {
                        bulkCheckHeartbeat.sawRunning = true
                        const history = decolog.qsoDetail(ids[0]).history || []
                        const error = history.length ? decolog.restoreRevision(ids[0], history[0].id) : "no history"
                        if (error) console.warn("PROBE bulkcheck error=" + error)
                    } else if (key === "detail" || key.indexOf("qsl-") === 0) {
                        bulkCheckHeartbeat.sawRunning = true
                        window.openQso(ids[0])
                        if (key === "detail") qsoDialog.setField("NAME", "DETAIL-TEST")
                        else {
                            const parts = key.split("-")
                            const field = {eqsl: "EQSL_QSL_SENT", qrz: "QRZCOM_QSO_UPLOAD_STATUS",
                                           club: "CLUBLOG_QSO_UPLOAD_STATUS", lotw: "LOTW_QSL_SENT",
                                           hrd: "HRDLOG_QSO_UPLOAD_STATUS", card: "QSL_SENT",
                                           eqslrcvd: "EQSL_QSL_RCVD", lotwrcvd: "LOTW_QSL_RCVD",
                                           qrzrcvd: "QRZCOM_QSO_DOWNLOAD_STATUS", cardrcvd: "QSL_RCVD"}[parts[1]]
                            qsoDialog.setField(field, parts[2] === "N" ? "" : parts[2])
                        }
                        qsoDialog.save()
                    } else if (key === "callbookscan") {
                        bulkCheckHeartbeat.sawRunning = true
                        decolog.completeMissingFromCallbook()
                        if (decolog.callbookQueued < 1) console.warn("PROBE bulkcheck error=callbook scan did not start")
                        decolog.stopCallbookQueue()
                    } else if (key === "import") {
                        bulkCheckHeartbeat.rows = 2
                        decolog.previewImport(bulkFixtureUrl("import.adi"), false)
                    } else if (key === "export-close") {
                        decolog.exportQsos(ids, bulkFixtureUrl("close.adi"))
                        console.warn("PROBE export-close started=" + decolog.exportBusy)
                        Qt.quit()
                        stop()
                        return
                    } else if (key === "export" || key === "export-fail") {
                        decolog.exportQsos(ids, bulkFixtureUrl(key === "export" ? "one.adi" : "blocked"))
                        if (decolog.exportBusy) bulkCheckHeartbeat.sawRunning = true
                        else console.warn("PROBE bulkcheck error=export refused")
                    } else if (key === "attachment") {
                        bulkCheckHeartbeat.sawRunning = true
                        const error = decolog.importQslAttachment(ids, bulkFixtureUrl("fixture.pdf"))
                        if (error) console.warn("PROBE bulkcheck error=" + error)
                    } else if (key === "undo") {
                        bulkCheckHeartbeat.sawRunning = true
                        if (!decolog.undoQsoEnrichment(ids[0], "NAME")) console.warn("PROBE bulkcheck error=undo failed")
                    } else if (key === "dxcc") {
                        if (!decolog.fillMissingDxccAsync()) console.warn("PROBE bulkcheck error=dxcc refused")
                    } else if (key === "repair") {
                        if (!decolog.repairImportedFieldsAsync()) console.warn("PROBE bulkcheck error=repair refused")
                    } else if (key === "udp") {
                        if (decolog.resendQsosViaUdpAsync(ids)) bulkCheckHeartbeat.sawRunning = true
                        else console.warn("PROBE bulkcheck error=udp refused")
                    } else if (key === "merge") {
                        bulkCheckHeartbeat.rows = 4
                        decolog.findDuplicates(5)
                    } else if (key === "tag" || key === "tagremove") {
                        if (!decolog.tagQsosAsync(ids, "bulk-test", key === "tag")) console.warn("PROBE bulkcheck error=tag refused")
                    } else {
                        if (key === "delete-one") console.warn("PROBE delete-id=" + ids[0])
                        if (!decolog.deleteQsosAsync(ids)) console.warn("PROBE bulkcheck error=delete refused")
                    }
                    stop()
                    return
                }
                const button = lp.bulkProbeButton()
                if (!button || !button.Window.window) { console.warn("PROBE bulkcheck missing button"); stop(); Qt.quit(); return }
                const at = button.mapToItem(null, button.width / 2, button.height / 2)
                bulkCheckHeartbeat.startedAt = bulkCheckHeartbeat.lastAt = Date.now()
                bulkCheckHeartbeat.start()
                send(button.Window.window, "hover", at)
                send(button.Window.window, "press", at)
                send(button.Window.window, "release", at)
                stop()
            } else if (kind === "clustercols") {
                contestLayout.panelFor("cluster").item.openColumns()
                stop()
            } else if (kind === "clusterresize") {
                // Tira il bordo destro di un'intestazione del cluster di dx pixel.
                const cp = contestLayout.panelFor("cluster").item
                const i = parseInt(args[1]), dx = parseInt(args[2])
                const h = cp.headerItem(i)
                if (step === 11) {
                    start0 = h.mapToItem(null, h.width + 4, h.height / 2)
                    pointerProbe.args = args.concat([String(h.width)])
                    send(window, "hover", start0)
                    send(window, "press", start0)
                    return
                }
                const n = step - 11
                if (n <= 8) {
                    send(window, "move", Qt.point(start0.x + dx * n / 8, start0.y))
                    return
                }
                send(window, "release", Qt.point(start0.x + dx, start0.y))
                stop()
                Qt.callLater(function () {
                    console.warn("PROBE clusterresize " + h.modelData + " " + args[args.length - 1]
                                 + " => " + cp.headerItem(i).width + " stored " + JSON.stringify(cp.storedWidths))
                })
            } else if (kind === "clustermove") {
                const cp = contestLayout.panelFor("cluster").item
                const from = parseInt(args[1]), to = parseInt(args[2])
                if (step === 11) {
                    const h = cp.headerItem(from)
                    start0 = h.mapToItem(null, h.width / 2, h.height / 2)
                    pointerProbe.args = args.concat([JSON.stringify(cp.columns)])
                    send(window, "hover", start0)
                    send(window, "press", start0)
                    return
                }
                const target = cp.headerItem(to)
                const end = target.mapToItem(null, target.width / 2, target.height / 2)
                const n = step - 11
                if (n <= 8) {
                    send(window, "move", Qt.point(start0.x + (end.x - start0.x) * n / 8, start0.y))
                    return
                }
                send(window, "release", end)
                stop()
                Qt.callLater(function () {
                    console.warn("PROBE clustermove " + from + "->" + to + ": " + args[args.length - 1]
                                 + " => " + JSON.stringify(cp.columns))
                })
            } else if (kind === "journeyclick") {
                const lp = window.panelItem("logbook").item
                const row = parseInt(args[1])
                const cell = lp.journeyProbeCell(row)
                if (!cell) {
                    console.warn("PROBE journeyclick cell unavailable")
                    stop()
                    return
                }
                const at = cell.mapToItem(null, cell.width / 2, cell.height / 2)
                const expected = lp.model.idAt(row)
                send(window, "hover", at)
                send(window, "press", at)
                send(window, "release", at)
                stop()
                Qt.callLater(function () {
                    console.warn("PROBE journeyclick expected=" + expected + " opened=" + lp.journeyProbeId())
                })
            } else if (kind === "headermove") {
                const lp = args[1] === "board" ? contestLayout.panelFor("logbook").item : window.panelItem("logbook").item
                const from = parseInt(args[2]), to = parseInt(args[3])
                if (step === 11) {
                    const cell = lp.headerCell(from)
                    start0 = cell.mapToItem(null, 20, cell.height / 2)
                    pointerProbe.args = args.concat([JSON.stringify(lp.model.columnLayout)])
                    send(window, "hover", start0)
                    send(window, "press", start0)
                    return
                }
                const target = lp.headerCell(to)
                const end = target.mapToItem(null, target.width / 2, target.height / 2)
                const n = step - 11
                if (n <= 8) {
                    send(window, "move", Qt.point(start0.x + (end.x - start0.x) * n / 8, start0.y))
                    return
                }
                send(window, "release", end)
                stop()
                Qt.callLater(function () {
                    console.warn("PROBE headermove " + args[1] + " " + from + "->" + to + ": "
                                 + args[args.length - 1] + " => " + JSON.stringify(lp.model.columnLayout))
                })
            } else if (kind === "headerclick") {
                // Uno o piu' clic veri sull'intestazione della colonna: il log si ordina.
                const lp = window.panelItem("logbook").item
                const col = parseInt(args[1])
                const times = parseInt(args[2] || "1")
                const cell = lp.headerCell(col)
                const at = cell.mapToItem(null, 20, cell.height / 2)
                if (step - 11 < times) {
                    send(window, "hover", at)
                    send(window, "press", at)
                    send(window, "release", at)
                    return
                }
                stop()
                const calls = []
                for (let r = 0; r < Math.min(7, lp.model.count); ++r)
                    calls.push(lp.model.callAt(r))
                console.warn("PROBE headerclick " + lp.model.sortKey + " asc=" + lp.model.sortAscending + " " + calls.join(","))
            } else if (kind === "headerresize") {
                const lp = window.panelItem("logbook").item
                const col = 2
                if (step === 11) {
                    const cell = args[1] === "table" ? lp.tableCell(col) : lp.headerCell(col)
                    start0 = cell.mapToItem(null, cell.width - 2, cell.height / 2)
                    pointerProbe.args = args.concat([String(lp.columnWidthOf(col))])
                    // Prima ci si passa sopra, come il mouse: la maniglia del
                    // bordo si accende col passaggio, non con la pressione.
                    send(window, "hover", Qt.point(start0.x - 20, start0.y))
                    send(window, "hover", start0)
                    return
                }
                if (step === 12) {
                    send(window, "press", start0)
                    return
                }
                const n = step - 12
                if (n <= 8) {
                    send(window, "move", Qt.point(start0.x + 10 * n, start0.y))
                    return
                }
                send(window, "release", Qt.point(start0.x + 80, start0.y))
                stop()
                Qt.callLater(function () {
                    console.warn("PROBE header column " + col + " width " + args[args.length - 1] + " -> " + lp.columnWidthOf(col))
                })
            } else if (kind === "logprobe") {
                const lp = key === "board" ? contestLayout.panelFor("logbook").item : window.panelItem("logbook").item
                if (step === 11) {
                    lp.showMenu(args[2] === "band" ? "filters" : "columns")
                    return
                }
                if (step < 18)
                    return
                // Filtri: una banda; colonne: il pulsante che aggiunge "Ora inizio".
                const label = args[2] === "band" ? "20m" : lp.model.titleOf("time_on") + "  ·  TIME_ON"
                const c = findGlyph(lp.menuFor(args[2]).contentItem, label)
                if (!c) { console.warn("PROBE log: no item " + label); stop(); return }
                const at = c.mapToItem(null, c.width / 2, c.height / 2)
                send(c.Window.window, "press", at)
                send(c.Window.window, "release", at)
                stop()
                Qt.callLater(function () {
                    console.warn("PROBE log " + key + " " + args[2] + ": bands=" + JSON.stringify(lp.model.bandFilter)
                                 + " time_on shown=" + (lp.model.columnLayout.indexOf("time_on") >= 0))
                })
            } else if (kind === "panelsclick") {
                const c = findGlyph(panelsPopup.contentItem, window.panelTitle(key))
                if (!c) { console.warn("PROBE no row"); stop(); return }
                const w = c.Window.window
                const at = c.mapToItem(null, c.width / 2, c.height / 2)
                const before = contestLayout.isShown(key)
                send(w, "press", at)
                send(w, "release", at)
                stop()
                Qt.callLater(function () {
                    console.warn("PROBE panels row " + key + ": shown " + before + " -> " + contestLayout.isShown(key))
                })
            } else if (kind === "dialogclose") {
                const w = aboutDialog
                const c = findGlyph(w.header, "✕")
                if (!c) { console.warn("PROBE no close glyph"); stop(); return }
                const at = c.mapToItem(null, c.width / 2, c.height / 2)
                send(w, "press", at)
                send(w, "release", at)
                stop()
                Qt.callLater(function () { console.warn("PROBE dialog visible after ✕: " + aboutDialog.visible) })
            } else if (kind === "mainclick") {
                const c = findGlyph(mainBoard, "✕")
                const at = c.mapToItem(null, c.width / 2, c.height / 2)
                console.warn("PROBE main glyph at " + Math.round(at.x) + "," + Math.round(at.y) + " hidden before: " + layout.hiddenPanels)
                send(window, "press", at)
                send(window, "release", at)
                stop()
                Qt.callLater(function () { console.warn("PROBE main hidden after: " + layout.hiddenPanels) })
            } else if (kind === "boardclick") {
                const board = pointerProbe.useMain ? mainBoard : contestLayout
                const p = board.panelFor(key)
                const c = findGlyph(p, args[2] === "detach" ? "⤢" : "✕")
                const at = c.mapToItem(null, c.width / 2, c.height / 2)
                console.warn("PROBE glyph at " + Math.round(at.x) + "," + Math.round(at.y)
                             + " panel " + Math.round(p.x) + "," + Math.round(p.y) + " " + Math.round(p.width))
                send(window, "press", at)
                send(window, "release", at)
                stop()
                Qt.callLater(function () {
                    console.warn("PROBE " + args[2] + " " + key + ": shown=" + board.isShown(key)
                                 + " floating=" + board.isFloating(key))
                })
            } else if (kind === "boarddrag" || kind === "boardresize") {
                const board = pointerProbe.useMain ? mainBoard : contestLayout
                const p = board.panelFor(key)
                if (step === 11) {
                    start0 = kind === "boardresize" ? p.mapToItem(null, p.width - 1, p.height - 1)
                                                    : p.mapToItem(null, 90, Theme.panelHeight / 2)
                    console.warn("PROBE " + kind + " " + key + " size " + Math.round(p.width) + "x" + Math.round(p.height))
                    console.warn("PROBE drag " + key + " from " + Math.round(p.x) + "," + Math.round(p.y))
                    send(window, "press", start0)
                    return
                }
                const n = step - 11
                const dx = parseInt(args[2]), dy = parseInt(args[3])
                if (n <= 10) {
                    send(window, "move", Qt.point(start0.x + dx * n / 10, start0.y + dy * n / 10))
                    return
                }
                send(window, "release", Qt.point(start0.x + dx, start0.y + dy))
                stop()
                Qt.callLater(function () {
                    console.warn("PROBE drag " + key + " to " + Math.round(p.x) + "," + Math.round(p.y)
                                 + " size " + Math.round(p.width) + "x" + Math.round(p.height))
                })
            } else if (kind === "floatclose") {
                const w = contestLayout.floatingWindowFor(key)
                if (!w)
                    return
                const c = findGlyph(w.contentItem, "✕")
                if (!c)
                    return
                const at = c.mapToItem(null, c.width / 2, c.height / 2)
                send(w, "press", at)
                send(w, "release", at)
                stop()
                Qt.callLater(function () {
                    console.warn("PROBE floatclose " + key + ": shown=" + contestLayout.isShown(key)
                                 + " floating=" + contestLayout.isFloating(key))
                })
            }
        }
    }
    Timer {
        id: boardProbe
        property var args: []
        interval: 600
        onTriggered: contestLayout.testMove(args[1], parseInt(args[2]), parseInt(args[3]))
    }

    // Il programma chiuso in gara si riapre in gara; ma se la sessione nel
    // frattempo non c'e' piu', la finestra principale torna com'era.
    Timer {
        running: true
        interval: 500
        onTriggered: if (layout.contestModeOn && !decolog.activation.active) window.exitContestMode()
    }

    // Chiusa la sessione, finita la gara: si esce anche dalla modalita'.
    Connections {
        target: decolog.activation
        function onChanged() {
            if (layout.contestModeOn && !decolog.activation.active)
                window.exitContestMode()
        }
    }

    // I comandi del menu Contest Mode.
    function deskDo(what, arg) {
        if (what === "enter") {
            window.openContestDesk()
        } else if (what === "session") {
            activationDialog.openDialog()
        } else if (what === "toggle") {
            contestLayout.toggle(arg)
        } else if (what === "reset") {
            contestLayout.resetLayout()
        } else if (what === "exit") {
            window.exitContestMode()
        } else if (what === "export") {
            window.openContest()
        } else if (what === "submit") {
            submitDialog.openDialog()
        }
    }

    function openRotor() {
        rotorWindow.active = true
        if (rotorWindow.item) {
            rotorWindow.item.raise()
            rotorWindow.item.requestActivate()
        }
    }
    function openCards(view) {
        cardsWindow.active = true
        if (cardsWindow.item) {
            if (view)
                cardsWindow.item.view = view
            cardsWindow.item.raise()
            cardsWindow.item.requestActivate()
        }
    }
    function openCluster(tab) {
        // Il cluster e' una finestra, ma deve comunque avere uno stato unico
        // nel menu Pannelli: dopo una chiusura la voce deve poterla riaprire.
        layout.hiddenPanels = window.panelListOf(layout.hiddenPanels)
                                    .filter(function (k) { return k !== "cluster" }).join(",")
        clusterWindow.tab = tab
        clusterWindow.active = true
        if (clusterWindow.item) {
            clusterWindow.item.tab = tab
            clusterWindow.item.raise()
            clusterWindow.item.requestActivate()
        }
    }

    // Lo spot finto entra nel modello un attimo dopo: si aspetta, poi si fa il
    // doppio clic sulla prima riga.
    Timer {
        id: clusterTuneTimer
        interval: 600
        onTriggered: {
            const model = decolog.cluster.spots
            if (model && model.count > 0)
                decolog.cluster.tune(model.get(0).spotKey)
            window.panelItem("tabs").setTab(3)
        }
    }
    Timer {
        id: clusterRaceStart; interval: 50; repeat: true; property int tries: 0; property bool injected: false
        onTriggered: {
            const panel=window.panelItem("newqso")
            if (!decolog.rig.connected || !panel || !panel.item) { if (++tries>120) { console.warn("PROBE cluster race no rig or panel"); stop() }; return }
            if (!injected) { injected=true; decolog.cluster.injectLine("DX de IK1AAA: 14075.3 J51A FT8 1200Z"); return }
            const model=decolog.cluster.spots
            if (!model || !model.count) return
            stop(); decolog.cluster.tune(model.get(0).spotKey); clusterRaceObserve.start(); clusterRaceCarrier.start()
        }
    }
    Timer {
        id: clusterRaceObserve; interval: 1100
        onTriggered: { const panel=window.panelItem("newqso"); console.warn("PROBE cluster race " + JSON.stringify(panel.item.probeSpotSnapshot())) }
    }
    Timer {
        id: clusterRaceCarrier; interval: 3300
        onTriggered: { const panel=window.panelItem("newqso"); console.warn("PROBE cluster carrier " + JSON.stringify(panel.item.probeSpotSnapshot())) }
    }

    Component.onCompleted: {
        if (missingDefaultLog.length) Qt.callLater(() => missingDefaultLogDialog.open())
        if (!layout.dxCalendarIntroduced) {
            const hidden = window.panelListOf(layout.hiddenPanels)
            if (hidden.indexOf("dxcalendar") < 0)
                layout.hiddenPanels = hidden.concat(["dxcalendar"]).join(",")
            layout.dxCalendarIntroduced = true
        }
        if (!layout.bandMapIntroduced) {
            const hidden = window.panelListOf(layout.hiddenPanels)
            if (hidden.indexOf("bandmap") < 0)
                layout.hiddenPanels = hidden.concat(["bandmap"]).join(",")
            layout.bandMapIntroduced = true
        }
        // Il pannello Decodium e' arrivato dopo: a chi aveva gia' la sua
        // lavagna si presenta chiuso, lo apre da Pannelli quando vuole.
        if (!layout.decodiumIntroduced) {
            const hidden = window.panelListOf(layout.hiddenPanels)
            if (hidden.indexOf("decodium") < 0)
                layout.hiddenPanels = hidden.concat(["decodium"]).join(",")
            layout.decodiumIntroduced = true
        }
        if (!layout.decodiumWindowsIntroduced) {
            let hidden = window.panelListOf(layout.hiddenPanels)
            for (const k of ["decfull", "decsig"])
                if (hidden.indexOf(k) < 0)
                    hidden = hidden.concat([k])
            layout.hiddenPanels = hidden.join(",")
            layout.decodiumWindowsIntroduced = true
        }
        if (!layout.firstRunGuideSeen && decolog.qsoCount === 0)
            Qt.callLater(firstRunGuide.open)
        const what = startupShow.split(":")
        if (what[0] === "contestdesk") window.openContestDesk()
        // Il banco della gara con la finestra dei moltiplicatori.
        else if (what[0] === "mults") {
            window.openContestDesk()
            contestLayout.setShown("mults", true)
            scpProbe.call = what[1] || "JA1ABC"
            scpProbe.start()
        }
        // Il banco della gara con la rete accesa.
        else if (what[0] === "net") {
            window.openContestDesk()
            decolog.net.enabled = true
            if (what[1]) decolog.net.stationName = what[1]
            contestLayout.setShown("net", true)
            if (what[2]) { benchTimer.left = parseInt(what[2]); benchTimer.start() }
            if (what[3]) decolog.net.sendGab(what[3])
        }
        // Il banco della gara con un pezzo di nominativo scritto: SCP e N+1.
        else if (what[0] === "scp") {
            window.openContestDesk()
            decolog.scp.loadTestCalls(["DL1ABC", "DL1ABD", "DL1AB", "K1ABC", "OH2ABC", "JA1ABC", "VK2ABC", "DL1XYZ"])
            scpProbe.call = what[1] || "DL1ABC"
            scpProbe.start()
        }
        // Per le prove: si entra e si esce, e la finestra principale deve
        // tornare com'era.
        else if (what[0] === "contestexit") { window.openContestDesk(); exitProbe.start() }
        else if (what[0] === "switchbench") switchBench.start()
        // Il trascinamento mentre il cluster manda spot a raffica.
        else if (what[0] === "dragflood") {
            spotFlood.rate = 60; spotFlood.left = 300; spotFlood.oneBand = true; spotFlood.start()
            dragBench.key = what[1] || "logbook"
            dragBench.board = mainBoard
            dragBench.mode = "move"
            dragBench.n = -600
            dragBench.start()
        }
        // Trascina un pannello come farebbe la mano: 90 movimenti a 60 al secondo,
        // e dice quanto costa ogni movimento e lo scatto piu' lungo.
        else if (what[0] === "dragbench") {
            if (what[2] === "contest") window.openContestDesk()
            dragBench.key = what[1] || "logbook"
            dragBench.board = what[2] === "contest" ? contestLayout : mainBoard
            dragBench.mode = what[3] || "move"
            dragBench.n = -60
            dragBench.start()
        }
        // Fermo, a guardare: ogni secondo lo scatto piu' lungo (per misurare con
        // un Decodium finto che manda Status e decodifiche).
        else if (what[0] === "idlewatch") { if (what[1] === "contest") window.openContestDesk(); idleWatch.left = parseInt(what[2] || "20"); idleWatch.start() }
        // Quanti fotogrammi disegna la finestra da ferma: dovrebbero essere pochi.
        else if (what[0] === "framecount") { if (what[1] === "contest") window.openContestDesk(); frameCounter.start() }
        // Per misurare: apre il banco e registra N QSO di fila, dicendo quanto
        // ci mette ognuno. Un QSO in gara deve essere istantaneo.
        // Per misurare: il banco aperto con il cluster che corre (uno spot ogni
        // 250 ms, come un RBN in gara) e ogni tanto un clic su uno spot.
        // Una valanga di spot come quella dell'RBN: `rate` al secondo per `secs` secondi.
        else if (what[0] === "spotflood") { spotFlood.rate = parseInt(what[1] || "40"); spotFlood.left = parseInt(what[2] || "20") * 10; spotFlood.oneBand = what[3] === "one"; spotFlood.start() }
        else if (what[0] === "benchspots") { if (what[2] !== "nodesk") window.openContestDesk(); else window.exitContestMode(); spotBench.left = parseInt(what[1] || "40"); spotBench.start() }
        // Per misurare: scrivere un nominativo lettera per lettera, come si fa
        // nell'inserimento veloce. Ogni lettera deve essere istantanea.
        else if (what[0] === "benchtype") { window.openContestDesk(); typeBench.left = parseInt(what[1] || "30"); typeBench.start() }
        // Per le prove: il banco aperto e un clic sul primo spot del cluster; il
        // nominativo deve finire nell'inserimento veloce.
        else if (what[0] === "pickspot") {
            window.openContestDesk()
            Qt.callLater(function () {
                const m = decolog.cluster.spots
                if (m.count > 0)
                    decolog.cluster.lookupSpot(m.get(0).spotKey)
            })
        }
        else if (what[0] === "benchqso") { window.openContestDesk(); benchTimer.left = parseInt(what[1] || "5"); benchTimer.start() }
        else if (what[0] === "new") newQsoDialog.open()
        else if (what[0] === "fullcustomprobe") { newQsoDialog.open(); fullCustomProbe.start() }
        else if (what[0] === "fullrttyentryprobe") { if (what[1] === "contest") decolog.activation.start({kind:"contest",contestId:"CQ-WW-RTTY",serialEnabled:false}); newQsoDialog.open(); fullRttyEntryProbe.start() }
        else if (what[0] === "fullwpxentryprobe") { decolog.activation.start({kind:"contest",contestId:"CQ-WPX-CW",serialEnabled:true}); newQsoDialog.open(); fullWpxEntryProbe.start() }
        else if (what[0] === "historicalcustomprobe") { historicalQsoDialog.open(); historicalCustomProbe.start() }
        else if (what[0] === "historical") historicalQsoDialog.open()
        else if (what[0] === "importguideprobe") Qt.callLater(() => importSourceGuide.probe())
        else if (what[0] === "qslplanprobe") Qt.callLater(() => awardsDialog.probeQslPlan())
        else if (what[0] === "qslplannarrowprobe") Qt.callLater(() => awardsDialog.probeQslPlanNarrow())
        else if (what[0] === "qslcostrepairprobe") Qt.callLater(() => awardsDialog.probeQslCostRepair())
        else if (what[0] === "dxccfacetprobe") Qt.callLater(() => awardsDialog.probeDxccFacet())
        else if (what[0] === "dxccsortprobe" && bulkTestProbeAllowed) Qt.callLater(() => awardsDialog.probeDxccSort())
        else if (what[0] === "satdxccfacetprobe") Qt.callLater(() => awardsDialog.probeSatelliteDxccFacet())
        else if (what[0] === "customcollisionprobe") Qt.callLater(() => {
            const common = {call:"K1ABC", date:"2026-11-30", time:"12:00", band:"20m", mode:"CW"}
            const bad = Object.assign({}, common, {custom_fields:{APP_TEST_VALUE:"one", app_test_value:"two"}})
            const good = Object.assign({}, common, {call:"K1DEF", custom_fields:{APP_TEST_VALUE:"one"}})
            const error = decolog.logManualQso(bad), valid = decolog.logManualQso(good)
            console.warn("PROBE custom collision " + JSON.stringify({error:error, valid:valid}))
        })
        else if (what[0] === "wasfacetprobe") Qt.callLater(() => awardsDialog.probeWasFacet())
        else if (what[0] === "dxcchevidenceprobe") Qt.callLater(() => awardsDialog.probeDxccEvidence())
        else if (what[0] === "satdxccentityprobe") Qt.callLater(() => awardsDialog.probeEntityEvidence("dxcc_sat", "181"))
        else if (what[0] === "terrdxccentityprobe") Qt.callLater(() => awardsDialog.probeEntityEvidence("dxcc", "181"))
        else if (what[0] === "qslverifiedcardprobe") Qt.callLater(() => awardsDialog.probeVerifiedCard())
        else if (what[0] === "qslignoredcardprobe") Qt.callLater(() => awardsDialog.probeVerifiedCard(true))
        else if (what[0] === "qsllocalchangeprobe") Qt.callLater(() => awardsDialog.probeVerifiedCard(false,true))
        else if (what[0] === "qslplanerrorprobe") Qt.callLater(() => awardsDialog.probeQslPlanError())
        else if (what[0] === "qslplanrecoveryprobe") Qt.callLater(() => awardsDialog.probeQslRecovery())
        else if (what[0] === "clusterraceprobe") clusterRaceStart.start()
        else if (what[0] === "qslstalecostprobe") Qt.callLater(() => awardsDialog.probeQslStaleCost())
        else if (what[0] === "qsllocalcostprobe") Qt.callLater(() => awardsDialog.probeQslCostLocalWrite())
        else if (what[0] === "qslcostfileprobe") Qt.callLater(() => awardsDialog.probeQslCostFile())
        else if (what[0] === "qslscopesprobe") Qt.callLater(() => awardsDialog.probeQslScopes(what[1] === "restore"))
        else if (what[0] === "qslaccountsprobe") Qt.callLater(() => awardsDialog.probeQslAccounts(what[1] === "restore"))
        else if (what[0] === "qslgoalconflictprobe") Qt.callLater(() => awardsDialog.probeQslGoalConflict())
        else if (what[0] === "qslgoalexternalprobe") Qt.callLater(() => awardsDialog.probeExternalQslGoalConflict())
        else if (what[0] === "qslexternalprobe") Qt.callLater(() => awardsDialog.probeQslExternal())
        else if (what[0] === "qslplanrestoreprobe") Qt.callLater(() => awardsDialog.probeQslPlanRestore())
        else if (what[0] === "qslpagesprobe") Qt.callLater(() => awardsDialog.probeAlternativePages())
        else if (what[0] === "dxcampaignprobe") { window.showPanel("dxcalendar"); dxCampaignProbe.start() }
        else if (what[0] === "dxcampaignrestoreprobe") { window.showPanel("dxcalendar"); dxCampaignRestoreProbe.start() }
        else if (what[0] === "dxcampaignhistoryprobe") { window.showPanel("dxcalendar"); dxCampaignHistoryProbe.start() }
        else if (what[0] === "dxcampaignhistorydraftprobe") { window.showPanel("dxcalendar"); dxCampaignHistoryDraftProbe.start() }
        else if (what[0] === "dxcampaignhistoryprofileprobe") { window.showPanel("dxcalendar"); dxCampaignHistoryProfileProbe.start() }
        else if (what[0] === "dxcampaignprofileprobe") { window.showPanel("dxcalendar"); dxCampaignProfileProbe.start() }
        else if (what[0] === "dxcampaignhistoryexternalprofileprobe") { window.showPanel("dxcalendar"); dxCampaignHistoryExternalProfileProbe.start() }
        else if (what[0] === "apisharedserialprobe") decolog.activation.start({kind:"contest",contestId:"TEST",serialEnabled:true,sharedSerial:true,nextSerial:1})
        else if (what[0] === "apishareddurableprobe") { decolog.activation.start({kind:"contest",contestId:"TEST",serialEnabled:true,sharedSerial:true,nextSerial:1}); decolog.net.configureDurableSerialAuthority("event","authority") }
        else if (what[0] === "apibandserialprobe") { decolog.activation.start({kind:"contest",contestId:"CQ-WPX-CW",serialEnabled:true,sharedSerial:true,nextSerial:1}); decolog.net.configureDurableBandSerialAuthority("event","20m","authority") }
        else if (what[0] === "apibandserialrestoreprobe") decolog.net.configureDurableBandSerialAuthority("event","20m","authority")
        else if (what[0] === "apishareddurablerestoreprobe") decolog.net.configureDurableSerialAuthority("event","authority")
        else if (what[0] === "seriallegacyreviewprobe") {
            decolog.activation.start({kind:"contest",contestId:"TEST",serialEnabled:true,nextSerial:1})
            decolog.net.configureDurableSerialAuthority("event","authority")
            window.openContestDesk(); contestLayout.setShown("net",true); legacySerialReviewProbe.start()
        }
        else if (what[0] === "bandserialdialogprobe") { window.openContestDesk(); contestLayout.setShown("net",true); bandSerialDialogProbe.start() }
        else if (what[0] === "bandserialqsoprobe" || what[0] === "bandserialnewqsoprobe" || what[0] === "bandserialreviewprobe" || what[0] === "bandserialretireprobe" || what[0] === "bandserialgrantretireprobe") {
            decolog.activation.start({kind:"contest",contestId:"CQ-WPX-CW",serialEnabled:true,sharedSerial:true,nextSerial:1})
            if (what[0] === "bandserialqsoprobe") { window.openContest(); window.openContestDesk(); contestLayout.setShown("contest",true) }
            else if (what[0] === "bandserialreviewprobe" || what[0] === "bandserialretireprobe" || what[0] === "bandserialgrantretireprobe") { window.openContestDesk(); contestLayout.setShown("net",true) }
            else window.showPanel("newqso")
            decolog.net.setLoopbackForProbe(); decolog.net.enabled=true
            decolog.net.configureDurableBandSerialAuthority("event","20m",what[0] === "bandserialretireprobe" ? "offline-authority" : decolog.net.nodeId)
            bandSerialQsoProbe.start()
        }
        else if (what[0] === "apisharedserialnetprobe") { decolog.net.setLoopbackForProbe(); decolog.net.enabled = true; decolog.activation.start({kind:"contest",contestId:"TEST",serialEnabled:true,sharedSerial:true,nextSerial:1}) }
        else if (what[0] === "manualserialcollisionprobe") manualSerialCollisionProbe.start()
        else if (what[0] === "apisharedserialmaxprobe") {
            const startError=decolog.activation.start({kind:"contest",contestId:"TEST",serialEnabled:true,sharedSerial:true,nextSerial:2147483647})
            const manualError=decolog.logManualQso({call:"K1MAX",date:decolog.showDate("20261130"),time:"12:00:00",band:"20m",mode:"CW"})
            console.warn("PROBE serial exhausted start=" + startError + " manual=" + manualError)
        }
        else if (what[0] === "apinoserialprobe") decolog.activation.start({kind:"contest",contestId:"TEST",serialEnabled:false})
        else if (what[0] === "wpxserialreviewprobe") { decolog.activation.start({kind:"contest",contestId:"CQ-WPX-CW",serialEnabled:true}); window.openContest(); Qt.callLater(function() { if (contestWindow.item) contestWindow.item.probeWpxSerialReview() }) }
        else if (what[0] === "wpxunlimitedprobe") { window.openContest(); Qt.callLater(function() { if (contestWindow.item) contestWindow.item.probeWpxUnlimited() }) }
        else if (what[0] === "arrl10exportprobe") { decolog.activation.start({kind:"contest",contestId:"ARRL-10"}); window.openContest(); Qt.callLater(function() { if (contestWindow.item) contestWindow.item.probeArrl10Export(what.slice(1).join(":")) }) }
        else if (what[0] === "arrl10uncertainprobe") { window.openContest(); Qt.callLater(function() { if (contestWindow.item) contestWindow.item.probeArrl10Uncertain(what.slice(1).join(":")) }) }
        else if (what[0] === "arrl10layoutprobe") { decolog.activation.start({kind:"contest",contestId:"ARRL-10"}); window.openContest(); Qt.callLater(function() { if (contestWindow.item) contestWindow.item.probeArrl10Layout() }) }
        else if (what[0] === "contestunsupportedprobe") { decolog.activation.start({kind:"contest",contestId:"CQ-WW-VHF"}); window.openContestDesk(); contestLayout.setShown("score",true); unsupportedContestProbe.start() }
        else if (what[0] === "contestduplicateprobe") { window.openContestDesk(); contestLayout.setShown("score",true); contestDuplicateProbe.start() }
        else if (what[0] === "contestexternalprobe") { window.openContestDesk(); contestLayout.setShown("score",true); contestExternalReady.start() }
        else if (what[0] === "contestduplicateopenprobe") { window.openContestDesk(); contestLayout.setShown("score",true); contestDuplicateOpenProbe.start() }
        else if (what[0] === "contestexchangeopenprobe") { window.openContestDesk(); contestLayout.setShown("score",true); contestExchangeOpenProbe.start() }
        else if (what[0] === "contesteligibilityopenprobe") { window.openContestDesk(); contestLayout.setShown("score",true); contestEligibilityOpenProbe.start() }
        else if (what[0] === "contesteligibilitypagesprobe") { window.openContestDesk(); contestLayout.setShown("score",true); contestEligibilityPagesProbe.start() }
        else if (what[0] === "clusterfilterlayoutprobe") { window.openCluster(0); clusterFilterLayoutProbe.start() }
        else if (what[0] === "clusterfilteremptyprobe" || what[0] === "clusteralertfilterprobe") { window.openCluster(0); clusterFilterLayoutProbe.start() }
        else if (what[0] === "dxdatesprobe") { window.showPanel("dxcalendar"); dxDatesProbe.start() }
        else if (what[0] === "dxdatescontextprobe") { window.showPanel("dxcalendar"); dxDatesContextProbe.start() }
        else if (what[0] === "dxmatrixcontextprobe") { window.showPanel("dxcalendar"); dxMatrixContextProbe.start() }
        else if (what[0] === "dxmatrixexternalprobe") { window.showPanel("dxcalendar"); dxMatrixExternalProbe.start() }
        else if (what[0] === "dxmatrixraceprobe") { window.showPanel("dxcalendar"); dxMatrixRaceProbe.start() }
        else if (what[0] === "dxmatrixperfprobe") { window.showPanel("dxcalendar"); dxMatrixPerfProbe.start() }
        else if (what[0] === "dxcampaignspotprobe") { window.showPanel("dxcalendar"); dxCampaignSpotProbe.start() }
        else if (what[0] === "dxcampaignwatchprobe") dxCampaignWatchProbe.start()
        else if (what[0] === "dxgoalwatchprobe") dxGoalWatchProbe.start()
        else if (what[0] === "dxgoalraceprobe") dxGoalRaceProbe.start()
        else if (what[0] === "dxexternalwatchprobe") dxExternalWatchReady.start()
        else if (what[0] === "duplicateguardprobe") duplicateGuardStart.start()
        else if (what[0] === "activationprofileprobe") Qt.callLater(() => activationDialog.probeSiteProfiles())
        else if (what[0] === "partitionstatusprobe") Qt.callLater(() => activationDialog.probePartitionStatus())
        else if (what[0] === "realpartitionstatusprobe") Qt.callLater(() => activationDialog.probeRealPartitionStatus())
        else if (what[0] === "potaduplicatepagesprobe") Qt.callLater(() => activationDialog.probePotaDuplicatePages())
        else if (what[0].indexOf("netreceive") === 0) { window.openContestDesk(); contestLayout.setShown("net",true); netReceiveProbe.start() }
        else if ((what[0] === "netwireprobe" || what[0] === "netwiresecureprobe")) { window.openContestDesk(); contestLayout.setShown("net",true); netWireProbe.start() }
        else if (what[0] === "nethandoffprobe") { window.openContestDesk(); contestLayout.setShown("net",true); netHandoffProbe.start() }
        else if (what[0] === "netcompareprobe" || what[0] === "netimportprobe" || what[0] === "netimportcancelprobe" || what[0] === "netapplyprobe" || what[0] === "netapplycancelprobe" || what[0] === "netlongprobe") { window.openContestDesk(); contestLayout.setShown("net",true); netCompareProbe.start() }
        else if (what[0] === "contestserialpanelprobe" || what[0] === "contestserialwindowprobe") {
            decolog.activation.start({kind:"contest",contestId:"TEST",serialEnabled:true,nextSerial:1})
            decolog.net.configureDurableSerialAuthority("event","authority")
            decolog.net.bindReviewedLegacySerial(decolog.net.legacySerialReview())
            if (what[0] === "contestserialpanelprobe") window.openContestDesk(); else window.openContest()
            contestSerialProbe.start()
        }
        else if (what[0] === "activationserialwarningprobe") Qt.callLater(() => activationDialog.probeSharedSerialWarning(what.length > 1 ? startupShow.substring(startupShow.indexOf(":")+1) : ""))
        else if (what[0] === "sharedserialwarningprobe") Qt.callLater(() => {
            const panel = window.panelItem("newqso")
            const before = panel.item.probeSharedSerialWarning()
            const error = decolog.activation.start({kind:"contest",contestId:"TEST",serialEnabled:true,sharedSerial:true,nextSerial:1})
            Qt.callLater(() => console.warn("PROBE shared warning " + JSON.stringify({before:before, after:panel.item.probeSharedSerialWarning(), error:error})))
        })
        else if (what[0] === "serialqsoprobe") Qt.callLater(() => {
            const setup = decolog.activation.start({kind:"contest",contestId:"TEST",serialEnabled:true,nextSerial:1})
            const config = decolog.net.configureDurableSerialAuthority("event","authority")
            decolog.net.bindReviewedLegacySerial(decolog.net.legacySerialReview())
            const stale = decolog.logManualQso({call:"K1STALE",date:"2026-01-01",time:"11:59",freq:"14.070",mode:"CW",experimental_serial:true,
                experimental_serial_grant:{scope:"event",requester:"client-a",requestId:"req",authority:"authority",serial:11}})
            const panel = window.panelItem("newqso")
            const ui = panel && panel.item ? panel.item.probeExperimentalSerialSubmit() : { shown:0, available:false, error:"panel missing" }
            const result = ui.error
            const missing = decolog.logManualQso({call:"K1NOGRANT",date:"2026-01-01",time:"12:01",freq:"14.070",mode:"CW",experimental_serial:true})
            const legacy = decolog.logManualQso({call:"K1LEGACY",date:"2026-01-01",time:"12:02",freq:"14.070",mode:"CW"})
            console.warn("PROBE serialQso setup=" + setup + " config=" + config + " result=" + result + " shown=" + ui.shown + " available=" + ui.available + " checkedAfter=" + ui.checkedAfter + " missing=" + missing + " legacy=" + legacy + " stale=" + stale)
        })
        else if (what[0] === "potacatalogueprobe") Qt.callLater(() => activationDialog.probePotaCatalogue())
        else if (what[0] === "potastaleprobe") Qt.callLater(() => activationDialog.probePotaStalePage())
        else if (what[0] === "sotaupdateprobe") Qt.callLater(() => activationDialog.probeSotaUpdate())
        else if (what[0] === "sotacatalogueprobe") Qt.callLater(() => activationDialog.probeSotaCatalogue())
        else if (what[0] === "exclusionprobe") Qt.callLater(() => activationDialog.probeExclusions())
        else if (what[0] === "multiprogramprobe") Qt.callLater(() => activationDialog.probeMultiProgram())
        else if (what[0] === "activationstationsprobe") Qt.callLater(() => activationDialog.probeStationPartition())
        else if (what[0] === "activationuncertainprobe") Qt.callLater(() => activationDialog.probeUncertainCount())
        else if (what[0] === "activationopenexcludedprobe") Qt.callLater(() => activationDialog.probeExcludedOpen())
        else if (what[0] === "activationstaleexcludedprobe") Qt.callLater(() => { activationDialog.probeStaleExcluded = true; activationDialog.probeExcludedOpen() })
        else if (what[0] === "historicalprobe") { historicalQsoDialog.open(); Qt.callLater(() => historicalQsoDialog.probeHistoricalEntry()) }
        else if (what[0] === "satellitebandguard") {
            const base={date:"2026-11-29",time:"12:00",mode:"CW",prop_mode:"SAT",sat_name:"FO-29",freq_rx:"435.250000"}
            const mismatch=decolog.logManualQso(Object.assign({},base,{call:"K1BAD",freq:"145.900000",band:"70cm"}))
            const badFreq=decolog.logManualQso(Object.assign({},base,{call:"K1NAN",freq:"invalid",band:"2m"}))
            const good=decolog.logManualQso(Object.assign({},base,{call:"K1GOOD",freq:"145.900000",band:"2m"}))
            const bandOnly=decolog.logManualQso(Object.assign({},base,{call:"K1BAND",freq:"",band:"2m"}))
            const terrestrial=decolog.logManualQso(Object.assign({},base,{call:"K1LAND",freq:"145.900000",band:"70cm",prop_mode:""}))
            console.warn("PROBE satellite band guard mismatch="+(mismatch.length>0)+" invalid="+(badFreq.length>0)+" good="+(good.length===0)+" bandOnly="+(bandOnly.length===0)+" terrestrial="+(terrestrial.length===0))
        }
        else if (what[0] === "satellitesplit") {
            newQsoDialog.open()
            Qt.callLater(function () { newQsoDialog.probeSatelliteSplit() })
        }
        else if (what[0] === "rigsplitprobe") rigSplitProbeTimer.start()
        else if (what[0] === "trackerrigprobe" || what[0] === "trackerrigsaveprobe") trackerRigProbeTimer.start()
        else if (what[0] === "historicalrigprobe") historicalRigProbeTimer.start()
        else if (what[0] === "predictprobe") { predictDialog.open(); Qt.callLater(() => predictDialog.probe(what[1], what[2], what[3])) }
        else if (what[0] === "predictrotorprobe") { predictDialog.open(); Qt.callLater(() => predictDialog.probeRotor(what[1], what[2], what[3])) }
        else if (what[0] === "predictrotorfollowprobe") { predictDialog.open(); Qt.callLater(() => predictDialog.probeRotor(what[1], what[2], what[3], true)) }
        else if (what[0] === "predictrotorslowprobe") { predictDialog.open(); Qt.callLater(() => predictDialog.probeRotor(what[1], what[2], what[3], false, true)) }
        else if (what[0] === "predictrotorautoprobe") { predictDialog.open(); Qt.callLater(() => predictDialog.probeRotorAuto(what[1], what[2], what[3])) }
        else if (what[0] === "predictrotorautomanualprobe") { predictDialog.open(); Qt.callLater(() => predictDialog.probeRotorAuto(what[1], what[2], what[3], true)) }
        else if (what[0] === "predictrotorautofollowprobe") { predictDialog.open(); Qt.callLater(() => predictDialog.probeRotorAuto(what[1], what[2], what[3], false, true)) }
        else if (what[0] === "predictrotorautolimitprobe") { predictDialog.open(); Qt.callLater(() => predictDialog.probeRotorAuto(what[1], what[2], what[3], false, false, true)) }
        else if (what[0] === "predictrotorautolocallimitprobe") { predictDialog.open(); Qt.callLater(() => predictDialog.probeRotorAuto(what[1], what[2], what[3], false, false, true, true)) }
        else if (what[0] === "predictlist") { predictDialog.open(); Qt.callLater(() => predictDialog.probeList(what[1], what[2])) }
        else if (what[0] === "predictlive") { predictDialog.open(); Qt.callLater(() => predictDialog.probeLive(what[1], what[2], what[3])) }
        else if (what[0] === "predictschedule") { predictDialog.open(); Qt.callLater(() => predictDialog.probeSchedule(what[1], what[2], what[3])) }
        else if (what[0] === "predictschedulecheck") { predictDialog.open(); Qt.callLater(() => predictDialog.probeScheduleSnapshot(what[1], what[2], what[3])) }
        else if (what[0] === "predictsnapshotcheck") { predictDialog.open(); Qt.callLater(() => predictDialog.probeSnapshotSchedule(what[1], what[2], what[3])) }
        else if (what[0] === "predictpass") { predictDialog.open(); Qt.callLater(() => predictDialog.probePass(what[1], what[2], what[3])) }
        else if (what[0] === "predictdraft") { predictDialog.open(); Qt.callLater(() => predictDialog.probeDraft(what[1], what[2], what[3])) }
        else if (what[0] === "predictdraftsave") { predictDialog.open(); Qt.callLater(() => predictDialog.probeDraft(what[1], what[2], what[3], true)) }
        else if (what[0] === "predictdraftfm") { predictDialog.open(); Qt.callLater(() => predictDialog.probeDraft(what[1], what[2], what[3], true, "FM")) }
        else if (what[0] === "predictdraftlinear") { predictDialog.open(); Qt.callLater(() => predictDialog.probeDraft(what[1], what[2], what[3], true, "CW", "inverting")) }
        else if (what[0] === "predictdraftnoninvert") { predictDialog.open(); Qt.callLater(() => predictDialog.probeDraft(what[1], what[2], what[3], true, "CW", "noninverting")) }
        else if (what[0] === "roverprobe") { roverDialog.open(); Qt.callLater(() => roverDialog.probe()) }
        else if (what[0] === "roverreaderrorprobe") {
            const now=decolog.utcNow()
            const error=decolog.logManualQso({call:"K1AAA",date:decolog.showDate(now.date),time:now.time,band:"20m",mode:"CW",freq:"14.050000"})
            console.warn("PROBE rover read error=" + error + " count=" + decolog.currentLogInfo().qsos)
        }
        else if (what[0] === "vuccsaveprobe") Qt.callLater(() => awardsDialog.probeVuccSave(decodeURIComponent(what[1]), decodeURIComponent(what[2])))
        else if (what[0] === "vuccloadprobe") Qt.callLater(() => awardsDialog.probeVuccLoad(what[1]))
        else if (what[0] === "vucccsvprobe") Qt.callLater(() => awardsDialog.probeVuccCsv(decodeURIComponent(what[1]), decodeURIComponent(what[2])))
        else if (what[0] === "vuccboundary") Qt.callLater(() => console.warn("PROBE vuccBoundary " + JSON.stringify(decolog.vuccPreview("6m", "", "", 100))))
        else if (what[0] === "vuccmainprobe" && bulkTestProbeAllowed) Qt.callLater(() => { topBar.probeVuccButton(); awardsDialog.probeVuccMain() })
        else if (what[0] === "marathonmainprobe" && bulkTestProbeAllowed) Qt.callLater(() => { topBar.probeMarathonButton(); awardsDialog.probeMarathonMain(what[1]) })
        else if (what[0] === "vuccreviewprobe" || what[0] === "vuccsatelliteprobe") Qt.callLater(() => awardsDialog.probeVuccReview(what[0] === "vuccsatelliteprobe"))
        else if (what[0] === "vuccintegrityprobe") Qt.callLater(() => awardsDialog.probeVuccIntegrity())
        else if (what[0] === "vuccairmanyprobe") Qt.callLater(() => awardsDialog.probeVuccManyAir())
        else if (what[0] === "vuccthresholdprobe") Qt.callLater(() => awardsDialog.probeVuccThreshold())
        else if (what[0] === "marathonadifcontextprobe") {
            marathonAdifContextProbe.outputPath=what.slice(1,-1).join(":")
            marathonAdifContextProbe.profileId=what[what.length-1]
            console.warn("PROBE marathon context ready")
            marathonAdifContextProbe.start()
        }
        else if (what[0] === "marathonadifprobe") Qt.callLater(() => awardsDialog.probeMarathonAdif(what.slice(1,-1).join(":"),what[what.length-1]))
        else if (what[0] === "marathonreviewprobe") Qt.callLater(() => awardsDialog.probeMarathonReview(what[1]))
        else if (what[0] === "marathonalternativeprobe") Qt.callLater(() => awardsDialog.probeMarathonAlternatives(what[1]))
        else if (what[0] === "marathonexportreviewprobe") Qt.callLater(() => awardsDialog.probeMarathonReviewedExport(...what.slice(1).join(":").match(/^(.*):(\d+):(.*)$/).slice(1)))
        else if (what[0] === "marathonroundtripprobe") Qt.callLater(() => awardsDialog.probeMarathonReviewedRoundTrip(what.slice(1,-1).join(":"),what[what.length-1]))
        else if (what[0] === "marathonimportprobe") Qt.callLater(() => awardsDialog.probeMarathonReviewedImport(what.slice(1,-1).join(":"),what[what.length-1]))
        else if (what[0] === "marathonbandprobe") Qt.callLater(() => awardsDialog.probeMarathonSingleBand(what.slice(1,-1).join(":"),what[what.length-1]))
        else if (what[0] === "marathonlimitprobe") Qt.callLater(() => awardsDialog.probeMarathonEntityLimit(what[1]))
        else if (what[0] === "marathonmodeprobe") Qt.callLater(() => awardsDialog.probeMarathonUnknownMode(what[1]))
        else if (what[0] === "fileurlprobe") console.warn("PROBE local file URL " + window.probeLocalFileUrl(what.slice(1).join(":")))
        else if (what[0] === "qslocruncertain") { qsoDialog.openFor(1); Qt.callLater(() => qsoDialog.probeOcr(window.probeLocalFileUrl(what.slice(1).join(":")))) }
        else if (what[0] === "qslocrreset") { qsoDialog.openFor(1); Qt.callLater(() => qsoDialog.probeOcrReset(window.probeLocalFileUrl(what.slice(1).join(":")))) }
        else if (what[0] === "qslocr") { qsoDialog.openFor(1); Qt.callLater(() => qsoDialog.probeOcr(window.probeLocalFileUrl(what.slice(1).join(":")))) }
        else if (what[0] === "qslocrmatches") { qsoDialog.openFor(1); Qt.callLater(() => qsoDialog.probeOcr(window.probeLocalFileUrl(what.slice(1).join(":")), true)) }
        else if (what[0] === "qslattachmentprobe") { qsoDialog.openFor(2); Qt.callLater(() => qsoDialog.probeAttachmentImport(window.probeLocalFileUrl(what.slice(1).join(":")))) }
        else if (what[0] === "qslattachmentbatchprobe") Qt.callLater(() => console.warn("PROBE qslBatch error=" + decolog.importQslAttachment([1, 999999], window.probeLocalFileUrl(what.slice(1).join(":")))))
        else if (what[0] === "qslexportprobe") Qt.callLater(() => console.warn("PROBE qslExport error=" + decolog.saveQslAttachment(1, window.probeLocalFileUrl(what.slice(1).join(":")))))
        else if (what[0] === "qslocrsimilar") { qsoDialog.openFor(1); Qt.callLater(() => qsoDialog.probeOcr(window.probeLocalFileUrl(what.slice(1).join(":")), true, false, false, true)) }
        else if (what[0] === "qslocrselection") { qsoDialog.openFor(1); Qt.callLater(() => qsoDialog.probeOcr(window.probeLocalFileUrl(what.slice(1).join(":")), true, false, false, false, true)) }
        else if (what[0] === "qslocrfiltered") { qsoDialog.openFor(1); Qt.callLater(() => qsoDialog.probeOcr(window.probeLocalFileUrl(what.slice(1).join(":")), true, false, true)) }
        else if (what[0] === "qslocrattach") { qsoDialog.openFor(1); Qt.callLater(() => qsoDialog.probeOcr(window.probeLocalFileUrl(what.slice(1).join(":")), true, true)) }
        else if (what[0] === "qslocrundo") { qsoDialog.openFor(1); Qt.callLater(() => qsoDialog.probeOcrHistory()) }
        else if (what[0] === "qslocrreview") { qsoDialog.openFor(1); Qt.callLater(() => qsoDialog.probeOcrReview()) }
        else if (what[0] === "qslocrrevisions") { qsoDialog.openFor(1); Qt.callLater(() => qsoDialog.probeOcrRevisions()) }
        else if (what[0] === "qslocrhistory") { qsoDialog.openFor(1); Qt.callLater(() => qsoDialog.showOcrHistory()) }
        else if (what[0] === "radioneterrorprobe") { netReminderErrorProbe.start() }
        else if (what[0] === "radionetstaledraftprobe") { radioNetDialog.open(); Qt.callLater(() => radioNetDialog.probeStaleDraft()) }
        else if (what[0] === "radionetdepartedprobe") { radioNetDialog.open(); Qt.callLater(() => radioNetDialog.probeDepartedTurn()) }
        else if (what[0] === "radioneteditprobe") { radioNetDialog.open(); Qt.callLater(() => radioNetDialog.probeParticipantEdit()) }
        else if (what[0] === "radionetcallprobe") { radioNetDialog.open(); Qt.callLater(() => radioNetDialog.probeParticipantCallChange()) }
        else if (what[0] === "radionetreplacedprobe") {
            radioNetDialog.open(); console.warn("PROBE radionetreplaced ready " + decolog.radioNet.selectSession(1)); radioNetReplacedProbe.start()
        }
        else if (what[0] === "radionetotherreminderprobe") {
            decolog.radioNet.start("First reminder", 0)
            netOtherReminderProbe.expectedSession = decolog.radioNet.session.id
            decolog.radioNet.setReminder(1)
            decolog.radioNet.start("Second net", 0)
            radioNetDialog.open()
            netOtherReminderProbe.start()
        }
        else if (what[0] === "radionetbackgroundprobe" || what[0] === "radionetmultireminderprobe") {
            decolog.radioNet.start("Reminder probe", 0)
            netReminderProbe.expectedSession = decolog.radioNet.session.id
            decolog.radioNet.setReminder(1)
            if (what[0] === "radionetmultireminderprobe") decolog.radioNet.start("Other active net", 0)
            netReminderProbe.start()
        }
        else if (what[0] === "radionet") {
            radioNetDialog.open()
            Qt.callLater(function () { radioNetDialog.probe(what[1] === "seed" || what[1] === "qso" || what[1] === "save" || what[1] === "reminder", what[1] === "qso" || what[1] === "save", what[1] === "save", what[1] === "history", what[1] === "reminder", what[1] === "qsohistory") })
        }
        else if (what[0] === "undoimport") {
            decolog.previewImportUndo()
        }
        else if (what[0] === "qso") { openQso(parseInt(what[1])); if (what[2]) qsoDialog.currentTab = parseInt(what[2]) }
        else if (what[0] === "provenanceprobe") { openQso(parseInt(what[1])); qsoDialog.currentTab = 4; Qt.callLater(() => qsoDialog.probeStateProvenance()) }
        else if (what[0] === "bandgrantnoticeprobe") {
            openQso(parseInt(what[1])); qsoDialog.width=620; qsoDialog.height=420; Qt.callLater(function() {
                const bound=qsoDialog.probeBandSerialNotice()
                openQso(parseInt(what[2])); Qt.callLater(function() {
                    console.warn("PROBE band grant notice " + JSON.stringify({bound:bound,legacy:qsoDialog.probeBandSerialNotice()}))
                })
            })
        }
        else if (what[0] === "bandserialrepairprobe") { openQso(parseInt(what[1])); qsoDialog.width=620; qsoDialog.height=420; Qt.callLater(() => qsoDialog.probeBandSerialRepair()) }
        else if (what[0] === "derivededitprobe") { qsoDialog.openFor(1); Qt.callLater(() => qsoDialog.probeDerivedEdit()) }
        else if (what[0] === "qsoambiguousprobe") { qsoDialog.openFor(1); Qt.callLater(() => qsoDialog.probeAmbiguousFields()) }
        else if (what[0] === "qsorepairprobe") { qsoDialog.openFor(1); Qt.callLater(() => qsoDialog.probeResolveAmbiguous()) }
        else if (what[0] === "qsorepairhistoryprobe") { qsoDialog.openFor(1); Qt.callLater(() => qsoDialog.probeExtraRepairHistory()) }
        else if (what[0] === "qsorepairmultiprobe") { qsoDialog.openFor(1); Qt.callLater(() => qsoDialog.probeResolveMultiple()) }
        else if (what[0] === "qsorepairstaleprobe") { qsoDialog.openFor(1); Qt.callLater(() => qsoDialog.probeStaleRepair()) }
        else if (what[0] === "qsocustomstaleprobe") { qsoDialog.openFor(1); Qt.callLater(() => qsoDialog.probeStaleCustomEdit()) }
        else if (what[0] === "qsocontesttxprobe") { qsoDialog.openFor(1); Qt.callLater(() => qsoDialog.probeContestTransmitter()) }
        else if (what[0] === "qsocontestclearprobe") { qsoDialog.openFor(1); Qt.callLater(() => qsoDialog.probeClearContestExchange()) }
        else if (what[0] === "qsoqslstaleprobe") { qsoDialog.openFor(1); Qt.callLater(() => qsoDialog.probeConcurrentQsl()) }
        else if (what[0] === "activationreviewprobe") { qsoDialog.openFor(1); Qt.callLater(() => qsoDialog.probeActivationReview()) }
        else if (what[0] === "activationassignprobe") { qsoDialog.openFor(1); Qt.callLater(() => qsoDialog.probeActivationAssignment()) }
        else if (what[0] === "activationpageprobe") { qsoDialog.openFor(1); Qt.callLater(() => qsoDialog.probeActivationPagination()) }
        else if (what[0] === "activationhistorypageprobe") { qsoDialog.openFor(1); Qt.callLater(() => qsoDialog.probeActivationHistoryPages(what.length > 1 ? startupShow.substring(startupShow.indexOf(":")+1) : "")) }
        else if (what[0] === "derivedrestoreprobe") { qsoDialog.openFor(1); Qt.callLater(() => qsoDialog.probeDerivedRestore()) }
        else if (what[0] === "derivedunknownprobe") { qsoDialog.openFor(1); Qt.callLater(() => qsoDialog.probeDerivedUnknown()) }
        else if (what[0] === "derivedrecalcprobe") { qsoDialog.openFor(1); Qt.callLater(() => qsoDialog.probeDerivedRecalculate()) }
        else if (what[0] === "derivedpreviewprobe") { qsoDialog.openFor(1); Qt.callLater(() => qsoDialog.probeDerivedPreview(startupShow.substring(startupShow.indexOf(":")+1))) }
        else if (what[0] === "cloudhistoryuiprobe" && cloudTestOverride && /^http:\/\/127\.0\.0\.1:[0-9]+\/?$/.test(decolog.cloud.server)) {
            decolog.cloud.login("K1TEST", "test-password"); qsoDialog.openFor(1); cloudHistoryUiProbe.start()
        }
        else if (what[0] === "profiles") profilesDialog.open()
        else if (what[0] === "lotwcheckpointprobe" || what[0] === "lotwcheckpointview") { setupDialog.page=4; setupDialog.open(); Qt.callLater(() => setupDialog.probeLotwCheckpoint(what[0] === "lotwcheckpointview")) }
        else if (what[0] === "crxcheckpointprobe") { setupDialog.page=4; setupDialog.open(); Qt.callLater(() => setupDialog.probeCrxCheckpoint()) }
        else if (what[0] === "hrdlogcheckpointprobe") { setupDialog.page=4; setupDialog.open(); Qt.callLater(() => setupDialog.probeHrdLogCheckpoint()) }
        else if (what[0] === "wavelogcheckpointprobe") { setupDialog.page=4; setupDialog.open(); Qt.callLater(() => setupDialog.probeWavelogCheckpoint()) }
        else if (what[0] === "crxrecoveryprobe") { setupDialog.page=4; setupDialog.open(); Qt.callLater(() => setupDialog.probeCrxRecovery()) }
        else if (what[0] === "cloudpasswordviewprobe" || what[0] === "cloudpasswordapproveprobe") { setupDialog.page=3; setupDialog.open(); Qt.callLater(() => setupDialog.probePasswordImportReview(what[0] === "cloudpasswordapproveprobe")) }
        else if (what[0] === "extensionkeysprobe") { setupDialog.page=2; setupDialog.open(); Qt.callLater(() => setupDialog.probeExtensionKeys()) }
        else if (what[0] === "apidispatchprobe") { setupDialog.page=2; setupDialog.open(); Qt.callLater(() => setupDialog.probeApiDispatchReview()) }
        else if (what[0] === "apidispatchpagesprobe") { setupDialog.page=2; setupDialog.open(); Qt.callLater(() => setupDialog.probeApiDispatchPages()) }
        else if (what[0] === "apidispatchconfirmprobe") { setupDialog.page=2; setupDialog.open(); Qt.callLater(() => setupDialog.probeApiDispatchPages(true)) }
        else if (what[0] === "apipendingprobe") { setupDialog.page=2; setupDialog.open(); Qt.callLater(() => setupDialog.probeApiPendingReview()) }
        else if (what[0] === "apireviewprobe") { setupDialog.page=2; setupDialog.probeApiMark=true; setupDialog.open(); Qt.callLater(() => setupDialog.probeApiPendingReview()) }
        else if (what[0] === "settingstransferprobe" && bulkTestProbeAllowed) { setupDialog.page=0; setupDialog.open(); Qt.callLater(() => setupDialog.probeSettingsTransfer(window.probeLocalFileUrl(what.slice(1).join(":")))) }
        else if (what[0] === "settingsexportmessageprobe" && bulkTestProbeAllowed) { setupDialog.page=0; setupDialog.open(); Qt.callLater(() => setupDialog.probeSettingsExportMessage(window.probeLocalFileUrl(what.slice(1).join(":")))) }
        else if (what[0] === "settingsimportprobe" && bulkTestProbeAllowed) { setupDialog.page=0; setupDialog.open(); Qt.callLater(() => setupDialog.probeSettingsImport(window.probeLocalFileUrl(what.slice(1).join(":")))) }
        else if (what[0] === "settingsimportdeviceprobe" && bulkTestProbeAllowed) { setupDialog.page=0; setupDialog.open(); Qt.callLater(() => setupDialog.probeSettingsImport(window.probeLocalFileUrl(what.slice(1).join(":")),true)) }
        else if (what[0] === "settingsreviewprobe" && bulkTestProbeAllowed) { setupDialog.page=0; setupDialog.open(); Qt.callLater(() => setupDialog.probeSettingsReview(window.probeLocalFileUrl(what.slice(1).join(":")))) }
        else if (what[0] === "settingscontestlayoutprobe" && bulkTestProbeAllowed) {
            layout.hiddenPanels="cw,bandmap"; layout.detachedPanels="callinfo"
            if (what[1] === "active") window.openContestDesk()
            Qt.callLater(function() {
                layout.layoutLocked=true
                mainBoard.probeTransferOrder("newqso,logbook")
                contestLayout.probeTransferOrder("contest,score")
                const url=window.probeLocalFileUrl(what.slice(2).join(":"))
                setupDialog.saveSettingsTransfer(url)
                const result=decolog.previewSettingsFile(url)
                console.warn("PROBE contest layout active=" + layout.contestModeOn + " exported=" + !!result.fingerprint + " error=" + (result.error || ""))
            })
        }
        else if (what[0] === "settingslogbookflushprobe" && bulkTestProbeAllowed) {
            if (what[1] === "detached") window.detachPanel("logbook")
            Qt.callLater(function() {
                const container = what[1] === "detached" ? window.panelWindowFor("logbook") : window.panelItem("logbook")
                const panel = container ? (what[1] === "detached" ? container.loadedPanelForProbe : container.item) : null
                if (!panel) { console.warn("PROBE logbook transfer missing panel"); return }
                panel.probeImmediateTransferPreferences()
                const url = window.probeLocalFileUrl(what.slice(2).join(":"))
                setupDialog.saveSettingsTransfer(url)
                const result = decolog.previewSettingsFile(url)
                console.warn("PROBE logbook transfer detached=" + (what[1] === "detached") + " exported=" + !!result.fingerprint)
            })
        }
        else if (what[0] === "settingsduallogflushprobe" && bulkTestProbeAllowed) {
            popWindow.active = true
            Qt.callLater(function() {
                const entry = window.panelItem("logbook"), docked = entry ? entry.item : null, popped = popWindow.item
                if (!docked || !popped) { console.warn("PROBE dual log transfer missing panel"); return }
                const swap = what[1] === "swap"
                const first = swap ? popped : docked, second = swap ? docked : popped
                first.probeTransferHiddenAndFilter(); second.probeTransferWidths()
                const url = window.probeLocalFileUrl(what.slice(2).join(":"))
                setupDialog.saveSettingsTransfer(url)
                const result = decolog.previewSettingsFile(url)
                console.warn("PROBE dual log transfer swap=" + swap + " exported=" + !!result.fingerprint)
            })
        }
        else if (what[0] === "settingsduallogreadprobe" && bulkTestProbeAllowed) {
            Qt.callLater(function() {
                const entry = window.panelItem("logbook"), panel = entry ? entry.item : null
                if (!panel) { console.warn("PROBE dual log read missing panel"); return }
                const saved = panel.savedFilters["Recent"]
                console.warn("PROBE dual log read hidden=" + panel.hiddenColumns + " widths=" + panel.columnWidths
                             + " filter=" + (saved ? saved.text : "missing"))
            })
        }
        else if (what[0] === "settingsqueueflushprobe" && bulkTestProbeAllowed) {
            Qt.callLater(function() {
                const container = window.panelItem("newqso"), panel = container ? container.item : null
                if (!panel) { console.warn("PROBE queue transfer missing panel"); return }
                const shown = what[1] === "shown"
                panel.probeQueueTransferVisibility(shown)
                const url = window.probeLocalFileUrl(what.slice(2).join(":"))
                setupDialog.saveSettingsTransfer(url)
                const result = decolog.previewSettingsFile(url)
                console.warn("PROBE queue transfer shown=" + shown + " exported=" + !!result.fingerprint)
            })
        }
        else if (what[0] === "settingsballoonflushprobe" && bulkTestProbeAllowed) {
            Qt.callLater(function() {
                const container = window.panelItem("newqso"), panel = container ? container.item : null
                if (!panel) { console.warn("PROBE balloon transfer missing panel"); return }
                const second = what[1] === "second"
                panel.probeIncomingPositionTransfer(second)
                const url = window.probeLocalFileUrl(what.slice(2).join(":"))
                setupDialog.saveSettingsTransfer(url)
                const result = decolog.previewSettingsFile(url)
                console.warn("PROBE balloon transfer second=" + second + " exported=" + !!result.fingerprint)
            })
        }
        else if (what[0] === "settingsballoonrecoveryprobe" && bulkTestProbeAllowed) {
            Qt.callLater(function() {
                const container = window.panelItem("newqso"), panel = container ? container.item : null
                if (!panel) { console.warn("PROBE balloon recovery missing panel"); return }
                panel.balloonIncoming = {call:"K1TEST", grid:"FN31", status:"logged", message:"LoggedADIF",
                                         freq:"14.074", mode:"FT8", rstSent:"-10", rstRcvd:"-09", time:"12:00"}
                Qt.callLater(function() {
                    const balloon = panel.incomingBalloonWindow
                    let inside = false
                    for (const s of Qt.application.screens)
                        if (balloon.x >= s.virtualX && balloon.y >= s.virtualY && balloon.x + balloon.width <= s.virtualX + s.width
                                && balloon.y + balloon.height <= s.virtualY + s.height) inside = true
                    console.warn("PROBE balloon recovery visible=" + panel.incomingBalloonWindow.visible
                                 + " savedX=" + panel.incomingBalloonPosition.screenX
                                 + " x=" + Math.round(panel.incomingBalloonWindow.x) + " y=" + Math.round(panel.incomingBalloonWindow.y)
                                 + " inside=" + inside)
                })
            })
        }
        else if (what[0] === "settingsballoonudprecoveryprobe" && bulkTestProbeAllowed) { balloonUdpRecoveryProbe.start() }
        else if (what[0] === "settingscountryexceptionsprobe" && bulkTestProbeAllowed) {
            Qt.callLater(function() {
                const added=decolog.dxccZoneSuggestion("K1TEST",0), conflict=decolog.dxccZoneSuggestion("VP0SG",0)
                console.warn("PROBE country exceptions added=" + (added.dxcc || 0) + " conflict=" + (conflict.dxcc || 0))
            })
        }
        else if (what[0] === "settingsawardrulesprobe" && bulkTestProbeAllowed) {
            awardRulesTransferProbe.start()
        }
        else if (what[0] === "settingsscpprobe" && bulkTestProbeAllowed) {
            scpTransferProbe.start()
        }
        else if (what[0] === "settingscalllistsprobe" && bulkTestProbeAllowed) {
            callListsTransferProbe.start()
        }
        else if (what[0] === "settingscardprobe" && bulkTestProbeAllowed) {
            Qt.callLater(function() {
                const fields = decolog.cards.cardFields
                console.warn("PROBE card width=" + decolog.cards.cardSize.width + " height=" + decolog.cards.cardSize.height
                             + " text=" + (fields.length ? fields[0].text : ""))
            })
        }
        else if (what[0] === "settingsclubctyprobe" && bulkTestProbeAllowed) {
            clubCtyTransferProbe.start()
        }
        else if (what[0] === "settingsctydatprobe" && bulkTestProbeAllowed) {
            Qt.callLater(function() {
                const suggestion=decolog.dxccZoneSuggestion("AA0BY", 0)
                console.warn("PROBE cty dat dxcc=" + (suggestion.dxcc || 0) + " cq=" + (suggestion.cqZone || 0)
                             + " itu=" + (suggestion.ituZone || 0))
            })
        }
        else if (what[0] === "settingsawardflushprobe" && bulkTestProbeAllowed) {
            Qt.callLater(function() {
                awardsDialog.probeImmediateTransferSort(what[1])
                const url = window.probeLocalFileUrl(what.slice(2).join(":"))
                setupDialog.saveSettingsTransfer(url)
                const result = decolog.previewSettingsFile(url)
                console.warn("PROBE award transfer order=" + what[1] + " exported=" + !!result.fingerprint)
            })
        }
        else if (what[0] === "settingspanelsflushprobe" && bulkTestProbeAllowed) {
            window.showPanel("bandmap"); window.showPanel("decodium"); window.showPanel("cw")
            Qt.callLater(function() {
                const bandmap = window.panelItem("bandmap"), dec = window.panelItem("decodium"), cw = window.panelItem("cw")
                if (!bandmap || !bandmap.item || !dec || !dec.item || !cw || !cw.item) {
                    console.warn("PROBE panels transfer missing panel"); return
                }
                const second = what[1] === "second"
                bandmap.item.probeImmediateTransferPreferences(second)
                dec.item.probeImmediateTransferPreferences(second)
                cw.item.probeImmediateTransferPreferences(second)
                awardsDialog.probeImmediateTransferPlanner(second)
                const url = window.probeLocalFileUrl(what.slice(2).join(":"))
                setupDialog.saveSettingsTransfer(url)
                const result = decolog.previewSettingsFile(url)
                console.warn("PROBE panels transfer second=" + second + " exported=" + !!result.fingerprint)
            })
        }
        else if (what[0] === "settingscontestflushprobe" && bulkTestProbeAllowed) {
            window.openContestDesk(); contestLayout.setShown("mults", true)
            Qt.callLater(function() {
                const entry = contestLayout.panelFor("contest"), mults = contestLayout.panelFor("mults"), cluster = contestLayout.panelFor("cluster")
                if (!entry || !entry.item || !mults || !mults.item || !cluster || !cluster.item) {
                    console.warn("PROBE contest preferences missing panel"); return
                }
                const second = what[1] === "second"
                entry.item.probeImmediateTransferPreferences(second)
                mults.item.probeImmediateTransferPreferences(second)
                cluster.item.probeImmediateTransferPreferences(second)
                const url = window.probeLocalFileUrl(what.slice(2).join(":"))
                setupDialog.saveSettingsTransfer(url)
                const result = decolog.previewSettingsFile(url)
                console.warn("PROBE contest preferences second=" + second + " exported=" + !!result.fingerprint)
            })
        }
        else if (what[0] === "settingsclusterflushprobe" && bulkTestProbeAllowed) {
            window.openCluster(0)
            Qt.callLater(function() {
                if (!clusterWindow.item) { console.warn("PROBE cluster preferences missing window"); return }
                const second = what[1] === "second"
                clusterWindow.item.probeImmediateTransferPreferences(second)
                const url = window.probeLocalFileUrl(what.slice(2).join(":"))
                setupDialog.saveSettingsTransfer(url)
                const result = decolog.previewSettingsFile(url)
                console.warn("PROBE cluster preferences second=" + second + " exported=" + !!result.fingerprint)
            })
        }
        else if (what[0] === "settingsdualclusterflushprobe" && bulkTestProbeAllowed) {
            window.openContestDesk(); window.openCluster(0)
            Qt.callLater(function() {
                const panel = contestLayout.panelFor("cluster"), separate = clusterWindow.item
                if (!panel || !panel.item || !separate) { console.warn("PROBE dual cluster missing panel"); return }
                const swap = what[1] === "swap"
                if (swap) { panel.item.probeImmediateTransferPreferences(true); separate.probeImmediateTransferPreferences(false) }
                else { separate.probeImmediateTransferPreferences(false); panel.item.probeImmediateTransferPreferences(true) }
                const url = window.probeLocalFileUrl(what.slice(2).join(":"))
                setupDialog.saveSettingsTransfer(url)
                const result = decolog.previewSettingsFile(url)
                console.warn("PROBE dual cluster swap=" + swap + " exported=" + !!result.fingerprint)
            })
        }
        else if (what[0] === "settingsdualpanelsflushprobe" && bulkTestProbeAllowed) {
            window.showPanel("bandmap"); window.showPanel("decodium"); window.showPanel("cw"); window.showPanel("map")
            Qt.callLater(function() {
                window.openContestDesk()
                contestLayout.setShown("bandmap", true); contestLayout.setShown("decodium", true); contestLayout.setShown("cw", true); contestLayout.setShown("map", true)
                Qt.callLater(function() {
                    const keys = ["bandmap", "decodium", "cw", "map"], swap = what[1] === "swap"
                    for (const key of keys) {
                        const a = mainBoard.panelFor(key), b = contestLayout.panelFor(key)
                        if (!a || !a.item || !b || !b.item) { console.warn("PROBE dual panels missing " + key); return }
                        const first = swap ? b.item : a.item, second = swap ? a.item : b.item
                        first.probeImmediateTransferPreferences(false); second.probeImmediateTransferPreferences(true)
                    }
                    const url = window.probeLocalFileUrl(what.slice(2).join(":"))
                    setupDialog.saveSettingsTransfer(url)
                    const result = decolog.previewSettingsFile(url)
                    console.warn("PROBE dual panels swap=" + swap + " exported=" + !!result.fingerprint)
                })
            })
        }
        else if (what[0] === "settingsgeometryflushprobe" && bulkTestProbeAllowed) {
            window.showPanel("map"); window.detachPanel("logbook"); window.openCluster(0); window.openRotor()
            Qt.callLater(function() {
                const panel = window.panelItem("map"), detached = window.panelWindowFor("logbook")
                if (!panel || !panel.item || !detached || !clusterWindow.item || !rotorWindow.item) { console.warn("PROBE geometry transfer missing panel"); return }
                const second = what[1] === "second"
                panel.item.nightOpacity = second ? 0.6 : 0.2
                detached.width = second ? 860 : 700
                detached.height = second ? 640 : 500
                clusterWindow.item.width = second ? 1120 : 920
                rotorWindow.item.width = second ? 1100 : 1000
                rotorWindow.item.nightMode = second
                const url = window.probeLocalFileUrl(what.slice(2).join(":"))
                setupDialog.saveSettingsTransfer(url)
                const result = decolog.previewSettingsFile(url)
                console.warn("PROBE geometry transfer second=" + second + " width=" + detached.width + " height=" + detached.height + " exported=" + !!result.fingerprint)
            })
        }
        else if (what[0] === "settingswindowsflushprobe" && bulkTestProbeAllowed) {
            statsWindow.active = true; cardsWindow.active = true; chatWindow.active = true; popWindow.active = true; contestWindow.active = true
            Qt.callLater(function() {
                const windows = [statsWindow.item, cardsWindow.item, chatWindow.item, popWindow.item, contestWindow.item]
                if (windows.some(w => !w)) { console.warn("PROBE windows transfer missing window"); return }
                const second = what[1] === "second", width = second ? 1100 : 1000
                for (const w of windows) w.width = width
                const url = window.probeLocalFileUrl(what.slice(2).join(":"))
                setupDialog.saveSettingsTransfer(url)
                const result = decolog.previewSettingsFile(url)
                console.warn("PROBE windows transfer second=" + second + " width=" + width + " exported=" + !!result.fingerprint)
            })
        }
        else if (what[0] === "settingswindowrecoveryprobe" && bulkTestProbeAllowed) {
            Qt.callLater(() => console.warn("PROBE window recovery visible=" + windowOnScreen.isVisibleSomewhere()
                                           + " x=" + Math.round(window.x) + " y=" + Math.round(window.y)))
        }
        else if (what[0] === "voicetransferreviewprobe" && bulkTestProbeAllowed) { window.showPanel("dvk"); voiceTransferReviewProbe.start() }
        else if (what[0] === "settingsmatchprobe" && bulkTestProbeAllowed) { setupDialog.page=0; setupDialog.open(); Qt.callLater(() => setupDialog.probeSettingsMatch(window.probeLocalFileUrl(what.slice(2).join(":")),what[1] === "choose",what[1] === "show")) }
        else if (what[0] === "settingsmatchpagesprobe" && bulkTestProbeAllowed) { setupDialog.page=0; setupDialog.open(); Qt.callLater(() => setupDialog.probeSettingsMatchPages()) }
        else if (what[0] === "settingsn1mmreviewprobe" && bulkTestProbeAllowed) { setupDialog.page=2; setupDialog.open(); Qt.callLater(() => setupDialog.probeImportedN1mmPort()) }
        else if (what[0] === "settingsapireviewprobe" && bulkTestProbeAllowed) { setupDialog.page=2; setupDialog.open(); Qt.callLater(() => setupDialog.probeImportedApiPort()) }
        else if (what[0] === "settingsudpreviewprobe" && bulkTestProbeAllowed) { setupDialog.page=2; setupDialog.open(); Qt.callLater(() => setupDialog.probeImportedUdpSettings()) }
        else if (what[0] === "settingslinksreviewprobe" && bulkTestProbeAllowed) { setupDialog.page=2; setupDialog.open(); Qt.callLater(() => setupDialog.probeImportedInterAppLinks()) }
        else if (what[0] === "settingslinksdiscardprobe" && bulkTestProbeAllowed) { setupDialog.page=2; setupDialog.open(); Qt.callLater(() => setupDialog.probeDiscardImportedInterAppLink()) }
        else if (what[0] === "settingsnetworkdiscardprobe" && bulkTestProbeAllowed) { setupDialog.page=2; setupDialog.open(); Qt.callLater(() => setupDialog.probeDiscardImportedNetwork()) }
        else if (what[0] === "settingsnetworkapplyprobe" && bulkTestProbeAllowed) { setupDialog.page=2; setupDialog.open(); Qt.callLater(() => setupDialog.probeApplyImportedNetwork()) }
        else if (what[0] === "settingsnetworkpartialprobe" && bulkTestProbeAllowed) { setupDialog.page=2; setupDialog.open(); Qt.callLater(() => setupDialog.probePartialImportedNetwork()) }
        else if (what[0] === "settingsnetworkrestartprobe" && bulkTestProbeAllowed) { setupDialog.page=2; setupDialog.open(); Qt.callLater(() => setupDialog.probeRestartedNetwork()) }
        else if (what[0] === "settingsscopeprobe" && bulkTestProbeAllowed) { setupDialog.page=0; setupDialog.open(); Qt.callLater(() => setupDialog.probeSettingsScope()) }
        else if (what[0] === "settingspendingprobe" && bulkTestProbeAllowed) { setupDialog.page=0; setupDialog.open(); Qt.callLater(() => setupDialog.probePendingSettingsReview(what[1] === "cancel")) }
        else if (what[0] === "radioprofilerecoveryprobe" && bulkTestProbeAllowed) { setupDialog.page=6; setupDialog.open(); Qt.callLater(() => setupDialog.probeRadioProfileRecovery(what[1] === "use")) }
        else if (what[0] === "credentialtransfercontrolsprobe" && bulkTestProbeAllowed) { setupDialog.page=0; setupDialog.open(); Qt.callLater(() => setupDialog.probeProtectedCredentialControls()) }
        else if (what[0] === "settingsexportguardprobe" && bulkTestProbeAllowed) { setupDialog.page=0; setupDialog.open(); Qt.callLater(() => setupDialog.probeSettingsExportProtection(window.probeLocalFileUrl(decolog.databasePath), window.probeLocalFileUrl(what.slice(1).join(":")), window.probeLocalFileUrl(what.slice(1).join(":") + ".alias"), window.probeLocalFileUrl(decolog.databasePath + "-wal"))) }
        else if (what[0] === "settingslibraryguardprobe" && bulkTestProbeAllowed) { setupDialog.page=0; setupDialog.open(); Qt.callLater(() => setupDialog.probeSettingsExportProtection(window.probeLocalFileUrl(what.slice(1).join(":")), window.probeLocalFileUrl(what.slice(1).join(":") + ".json"), window.probeLocalFileUrl(what.slice(1).join(":") + ".alias"), window.probeLocalFileUrl(what.slice(1).join(":") + "-wal"))) }
        else if (what[0] === "settingscancelprobe" && bulkTestProbeAllowed) { setupDialog.page=0; setupDialog.open(); Qt.callLater(() => setupDialog.probeSettingsCancel(window.probeLocalFileUrl(what.slice(1).join(":")))) }
        else if (what[0] === "setupscrollprobe") { setupDialog.open(); Qt.callLater(() => setupDialog.probePageScrollReset()) }
        else if (what[0] === "setup") { setupDialog.page = parseInt(what[1] || "3"); setupDialog.open(); if (what[2] === "end") Qt.callLater(setupDialog.scrollToBottom); else if (what[2]) { const y = parseInt(what[2]); Qt.callLater(() => setupDialog.scrollTo(y)) } }
        else if (what[0] === "menu") window.panelItem("logbook").showMenu(what[1])
        // «editcall»: il log in primo piano e il nominativo della prima riga aperto alla correzione.
        else if (what[0] === "editcall") {
            mainBoard.raiseKey("logbook")
            Qt.callLater(() => window.panelItem("logbook").showMenu("editcall"))
        }
        else if (what[0] === "select") window.panelItem("logbook").showSelection(what[1], what[2])
        // Lavori di manutenzione, utili anche da riga di comando.
        else if (what[0] === "combo") { window.showPanel("cw"); comboTimer.start() }
        // Le macro CW da scrivere: "cwmacros" tutte, "cwmacros:0" solo F1.
        else if (what[0] === "cwmacros") { window.showPanel("cw"); cwMacrosTimer.start() }
        else if (what[0] === "cwkeys") { window.showPanel("cw"); cwKeysTimer.start() }
        else if (what[0] === "combo2") { newQsoDialog.open(); combo2Timer.start() }
        else if (what[0] === "cwsend") { window.showPanel("cw"); cwSendTimer.start() }
        else if (what[0] === "radioprobe") { window.panelItem("tabs").setTab(3); decolog.rig.probeRadio() }
        // Il VFO della barra: "tune:14.074" o "tune:14.074:FT8"; "modes" apre
        // l'elenco dei modi, per guardarlo.
        else if (what[0] === "tune") { window.panelItem("tabs").setTab(3)
                                      tuneTimer.mhz = parseFloat(what[1]); tuneTimer.mode = what[2] || ""
                                      tuneTimer.start() }
        else if (what[0] === "modes") topBar.openModeMenu()
        // "newqsy:40m:CW": nel Nuovo QSO si sceglie banda (e modo), come dalla
        // tendina; la radio deve andarci.
        else if (what[0] === "newqsy") newQsyTimer.start()
        else if (what[0] === "repair") decolog.repairImportedFieldsAsync()
        else if (what[0] === "fillall") decolog.completeMissingFromCallbook()
        else if (what[0] === "maintenance") {
            maintenanceAfterRepair.logPath = decolog.databasePath
            if (decolog.repairImportedFieldsAsync())
                maintenanceAfterRepair.start()
        }
        else if (what[0] === "tab") window.panelItem("tabs").setTab(parseInt(what[1]))
        // «editfield:id:colonna:valore»: corregge una cella del log come farebbe F2, e lo scrive nei registri.
        else if (what[0] === "editfield")
            console.log("editfield ->", JSON.stringify(decolog.editQsoField(parseInt(what[1]), what[2], what.slice(3).join(":"))))
        // «spotdialog[:nominativo:kHz:commento]»: il riquadro per segnalare una stazione al cluster.
        else if (what[0] === "spotdialog") spotDialog.openFor(what[1] || "", what[2] || "", what[3] || "")
        // «exportperiod[:dal:al]»: il riquadro per esportare un periodo, con date ISO se date.
        else if (what[0] === "exportperiod")
            exportPeriodDialog.openDialog(what[1] ? decolog.showDate(what[1]) : "", what[2] ? decolog.showDate(what[2]) : "")
        // La scelta del periodo per lo scarico LoTW, aperta per guardarla.
        else if (what[0] === "lotwperiod") { window.panelItem("tabs").setTab(2); lotwPeriodTimer.start() }
        // La previsione verso un locatore, con VOACAP se c'e'.
        else if (what[0] === "forecast") forecastTimer.start()
        // Per le prove: il recupero dal log di Decodium, degli ultimi N giorni (0 = tutto).
        else if (what[0] === "recover") decolog.recoverFromDecodium(parseInt(what[1] || "0"))
        else if (what[0] === "pop") popWindow.active = true
        // Un riquadro d'avviso DX, per vederlo.
        else if (what[0] === "toast") { dxToast.show("NEW DXCC", "3Y0J 14025.0 CW Bouvet · New DXCC", "3Y0J|20m|CW"); dxToast.show("NEW IOTA", "IH9R 7012.0 CW Italy · IOTA AF-018", "IH9R|40m|CW") }
        // L'orologio mondiale aperto, con la citta' scelta se c'e'.
        else if (what[0] === "worldclock") { if (what[1]) decolog.worldClock.selected = what[1]; worldClockWindow.open() }
        else if (what[0] === "panels") { if (what[1]) { const how = what.slice(2); for (let i = 0; i < how.length; ++i) { if (what[1] === "close") window.closePanel(how[i]); else if (what[1] === "detach") window.detachPanel(how[i]); else if (what[1] === "show") window.showPanel(how[i]); else if (what[1] === "attach") window.attachPanel(how[i]) } } else panelsPopup.openFrom(null) }
        // "cluster:spot:14025.1:3Y0J:CW" mette una riga come se venisse da un
        // nodo e ci fa sopra il doppio clic: serve a guardare se la radio ci va.
        // La previsione verso un locatore, nella scheda Propagazione.
        else if (what[0] === "pathforecast") { if (what[2] === "detach") window.detachPanel("tabs"); window.panelItem("tabs").setTab(5); decolog.lookupCall = what[1] || "JA1ABC" }
        // La chat, con qualche messaggio finto.
        else if (what[0] === "chat") {
            decolog.chat.injectLine("Welcome to the ON4KST chat")
            decolog.chat.injectLine("1230Z IK1ABC Mario> QRV 144.300 JN45 any sked?")
            decolog.chat.injectLine("1231Z DL1XX Hans> (IU8LMC) pse 144.310 in 5 min")
            decolog.chat.injectLine("1232Z OK1YY Jan> EME tonight 432.050")
            window.openChat()
        }
        // La band map aperta, con una manciata di spot su 20 m.
        else if (what[0] === "dxcalendar") { window.showPanel("dxcalendar"); if (what[1] === "detach") window.detachPanel("dxcalendar") }
        else if (what[0] === "bandmap") {
            window.showPanel("bandmap")
            const now = new Date()
            const hhmm = ("0" + now.getUTCHours()).slice(-2) + ("0" + now.getUTCMinutes()).slice(-2)
            const lines = [["14005.0", "3Y0J", "CW"], ["14012.5", "JA1ABC", "CW"], ["14013.1", "VK9XX", "CW"],
                           ["14013.4", "K1ABC", "CW"], ["14025.0", "ZL1AA", "CW"], ["14074.0", "FT8WW", "FT8"],
                           ["14195.0", "VP8ABC", "SSB"], ["14205.0", "IH9R", "SSB IOTA AF-018"], ["14244.0", "W1AW", "SSB"],
                           ["14290.0", "PY2XX", "SSB"]]
            for (let i = 0; i < lines.length; ++i)
                decolog.cluster.injectLine("DX de IK0TEST:  " + lines[i][0] + "  " + lines[i][1] + "  " + lines[i][2] + "  " + hhmm + "Z")
        }
        else if (what[0] === "cluster" && what[1] === "spot") {
            const now = new Date()
            const hhmm = ("0" + now.getUTCHours()).slice(-2) + ("0" + now.getUTCMinutes()).slice(-2)
            decolog.cluster.injectLine("DX de IK0TEST:  " + what[2] + "  " + what[3]
                                       + "  " + (what[4] || "CW") + " 18 dB  " + hhmm + "Z")
            clusterTuneTimer.start()
        }
        // «cluster check»: la scheda Fonti con tre fonti spente — un nodo vero, una
        // porta chiusa, un nome che non esiste — e il controllo lanciato su ognuna.
        else if (what[0] === "cluster" && what[1] === "check") {
            const c = decolog.cluster
            c.addSource({ name: "IQ8DO Caserta", type: "cluster", host: "iq8do.aricaserta.it", port: 7300, enabled: false })
            c.addSource({ name: "Nodo spento", type: "cluster", host: "127.0.0.1", port: 9, enabled: false })
            c.addSource({ name: "Nome sbagliato", type: "cluster", host: "nonexistent.invalid", port: 7300, enabled: false })
            openCluster(1)
            c.sources.forEach(s => c.checkSource(s.id))
        }
        else if (what[0] === "cluster") openCluster(parseInt(what[1] || "0"))
        else if (what[0] === "logs") logsDialog.openDialog()
        else if (what[0] === "qslimport") qslImportDialog.open()
        else if (what[0] === "qslreportprobe" && bulkTestProbeAllowed) { qslImportDialog.open(); Qt.callLater(() => qslImportDialog.probeLotwReport(window.probeLocalFileUrl(what.slice(1).join(":")), window.probeLocalFileUrl(decolog.databasePath))) }
        else if (what[0] === "qslimportambiguousprobe") { qslImportDialog.open(); Qt.callLater(() => qslImportDialog.probeAmbiguous()) }
        // Il pannello Decodium; "decodium demo" ci mette qualche decodifica finta.
        // Le finestre vere di Decodium: "decwin" apre Full Spectrum e Signal RX.
        else if (what[0] === "decwin") {
            window.showPanel("decfull")
            window.showPanel("decsig")
        }
        else if (what[0] === "decodium") {
            window.showPanel("decodium")
            if (what[1] === "demo") decolog.decodium.demo()
            if (what[1] === "menu") { decolog.decodium.demo(); Qt.callLater(() => window.panelItem("decodium").showMenu("row")) }
            // Largo: i due elenchi uno accanto all'altro.
            if (what[1] === "wide") {
                decolog.decodium.demo()
                mainBoard.saveGeometry("decodium", { x: mainBoard.width * 0.21, y: 0, w: mainBoard.width * 0.57, h: mainBoard.height * 0.45 })
            }
        }
        // Il monitor del traffico; "traffic demo" ci fa passare qualche riga finta.
        else if (what[0] === "traffic") {
            trafficWindow.open()
            if (what[1] === "demo") decolog.traffic.demo()
        }
        // La ricerca in alto (Ctrl+F): con poco posto si apre sotto la lente.
        else if (what[0] === "search") {
            if (what[1]) decolog.qsoModel.filterText = what[1]
            Qt.callLater(window.focusSearch)
        }
        else if (what[0] === "activation") { activationDialog.openDialog(what[1] || ""); if (what[2] === "choose") Qt.callLater(activationDialog.chooseContest) }
        else if (what[0] === "modes") window.panelItem("newqso").showModes()
        // Per le prove: le schede audio come le vede la scelta del decoder e del DVK.
        else if (what[0] === "audioprobe")
            console.warn("PROBE audio in=" + JSON.stringify(decolog.rig.audioInputDevices.map(d => d.label))
                         + " index=" + decolog.rig.audioInputIndex + " saved=" + decolog.rig.audioInput
                         + " | dvk out=" + JSON.stringify(decolog.dvk.outputDevices.map(d => d.label))
                         + " index=" + decolog.dvk.outputIndex)
        else if (what[0] === "rstprobe")
            console.warn("PROBE rst " + window.panelItem("newqso").probeReports(["SSB", "CW", "FT8", "RTTY", "FT4", "SSB"]))
        // Per le prove: apre tutte le finestre due volte di fila. Due volte
        // perche' il guaio da cercare e' proprio quello — la finestra che si
        // sdoppia invece di venire in primo piano.
        else if (what[0] === "windows") {
            for (let round = 0; round < 2; ++round) {
                openStats()
                openCluster(0)
                openCards()
                openContest()
                openRotor()
                popWindow.active = true
                window.detachPanel("callinfo")
                window.detachPanel("ft2")
                window.detachPanel("map")
            }
        }
        else if (what[0] === "lock") layout.layoutLocked = what[1] !== "off"
        else if (what[0] === "layoutmenu") layoutMenu.openAt(what[1] || "logbook", 420, 300)
        // "lookup:JA1ZZZ": la scheda del nominativo, con la griglia banda x modo.
        else if (what[0] === "lookup") { if (what[2] === "detach") window.detachPanel("callinfo"); else window.showPanel("callinfo"); decolog.lookupCall = what[1] || "" }
        else if (what[0] === "multirouteprobe" && routingTestOverride && /^\d+$/.test(what[1] || "") && /^\d+$/.test(what[2] || "")) {
            decolog.so2r.address="127.0.0.1:"+what[1]; decolog.so2r.enabled=true
            decolog.so2r.rotor2Host="127.0.0.1"; decolog.so2r.rotor2Port=Number(what[2]); decolog.so2r.rotor2Enabled=true
            decolog.cluster.setBandRadioRoute("2m", what[4] === "follow-default" ? 0 : Number(what[3]))
            multiRouteProbe.scenario = what[4] || "connected"
            if (multiRouteProbe.autoRotor || multiRouteProbe.testFollow) {
                const id = decolog.stationProfiles.save({name: "Fixture", stationCallsign: "9H1SR", myGridsquare: "JM75FV"})
                decolog.stationProfiles.activeProfileId = id
                if (multiRouteProbe.scenario !== "follow-legacy")
                    decolog.cluster.setBandRotorRoute("2m", 2)
                decolog.cluster.autoPointRotor = multiRouteProbe.autoRotor
            }
            multiRouteProbe.start()
        }
        else if (what[0] === "routeconfigprobe" && routingTestOverride) { setupDialog.page=6; setupDialog.open(); routeConfigProbe.start() }
        else if (what[0] === "routeconfigviewprobe" && routingTestOverride) {
            console.warn("PROBE routeconfig persisted radio="+decolog.cluster.bandRadioRoutes["2m"]+" rotor="+decolog.cluster.bandRotorRoutes["2m"]+" offset="+decolog.so2r.rotor2Offsets["2m"])
        }
        else if (what[0] === "about") aboutDialog.open()
        else if (what[0] === "update") updateDialog.open()
        // Il ripristino: "restore" apre la finestra, "restore:<file>" lo fa
        // davvero (il programma riparte), per le prove da riga di comando.
        else if (what[0] === "restore") {
            if (what.length > 1) decolog.restoreBackup(what.slice(1).join(":"))
            else restoreDialog.openDialog()
        }
        else if (what[0] === "updatecheck") { window.panelItem("tabs").setTab(3); decolog.updates.checkNow() }
        else if (what[0] === "updateget") { decolog.updates.checkNow(); updateGetTimer.start() }
        else if (what[0] === "mainmenu") topBar.openMainMenu()
        // Per le prove: in gara un pannello spostato sulla lavagna di dx, dy.
        else if (what[0] === "contestmove") {
            window.openContestDesk()
            boardProbe.args = what
            boardProbe.start()
        }
        // Per le prove, col mouse vero: un clic sulla ✕ o su ⤢ di un pannello
        // della lavagna, un trascinamento per la testata, o la ✕ di un pannello
        // staccato. Dice poi cosa e' successo.
        else if (what[0] === "dialogclose") {
            aboutDialog.open()
            pointerProbe.args = what
            pointerProbe.step = 0
            pointerProbe.start()
        }
        else if (what[0] === "setupmenu") Qt.callLater(topBar.openSetupMenu)
        // Per le prove, col mouse vero: in gara, un clic su una riga di Pannelli.
        else if (what[0] === "panelsclick") {
            window.openContestDesk()
            panelsPopup.openFrom(null)
            pointerProbe.args = what
            pointerProbe.step = 0
            pointerProbe.start()
        }
        // Per le prove col mouse vero: nel log (normal o in gara) un clic su
        // una banda nei filtri, o su una colonna nel menu Colonne.
        // Per le prove: in gara, l'inserimento veloce cambia banda e poi modo,
        // come dal menu; la radio deve andare dove si e' scelto.
        else if (what[0] === "qsyprobe") {
            window.openContestDesk()
            qsyProbe.start()
        }
        else if (what[0] === "clustermove" || what[0] === "clustercols" || what[0] === "clusterresize") {
            window.openContestDesk()
            pointerProbe.args = what
            pointerProbe.step = 0
            pointerProbe.start()
        }
        else if (what[0] === "bulkcheck") {
            if (!bulkTestProbeAllowed) {
                console.warn("PROBE bulkcheck denied: isolated test root required")
                Qt.callLater(function() { Qt.quit() })
            } else {
                pointerProbe.args = what
                pointerProbe.step = 0
                pointerProbe.start()
            }
        }
        else if (what[0] === "journeyclick") {
            pointerProbe.args = what
            pointerProbe.step = 0
            pointerProbe.start()
        }
        else if (what[0] === "headerclick") {
            pointerProbe.args = what
            pointerProbe.step = 0
            pointerProbe.start()
        }
        else if (what[0] === "headermove") {
            if (what[1] === "board")
                window.openContestDesk()
            pointerProbe.args = what
            pointerProbe.step = 0
            pointerProbe.start()
        }
        else if (what[0] === "headerresize") {
            pointerProbe.args = what
            pointerProbe.step = 0
            pointerProbe.start()
        }
        else if (what[0] === "logprobe") {
            if (what[1] === "board")
                window.openContestDesk()
            pointerProbe.args = what
            pointerProbe.step = 0
            pointerProbe.start()
        }
        else if (what[0] === "mainclick") {
            pointerProbe.args = what
            pointerProbe.step = 0
            pointerProbe.start()
        }
        else if (what[0] === "mboardclick" || what[0] === "mboarddrag" || what[0] === "mboardresize") {
            window.exitContestMode()
            pointerProbe.useMain = true
            pointerProbe.args = [what[0].slice(1)].concat(what.slice(1))
            pointerProbe.step = 0
            pointerProbe.start()
        }
        else if (what[0] === "boardclick" || what[0] === "boarddrag" || what[0] === "boardresize" || what[0] === "floatclose") {
            window.openContestDesk()
            if (what[0] === "floatclose")
                contestLayout.setFloating(what[1], true)
            pointerProbe.args = what
            pointerProbe.step = 0
            pointerProbe.start()
        }
        // Per le prove: in gara un pannello staccato in una finestra sua.
        else if (what[0] === "contestfloat") {
            window.openContestDesk()
            for (let i = 1; i < what.length; ++i)
                contestLayout.setFloating(what[i], true)
        }
        // Per le prove: in gara si chiude e si riapre un pannello, come dal menu.
        else if (what[0] === "contesttoggle") {
            window.openContestDesk()
            for (let i = 1; i < what.length; ++i)
                window.deskDo("toggle", what[i])
        }
        // Per le prove: il menu Contest Mode, dentro o fuori dalla modalita'.
        else if (what[0] === "contestmenu") {
            if (what[1] === "on")
                window.openContestDesk()
            Qt.callLater(topBar.openContestMenu)
        }
        else if (what[0] === "stats") { openStats(); if (what[1] === "awards" && statsWindow.item) statsWindow.item.page = 1 }
        else if (what[0] === "activityreportprobe") { openStats(); activityReportProbe.start() }
        else if (what[0] === "activityreplacementprobe") { openStats(); activityReplacementProbe.start() }
        else if (what[0] === "activitydaysprobe") { openStats(); activityReportProbe.start() }
        else if (what[0] === "activitypowerprobe") { openStats(); activityReportProbe.start() }
        else if (what[0] === "activitypowerloadprobe") { openStats(); activityReportProbe.start() }
        else if (what[0] === "activityutcprobe") { openStats(); activityReportProbe.start() }
        else if (what[0] === "activitydxccprobe") { openStats(); activityReportProbe.start() }
        else if (what[0] === "activitydxcccountprobe") { openStats(); activityReportProbe.start() }
        else if (what[0] === "activitymodeprobe") { openStats(); activityReportProbe.start() }
        else if (what[0] === "activitymodealiasprobe") { openStats(); activityReportProbe.start() }
        else if (what[0] === "ocralertprobe") ocrAlertProbe.start()
        else if (what[0] === "importsnapshotprobe" || what[0] === "importoriginalertprobe" || what[0] === "importsameconnectionprobe" || what[0] === "importcancelprobe" || what[0] === "importcancelbusyprobe" || what[0] === "importlongprobe" || what[0] === "importerrorprobe" || what[0] === "importkeepdupprobe" || what[0] === "importskipdupprobe") importSnapshotProbe.start()
        else if (what[0] === "confirmationreportprobe") { openStats(); activityReportProbe.start() }
        else if (what[0] === "clubreportprobe") { openStats(); activityReportProbe.start() }
        else if (what[0] === "customreportprobe") { openStats(); activityReportProbe.start() }
        else if (what[0] === "customrestoreprobe") { openStats(); activityReportProbe.start() }
        else if (what[0] === "namedreportprobe" || what[0] === "namedrestoreprobe") { openStats(); activityReportProbe.start() }
        else if (what[0] === "activitypdfprobe" || what[0] === "confirmationpdfprobe" || what[0] === "clubpdfprobe" || what[0] === "custompdfprobe") { openStats(); activityReportProbe.start() }
        else if (what[0] === "cards") { openCards(what[1])
                                       if (what[2] === "menu" && cardsWindow.item)
                                           cardsWindow.item.showCardMenu()
                                       else if (what[2] === "standard")
                                           decolog.cards.addStandardCardFields() }
        else if (what[0] === "cloud") {
            // cloud:signup:CALL:PASSWORD · cloud:login:CALL:PASSWORD · cloud:sync
            if (what[1] === "signup") decolog.cloud.signup(what[2], what[3])
            else if (what[1] === "login") decolog.cloud.login(what[2], what[3])
            else if (what[1] === "purge") decolog.cloud.purgeCloud("DELETE")
            else if (what[1] === "loginpurge") { decolog.cloud.login(what[2], what[3]); purgeAfterLogin.start() }
            else decolog.cloud.syncNow()
            window.panelItem("tabs").setTab(3)
        }
        else if (what[0] === "rotor") {
            if (what[1] === "window") {
                openRotor()
                if (what[2] !== undefined && rotorWindow.item)
                    rotorWindow.item.showTab(parseInt(what[2]))
            }
            else
                decolog.rotor.pointTo(parseFloat(what[1] || "0"), what[2] || "")
        }
        else if (what[0] === "contest") {
            openContest()
            if (what[1] === "cabrillo" && contestWindow.item)
                contestWindow.item.openCabrillo()
        }
        else if (what[0] === "call") decolog.lookupCall = what[1]
        else if (what[0] === "newqsofields") newQsoFieldsTimer.start()
        else if (what[0] === "newqsosettingsstale") { staleQsoSettingsTimer.fieldName=what[1] || ""; staleQsoSettingsTimer.start() }
        else if (what[0] === "newqsorepairprobe") repairQsoSettingsTimer.start()
        else if (what[0] === "newqsorecoveryprobe") recoveryQsoSettingsTimer.start()
        else if (what[0] === "typedfieldsprobe") typedFieldsProbe.start()
        else if (what[0] === "compactcustomprobe") compactCustomProbe.start()
        else if (what[0] === "rttyentryprobe") { if (what[1] === "contest") decolog.activation.start({kind:"contest",contestId:"CQ-WW-RTTY",serialEnabled:false}); rttyEntryProbe.start() }
        else if (what[0] === "wpxentryprobe") { decolog.activation.start({kind:"contest",contestId:"CQ-WPX-CW",serialEnabled:true}); wpxEntryProbe.start() }
        else if (what[0] === "customfilterprobe") customFilterProbe.start()
        else if (what[0] === "portablefilterfixture" && bulkTestProbeAllowed) portableFilterFixture.start()
        else if (what[0] === "portablefilterread" && bulkTestProbeAllowed) portableFilterFixture.start()
        else if (what[0] === "qslcustomfilterprobe") qslCustomFilterProbe.start()
        else if (what[0] === "datecustomfilterprobe") dateCustomFilterProbe.start()
        else if (what[0] === "crosscustomfilterprobe") crossCustomFilterProbe.start()
        else if (what[0] === "fieldvaluefailureprobe") fieldValueFailureProbe.start()
        else if (what[0] === "externalcustomprobe" || what[0] === "externalcustomretryprobe") externalCustomProbe.start()
        else if (what[0] === "callqueueprobe") callQueueProbe.start()
        else if (what[0] === "contestcomparisonprobe" || what[0] === "contestcomparisonstaleprobe" || what[0] === "contestfindingsprobe" || what[0] === "contestfindingsstaleprobe" || what[0] === "contestsavegoalsprobe" || what[0] === "contestloadgoalsprobe" || what[0] === "contestremovegoalsprobe") { window.openContest(); contestComparisonProbe.start() }
        else if (what[0] === "cqwwreportprobe" || what[0] === "cqwwarchiveprobe" || what[0] === "cqwwfindprobe" || what[0] === "cqwwopenprobe" || what[0] === "cqwwwindowprobe") { window.openContest(); cqwwReportProbe.start() }
        else if (what[0] === "contestaudioprobe" || what[0] === "contestaudioplayprobe" || what[0] === "contestaudiorecoverprobe" || what[0] === "contestaudiofindprobe" || what[0] === "contestaudiorestoreprobe" || what[0] === "contestaudiostaleprobe" || what[0] === "contestaudiodevicesprobe" || what[0] === "contestaudiopartialsprobe") { window.openContest(); contestAudioProbe.start() }
        else if (what[0] === "cqwwhistoryprobe" || what[0] === "cqwwexportprobe") { window.openContest(); cqwwHistoryProbe.start() }
        else if (what[0] === "awards") {
            // awards:<id>[:map|:missing|:unconfirmed]
            if (what[2] === "map") awardsDialog.showMap = true
            else if (what[2]) awardsDialog.view = what[2]
            awardsDialog.openAt(what[1] || "dxcc")
        }
    }
    Timer {
        id: voiceTransferReviewProbe
        interval: 1000
        onTriggered: {
            const win=window.panelWindowFor("dvk")
            if (win && win.loadedPanelForProbe) win.loadedPanelForProbe.probeTransferReview()
            else console.warn("PROBE voice transfer panel missing")
        }
    }

    Timer {
        id: balloonUdpRecoveryProbe; interval: 100; repeat: true
        onTriggered: {
            const entry = window.panelItem("newqso"), panel = entry ? entry.item : null
            if (!panel || !panel.balloonIncoming || panel.balloonIncoming.call !== "K1TEST") return
            const balloon = panel.incomingBalloonWindow
            if (!balloon.visible) return
            let inside = false
            for (const s of Qt.application.screens)
                if (balloon.x >= s.virtualX && balloon.y >= s.virtualY && balloon.x + balloon.width <= s.virtualX + s.width
                        && balloon.y + balloon.height <= s.virtualY + s.height) inside = true
            console.warn("PROBE UDP balloon recovery visible=" + balloon.visible + " savedX=" + panel.incomingBalloonPosition.screenX
                         + " x=" + Math.round(balloon.x) + " y=" + Math.round(balloon.y) + " inside=" + inside)
            stop()
        }
    }
    Timer {
        id: awardRulesTransferProbe; interval: 100; repeat: true
        onTriggered: {
            const row = decolog.awardSummary.find(r => r.id === "club_dx")
            if (!row) return
            console.warn("PROBE award rules found=true title=" + row.title + " worked=" + row.worked); stop()
        }
    }
    Timer {
        id: scpTransferProbe; interval: 100; repeat: true
        onTriggered: {
            if (decolog.scp.fileCount < 1) return
            console.warn("PROBE scp source=" + decolog.scp.known("K1SRC") + " local=" + decolog.scp.known("W1LOCAL")); stop()
        }
    }
    Timer {
        id: callListsTransferProbe; interval: 100; repeat: true
        onTriggered: {
            if (decolog.callLists.busy) return
            console.warn("PROBE call lists source=" + decolog.callLists.lookup("K1SRC").length
                         + " local=" + decolog.callLists.lookup("W1LOCAL").length); stop()
        }
    }
    Timer {
        id: clubCtyTransferProbe; interval: 100; repeat: true
        onTriggered: {
            if (!decolog.clublogCty.loaded) return
            console.warn("PROBE club cty entities=" + decolog.clublogCty.entities); stop()
        }
    }
    Timer { id:cloudHistoryUiProbe; interval:1200; onTriggered: qsoDialog.probeCloudHistoryUi() }
    Timer { id:dxCampaignProbe; interval:1000; onTriggered: { const p=window.panelItem("dxcalendar"); if (p && p.item) p.item.probeCampaign(); else console.warn("PROBE dxcampaign missing panel") } }
    Timer { id:dxCampaignRestoreProbe; interval:1000; onTriggered: { const p=window.panelItem("dxcalendar"); if (p && p.item) p.item.probeCampaignRestore(); else console.warn("PROBE dxcampaign missing panel") } }
    Timer { id:dxCampaignHistoryProbe; interval:1000; onTriggered: { const p=window.panelItem("dxcalendar"); if (p && p.item) p.item.probeCampaignHistory(); else console.warn("PROBE dxhistory missing panel") } }
    Timer { id:dxCampaignHistoryDraftProbe; interval:1000; onTriggered: { const p=window.panelItem("dxcalendar"); if (p && p.item) p.item.probeHistoryDraft(); else console.warn("PROBE dxhistorydraft missing panel") } }
    Timer { id:dxCampaignHistoryProfileProbe; interval:1000; onTriggered: { const p=window.panelItem("dxcalendar"); if (p && p.item) p.item.probeHistoryProfileChange(); else console.warn("PROBE dxhistorydraft missing panel") } }
    Timer {
        id: multiRouteProbe
        interval: 200
        repeat: true
        property int tries: 0
        property string scenario: ""
        readonly property bool testFollow: scenario.startsWith("follow-")
        readonly property bool autoRotor: scenario === "auto" || scenario === "follow-auto" || scenario === "follow-default"
        onTriggered: {
            const ready = decolog.rig.connected && decolog.so2r.radio2Connected && decolog.so2r.rotor2Connected &&
                          (!testFollow || decolog.rotor.connected)
            if (!ready && ++tries < 40) return
            stop()
            if (!ready) { console.warn("PROBE multiroute ready=false"); return }
            decolog.lookupCall = "9H1SR"
            const focus = decolog.so2r.focus
            decolog.cluster.filter = {}
            const utc = new Date().toISOString().slice(11, 16).replace(":", "")
            decolog.cluster.injectLine("DX de IK1AAA: 144174.0 K1XYZ FT8 " + utc + "Z")
            const spot = decolog.cluster.spots.get(0)
            if (!spot) { console.warn("PROBE multiroute missing spot"); return }
            if (testFollow) {
                decolog.rotor.followDx = true
                decolog.cluster.lookupSpot(spot.spotKey)
            }
            if (scenario === "disconnect") decolog.so2r.enabled = false
            if (scenario === "bandchange") {
                decolog.cluster.routeBandChanges = true
                decolog.tuneTo(144.174, "FT8")
            } else {
                decolog.cluster.tune(spot.spotKey)
            }
            if (!autoRotor && !testFollow) decolog.so2r.pointRotor2(123)
            console.warn("PROBE multiroute ready=true focus="+focus+"->"+decolog.so2r.focus+" call="+decolog.lookupCall)
        }
    }
    Timer { id:routeConfigProbe; interval:1200; onTriggered: setupDialog.probeRoutingControls() }
    Timer { id:dxCampaignProfileProbe; interval:1000; onTriggered: { const p=window.panelItem("dxcalendar"); if (p && p.item) p.item.probeCampaignProfileChange() } }
    Timer { id:dxCampaignHistoryExternalProfileProbe; interval:1000; onTriggered: { const p=window.panelItem("dxcalendar"); if (p && p.item) p.item.probeHistoryExternalProfileChange(); else console.warn("PROBE dxhistorydraft missing panel") } }
    Timer { id:unsupportedContestProbe; interval:1000; onTriggered: { const p=contestLayout.panelFor("score"); if (p && p.item) p.item.probeUnsupportedContest(); else console.warn("PROBE contestUnsupported missing panel") } }
    Timer { id:contestDuplicateProbe; interval:1000; onTriggered: {
        const p=contestLayout.panelFor("score"); if (p && p.item) p.item.probeDuplicateReview();
        submitDialog.openDialog(); console.warn("PROBE duplicateSubmit score=" + submitDialog.submissionInfo().claimedScore)
    } }
    Timer { id:contestExternalReady; interval:1000; onTriggered: {
        const p=contestLayout.panelFor("score"); if (!p || !p.item) { console.warn("PROBE contestExternal missing panel"); return }
        p.item.probeDuplicateReview(); console.warn("PROBE contestExternal ready"); contestExternalResult.start()
    } }
    Timer { id:contestExternalResult; interval:5000; onTriggered: {
        const p=contestLayout.panelFor("score"); if (p && p.item) p.item.probeDuplicateReview()
    } }
    Timer { id:contestDuplicateOpenProbe; interval:1000; onTriggered: {
        const p=contestLayout.panelFor("score"); if (!p || !p.item) { console.warn("PROBE duplicateOpen missing panel"); return }
        p.item.loadDuplicatePage(0,""); const rows=p.item.duplicatePage.rows || []
        if (!rows.length) { console.warn("PROBE duplicateOpen missing row"); return }
        p.item.openDuplicateQso(rows[0],true)
        console.warn("PROBE duplicateOpen first=" + window.probeQsoDialogOpen(Number(rows[0].firstId)))
        qsoDialog.close()
        p.item.loadDuplicatePage(0,""); p.item.openDuplicateQso(rows[0],false)
        console.warn("PROBE duplicateOpen second=" + window.probeQsoDialogOpen(Number(rows[0].otherId)))
    } }
    Timer { id:contestEligibilityPagesProbe; interval:4000; onTriggered: {
        const p=contestLayout.panelFor("score"); if (p && p.item) p.item.probeEligibilityPages(); else console.warn("PROBE eligibilityPages missing panel")
    } }
    Timer { id:contestEligibilityOpenProbe; interval:4000; onTriggered: {
        const p=contestLayout.panelFor("score"); if (!p || !p.item) { console.warn("PROBE eligibilityOpen missing panel"); return }
        p.item.loadEligibilityPage(0,""); const rows=p.item.eligibilityPage.rows || []
        if (!rows.length) { console.warn("PROBE eligibilityOpen missing row"); return }
        contestEligibilityOpenResult.row=rows[0]; console.warn("PROBE eligibilityOpen ready=" + rows[0].id); contestEligibilityOpenResult.start()
    } }
    Timer { id:contestEligibilityOpenResult; interval:2000; property var row: ({}); onTriggered: {
        const p=contestLayout.panelFor("score"); if (!p || !p.item) return
        p.item.openEligibilityQso(row)
        console.warn("PROBE eligibilityOpen opened=" + window.probeQsoDialogOpen(Number(row.id)) + " stale=" + p.item.eligibilityStale)
    } }
    Timer { id:contestExchangeOpenProbe; interval:4000; onTriggered: {
        const p=contestLayout.panelFor("score"); if (!p || !p.item) { console.warn("PROBE exchangeOpen missing panel"); return }
        p.item.loadExchangePage(0,""); const rows=p.item.exchangePage.rows || []
        if (!rows.length) { console.warn("PROBE exchangeOpen missing row"); return }
        contestExchangeOpenResult.row=rows[0]; console.warn("PROBE exchangeOpen ready=" + rows[0].id); contestExchangeOpenResult.start()
    } }
    Timer { id:contestExchangeOpenResult; interval:2000; property var row: ({}); onTriggered: {
        const p=contestLayout.panelFor("score"); if (!p || !p.item) return
        p.item.openExchangeQso(row)
        console.warn("PROBE exchangeOpen opened=" + window.probeQsoDialogOpen(Number(row.id)) + " stale=" + p.item.exchangeStale)
    } }
    Timer { id:clusterFilterLayoutProbe; interval:1000; onTriggered: { if (clusterWindow.item) { clusterWindow.item.width=820; clusterWindow.item.height=480; if (startupShow === "clusterfilteremptyprobe") clusterWindow.item.probeEmptyFilterPresets(); else if (startupShow === "clusteralertfilterprobe") clusterWindow.item.probeAlertFilterEditor(); else clusterWindow.item.probeManyFilterPresets() } else console.warn("PROBE filterLayout missing window") } }
    Timer { id:dxDatesProbe; interval:1000; onTriggered: { const p=window.panelItem("dxcalendar"); if (p && p.item) p.item.probeDateReview(); else console.warn("PROBE dxdates missing panel") } }
    Timer { id:dxDatesContextProbe; interval:1000; onTriggered: { const p=window.panelItem("dxcalendar"); if (p && p.item) p.item.probeDateReviewContext(); else console.warn("PROBE dxcontext missing panel") } }
    Timer { id:dxMatrixContextProbe; interval:1000; onTriggered: { const p=window.panelItem("dxcalendar"); if (p && p.item) p.item.probeMatrixContext(); else console.warn("PROBE dxmatrix missing panel") } }
    Timer { id:dxMatrixExternalProbe; interval:1000; onTriggered: { const p=window.panelItem("dxcalendar"); if (p && p.item) p.item.probeMatrixExternal(); else console.warn("PROBE dxmatrixexternal missing panel") } }
    Timer { id:dxMatrixRaceProbe; interval:1000; onTriggered: { const p=window.panelItem("dxcalendar"); if (p && p.item) p.item.probeMatrixRace(); else console.warn("PROBE dxmatrixrace missing panel") } }
    Timer { id:dxMatrixPerfProbe; interval:1000; onTriggered: { const p=window.panelItem("dxcalendar"); if (p && p.item) p.item.probeMatrixPerformance(); else console.warn("PROBE dxmatrixperf missing panel") } }
    Timer { id:dxCampaignSpotProbe; interval:1000; onTriggered: { const p=window.panelItem("dxcalendar"); if (p && p.item) p.item.probeCampaignSpots(); else console.warn("PROBE dxspots missing panel") } }
    Timer { id:dxExternalWatchReady; interval:1000; onTriggered: { console.warn("PROBE dxexternal ready"); dxExternalWatchSpot.start() } }
    Timer { id:duplicateGuardStart; interval:1000; onTriggered: { duplicateGuardProbe.waiting=true; decolog.findDuplicates(5) } }
    Connections { id:duplicateGuardProbe; target:decolog; property bool waiting:false
        function onDuplicatesChanged() {
            if (!waiting || decolog.duplicates.busy) return
            waiting=false
            const groups=decolog.duplicates.groups || []
            if (!decolog.duplicates.searched || groups.length!==1) { console.warn("PROBE duplicateguard search failed"); return }
            console.warn("PROBE duplicateguard ready"); duplicateGuardMerge.start()
        }
    }
    Timer { id:duplicateGuardMerge; interval:2500; onTriggered: {
        const g=decolog.duplicates.groups[0]; const ok=decolog.mergeDuplicatesAsync([{keep:g.keep,ids:g.rows.map(r=>r.id)}]);
        console.warn("PROBE duplicateguard accepted="+ok)
    } }
    Timer { id:dxExternalWatchSpot; interval:2500; onTriggered: {
        decolog.cluster.filter={maxAgeMinutes:30}; decolog.cluster.injectLine("DX de IK1AAA: 14025.0 3Y0J CW 1200Z"); console.warn("PROBE dxexternal sent")
    } }
    // Test probe: hold the UI event loop while a separate process changes the log.
    Timer {
        id: dxGoalRaceProbe; interval: 1000
        onTriggered: {
            decolog.cluster.filter={maxAgeMinutes:30}
            decolog.cluster.injectLine("DX de IK1AAA: 14025.0 3Y0J CW 1200Z")
            console.warn("PROBE dxgoalrace queued")
            const until = Date.now() + 5000
            while (Date.now() < until) {}
            console.warn("PROBE dxgoalrace resumed")
        }
    }
    Timer {
        id:dxGoalWatchProbe; interval:1000
        onTriggered: {
            decolog.cluster.filter={maxAgeMinutes:30}
            decolog.cluster.injectLine("DX de IK1AAA: 14025.0 3Y0J CW 1200Z")
            decolog.cluster.injectLine("DX de IK1AAA: 21025.0 3Y0J CW 1200Z")
            decolog.cluster.injectLine("DX de IK1AAA: 7025.0 3Y0J CW 1200Z")
            decolog.cluster.injectLine("DX de IK1AAA: 7025.0 3Y0J CW 1200Z")
            dxGoalWatchConfirm.start()
        }
    }
    Timer {
        id:dxGoalWatchConfirm; interval:1000
        onTriggered: {
            decolog.cards.markReceived(2,true)
            dxGoalWatchAfter.start()
        }
    }
    Timer {
        id:dxGoalWatchAfter; interval:1000
        onTriggered: {
            decolog.cluster.injectLine("DX de IK1AAA: 7025.0 3Y0K CW 1200Z")
            console.warn("PROBE dxgoalwatch done")
        }
    }
    Timer {
        id:dxCampaignWatchProbe; interval:1000
        onTriggered: {
            decolog.stationProfiles.activeProfileId=1
            decolog.cluster.filter={bands:["20m"],maxAgeMinutes:30}
            decolog.cluster.injectLine("DX de IK1AAA: 14025.0 3Y0J CW 1200Z")
            decolog.cluster.injectLine("DX de IK1AAA: 14025.0 3Y0J CW 1200Z")
            decolog.cluster.injectLine("DX de IK1AAA: 14025.0 3Y0P CW 1200Z")
            decolog.cluster.filter={bands:["40m"],maxAgeMinutes:30}
            decolog.cluster.injectLine("DX de IK1AAA: 14025.0 3Y0K CW 1200Z")
            decolog.cluster.filter={bands:["20m"],maxAgeMinutes:30}
            decolog.stationProfiles.activeProfileId=2
            decolog.cluster.injectLine("DX de IK1AAA: 14025.0 3Y0P CW 1200Z")
            decolog.cluster.injectLine("DX de IK1AAA: 14025.0 3Y0J CW 1200Z")
            console.warn("PROBE dxwatch done")
        }
    }
    // Per le prove: svuota il Cloud appena entrato.
    Timer { id: purgeAfterLogin; interval: 4000; onTriggered: decolog.cloud.purgeCloud("DELETE") }

    Timer {
        id: newQsyTimer
        interval: 2500
        onTriggered: {
            const p = window.panelItem("newqso").item
            const what = startupShow.split(":")
            p.qsyTo(what[1], what[2] || "", true)
            Qt.callLater(function () { console.warn("PROBE newqsy freq field ok") })
        }
    }
    Timer { id: lotwPeriodTimer; interval: 1200; onTriggered: window.panelItem("tabs").item.openLotwPeriod() }
    Timer { id: forecastTimer; interval: 1200
           onTriggered: window.panelItem("tabs").item.showForecast(startupShow.split(":")[1] || "PM95") }
    Timer { id: comboTimer; interval: 800
           onTriggered: { const it = window.panelItem("cw"); if (it) it.showCombo() } }
    // Per le prove: ogni tasto delle macro deve mandare la sua, non la prima.
    Timer { id: cwKeysTimer; interval: 800
           onTriggered: { const it = window.panelItem("cw"); if (it) console.warn("PROBE cw keys " + JSON.stringify(it.keyTargets())) } }
    Timer { id: cwMacrosTimer; interval: 800
           onTriggered: { const it = window.panelItem("cw"); if (it) it.showMacros(parseInt(startupShow.split(":")[1] || "-1")) } }
    Timer { id: combo2Timer; interval: 900; onTriggered: newQsoDialog.showBandCombo() }
    Timer {
        id:activityReportProbe; interval:1000
        onTriggered: { if (statsWindow.item) { const name=startupShow.split(":")[0]; if (name==="activityutcprobe") statsWindow.item.probeUtcGrouping(startupShow.split(":").length>1 ? window.probeLocalFileUrl(startupShow.split(":").slice(1).join(":")) : ""); else if (name==="activitymodeprobe" || name==="activitymodealiasprobe") statsWindow.item.probeModeFilter(startupShow.split(":").length>1 ? window.probeLocalFileUrl(startupShow.split(":").slice(1).join(":")) : "",name==="activitymodealiasprobe"); else if (name==="activitydxcccountprobe") statsWindow.item.probeDxccCount(); else if (name==="activitydxccprobe") statsWindow.item.probeDxcc(); else if (name==="activitypowerloadprobe") statsWindow.item.probeReportLoad(); else if (name==="activitypowerprobe") statsWindow.item.probeMeanPower(startupShow.split(":").length>1 ? window.probeLocalFileUrl(startupShow.split(":").slice(1).join(":")) : ""); else if (name==="activitydaysprobe") statsWindow.item.probeUtcDays(); else if (name==="namedreportprobe") statsWindow.item.probeNamedReports(); else if (name==="namedrestoreprobe") statsWindow.item.probeNamedRestore(); else if (name==="customrestoreprobe") statsWindow.item.probeCustomRestore(); else statsWindow.item.probeReport(window.probeLocalFileUrl(startupShow.split(":").slice(1).join(":")),name==="customreportprobe" || name==="custompdfprobe" ? "custom" : name==="clubreportprobe" || name==="clubpdfprobe" ? "club" : name==="confirmationreportprobe" || name==="confirmationpdfprobe" ? "confirmation" : "activity",name.indexOf("pdfprobe")>=0) } else console.warn("PROBE activityreport missing window") }
    }
    Timer { id:activityReplacementProbe; interval:1000; onTriggered: { if (statsWindow.item) statsWindow.item.probeReportReplacement(startupShow.split(":").slice(1).join(":")); else console.warn("PROBE report replacement missing window") } }
    Timer { id:contestComparisonProbe; interval:1000; onTriggered: { if (contestWindow.item) { const parts=startupShow.split(":"); const name=parts[0]; if (name === "contestsavegoalsprobe" || name === "contestloadgoalsprobe" || name === "contestremovegoalsprobe") contestWindow.item.probeContestGoals(name === "contestsavegoalsprobe" ? "save" : name === "contestremovegoalsprobe" ? "remove" : "load"); else if (name === "contestfindingsprobe" || name === "contestfindingsstaleprobe") contestWindow.item.probeContestFindings(parts.slice(1).join(":"),name === "contestfindingsstaleprobe"); else contestWindow.item.probeContestComparison(name === "contestcomparisonstaleprobe") } else console.warn("PROBE contestComparison missing window") } }
    Timer { id:contestAudioProbe; interval:1000; onTriggered: { if (contestWindow.item) { const path=window.probeLocalFileUrl(startupShow.split(":").slice(1).join(":")); if (startupShow.split(":")[0] === "contestaudioplayprobe") contestWindow.item.probeContestAudioPlayback(path); else if (startupShow.split(":")[0] === "contestaudiorecoverprobe") contestWindow.item.probeContestAudioRecovery(path); else if (startupShow.split(":")[0] === "contestaudiofindprobe") contestWindow.item.probeContestAudioFind(path); else if (startupShow.split(":")[0] === "contestaudiorestoreprobe") contestWindow.item.probeContestAudioRestore(); else if (startupShow.split(":")[0] === "contestaudiostaleprobe") contestWindow.item.probeContestAudioStale(path); else if (startupShow.split(":")[0] === "contestaudiodevicesprobe") contestWindow.item.probeContestAudioDevices(); else if (startupShow.split(":")[0] === "contestaudiopartialsprobe") contestWindow.item.probeContestAudioPartials(path); else contestWindow.item.probeContestAudio(path); } else console.warn("PROBE contestAudio missing window") } }
    Timer { id:cqwwHistoryProbe; interval:1000; onTriggered: { if (contestWindow.item) { contestWindow.item.reportHistoryProbe=true; contestWindow.item.reportExportProbePath=startupShow.split(":")[0] === "cqwwexportprobe" ? startupShow.split(":").slice(1).join(":") : ""; contestWindow.item.probeReportHistory() } else console.warn("PROBE lcr history missing window") } }
    Timer { id:cqwwReportProbe; interval:1000; onTriggered: { if (contestWindow.item) { contestWindow.item.reportProbeSave = startupShow.split(":")[0] === "cqwwarchiveprobe"; contestWindow.item.reportProbeFind = startupShow.split(":")[0] === "cqwwfindprobe" || startupShow.split(":")[0] === "cqwwopenprobe" || startupShow.split(":")[0] === "cqwwwindowprobe"; contestWindow.item.reportProbeWindow = startupShow.split(":")[0] === "cqwwwindowprobe"; contestWindow.item.reportProbeOpen = startupShow.split(":")[0] === "cqwwopenprobe"; contestWindow.item.inspectContestReport(window.probeLocalFileUrl(startupShow.split(":").slice(1).join(":")), true) } else console.warn("PROBE lcr missing window") } }
    Timer { id:callQueueProbe; interval:1000; onTriggered: { const p=window.panelItem("newqso"); if (p && p.item) p.item.probeCallQueue(); else console.warn("PROBE callqueue missing panel") } }
    Timer { id:netReceiveProbe; interval:250; repeat:true; property int tries:0; property int stage:0; property int expectedCount:-1
        onTriggered: {
            const container=contestLayout.panelFor("net"), panel=container ? container.item : null
            if (!panel) { if (++tries>20) { console.warn("PROBE netreceive missing panel"); stop() } return }
            if (stage===3) {
                if (decolog.qsoModel.count!==expectedCount && ++tries<36) return
                console.warn("PROBE netreceive model " + decolog.qsoModel.count); stop(); return
            }
            if (stage===0) { if (!panel.probeNetworkReviewStart(startupShow.indexOf("clear")<0)) { console.warn("PROBE netreceive start failed"); stop() } else stage=1; return }
            if (stage===1) { if (!decolog.net.experimentalQsoPreview.complete) { if (++tries>24) { console.warn("PROBE netreceive timed out"); stop() } return }
                if (!panel.probeNetworkReviewOpen()) { console.warn("PROBE netreceive review failed"); stop() } else stage=2; return }
            if (decolog.net.qsoReviewBusy) { if (++tries>28) { console.warn("PROBE netreceive review timeout"); stop() } return }
            console.warn("PROBE netreceive " + JSON.stringify(panel.probeNetworkReviewState()))
            const accepted=startupShow.endsWith("accept")
            const choice=decolog.net.qsoReview.canInsert ? panel.probeImport(accepted) : panel.probeApply(accepted)
            console.warn("PROBE netreceive choice " + choice)
            expectedCount=startupShow.indexOf("insert")>=0 ? (accepted?1:0) : (startupShow.indexOf("delete")>=0 && accepted?0:1)
            stage=3
        }
    }
    Connections {
        target: decolog
        function onIncomingChanged() {
            if (startupShow === "apibandserialprobe" && decolog.incoming.length)
                console.warn("PROBE band incoming " + JSON.stringify(decolog.incoming[0]))
        }
    }
    Timer { id:bandSerialQsoProbe; interval:200; repeat:true; property int tries:0; property int stage:0
        onTriggered: {
            if (++tries>30) { console.warn("PROBE band serial qso timeout " + decolog.net.durableSerialStatus); stop(); return }
            const grant=decolog.net.durableSerialGrantForQso()
            if (stage===0) { const error=decolog.net.requestDurableSerial(1); if (!error) stage=1; return }
            if (stage===1 && startupShow === "bandserialretireprobe") {
                const review=decolog.net.bandSerialEventReview(), rows=review.requests || []
                if (!rows.length || rows[0].state !== "pending") return
                const p=contestLayout.panelFor("net"); if (!p || !p.item) return
                p.item.probePendingBandRetirement(); stop(); return
            }
            if (stage===1 && grant.serial) {
                if (startupShow === "bandserialgrantretireprobe") {
                    const p=contestLayout.panelFor("net"); if (!p || !p.item) return
                    p.item.probePendingBandRetirement(); stop(); return
                }
                if (startupShow === "bandserialreviewprobe") {
                    const p=contestLayout.panelFor("net"); if (!p || !p.item) return
                    console.warn("PROBE band event review " + JSON.stringify(p.item.probeBandEventReview())); stop(); return
                }
                if (startupShow === "bandserialnewqsoprobe") {
                    const p=window.panelItem("newqso"); if (!p || !p.item) return
                    console.warn("PROBE band new qso " + JSON.stringify(p.item.probeBandGrantLabel())); stop(); return
                }
                const contestPanel=contestLayout.panelFor("contest")
                if (!contestWindow.item || !contestPanel || !contestPanel.item) return
                const windowGuard=contestWindow.item.probeBandGrantGuard(), panelGuard=contestPanel.item.probeBandGrantGuard()
                const wrong=decolog.logManualQso({call:"K1WRONG",date:"2026-01-01",time:"12:00",freq:"7.050",mode:"CW",experimental_serial:true,experimental_serial_grant:grant})
                const right=decolog.logManualQso({call:"K1RIGHT",date:"2026-01-01",time:"12:01",freq:"14.050",mode:"CW",experimental_serial:true,experimental_serial_grant:grant})
                console.warn("PROBE band serial qso " + JSON.stringify({wrong:wrong,right:right,event:grant.bandEvent,serial:grant.serial,windowGuard:windowGuard,panelGuard:panelGuard}))
                stop()
            }
        }
    }
    Timer { id:bandSerialDialogProbe; interval:300; repeat:true; property int tries:0
        onTriggered: {
            const container=contestLayout.panelFor("net"), panel=container ? container.item : null
            if (!panel) { if (++tries>15) { console.warn("PROBE band serial dialog missing panel"); stop() } return }
            panel.probeBandSerialDialog(); stop()
        }
    }
    Timer { id:legacySerialReviewProbe; interval:300; repeat:true; property int tries:0
        onTriggered: {
            const container=contestLayout.panelFor("net"), panel=container ? container.item : null
            if (!panel) { if (++tries>15) { console.warn("PROBE serial review missing panel"); stop() } return }
            console.warn("PROBE serial review " + JSON.stringify(panel.probeLegacySerialReview())); stop()
        }
    }
    Timer { id:netHandoffProbe; interval:300; repeat:true; property int tries:0
        onTriggered: {
            const container=contestLayout.panelFor("net"), panel=container ? container.item : null
            if (!panel) { if (++tries>15) { console.warn("PROBE nethandoff missing panel"); stop() } return }
            console.warn("PROBE nethandoff " + JSON.stringify(panel.probeHandoff())); stop()
        }
    }
    Timer { id:netWireProbe; interval:300; repeat:true; property int tries:0
        onTriggered: {
            const container=contestLayout.panelFor("net"), panel=container ? container.item : null
            if (!panel) { if (++tries>15) { console.warn("PROBE netwire missing panel"); stop() } return }
            console.warn("PROBE netwire " + JSON.stringify(panel.probeExperimentalWire(startupShow === "netwiresecureprobe"))); stop()
        }
    }
    Timer { id:netCompareProbe; interval:300; repeat:true; property int tries:0; property bool started:false; property bool reviewing:false
        onTriggered: {
            const container=contestLayout.panelFor("net"), panel=container ? container.item : null
            if (!panel) { if (++tries>15) { console.warn("PROBE netcompare missing panel"); stop() } return }
            if (!started) { started=true; const path=startupShow.split(":").slice(1).join(":"); if (!panel.probeComparison(window.probeLocalFileUrl(path))) { console.warn("PROBE netcompare start failed"); stop() } return }
            if (decolog.net.qsoComparisonBusy) { if (++tries>20) { console.warn("PROBE netcompare timed out"); stop() } return }
            if (!reviewing) { console.warn("PROBE netcompare " + JSON.stringify(panel.probeComparisonState())); reviewing=true; if (!panel.probeReview()) { console.warn("PROBE netreview start failed"); stop() } return }
            if (decolog.net.qsoReviewBusy) { if (++tries>30) { console.warn("PROBE netreview timed out"); stop() } return }
            console.warn("PROBE netreview " + JSON.stringify(panel.probeReviewState()));
            const action=startupShow.split(":")[0]
            if (action === "netimportprobe" || action === "netimportcancelprobe") console.warn("PROBE netimport " + panel.probeImport(action === "netimportprobe"))
            if (action === "netapplyprobe" || action === "netapplycancelprobe") console.warn("PROBE netapply " + panel.probeApply(action === "netapplyprobe"))
            if (action === "netlongprobe") { const ok=panel.probeLongReview(); console.warn("PROBE netlong " + ok); if (ok) console.warn("PROBE netimport " + panel.probeImport(true)) }
            stop()
        }
    }
    Timer { id:contestSerialProbe; interval:1000; onTriggered: {
        const panel = startupShow === "contestserialpanelprobe" ? contestLayout.panelFor("contest").item : contestWindow.item
        if (panel) console.warn("PROBE contestSerial " + JSON.stringify(panel.probeExperimentalSerial()))
        else console.warn("PROBE contestSerial missing panel")
    } }
    Timer {
        id:fullCustomProbe; interval:1000
        onTriggered: newQsoDialog.probeFullCustomFields()
    }
    Timer { id:historicalCustomProbe; interval:1000; onTriggered: historicalQsoDialog.probeFullCustomFields() }
    Timer { id:fullRttyEntryProbe; interval:1000; onTriggered: newQsoDialog.probeFullRttyEntry() }
    Timer { id:fullWpxEntryProbe; interval:1000; onTriggered: newQsoDialog.probeFullWpxTransmitter(startupShow.split(":")[1] || "") }
    Timer {
        id:compactCustomProbe; interval:1000
        onTriggered: { const panel=window.panelItem("newqso"); if (panel && panel.item) panel.item.probeCompactCustomRefresh() }
    }
    Timer { id:rttyEntryProbe; interval:1000; onTriggered: { const panel=window.panelItem("newqso"), args=startupShow.split(":"); if (panel && panel.item) panel.item.probeRttyContestEntry(args[2] !== "missing", args[3] || "") } }
    Timer { id:wpxEntryProbe; interval:1000; onTriggered: { const panel=window.panelItem("newqso"), args=startupShow.split(":"); if (panel && panel.item) panel.item.probeWpxTransmitter(args[1] !== "missing", args[2] || "") } }
    Timer {
        id:customFilterProbe; interval:1000
        onTriggered: { const panel=window.panelItem("logbook"); if (panel && panel.item) panel.item.probeCustomFilter() }
    }
    Timer { id:portableFilterFixture; interval:1000; onTriggered: {
        const panel=window.panelItem("logbook"); if (panel && panel.item) {
            if (startupShow === "portablefilterread") panel.item.probePortableSavedFilterRead()
            else panel.item.probePortableSavedFilter()
        }
        else console.warn("PROBE transfer savedFilter missing panel")
    } }
    Timer {
        id:qslCustomFilterProbe; interval:1000
        onTriggered: { const panel=window.panelItem("logbook"); if (panel && panel.item) panel.item.probeCustomFilter("custom:LOTW_QSL_RCVD","Y") }
    }
    Timer {
        id:dateCustomFilterProbe; interval:1000
        onTriggered: { const panel=window.panelItem("logbook"); if (panel && panel.item) panel.item.probeCustomFilter("custom:QSO_DATE","20260304") }
    }
    Timer {
        id:crossCustomFilterProbe; interval:1000
        onTriggered: { const panel=window.panelItem("logbook"); if (panel && panel.item) panel.item.probeCrossCustomFilter(window.probeLocalFileUrl(startupShow.split(":").slice(1).join(":"))) }
    }
    Timer {
        id:fieldValueFailureProbe; interval:1000
        onTriggered: { const panel=window.panelItem("logbook"); if (panel && panel.item) panel.item.probeFieldValueFailure() }
    }
    Timer {
        id:externalCustomProbe; interval:1000
        onTriggered: { const panel=window.panelItem("newqso"); if (panel && panel.item) panel.item.probeExternalCustomChange(startupShow === "externalcustomretryprobe") }
    }
    Timer {
        id:manualSerialCollisionProbe; interval:250; repeat:true; property int tries:0
        onTriggered: {
            const error=decolog.logManualQso({call:"K1BBB",date:decolog.showDate("20261130"),time:"12:00:00",band:"20m",freq:"14.050",mode:"CW"})
            if (error.indexOf("unavailable or exhausted")>=0 && ++tries<30) return
            stop(); console.warn("PROBE manual serial conflict " + error)
        }
    }
    Timer {
        id:typedFieldsProbe; interval:1000
        onTriggered: {
            const panel=window.panelItem("newqso"); if (panel && panel.item) panel.item.probeTypedSetup()
            typedFieldsSaveProbe.start()
        }
    }
    Timer {
        id:typedFieldsSaveProbe; interval:700
        onTriggered: {
            const now=decolog.utcNow()
            const base={call:"K1TYP",date:now.date,time:now.time,band:"20m",mode:"CW",rst_sent:"599",rst_rcvd:"599"}
            base.custom_fields={APP_TYPED_POWER:"not-a-number"}; const invalid=decolog.logManualQso(base)
            base.custom_fields={APP_TYPED_POWER:"12"}; const missing=decolog.logManualQso(base)
            base.custom_fields={APP_TYPED_POWER:"12",APP_TYPED_NOTE:"portable",APP_TYPED_DOUBLE:"999"}; const supplied=decolog.logManualQso(base)
            base.custom_fields={APP_TYPED_POWER:"12",APP_TYPED_NOTE:"portable",APP_DECOLOG_DERIVED_V1:"existing"}; const conflict=decolog.logManualQso(base)
            base.custom_fields={APP_TYPED_POWER:"12",APP_TYPED_NOTE:"portable"}; const valid=decolog.logManualQso(base)
            console.warn("PROBE typed result " + JSON.stringify({settings:decolog.newQsoCustomFields,invalid:invalid,missing:missing,supplied:supplied,conflict:conflict,valid:valid}))
        }
    }
    Timer {
        id: newQsoFieldsTimer
        interval: 700
        onTriggered: {
            const panel = window.panelItem("newqso")
            if (panel && panel.item)
                panel.item.showFieldSettings()
        }
    }
    Timer { id: staleQsoSettingsTimer; interval: 700; property string fieldName: ""; onTriggered: {
        const panel=window.panelItem("newqso"); if (panel && panel.item) panel.item.probeStaleFieldsSetup(fieldName)
    } }
    Timer { id: repairQsoSettingsTimer; interval: 700; onTriggered: {
        const panel=window.panelItem("newqso"); if (panel && panel.item) panel.item.probeRepairFieldsSetup()
    } }
    Timer { id: recoveryQsoSettingsTimer; interval: 700; onTriggered: {
        const panel=window.panelItem("newqso"); if (panel && panel.item) panel.item.probeRecoveryFieldsSetup()
    } }
    Timer { id: cwSendTimer; interval: 1200; onTriggered: decolog.rig.sendMacro(0, {}) }
    // Prova dell'aggiornamento: si aspetta la risposta, poi si scarica.
    Timer { id: updateGetTimer; interval: 2500; onTriggered: decolog.updates.downloadAndInstall() }
    // La radio ci mette un attimo a rispondere: la prova aspetta che ci sia.
    Timer { id: tuneTimer; interval: 1500
           property real mhz: 0
           property string mode: ""
           onTriggered: decolog.tuneTo(mhz, mode) }

    NewQsoDialog { id: newQsoDialog }
    NewQsoDialog { id: historicalQsoDialog; historicalMode: true; profileDialogKey: "historical-qso" }
    QsoDetailDialog { id: qsoDialog }
    property var profileQsoDialogs: []
    function openProfileQso(profileId) {
        const profile = decolog.stationProfiles.byId(profileId)
        if (!profile || !profile.id)
            return
        for (let i = 0; i < profileQsoDialogs.length; ++i) {
            if (profileQsoDialogs[i] && profileQsoDialogs[i].profileId === profileId) {
                profileQsoDialogs[i].raise()
                profileQsoDialogs[i].requestActivate()
                return
            }
        }
        const component = Qt.createComponent("NewQsoDialog.qml")
        if (component.status !== Component.Ready) {
            console.warn("Cannot create profile QSO window: " + component.errorString())
            return
        }
        const dialog = component.createObject(window, {
            profileId: profileId,
            profileDialogKey: "newqso-profile-" + profileId,
            transientParent: window
        })
        if (!dialog)
            return
        profileQsoDialogs.push(dialog)
        dialog.closed.connect(function() {
            const index = profileQsoDialogs.indexOf(dialog)
            if (index >= 0)
                profileQsoDialogs.splice(index, 1)
            dialog.destroy()
        })
        dialog.open()
    }
    StationProfilesDialog {
        id: profilesDialog
        onProfileQsoRequested: (profileId) => window.openProfileQso(profileId)
    }
    AboutDialog { id: aboutDialog }
    // Il riepilogo delle conferme scaricate: si apre da solo dopo uno scarico
    // chiesto a mano che ha portato qualcosa, e dalla scheda QSL.
    QslImportDialog {
        id: qslImportDialog
        onOpenQsoRequested: (id) => { window.openQso(id); if (startupShow === "qslimportambiguousprobe") console.warn("PROBE qsl candidate opened=" + window.probeQsoDialogOpen(id)) }
    }
    Connections {
        target: decolog
        function onQslImportReady() { qslImportDialog.open() }
    }
    function openQslImport() { qslImportDialog.open() }
    // Il monitor del traffico con Decodium: UDP, DecoLink, DecoPort, a due vie.
    TrafficMonitorWindow { id: trafficWindow }
    UpdateDialog { id: updateDialog }

    // Quando il controllo trova una versione nuova la finestra si apre da se':
    // e' l'unico momento in cui l'aggiornamento si fa vedere.
    Connections {
        target: decolog.updates
        function onUpdateFound(version) { updateDialog.open() }
    }

    SetupDialog {
        id: setupDialog
        onFlushSettingsForTransfer: window.flushDashboardForTransfer()
        onUpdateRequested: updateDialog.open()
        onRestoreRequested: restoreDialog.openDialog()
    }
    FirstRunGuide {
        id: firstRunGuide
        onSetupRequested: {
            layout.firstRunGuideSeen = true
            close()
            setupDialog.page = 6
            setupDialog.open()
        }
        onNewQsoRequested: {
            layout.firstRunGuideSeen = true
            close()
            mainBoard.raiseKey("newqso")
        }
        onClosed: layout.firstRunGuideSeen = true
    }
    RestoreBackupDialog { id: restoreDialog }

    // Gli avvisi DX che chiedono il riquadro: sopra a tutto, in alto a destra.
    DxAlertToast {
        id: dxToast
        anchors.fill: parent
        anchors.topMargin: 48
        z: 1000
    }
    Connections {
        target: decolog.cluster
        function onAlertNotify(title, text, spotKey, popup, sound) {
            if (popup)
                dxToast.show(title, text, spotKey)
        }
    }
    // Reminders belong to sessions, including active sessions not currently selected.
    Timer {
        interval: 250; repeat: true
        running: netReminder.reminders.length > 0
        onTriggered: netReminder.clock = Date.now()
    }
    Rectangle {
        id: netReminder
        property double clock: Date.now()
        readonly property var overview: decolog.radioNet.reminderOverview
        readonly property var reminders: overview.reminders || []
        readonly property var dueReminder: {
            let first = null, earliest = Infinity
            for (const reminder of reminders) {
                const when = Date.parse(reminder.deadline || "")
                if (isFinite(when) && when <= clock && when < earliest) {
                    earliest = when; first = reminder
                }
            }
            return first
        }
        visible: (!!dueReminder || !!overview.error) && !radioNetDialog.visible
        anchors.top: parent.top; anchors.horizontalCenter: parent.horizontalCenter
        anchors.topMargin: 52; z: 999
        width: netReminderButton.implicitWidth + 20; height: netReminderButton.implicitHeight + 12
        radius: 8; color: Theme.panelColor; border.color: Theme.warningColor; border.width: 2
        Button {
            id: netReminderButton
            anchors.centerIn: parent
            text: netReminder.overview.error ? qsTr("Radio net reminders unavailable — open Net Manager") : qsTr("Radio net reminder due: %1 — open Net Manager").arg(netReminder.dueReminder ? netReminder.dueReminder.title : "")
            onClicked: {
                if (netReminder.overview.error || (netReminder.dueReminder && decolog.radioNet.selectSession(netReminder.dueReminder.sessionId)))
                    radioNetDialog.open()
            }
        }
    }
    ActivationDialog { id: activationDialog; onOpenQsoRequested: (id) => { window.openQso(id); if (startupShow === "activationopenexcludedprobe") console.warn("PROBE activation open QSO " + id + " visible=" + window.probeQsoDialogOpen(id)); if (startupShow === "potacatalogueprobe") console.warn("PROBE potaReview open QSO " + id + " visible=" + window.probeQsoDialogOpen(id)) } }
    RadioNetDialog { id: radioNetDialog }
    Timer {
        id: netReminderErrorProbe; interval: 500
        onTriggered: {
            console.warn("PROBE net reminder error banner=" + netReminder.visible + " text=" + netReminderButton.text)
            netReminderButton.clicked()
            Qt.callLater(() => radioNetDialog.probeReminderError())
        }
    }
    RoverDialog { id: roverDialog }
    PredictDialog { id: predictDialog }
    ContestSubmitDialog { id: submitDialog }
    Timer {
        id: netOtherReminderProbe
        property var expectedSession: 0
        interval: 1800
        onTriggered: radioNetDialog.probeOtherReminder(expectedSession)
    }
    Timer { id:radioNetReplacedProbe; interval:2500; onTriggered: {
        const accepted=decolog.radioNet.checkIn("K1ABC","Alice","")
        console.warn("PROBE radionetreplaced result " + JSON.stringify({accepted:accepted,session:decolog.radioNet.session,sessions:decolog.radioNet.sessions.length,reminderError:!!decolog.radioNet.reminderOverview.error}))
    } }
    Timer {
        id: netReminderProbe
        property var expectedSession: 0
        interval: 1800
        onTriggered: {
            console.warn("PROBE net background due=" + netReminder.visible + " dialog=" + radioNetDialog.visible)
            netReminderButton.clicked()
            Qt.callLater(function() {
                console.warn("PROBE net background opened=" + radioNetDialog.visible + " correctSession=" + (decolog.radioNet.session.id === expectedSession))
                decolog.radioNet.clearReminder()
                Qt.callLater(() => console.warn("PROBE net background cleared=" + !netReminder.visible))
            })
        }
    }
    Timer {
        id: benchTimer
        property int left: 0
        property int n: 0
        interval: 2500
        repeat: true
        onTriggered: {
            if (left <= 0) { stop(); return }
            left--; n++
            const t0 = Date.now()
            const now = decolog.utcNow()
            const err = decolog.logManualQso({ call: "B" + (Date.now() % 100000) + "X" + n, date: now.date, time: now.time,
                                               band: "20m", mode: "CW", rst_sent: "599", rst_rcvd: "599",
                                               srx: String(10 + n % 30) })
            console.warn("BENCH qso " + n + ": " + (Date.now() - t0) + " ms " + err
                         + " | scatto piu' lungo dal QSO prima: " + benchWatch.worst + " ms")
            benchWatch.worst = 0
        }
    }
    Timer {
        id: typeBench
        property int left: 0
        property int n: 0
        readonly property var calls: ["IK0ABC", "DL1XYZ", "JA1ZZZ", "W1AW", "PY2ABC", "VK3ABC", "G4ABC", "UA9XX"]
        interval: 120
        repeat: true
        onTriggered: {
            if (left <= 0) { stop(); return }
            n++
            const call = calls[Math.floor(n / 6) % calls.length]
            const part = call.substring(0, 1 + n % 6)
            const t0 = Date.now()
            decolog.lookupCall = part
            const dt = Date.now() - t0
            if (n % 6 === 5) {
                left--
                console.warn("BENCH type " + part + ": " + dt + " ms | scatto piu' lungo: " + benchWatch.worst + " ms")
                benchWatch.worst = 0
            }
        }
    }
    Timer {
        id: spotFlood
        property int rate: 40
        property int left: 0
        property int n: 0
        property int spent: 0
        property bool oneBand: false
        interval: 100
        repeat: true
        onTriggered: {
            if (left <= 0) { stop(); console.warn("FLOOD fine"); return }
            left--
            const per = Math.max(1, Math.round(rate / 10))
            const t0 = Date.now()
            const hhmm = decolog.utcNow().time.replace(":", "").substring(0, 4)
            const bands = [7074, 10136, 14074, 18100, 21074, 24915, 28074, 14025, 7025, 3573]
            const pre = ["K", "DL", "JA", "PY", "UA", "G", "I", "EA", "VK", "W", "LU", "ZS", "OH", "SM", "VE"]
            for (let i = 0; i < per; ++i) {
                n++
                const call = pre[n % pre.length] + (n % 10) + String.fromCharCode(65 + (n * 7) % 26) + String.fromCharCode(65 + (n * 3) % 26) + String.fromCharCode(65 + n % 26)
                const khz = oneBand ? (14074 + (n * 37) % 3000 / 1000).toFixed(1) : (bands[n % bands.length] + (n % 3) * 0.1).toFixed(1)
                decolog.cluster.injectLine("DX de " + pre[(n * 5) % pre.length] + (n % 9) + "ABC-#:   " + khz + "  " + call
                                           + "  FT8 -" + (n % 20) + " dB " + hhmm + "Z")
            }
            spent += Date.now() - t0
            if (left % 10 === 0) {
                console.warn("FLOOD " + rate + "/s | ms spesi nell'ultimo secondo: " + spent + " | scatto piu' lungo: " + benchWatch.worst + " ms")
                spent = 0
                benchWatch.worst = 0
            }
        }
    }
    Timer {
        id: spotBench
        property int left: 0
        property int n: 0
        property int worstInject: 0
        interval: 250
        repeat: true
        onTriggered: {
            if (left <= 0) { stop(); return }
            n++
            const pre = ["K", "DL", "JA", "PY", "UA", "G", "I", "EA", "VK", "W"]
            const call = pre[n % pre.length] + (n % 10) + "B" + String.fromCharCode(65 + n % 26)
            const khz = (14005 + (n * 7) % 60) + ".0"
            const t0 = Date.now()
            decolog.cluster.injectLine("DX de TEST" + (n % 9) + ":   " + khz + "  " + call + "  CW 24 dB 28 WPM CQ  "
                                       + decolog.utcNow().time.replace(":", "").substring(0, 4) + "Z")
            worstInject = Math.max(worstInject, Date.now() - t0)
            if (n % 8 === 0) {
                const t1 = Date.now()
                const m = decolog.cluster.spots
                if (m.count > 0)
                    decolog.cluster.lookupSpot(m.get(n % m.count).spotKey)
                console.warn("BENCH click: " + (Date.now() - t1) + " ms")
            }
            if (n % 4 === 0) {
                left--
                console.warn("BENCH spots " + n + " | inserimento peggiore " + worstInject
                             + " ms | scatto piu' lungo: " + benchWatch.worst + " ms")
                benchWatch.worst = 0
                worstInject = 0
            }
        }
    }
    // Misura la fluidita': un battito ogni 16 ms, e il buco piu' lungo fra due
    // battiti e' quanto il programma e' rimasto fermo.
    Timer {
        id: benchWatch
        property double last: 0
        property int worst: 0
        interval: 16
        repeat: true
        running: benchTimer.running || spotBench.running || typeBench.running || switchBench.running || spotFlood.running
                 || idleWatch.running || dragBench.running
        onTriggered: {
            const now = Date.now()
            if (last > 0)
                worst = Math.max(worst, now - last)
            last = now
        }
    }
    LogsDialog {
        id: logsDialog
        // All'avvio si chiede quale log aprire, per chi tiene un log per ogni
        // contest. Di serie no: chi ne ha uno solo non deve rispondere a niente.
        // Col biglietto d'avvio davanti la domanda aspetta che si chiuda.
        Component.onCompleted: if (decolog.logs.askAtStart && !startupBadge) Qt.callLater(logsDialog.openDialog)
    }
    AwardsDialog {
        id: awardsDialog
        vuccOwner: window
        onOpenQso: (id) => window.openQso(id)
        onOpenPaperQueue: {
            window.openCards("queue")
            if (typeof startupShow !== "undefined" && startupShow === "qslplanprobe")
                Qt.callLater(() => console.warn("PROBE qslplan paperqueue " + (cardsWindow.item ? cardsWindow.item.view : "missing")))
        }
    }

    DialogFrame {
        id: importSourceGuide
        title: qsTr("Import a log")
        info: qsTr("Choose the source, then review the file before importing")
        dialogKey: "import-source-guide"
        width: 660; height: 390
        property int sourceIndex: 0
        readonly property var sourceNames: [qsTr("Other or generic"), "Log4OM", "DXKeeper / DXLab", "Logger32", "Ham Radio Deluxe", "MacLoggerDX", "N1MM Logger+"]
        readonly property var guidance: [
            qsTr("Choose an ADIF, CSV/TSV or supported N1MM database file."),
            qsTr("In Log4OM 2, use File → Export ADIF and select the fields you want to keep."),
            qsTr("In DXKeeper, export the desired Log Page Display as ADIF; check its filters and selected records."),
            qsTr("Export the desired Logger32 log to ADIF and check the exported record range."),
            qsTr("In Ham Radio Deluxe Logbook, use File → Export and select ADIF and the fields to include."),
            qsTr("In MacLoggerDX, use File → Export ADIF; a selection can limit the records exported."),
            qsTr("Choose an N1MM Logger+ .s3db database or an ADIF export of the desired contest log.")
        ]
        readonly property string backupNote: qsTr("An ADIF export is not a complete backup. Keep the original log and review profiles, confirmations, attachments and extra fields.")
        function filtersFor(index) {
            if (index === 0) return [qsTr("Logs (*.adi *.adif *.csv *.tsv *.s3db)"), qsTr("ADIF files (*.adi *.adif)"), qsTr("Spreadsheets (*.csv *.tsv)"), qsTr("N1MM Logger+ databases (*.s3db)"), qsTr("All files (*)")]
            if (index === 6) return [qsTr("N1MM Logger+ databases (*.s3db)"), qsTr("ADIF files (*.adi *.adif)"), qsTr("All files (*)")]
            return [qsTr("ADIF files (*.adi *.adif)"), qsTr("All files (*)")]
        }
        function prepareFileChooser() { importDialog.nameFilters=filtersFor(sourceIndex) }
        function probe() {
            open()
            sourceIndex=1; prepareFileChooser(); const selectedAdif=importDialog.nameFilters.slice()
            sourceIndex=6; prepareFileChooser(); const selectedN1mm=importDialog.nameFilters.slice()
            sourceIndex=0; prepareFileChooser()
            console.warn("PROBE importguide " + JSON.stringify({sources:sourceNames, sourceCount:sourceNames.length, backupNotePresent:backupNote.length>0,
                generic:importDialog.nameFilters, adif:selectedAdif, n1mm:selectedN1mm}))
        }
        body: ColumnLayout {
            anchors.margins: 16; spacing: 10
            StyledComboBox {
                Layout.fillWidth: true
                Accessible.name: qsTr("Source program")
                model: importSourceGuide.sourceNames
                currentIndex: importSourceGuide.sourceIndex
                onActivated: index => importSourceGuide.sourceIndex=index
            }
            Text { Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.textPrimary; text:importSourceGuide.guidance[importSourceGuide.sourceIndex] }
            Text { Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.textSecondary; text:importSourceGuide.backupNote }
            Text { Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.textSecondary; text:qsTr("The source choice suggests file types; it does not verify the exporter or change the import parser.") }
            Item { Layout.fillHeight:true }
            RowLayout {
                Item { Layout.fillWidth:true }
                GlassButton { text:qsTr("Cancel"); onClicked:importSourceGuide.close() }
                GlassButton { text:qsTr("Choose file…"); onClicked: { importSourceGuide.prepareFileChooser(); importSourceGuide.close(); importDialog.open() } }
            }
        }
    }

    FileDialog {
        id: importDialog
        title: qsTr("Import a log")
        // L'ADIF di qualunque programma, un foglio di calcolo, il database di N1MM.
        nameFilters: importSourceGuide.filtersFor(0)
        onAccepted: {
            decolog.previewImport(selectedFile, false)
        }
    }
    Connections {
        target: decolog
        function onImportChanged() { if (decolog.importPreviewBusy) importPreviewWorking.open(); else importPreviewWorking.close() }
        function onImportPreviewReady(file, result) {
            window.pendingImport = file
            window.importPreview = result
            importPreviewDialog.open()
            if (startupShow.indexOf("importerrorprobe:") === 0) importErrorProbe.start()
            if ((startupShow.indexOf("importkeepdupprobe:") === 0 || startupShow.indexOf("importskipdupprobe:") === 0) && result.ok) importDuplicatesProbe.start()
            if (startupShow.indexOf("importlongprobe:") === 0 && result.ok) importLongProbe.start()
            if ((startupShow.indexOf("importsnapshotprobe:") === 0 || startupShow.indexOf("importoriginalertprobe:") === 0 || startupShow.indexOf("importsameconnectionprobe:") === 0 || startupShow.indexOf("importcancelprobe:") === 0 || startupShow.indexOf("importcancelbusyprobe:") === 0) && result.ok) { console.warn("PROBE importsnapshot ready " + JSON.stringify(result)); importSnapshotAccept.start() }
        }
    }
    Timer { id:ocrAlertProbe; interval:1000; onTriggered: {
        const uuid=startupShow.split(":")[1]; const started=decolog.qslOcrAcquisition.saveReview(1,uuid,0,"OCR origin test")
        console.warn("PROBE ocrAlert started="+started)
        const until=Date.now()+3500; while (Date.now()<until) {}
    } }
    Connections { target:decolog.qslOcrAcquisition; function onFinished(success) {
        if (startupShow.indexOf("ocralertprobe:") !== 0) return
        Qt.callLater(function() {
            const model=decolog.activity; const idx=model.index(0,0)
            console.warn("PROBE ocrAlert done="+success+" category="+model.data(idx,258)+" message="+model.data(idx,259))
        })
    } }
    Timer { id:importErrorProbe; interval:500; onTriggered: {
        console.warn("PROBE importerror open=" + importPreviewDialog.visible + " ok=" + !!window.importPreview.ok + " importEnabled=" + importPreviewConfirm.enabled + " error=" + importPreviewMessage.text + " unterminated=" + unterminatedImportNotice.visible)
        console.warn("PROBE import unterminated text=" + unterminatedImportNotice.text)
        console.warn("PROBE csv unmapped visible=" + csvUnmappedNotice.visible + " text=" + csvUnmappedNotice.text)
        console.warn("PROBE n1mm unmapped visible=" + n1mmUnmappedNotice.visible + " text=" + n1mmUnmappedNotice.text)
    } }
    Timer { id:importDuplicatesProbe; interval:500; onTriggered: {
        importKeepDuplicates.checked=startupShow.indexOf("importkeepdupprobe:") === 0
        console.warn("PROBE importduplicates available="+importKeepDuplicates.visible+" keep="+importKeepDuplicates.checked+" estimate="+(window.importPreview.estimatedDuplicates || 0))
        importPreviewDialog.accept()
    } }
    Timer { id:importLongProbe; interval:500; onTriggered: {
        importPreviewScroll.contentY = Math.max(0, importPreviewScroll.contentHeight - importPreviewScroll.height)
        console.warn("PROBE importlong scroll=" + (importPreviewScroll.contentY > 0) + " bottom=" + (importPreviewScroll.contentY + importPreviewScroll.height >= importPreviewScroll.contentHeight - 1) + " buttons=" + (importPreviewActions.y + importPreviewActions.height <= importPreviewDialog.height) + " last=" + (window.importPreview.extraFields.indexOf("APP_VENDOR_FIELD_149") >= 0))
    } }
    Timer { id:importSnapshotProbe; interval:1000; onTriggered: { decolog.previewImport(window.probeLocalFileUrl(startupShow.split(":").slice(1).join(":")),false); if (startupShow.indexOf("importcancelbusyprobe:") === 0) { const wasBusy=decolog.importPreviewBusy; importPreviewWorking.reject(); console.warn("PROBE importcancel busy="+wasBusy+" cleared="+!decolog.importPreviewBusy); importSnapshotRestart.start() } } }
    Timer { id:importSnapshotRestart; interval:500; onTriggered:decolog.previewImport(window.probeLocalFileUrl(startupShow.split(":").slice(1).join(":")),false) }
    Timer { id:importSnapshotAccept; interval:2000; onTriggered: { if (startupShow.indexOf("importcancelprobe:") === 0) importPreviewDialog.reject(); else { if (startupShow.indexOf("importsameconnectionprobe:") === 0) console.warn("PROBE sameconnection settings=" + decolog.saveActivityReportSettings(2026,"20m")); importPreviewDialog.accept() } } }
    Connections { target:decolog; function onImportChanged() {
        if (startupShow.indexOf("importoriginalertprobe:") !== 0) return
        if (decolog.importProgress > 0) console.warn("PROBE importorigin progress=" + decolog.importProgress)
        if (decolog.importProgress < 0) Qt.callLater(function() {
            const model=decolog.activity
            for (let i=0; i<model.count; ++i) {
                const idx=model.index(i,0)
                if (model.data(idx,258)==="IMPORT") console.warn("PROBE importorigin activity=" + model.data(idx,259))
            }
        })
    } }
    Connections {
        target: decolog.qsl
        function onClubLogDownloadReady(file, stationCall) { decolog.previewImport(file, true, stationCall) }
    }
    property url pendingImport
    property var importPreview: ({})
    DialogFrame {
        id:importPreviewWorking; title:qsTr("Preparing import preview"); dialogKey:"import-preview-working"; dotColor:Theme.primaryColor; width:480; height:200
        onRejected: { if (decolog.importPreviewBusy) decolog.cancelImportPreview() }
        body:ColumnLayout { anchors.margins:16; spacing:10
            Text { Layout.fillWidth:true; wrapMode:Text.Wrap; color:Theme.textPrimary; text:qsTr("Checking the log and source file. Cancelling may wait for the current file or database operation to finish.") }
            Item { Layout.fillHeight:true }
            RowLayout { Item { Layout.fillWidth:true } GlassButton { text:qsTr("Cancel preview"); onClicked:importPreviewWorking.reject() } }
        }
    }
    property var importUndoSummary: ({})
    property var importUndoPreview: ({})
    Connections {
        target: decolog
        function onImportUndoPreviewReady(result) {
            if (typeof startupShow !== "undefined" && startupShow.indexOf("undoimport") === 0)
                console.warn("PROBE importUndoPreview " + JSON.stringify(result))
            window.importUndoPreview = result
            undoImportDialog.open()
            if (typeof startupShow !== "undefined" && startupShow.indexOf("undoimport") === 0) {
                Qt.callLater(function () {
                    if (startupShow === "undoimport:cancel") undoImportDialog.reject()
                    else if (startupShow === "undoimport:hold") { console.warn("PROBE importUndo hold"); undoImportHold.start() }
                    else undoImportDialog.accept()
                })
            }
        }
        function onImportUndoFinished(result) {
            if (typeof startupShow !== "undefined" && startupShow === "undoimport")
                console.warn("PROBE importUndo " + JSON.stringify(result))
            window.importUndoSummary = result
            undoImportResultDialog.open()
            if (typeof startupShow !== "undefined" && startupShow === "undoimport")
                undoImportResultProbe.start()
        }
    }
    Timer { id:undoImportHold; interval:2500; onTriggered: {
        const p=window.importUndoPreview
        console.warn("PROBE importUndo hold accepted=" + decolog.undoLastImport(p.batchId,p.batchUuid,p.journalRevision))
    } }
    Timer {
        id: undoImportResultProbe
        interval: 300
        onTriggered: {
            const row = undoImportIssueList.itemAtIndex(0)
            console.warn("PROBE importUndoView visible=" + undoImportResultDialog.visible
                         + " row=" + (row ? row.text : "missing"))
        }
    }
    DialogFrame {
        id: undoImportResultDialog
        title: qsTr("Import undo result")
        dialogKey: "undo-import-result"
        dotColor: Theme.warningColor
        width: 640
        height: 440
        body: ColumnLayout {
            anchors.margins: 16
            spacing: 8
            Text {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                color: Theme.textPrimary
                text: qsTr("Moved to recycle: %1 · already there: %2 · changed: %3 · unavailable: %4 · failed: %5")
                    .arg(window.importUndoSummary.deleted || 0).arg(window.importUndoSummary.alreadyDeleted || 0)
                    .arg(window.importUndoSummary.changed || 0).arg(window.importUndoSummary.unavailable || 0)
                    .arg(window.importUndoSummary.failed || 0)
            }
            Text {
                Layout.fillWidth: true
                visible: !!window.importUndoSummary.cancelled
                text: qsTr("Stopped before all QSO were processed. You can retry.")
                color: Theme.warningColor
                wrapMode: Text.Wrap
            }
            Text {
                Layout.fillWidth: true
                visible: (window.importUndoSummary.issuesOmitted || 0) > 0
                text: qsTr("Showing the first 200 issues; %1 more are not shown.").arg(window.importUndoSummary.issuesOmitted || 0)
                color: Theme.warningColor
                wrapMode: Text.Wrap
            }
            ListView {
                id: undoImportIssueList
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                spacing: 4
                model: window.importUndoSummary.issues || []
                delegate: Text {
                    required property var modelData
                    width: ListView.view.width
                    text: qsTr("QSO %1 · %2 · %3").arg(modelData.qsoId).arg(modelData.call || "—").arg(modelData.reason)
                    color: Theme.textPrimary
                    wrapMode: Text.Wrap
                }
                ScrollBar.vertical: ScrollBar { }
            }
            Text {
                Layout.fillWidth: true
                visible: (window.importUndoSummary.errors || []).length > 0
                text: (window.importUndoSummary.errors || []).join("\n")
                color: Theme.warningColor
                wrapMode: Text.Wrap
                maximumLineCount: 3
                elide: Text.ElideRight
            }
            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                GlassButton { text: qsTr("Close"); onClicked: undoImportResultDialog.reject() }
            }
        }
    }
    DialogFrame {
        id: undoImportDialog
        title: qsTr("Undo last import")
        dialogKey: "undo-import"
        dotColor: Theme.warningColor
        width: 560
        height: 440
        onAccepted: {
            if (window.importUndoPreview.batchId > 0 && !window.importUndoPreview.cancelled
                    && (window.importUndoPreview.errors || []).length === 0)
                decolog.undoLastImport(window.importUndoPreview.batchId, window.importUndoPreview.batchUuid,
                                        window.importUndoPreview.journalRevision)
        }
        body: ColumnLayout {
            anchors.margins: 16
            spacing: 10
            Text {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                text: qsTr("Move unchanged QSO from the latest recorded import to the recycle history? Changed, unavailable and older unverified entries remain in the log for review.")
                color: Theme.textPrimary
            }
            Text {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                color: Theme.textPrimary
                text: qsTr("Candidates: %1 · already in recycle: %2 · changed: %3 · unavailable: %4 · failed: %5")
                    .arg(window.importUndoPreview.eligible || 0).arg(window.importUndoPreview.alreadyDeleted || 0)
                    .arg(window.importUndoPreview.changed || 0).arg(window.importUndoPreview.unavailable || 0)
                    .arg(window.importUndoPreview.failed || 0)
            }
            Text {
                Layout.fillWidth: true
                text: qsTr("The preview can change while the log is active; each QSO is checked again before it is moved.")
                color: Theme.textSecondary
                wrapMode: Text.Wrap
            }
            Text {
                Layout.fillWidth: true
                visible: !!window.importUndoPreview.cancelled || !window.importUndoPreview.batchId
                text: window.importUndoPreview.cancelled ? qsTr("Preview stopped; run it again before undoing.")
                                                         : qsTr("No recorded import is available to undo.")
                color: Theme.warningColor
                wrapMode: Text.Wrap
            }
            Text {
                Layout.fillWidth: true
                visible: (window.importUndoPreview.issuesOmitted || 0) > 0
                text: qsTr("Showing the first 200 issues; %1 more are not shown.").arg(window.importUndoPreview.issuesOmitted || 0)
                color: Theme.warningColor
                wrapMode: Text.Wrap
            }
            ListView {
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                model: window.importUndoPreview.issues || []
                delegate: Text {
                    required property var modelData
                    width: ListView.view.width
                    text: qsTr("QSO %1 · %2 · %3").arg(modelData.qsoId).arg(modelData.call || "—").arg(modelData.reason)
                    color: Theme.textPrimary
                    wrapMode: Text.Wrap
                }
                ScrollBar.vertical: ScrollBar { }
            }
            Text {
                Layout.fillWidth: true
                visible: (window.importUndoPreview.errors || []).length > 0
                text: (window.importUndoPreview.errors || []).join("\n")
                color: Theme.warningColor
                wrapMode: Text.Wrap
                maximumLineCount: 3
                elide: Text.ElideRight
            }
            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                GlassButton { text: qsTr("Cancel"); onClicked: undoImportDialog.reject() }
                GlassButton {
                    text: qsTr("Undo last import")
                    enabled: window.importUndoPreview.batchId > 0 && !window.importUndoPreview.cancelled
                             && (window.importUndoPreview.errors || []).length === 0
                    onClicked: undoImportDialog.accept()
                }
            }
        }
    }
    // Una finestra del programma, come le altre: un Dialog di stile resta
    // chiaro anche con i temi scuri (Ocean Blue) e il testo non si legge.
    DialogFrame {
        id: importPreviewDialog
        title: qsTr("Import preview")
        dialogKey: "import-preview"
        dotColor: Theme.primaryColor
        width: 700
        height: 430
        onOpened: importKeepDuplicates.checked = false
        onAccepted: {
            if (importKeepDuplicates.checked) decolog.importAdifKeepingPossibleDuplicates(window.pendingImport)
            else decolog.importAdif(window.pendingImport)
        }
        onRejected: decolog.cancelImportPreview()
        body: ColumnLayout {
            anchors.margins: 16
            spacing: 10
            Flickable {
                id: importPreviewScroll
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                contentWidth: width
                contentHeight: importPreviewContent.implicitHeight
                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
                Column {
                    id: importPreviewContent
                    width: importPreviewScroll.width
                    spacing: 10
            Text {
                id: importPreviewMessage
                width: parent.width
                wrapMode: Text.Wrap
                text: window.importPreview.ok
                      ? qsTr("%1 records read from %2. The reviewed snapshot will be imported.\nEstimated result: %3 new · %4 duplicates · %5 rejected.\nQSL status: %6 · incomplete UTC: %7.\nAdditional fields found (review mapping after import): %8")
                          .arg(window.importPreview.read).arg(window.importPreview.kind || "file")
                          .arg(window.importPreview.estimatedInserted || 0)
                          .arg(window.importPreview.estimatedDuplicates || 0)
                          .arg(window.importPreview.estimatedInvalid || 0)
                          .arg(window.importPreview.qslRecords).arg(window.importPreview.missingUtc)
                          .arg((window.importPreview.extraFields || []).join(", ") || qsTr("none"))
                      : qsTr("Cannot preview this import: %1").arg(window.importPreview.error || qsTr("unknown error"))
                color: Theme.textPrimary
            }
            Text {
                id: unterminatedImportNotice
                width: parent.width
                visible: !!window.importPreview.ok && !!window.importPreview.unterminatedRecord
                text: qsTr("The last ADIF record has no end marker. Check the source file for truncation before importing.")
                color: Theme.warningColor
                wrapMode: Text.Wrap
            }
            Text {
                id: csvUnmappedNotice
                objectName: "csvUnmappedNotice"
                width: parent.width
                visible: !!window.importPreview.ok && (window.importPreview.csvUnmappedRecords || 0) > 0
                wrapMode: Text.Wrap; textFormat: Text.PlainText; color: Theme.warningColor
                text: qsTr("Unrecognized CSV columns in %1 record(s) are preserved as additional data and are not mapped to log fields. Column numbers and headings (up to 100): %2")
                    .arg(window.importPreview.csvUnmappedRecords).arg((window.importPreview.csvUnmappedColumns || []).join(", "))
            }
            Text {
                id: n1mmUnmappedNotice
                width: parent.width
                visible: !!window.importPreview.ok && (window.importPreview.n1mmUnmappedRecords || 0) > 0
                wrapMode: Text.Wrap; textFormat: Text.PlainText; color: Theme.warningColor
                text: qsTr("Unrecognized N1MM columns in %1 record(s) are preserved as additional data and are not mapped to log fields. Column numbers and names (up to 100): %2")
                    .arg(window.importPreview.n1mmUnmappedRecords).arg((window.importPreview.n1mmUnmappedColumns || []).join(", "))
            }
            Text {
                width: parent.width
                visible: !!window.importPreview.ok && (window.importPreview.mappedFields || []).length > 0
                wrapMode: Text.Wrap
                color: Theme.textSecondary
                text: qsTr("Program-field mappings detected in the source (including records that may be rejected or duplicates):\n%1").arg((window.importPreview.mappedFields || []).join("\n"))
            }
            Text {
                width: parent.width
                visible: !!window.importPreview.ok && (window.importPreview.missingUtc || 0) > 0
                text: qsTr("Records with incomplete UTC will be rejected during import.")
                color: Theme.warningColor
                wrapMode: Text.Wrap
            }
            CheckBox {
                id: importKeepDuplicates
                width: parent.width
                visible: !!window.importPreview.ok && (window.importPreview.estimatedDuplicates || 0) > 0
                text: qsTr("Keep all possible duplicates")
            }
            Text {
                width: parent.width; visible: importKeepDuplicates.visible
                wrapMode: Text.Wrap; color: Theme.warningColor
                text: importKeepDuplicates.checked
                    ? qsTr("This imports all valid records, including possible duplicates. Estimated: %1 new · %2 rejected. Review duplicates afterward.").arg((window.importPreview.estimatedInserted || 0) + (window.importPreview.estimatedDuplicates || 0)).arg(window.importPreview.estimatedInvalid || 0)
                    : qsTr("Possible duplicates are skipped and may contain different information. Select the option above to keep all valid records for review.")
            }
                }
            }
            RowLayout {
                id: importPreviewActions
                Layout.fillWidth: true
                spacing: 8
                Item { Layout.fillWidth: true }
                GlassButton {
                    text: qsTr("Cancel")
                    onClicked: importPreviewDialog.reject()
                }
                GlassButton {
                    id: importPreviewConfirm
                    text: qsTr("Import")
                    tone: Theme.accentColor
                    enabled: !!window.importPreview.ok
                    onClicked: importPreviewDialog.accept()
                }
            }
        }
    }
    FileDialog {
        id: exportDialog
        title: qsTr("Export ADIF")
        fileMode: FileDialog.SaveFile
        defaultSuffix: "adi"
        nameFilters: [qsTr("ADIF files (*.adi)")]
        onAccepted: decolog.exportAdif(selectedFile)
    }
    ExportPeriodDialog { id: exportPeriodDialog }
    SpotDialog { id: spotDialog }

    // Queste finestre nascono quando servono e muoiono quando si chiudono. Il
    // Loader si spegne con Qt.callLater e non dentro l'onClosing: spegnerlo li'
    // vuol dire distruggere la finestra mentre sta ancora chiudendosi, ed e' il
    // genere di cosa che fa cadere il programma invece di chiudere una finestra.
    Loader {
        id: statsWindow
        active: false
        sourceComponent: StatsWindow {
            onClosing: Qt.callLater(function () { statsWindow.active = false })
        }
    }

    Loader {
        id: rotorWindow
        active: false
        sourceComponent: RotorWindow {
            onClosing: Qt.callLater(function () {
                if (!window.quitting && window.isPanelDetached("rotor"))
                    window.attachPanel("rotor")
                rotorWindow.active = false
            })
        }
    }

    Loader {
        id: contestWindow
        active: false
        sourceComponent: ContestWindow {
            onClosing: Qt.callLater(function () { contestWindow.active = false })
        }
    }

    Loader {
        id: cardsWindow
        active: false
        sourceComponent: QslCardsWindow {
            onClosing: Qt.callLater(function () { cardsWindow.active = false })
        }
    }

    Loader {
        id: clusterWindow
        property int tab: 0
        property bool contestMode: false
        active: false
        sourceComponent: ClusterWindow {
            tab: clusterWindow.tab
            contestMode: clusterWindow.contestMode
            onClosing: Qt.callLater(function () {
                if (!window.quitting)
                    clusterWindow.active = false
            })
        }
    }

    Timer {
        id: scpProbe
        property string call: ""
        interval: 1500
        onTriggered: {
            const p = contestLayout.panelFor("contest")
            if (p && p.item)
                p.item.pickSpot(call, "", "")
        }
    }

    // La chat ON4KST, in una finestra sua.
    Loader {
        id: chatWindow
        active: false
        sourceComponent: ChatWindow {
            onClosing: Qt.callLater(function () { chatWindow.active = false })
        }
    }
    function openChat() {
        chatWindow.active = true
        if (chatWindow.item) {
            chatWindow.item.raise()
            chatWindow.item.requestActivate()
        }
    }

    Loader {
        id: popWindow
        active: false
        sourceComponent: LogbookWindow {
            onClosing: Qt.callLater(function () { popWindow.active = false })
        }
    }

    // Una finestra per ogni pannello staccato: nasce quando si stacca, muore
    // quando si riaggancia o si chiude. Il modello e' un ListModel tenuto in
    // pari riga per riga, non la lista calcolata: con una lista JS ogni
    // cambiamento faceva rinascere *tutte* le finestre — quelle gia' aperte
    // sparivano e tornavano altrove, svuotate di quello che avevano dentro.
    // Quando si chiude il programma le finestre staccate si chiudono anche
    // loro, ma quella non e' una richiesta di riagganciare: senza questo, uscire
    // da DecoDXLog riportava dentro tutti i pannelli e la volta dopo li si
    // ritrovava nella finestra principale.
    property bool quitting: false
    // Cambiare detachedPanels distrugge/crea delegate di Instantiator. Durante
    // quella transizione onClosing della finestra nativa puo' arrivare di
    // nuovo e riagganciare subito il pannello appena staccato (o viceversa).
    // Il guard evita che una singola azione venga applicata due volte.
    property bool panelStateTransition: false
    property bool syncingDetachedWindows: false

    function finishPanelStateTransition() {
        Qt.callLater(function () { window.panelStateTransition = false })
    }

    Connections {
        target: Qt.application
        function onAboutToQuit() {
            window.quitting = true
            window.persistDetachedWindowState()
        }
    }

    ListModel {
        id: detachedModel
        // All'avvio le finestre staccate sono quelle dell'ultima volta.
        Component.onCompleted: window.syncDetachedWindows()
    }

    function syncDetachedWindows() {
        window.syncingDetachedWindows = true
        const wanted = window.panelListOf(layout.detachedPanels)
                             .filter(function (key) { return key !== "rotor" })
        if (window.isPanelDetached("rotor"))
            window.openRotor()
        // Prima via quelle che non servono piu', poi dentro quelle nuove: cosi'
        // le finestre che restano non vengono nemmeno sfiorate.
        for (let i = detachedModel.count - 1; i >= 0; --i) {
            if (wanted.indexOf(detachedModel.get(i).key) < 0)
                detachedModel.remove(i)
        }
        for (let j = 0; j < wanted.length; ++j) {
            let there = false
            for (let k = 0; k < detachedModel.count; ++k) {
                if (detachedModel.get(k).key === wanted[j]) {
                    there = true
                    break
                }
            }
            if (!there)
                detachedModel.append({key: wanted[j]})
        }
        Qt.callLater(function () { window.syncingDetachedWindows = false })
    }

    Connections {
        target: layout
        function onDetachedPanelsChanged() { window.syncDetachedWindows() }
    }

    // La finestra di un pannello staccato, per spostarla o portarla davanti.
    function panelWindowFor(key) {
        for (let i = 0; i < detachedModel.count; ++i) {
            if (detachedModel.get(i).key === key)
                return detachedWindows.objectAt(i)
        }
        return null
    }
    function raisePanel(key) {
        const win = window.panelWindowFor(key)
        if (win) {
            win.raise()
            win.requestActivate()
        }
    }

    function persistDetachedWindowState() {
        for (let i = 0; i < detachedWindows.count; ++i) {
            const win = detachedWindows.objectAt(i)
            if (win && win.persistPlacement)
                win.persistPlacement()
        }
        if (contestLayout && contestLayout.persistFloatingWindows)
            contestLayout.persistFloatingWindows()
        if (rotorWindow.item && rotorWindow.item.persistPlacement)
            rotorWindow.item.persistPlacement()
        if (clusterWindow.item && clusterWindow.item.persistPlacement)
            clusterWindow.item.persistPlacement()
        // hiddenPanels/detachedPanels descrivono lo stato che deve tornare al
        // prossimo avvio. Lo si scrive prima di Qt.quit(), non affidandosi
        // all'ordine con cui QML distrugge finestre e Settings.
        layout.sync()
    }

    Instantiator {
        id: detachedWindows
        model: detachedModel
        delegate: PanelWindow {
            required property string key
            panelKey: key
            panelTitle: window.panelTitle(key)
            panelSource: window.panelSource(key)
            // Quelli del contest vivono solo in finestra: riagganciarli
            // vorrebbe dire farli sparire, perche' nella disposizione della
            // finestra principale non hanno un posto.
            dockable: !window.isWindowOnly(key)
            // La X di una finestra staccata riaggancia il pannello. Ma quando a
            // chiudersi e' tutto il programma, la finestra si chiude lo stesso e
            // quello non e' un riaggancio: prima tornavano dentro tutti.
            onClosing: {
                if (window.quitting || window.panelStateTransition || window.syncingDetachedWindows)
                    return
                if (window.isWindowOnly(panelKey))
                    window.closePanel(panelKey)
                else
                    window.attachPanel(panelKey)
            }
            onAttachRequested: window.attachPanel(panelKey)
            onCloseRequested: window.closePanel(panelKey)
            onOpenQsoRequested: (id) => window.openQso(id)
            onAwardRequested: (id) => awardsDialog.openAt(id)
            onClusterRequested: (tab) => window.openCluster(tab)
            onStatsRequested: window.openStats()
            onRotorRequested: window.openRotor()
            onContestRequested: window.openContest()
        }
    }

    // ── Il menu dei pannelli ────────────────────────────────────────────────
    Popup {
        id: panelsPopup
        // Deve restare nell'overlay della finestra principale. Popup.Window
        // crea una QWindow separata che su alcune combinazioni Qt/KDE finisce
        // dietro la finestra principale: il menu sembra aperto, ma i suoi
        // comandi non sono raggiungibili. Item mantiene coordinate e input
        // nello stesso scene graph dei pannelli.
        popupType: Popup.Item
        parent: Overlay.overlay
        // Per il normale pulsante della barra in alto il menu deve comparire
        // subito sotto al pulsante. Il fallback resta utile ai comandi da menu,
        // alle scorciatoie e alle prove senza mouse.
        property Item opener: null
        function placeNearOpener() {
            const margin = 8
            const menuHeight = height > 0 ? height : implicitHeight
            let targetX = window.width - width - 16
            let targetY = 72

            if (opener) {
                const below = opener.mapToItem(Overlay.overlay, 0, opener.height + 6)
                targetX = below.x
                targetY = below.y
                // Se non entra sotto, lo mettiamo sopra al comando. Su uno
                // schermo molto basso il margine superiore e' piu' utile che
                // lasciarne una parte fuori dalla finestra.
                if (targetY + menuHeight > window.height - margin)
                    targetY = opener.mapToItem(Overlay.overlay, 0, -menuHeight - 6).y
            }

            const maxX = Math.max(margin, window.width - width - margin)
            const maxY = Math.max(margin, window.height - menuHeight - margin)
            x = Math.round(Math.max(margin, Math.min(targetX, maxX)))
            y = Math.round(Math.max(margin, Math.min(targetY, maxY)))
        }
        function openFrom(openerItem) {
            opener = openerItem || null
            placeNearOpener()
            open()
            // Il contenuto puo' calcolare l'altezza definitiva soltanto al
            // primo frame: rifacciamo il clamp senza far dipendere il risultato
            // dal compositor o dal sistema operativo.
            Qt.callLater(placeNearOpener)
        }
        onOpened: placeNearOpener()
        width: 320
        padding: 12
        modal: false
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        background: Rectangle { color: Theme.panelColor; border.color: Theme.glassBorder; radius: 6 }

        ColumnLayout {
            anchors.fill: parent
            spacing: 6

            Text {
                text: qsTr("PANELS")
                color: Theme.secondaryColor
                font.family: Theme.monoFamily
                font.pixelSize: 11
                font.bold: true
            }
            Text {
                Layout.fillWidth: true
                text: qsTr("Click a panel to close it or bring it back. The arrow detaches it into "
                           + "a window of its own; a closed panel frees its space instead of leaving a hole.")
                color: Theme.textSecondary
                font.pixelSize: 11
                wrapMode: Text.Wrap
            }

            // In gara l'elenco e' quello della lavagna: prima comandava la
            // disposizione di tutti i giorni, che in gara e' spenta, e i clic
            // non facevano niente.
            Repeater {
                // Fuori dalla gara score/rate/contest sono pannelli contest-only
                // e non hanno una casella nella lavagna. Il cluster e' invece
                // una finestra propria, ma resta qui con lo stesso stato del
                // comando Cluster in alto, cosi' si puo' riaprire dopo una X.
                model: window.contestModeOn ? contestLayout.allKeys
                                             : window.boardKeys.concat(["cluster", "dvk"])
                delegate: Rectangle {
                    id: panelRow
                    required property string modelData
                    readonly property bool normalWindowOnly: !window.contestModeOn
                                                              && window.isWindowOnly(panelRow.modelData)
                    readonly property bool closed: window.contestModeOn
                                                   ? !contestLayout.isShown(panelRow.modelData)
                                                   : panelRow.modelData === "cluster"
                                                     ? !clusterWindow.active
                                                     : panelRow.normalWindowOnly
                                                       ? !window.isPanelDetached(panelRow.modelData)
                                                     : window.isPanelHidden(panelRow.modelData)
                    readonly property bool floating: window.contestModeOn
                                                     ? contestLayout.isFloating(panelRow.modelData)
                                                     : panelRow.modelData === "cluster"
                                                       ? false : window.isPanelDetached(panelRow.modelData)
                    Layout.fillWidth: true
                    implicitHeight: 26
                    radius: 4
                    color: rowArea.containsMouse ? Theme.glassOverlay : "transparent"

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 6
                        anchors.rightMargin: 4
                        spacing: 8

                        Rectangle {
                            implicitWidth: 8
                            implicitHeight: 8
                            radius: 4
                            color: panelRow.closed ? Theme.borderColor : Theme.accentColor
                        }
                        Text {
                            Layout.fillWidth: true
                            text: window.panelTitle(panelRow.modelData)
                            color: panelRow.closed ? Theme.textSecondary : Theme.textPrimary
                            font.pixelSize: 12
                            elide: Text.ElideRight
                        }
                        Text {
                            text: !window.contestModeOn ? window.panelState(panelRow.modelData)
                                  : panelRow.closed ? qsTr("closed")
                                  : panelRow.floating ? qsTr("window") : qsTr("docked")
                            color: Theme.textSecondary
                            font.family: Theme.monoFamily
                            font.pixelSize: 10
                        }
                        PanelControl {
                            visible: !panelRow.normalWindowOnly
                            glyph: panelRow.floating ? "↩" : "⤢"
                            hint: panelRow.floating
                                  ? qsTr("Put it back in the main window")
                                  : qsTr("Detach it into its own window")
                            onClicked: {
                                if (window.contestModeOn) {
                                    if (panelRow.closed)
                                        contestLayout.setShown(panelRow.modelData, true)
                                    contestLayout.setFloating(panelRow.modelData, !panelRow.floating)
                                } else if (panelRow.modelData === "cluster") {
                                    window.togglePanel(panelRow.modelData)
                                } else if (panelRow.floating) {
                                    window.attachPanel(panelRow.modelData)
                                } else {
                                    window.detachPanel(panelRow.modelData)
                                }
                                panelsPopup.close()
                            }
                        }
                    }

                    MouseArea {
                        id: rowArea
                        anchors.fill: parent
                        anchors.rightMargin: panelRow.normalWindowOnly ? 0 : 24
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            if (window.contestModeOn)
                                contestLayout.toggle(panelRow.modelData)
                            else
                                window.togglePanel(panelRow.modelData)
                            panelsPopup.close()
                        }
                    }
                }
            }

            Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.borderSoft }
            Text {
                Layout.fillWidth: true
                text: qsTr("Operational presets")
                color: Theme.secondaryColor
                font.family: Theme.monoFamily
                font.pixelSize: 11
                font.bold: true
            }
            Text {
                Layout.fillWidth: true
                text: qsTr("Choose a starting layout; your current layout is changed only after selection.")
                color: Theme.textSecondary
                font.pixelSize: 10
                wrapMode: Text.Wrap
            }
            Repeater {
                model: window.operationalPresets
                delegate: GlassButton {
                    required property var modelData
                    Layout.fillWidth: true
                    text: modelData.title
                    buttonHeight: 23
                    fontPixelSize: 10
                    onClicked: {
                        window.applyOperationalPreset(modelData)
                        panelsPopup.close()
                    }
                }
            }
            Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.borderSoft }
            GlassButton {
                Layout.alignment: Qt.AlignRight
                text: qsTr("Restore the default layout")
                buttonHeight: 24
                fontPixelSize: 11
                onClicked: {
                    if (window.contestModeOn)
                        contestLayout.resetLayout()
                    else
                        window.resetPanels()
                    panelsPopup.close()
                }
            }
        }
    }

    // Il menu che esce col tasto destro sulla testata di un pannello: quello
    // che si puo' fare alla disposizione, li' dove la si guarda.
    StyledMenu {
        id: layoutMenu
        property string key: ""
        function openAt(panelKey, screenX, screenY) {
            layoutMenu.key = panelKey
            const p = window.contentItem.mapFromGlobal(screenX, screenY)
            layoutMenu.popup(window.contentItem, p.x, p.y)
        }

        StyledMenuItem {
            text: layout.layoutLocked ? qsTr("Unlock the layout") : qsTr("Lock the layout")
            onTriggered: layout.layoutLocked = !layout.layoutLocked
        }
        MenuSeparator { contentItem: Rectangle { implicitHeight: 1; color: Theme.borderSoft } }
        StyledMenuItem {
            text: qsTr("Detach this panel into its own window")
            enabled: layoutMenu.key.length > 0 && !window.isPanelDetached(layoutMenu.key)
            onTriggered: window.detachPanel(layoutMenu.key)
        }
        StyledMenuItem {
            text: qsTr("Close this panel")
            enabled: layoutMenu.key.length > 0
            onTriggered: window.closePanel(layoutMenu.key)
        }
        MenuSeparator { contentItem: Rectangle { implicitHeight: 1; color: Theme.borderSoft } }
        StyledMenuItem {
            text: qsTr("Panels…")
            onTriggered: panelsPopup.openFrom(null)
        }
        StyledMenuItem {
            text: qsTr("Restore the default layout")
            onTriggered: window.resetPanels()
        }
    }

    Shortcut { sequence: "Ctrl+N"; onActivated: newQsoDialog.open() }
    Shortcut { sequence: "Ctrl+F"; onActivated: window.focusSearch() }
    Shortcut { sequence: "Ctrl+,"; onActivated: setupDialog.open() }
    // Se il menu ⚙ o le impostazioni non si aprono piu', questo chiude i popup
    // rimasti aperti sopra la finestra e lascia nel registro (avvisi.log) cosa
    // c'era: e' la traccia che serve per trovare la causa.
    Shortcut {
        sequence: "Ctrl+Shift+Esc"
        onActivated: {
            const overlay = window.contentItem.Overlay.overlay
            let closed = 0
            const lists = [overlay ? overlay.children : [], overlay ? overlay.data : []]
            for (const list of lists) {
                for (let i = 0; i < list.length; ++i) {
                    const c = list[i]
                    if (c && c.opened === true && typeof c.close === "function") {
                        console.warn("sblocco: popup aperto", c.objectName || String(c), "modale", c.modal)
                        c.close()
                        closed++
                    }
                }
            }
            console.warn("sblocco: chiusi", closed, "popup")
        }
    }
    Shortcut { sequence: "Ctrl+I"; onActivated: importSourceGuide.open() }
    Shortcut { sequence: "Ctrl+E"; onActivated: exportDialog.open() }
    Shortcut { sequence: "Ctrl+K"; onActivated: window.openCluster(0) }
    Shortcut { sequence: "Ctrl+T"; onActivated: activationDialog.openDialog() }
    Shortcut { sequence: "Ctrl+Shift+T"; onActivated: window.openContest() }
    Shortcut { sequence: "Ctrl+R"; onActivated: window.openRotor() }

    AccessibleViewport {
        minimumContentWidth: Theme.increasedSpacing ? 1280 : 1100
        minimumContentHeight: Theme.increasedSpacing ? 740 : 640
        ColumnLayout {
            anchors.fill: parent
            spacing: 0

            TopBar {
                id: topBar
                Layout.fillWidth: true
                onSetupRequested: setupDialog.open()
                onLogsRequested: logsDialog.openDialog()
                onImportRequested: importSourceGuide.open()
                onUndoImportRequested: decolog.previewImportUndo()
                onExportRequested: exportDialog.open()
                onExportPeriodRequested: exportPeriodDialog.openDialog()
                onSpotRequested: spotDialog.openCurrent()
                onAwardsRequested: awardsDialog.openAt("")
                onVuccRequested: awardsDialog.openVucc()
                onMarathonRequested: awardsDialog.openMarathon()
                onClusterRequested: window.openCluster(0)
                onActivationRequested: activationDialog.openDialog()
                onRadioNetRequested: radioNetDialog.open()
                onRoverRequested: roverDialog.open()
                onHistoricalEntryRequested: historicalQsoDialog.open()
                onPredictRequested: predictDialog.open()
                contestModeOn: window.contestModeOn
                contestOpenPanels: contestLayout.shownList
                onContestCommand: (what, arg) => window.deskDo(what, arg)
                onProfilesRequested: profilesDialog.open()
                closedPanels: window.contestModeOn
                              ? contestLayout.allKeys.filter(k => !contestLayout.isShown(k)).length
                              : window.hiddenPanels.length
                onPanelsRequested: function(opener) {
                    if (panelsPopup.opened)
                        panelsPopup.close()
                    else
                        panelsPopup.openFrom(opener)
                }
                onAboutRequested: aboutDialog.open()
                onChatRequested: window.openChat()
                onTrafficRequested: trafficWindow.open()
                onLogFolderRequested: decolog.openDatabaseFolder()
                onQuitRequested: { window.quitting = true; Qt.quit() }
            }

            // Lo spazio delle lavagne: quella di tutti i giorni e quella della
            // gara ci stanno sopra, una alla volta.
            Item {
                id: boardArea
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.margins: 8
            }

            StatusRail {
                id: statusRail
                Layout.fillWidth: true
                onWorldClockRequested: worldClockWindow.opened ? worldClockWindow.close() : worldClockWindow.open()
            }
        }
    }

    // L'orologio mondiale in grande, sopra a tutto.
    WorldClockWindow {
        id: worldClockWindow
        opener: statusRail.clockButton
    }
    // A finestra ridotta a icona l'orologio si ferma: nessuno lo guarda.
    Binding {
        target: decolog.worldClock
        property: "active"
        value: window.visibility !== Window.Minimized && window.visibility !== Window.Hidden
    }

    // La lavagna di tutti i giorni.
    ContestLayout {
        id: mainBoard
        contestMode: false
        external: true
        settingsCategory: "layout/mainboard"
        allKeys: window.boardKeys
        defaultKeys: window.boardKeys.filter(k => k !== "cw" && k !== "bandmap" && k !== "decodium" && k !== "decfull" && k !== "decsig" && k !== "dxcalendar")
        // Come la disposizione di prima: l'inserimento a sinistra, il log al
        // centro, la colonna di destra, la fascia delle schede in basso.
        defaultGeometry: ({
            newqso:   { x: 0.00, y: 0.00, w: 0.21, h: 0.68 },
            logbook:  { x: 0.21, y: 0.00, w: 0.57, h: 0.68 },
            callinfo: { x: 0.78, y: 0.00, w: 0.22, h: 0.30 },
            rotor:    { x: 0.78, y: 0.30, w: 0.22, h: 0.36 },
            map:      { x: 0.78, y: 0.66, w: 0.22, h: 0.34 },
            cw:       { x: 0.50, y: 0.30, w: 0.28, h: 0.38 },
            tabs:     { x: 0.00, y: 0.68, w: 0.60, h: 0.32 },
            ft2:      { x: 0.60, y: 0.68, w: 0.18, h: 0.32 },
            bandmap:  { x: 0.60, y: 0.00, w: 0.18, h: 0.68 },
            dxcalendar: { x: 0.24, y: 0.10, w: 0.50, h: 0.70 },
            decodium: { x: 0.50, y: 0.30, w: 0.28, h: 0.38 },
            decfull:  { x: 0.00, y: 0.68, w: 0.40, h: 0.32 },
            decsig:   { x: 0.40, y: 0.68, w: 0.30, h: 0.32 }
        })
        externalShown: window.boardKeys.filter(k => !window.isPanelHidden(k))
        externalFloating: window.detachedPanels
        locked: layout.layoutLocked
        emptyText: qsTr("All the panels are closed: open them again from Panels, up in the bar.")
        floatingText: qsTr("All the panels are in their own windows: ↩ in a panel brings it back here.")
        titleOf: (key) => window.panelTitle(key)
        parent: boardArea
        anchors.fill: parent
        visible: !window.contestModeOn
        onCloseRequested: (key) => window.closePanel(key)
        onDetachRequested: (key) => window.detachPanel(key)
        onMenuRequested: (key, x, y) => layoutMenu.openAt(key, x, y)
        onExpandRequested: newQsoDialog.open()
        onOpenQso: (id) => window.openQso(id)
        onAwardRequested: (id) => awardsDialog.openAt(id)
        onClusterRequested: (tab) => window.openCluster(tab)
        onStatsRequested: window.openStats()
        onRotorRequested: window.openRotor()
        onContestRequested: window.openContest()
    }

    // La modalita' contest: la lavagna dei pannelli della gara, al posto di
    // quella di tutti i giorni.
    ContestLayout {
        id: contestLayout
        quitting: window.quitting
        titleOf: (key) => window.panelTitle(key)
        Component.onCompleted: window.settleContestMode()
        parent: boardArea
        anchors.fill: parent
        z: 20
        visible: window.contestModeOn
        onOpenQso: (id) => window.openQso(id)
        onAwardRequested: (id) => awardsDialog.openAt(id)
        onClusterRequested: (tab) => window.openCluster(tab)
        onStatsRequested: window.openStats()
        onRotorRequested: window.openRotor()
        onContestRequested: window.openContest()
    }

    // Il biglietto d'avvio, sopra tutto: chi lo fa, con che cosa, e il caffe'.
    Loader {
        id: startupBadgeLoader
        anchors.fill: parent
        z: 10000
        active: startupBadge
        sourceComponent: StartupBadge {
            onFinished: {
                startupBadgeLoader.active = false
                if (decolog.logs.askAtStart)
                    logsDialog.openDialog()
            }
        }
        onLoaded: item.forceActiveFocus()
    }
}
