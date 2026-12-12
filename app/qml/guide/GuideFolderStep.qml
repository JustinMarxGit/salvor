pragma ComponentBehavior: Bound
// Guided recovery, step 4: where the files go. Never onto the drive being recovered
// (safety rule 3); each search gets its own folder inside the one chosen.
import QtQuick
import QtQuick.Dialogs
import QtQuick.Layouts
import Salvor

ColumnLayout {
    id: page
    required property GuidePage guide
    Layout.fillWidth: true
    spacing: 10

    readonly property var info: guide.folderInfo
    readonly property bool sameDrive: info !== null && info.sameDrive === true

    GuideHeading {
        title: qsTr("Where should Salvor save what it finds?")
        text: qsTr("Choose a folder on a different drive from the one you're recovering, with room for the files you want back.")
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: 8
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: 40
            radius: 4
            color: Theme.field
            border.width: 1
            border.color: page.guide.folderProblem.length > 0 ? Theme.warn : Theme.inputLine
            Text {
                anchors.fill: parent
                anchors.leftMargin: 12
                anchors.rightMargin: 12
                verticalAlignment: Text.AlignVCenter
                text: page.guide.baseFolder
                font.family: Theme.mono
                font.pixelSize: 14
                color: Theme.text
                elide: Text.ElideMiddle
                Accessible.role: Accessible.StaticText
                Accessible.name: qsTr("Save to %1").arg(text)
            }
        }
        SButton {
            text: qsTr("Choose another folder…")
            font.pixelSize: 14
            onClicked: folderDialog.open()
        }
    }

    RowLayout {
        Layout.fillWidth: true
        visible: page.info !== null
        spacing: 10
        Led {
            Layout.alignment: Qt.AlignTop
            Layout.topMargin: 6
            color: page.guide.folderProblem.length > 0 ? Theme.warn : Theme.ok
            glow: false
        }
        Text {
            Layout.fillWidth: true
            text: {
                const info = page.info
                if (!info)
                    return ""
                if (page.guide.folderProblem.length > 0)
                    return page.guide.folderProblem
                // A volume's label when it has one; not a path such as / or C:/.
                const named = info.volume && !/^[\\/]|^[A-Za-z]:[\\/]?$/.test(info.volume)
                const where = named ? qsTr("On %1, with %2 free.").arg(info.volume).arg(Theme.bytes(info.free))
                                    : qsTr("%1 free there.").arg(Theme.bytes(info.free))
                return info.willMake ? where + " " + qsTr("Salvor makes this folder when the search starts.") : where
            }
            font.family: Theme.sans
            font.pixelSize: 14
            color: page.guide.folderProblem.length > 0 ? Theme.text : Theme.text2
            wrapMode: Text.Wrap
        }
    }

    Callout {
        Layout.fillWidth: true
        Layout.topMargin: 6
        visible: page.sameDrive
        tone: "info"
        title: qsTr("Need another drive?")
        text: qsTr("Plug in a USB drive or an external drive with enough room, then choose a folder on it.")
    }

    Text {
        Layout.fillWidth: true
        visible: page.info !== null && page.guide.folderProblem.length === 0 && page.info.free < page.guide.searchSize
        text: qsTr("That's less room than the %1 being searched. It's often enough, because only files are saved, but if it fills up Salvor stops and keeps what it found.")
            .arg(Theme.bytes(page.guide.searchSize))
        font.family: Theme.sans
        font.pixelSize: 14
        color: Theme.text2
        wrapMode: Text.Wrap
    }

    ColumnLayout {
        Layout.fillWidth: true
        Layout.topMargin: 14
        spacing: 4
        SectionLabel { text: qsTr("This search's folder") }
        Text {
            Layout.fillWidth: true
            text: page.guide.runFolderName
            font.family: Theme.mono
            font.pixelSize: 14
            color: Theme.text
            elide: Text.ElideMiddle
        }
        Text {
            Layout.fillWidth: true
            text: qsTr("Each search gets a folder of its own inside the one above, named after the drive and the time, so searches never mix.")
            font.family: Theme.sans
            font.pixelSize: 13
            color: Theme.text2
            wrapMode: Text.Wrap
        }
    }

    FolderDialog {
        id: folderDialog
        title: qsTr("Where should the recovered files go?")
        currentFolder: Desktop.fileUrl(page.guide.folderInfo && !page.guide.folderInfo.willMake
                                           ? page.guide.baseFolder : Desktop.homeFolder())
        onAccepted: {
            page.guide.folder = Desktop.localPath(selectedFolder)
            page.guide.folderLook++
        }
    }
}
