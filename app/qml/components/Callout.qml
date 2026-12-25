// A boxed note with a status LED: "ok" (green), "warn" (amber), "busy" (the accent: something
// is under way) or "info" (neutral).
import QtQuick
import QtQuick.Layouts
import Salvor

Rectangle {
    id: callout
    property string tone: "info"
    property string title: ""
    property string text: ""
    // A path or value on its own line under the text, in mono.
    property string detail: ""
    default property alias actions: actionRow.data
    // Read out by screen readers when it appears or its words change: for results and
    // problems that show up in place after an action (WCAG 4.1.3), not standing notes.
    property bool announced: false
    function say() {
        if (announced && visible && (title.length > 0 || text.length > 0))
            Accessible.announce(title.length > 0 ? title + ". " + text : text)
    }
    onVisibleChanged: Qt.callLater(say)
    onTitleChanged: Qt.callLater(say)
    onTextChanged: Qt.callLater(say)
    implicitHeight: body.implicitHeight + 22
    radius: 4
    color: tone === "ok" ? Theme.okWash : (tone === "warn" ? Theme.warnWash : Theme.infoWash)
    border.width: 1
    border.color: tone === "ok" ? Theme.okWashLine : (tone === "warn" ? Theme.warnWashLine : Theme.line)
    Accessible.role: Accessible.StaticText
    Accessible.name: title + ". " + text + (detail.length > 0 ? " " + detail : "")

    RowLayout {
        id: body
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.margins: 11
        anchors.leftMargin: 14
        anchors.rightMargin: 14
        spacing: 10

        Led {
            Layout.alignment: Qt.AlignTop
            Layout.topMargin: 6
            color: callout.tone === "ok" ? Theme.ok : callout.tone === "warn" ? Theme.warn
                 : callout.tone === "busy" ? Theme.accent : Theme.idle
        }
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 2
            Text {
                Layout.fillWidth: true
                visible: callout.title.length > 0
                text: callout.title
                font.family: Theme.sans
                font.pixelSize: 14
                font.weight: Font.DemiBold
                color: Theme.text
                wrapMode: Text.Wrap
            }
            Text {
                Layout.fillWidth: true
                visible: callout.text.length > 0
                text: callout.text
                font.family: Theme.sans
                font.pixelSize: 13
                color: Theme.text2
                wrapMode: Text.Wrap
                lineHeight: 1.1
            }
            Text {
                Layout.fillWidth: true
                Layout.topMargin: 2
                visible: callout.detail.length > 0
                text: callout.detail
                font.family: Theme.mono
                font.pixelSize: 12
                color: Theme.text2
                elide: Text.ElideMiddle
            }
            Row {
                id: actionRow
                // Room above only for buttons that show (a Row counts only those).
                Layout.topMargin: implicitHeight > 0 ? 8 : 0
                spacing: 8
            }
        }
    }
}
