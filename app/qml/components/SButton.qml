// Buttons, in the mockup's four kinds and one for the guide:
//   "default" white with a border · "quiet" no border until hovered ·
//   "link" underlined text · "danger" red, only for actions that write to a disk ·
//   "primary" filled with ink, for the one way on (the guided recovery's Next).
import QtQuick
import QtQuick.Controls
import Salvor

AbstractButton {
    id: control
    HandCursor {}
    property string kind: "default"
    property bool busy: false
    font.family: Theme.sans
    font.pixelSize: kind === "danger" ? 14 : 13
    font.weight: kind === "danger" ? Font.DemiBold : Font.Normal
    leftPadding: kind === "link" ? 0 : (kind === "quiet" ? 10 : 14)
    rightPadding: leftPadding
    topPadding: kind === "link" ? 0 : (kind === "danger" ? 9 : 8)
    bottomPadding: topPadding
    hoverEnabled: true
    focusPolicy: Qt.StrongFocus
    Accessible.role: Accessible.Button
    Accessible.name: text
    opacity: enabled ? 1 : 0.5

    contentItem: Text {
        text: control.busy ? qsTr("Working…") : control.text
        font.family: control.font.family
        font.pixelSize: control.font.pixelSize
        font.weight: control.font.weight
        font.underline: control.kind === "link"
        color: control.kind === "danger" ? "#FFFFFF" : (control.kind === "primary" ? Theme.surface : Theme.text)
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }

    background: Rectangle {
        visible: control.kind !== "link"
        radius: 4
        color: {
            if (control.kind === "danger")
                return control.down ? Theme.dangerLine : Theme.danger
            if (control.kind === "primary")
                return control.down || control.hovered ? Theme.text2 : Theme.text
            if (control.kind === "quiet")
                return control.hovered || control.down ? Theme.hover : "transparent"
            return control.down ? Theme.hover : (control.hovered ? Theme.hover : Theme.field)
        }
        border.width: control.kind === "quiet" ? 0 : 1
        border.color: control.kind === "danger" ? Theme.dangerLine
            : (control.kind === "primary" ? (control.down || control.hovered ? Theme.text2 : Theme.text) : Theme.buttonLine)
    }

    // The keyboard's ring, on links too (they draw no background).
    Rectangle {
        anchors.fill: parent
        anchors.margins: control.kind === "link" ? -4 : -3
        z: 1
        radius: 6
        color: "transparent"
        border.width: 2
        border.color: Theme.focus
        visible: control.visualFocus
    }
}
