// One drive, volume or image in the sources panel.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Salvor

AbstractButton {
    id: row
    HandCursor {}
    property string title: ""
    property string subtitle: ""
    property bool system: false
    property bool image: false
    property bool selected: false
    property color ledColor: Theme.ok
    hoverEnabled: true
    padding: 8
    implicitWidth: 200
    Accessible.role: Accessible.Button
    Accessible.name: title + ", " + subtitle + (system ? ", " + qsTr("system drive") : "")

    background: Rectangle {
        radius: 4
        color: row.selected ? Theme.selected : (row.hovered ? Theme.panelHover : "transparent")
        Rectangle {
            visible: row.selected
            width: 3
            height: parent.height
            radius: 1
            color: Theme.accentText
        }
        Rectangle {
            anchors.fill: parent
            radius: 4
            color: "transparent"
            border.width: 2
            border.color: Theme.focus
            visible: row.visualFocus
        }
    }

    contentItem: RowLayout {
        spacing: 10
        Led {
            Layout.alignment: Qt.AlignTop
            Layout.topMargin: 6
            hollow: row.image
            color: row.ledColor
        }
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 0
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                Text {
                    Layout.fillWidth: true
                    text: row.title
                    font.family: Theme.sans
                    font.pixelSize: 14
                    font.weight: row.selected ? Font.DemiBold : Font.Medium
                    color: Theme.text
                    elide: Text.ElideMiddle
                }
                Tag {
                    visible: row.system
                    text: qsTr("System")
                }
            }
            Text {
                Layout.fillWidth: true
                text: row.subtitle
                font.family: Theme.mono
                font.pixelSize: 12
                color: Theme.text2
                elide: Text.ElideMiddle
            }
        }
    }
}
