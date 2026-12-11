pragma ComponentBehavior: Bound
// One of a few options as joined buttons: System · Light · Dark.
import QtQuick
import QtQuick.Controls
import Salvor

Row {
    id: choice
    // [{ value, label }]
    property var options: []
    property string value: ""
    signal picked(string value)
    spacing: -1
    Accessible.role: Accessible.Grouping

    Repeater {
        model: choice.options
        delegate: AbstractButton {
            id: option
            HandCursor {}
            required property var modelData
            required property int index
            readonly property bool current: choice.value === modelData.value
            readonly property bool first: index === 0
            readonly property bool last: index === choice.options.length - 1
            z: current || visualFocus ? 1 : 0
            hoverEnabled: true
            padding: 7
            leftPadding: 14
            rightPadding: 14
            Accessible.role: Accessible.RadioButton
            Accessible.name: modelData.label
            Accessible.checked: current
            onClicked: choice.picked(modelData.value)
            contentItem: Text {
                text: option.modelData.label
                font.family: Theme.sans
                font.pixelSize: 13
                font.weight: option.current ? Font.Medium : Font.Normal
                color: option.current ? Theme.surface : Theme.text
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
            }
            background: Rectangle {
                topLeftRadius: option.first ? 4 : 0
                bottomLeftRadius: option.first ? 4 : 0
                topRightRadius: option.last ? 4 : 0
                bottomRightRadius: option.last ? 4 : 0
                color: option.current ? Theme.text : (option.hovered ? Theme.hover : Theme.field)
                border.width: option.visualFocus ? 2 : 1
                border.color: option.visualFocus ? Theme.focus : (option.current ? Theme.text : Theme.buttonLine)
            }
        }
    }
}
