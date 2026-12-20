import QtQuick
import "../../qml/DecoDXLog"

LogbookPanel {
    id: logbook
    width: 610; height: 360
    property QtObject controller: QtObject {
        signal logbookPreferenceChanged(string key, var value)
        function publishLogbookPreference(key, value) { logbookPreferenceChanged(key, value) }
        function persistLogbookSavedFilters(value) { logbookPreferenceChanged("savedFilters", value) }
        property var qsoModel: records
        property string lookupCall: ""
        function lookupLogbookRow(row) { lookupCall = qsoModel.callAt(row) }
        property var logColors: ({})
        property var logs: ({logs: []})
        property var cards: ({operationBusy: false})
        property var qsl: ({services: [], busy: false})
        property ListModel stationProfiles: ListModel { function byId(id) { return {} } }
        property int bulkProgress: -1
        property int importProgress: -1
        property bool importUndoRunning: false
        property bool importUndoPreviewing: false
        property bool clientConnected: false
        property int callbookQueued: 0
        property bool udpResendBusy: false
        property string udpForward: ""
        property string udpForwardError: ""
        property string callbookProvider: "off"
        property var duplicates: ({groups: [], error: "", searched: false, busy: false, merging: false, windowMinutes: 5})
        property int damagedFieldCountCached: 0
        property string dateHint: ""
        signal bulkEditFinished(int changed, int unchanged, int failed, string error)
        function utcNow() { return {date: ""} }
        function showDate(date) { return date }
        function readDate(date) { return date }
        function dxccName(id) { return "" }
        function bulkFields() { return [] }
        function dxccInLog() { return [] }
    }
    property var decolog: controller
    property ListModel records: ListModel {
        property var columnLayout: ["call"]
        property int columns: 1
        property int totalCount: count
        property bool busy: false
        property string sortKey: "utc"
        property bool sortAscending: false
        property bool filtered: false
        property string filterText: ""
        property var fieldFilters: ({})
        property var bandFilter: []
        property var modeFilter: []
        property string monthFilter: ""
        property string dateFrom: ""
        property string dateTo: ""
        property string tagFilter: ""
        property string qslFilter: ""
        property int dxccFilter: 0
        property int profileFilter: 0
        signal sortChanged()
        signal fieldValuesReady(string key, var values)
        signal fieldValuesUnavailable(string key)
        signal logsSearched(var rows, var perLog)
        function fieldFilterLabel(key) { return key }
        function rowForId(id) { return id - 1 }
        function valueFor(row, key) { return "" }
        function setSort(key, ascending) {}
        function columnKey(index) { return "call" }
        function columnWidthHint(index) { return 135 }
        function idAt(index) { return get(index).qsoId }
        function callAt(index) { return get(index).display }
        function bandsInLog() { return [] }
        function modesInLog() { return [] }
        function tagsInLog() { return [] }
        function fieldFilterChoices() { return [] }
        function availableColumns() { return [] }
        ListElement { display: "9H1SR"; columnKey: "call"; modeName: "FT8"; isNew: false; qsoId: 1; rowCategory: ""; qslState: 0 }
        ListElement { display: "K1UNKNOWN"; columnKey: "call"; modeName: "CW"; isNew: false; qsoId: 2; rowCategory: ""; qslState: 0 }
    }
}
