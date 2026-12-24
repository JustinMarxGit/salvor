pragma ComponentBehavior: Bound
// The drive drawn to scale: one block per partition in its filesystem's colour,
// hatched where nothing is allocated, with a ruler and a legend underneath. On the
// Partitions tab, partitions a search found that the table doesn't have (found: true)
// are a lighter tint with a dashed outline.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Shapes
import Salvor

ColumnLayout {
    id: map
    property var result: null
    property int selectedIndex: -1
    signal partitionClicked(int index)
    spacing: 0
    Accessible.role: Accessible.Graphic
    Accessible.name: qsTr("Partition map, drawn to scale")

    readonly property real driveSize: result ? result.source.size : 0
    readonly property var segments: Theme.mapSegments(result)
    readonly property real freeBytes: segments.reduce((sum, s) => sum + (s.kind === "free" ? s.size : 0), 0)
    readonly property bool anyFound: segments.some(s => s.kind === "part" && s.part.found === true)
    // A filesystem's colour, washed toward the surface: a partition not in the table yet.
    function tint(c) {
        const base = Theme.surface
        return Qt.tint(c, Qt.rgba(base.r, base.g, base.b, Theme.dark ? 0.55 : 0.68))
    }
    // Small partitions keep a few pixels so they can still be seen and clicked.
    function widths(total) {
        return Theme.mapWidths(segments, total, 6)
    }

    Rectangle {
        id: frame
        Layout.fillWidth: true
        implicitHeight: 50
        radius: 3
        color: Theme.field
        border.width: 1
        border.color: Theme.mapLine
        clip: true

        Row {
            id: blocks
            x: 1
            y: 1
            width: frame.width - 2
            height: frame.height - 2
            readonly property var sizes: map.widths(width)

            Repeater {
                model: map.segments
                delegate: Item {
                    id: block
                    required property var modelData
                    required property int index
                    readonly property bool free: modelData.kind === "free"
                    readonly property var part: modelData.part
                    readonly property bool chosen: !free && part.index === map.selectedIndex
                    readonly property bool found: !free && part.found === true
                    width: blocks.sizes[index] || 0
                    height: blocks.height

                    Canvas {
                        id: hatch
                        anchors.fill: parent
                        visible: block.free
                        onWidthChanged: requestPaint()
                        onPaint: {
                            const ctx = getContext("2d")
                            ctx.fillStyle = Theme.hatchB
                            ctx.fillRect(0, 0, width, height)
                            ctx.strokeStyle = Theme.hatchA
                            ctx.lineWidth = 3
                            for (let x = -height; x < width + height; x += 7) {
                                ctx.beginPath()
                                ctx.moveTo(x, 0)
                                ctx.lineTo(x + height, height)
                                ctx.stroke()
                            }
                        }
                        Connections {
                            target: Theme
                            function onDarkChanged() { hatch.requestPaint() }
                        }
                    }

                    Rectangle {
                        anchors.fill: parent
                        visible: !block.free
                        color: block.free ? "transparent" : block.found ? map.tint(Theme.fsColor(block.part.fs)) : Theme.fsColor(block.part.fs)
                        Rectangle {
                            anchors.fill: parent
                            color: "#FFFFFF"
                            opacity: area.containsMouse ? 0.12 : 0
                        }
                        Rectangle {
                            anchors.fill: parent
                            anchors.margins: 3
                            color: "transparent"
                            border.width: 2
                            border.color: Theme.accent
                            visible: block.chosen && !block.found
                        }
                        // Found, not in the table: a dashed outline (solid once chosen).
                        Shape {
                            anchors.fill: parent
                            anchors.margins: 4
                            visible: block.found && block.width > 10
                            ShapePath {
                                strokeColor: Theme.accent
                                strokeWidth: block.chosen ? 3 : 2
                                strokeStyle: block.chosen ? ShapePath.SolidLine : ShapePath.DashLine
                                dashPattern: [2.5, 1.5]
                                fillColor: "transparent"
                                startX: 0; startY: 0
                                PathLine { x: block.width - 8; y: 0 }
                                PathLine { x: block.width - 8; y: block.height - 8 }
                                PathLine { x: 0; y: block.height - 8 }
                                PathLine { x: 0; y: 0 }
                            }
                        }
                        Column {
                            anchors.fill: parent
                            anchors.leftMargin: 10
                            anchors.rightMargin: 6
                            anchors.topMargin: 7
                            visible: block.width > 44
                            spacing: 0
                            Text {
                                width: parent.width
                                text: {
                                    // Free space has no partition: this is hidden there.
                                    if (block.free)
                                        return ""
                                    const name = Theme.partitionName(map.result.source.path, block.part.index)
                                    const label = block.part.label || block.part.name || ""
                                    const text = [name, label].filter(s => s.length > 0).join(" · ") || block.part.fs_name || qsTr("Partition")
                                    return block.found ? qsTr("%1 · found").arg(text) : text
                                }
                                font.family: Theme.sans
                                font.pixelSize: 12
                                font.weight: Font.DemiBold
                                color: block.found ? Theme.text : "#FFFFFF"
                                elide: Text.ElideRight
                            }
                            Text {
                                width: parent.width
                                text: block.free ? "" : (block.part.fs_name || qsTr("Unknown")) + " · " + Theme.bytes(block.part.size)
                                font.family: Theme.mono
                                font.pixelSize: 11
                                color: block.found ? Theme.text : "#FFFFFF"
                                elide: Text.ElideRight
                            }
                        }
                    }

                    Rectangle {
                        anchors.right: parent.right
                        width: 1
                        height: parent.height
                        color: Theme.mapLine
                        visible: block.index < map.segments.length - 1
                    }

                    MouseArea {
                        id: area
                        anchors.fill: parent
                        hoverEnabled: true
                        enabled: !block.free
                        cursorShape: block.free ? Qt.ArrowCursor : Qt.PointingHandCursor
                        onClicked: map.partitionClicked(block.part.index)
                        ToolTip.visible: containsMouse
                        ToolTip.delay: 400
                        ToolTip.text: block.free ? "" : qsTr("%1, %2, sectors %3 to %4")
                            .arg(block.part.fs_name || qsTr("Unknown filesystem"))
                            .arg(Theme.bytes(block.part.size))
                            .arg(Theme.grouped(block.part.start))
                            .arg(Theme.grouped(block.part.end))
                            + (block.found ? "\n" + qsTr("Found by a search, not in the table yet") : "")
                    }
                }
            }
        }
    }

    Canvas {
        id: ruler
        Layout.fillWidth: true
        Layout.topMargin: 3
        implicitHeight: 6
        onWidthChanged: requestPaint()
        onPaint: {
            const ctx = getContext("2d")
            ctx.clearRect(0, 0, width, height)
            ctx.fillStyle = Theme.rulerTick
            for (let i = 0; i <= 20; i++)
                ctx.fillRect(Math.min(width - 1, Math.round(i * width / 20)), 0, 1, height)
        }
        Connections {
            target: Theme
            function onDarkChanged() { ruler.requestPaint() }
        }
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: 0
        Repeater {
            model: 5
            delegate: Text {
                required property int index
                Layout.fillWidth: true
                horizontalAlignment: index === 0 ? Text.AlignLeft : (index === 4 ? Text.AlignRight : Text.AlignHCenter)
                text: map.driveSize > 0 ? (index === 0 ? "0" : Theme.roundBytes(map.driveSize * index / 4)) : ""
                font.family: Theme.mono
                font.pixelSize: 11
                color: Theme.text3
                Accessible.ignored: true
            }
        }
    }

    Flow {
        Layout.fillWidth: true
        Layout.topMargin: 6
        spacing: 18
        Repeater {
            model: {
                const seen = {}
                const entries = []
                for (const s of map.segments) {
                    if (s.kind === "part" && !seen[s.part.fs]) {
                        seen[s.part.fs] = true
                        entries.push({ fs: s.part.fs, name: s.part.fs_name || qsTr("Unknown") })
                    }
                }
                return entries
            }
            delegate: Row {
                id: legendEntry
                required property var modelData
                spacing: 6
                Rectangle {
                    anchors.verticalCenter: parent.verticalCenter
                    width: 10
                    height: 10
                    color: Theme.fsColor(legendEntry.modelData.fs)
                }
                Text {
                    text: legendEntry.modelData.name
                    font.family: Theme.sans
                    font.pixelSize: 12
                    color: Theme.text2
                }
            }
        }
        Row {
            visible: map.anyFound
            spacing: 6
            Rectangle {
                anchors.verticalCenter: parent.verticalCenter
                width: 10
                height: 10
                color: "transparent"
                border.width: 2
                border.color: Theme.accent
            }
            Text {
                text: qsTr("Found by search, not in the table yet")
                font.family: Theme.sans
                font.pixelSize: 12
                color: Theme.text2
            }
        }
        Row {
            visible: map.freeBytes > 0
            spacing: 6
            Canvas {
                anchors.verticalCenter: parent.verticalCenter
                width: 10
                height: 10
                onPaint: {
                    const ctx = getContext("2d")
                    ctx.fillStyle = Theme.hatchB
                    ctx.fillRect(0, 0, width, height)
                    ctx.strokeStyle = Theme.frameLine
                    ctx.lineWidth = 2
                    for (let x = -10; x < 20; x += 4) {
                        ctx.beginPath()
                        ctx.moveTo(x, 0)
                        ctx.lineTo(x + 10, 10)
                        ctx.stroke()
                    }
                }
            }
            Text {
                text: qsTr("Unallocated · %1").arg(Theme.bytes(map.freeBytes))
                font.family: Theme.sans
                font.pixelSize: 12
                color: Theme.text2
            }
        }
    }
}
