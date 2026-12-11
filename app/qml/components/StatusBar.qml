// Bottom line: what Salvor may do to drives right now, admin access, the log, versions.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Salvor

Rectangle {
    id: status
    signal grantAdmin()
    implicitHeight: 30
    color: Theme.panel

    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        height: 1
        color: Theme.line
    }

    component StatusText: Text {
        font.family: Theme.mono
        font.pixelSize: 12
        color: Theme.text2
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: 16
        anchors.rightMargin: 16
        spacing: 20

        Row {
            spacing: 6
            Led {
                anchors.verticalCenter: parent.verticalCenter
                width: 7
                height: 7
                glow: false
                color: Theme.ok
            }
            StatusText { text: qsTr("Read-only until you press Write") }
        }
        StatusText { text: qsTr("No pending changes") }
        StatusText {
            visible: Engine.state === Engine.Ready && Engine.admin
            text: qsTr("Admin access")
        }
        SButton {
            visible: Engine.state === Engine.Ready && !Engine.admin
            kind: "link"
            font.family: Theme.mono
            font.pixelSize: 12
            text: Engine.elevating ? qsTr("Asking for admin access…") : qsTr("Images only · Grant admin access")
            enabled: Engine.canElevate && !Engine.elevating
            onClicked: status.grantAdmin()
        }
        SButton {
            kind: "link"
            font.family: Theme.mono
            font.pixelSize: 12
            text: qsTr("Log")
            onClicked: Desktop.openLog()
        }

        Item { Layout.fillWidth: true }

        AbstractButton {
            id: expert
            HandCursor {}
            hoverEnabled: true
            checkable: true
            checked: AppSettings.expertMode
            onToggled: AppSettings.expertMode = checked
            Accessible.role: Accessible.CheckBox
            Accessible.name: qsTr("Expert mode")
            ToolTip.visible: hovered
            ToolTip.delay: 600
            ToolTip.text: qsTr("Shows expert-only controls in place, tagged Expert")
            contentItem: Row {
                spacing: 6
                Led {
                    anchors.verticalCenter: parent.verticalCenter
                    width: 7
                    height: 7
                    glow: false
                    hollow: !expert.checked
                    color: Theme.accent
                }
                StatusText { text: expert.checked ? qsTr("Expert on") : qsTr("Expert off") }
            }
            background: Rectangle {
                color: "transparent"
                border.width: expert.visualFocus ? 2 : 0
                border.color: Theme.focus
                radius: 3
            }
        }
        StatusText {
            text: {
                const core = Engine.info.core ? Engine.info.core.version : ""
                return core.length > 0 ? qsTr("Salvor %1 · TestDisk %2").arg(Desktop.version).arg(core)
                                       : qsTr("Salvor %1").arg(Desktop.version)
            }
        }
    }
}
