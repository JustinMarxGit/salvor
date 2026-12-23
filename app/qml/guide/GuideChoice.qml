// One answer in the guided recovery: a row to choose, with a round mark (one of
// several) or a box (any of several), a title, a line of detail, facts at the right
// (sizes) and, once chosen, more to read.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Salvor

AbstractButton {
    id: choice
    HandCursor {}
    property bool chosen: false
    // A box rather than a round mark.
    property bool multiple: false
    property string detail: ""
    property string facts: ""
    property string tag: ""
    // Shown under the detail once chosen.
    property string more: ""
    // Drawn under the text (the chosen drive's strip), when given.
    property Component below: null
    Layout.fillWidth: true
    hoverEnabled: true
    padding: 10
    leftPadding: 16
    rightPadding: 16
    Accessible.role: multiple ? Accessible.CheckBox : Accessible.RadioButton
    Accessible.name: text
    Accessible.description: chosen && more.length > 0 ? detail + " " + more : detail
    Accessible.checked: chosen

    background: Rectangle {
        radius: 4
        color: choice.chosen ? Theme.selected : (choice.hovered ? Theme.hover : Theme.field)
        border.width: choice.visualFocus ? 2 : 1
        border.color: choice.visualFocus ? Theme.focus : (choice.chosen ? Theme.buttonLine : Theme.line)
        Rectangle {
            visible: choice.chosen
            width: 3
            height: parent.height
            radius: 1
            color: Theme.accent
        }
    }

    contentItem: RowLayout {
        spacing: 14

        Rectangle {
            Layout.alignment: Qt.AlignTop
            Layout.topMargin: 3
            implicitWidth: 16
            implicitHeight: 16
            radius: choice.multiple ? 3 : 8
            color: choice.multiple && choice.chosen ? Theme.text : Theme.field
            border.width: 1
            border.color: choice.chosen ? Theme.text : Theme.buttonLine
            Rectangle {
                anchors.centerIn: parent
                visible: !choice.multiple && choice.chosen
                width: 8
                height: 8
                radius: 4
                color: Theme.text
            }
            Glyph {
                anchors.centerIn: parent
                visible: choice.multiple && choice.chosen
                name: "check"
                size: 12
                color: Theme.surface
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            spacing: 3
            RowLayout {
                Layout.fillWidth: true
                spacing: 10
                Text {
                    Layout.fillWidth: true
                    text: choice.text
                    font.family: Theme.sans
                    font.pixelSize: 16
                    font.weight: choice.chosen ? Font.DemiBold : Font.Medium
                    color: Theme.text
                    wrapMode: Text.Wrap
                }
                Tag {
                    visible: choice.tag.length > 0
                    text: choice.tag
                }
            }
            Text {
                Layout.fillWidth: true
                visible: choice.detail.length > 0
                text: choice.detail
                font.family: Theme.sans
                font.pixelSize: 14
                color: Theme.text2
                wrapMode: Text.Wrap
            }
            Text {
                Layout.fillWidth: true
                Layout.topMargin: 6
                visible: choice.chosen && choice.more.length > 0
                text: choice.more
                font.family: Theme.sans
                font.pixelSize: 14
                color: Theme.text
                wrapMode: Text.Wrap
                lineHeight: 1.15
            }
            Loader {
                Layout.fillWidth: true
                Layout.topMargin: 8
                Layout.bottomMargin: 2
                active: choice.below !== null
                visible: active
                sourceComponent: choice.below
            }
        }

        Text {
            Layout.alignment: Qt.AlignTop
            Layout.topMargin: 2
            visible: choice.facts.length > 0
            text: choice.facts
            font.family: Theme.mono
            font.pixelSize: 13
            color: Theme.text2
        }
    }
}
