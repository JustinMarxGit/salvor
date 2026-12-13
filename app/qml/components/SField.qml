// A one-line text field in the house style: for a sector number, a size, a name.
import QtQuick
import QtQuick.Controls
import Salvor

TextField {
    id: field
    // Monospaced, for numbers and paths.
    property bool mono: false
    // Drawn as a problem (the value won't do).
    property bool wrong: false
    implicitWidth: 160
    font.family: mono ? Theme.mono : Theme.sans
    font.pixelSize: 13
    color: Theme.text
    placeholderTextColor: Theme.text3
    selectionColor: Theme.accent
    selectedTextColor: "#FFFFFF"
    leftPadding: 10
    rightPadding: 10
    topPadding: 7
    bottomPadding: 7
    Accessible.name: placeholderText
    background: Rectangle {
        radius: 4
        color: Theme.field
        border.width: field.activeFocus || field.wrong ? 2 : 1
        border.color: field.wrong ? Theme.danger : field.activeFocus ? Theme.focus : Theme.inputLine
    }
}
