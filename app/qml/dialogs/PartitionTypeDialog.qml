pragma ComponentBehavior: Bound
// Partitions → Change type… (TestDisk's T on its list): the type written in the table
// for one partition. What's on the partition doesn't change; one TestDisk couldn't name
// is looked at again under its new type.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Salvor
import "../pages/partitions.mjs" as P

Popup {
    id: dialog
    property var partition: null
    property string name: ""
    property var picked: null
    signal chosen(var code)

    // types: partition_types' reply (null while it's coming); gpt: the table is GPT.
    function ask(part, partName, types, gpt) {
        partition = part
        name = partName
        typeList.reply = types
        typeList.gpt = gpt
        const now = P.typeOf(part)
        // A GPT partition loaded from a backup has no type yet: all zeros.
        const none = now === null || now === undefined || (typeof now === "string" && /^[0-]+$/.test(now))
        typeList.current = none ? null : now
        picked = none ? null : now
        typeList.reset()
        open()
        typeList.showCurrent()
        typeList.focusFilter()
    }
    function setTypes(types) {
        typeList.reply = types
    }
    function done() {
        if (picked === null || picked === undefined)
            return
        close()
        chosen(picked)
    }

    modal: true
    focus: true
    margins: 16
    // Sized and placed in the window, not the tab that opens it.
    parent: Overlay.overlay
    anchors.centerIn: Overlay.overlay
    width: Math.min(620, (parent ? parent.width : 700) - 80)
    padding: 22
    closePolicy: Popup.CloseOnEscape
    Overlay.modal: Rectangle { color: Theme.scrim }
    background: Rectangle {
        radius: 6
        color: Theme.surface
        border.width: 1
        border.color: Theme.frameLine
    }

    contentItem: ColumnLayout {
        Accessible.role: Accessible.Dialog
        Accessible.name: qsTr("Change the type of %1").arg(dialog.name)
        spacing: 12

        RowLayout {
            Layout.fillWidth: true
            spacing: 10
            Text {
                text: qsTr("Change the type of %1").arg(dialog.name)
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
            text: qsTr("The type is the label the partition table gives a partition, which tells the system what to expect on it. Changing it changes nothing on the partition itself, and nothing reaches the drive until you write the table.")
            font.family: Theme.sans
            font.pixelSize: 13
            color: Theme.text2
            wrapMode: Text.Wrap
        }

        Text {
            Layout.fillWidth: true
            visible: typeList.current !== null
            text: qsTr("Now: %1").arg(typeList.nameOf(typeList.current) || P.typeText(typeList.current))
                  + (typeList.nameOf(typeList.current) ? " (" + P.typeText(typeList.current) + ")" : "")
            font.family: Theme.sans
            font.pixelSize: 13
            font.weight: Font.Medium
            color: Theme.text
            elide: Text.ElideRight
        }

        PartitionTypeList {
            id: typeList
            Layout.fillWidth: true
            picked: dialog.picked
            onChosen: code => dialog.picked = code
            onAccepted: dialog.done()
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
                text: qsTr("Use this type")
                // The type it has already changes nothing.
                enabled: dialog.picked !== null && dialog.picked !== undefined && !typeList.same(dialog.picked, typeList.current)
                onClicked: dialog.done()
            }
        }
    }
}
