pragma ComponentBehavior: Bound
// Partitions → Load backup… (TestDisk's Load backup): the saves in a backup file, newest
// last as the file holds them, to add one of them to the list.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Salvor

Popup {
    id: dialog
    property string file: ""
    // load_partitions' backups: [{ made, description, partitions }].
    property var backups: []
    property int picked: -1
    property bool working: false
    property string problem: ""
    signal chosen(int index)

    function show(path, saves) {
        file = path
        backups = saves
        picked = saves.length - 1
        working = false
        problem = ""
        open()
    }
    function failed(message) {
        working = false
        problem = message
    }
    function succeeded() {
        working = false
        close()
    }
    function made(text) {
        const when = new Date(text)
        return isNaN(when.getTime()) ? text : when.toLocaleString(Qt.locale(), Locale.ShortFormat)
    }

    modal: true
    focus: true
    margins: 16
    // Sized and placed in the window, not the tab that opens it; the saves scroll.
    parent: Overlay.overlay
    anchors.centerIn: Overlay.overlay
    width: Math.min(680, (parent ? parent.width : 760) - 80)
    height: Math.min(implicitHeight, (parent ? parent.height : 800) - 40)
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
        Accessible.name: qsTr("Load a saved partition list")
        spacing: 12

        RowLayout {
            Layout.fillWidth: true
            spacing: 10
            Text {
                text: qsTr("Load a saved partition list")
                font.family: Theme.sans
                font.pixelSize: 18
                font.weight: Font.DemiBold
                color: Theme.text
                Accessible.role: Accessible.Heading
            }
            Tag { text: "TestDisk · Load backup" }
        }
        Text {
            Layout.fillWidth: true
            text: dialog.backups.length === 1
                ? qsTr("%1 holds one saved list. Its partitions join the list on this tab; ones already there aren't added twice. Each is checked against what's on the drive now.").arg(Desktop.fileName(dialog.file))
                : qsTr("%1 holds %2 saved lists, oldest first. The one you choose joins the list on this tab; partitions already there aren't added twice. Each is checked against what's on the drive now.").arg(Desktop.fileName(dialog.file)).arg(dialog.backups.length)
            font.family: Theme.sans
            font.pixelSize: 13
            color: Theme.text2
            wrapMode: Text.Wrap
        }

        ScrollView {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.preferredHeight: Math.min(360, saves.implicitHeight)
            contentWidth: availableWidth
            clip: true
            ColumnLayout {
                id: saves
                width: parent.width
                spacing: 6
                Repeater {
                    model: dialog.backups
                    delegate: AbstractButton {
                        id: save
                        HandCursor {}
                        required property var modelData
                        required property int index
                        readonly property bool current: dialog.picked === index
                        Layout.fillWidth: true
                        hoverEnabled: true
                        padding: 10
                        leftPadding: 12
                        Accessible.role: Accessible.RadioButton
                        Accessible.name: dialog.made(modelData.made) + ", " + modelData.description
                        Accessible.checked: current
                        onClicked: dialog.picked = index
                        onDoubleClicked: {
                            dialog.picked = index
                            dialog.working = true
                            dialog.chosen(index)
                        }
                        background: Rectangle {
                            radius: 4
                            color: save.current ? Theme.selected : (save.hovered ? Theme.hover : Theme.field)
                            border.width: save.visualFocus ? 2 : 1
                            border.color: save.visualFocus ? Theme.focus : (save.current ? Theme.buttonLine : Theme.line)
                        }
                        contentItem: ColumnLayout {
                            spacing: 4
                            RowLayout {
                                spacing: 10
                                Text {
                                    text: qsTr("Saved %1").arg(dialog.made(save.modelData.made))
                                    font.family: Theme.sans
                                    font.pixelSize: 14
                                    font.weight: Font.Medium
                                    color: Theme.text
                                }
                                Text {
                                    Layout.fillWidth: true
                                    text: save.modelData.partitions.length === 1 ? qsTr("1 partition")
                                        : qsTr("%1 partitions").arg(save.modelData.partitions.length)
                                    font.family: Theme.sans
                                    font.pixelSize: 13
                                    color: Theme.text2
                                }
                            }
                            Text {
                                Layout.fillWidth: true
                                text: save.modelData.description
                                font.family: Theme.mono
                                font.pixelSize: 11
                                color: Theme.text3
                                elide: Text.ElideRight
                            }
                            Repeater {
                                model: save.modelData.partitions
                                delegate: Text {
                                    required property var modelData
                                    Layout.fillWidth: true
                                    text: [modelData.fs_name || qsTr("Unknown"), modelData.label || "",
                                           qsTr("sectors %1 to %2").arg(Theme.grouped(modelData.start)).arg(Theme.grouped(modelData.end)),
                                           Theme.bytes(modelData.size)].filter(s => s.length > 0).join(" · ")
                                    font.family: Theme.mono
                                    font.pixelSize: 12
                                    color: Theme.text2
                                    elide: Text.ElideRight
                                }
                            }
                        }
                    }
                }
            }
        }

        Callout {
            Layout.fillWidth: true
            visible: dialog.problem.length > 0
            announced: true
            tone: "warn"
            title: qsTr("That list wasn't added")
            text: dialog.problem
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
                text: qsTr("Add these partitions")
                busy: dialog.working
                enabled: dialog.picked >= 0 && !dialog.working
                onClicked: {
                    dialog.working = true
                    dialog.problem = ""
                    dialog.chosen(dialog.picked)
                }
            }
        }
    }
}
