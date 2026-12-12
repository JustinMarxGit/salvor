pragma ComponentBehavior: Bound
// The sector map (Deep scan): the partition or drive in equal parts, each coloured by
// the kind of file PhotoRec saved most of from it, and how far the scan has read. One
// canvas, so a big map costs no more than a small one.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Salvor

ColumnLayout {
    id: sectorMap
    // From the engine, one number per part: for the type of file with the most bytes saved
    // from it, its place in types (extensions as saved: jpg, wav, docx); -1 for nothing
    // (yet), -2 for a part the scan doesn't search (free space only: in use by files that
    // are still there).
    property var cells: []
    property var types: []
    property int count: cells.length > 0 ? cells.length : 480
    // How many bytes the map covers, and whether that is a partition or the whole drive.
    property real size: 0
    property bool partition: false
    // Parts read so far, from the start, and the part being read now (-1 for none).
    property int scanned: 0
    property int reading: -1
    // While the scan runs.
    property bool live: true
    readonly property int columns: 40
    spacing: 8

    // ---- what a part holds -----------------------------------------------------------------
    // Each type's kind, worked out once per map rather than once per square.
    readonly property var typeKinds: types.map(t => Theme.typeKind(t))
    readonly property var kindTitles: ({
        photos: qsTr("Photos"), video: qsTr("Video"), documents: qsTr("Documents"), other: qsTr("Other kinds")
    })
    function cellValue(i) {
        return i < cells.length ? cells[i] : -1
    }
    function kindOf(value) {
        return typeKinds[value] || "other"
    }

    // Which kinds and states are on the map, for the legend.
    readonly property var present: {
        const seen = { photos: false, video: false, documents: false, other: false, empty: false, skipped: false, found: 0 }
        for (let i = 0; i < count; i++) {
            const v = cellValue(i)
            if (v >= 0) {
                seen[kindOf(v)] = true
                seen.found++
            } else if (v === -2) {
                seen.skipped = true
            } else if (i < scanned && !(live && i === reading)) {
                seen.empty = true
            }
        }
        return seen
    }
    readonly property var legend: {
        const items = []
        for (const k of ["photos", "video", "documents", "other"]) {
            if (present[k])
                items.push({ title: kindTitles[k], look: "fill", color: Theme.kindColor(k) })
        }
        if (present.empty)
            items.push({ title: qsTr("Read, nothing found"), look: "fill", color: Theme.mapEmpty })
        if (present.skipped)
            items.push({ title: qsTr("In use, not searched"), look: "skipped", color: Theme.text3 })
        if (live && reading >= 0)
            items.push({ title: qsTr("Reading now"), look: "fill", color: Theme.text })
        if (scanned < count)
            items.push({ title: live ? qsTr("Not read yet") : qsTr("Not read"), look: "outline", color: Theme.line })
        return items
    }

    // 1.2 GB – 1.3 GB: JPG picture, photos.
    function describe(i) {
        const per = size / count
        const where = Theme.bytes(i * per) + " – " + Theme.bytes((i + 1) * per)
        const v = cellValue(i)
        let what
        if (v >= 0) {
            const name = Theme.typeName(types[v])
            what = (name.length > 0 ? qsTr("mostly .%1 files, %2").arg(types[v]).arg(name)
                                    : qsTr("mostly .%1 files").arg(types[v])) + " (" + kindTitles[kindOf(v)] + ")"
        }
        else if (v === -2)
            what = qsTr("in use by files that are still there, so free space only doesn't search it")
        else if (live && i === reading)
            what = qsTr("reading now")
        else if (i < scanned)
            what = qsTr("read, nothing found")
        else
            what = live ? qsTr("not read yet") : qsTr("not read")
        return where + ": " + what
    }

    // ---- caption --------------------------------------------------------------------------
    RowLayout {
        Layout.fillWidth: true
        spacing: 12
        SectionLabel { text: qsTr("Sector map") }
        Text {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignRight
            text: sectorMap.size > 0
                ? (sectorMap.partition
                    ? qsTr("Each square is about %1 of the partition, coloured by the kind of file found there")
                    : qsTr("Each square is about %1 of the drive, coloured by the kind of file found there"))
                      .arg(Theme.bytes(sectorMap.size / sectorMap.count))
                : ""
            font.family: Theme.sans
            font.pixelSize: 12
            color: Theme.text2
            wrapMode: Text.Wrap
        }
    }

    // ---- the squares ------------------------------------------------------------------------
    Canvas {
        id: canvas
        Layout.fillWidth: true
        readonly property real gap: width >= 500 ? 3 : 2
        readonly property real cell: Math.max(2, (width - (sectorMap.columns - 1) * gap) / sectorMap.columns)
        readonly property int rows: Math.ceil(sectorMap.count / sectorMap.columns)
        implicitHeight: rows * cell + (rows - 1) * gap
        Accessible.role: Accessible.Graphic
        Accessible.name: qsTr("Sector map")
        Accessible.description: qsTr("%1 of %2 parts read; files found in %3 of them.")
            .arg(Math.min(sectorMap.scanned, sectorMap.count)).arg(sectorMap.count).arg(sectorMap.present.found)

        // Anything that changes the picture.
        readonly property var inputs: [sectorMap.cells, sectorMap.scanned, sectorMap.reading, sectorMap.live,
            sectorMap.typeKinds, hover.cell, Theme.dark, width, height]
        onInputsChanged: requestPaint()

        function cellAt(x, y) {
            const col = Math.floor(x / (cell + gap))
            const row = Math.floor(y / (cell + gap))
            const i = row * sectorMap.columns + col
            return col >= 0 && col < sectorMap.columns && row >= 0 && i < sectorMap.count ? i : -1
        }

        onPaint: {
            const ctx = getContext("2d")
            ctx.reset()
            const cols = sectorMap.columns
            for (let i = 0; i < sectorMap.count; i++) {
                const col = i % cols
                const row = Math.floor(i / cols)
                const x = Math.round(col * (cell + gap))
                const y = Math.round(row * (cell + gap))
                const w = Math.round(col * (cell + gap) + cell) - x
                const h = Math.round(row * (cell + gap) + cell) - y
                const v = sectorMap.cellValue(i)
                if (sectorMap.live && i === sectorMap.reading) {
                    ctx.fillStyle = Theme.text
                    ctx.fillRect(x, y, w, h)
                } else if (v >= 0) {
                    ctx.fillStyle = Theme.kindColor(sectorMap.kindOf(v))
                    ctx.fillRect(x, y, w, h)
                } else if (v === -2) {
                    ctx.strokeStyle = Theme.line
                    ctx.lineWidth = 1
                    ctx.strokeRect(x + 0.5, y + 0.5, w - 1, h - 1)
                    ctx.strokeStyle = Theme.text3
                    ctx.beginPath()
                    ctx.moveTo(x + 2, y + h - 2)
                    ctx.lineTo(x + w - 2, y + 2)
                    ctx.stroke()
                } else if (i < sectorMap.scanned) {
                    ctx.fillStyle = Theme.mapEmpty
                    ctx.fillRect(x, y, w, h)
                } else {
                    ctx.strokeStyle = Theme.line
                    ctx.lineWidth = 1
                    ctx.strokeRect(x + 0.5, y + 0.5, w - 1, h - 1)
                }
                if (i === hover.cell) {
                    ctx.strokeStyle = Theme.text
                    ctx.lineWidth = 1.5
                    ctx.strokeRect(x - 1, y - 1, w + 2, h + 2)
                }
            }
        }

        MouseArea {
            id: hover
            anchors.fill: parent
            hoverEnabled: true
            acceptedButtons: Qt.NoButton
            readonly property int cell: containsMouse ? canvas.cellAt(mouseX, mouseY) : -1
            ToolTip.visible: cell >= 0
            ToolTip.delay: 250
            ToolTip.text: cell >= 0 ? sectorMap.describe(cell) : ""
        }
    }

    // ---- legend -----------------------------------------------------------------------------
    Flow {
        Layout.fillWidth: true
        spacing: 16
        Repeater {
            model: sectorMap.legend
            delegate: RowLayout {
                id: entry
                required property var modelData
                spacing: 6
                Canvas {
                    id: swatch
                    implicitWidth: 10
                    implicitHeight: 10
                    readonly property var inputs: [entry.modelData, Theme.dark]
                    onInputsChanged: requestPaint()
                    onPaint: {
                        const ctx = getContext("2d")
                        ctx.reset()
                        if (entry.modelData.look === "fill") {
                            ctx.fillStyle = entry.modelData.color
                            ctx.fillRect(0, 0, width, height)
                            return
                        }
                        ctx.strokeStyle = Theme.line
                        ctx.lineWidth = 1
                        ctx.strokeRect(0.5, 0.5, width - 1, height - 1)
                        if (entry.modelData.look === "skipped") {
                            ctx.strokeStyle = entry.modelData.color
                            ctx.beginPath()
                            ctx.moveTo(2, height - 2)
                            ctx.lineTo(width - 2, 2)
                            ctx.stroke()
                        }
                    }
                }
                Text {
                    text: entry.modelData.title
                    font.family: Theme.sans
                    font.pixelSize: 12
                    color: Theme.text2
                }
            }
        }
    }
}
