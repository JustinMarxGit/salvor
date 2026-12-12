pragma ComponentBehavior: Bound
// Files found, by kind: a number for each kind someone asked for and any other that
// turned up, beside the colour the sector map gives that kind.
import QtQuick
import QtQuick.Layouts
import Salvor

Flow {
    id: tiles
    // guide.mjs countByKind(): { photos, video, audio, documents, other, total }.
    property var counts: ({})
    property var kinds: []
    spacing: 28

    readonly property var titles: ({
        photos: qsTr("Photos"), video: qsTr("Videos"), audio: qsTr("Music and recordings"),
        documents: qsTr("Documents"), other: qsTr("Other files")
    })
    readonly property var shown: {
        const all = kinds.indexOf("everything") >= 0
        return ["photos", "video", "audio", "documents", "other"]
            .filter(k => all || kinds.indexOf(k) >= 0 || (counts[k] || 0) > 0)
    }

    Repeater {
        model: tiles.shown
        delegate: ColumnLayout {
            id: tile
            required property string modelData
            spacing: 2
            Accessible.role: Accessible.StaticText
            Accessible.name: tiles.titles[modelData] + ": " + (tiles.counts[modelData] || 0)
            Text {
                text: Theme.grouped(tiles.counts[tile.modelData] || 0)
                font.family: Theme.mono
                font.pixelSize: 28
                font.weight: Font.Medium
                color: Theme.text
            }
            RowLayout {
                spacing: 6
                Rectangle {
                    implicitWidth: 10
                    implicitHeight: 10
                    // Music is grey on the sector map, like every kind but three.
                    color: Theme.kindColor(tile.modelData === "audio" ? "other" : tile.modelData)
                }
                Text {
                    text: tiles.titles[tile.modelData]
                    font.family: Theme.sans
                    font.pixelSize: 13
                    color: Theme.text2
                }
            }
        }
    }
}
