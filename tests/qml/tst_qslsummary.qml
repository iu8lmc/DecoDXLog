import QtQuick
import QtTest
import "../../qml/DecoDXLog"
TestCase {
    id: testCase
    name: "QslSummaryReconcile"
    when: windowShown
    visible: true
    property var decolog: fake
    QtObject {
        id: fake
        property var qslImport: ({runs: [], rows: []})
        signal eqslCardReady(string key, string fileUrl, string error)
        function qsoDetail(id) { return ({}) }
        function requestEqslCard(row) { return "" }
        function clearQslImport() {}
    }
    Component { id: dialog; QslImportDialog {} }
    function test_sharedReport() {
        let d = createTemporaryObject(dialog, testCase)
        verify(d)
        d.kindFilter = ""
        const a = {downloadId:"one",label:"QRZ",service:"qrz",kind:"other_profile",qsoId:42,call:"K1ABC",band:"20m",mode:"FT8",on:"2026-01-01T10:00:00"}
        const missing = {downloadId:"one",label:"QRZ",service:"qrz",kind:"notfound",qsoId:0,call:"K1MISS",band:"20m",mode:"FT8",on:"2026-01-01T10:00:00"}
        const other = Object.assign({},missing,{label:"QRZ IV3FPS"})
        fake.qslImport = {runs:[{label:"QRZ",downloadId:"one"},{label:"QRZ IV3FPS",downloadId:"one",matchedIds:[42]}],rows:[a,missing,other]}
        compare(d.shown.length, 1)
        compare(d.shown[0].call, "K1MISS")
        fake.qslImport = {runs:[{label:"QRZ",downloadId:"one"},{label:"QRZ IV3FPS",downloadId:"one",matchedIds:[42],error:"failed"}],rows:[a,missing,other]}
        compare(d.shown.length, 2)
        d.labelFilter = "QRZ IV3FPS"
        compare(d.shown.length, 1)
        d.labelFilter = ""
        const separate = Object.assign({}, other, {downloadId:"two"})
        fake.qslImport = {runs:[{label:"QRZ",downloadId:"one"},{label:"QRZ IV3FPS",downloadId:"two",matchedIds:[42]}],rows:[a,missing,separate]}
        compare(d.shown.length, 3)
    }

    function test_reportedProfileCountsAB() {
        const d = createTemporaryObject(dialog, testCase)
        verify(d)
        d.kindFilter = ""
        const rows = []
        const ids = []
        for (let i = 0; i < 62; ++i) {
            ids.push(i + 1)
            rows.push({downloadId:"shared",label:"QRZ",service:"qrz",kind:"other_profile",
                       qsoId:i + 1,call:"K" + i,band:"20m",mode:"FT8",on:"2026-12-01T10:00:00"})
        }
        for (const call of ["UA3RHH", "OM3DX"]) {
            const missing = {downloadId:"shared",label:"QRZ",service:"qrz",kind:"notfound",qsoId:0,
                             call:call,band:"15m",mode:"FT8",on:"2026-12-02T10:30:00",station:"IV3FPS"}
            rows.push(missing)
            rows.push(Object.assign({}, missing, {label:"QRZ IV3FPS"}))
        }
        fake.qslImport = {runs:[{label:"QRZ",downloadId:"shared"},
                                {label:"QRZ IV3FPS",downloadId:"shared",matchedIds:ids}],rows:rows}
        compare(d.shown.length, 2)
        compare(d.shown[0].call, "UA3RHH")
        compare(d.shown[1].call, "OM3DX")
        const distinctRows = rows.map(r => r.label === "QRZ IV3FPS"
                                         ? Object.assign({}, r, {downloadId:"other"}) : r)
        fake.qslImport = {runs:[{label:"QRZ",downloadId:"shared"},
                                {label:"QRZ IV3FPS",downloadId:"other",matchedIds:ids}],rows:distinctRows}
        compare(d.shown.length, 66)
    }
}
