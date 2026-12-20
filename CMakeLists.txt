cmake_minimum_required(VERSION 3.21)

project(DecoDXLog
    VERSION 1.17.88
    DESCRIPTION "Station logbook for the Decodium family"
    LANGUAGES C CXX)

# Identita' della distribuzione: il fork pubblico e l'upstream possono avere
# la stessa versione ma non sono intercambiabili per aggiornamenti e chiavi.
set(DECODXLOG_DISTRIBUTION_REPOSITORY "elisir80/DecodxLog" CACHE STRING
    "Repository identity embedded in diagnostics and capability manifests")
execute_process(
    COMMAND git rev-parse --short=12 HEAD
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    OUTPUT_VARIABLE DECODXLOG_GIT_COMMIT
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET)
if(NOT DECODXLOG_GIT_COMMIT)
    set(DECODXLOG_GIT_COMMIT "unknown")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

option(DECODXLOG_BUILD_TESTS "Build the unit tests" ON)
option(DECODXLOG_BUILD_TOOLS "Build the command-line tools (UDP simulator)" ON)
# The Cloud can synchronize ordinary settings without OpenSSL, but portable
# credentials need the client-side AES-256-GCM vault.  Release/CI workflows turn
# this on so a package can never be published with that capability silently
# disabled.  Developers may leave it off for a deliberately minimal build.
option(DECODXLOG_REQUIRE_OPENSSL
       "Fail configuration when OpenSSL is unavailable (required for portable Cloud credentials)"
       OFF)
# Il decodificatore CW CTC (rete neurale, da Morsecodium): richiede ONNX Runtime. Spento di
# default: il programma distribuito non lo include finche' non si decide di farlo.
option(DECODXLOG_CTC_ONNX "Build the neural CW decoder (CTC, needs ONNX Runtime)" OFF)
set(ONNXRUNTIME_DIR "" CACHE PATH "ONNX Runtime root (contains include/ and lib/), for DECODXLOG_CTC_ONNX")

if(DECODXLOG_CTC_ONNX)
    set(DECODXLOG_CTC_ONNX_JSON true)
else()
    set(DECODXLOG_CTC_ONNX_JSON false)
endif()
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/DecoDXLogCapabilities.json.in"
    "${CMAKE_CURRENT_BINARY_DIR}/decodxlog-capabilities.json"
    @ONLY)

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Network Sql Gui Qml Quick QuickControls2 Multimedia WebSockets Positioning Location SerialPort LinguistTools)
qt_standard_project_setup(REQUIRES 6.5)
if(QT_KNOWN_POLICY_QTP0004)
    qt_policy(SET QTP0004 NEW)
endif()

# ── decodium-ui ───────────────────────────────────────────────────────────────
# Tema e componenti della famiglia Decodium. Sta in libs/ perche' e' pensato per
# uscire da qui e diventare un modulo condiviso con Decodium e DecoRTTY (Fase 0,
# §4.2): nulla la' dentro sa di DecoDXLog.
add_subdirectory(libs/decodium-ui)

# ── ggmorse ───────────────────────────────────────────────────────────────────
# Il decodificatore Morse di Georgi Gerganov (MIT), copiato in libs/ggmorse:
# otto file, nessuna dipendenza. GGMORSE_QUIET gli toglie le stampe su stdout —
# il testo ce lo prendiamo da takeRxData().
add_library(ggmorse STATIC
    libs/ggmorse/src/ggmorse.cpp
    libs/ggmorse/src/resampler.cpp
)
target_include_directories(ggmorse PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/libs/ggmorse/include)
target_compile_definitions(ggmorse PRIVATE GGMORSE_QUIET)
set_target_properties(ggmorse PROPERTIES POSITION_INDEPENDENT_CODE ON)

# ── Monocypher ────────────────────────────────────────────────────────────────
# La firma Ed25519 degli aggiornamenti (Loup Vaillant, BSD-2 o CC-0), copiata in
# libs/monocypher: quattro file C, nessuna dipendenza, uguale su ogni sistema.
add_library(monocypher STATIC
    libs/monocypher/monocypher.c
    libs/monocypher/monocypher-ed25519.c
)
target_include_directories(monocypher PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/libs/monocypher)
set_target_properties(monocypher PROPERTIES POSITION_INDEPENDENT_CODE ON C_STANDARD 99)

