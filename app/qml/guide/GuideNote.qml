// A note in the guide's margin, the way a manual explains beside the steps.
import QtQuick
import QtQuick.Layouts
import Salvor

ColumnLayout {
    id: note
    property string title: ""
    property string text: ""
    Layout.fillWidth: true
    spacing: 4
    Accessible.role: Accessible.StaticText
    Accessible.name: title + ". " + text

    Rectangle {
        Layout.fillWidth: true
        Layout.bottomMargin: 8
        implicitHeight: 1
        color: Theme.line
    }
    Text {
        Layout.fillWidth: true
        text: note.title
        font.family: Theme.sans
        font.pixelSize: 14
        font.weight: Font.DemiBold
        color: Theme.text
        wrapMode: Text.Wrap
    }
    Text {
        Layout.fillWidth: true
        text: note.text
        font.family: Theme.sans
        font.pixelSize: 13
        color: Theme.text2
        wrapMode: Text.Wrap
        lineHeight: 1.1
    }
}
