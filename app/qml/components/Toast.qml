// A short message at the bottom of the window: "Drive report copied".
import QtQuick
import Salvor

Rectangle {
    id: toast
    function show(message) {
        label.text = message
        toast.opacity = 1
        // Long enough to read: longer lines stay longer.
        hideTimer.interval = Math.min(9000, Math.max(2600, message.length * 55))
        hideTimer.restart()
    }
    // Never wider than the window: a long line wraps.
    readonly property real widest: parent ? parent.width - 64 : 600
    width: Math.min(label.implicitWidth + 32, widest)
    height: Math.max(36, label.height + 18)
    radius: 4
    color: Theme.dark ? "#ECE9E2" : "#1F1E1B"
    opacity: 0
    visible: opacity > 0
    Behavior on opacity { NumberAnimation { duration: 120 } }
    Accessible.role: Accessible.AlertMessage
    Accessible.name: label.text

    Text {
        id: label
        anchors.centerIn: parent
        width: toast.width - 32
        wrapMode: Text.Wrap
        horizontalAlignment: Text.AlignHCenter
        font.family: Theme.sans
        font.pixelSize: 13
        color: Theme.dark ? "#1F1E1B" : "#FAF9F6"
    }
    Timer {
        id: hideTimer
        interval: 2600
        onTriggered: toast.opacity = 0
    }
}
