// A step's question and a few plain words about it.
import QtQuick
import QtQuick.Layouts
import Salvor

ColumnLayout {
    id: heading
    property string title: ""
    property string text: ""
    Layout.fillWidth: true
    Layout.bottomMargin: 14
    spacing: 10

    Text {
        Layout.fillWidth: true
        text: heading.title
        font.family: Theme.sans
        font.pixelSize: 30
        font.weight: Font.DemiBold
        font.letterSpacing: -0.3
        color: Theme.text
        wrapMode: Text.Wrap
        Accessible.role: Accessible.Heading
        Accessible.name: text
    }
    Text {
        Layout.fillWidth: true
        Layout.maximumWidth: 640
        visible: heading.text.length > 0
        text: heading.text
        font.family: Theme.sans
        font.pixelSize: 16
        color: Theme.text2
        wrapMode: Text.Wrap
        lineHeight: 1.1
    }
}
