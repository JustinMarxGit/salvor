pragma ComponentBehavior: Bound
// Where to save the files chosen: asked each time, unless the person ticks "Save here
// every time". Never onto the drive they came from, never into memory, and only where
// there's room for them.
import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import Salvor

Dialog {
    id: dialog
    // The drive the files are on, and how many and how big they are.
    property string sourcePath: ""
    property string sourceName: ""
    property int count: 0
    property real bytes: 0
    // The folder offered: the last one used.
    property string folder: ""
    property bool always: false
    // Bumped to look at the folder again.
    property int look: 0
    // Another title than "Save N files" (the Files tab's "Copy …"), and choices of its
    // own above "Save here every time".
    property string heading: ""
    property alias options: optionsColumn.data
    property bool showOptions: optionsColumn.children.length > 0
    signal save(string folder, bool always)

    parent: Overlay.overlay
    anchors.centerIn: parent
    modal: true
    padding: 22
    width: Math.min(560, (parent ? parent.width : 600) - 40)
    title: heading.length > 0 ? heading : count === 1 ? qsTr("Save 1 file") : qsTr("Save %1 files").arg(Theme.grouped(count))

    readonly property var info: look >= 0 && folder.length > 0 ? Desktop.folderInfo(folder, sourcePath) : null
    readonly property string problem: {
        if (folder.length === 0)
            return qsTr("Choose a folder.")
        if (info && info.problem)
            return info.problem
        if (info && info.free !== undefined && info.free < bytes)
            return qsTr("There's %1 free there, and the files need %2. Choose a folder on a drive with more room.")
                .arg(Theme.bytes(info.free)).arg(Theme.bytes(bytes))
        return ""
    }

    function ask(start) {
        folder = start
        always = AppSettings.saveAlways
        look = look + 1
        open()
    }

    onOpened: look = look + 1

    background: Rectangle {
        radius: 6
        color: Theme.surface
        border.width: 1
        border.color: Theme.line
    }
    header: Text {
        leftPadding: 22
        rightPadding: 22
        topPadding: 20
        text: dialog.title + (dialog.bytes > 0 ? " · " + Theme.bytes(dialog.bytes) : "")
        font.family: Theme.sans
        font.pixelSize: 16
        font.weight: Font.DemiBold
        color: Theme.text
        elide: Text.ElideRight
    }

    contentItem: ColumnLayout {
        spacing: 12
        Text {
            Layout.fillWidth: true
            text: dialog.sourceName.length > 0
                ? qsTr("Where should they go? Choose a folder on a different drive from %1.").arg(dialog.sourceName)
                : qsTr("Where should they go?")
            font.family: Theme.sans
            font.pixelSize: 14
            color: Theme.text2
            wrapMode: Text.Wrap
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 36
                radius: 4
                color: Theme.field
                border.width: 1
                border.color: dialog.problem.length > 0 && dialog.folder.length > 0 ? Theme.warn : Theme.inputLine
                Text {
                    anchors.fill: parent
                    anchors.leftMargin: 10
                    anchors.rightMargin: 10
                    verticalAlignment: Text.AlignVCenter
                    text: dialog.folder.length > 0 ? dialog.folder : qsTr("No folder chosen")
                    font.family: dialog.folder.length > 0 ? Theme.mono : Theme.sans
                    font.pixelSize: 13
                    color: dialog.folder.length > 0 ? Theme.text : Theme.text3
                    elide: Text.ElideMiddle
                }
            }
            SButton {
                text: qsTr("Choose folder…")
                onClicked: folderPicker.open()
            }
        }
        RowLayout {
            Layout.fillWidth: true
            visible: dialog.folder.length > 0
            spacing: 8
            Led {
                Layout.alignment: Qt.AlignTop
                Layout.topMargin: 5
                color: dialog.problem.length > 0 ? Theme.warn : Theme.ok
                glow: false
            }
            Text {
                Layout.fillWidth: true
                text: {
                    if (dialog.problem.length > 0)
                        return dialog.problem
                    const info = dialog.info
                    const named = info.volume && !/^[\\/]|^[A-Za-z]:[\\/]?$/.test(info.volume)
                    return named ? qsTr("On %1, with %2 free.").arg(info.volume).arg(Theme.bytes(info.free))
                                 : qsTr("%1 free there.").arg(Theme.bytes(info.free))
                }
                font.family: Theme.sans
                font.pixelSize: 13
                color: dialog.problem.length > 0 ? Theme.text : Theme.text2
                wrapMode: Text.Wrap
            }
        }
        ColumnLayout {
            id: optionsColumn
            Layout.fillWidth: true
            Layout.topMargin: 4
            visible: dialog.showOptions
            spacing: 10
        }
        SCheck {
            Layout.topMargin: 4
            text: qsTr("Save here every time, without asking")
            description: qsTr("You can change this in Settings.")
            checked: dialog.always
            onToggled: dialog.always = checked
        }
        Text {
            Layout.fillWidth: true
            text: qsTr("A file whose name is taken there gets a number, such as “Holiday (2).jpg”: nothing is written over.")
            font.family: Theme.sans
            font.pixelSize: 12
            color: Theme.text3
            wrapMode: Text.Wrap
        }
    }

    footer: RowLayout {
        spacing: 10
        Item { Layout.fillWidth: true }
        SButton {
            Layout.bottomMargin: 20
            text: qsTr("Cancel")
            onClicked: dialog.close()
        }
        SButton {
            Layout.bottomMargin: 20
            Layout.rightMargin: 22
            kind: "primary"
            text: dialog.title
            enabled: dialog.problem.length === 0
            onClicked: {
                dialog.look = dialog.look + 1
                if (dialog.problem.length > 0)
                    return
                dialog.close()
                dialog.save(dialog.folder, dialog.always)
            }
        }
    }

    // The folder picker: the desktop's own, or Qt's where it has none.
    function pickFolder() {
        folderPicker.open()
    }

    FolderDialog {
        id: folderPicker
        title: qsTr("Where should the files go?")
        currentFolder: Desktop.fileUrl(dialog.folder.length > 0 ? dialog.folder : Desktop.homeFolder())
        onAccepted: {
            dialog.folder = Desktop.localPath(selectedFolder)
            dialog.look = dialog.look + 1
        }
    }
}