# ── Core ──────────────────────────────────────────────────────────────────────
# Niente GUI: ADIF, database e protocollo UDP si provano da soli e serviranno
# anche a strumenti senza finestra (import da riga di comando, sync).
add_library(decolog_core STATIC
    src/core/Activation.cpp
    src/core/ContestAudioFile.cpp
    src/core/ContestAudioFile.h
    src/core/SotaCatalogue.cpp
    src/core/PotaCatalogue.cpp
    src/core/Activation.h
    src/core/PredictPassPlanner.cpp
    src/core/PredictPassPlanner.h
    src/core/PredictPassSchedule.cpp
    src/core/PredictPassSchedule.h
    src/core/Tle.cpp
    src/core/Tle.h
    src/core/PredictTracker.cpp
    src/core/PredictTracker.h
    src/core/RoverSession.cpp
    src/core/RoverSession.h
    src/core/TesseractOcr.cpp
    src/core/TesseractOcr.h
    src/core/QslOcrSearch.cpp
    src/core/QslOcrSearch.h
    src/core/QslOcrAcquisition.cpp
    src/core/QslOcrAcquisition.h
    src/core/RadioNet.cpp
    src/core/RadioNet.h
    src/core/Adif.cpp
    src/core/Adif.h
    src/core/Awards.cpp
    src/core/Awards.h
    src/core/QslPlanner.cpp
    src/core/QslPlanner.h
    src/core/ActivityReport.cpp
    src/core/ActivityReport.h
    src/core/DxCampaign.cpp
    src/core/DxCampaign.h
    src/core/Bands.cpp
    src/core/Bands.h
    src/core/Cabrillo.cpp
    src/core/Dates.cpp
    src/core/Dates.h
    src/core/Cabrillo.h
    src/core/Callbook.cpp
    src/core/Callbook.h
    src/core/CallbookProfileVerifier.cpp
    src/core/CallbookProfileVerifier.h
    src/core/EqslMemberList.cpp
    src/core/EqslMemberList.h
    src/core/CloudSettings.cpp
    src/core/TranslationAnchors.cpp
    src/core/SettingsTransfer.cpp
    src/core/LotwReportText.cpp
    src/core/LotwReportText.h
    src/core/CloudSettings.h
    src/core/CloudSync.cpp
    src/core/CloudSync.h
    src/core/CqMarathon.cpp
    src/core/CqMarathon.h
    src/core/Vucc.cpp
    src/core/Vucc.h
    src/core/Countries.cpp
    src/core/Countries.h
    src/core/DecoLinkServer.cpp
    src/core/DecoLinkServer.h
    src/core/DecodeText.cpp
    src/core/DecodeText.h
    src/core/DecoPortLog.cpp
    src/core/DecoPortLog.h
    src/core/DecoPortMonitor.cpp
    src/core/DecoPortMonitor.h
    src/core/ClusterConnection.cpp
    src/core/ClusterConnection.h
    src/core/ConnectionProbe.cpp
    src/core/ConnectionProbe.h
    src/core/Diagnostics.cpp
    src/core/Diagnostics.h
    src/core/CredentialStore.cpp
    src/core/CredentialStore.h
    src/core/CredentialTransfer.cpp
    src/core/CredentialTransfer.h
    src/core/CredentialTransferJob.cpp
    src/core/CredentialTransferJob.h
    src/core/MailSender.cpp
    src/core/MailSender.h
    src/core/Maidenhead.cpp
    src/core/UsCallZones.cpp
    src/core/UsCallZones.h
    src/core/Modes.cpp
    src/core/Modes.h
    src/core/NewQsoFields.cpp
    src/core/DerivedFields.cpp
    src/core/NewQsoFields.h
    src/core/CwDecoder.cpp
    src/core/CwCalls.cpp
    src/core/CwCalls.h
    src/core/CwSkimmer.cpp
    src/core/CwSkimmer.h
    src/core/CtcDecoder.cpp
    src/core/CtcDecoder.h
    src/core/MorseTables.cpp
    src/core/MorseTables.h
    src/core/Lexicon.cpp
    src/core/Lexicon.h
    src/core/CwKeyer.cpp
    src/core/CwKeyer.h
    src/core/Gs232.cpp
    src/core/Gs232.h
    src/core/Prosistel.cpp
    src/core/Prosistel.h
    src/core/RigControl.cpp
    src/core/RotorGateway.cpp
    src/core/RotorGateway.h
    src/core/RigLink.h
    src/core/TciControl.cpp
    src/core/TciControl.h
    src/core/Maidenhead.h
    src/core/LogDatabase.cpp
    src/core/LogDatabase.h
    src/core/Lotw.cpp
    src/core/Lotw.h
    src/app/LogLibrary.cpp
    src/app/LogLibrary.h
    src/core/ContestComparison.cpp
    src/core/ContestComparison.h
    src/core/ContestReport.cpp
    src/core/ContestReport.h
    src/core/ContestRules.cpp
    src/core/ContestRules.h
    src/core/Contests.cpp
    src/core/Contests.h
    src/core/NetworkError.h
    src/core/QslUpload.cpp
    src/core/ClubLogOqrsClient.cpp
    src/core/ClubLogOqrsClient.h
    src/core/QslUpload.h
    src/core/ReleaseSignature.cpp
    src/core/ReleaseSignature.h
    src/core/LogBackup.cpp
    src/core/LogBackup.h
    src/core/QslDownload.cpp
    src/core/QslDownload.h
    src/core/DecodiumLog.cpp
    src/core/DecodiumLog.h
    src/core/N1mm.cpp
    src/core/N1mm.h
    src/core/LocalApi.cpp
    src/core/LocalApi.h
    src/core/ClubLogCty.cpp
    src/core/ClubLogCty.h
    src/core/CallHistory.cpp
    src/core/CallHistory.h
    src/core/CallList.cpp
    src/core/CallList.h
    src/core/SharedSerials.cpp
    src/core/ContestNetSecure.cpp
    src/core/ContestNetSecure.h
    src/core/ContestHandoff.cpp
    src/core/ContestHandoff.h
    src/core/ContestNetQsoTransfer.cpp
    src/core/ContestNetQsoTransfer.h
    src/core/ContestSerialProtocol.cpp
    src/core/ContestSerialProtocol.h
    src/core/ContestNetInventory.cpp
    src/core/ContestNetInventory.h
    src/core/ContestNetReconcile.cpp
    src/core/ContestNetReconcile.h
    src/core/SharedSerials.h
    src/core/SerialPorts.cpp
    src/core/SerialPorts.h
    src/core/LogMigration.cpp
    src/core/LogMigration.h
    src/core/Voacap.cpp
    src/core/Voacap.h
    src/core/RotorLink.cpp
    src/core/RotorOffsets.cpp
    src/core/RotorOffsets.h
    src/core/RotorLink.h
    src/core/SecretVault.cpp
    src/core/SecretVault.h
    src/core/Solar.cpp
    src/core/Solar.h
    src/core/Spots.cpp
    src/core/Spots.h
    src/core/DxAssistant.cpp
    src/core/DxAssistant.h
    src/core/WsjtxProtocol.cpp
    src/core/WsjtxProtocol.h
    src/core/UdpReceiver.cpp
    src/core/UdpReceiver.h
    src/core/Updates.cpp
    src/core/Updates.h
    src/core/VoiceAnnouncer.cpp
    src/core/VoiceAnnouncer.h
    src/core/WorldClock.cpp
    src/core/WorldClock.h
    src/core/Propagation.cpp
    src/core/Performance.cpp
    src/core/Performance.h
    src/core/Propagation.h
    src/core/KstChat.cpp
    src/core/KstChat.h
    src/core/CatShare.cpp
    src/core/CatShare.h
    src/core/WinKeyer.cpp
    src/core/WinKeyer.h
    src/core/ContestNet.cpp
    src/core/ContestNet.h
    src/core/SuperCheck.cpp
    src/core/SuperCheck.h
    src/core/FlrigControl.cpp
    src/core/FlrigControl.h
    src/core/OmniRigControl.cpp
    src/core/OmniRigControl.h
)
qt_add_resources(decolog_core "schema"
    PREFIX "/decolog"
    BASE db
    FILES db/schema.sql
)
# Elenco delle entita' DXCC di AD1C (country-files.com), con i numeri ADIF.
qt_add_resources(decolog_core "cty"
    PREFIX "/decolog"
    BASE resources/cty
    FILES resources/cty/cty.csv
)
# La pagina web del gateway del rotore (quella di DecoRotor), servita sulla 8080.
qt_add_resources(decolog_core "decorotor"
    PREFIX "/decorotor"
    BASE resources/decorotor
    FILES resources/decorotor/index.html
)
target_include_directories(decolog_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
# Qt6::Gui serve alle etichette QSL: QPdfWriter e QPainter stanno li' dentro, e
# cosi' il PDF si scrive senza moduli di stampa e senza una stampante.
# Qt6::WebSockets: DecoRotor pubblica lo stato del rotore su WebSocket.
# Qt6::SerialPort: il manipolatore CW alza e abbassa DTR o RTS di una porta,
# che e' come si manipola da sempre quando il CAT sta occupato altrove.
target_link_libraries(decolog_core PUBLIC Qt6::Core Qt6::Network Qt6::Sql Qt6::Gui Qt6::WebSockets Qt6::SerialPort)
# Il decodificatore CW: ggmorse fa il lavoro, CwDecoder gli porta l'audio.
target_link_libraries(decolog_core PRIVATE ggmorse)
if(DECODXLOG_CTC_ONNX)
    if(NOT EXISTS "${ONNXRUNTIME_DIR}/include")
        message(FATAL_ERROR "DECODXLOG_CTC_ONNX=ON ma ONNXRUNTIME_DIR non valido: ${ONNXRUNTIME_DIR}")
    endif()
    find_library(ONNXRT_LIB onnxruntime HINTS "${ONNXRUNTIME_DIR}/lib" REQUIRED)
    target_include_directories(decolog_core PRIVATE "${ONNXRUNTIME_DIR}/include")
    target_link_libraries(decolog_core PRIVATE ${ONNXRT_LIB})
    target_compile_definitions(decolog_core PRIVATE HAVE_ONNXRUNTIME)
endif()
# La firma degli aggiornamenti: Ed25519 da Monocypher.
target_link_libraries(decolog_core PRIVATE monocypher)
# Il cty.xml di Club Log arriva compresso con gzip.
find_package(ZLIB REQUIRED)
target_link_libraries(decolog_core PRIVATE ZLIB::ZLIB)
# Annunci vocali: su Windows la sintesi del sistema (SAPI).
if(WIN32)
    target_link_libraries(decolog_core PRIVATE sapi ole32 oleaut32)
endif()

# Portachiavi di sistema per password e chiavi API. Senza qtkeychain DecoDXLog si
# compila lo stesso, ma non salva segreti: niente ripiego in chiaro.
#   MSYS2:  pacman -S mingw-w64-x86_64-qtkeychain
#   Debian: apt install qtkeychain-qt6-dev
find_package(Qt6Keychain QUIET)
if(TARGET qt6keychain)
    target_link_libraries(decolog_core PUBLIC qt6keychain)
    target_compile_definitions(decolog_core PUBLIC DECODXLOG_HAVE_KEYCHAIN=1)
    message(STATUS "DecoDXLog: qtkeychain found — credentials in the system keystore")
else()
    message(WARNING "DecoDXLog: qtkeychain not found — credentials cannot be stored")
endif()

# Le credenziali che passano dal Cloud viaggiano chiuse, e si chiudono con
# OpenSSL (AES-256-GCM, chiave da PBKDF2): il server non le deve poter leggere.
# CMake conserva i percorsi trovati nel cache. Homebrew cambia il percorso della
# Cellar a ogni aggiornamento: se un vecchio libcrypto.dylib non esiste piu',
# FindOpenSSL altrimenti continua a riusare quel percorso e dichiara OpenSSL
# assente anche se la formula e' installata.
foreach(_decodxlog_openssl_cache_var
        OPENSSL_INCLUDE_DIR OPENSSL_CRYPTO_LIBRARY OPENSSL_SSL_LIBRARY)
    if(DEFINED ${_decodxlog_openssl_cache_var})
        set(_decodxlog_openssl_cached_value
            "${${_decodxlog_openssl_cache_var}}")
        if(_decodxlog_openssl_cached_value
           AND NOT EXISTS "${_decodxlog_openssl_cached_value}")
            unset(${_decodxlog_openssl_cache_var} CACHE)
        endif()
    endif()
endforeach()
find_package(OpenSSL QUIET COMPONENTS Crypto)
if(TARGET OpenSSL::Crypto)
    target_link_libraries(decolog_core PUBLIC OpenSSL::Crypto)
    target_compile_definitions(decolog_core PUBLIC DECODXLOG_HAS_OPENSSL=1)
    message(STATUS "DecoDXLog: OpenSSL ${OpenSSL_VERSION} found — credentials travel sealed")
else()
    if(DECODXLOG_REQUIRE_OPENSSL)
        message(FATAL_ERROR
            "DecoDXLog: OpenSSL Crypto is required for this build. "
            "Install OpenSSL 3 or set OPENSSL_ROOT_DIR to its prefix.")
    endif()
    message(WARNING "DecoDXLog: OpenSSL not found — credentials stay on this machine")
endif()
if(MSVC)
    target_compile_options(decolog_core PRIVATE /W4)
else()
    target_compile_options(decolog_core PRIVATE -Wall -Wextra)
endif()

# ── Application ───────────────────────────────────────────────────────────────
# Icona e versione dell'eseguibile su Windows (resources/make_icon.py mette
# insieme le taglie di resources/icon; il .rc prende i numeri dal progetto).
if(WIN32)
    configure_file(resources/decodxlog.rc.in ${CMAKE_CURRENT_BINARY_DIR}/decodxlog.rc @ONLY)
    set(DECODXLOG_WIN_RESOURCES ${CMAKE_CURRENT_BINARY_DIR}/decodxlog.rc)
endif()

qt_add_executable(decolog
    ${DECODXLOG_WIN_RESOURCES}
    src/main.cpp
    src/CrashLog.cpp
    src/CrashLog.h
    src/WarningLog.cpp
    src/WarningLog.h
    src/app/DxCalendarCache.cpp
    src/app/DxCalendarCache.h
    src/app/QsoTableModel.cpp
    src/app/QsoTableModel.h
    src/app/DecoLogController.cpp
    src/app/DecoLogController.h
    src/app/StationProfileModel.cpp
    src/app/StationProfileModel.h
    src/app/ClusterController.cpp
    src/app/ClusterController.h
    src/app/CloudController.cpp
    src/app/CloudController.h
    src/app/RigController.cpp
    src/app/RadioProfileModel.cpp
    src/app/RadioProfileModel.h
    src/app/VoiceKeyerController.cpp
    src/app/ContestAudioController.cpp
    src/app/ContestAudioController.h
    src/app/VoiceKeyerController.h
    src/app/So2rController.cpp
    src/app/So2rController.h
    src/app/NetController.cpp
    src/app/NetController.h
    src/app/ActivityModel.cpp
    src/app/ActivityModel.h
    src/app/TrafficMonitor.cpp
    src/app/TrafficMonitor.h
    src/app/DecodeFeed.cpp
    src/app/DecodeFeed.h
    src/app/FreeDvReporterController.cpp
    src/app/FreeDvReporterController.h
    src/app/SuperCheckController.cpp
    src/app/SuperCheckController.h
    src/app/CallListController.cpp
    src/app/CallListController.h
    src/app/ChatController.cpp
    src/app/ChatController.h
    src/app/WorldClockController.cpp
    src/app/WorldClockController.h
    src/app/WorldMapItem.cpp
    src/app/WorldMapItem.h
    src/app/WindowMirror.cpp
    src/app/WindowMirror.h
    src/app/AudioDevices.cpp
    src/app/AudioDevices.h
    src/app/RotorController.cpp
    src/app/RotorController.h
    src/app/SolarController.cpp
    src/app/SolarController.h
    src/app/UpdateController.cpp
    src/app/UpdateController.h
    src/app/SpotModel.cpp
    src/app/SpotModel.h
    src/app/ActivationController.cpp
    src/app/ActivationController.h
    src/app/QslCardController.cpp
    src/app/QslCardController.h
    # QSL rendering is an application service: it uses QtGui/QPdfWriter and
    # must not be part of the reusable log/award core sources.
    src/core/QslCards.cpp
    src/core/QslCards.h
    src/core/QslDesign.cpp
    src/core/QslDesign.h
    src/app/QslController.cpp
    src/app/QslController.h
)

set(DECODXLOG_QML_FILES
    qml/DecoDXLog/Main.qml
    qml/DecoDXLog/FirstRunGuide.qml
    qml/DecoDXLog/TopBar.qml
    qml/DecoDXLog/VfoDisplay.qml
    qml/DecoDXLog/NewQsoPanel.qml
    qml/DecoDXLog/QslServiceHints.qml
    qml/DecoDXLog/DxccPicker.qml
    qml/DecoDXLog/NewQsoFieldsDialog.qml
    qml/DecoDXLog/LogbookPanel.qml
    qml/DecoDXLog/BandModeGrid.qml
    qml/DecoDXLog/CallInfoPanel.qml
    qml/DecoDXLog/CallListSettings.qml
    qml/DecoDXLog/CallListMatches.qml
    qml/DecoDXLog/Ft2AwardPanel.qml
    qml/DecoDXLog/BottomTabs.qml
    qml/DecoDXLog/MapPanel.qml
    qml/DecoDXLog/MapCanvas.qml
    qml/DecoDXLog/MapSafeView.qml
    qml/DecoDXLog/StatusRail.qml
    qml/DecoDXLog/DxAlertToast.qml
    qml/DecoDXLog/DxCalendarPanel.qml
    qml/DecoDXLog/DxCalendarWorker.js
    qml/DecoDXLog/DxCalendarParser.js
    qml/DecoDXLog/BandMapPanel.qml
    qml/DecoDXLog/PathForecastView.qml
    qml/DecoDXLog/ChatWindow.qml
    qml/DecoDXLog/StatsAwardsPage.qml
    qml/DecoDXLog/ContestNetPanel.qml
    qml/DecoDXLog/DvkPanel.qml
    qml/DecoDXLog/ContestMultipliersPanel.qml
    qml/DecoDXLog/WorldClockButton.qml
    qml/DecoDXLog/WorldClockIcon.qml
    qml/DecoDXLog/WorldClockWindow.qml
    qml/DecoDXLog/NewQsoDialog.qml
    qml/DecoDXLog/QslCardDesign.qml
    qml/DecoDXLog/RestoreBackupDialog.qml
    qml/DecoDXLog/QslCardsWindow.qml
    qml/DecoDXLog/QsoDetailDialog.qml
    qml/DecoDXLog/QslOcrDialog.qml
    qml/DecoDXLog/QslOcrHistoryDialog.qml
    qml/DecoDXLog/StationProfilesDialog.qml
    qml/DecoDXLog/SetupDialog.qml
    qml/DecoDXLog/LogbookWindow.qml
    qml/DecoDXLog/LotwRangeRow.qml
    qml/DecoDXLog/DatePeriodFields.qml
    qml/DecoDXLog/ExportPeriodDialog.qml
    qml/DecoDXLog/SpotDialog.qml
    qml/DecoDXLog/WebClusterButton.qml
    qml/DecoDXLog/CwPanel.qml
    qml/DecoDXLog/OnScreen.qml
    qml/DecoDXLog/PanelWindow.qml
    qml/DecoDXLog/CredentialsList.qml
    qml/DecoDXLog/AwardsDialog.qml
    qml/DecoDXLog/GridSquareMap.qml
    qml/DecoDXLog/AboutDialog.qml
    qml/DecoDXLog/UpdateDialog.qml
    qml/DecoDXLog/ActivationDialog.qml
    qml/DecoDXLog/RadioNetDialog.qml
    qml/DecoDXLog/RoverDialog.qml
    qml/DecoDXLog/PredictDialog.qml
    qml/DecoDXLog/LogsDialog.qml
    qml/DecoDXLog/ContestLayout.qml
    qml/DecoDXLog/ColumnsDialog.qml
    qml/DecoDXLog/BulkEditDialog.qml
    qml/DecoDXLog/CwMacroKey.qml
    qml/DecoDXLog/CwMacroEditor.qml
    qml/DecoDXLog/CwMacroList.qml
    qml/DecoDXLog/StartupBadge.qml
    qml/DecoDXLog/QslImportDialog.qml
    qml/DecoDXLog/TrafficMonitorWindow.qml
    qml/DecoDXLog/DecodeList.qml
    qml/DecoDXLog/DecodiumPanel.qml
    qml/DecoDXLog/DecodiumWindowPanel.qml
    qml/DecoDXLog/DuplicatesDialog.qml
    qml/DecoDXLog/ColorSwatch.qml
    qml/DecoDXLog/ContestSubmitDialog.qml
    qml/DecoDXLog/ContestEntryPanel.qml
    qml/DecoDXLog/ContestScorePanel.qml
    qml/DecoDXLog/ContestRatePanel.qml
    qml/DecoDXLog/StatsWindow.qml
    qml/DecoDXLog/ContestWindow.qml
    qml/DecoDXLog/RotorPalette.qml
    qml/DecoDXLog/RotorGlass.qml
    qml/DecoDXLog/RotorButton.qml
    qml/DecoDXLog/RotorField.qml
    qml/DecoDXLog/RotorLed.qml
    qml/DecoDXLog/RotorReadout.qml
    qml/DecoDXLog/RotorSense.qml
    qml/DecoDXLog/RotorDisplay.qml
    qml/DecoDXLog/RotorMemoryGrid.qml
    qml/DecoDXLog/RotorCommandBar.qml
    qml/DecoDXLog/RotorPointing.qml
    qml/DecoDXLog/RotorMemories.qml
    qml/DecoDXLog/RotorTopBar.qml
    qml/DecoDXLog/RotorStatus.qml
    qml/DecoDXLog/RotorLocatorBar.qml
    qml/DecoDXLog/QsoJourney.qml
    qml/DecoDXLog/QsoJourneyLauncher.qml
    qml/DecoDXLog/RotorMap.qml
    qml/DecoDXLog/RotorDial.qml
    qml/DecoDXLog/RotorControlPage.qml
    qml/DecoDXLog/RotorDiagnostics.qml
    qml/DecoDXLog/RotorSettings.qml
    qml/DecoDXLog/RotorSettingsPanel.qml
    qml/DecoDXLog/RotorTraffic.qml
    qml/DecoDXLog/RotorHistory.qml
    qml/DecoDXLog/RotorStats.qml
    qml/DecoDXLog/RotorNetwork.qml
    qml/DecoDXLog/RotorWindow.qml
    qml/DecoDXLog/RotorPanel.qml
    qml/DecoDXLog/PropagationPanel.qml
    qml/DecoDXLog/FreeDvReporterPanel.qml
    qml/DecoDXLog/ClusterPanel.qml
    qml/DecoDXLog/ClusterWindow.qml
    qml/DecoDXLog/SpotFilterEditor.qml
)

# OUTPUT_DIRECTORY non e' un vezzo: senza, Qt si fa una cartella "DecoDXLog"
# nella cartella di compilazione, e su Linux l'eseguibile si chiama DecoDXLog
# pure lui — il collegamento si ferma con "cannot open output file DecoDXLog:
# Is a directory". Su Windows non succedeva perche' li' l'eseguibile ha .exe.
# Il modulo finisce comunque nelle risorse, quindi spostarlo non cambia niente
# a chi lo usa.
set_source_files_properties(qml/DecoDXLog/DxCalendarWorker.js qml/DecoDXLog/DxCalendarParser.js PROPERTIES QT_QML_SKIP_QMLDIR_ENTRY TRUE)

qt_add_qml_module(decolog
    URI DecoDXLog
    VERSION 1.0
    QML_FILES ${DECODXLOG_QML_FILES}
    RESOURCES qml/DecoDXLog/journey/earth-0.jpg qml/DecoDXLog/journey/earth-1.jpg
              qml/DecoDXLog/journey/earth-2.jpg qml/DecoDXLog/journey/earth-3.jpg
    OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/qml_modules/DecoDXLog
)

# Traduzioni: lrelease le compila e le mette fra le risorse (:/i18n). lupdate si
# lancia a mano quando cambiano le stringhe:
#   lupdate -locations none -no-obsolete -recursive src qml libs/decodium-ui \
#           -ts translations/decodxlog_*.ts
# Le quindici lingue sono le stesse di Decodium 4: chi passa da un programma
# all'altro trova la sua. L'inglese e' la lingua in cui sono scritte le
# stringhe; il suo file serve solo a chi vuole correggere l'inglese stesso.
# Per sapere quanto manca:  python scripts/translations.py stato
qt_add_translations(decolog TS_FILES
    translations/decodxlog_it.ts
    translations/decodxlog_en.ts
    translations/decodxlog_de.ts
    translations/decodxlog_fr.ts
    translations/decodxlog_es.ts
    translations/decodxlog_ca.ts
    translations/decodxlog_nl.ts
    translations/decodxlog_da.ts
    translations/decodxlog_hu.ts
    translations/decodxlog_ro.ts
    translations/decodxlog_lv.ts
    translations/decodxlog_ru.ts
    translations/decodxlog_ja.ts
    translations/decodxlog_zh.ts
    translations/decodxlog_zh_TW.ts
)

# L'icona della finestra (la barra delle applicazioni su Windows usa quella del
# .rc, ma la finestra e i dialoghi prendono questa).
# Le coste della mappa: Natural Earth, pubblico dominio (resources/map/COPYRIGHT.txt).
qt_add_resources(decolog "map"
    PREFIX "/decolog"
    BASE resources
    FILES resources/map/coastline.json resources/map/land.json
          resources/map/land50.json resources/map/borders50.json
)

# Il suono degli avvisi DX.
qt_add_resources(decolog "sounds"
    PREFIX "/decolog"
    BASE resources
    FILES resources/sounds/alert.wav
)

qt_add_resources(decolog "icon"
    PREFIX "/decolog"
    BASE resources
    FILES resources/decodxlog.png
)

# Come in DecoRTTY: il bytecode QML precompilato perde il contesto delle
# traduzioni, e un'interfaccia mezza tradotta vale meno di qualche millisecondo
# all'avvio.
foreach(file IN LISTS DECODXLOG_QML_FILES)
    get_filename_component(alias ${file} NAME)
    set_source_files_properties(${file} PROPERTIES QT_RESOURCE_ALIAS ${alias} QT_QML_SKIP_CACHEGEN TRUE)
endforeach()

target_compile_definitions(decolog PRIVATE
    DECODXLOG_VERSION="${PROJECT_VERSION}"
    DECODXLOG_DISTRIBUTION_REPOSITORY="${DECODXLOG_DISTRIBUTION_REPOSITORY}"
    DECODXLOG_GIT_COMMIT="${DECODXLOG_GIT_COMMIT}")
target_include_directories(decolog PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(decolog PRIVATE
    Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::Multimedia Qt6::Positioning Qt6::Location
    decolog_core
    decodium_ui
    decodium_uiplugin
)
set_target_properties(decolog PROPERTIES
    # Il nome del file e' quello del programma; il bersaglio CMake resta
    # "decolog" perche' e' scritto in mezzo mondo qui dentro e non si vede.
    OUTPUT_NAME DecoDXLog
    WIN32_EXECUTABLE ON
    MACOSX_BUNDLE ON
    MACOSX_BUNDLE_GUI_IDENTIFIER "org.decodium.DecoDXLog"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
    MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
)

# macOS 26+ gives clang-linked Mach-O files an ad-hoc linker signature. If a
# later build/deploy step changes load commands without refreshing that
# signature, dyld terminates the app with "Code Signature Invalid" before main
# is reached. Keep the source-tree app launchable after a normal local build.
# Release workflows sign again after macdeployqt, because macdeployqt changes
# the bundle while it embeds Qt/OpenSSL dependencies.
#
# macdeployqt also leaves a deployed copy of Qt in the build bundle. A later
# normal `cmake --build` relinks the executable against the Homebrew Qt, but
# Qt would still read the stale bundle's qt.conf and load its old plugins.
# That creates two Qt copies in one process and makes the cocoa platform plugin
# abort during QGuiApplication construction. Remove deployment leftovers here;
# release jobs run macdeployqt after the build and therefore recreate them in a
# controlled, single-Qt bundle.
if(APPLE)
    find_program(DECODXLOG_CODESIGN_EXECUTABLE codesign REQUIRED)
    add_custom_command(TARGET decolog POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E rm -rf
                "$<TARGET_BUNDLE_DIR:decolog>/Contents/Frameworks"
        COMMAND "${CMAKE_COMMAND}" -E rm -rf
                "$<TARGET_BUNDLE_DIR:decolog>/Contents/PlugIns"
        COMMAND "${CMAKE_COMMAND}" -E rm -rf
                "$<TARGET_BUNDLE_DIR:decolog>/Contents/Resources/qt.conf"
        COMMAND "${CMAKE_COMMAND}" -E rm -rf
                "$<TARGET_BUNDLE_DIR:decolog>/Contents/Resources/qml"
        COMMAND "${DECODXLOG_CODESIGN_EXECUTABLE}" --force --deep --sign -
                --timestamp=none "$<TARGET_BUNDLE_DIR:decolog>"
        COMMENT "Ad-hoc signing DecoDXLog.app for local macOS execution"
        VERBATIM
    )
endif()

# ── Propagazione ──────────────────────────────────────────────────────────────
# Su macOS e Linux DecoDXLog e' costruito interamente in C++: la previsione sul
# percorso usa il modello interno, senza compilatori o binari Fortran. Su
# Windows, se MSYS2 ha gfortran (mingw-w64-x86_64-gcc-fortran), si costruisce
# anche VOACAP (ITS, dominio pubblico; voacapl, CC0), che va nel pacchetto in
# voacap\ e che il programma usa quando c'e'. Senza, resta il modello interno.
if(WIN32 AND NOT MSVC)
    include(CheckLanguage)
    check_language(Fortran)
    if(CMAKE_Fortran_COMPILER)
        enable_language(Fortran)
        include(third_party/voacapl/voacap.cmake)
        add_dependencies(decolog voacapl voacap_data)
    else()
        message(STATUS "No Fortran compiler: VOACAP is not built (install mingw-w64-x86_64-gcc-fortran)")
    endif()
endif()

# ── Tests ─────────────────────────────────────────────────────────────────────
if(DECODXLOG_BUILD_TESTS)
    enable_testing()
    find_package(Qt6 REQUIRED COMPONENTS Test QuickTest)
    qt_add_executable(decodxlog_tls_probe tests/tools/tls_probe.cpp)
    target_link_libraries(decodxlog_tls_probe PRIVATE Qt6::Core Qt6::Network)
    set_target_properties(decodxlog_tls_probe PROPERTIES WIN32_EXECUTABLE OFF)
    qt_add_executable(clublog_live50 tests/tools/clublog_live50.cpp)
    target_link_libraries(clublog_live50 PRIVATE decolog_core Qt6::Core Qt6::Network)
    set_target_properties(clublog_live50 PROPERTIES WIN32_EXECUTABLE OFF)
    qt_add_executable(clublog_stage_existing tests/tools/clublog_stage_existing.cpp)
    target_link_libraries(clublog_stage_existing PRIVATE decolog_core Qt6::Core)
    set_target_properties(clublog_stage_existing PROPERTIES WIN32_EXECUTABLE OFF)
    qt_add_executable(clublog_oqrs_probe tests/tools/clublog_oqrs_probe.cpp)
    target_link_libraries(clublog_oqrs_probe PRIVATE decolog_core Qt6::Core Qt6::Network)
    set_target_properties(clublog_oqrs_probe PROPERTIES WIN32_EXECUTABLE OFF)
    find_package(Python3 QUIET COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(NAME predict_extension_integration COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/tests/tools/predict_extension_probe.py $<TARGET_FILE:decolog> ${CMAKE_SOURCE_DIR})
        set_tests_properties(predict_extension_integration PROPERTIES TIMEOUT 45)
        add_test(NAME api_active_local_serial_atomic COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/tests/tools/api_active_session_probe.py $<TARGET_FILE:decolog>)
        set_tests_properties(api_active_local_serial_atomic PROPERTIES TIMEOUT 45)
        add_test(NAME api_atomic_process_crash COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/tests/tools/api_atomic_crash_probe.py $<TARGET_FILE:decolog>)
        set_tests_properties(api_atomic_process_crash PROPERTIES TIMEOUT 60)
        add_test(NAME api_active_no_serial_atomic COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/tests/tools/api_active_session_probe.py $<TARGET_FILE:decolog> --without-serial)
        set_tests_properties(api_active_no_serial_atomic PROPERTIES TIMEOUT 45)
        add_test(NAME api_active_shared_serial_legacy COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/tests/tools/api_active_session_probe.py $<TARGET_FILE:decolog> --shared-serial)
        set_tests_properties(api_active_shared_serial_legacy PROPERTIES TIMEOUT 45)
        add_test(NAME api_active_shared_serial_exhausted COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/tests/tools/api_active_session_probe.py $<TARGET_FILE:decolog> --shared-serial --exhausted)
        set_tests_properties(api_active_shared_serial_exhausted PROPERTIES TIMEOUT 45)
        add_test(NAME api_active_local_serial_supplied COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/tests/tools/api_active_session_probe.py $<TARGET_FILE:decolog> --supplied)
        add_test(NAME api_active_shared_serial_supplied COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/tests/tools/api_active_session_probe.py $<TARGET_FILE:decolog> --shared-serial --supplied)
        add_test(NAME api_active_local_supplied_finish_fault COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/tests/tools/api_active_session_probe.py $<TARGET_FILE:decolog> --supplied-fault)
        add_test(NAME api_active_shared_supplied_finish_fault COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/tests/tools/api_active_session_probe.py $<TARGET_FILE:decolog> --shared-serial --supplied-fault)
        set_tests_properties(api_active_local_supplied_finish_fault api_active_shared_supplied_finish_fault PROPERTIES TIMEOUT 45)
        add_test(NAME api_active_local_supplied_batch COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/tests/tools/api_active_session_probe.py $<TARGET_FILE:decolog> --supplied-batch)
        add_test(NAME api_active_shared_supplied_batch COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/tests/tools/api_active_session_probe.py $<TARGET_FILE:decolog> --shared-serial --supplied-batch)
        add_test(NAME api_atomic_shared_supplied_process_crash COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/tests/tools/api_atomic_crash_probe.py $<TARGET_FILE:decolog> --shared-supplied)
        add_test(NAME api_active_shared_mixed_finish_fault COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/tests/tools/api_active_session_probe.py $<TARGET_FILE:decolog> --shared-serial --mixed-fault)
        add_test(NAME api_active_shared_mixed_process_crash COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/tests/tools/api_active_session_probe.py $<TARGET_FILE:decolog> --shared-serial --mixed-crash)
        set_tests_properties(api_active_shared_mixed_process_crash PROPERTIES TIMEOUT 60)
        add_test(NAME api_active_shared_durable_mixed COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/tests/tools/api_active_session_probe.py $<TARGET_FILE:decolog> --shared-serial --durable-mixed)
        set_tests_properties(api_active_shared_durable_mixed PROPERTIES TIMEOUT 45)
        add_test(NAME api_band_serial COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/tests/tools/api_band_serial_probe.py $<TARGET_FILE:decolog>)
        set_tests_properties(api_band_serial PROPERTIES TIMEOUT 45)
        add_test(NAME api_band_serial_process_crash COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/tests/tools/api_atomic_crash_probe.py $<TARGET_FILE:decolog> --band-durable)
        set_tests_properties(api_band_serial_process_crash PROPERTIES TIMEOUT 90)
        add_test(NAME api_atomic_shared_durable_mixed_process_crash COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/tests/tools/api_atomic_crash_probe.py $<TARGET_FILE:decolog> --durable-mixed)
        set_tests_properties(api_atomic_shared_durable_mixed_process_crash PROPERTIES TIMEOUT 90)
        add_test(NAME api_active_shared_supplied_peer COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/tests/tools/api_active_session_probe.py $<TARGET_FILE:decolog> --shared-serial --shared-peer)
        add_test(NAME api_active_shared_supplied_postcommit_fault COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/tests/tools/api_active_session_probe.py $<TARGET_FILE:decolog> --shared-serial --postcommit-fault)
        set_tests_properties(api_active_shared_supplied_postcommit_fault PROPERTIES TIMEOUT 45)
        set_tests_properties(api_active_shared_supplied_peer PROPERTIES TIMEOUT 45)
        set_tests_properties(api_active_shared_mixed_finish_fault PROPERTIES TIMEOUT 45)
        set_tests_properties(api_atomic_shared_supplied_process_crash PROPERTIES TIMEOUT 90)
        set_tests_properties(api_active_local_supplied_batch api_active_shared_supplied_batch PROPERTIES TIMEOUT 45)
        set_tests_properties(api_active_local_serial_supplied api_active_shared_serial_supplied PROPERTIES TIMEOUT 45)
        add_test(NAME tracker_extension COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/tests/python/test_tracker_extension.py)
        add_test(NAME extension_harness COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/tests/python/test_extension_harness.py)
        add_test(NAME extension_manager COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/tests/python/test_extension_manager.py)
        add_test(NAME recent_activity_extension COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/tests/python/test_recent_activity.py)
        add_test(NAME event_counter_extension COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/tests/python/test_event_counter.py)
        add_test(NAME clublog_live50_simulation COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/tests/tools/test_clublog_live50_simulation.py
            $<TARGET_FILE:clublog_live50> $<TARGET_FILE:clublog_stage_existing>)
        set_tests_properties(clublog_live50_simulation PROPERTIES TIMEOUT 60)
    endif()
    foreach(name lotwreporttext contestcomparison contestaudio contestreport potacatalogue sotacatalogue adif protocol database countries uscallzones credentials callbook callbookprofile eqslmemberlist awards qslplanner activityreport dxcampaign decolink decoportlog lotw spots cluster qsl cabrillo solar rotor rig modes newqsofields updates cw cwkeyer cloud cloudsettings vault mailsender dates tci rotorgateway worldclock propagation kstchat flrig supercheck contestnet winkeyer catshare logbackup qsldownload decodiumlog n1mm localapi clublogcty migration voacap connectionprobe ctcdecoder lexicon cwcalls cwskimmer slowop diagnostics architecture serialports dxassistant netcontroller cqmarathon cqmarathon_db vucc radionet predicttracker predictpass roversession tesseractocr)
        qt_add_executable(tst_${name} tests/tst_${name}.cpp)
        target_link_libraries(tst_${name} PRIVATE decolog_core Qt6::Test)
        set_target_properties(tst_${name} PROPERTIES WIN32_EXECUTABLE OFF)
        add_test(NAME ${name} COMMAND tst_${name})
    endforeach()

    qt_add_executable(tst_freedvreporter tests/tst_freedvreporter.cpp src/app/FreeDvReporterController.cpp src/app/FreeDvReporterController.h)
    target_include_directories(tst_freedvreporter PRIVATE src)
    target_link_libraries(tst_freedvreporter PRIVATE Qt6::Core Qt6::Network Qt6::WebSockets Qt6::Test)
    set_target_properties(tst_freedvreporter PROPERTIES WIN32_EXECUTABLE OFF)
    add_test(NAME freedvreporter COMMAND tst_freedvreporter)

    target_sources(tst_cloud PRIVATE src/app/CloudController.cpp src/app/CloudController.h)
    target_include_directories(tst_cloud PRIVATE src)
    target_sources(tst_cloudsettings PRIVATE src/app/WorldClockController.cpp src/app/WorldClockController.h src/app/SolarController.cpp src/app/SolarController.h src/core/QslDesign.cpp src/core/QslDesign.h)
    target_link_libraries(tst_cloudsettings PRIVATE Qt6::Qml)

    qt_add_executable(tst_contestaudiocontroller tests/tst_contestaudiocontroller.cpp src/app/ContestAudioController.cpp src/app/ContestAudioController.h src/app/AudioDevices.cpp src/app/AudioDevices.h)
    target_link_libraries(tst_contestaudiocontroller PRIVATE decolog_core Qt6::Multimedia Qt6::Test)
    set_target_properties(tst_contestaudiocontroller PROPERTIES WIN32_EXECUTABLE OFF)
    add_test(NAME contestaudiocontroller COMMAND tst_contestaudiocontroller)

    qt_add_executable(tst_rig_hamlib tests/tst_rig_hamlib.cpp)
    target_link_libraries(tst_rig_hamlib PRIVATE decolog_core Qt6::Test)
    set_target_properties(tst_rig_hamlib PROPERTIES WIN32_EXECUTABLE OFF)
    add_test(NAME rig_hamlib COMMAND tst_rig_hamlib)

    qt_add_executable(tst_stationprofile tests/tst_stationprofile.cpp src/app/StationProfileModel.cpp src/app/StationProfileModel.h)
    target_include_directories(tst_stationprofile PRIVATE src)
    target_link_libraries(tst_stationprofile PRIVATE decolog_core Qt6::Test Qt6::Gui)
    set_target_properties(tst_stationprofile PROPERTIES WIN32_EXECUTABLE OFF)
    add_test(NAME stationprofile COMMAND tst_stationprofile)
    target_sources(tst_netcontroller PRIVATE src/app/NetController.cpp src/app/NetController.h src/app/ActivationController.cpp src/app/ActivationController.h)
    target_include_directories(tst_netcontroller PRIVATE src)
    target_compile_definitions(tst_architecture PRIVATE CMAKE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
    target_compile_definitions(tst_awards PRIVATE
        DECO_DXLOG_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    # Il lettore della previsione legge gli esempi di voacapl; la previsione
    # vera si prova solo dove VOACAP e' stato costruito (Windows con gfortran).
    target_compile_definitions(tst_voacap PRIVATE
        VOACAPL_SAMPLE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/third_party/voacapl/sample"
        VOACAP_BUILD_DIR="${CMAKE_BINARY_DIR}/voacap")
    # Le etichette QSL disegnano davvero un PDF: serve una QGuiApplication, e
    # senza schermo va bene la piattaforma offscreen.
    qt_add_executable(tst_qslcards tests/tst_qslcards.cpp src/core/QslCards.cpp src/core/QslCards.h)
    target_link_libraries(tst_qslcards PRIVATE decolog_core Qt6::Test Qt6::Gui)
    set_target_properties(tst_qslcards PROPERTIES WIN32_EXECUTABLE OFF)
    add_test(NAME qslcards COMMAND tst_qslcards)
    set_tests_properties(qslcards PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    # La cartolina QSL disegna sul serio: stessa storia, serve QtGui.
    qt_add_executable(tst_qsldesign tests/tst_qsldesign.cpp src/core/QslDesign.cpp src/core/QslDesign.h)
    target_link_libraries(tst_qsldesign PRIVATE decolog_core Qt6::Test Qt6::Gui)
    set_target_properties(tst_qsldesign PROPERTIES WIN32_EXECUTABLE OFF)
    add_test(NAME qsldesign COMMAND tst_qsldesign)
    set_tests_properties(qsldesign PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    # I campi di serie della cartolina stanno nel controller: la prova guarda che
    # cadano dentro i riquadri della QSL, e che il pulsante non li sdoppi.
    qt_add_executable(tst_qslcardcontroller tests/tst_qslcardcontroller.cpp
        src/app/QslCardController.cpp src/app/QslCardController.h
        src/core/QslCards.cpp src/core/QslCards.h
        src/core/QslDesign.cpp src/core/QslDesign.h)
    target_include_directories(tst_qslcardcontroller PRIVATE src)
    target_link_libraries(tst_qslcardcontroller PRIVATE decolog_core Qt6::Test Qt6::Gui)
    set_target_properties(tst_qslcardcontroller PROPERTIES WIN32_EXECUTABLE OFF)
    add_test(NAME qslcardcontroller COMMAND tst_qslcardcontroller)
    qt_add_executable(tst_qslcontroller tests/tst_qslcontroller.cpp src/app/QslController.cpp src/app/QslController.h)
    target_include_directories(tst_qslcontroller PRIVATE src)
    target_link_libraries(tst_qslcontroller PRIVATE decolog_core Qt6::Test)
    set_target_properties(tst_qslcontroller PROPERTIES WIN32_EXECUTABLE OFF)
    add_test(NAME qslcontroller COMMAND tst_qslcontroller)
    set_tests_properties(qslcardcontroller PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    # La tabella del log sta nell'applicazione, ma i suoi filtri sono SQL da provare.
    qt_add_executable(tst_qsomodel tests/tst_qsomodel.cpp src/app/QsoTableModel.cpp src/app/QsoTableModel.h)
    target_include_directories(tst_qsomodel PRIVATE src)
    target_link_libraries(tst_qsomodel PRIVATE decolog_core Qt6::Test)
    set_target_properties(tst_qsomodel PROPERTIES WIN32_EXECUTABLE OFF)
    add_test(NAME qsomodel COMMAND tst_qsomodel)
    qt_add_executable(tst_qsotableview tests/tst_qsotableview.cpp src/app/QsoTableModel.cpp src/app/QsoTableModel.h)
    target_include_directories(tst_qsotableview PRIVATE src)
    target_link_libraries(tst_qsotableview PRIVATE decolog_core Qt6::Test Qt6::Quick)
    set_target_properties(tst_qsotableview PROPERTIES WIN32_EXECUTABLE OFF)
    add_test(NAME qsotableview COMMAND tst_qsotableview)
    set_tests_properties(qsotableview PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    qt_add_executable(tst_maplayers tests/tst_maplayers.cpp)
    target_link_libraries(tst_maplayers PRIVATE Qt6::QuickTest Qt6::Quick decodium_ui decodium_uiplugin)
    set_target_properties(tst_maplayers PROPERTIES WIN32_EXECUTABLE OFF)
    add_test(NAME qsojourney COMMAND tst_maplayers -input ${CMAKE_SOURCE_DIR}/tests/qml/tst_qsojourney.qml)
    add_test(NAME maplayers COMMAND tst_maplayers -input ${CMAKE_SOURCE_DIR}/tests/qml/tst_maplayers.qml)
    add_test(NAME onscreen COMMAND tst_maplayers -input ${CMAKE_SOURCE_DIR}/tests/qml/tst_onscreen.qml)
    set_tests_properties(onscreen PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;QT_QUICK_CONTROLS_STYLE=Basic")
    set_tests_properties(maplayers PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;QT_QUICK_CONTROLS_STYLE=Basic")
    add_test(NAME dxcalendar COMMAND tst_maplayers -input ${CMAKE_SOURCE_DIR}/tests/qml/tst_dxcalendar.qml)
    set_tests_properties(dxcalendar PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;QT_QUICK_CONTROLS_STYLE=Basic")
    qt_add_executable(tst_dxcalendarcache tests/tst_dxcalendarcache.cpp src/app/DxCalendarCache.cpp src/app/DxCalendarCache.h)
    target_include_directories(tst_dxcalendarcache PRIVATE src)
    target_link_libraries(tst_dxcalendarcache PRIVATE Qt6::Core Qt6::Test)
    set_target_properties(tst_dxcalendarcache PROPERTIES WIN32_EXECUTABLE OFF)
    add_test(NAME dxcalendarcache COMMAND tst_dxcalendarcache)
    add_test(NAME newqsotuning COMMAND tst_maplayers -input ${CMAKE_SOURCE_DIR}/tests/qml/tst_newqsotuning.qml)
    add_test(NAME callinfomismatch COMMAND tst_maplayers -input ${CMAKE_SOURCE_DIR}/tests/qml/tst_callinfomismatch.qml)
    set_tests_properties(callinfomismatch PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;QT_QUICK_CONTROLS_STYLE=Basic")
    set_tests_properties(newqsotuning PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;QT_QUICK_CONTROLS_STYLE=Basic")
    add_test(NAME contestperiod COMMAND tst_maplayers -input ${CMAKE_SOURCE_DIR}/tests/qml/tst_contestperiod.qml)
    set_tests_properties(contestperiod PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;QT_QUICK_CONTROLS_STYLE=Basic")
    add_test(NAME panelscrollbar COMMAND tst_maplayers -input ${CMAKE_SOURCE_DIR}/tests/qml/tst_panelscrollbar.qml)
    set_tests_properties(panelscrollbar PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;QT_QUICK_CONTROLS_STYLE=Basic")
    add_test(NAME qslsummary COMMAND tst_maplayers -input ${CMAKE_SOURCE_DIR}/tests/qml/tst_qslsummary.qml)
    set_tests_properties(qslsummary PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;QT_QUICK_CONTROLS_STYLE=Basic")
    add_test(NAME callinfoqrz COMMAND tst_maplayers -input ${CMAKE_SOURCE_DIR}/tests/qml/tst_callinfoqrz.qml)
    set_tests_properties(callinfoqrz PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;QT_QUICK_CONTROLS_STYLE=Basic")
    add_test(NAME clublogcredentials COMMAND tst_maplayers -input ${CMAKE_SOURCE_DIR}/tests/qml/tst_clublogcredentials.qml)
    set_tests_properties(clublogcredentials PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software;QT_QUICK_CONTROLS_STYLE=Basic")
    # I popup in una finestra sua col campo di testo senza il fuoco non ricevono i tasti:
    # la prova legge i QML, non c'e' niente da avviare.
    qt_add_executable(tst_qmlpopups tests/tst_qmlpopups.cpp)
    target_compile_definitions(tst_qmlpopups PRIVATE
        QML_DIR="${CMAKE_SOURCE_DIR}/qml/DecoDXLog"
        UI_QML_DIR="${CMAKE_SOURCE_DIR}/libs/decodium-ui/qml")
    target_link_libraries(tst_qmlpopups PRIVATE Qt6::Test)
    set_target_properties(tst_qmlpopups PROPERTIES WIN32_EXECUTABLE OFF)
    add_test(NAME qmlpopups COMMAND tst_qmlpopups)

    qt_add_executable(tst_accessibility tests/tst_accessibility.cpp
        libs/decodium-ui/src/ThemeManager.cpp libs/decodium-ui/src/ThemeManager.h)
    target_include_directories(tst_accessibility PRIVATE libs/decodium-ui/src)
    target_compile_definitions(tst_accessibility PRIVATE
        UI_QML_DIR="${CMAKE_SOURCE_DIR}/libs/decodium-ui/qml")
    target_link_libraries(tst_accessibility PRIVATE Qt6::Test Qt6::Quick Qt6::QuickControls2)
    set_target_properties(tst_accessibility PROPERTIES WIN32_EXECUTABLE OFF)
    add_test(NAME accessibility COMMAND tst_accessibility -platform offscreen)

    qt_add_executable(tst_translationcatalogs tests/tst_translationcatalogs.cpp)
    target_compile_definitions(tst_translationcatalogs PRIVATE
        DECODXLOG_TRANSLATION_DIR="${CMAKE_CURRENT_BINARY_DIR}")
    target_link_libraries(tst_translationcatalogs PRIVATE Qt6::Core Qt6::Test)
    set_target_properties(tst_translationcatalogs PROPERTIES WIN32_EXECUTABLE OFF)
    add_dependencies(tst_translationcatalogs decolog)
    add_test(NAME translationcatalogs COMMAND tst_translationcatalogs)

    qt_add_executable(tst_journeycolumn tests/tst_journeycolumn.cpp)
    target_compile_definitions(tst_journeycolumn PRIVATE DECOLOG_APP="$<TARGET_FILE:decolog>")
    target_include_directories(tst_journeycolumn PRIVATE src)
    target_link_libraries(tst_journeycolumn PRIVATE decolog_core Qt6::Core Qt6::Test)
    set_target_properties(tst_journeycolumn PROPERTIES WIN32_EXECUTABLE OFF)
    add_dependencies(tst_journeycolumn decolog)
    add_test(NAME journeycolumn COMMAND tst_journeycolumn)
    set_tests_properties(journeycolumn PROPERTIES TIMEOUT 3600)
    if(Python3_Interpreter_FOUND)
        foreach(route_case IN ITEMS radio1 auto-rotor bandchange disconnect same-endpoint same-rotor config follow-auto follow-manual follow-legacy follow-default tx1 tx2 unknown-ptt bad-ptt late-ptt client-rx client-tx)
            string(REPLACE "-" "_" route_test_name "${route_case}")
            add_test(NAME multiroute_${route_test_name} COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_SOURCE_DIR}/tests/tools/multiroute_probe.py $<TARGET_FILE:decolog> --${route_case})
            set_tests_properties(multiroute_${route_test_name} PROPERTIES TIMEOUT 50)
        endforeach()
        find_program(DECOLOG_PDFTOTEXT_EXECUTABLE pdftotext)
        if(DECOLOG_PDFTOTEXT_EXECUTABLE)
            add_test(NAME activity_power_pdf COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_SOURCE_DIR}/tests/tools/activity_power_pdf_probe.py $<TARGET_FILE:decolog> ${DECOLOG_PDFTOTEXT_EXECUTABLE})
            set_tests_properties(activity_power_pdf PROPERTIES TIMEOUT 45)
            add_test(NAME activity_utc_pdf COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_SOURCE_DIR}/tests/tools/activity_utc_pdf_probe.py $<TARGET_FILE:decolog> ${DECOLOG_PDFTOTEXT_EXECUTABLE})
            set_tests_properties(activity_utc_pdf PROPERTIES TIMEOUT 45)
        endif()
        add_test(NAME cluster_spot_race COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/tests/tools/cluster_spot_race_probe.py $<TARGET_FILE:decolog>)
        set_tests_properties(cluster_spot_race PROPERTIES TIMEOUT 30)
        add_test(NAME rig_split_manual COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/tests/tools/rig_split_manual_probe.py $<TARGET_FILE:decolog>)
        set_tests_properties(rig_split_manual PROPERTIES TIMEOUT 30)
        add_test(NAME tracker_rig COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/tests/tools/tracker_rig_probe.py $<TARGET_FILE:decolog>)
        set_tests_properties(tracker_rig PROPERTIES TIMEOUT 30)
        add_test(NAME tracker_rig_save COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/tests/tools/tracker_rig_probe.py $<TARGET_FILE:decolog> --save)
        set_tests_properties(tracker_rig_save PROPERTIES TIMEOUT 30)
        add_test(NAME predict_rotor COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/tests/tools/predict_rotor_probe.py $<TARGET_FILE:decolog>)
        set_tests_properties(predict_rotor PROPERTIES TIMEOUT 105)
        add_test(NAME predict_rotor_auto COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/tests/tools/predict_rotor_auto_probe.py $<TARGET_FILE:decolog>)
        set_tests_properties(predict_rotor_auto PROPERTIES TIMEOUT 150)
        add_test(NAME predict_builtin_external COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/tests/tools/predict_builtin_external_probe.py $<TARGET_FILE:decolog>)
        set_tests_properties(predict_builtin_external PROPERTIES TIMEOUT 100)
        add_test(NAME tracker_rig_foreign_udp COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/tests/tools/tracker_rig_probe.py $<TARGET_FILE:decolog> --save --foreign-oversize)
        set_tests_properties(tracker_rig_foreign_udp PROPERTIES TIMEOUT 30)
        add_test(NAME historical_rig COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/tests/tools/historical_rig_probe.py $<TARGET_FILE:decolog>)
        set_tests_properties(historical_rig PROPERTIES TIMEOUT 30)
        add_test(NAME predict_ui COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/tests/tools/predict_ui_probe.py $<TARGET_FILE:decolog> $<TARGET_FILE:tst_journeycolumn>)
        set_tests_properties(predict_ui PROPERTIES TIMEOUT 120)
        add_test(NAME predict_schedule_snapshot COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_SOURCE_DIR}/tests/tools/predict_schedule_snapshot_probe.py $<TARGET_FILE:decolog>)
        set_tests_properties(predict_schedule_snapshot PROPERTIES TIMEOUT 30)
    endif()

    qt_add_executable(tst_bulkresponsiveness tests/tst_bulkresponsiveness.cpp)
    target_include_directories(tst_bulkresponsiveness PRIVATE src)
    target_compile_definitions(tst_bulkresponsiveness PRIVATE DECOLOG_APP="$<TARGET_FILE:decolog>")
    target_link_libraries(tst_bulkresponsiveness PRIVATE decolog_core Qt6::Core Qt6::Test)
    set_target_properties(tst_bulkresponsiveness PROPERTIES WIN32_EXECUTABLE OFF)
    add_dependencies(tst_bulkresponsiveness decolog)
    add_test(NAME bulkresponsiveness COMMAND tst_bulkresponsiveness)

    if(APPLE)
        qt_add_executable(tst_softwaresettings tests/tst_softwaresettings.cpp)
        target_compile_definitions(tst_softwaresettings PRIVATE DECOLOG_APP="$<TARGET_FILE:decolog>")
        target_link_libraries(tst_softwaresettings PRIVATE Qt6::Test Qt6::Gui)
        add_dependencies(tst_softwaresettings decolog)
        add_test(NAME softwaresettings COMMAND tst_softwaresettings)
    endif()

    qt_add_executable(tst_performance tests/tst_performance.cpp)
    target_link_libraries(tst_performance PRIVATE decolog_core Qt6::Test)
    add_test(NAME performance COMMAND tst_performance)
    qt_add_executable(tst_clustercontroller tests/tst_clustercontroller.cpp
        src/app/ClusterController.cpp src/app/ClusterController.h src/app/SpotModel.cpp src/app/SpotModel.h)
    target_include_directories(tst_clustercontroller PRIVATE src)
    target_link_libraries(tst_clustercontroller PRIVATE decolog_core Qt6::Multimedia Qt6::Test)
    set_target_properties(tst_clustercontroller PROPERTIES WIN32_EXECUTABLE OFF)
    add_test(NAME clustercontroller COMMAND tst_clustercontroller)
    # Real QML cluster delegates, driven by a local spot model (no radio/network).
    qt_add_executable(tst_calllists tests/tst_calllists.cpp
        src/app/CallListController.cpp src/app/CallListController.h)
    target_link_libraries(tst_calllists PRIVATE decolog_core Qt6::Test)
    set_target_properties(tst_calllists PROPERTIES WIN32_EXECUTABLE OFF)
    add_test(NAME calllists COMMAND tst_calllists)

    qt_add_executable(tst_calllistview tests/tst_calllistview.cpp
        src/app/CallListController.cpp src/app/CallListController.h)
    target_compile_definitions(tst_calllistview PRIVATE QML_DIR="${CMAKE_SOURCE_DIR}/qml/DecoDXLog")
    target_link_libraries(tst_calllistview PRIVATE decolog_core Qt6::Test Qt6::Quick decodium_ui decodium_uiplugin)
    set_target_properties(tst_calllistview PROPERTIES WIN32_EXECUTABLE OFF)
    add_test(NAME calllistview COMMAND tst_calllistview)
    set_tests_properties(calllistview PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software")

    # Real QML cluster delegates, driven by a local spot model (no radio/network).
    qt_add_executable(tst_clusterview tests/tst_clusterview.cpp
        src/app/ClusterController.cpp src/app/ClusterController.h src/app/SpotModel.cpp src/app/SpotModel.h)
    target_include_directories(tst_clusterview PRIVATE src)
    target_compile_definitions(tst_clusterview PRIVATE QML_DIR="${CMAKE_SOURCE_DIR}/qml/DecoDXLog")
    target_link_libraries(tst_clusterview PRIVATE decolog_core Qt6::Multimedia Qt6::Test
        Qt6::Quick decodium_ui decodium_uiplugin)
    set_target_properties(tst_clusterview PROPERTIES WIN32_EXECUTABLE OFF)
    add_test(NAME clusterview COMMAND tst_clusterview)
    set_tests_properties(clusterview PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software")
    qt_add_executable(tst_traffic tests/tst_traffic.cpp src/app/TrafficMonitor.cpp src/app/TrafficMonitor.h)
    target_include_directories(tst_traffic PRIVATE src)
    target_link_libraries(tst_traffic PRIVATE decolog_core Qt6::Test)
    set_target_properties(tst_traffic PROPERTIES WIN32_EXECUTABLE OFF)
    add_test(NAME traffic COMMAND tst_traffic)
    qt_add_executable(tst_decodefeed tests/tst_decodefeed.cpp src/app/DecodeFeed.cpp src/app/DecodeFeed.h)
    target_include_directories(tst_decodefeed PRIVATE src)
    target_link_libraries(tst_decodefeed PRIVATE decolog_core Qt6::Test)
    set_target_properties(tst_decodefeed PROPERTIES WIN32_EXECUTABLE OFF)
    add_test(NAME decodefeed COMMAND tst_decodefeed)
    qt_add_executable(tst_audiodevices tests/tst_audiodevices.cpp src/app/AudioDevices.cpp src/app/AudioDevices.h)
    target_include_directories(tst_audiodevices PRIVATE src)
    target_link_libraries(tst_audiodevices PRIVATE decolog_core Qt6::Multimedia Qt6::Test)
    set_target_properties(tst_audiodevices PROPERTIES WIN32_EXECUTABLE OFF)
    add_test(NAME audiodevices COMMAND tst_audiodevices)
    set_tests_properties(audiodevices PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    # Il pulsante CW Stop deve raggiungere la stessa radio a cui e' stata
    # inviata la macro: in SO2R puo' essere la radio 2.
    qt_add_executable(tst_rigcontroller tests/tst_rigcontroller.cpp
        src/app/RigController.cpp src/app/RigController.h
        src/app/RadioProfileModel.cpp src/app/RadioProfileModel.h
        src/app/AudioDevices.cpp src/app/AudioDevices.h)
    target_include_directories(tst_rigcontroller PRIVATE src)
    target_link_libraries(tst_rigcontroller PRIVATE decolog_core Qt6::Multimedia Qt6::Test)
    set_target_properties(tst_rigcontroller PROPERTIES WIN32_EXECUTABLE OFF)
    add_test(NAME rigcontroller COMMAND tst_rigcontroller)
    qt_add_executable(tst_voicekeyertransfer tests/tst_voicekeyertransfer.cpp src/app/VoiceKeyerController.cpp src/app/VoiceKeyerController.h src/app/AudioDevices.cpp src/app/AudioDevices.h)
    target_include_directories(tst_voicekeyertransfer PRIVATE src)
    target_link_libraries(tst_voicekeyertransfer PRIVATE decolog_core Qt6::Multimedia Qt6::Test)
    set_target_properties(tst_voicekeyertransfer PROPERTIES WIN32_EXECUTABLE OFF)
    add_test(NAME voicekeyertransfer COMMAND tst_voicekeyertransfer)
    set_tests_properties(voicekeyertransfer PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;DECODXLOG_TEST_SILENT=1")
    set_tests_properties(rigcontroller PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    qt_add_executable(tst_windowmirror tests/tst_windowmirror.cpp src/app/WindowMirror.cpp src/app/WindowMirror.h)
    target_include_directories(tst_windowmirror PRIVATE src)
    target_link_libraries(tst_windowmirror PRIVATE decolog_core Qt6::Quick Qt6::Test)
    set_target_properties(tst_windowmirror PROPERTIES WIN32_EXECUTABLE OFF)
    add_test(NAME windowmirror COMMAND tst_windowmirror)
    set_tests_properties(windowmirror PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    qt_add_executable(tst_so2r tests/tst_so2r.cpp src/app/So2rController.cpp src/app/So2rController.h src/app/RotorController.cpp src/app/RotorController.h)
    target_include_directories(tst_so2r PRIVATE src)
    target_link_libraries(tst_so2r PRIVATE decolog_core Qt6::Test)
    set_target_properties(tst_so2r PROPERTIES WIN32_EXECUTABLE OFF)
    add_test(NAME so2r COMMAND tst_so2r)
    qt_add_executable(tst_activation tests/tst_activation.cpp
        src/app/ActivationController.cpp src/app/ActivationController.h)
    target_include_directories(tst_activation PRIVATE src)
    target_link_libraries(tst_activation PRIVATE decolog_core Qt6::Test)
    set_target_properties(tst_activation PROPERTIES WIN32_EXECUTABLE OFF)
    add_test(NAME activation COMMAND tst_activation)
    # I log della stazione: crearne uno per il contest e ritrovarli tutti.
    qt_add_executable(tst_loglibrary tests/tst_loglibrary.cpp
        src/app/LogLibrary.cpp src/app/LogLibrary.h)
    target_include_directories(tst_loglibrary PRIVATE src)
    target_link_libraries(tst_loglibrary PRIVATE decolog_core Qt6::Test)
    set_target_properties(tst_loglibrary PROPERTIES WIN32_EXECUTABLE OFF)
    add_test(NAME loglibrary COMMAND tst_loglibrary)
    # Le regole dei contest: ogni numero viene da un regolamento.
    qt_add_executable(tst_contestrules tests/tst_contestrules.cpp)
    target_include_directories(tst_contestrules PRIVATE src)
    target_link_libraries(tst_contestrules PRIVATE decolog_core Qt6::Test)
    set_target_properties(tst_contestrules PROPERTIES WIN32_EXECUTABLE OFF)
    add_test(NAME contestrules COMMAND tst_contestrules)
    set_tests_properties(loglibrary PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    # Dal pacchetto UDP al QSO nel log, con il programma vero avviato senza
    # finestra: la prova sa dove sta l'eseguibile, e lo vuole compilato.
    qt_add_executable(tst_udppipeline tests/tst_udppipeline.cpp)
    target_link_libraries(tst_udppipeline PRIVATE decolog_core Qt6::Test)
    target_compile_definitions(tst_udppipeline PRIVATE DECODXLOG_APP="$<TARGET_FILE:decolog>" DECODXLOG_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    set_target_properties(tst_udppipeline PROPERTIES WIN32_EXECUTABLE OFF)
    add_dependencies(tst_udppipeline decolog)
    add_test(NAME udppipeline COMMAND tst_udppipeline)
    set_tests_properties(udppipeline PROPERTIES TIMEOUT 300)

    # Su Windows Qt scrive i suoi messaggi nel canale del debugger quando non
    # trova una console: ctest vede la prova rossa e nessuna riga che dica
    # perche'. Con questo il resoconto esce su stderr e si legge, sul CI come
    # sul proprio computer. Si aggiunge in coda a quello che c'e' gia', perche'
    # qualche prova ha bisogno anche di QT_QPA_PLATFORM.
    get_property(decolog_tests DIRECTORY PROPERTY TESTS)
    foreach(decolog_test IN LISTS decolog_tests)
        set_property(TEST ${decolog_test} APPEND PROPERTY ENVIRONMENT "QT_FORCE_STDERR_LOGGING=1" "DECODXLOG_TEST_SILENT=1")
    endforeach()
endif()

# ── Tools ─────────────────────────────────────────────────────────────────────
if(DECODXLOG_BUILD_TOOLS)
    # Finge di essere Decodium: manda un QSO in LoggedADIF (e/o QSOLogged) sulla
    # porta UDP. Serve a provare la catena ricezione → SQLite → tabella senza
    # radio e senza aprire Decodium.
    qt_add_executable(decodxlog_udpsend tools/udpsend.cpp)
    target_link_libraries(decodxlog_udpsend PRIVATE decolog_core)
    set_target_properties(decodxlog_udpsend PROPERTIES WIN32_EXECUTABLE OFF)
    # Si collega a un nodo, RBN o POTA e stampa gli spot: per provare una fonte.
    qt_add_executable(decodxlog_clusterprobe tools/clusterprobe.cpp)
    target_link_libraries(decodxlog_clusterprobe PRIVATE decolog_core)
    set_target_properties(decodxlog_clusterprobe PROPERTIES WIN32_EXECUTABLE OFF)
    # Quanto regge un log grande: crea un log finto (100.000, un milione di
    # QSO) con l'importazione vera, e misura quello che il programma fa.
    qt_add_executable(decodxlog_benchlog tools/benchlog.cpp src/app/QsoTableModel.cpp src/app/QsoTableModel.h)
    target_include_directories(decodxlog_benchlog PRIVATE src)
    target_link_libraries(decodxlog_benchlog PRIVATE decolog_core)
    if(WIN32)
        target_link_libraries(decodxlog_benchlog PRIVATE psapi)
    endif()
    set_target_properties(decodxlog_benchlog PROPERTIES WIN32_EXECUTABLE OFF)
    # Firma le release: la chiave segreta sta nel portachiavi di chi pubblica.
    qt_add_executable(decodxlog_sign tools/releasesign.cpp)
    target_link_libraries(decodxlog_sign PRIVATE decolog_core)
    set_target_properties(decodxlog_sign PROPERTIES WIN32_EXECUTABLE OFF)
endif()

install(TARGETS decolog
    BUNDLE  DESTINATION .
    RUNTIME DESTINATION bin)
