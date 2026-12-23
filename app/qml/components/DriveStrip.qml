pragma ComponentBehavior: Bound
// The partition map in one slim line, for the guide's chosen drive: each part in its
// filesystem's colour, free space hatched grey, and, when one part is to be searched,
// the others faded.
import QtQuick
import Salvor

Rectangle {
    id: strip
    property var result: null
    // The part to be searched (its index), or -1 for the whole drive.
    property int selectedIndex: -1
    readonly property var segments: Theme.mapSegments(result)

    implicitHeight: 10
    radius: 2
    color: Theme.field
    border.width: 1
    border.color: Theme.mapLine
    clip: true
    Accessible.role: Accessible.Graphic
    Accessible.name: qsTr("The drive drawn to scale")
    Accessible.description: {
        const parts = segments.filter(s => s.kind === "part")
        if (parts.length === 0)
            return qsTr("No parts found on it")
        return qsTr("%n part(s)", "", parts.length) + ": " + parts.map(s => {
            const name = s.part.label || s.part.fs_name || s.part.fs
            return name + " " + Theme.bytes(s.size)
        }).join(", ")
    }

    Row {
        id: blocks
        x: 1
        y: 1
        width: strip.width - 2
        height: strip.height - 2
        readonly property var sizes: Theme.mapWidths(strip.segments, width, 3)
        Repeater {
            model: strip.segments
            delegate: Rectangle {
                required property var modelData
                required property int index
                readonly property bool free: modelData.kind === "free"
                width: blocks.sizes[index] || 0
                height: blocks.height
                color: free ? Theme.mapEmpty : Theme.fsColor(modelData.part.fs)
                opacity: free || strip.selectedIndex < 0 || modelData.part.index === strip.selectedIndex ? 1 : 0.35
                // a hairline between neighbours, as on the big map
                Rectangle {
                    anchors.right: parent.right
                    width: 1
                    height: parent.height
                    visible: parent.index < strip.segments.length - 1
                    color: Theme.mapLine
                }
            }
        }
    }
}
