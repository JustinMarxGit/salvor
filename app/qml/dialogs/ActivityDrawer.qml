pragma ComponentBehavior: Bound
// Activity: long jobs keep running here while you look at other drives. Until the
// first jobs arrive (Deep scan, M2) it lists what happened in this session.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Salvor

Drawer {
    id: drawer
    function note(text) {
        const now = new Date()
        events.insert(0, { time: now.toLocaleTimeString(Qt.locale(), "HH:mm:ss"), text: text })
        if (events.count > 200)
            events.remove(200, events.count - 200)
    }

    edge: Qt.RightEdge
    width: Math.min(420, (parent ? parent.width : 800) * 0.9)
    dragMargin: 0
    modal: false
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent
    padding: 0
    background: Rectangle {
        color: Theme.surface
        Rectangle {
            width: 1
            height: parent.height
            color: Theme.line
        }
    }

    ListModel { id: events }

    contentItem: ColumnLayout {
        spacing: 0

        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 24
            Layout.rightMargin: 12
            Layout.topMargin: 12
            Text {
                Layout.fillWidth: true
                text: qsTr("Activity")
                font.family: Theme.sans
                font.pixelSize: 20
                font.weight: Font.DemiBold
                color: Theme.text
                Accessible.role: Accessible.Heading
            }
            AbstractButton {
                id: closeButton
                HandCursor {}
                implicitWidth: 34
                implicitHeight: 34
                hoverEnabled: true
                Accessible.role: Accessible.Button
                Accessible.name: qsTr("Close Activity")
                onClicked: drawer.close()
                contentItem: Item {
                    Glyph {
                        anchors.centerIn: parent
                        name: "close"
                        size: 14
                    }
                }
                background: Rectangle {
                    radius: 4
                    color: closeButton.hovered ? Theme.hover : "transparent"
                    border.width: closeButton.visualFocus ? 2 : 0
                    border.color: Theme.focus
                }
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 24
            Layout.rightMargin: 24
            Layout.topMargin: 8
            spacing: 6
            Row {
                spacing: 8
                Led {
                    anchors.verticalCenter: parent.verticalCenter
                    color: Theme.idle
                    glow: false
                }
                Text {
                    text: qsTr("Nothing running")
                    font.family: Theme.sans
                    font.pixelSize: 14
                    font.weight: Font.Medium
                    color: Theme.text
                }
            }
            Text {
                Layout.fillWidth: true
                text: qsTr("Scans, copies and images will run here while you look at other drives, and stay listed with their logs when they end. A write to a drive gets its Undo button here.")
                font.family: Theme.sans
                font.pixelSize: 13
                color: Theme.text2
                wrapMode: Text.Wrap
            }
        }

        SectionLabel {
            Layout.leftMargin: 24
            Layout.topMargin: 22
            Layout.bottomMargin: 6
            text: qsTr("This session")
        }

        ListView {
            id: list
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.leftMargin: 24
            Layout.rightMargin: 16
            clip: true
            model: events
            spacing: 6
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar {}
            Accessible.role: Accessible.List
            Accessible.name: qsTr("What happened in this session")
            delegate: RowLayout {
                id: event
                required property string time
                required property string text
                width: ListView.view.width - 8
                spacing: 12
                Text {
                    Layout.alignment: Qt.AlignTop
                    text: event.time
                    font.family: Theme.mono
                    font.pixelSize: 12
                    color: Theme.text3
                }
                Text {
                    Layout.fillWidth: true
                    text: event.text
                    font.family: Theme.sans
                    font.pixelSize: 13
                    color: Theme.text
                    wrapMode: Text.Wrap
                }
            }
        }

        SButton {
            Layout.leftMargin: 24
            Layout.topMargin: 8
            Layout.bottomMargin: 18
            kind: "link"
            text: qsTr("Open the full log")
            onClicked: Desktop.openLog()
        }
    }
}
