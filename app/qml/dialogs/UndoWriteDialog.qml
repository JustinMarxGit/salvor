// Undo a write: it writes to the drive too, so it's asked first, with the red button.
// Salvor puts back the sectors the write replaced, from its backup, after checking that
// nothing else has written there since. For Activity and the tab that wrote.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Salvor

Popup {
    id: undoConfirm
    property var write: null
    property bool working: false
    property string problem: ""
    // Put back or not: a line for Activity and the window.
    signal done(string path, string text, bool ok)
    // Settings, at a section ("safety"): read-only mode is turned off there.
    signal settingsWanted(string section)

    function ask(w) {
        write = w
        working = false
        problem = ""
        open()
    }
    function when(w) {
        return w === null ? "" : new Date(w.made).toLocaleString(Qt.locale(), "d MMM, HH:mm")
    }

    parent: Overlay.overlay
    anchors.centerIn: Overlay.overlay
    modal: true
    focus: true
    margins: 16
    width: Math.min(480, (parent ? parent.width : 520) - 60)
    padding: 22
    closePolicy: working ? Popup.NoAutoClose : Popup.CloseOnEscape
    Overlay.modal: Rectangle { color: Theme.scrim }
    onOpened: cancel.forceActiveFocus()
    background: Rectangle {
        radius: 6
        color: Theme.surface
        border.width: 1
        border.color: Theme.frameLine
    }
    contentItem: ColumnLayout {
        Accessible.role: Accessible.Dialog
        Accessible.name: qsTr("Undo this write?")
        spacing: 12
        Text {
            text: qsTr("Undo this write?")
            font.family: Theme.sans
            font.pixelSize: 18
            font.weight: Font.DemiBold
            color: Theme.text
            Accessible.role: Accessible.Heading
        }
        Text {
            Layout.fillWidth: true
            text: undoConfirm.write === null ? ""
                : qsTr("Salvor puts back what %1 held before %2 was written at %3, from the backup. It checks first that nothing else has written there since.")
                      .arg(undoConfirm.write.name).arg(undoConfirm.write.what).arg(undoConfirm.when(undoConfirm.write))
                  + (undoConfirm.write.what === qsTr("the partition table")
                     ? " " + qsTr("Partitions that write brought back leave the table again; nothing inside them is touched, so their files stay where they are.") : "")
            font.family: Theme.sans
            font.pixelSize: 13
            color: Theme.text2
            wrapMode: Text.Wrap
        }
        Callout {
            Layout.fillWidth: true
            visible: Engine.readOnly
            announced: true
            tone: "info"
            title: qsTr("Read-only mode is on")
            text: qsTr("Undo writes to the drive too, so it's off while read-only mode is on.")
            SButton {
                text: qsTr("Safety settings…")
                Accessible.description: qsTr("Read-only mode is turned on and off there")
                onClicked: undoConfirm.settingsWanted("safety")
            }
        }
        Callout {
            Layout.fillWidth: true
            visible: undoConfirm.problem.length > 0
            announced: true
            tone: "warn"
            title: qsTr("Nothing was put back")
            text: undoConfirm.problem
        }
        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: 6
            spacing: 10
            Item { Layout.fillWidth: true }
            SButton {
                id: cancel
                text: qsTr("Cancel")
                enabled: !undoConfirm.working
                onClicked: undoConfirm.close()
            }
            SButton {
                kind: "danger"
                text: qsTr("Undo the write")
                busy: undoConfirm.working
                enabled: !undoConfirm.working && !Engine.readOnly
                Accessible.description: Engine.readOnly ? qsTr("Off while read-only mode is on") : qsTr("Writes to the drive")
                onClicked: {
                    undoConfirm.working = true
                    const w = undoConfirm.write
                    Engine.undoWrite(w.id, (result, error) => {
                        undoConfirm.working = false
                        if (error.code) {
                            undoConfirm.problem = error.code === "drive_changed"
                                ? qsTr("Something has written to those sectors since, and undoing would overwrite it. %1").arg(error.message)
                                : error.message
                            undoConfirm.done(w.path, qsTr("Couldn't undo the write to %1: %2").arg(w.name).arg(error.message), false)
                            return
                        }
                        undoConfirm.close()
                        // Short, for the toast: if the system didn't take the table put back,
                        // the Partitions tab says so and what to do.
                        undoConfirm.done(w.path, qsTr("Undid the write to %1: %2 put back as it was").arg(w.name).arg(w.what), true)
                    })
                }
            }
        }
    }
}
