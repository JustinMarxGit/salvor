// Disk tools: Identify files now; geometry, the table type, the sector viewer and the
// I/O options are listed as they're coming (milestone M5).
import QtQuick
import QtQuick.Layouts
import Salvor

ColumnLayout {
    id: tools
    // A feature chosen in search.
    property string highlight: ""
    signal identify(var paths)
    spacing: 18

    readonly property var tab: Theme.tab("disk-tools")

    RowLayout {
        spacing: 10
        Text {
            text: tools.tab.title || ""
            font.family: Theme.sans
            font.pixelSize: 18
            font.weight: Font.DemiBold
            color: Theme.text
            Accessible.role: Accessible.Heading
        }
        Tag { text: tools.tab.tool || "" }
    }

    ColumnLayout {
        Layout.fillWidth: true
        Layout.maximumWidth: 720
        spacing: 8
        RowLayout {
            spacing: 8
            Rectangle {
                visible: tools.highlight.startsWith("identify.")
                implicitWidth: 3
                implicitHeight: 14
                color: Theme.accent
            }
            SectionLabel { text: qsTr("Identify files") }
        }
        Text {
            Layout.fillWidth: true
            text: qsTr("What files really are, from what's inside them, the way PhotoRec recognises them: for files with the wrong extension or none, and to check recovered files are whole. It works on any files on this computer, not just this drive.")
            font.family: Theme.sans
            font.pixelSize: 13
            color: Theme.text2
            wrapMode: Text.Wrap
        }
        SButton {
            text: qsTr("Identify files…")
            onClicked: tools.identify([])
        }
    }

    ColumnLayout {
        Layout.fillWidth: true
        Layout.topMargin: 10
        spacing: 10
        visible: coming.features.length > 0
        SectionLabel { text: qsTr("Coming to this tab") }
        ComingTab {
            id: coming
            Layout.fillWidth: true
            intro: false
            onlyPlanned: true
            tab: tools.tab
            highlight: tools.highlight
        }
    }
}
