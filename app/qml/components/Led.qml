// A status LED: a dot with a soft ring, or a hollow square for image files.
import QtQuick
import Salvor

Item {
    id: led
    property color color: Theme.ok
    property bool hollow: false
    property bool glow: true
    implicitWidth: 8
    implicitHeight: 8

    Rectangle {
        anchors.centerIn: parent
        width: 12
        height: 12
        radius: 6
        visible: led.glow && !led.hollow
        color: Qt.rgba(led.color.r, led.color.g, led.color.b, 0.18)
    }
    Rectangle {
        anchors.fill: parent
        radius: led.hollow ? 2 : width / 2
        color: led.hollow ? "transparent" : led.color
        border.width: led.hollow ? 1.5 : 0
        border.color: Theme.text3
    }
}
