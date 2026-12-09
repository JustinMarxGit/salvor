// A small caps label in a hairline box, like a drive-caddy label: SYSTEM, TESTDISK · ANALYSE.
import QtQuick
import Salvor

Rectangle {
    id: tag
    property alias text: label.text
    property color ink: Theme.text2
    implicitWidth: label.implicitWidth + 12
    implicitHeight: label.implicitHeight + 4
    radius: 2
    color: "transparent"
    border.width: 1
    border.color: Theme.inputLine

    Text {
        id: label
        anchors.centerIn: parent
        font.family: Theme.mono
        font.pixelSize: 10
        font.weight: Font.Medium
        font.letterSpacing: 0.8
        font.capitalization: Font.AllUppercase
        color: tag.ink
    }
}
