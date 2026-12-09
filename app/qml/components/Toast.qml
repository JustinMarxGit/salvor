// A short message at the bottom of the window: "Drive report copied".
import QtQuick
import Salvor

Rectangle {
    id: toast
    function show(message) {
        label.text = message
        toast.opacity = 1
        hideTimer.restart()
    }
    width: label.implicitWidth + 32
    height: 36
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
