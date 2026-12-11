// A checkbox in the house style, with an optional line of explanation under it.
import QtQuick
import QtQuick.Controls
import Salvor

CheckBox {
    id: box
    HandCursor {}
    property string description: ""
    property color ink: Theme.text
    // Where the label and explanation wrap.
    property real textWidth: 520
    padding: 0
    spacing: 10
    font.family: Theme.sans
    font.pixelSize: 14
    Accessible.name: text
    Accessible.description: description

    indicator: Rectangle {
        x: box.leftPadding
        y: box.topPadding + 2
        implicitWidth: 16
        implicitHeight: 16
        radius: 3
        color: box.checked ? Theme.text : Theme.field
        border.width: box.visualFocus ? 2 : 1
        border.color: box.visualFocus ? Theme.focus : Theme.buttonLine
        Glyph {
            anchors.centerIn: parent
            visible: box.checked
            name: "check"
            size: 12
            color: Theme.surface
        }
    }

    contentItem: Column {
        leftPadding: box.indicator.width + box.spacing
        spacing: 2
        Text {
            width: Math.min(implicitWidth, box.textWidth)
            text: box.text
            font: box.font
            color: box.ink
            wrapMode: Text.Wrap
        }
        Text {
            width: Math.min(implicitWidth, box.textWidth)
            visible: box.description.length > 0
            text: box.description
            font.family: Theme.sans
            font.pixelSize: 13
            color: Theme.text2
            wrapMode: Text.Wrap
        }
    }
}
