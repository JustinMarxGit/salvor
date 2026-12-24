// A section that opens and closes: a chevron and its title, and what's in it under them
// while it's open. For what experts read and beginners can leave shut, such as
// TestDisk's own text.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Salvor

ColumnLayout {
    id: disclosure
    property string title: ""
    property bool open: false
    // A second, quieter part of the title: "3 lines".
    property string note: ""
    default property alias content: body.data
    spacing: 8

    AbstractButton {
        id: toggle
        HandCursor {}
        Layout.fillWidth: true
        hoverEnabled: true
        focusPolicy: Qt.StrongFocus
        padding: 2
        // The focus ring sits outside the title.
        topInset: -2
        bottomInset: -2
        leftInset: -2
        rightInset: -2
        Accessible.role: Accessible.Button
        // The note (what it's for, or what's chosen) is read out with the title.
        Accessible.name: disclosure.note.length > 0 ? disclosure.title + ", " + disclosure.note : disclosure.title
        Accessible.description: disclosure.open ? qsTr("Open. Activate to close it.") : qsTr("Closed. Activate to open it.")
        onClicked: disclosure.open = !disclosure.open
        contentItem: RowLayout {
            spacing: 8
            Glyph {
                name: "chevron"
                size: 12
                rotation: disclosure.open ? 90 : 0
                color: Theme.text2
            }
            Text {
                text: disclosure.title
                font.family: Theme.sans
                font.pixelSize: 13
                font.weight: Font.Medium
                color: toggle.hovered ? Theme.text : Theme.text2
            }
            // Without a note, this keeps the title beside the chevron.
            Item {
                Layout.fillWidth: true
                visible: disclosure.note.length === 0
            }
            Text {
                Layout.fillWidth: true
                visible: disclosure.note.length > 0
                text: disclosure.note
                font.family: Theme.sans
                font.pixelSize: 12
                color: Theme.text3
                elide: Text.ElideRight
            }
        }
        background: Rectangle {
            radius: 3
            color: "transparent"
            border.width: toggle.visualFocus ? 2 : 0
            border.color: Theme.focus
        }
    }

    ColumnLayout {
        id: body
        Layout.fillWidth: true
        Layout.leftMargin: 20
        visible: disclosure.open
        spacing: 6
    }
}
