pragma ComponentBehavior: Bound
// Overview → Partition table → Change…: the partition table type Salvor reads a drive
// by, from TestDisk's own list (Intel, EFI GPT, Humax, Mac, None, Sun, XBox). Only how
// the drive is read changes; nothing is written to it. The choice is remembered for
// the drive and every tab uses it (EngineClient::chosenTable). Warns against None the
// way TestDisk does.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Salvor

Popup {
    id: dialog
    // open_source's source and table for the drive.
    property var source: null
    property var table: null
    property string picked: ""
    // A choice was made: open the drive again to read it that way.
    signal chosen()

    function show(result) {
        source = result.source
        table = result.table
        picked = result.table.type
        open()
    }
    function use(type) {
        // The type TestDisk finds needs no remembering.
        Engine.chooseTable(source, type === found ? "" : type)
        close()
        chosen()
    }

    function buttonText(type) {
        if (type === "none")
            return qsTr("Read it as having no table")
        const named = types.find(t => t.type === type)
        return qsTr("Read it as %1").arg(named ? named.name : type)
    }

    // What TestDisk found on the drive, or "" when it found no table.
    readonly property string found: table && table.detected_type ? table.detected_type : ""
    readonly property bool isChosen: table !== null && table.chosen === true
    readonly property var types: [
        { type: "intel", name: qsTr("MBR"), testdisk: "Intel",
          detail: qsTr("The usual table on PCs, and on most USB drives and memory cards up to 2 TB.") },
        { type: "gpt", name: "GPT", testdisk: "EFI GPT",
          detail: qsTr("Newer PCs and Macs, and every drive over 2 TB.") },
        { type: "humax", name: "Humax", testdisk: "Humax",
          detail: qsTr("Drives from Humax TV recorders. TestDisk never finds this one by itself.") },
        { type: "mac", name: qsTr("Apple partition map"), testdisk: "Mac",
          detail: qsTr("Macs from before 2006, and some old Mac drives.") },
        { type: "none", name: qsTr("None"), testdisk: "None",
          detail: qsTr("No table: the whole drive is one filesystem, as on some memory cards and floppy disks.") },
        { type: "sun", name: "Sun", testdisk: "Sun",
          detail: qsTr("Drives from Sun Solaris machines.") },
        { type: "xbox", name: "Xbox", testdisk: "XBox",
          detail: qsTr("The first Xbox's drive.") }
    ]

    modal: true
    focus: true
    anchors.centerIn: Overlay.overlay
    width: Math.min(640, (parent ? parent.width : 700) - 80)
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
                text: qsTr("Partition table type")
                font.family: Theme.sans
                font.pixelSize: 18
                font.weight: Font.DemiBold
                color: Theme.text
                Accessible.role: Accessible.Heading
            }
            Tag { text: "TestDisk" }
        }
        Text {
            Layout.fillWidth: true
            text: dialog.source ? Theme.sourceName(dialog.source) + " · " + dialog.source.path : ""
            font.family: Theme.mono
            font.pixelSize: 12
            color: Theme.text2
            elide: Text.ElideMiddle
        }
        Text {
            Layout.fillWidth: true
            text: qsTr("Salvor finds a drive's partitions by its partition table. TestDisk works out the type by itself; change it only if it got it wrong, or for a drive from a machine whose table it can't find.")
            font.family: Theme.sans
            font.pixelSize: 13
            color: Theme.text2
            wrapMode: Text.Wrap
        }
        Text {
            Layout.fillWidth: true
            textFormat: Text.StyledText
            text: dialog.found.length > 0
                ? qsTr("TestDisk found <b>%1</b> on this drive.").arg(Theme.tableText({ type: dialog.found }))
                : qsTr("TestDisk didn't find a partition table on this drive.")
            font.family: Theme.sans
            font.pixelSize: 13
            color: Theme.text
            wrapMode: Text.Wrap
        }

        ColumnLayout {
            Layout.fillWidth: true
            spacing: 4
            Repeater {
                model: dialog.types
                delegate: AbstractButton {
                    id: option
                    HandCursor {}
                    required property var modelData
                    readonly property bool current: dialog.picked === modelData.type
                    Layout.fillWidth: true
                    hoverEnabled: true
                    padding: 8
                    leftPadding: 12
                    rightPadding: 12
                    text: modelData.name
                    Accessible.role: Accessible.RadioButton
                    Accessible.name: modelData.name + ", " + modelData.detail
                    Accessible.checked: current
                    onClicked: dialog.picked = modelData.type
                    background: Rectangle {
                        radius: 4
                        color: option.current ? Theme.selected : (option.hovered ? Theme.hover : Theme.field)
                        border.width: option.visualFocus ? 2 : 1
                        border.color: option.visualFocus ? Theme.focus : (option.current ? Theme.buttonLine : Theme.line)
                    }
                    contentItem: RowLayout {
                        spacing: 10
                        Rectangle {
                            Layout.alignment: Qt.AlignTop
                            Layout.topMargin: 2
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
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 2
                            RowLayout {
                                spacing: 8
                                Text {
                                    text: option.modelData.name
                                    font.family: Theme.sans
                                    font.pixelSize: 13
                                    font.weight: Font.Medium
                                    color: Theme.text
                                }
                                // TestDisk's own name, where it differs.
                                Text {
                                    visible: option.modelData.testdisk.toLowerCase() !== option.modelData.name.toLowerCase()
                                    text: option.modelData.testdisk
                                    font.family: Theme.mono
                                    font.pixelSize: 11
                                    color: Theme.text3
                                }
                                Tag {
                                    visible: option.modelData.type === dialog.found
                                    text: qsTr("found")
                                }
                            }
                            Text {
                                Layout.fillWidth: true
                                text: option.modelData.detail
                                font.family: Theme.sans
                                font.pixelSize: 12
                                color: Theme.text2
                                wrapMode: Text.Wrap
                            }
                        }
                    }
                }
            }
        }

        // TestDisk's note, shown the same way: whenever it found something other than None.
        Callout {
            Layout.fillWidth: true
            visible: dialog.found !== "none"
            tone: dialog.picked === "none" ? "warn" : "info"
            title: qsTr("Don't choose None for a drive with just one partition")
            text: qsTr("One partition still sits in a partition table. It's very rare for a drive to have no table at all.")
        }

        Text {
            Layout.fillWidth: true
            text: qsTr("Nothing is written to the drive: this only changes how Salvor reads it. Salvor remembers the choice for this drive, and every tab uses it.")
            font.family: Theme.sans
            font.pixelSize: 12
            color: Theme.text3
            wrapMode: Text.Wrap
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: 4
            spacing: 8
            SButton {
                text: dialog.buttonText(dialog.picked)
                enabled: dialog.table !== null && dialog.picked !== dialog.table.type
                onClicked: dialog.use(dialog.picked)
            }
            SButton {
                kind: "quiet"
                visible: dialog.isChosen
                text: dialog.found.length > 0 ? qsTr("Go back to what TestDisk found") : qsTr("Go back to TestDisk's guess")
                onClicked: dialog.use(dialog.found)
            }
            Item { Layout.fillWidth: true }
            SButton {
                kind: "quiet"
                text: qsTr("Cancel")
                onClicked: dialog.close()
            }
        }
    }
}
