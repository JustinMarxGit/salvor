pragma ComponentBehavior: Bound
// Files → Treat as…: the filesystem to read a partition as, whatever its boot sector
// says (TestDisk's Type, "not saved on disk"). For a partition whose boot sector names
// the wrong filesystem or none. Nothing is written; it lasts until another choice, or
// another partition.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Salvor

Popup {
    id: dialog
    // The partition (open_source's), and the filesystem it's read as now ("" as found).
    property var partition: null
    property string current: ""
    property string picked: ""
    signal chosen(string fs)

    function ask(part, now) {
        partition = part
        current = now
        picked = now
        open()
    }

    readonly property string found: partition && partition.fs ? partition.fs : ""
    readonly property var kinds: [
        { fs: "", name: qsTr("As found"), detail: "" },
        { fs: "fat12", name: "FAT12", detail: qsTr("Floppy disks and very small cards.") },
        { fs: "fat16", name: "FAT16", detail: qsTr("Older memory cards and USB sticks, up to 2 GB.") },
        { fs: "fat32", name: "FAT32", detail: qsTr("Most memory cards and USB sticks up to 32 GB.") },
        { fs: "exfat", name: "exFAT", detail: qsTr("Memory cards over 32 GB, and many USB drives.") },
        { fs: "ntfs", name: "NTFS", detail: qsTr("Windows drives and most external hard drives.") },
        { fs: "ext2", name: "ext2", detail: qsTr("Older Linux drives.") },
        { fs: "ext3", name: "ext3", detail: qsTr("Linux drives with a journal.") },
        { fs: "ext4", name: "ext4", detail: qsTr("Most Linux drives today.") }
    ]

    modal: true
    focus: true
    anchors.centerIn: Overlay.overlay
    width: Math.min(560, (parent ? parent.width : 600) - 80)
    padding: 22
    closePolicy: Popup.CloseOnEscape
    Overlay.modal: Rectangle { color: Theme.dark ? "#A0000000" : "#591F1E1B" }
    background: Rectangle {
        radius: 6
        color: Theme.surface
        border.width: 1
        border.color: Theme.buttonLine
    }

    contentItem: ColumnLayout {
        spacing: 12

        RowLayout {
            Layout.fillWidth: true
            spacing: 10
            Text {
                text: qsTr("Read this partition as…")
                font.family: Theme.sans
                font.pixelSize: 18
                font.weight: Font.DemiBold
                color: Theme.text
                Accessible.role: Accessible.Heading
            }
            Tag { text: "TestDisk · Type" }
        }
        Text {
            Layout.fillWidth: true
            text: qsTr("When a partition's boot sector names the wrong filesystem, or none, Salvor can read it as the one you know it had. Nothing is written to the drive: this lasts until you choose again or pick another partition.")
            font.family: Theme.sans
            font.pixelSize: 13
            color: Theme.text2
            wrapMode: Text.Wrap
        }

        ColumnLayout {
            Layout.fillWidth: true
            spacing: 4
            Repeater {
                model: dialog.kinds
                delegate: AbstractButton {
                    id: option
                    HandCursor {}
                    required property var modelData
                    readonly property bool current: dialog.picked === modelData.fs
                    readonly property string detail: modelData.fs === ""
                        ? (dialog.partition && dialog.partition.fs_name ? qsTr("What its boot sector says: %1.").arg(dialog.partition.fs_name)
                                                                        : qsTr("Its boot sector names no filesystem Salvor knows."))
                        : modelData.detail
                    Layout.fillWidth: true
                    hoverEnabled: true
                    padding: 7
                    leftPadding: 12
                    rightPadding: 12
                    text: modelData.name
                    Accessible.role: Accessible.RadioButton
                    Accessible.name: modelData.name + ", " + detail
                    Accessible.checked: current
                    onClicked: dialog.picked = modelData.fs
                    onDoubleClicked: {
                        dialog.picked = modelData.fs
                        dialog.close()
                        dialog.chosen(dialog.picked)
                    }
                    background: Rectangle {
                        radius: 4
                        color: option.current ? Theme.selected : (option.hovered ? Theme.hover : Theme.field)
                        border.width: option.visualFocus ? 2 : 1
                        border.color: option.visualFocus ? Theme.focus : (option.current ? Theme.buttonLine : Theme.line)
                    }
                    contentItem: RowLayout {
                        spacing: 10
                        Rectangle {
                            implicitWidth: 14
                            implicitHeight: 14
                            radius: 7
                            color: Theme.field
                            border.width: 1
                            border.color: option.current ? Theme.text : Theme.buttonLine
                            Rectangle {
                                anchors.centerIn: parent
                                width: 6
                                height: 6
                                radius: 3
                                color: Theme.text
                                visible: option.current
                            }
                        }
                        Rectangle {
                            implicitWidth: 4
                            implicitHeight: 16
                            radius: 1
                            color: option.modelData.fs === "" ? "transparent" : Theme.fsColor(option.modelData.fs)
                        }
                        Text {
                            Layout.preferredWidth: 72
                            text: option.modelData.name
                            font.family: option.modelData.fs === "" ? Theme.sans : Theme.mono
                            font.pixelSize: 13
                            font.weight: Font.Medium
                            color: Theme.text
                        }
                        Text {
                            Layout.fillWidth: true
                            text: option.detail
                            font.family: Theme.sans
                            font.pixelSize: 12
                            color: Theme.text2
                            elide: Text.ElideRight
                        }
                        Tag {
                            visible: option.modelData.fs !== "" && option.modelData.fs === dialog.found
                            text: qsTr("found")
                        }
                    }
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: 6
            spacing: 10
            Item { Layout.fillWidth: true }
            SButton {
                text: qsTr("Cancel")
                onClicked: dialog.close()
            }
            SButton {
                kind: "primary"
                text: dialog.picked === "" ? qsTr("Read it as found") : qsTr("Read it as %1").arg(dialog.kinds.find(k => k.fs === dialog.picked).name)
                onClicked: {
                    dialog.close()
                    dialog.chosen(dialog.picked)
                }
            }
        }
    }
}
