// Help: the user guide, the guided recovery, Fix a video file, the log, reporting a
// problem, the command-line tools and About.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Salvor

Popup {
    id: menu
    signal about()
    signal guide()
    // keyboard: chosen from the keyboard, so focus shows at once.
    signal userGuide(bool keyboard)
    signal fixVideo(bool keyboard)
    // keyboard: chosen from the keyboard, so the dialog shows where focus is at once.
    signal commandLine(bool keyboard)
    // Opens under the given button, right-aligned with it.
    function showAt(anchor) {
        parent = anchor
        x = anchor.width - width
        y = anchor.height + 6
        open()
    }

    width: 280
    padding: 4
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent
    background: Rectangle {
        radius: 4
        color: Theme.field
        border.width: 1
        border.color: Theme.boxLine
    }

    component MenuRow: AbstractButton {
        id: entry
        HandCursor {}
        property string note: ""
        Layout.fillWidth: true
        hoverEnabled: true
        padding: 8
        leftPadding: 10
        Accessible.role: Accessible.MenuItem
        Accessible.name: text
        opacity: enabled ? 1 : 0.55
        contentItem: RowLayout {
            spacing: 8
            Text {
                Layout.fillWidth: true
                text: entry.text
                font.family: Theme.sans
                font.pixelSize: 14
                color: Theme.text
            }
            Tag {
                visible: entry.note.length > 0
                text: entry.note
            }
        }
        background: Rectangle {
            radius: 3
            color: entry.hovered || entry.visualFocus ? Theme.hover : "transparent"
        }
    }

    contentItem: ColumnLayout {
        spacing: 0
        MenuRow {
            id: userGuideRow
            text: qsTr("User guide")
            note: "F1"
            Accessible.description: qsTr("Opens at the page for where you are")
            onClicked: {
                const keyboard = userGuideRow.visualFocus
                menu.close()
                menu.userGuide(keyboard)
            }
        }
        MenuRow {
            text: qsTr("Recover files step by step")
            onClicked: {
                menu.close()
                menu.guide()
            }
        }
        MenuRow {
            id: fixVideoRow
            text: qsTr("Fix a video file…")
            onClicked: {
                const keyboard = fixVideoRow.visualFocus
                menu.close()
                menu.fixVideo(keyboard)
            }
        }
        Rectangle {
            Layout.fillWidth: true
            Layout.topMargin: 4
            Layout.bottomMargin: 4
            implicitHeight: 1
            color: Theme.boxLine     // lineSoft all but vanishes on the field colour in dark
        }
        MenuRow {
            text: qsTr("Open Salvor's log")
            onClicked: {
                menu.close()
                Desktop.openLog()
            }
        }
        MenuRow {
            text: qsTr("Report a problem…")
            onClicked: {
                menu.close()
                Qt.openUrlExternally("https://github.com/JustinMarxGit/salvor/issues/new")
            }
        }
        MenuRow {
            id: commandLineRow
            text: qsTr("Command-line tools")
            onClicked: {
                const keyboard = commandLineRow.visualFocus
                menu.close()
                menu.commandLine(keyboard)
            }
        }
        Rectangle {
            Layout.fillWidth: true
            Layout.topMargin: 4
            Layout.bottomMargin: 4
            implicitHeight: 1
            color: Theme.boxLine     // lineSoft all but vanishes on the field colour in dark
        }
        MenuRow {
            text: qsTr("About Salvor")
            onClicked: {
                menu.close()
                menu.about()
            }
        }
    }
}
