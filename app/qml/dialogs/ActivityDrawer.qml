pragma ComponentBehavior: Bound
// Activity: long jobs keep running here while you look at other drives (deep scans so
// far), and what happened in this session is listed under them.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Salvor

Drawer {
    id: drawer
    // A job's Show was pressed: go to its drive's tab (Deep scan, Partitions or Files).
    signal showJob(string path, string tab)
    // A write was put back from its backup (or not): a line for the window to show.
    signal undone(string path, string text, bool ok)
    readonly property var running: Engine.jobs.filter(job => job.state !== "finished" && job.kind !== "preview")
    function note(text) {
        const now = new Date()
        events.insert(0, { time: now.toLocaleTimeString(Qt.locale(), "HH:mm:ss"), text: text })
        if (events.count > 200)
            events.remove(200, events.count - 200)
    }

    edge: Qt.RightEdge
    width: Math.min(420, (parent ? parent.width : 800) * 0.9)
    dragMargin: 0
    modal: false
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent
    padding: 0
    background: Rectangle {
        color: Theme.surface
        Rectangle {
            width: 1
            height: parent.height
            color: Theme.line
        }
    }

    ListModel { id: events }

    contentItem: ColumnLayout {
        spacing: 0

        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 24
            Layout.rightMargin: 12
            Layout.topMargin: 12
            Text {
                Layout.fillWidth: true
                text: qsTr("Activity")
                font.family: Theme.sans
                font.pixelSize: 20
                font.weight: Font.DemiBold
                color: Theme.text
                Accessible.role: Accessible.Heading
            }
            AbstractButton {
                id: closeButton
                HandCursor {}
                implicitWidth: 34
                implicitHeight: 34
                hoverEnabled: true
                Accessible.role: Accessible.Button
                Accessible.name: qsTr("Close Activity")
                onClicked: drawer.close()
                contentItem: Item {
                    Glyph {
                        anchors.centerIn: parent
                        name: "close"
                        size: 14
                    }
                }
                background: Rectangle {
                    radius: 4
                    color: closeButton.hovered ? Theme.hover : "transparent"
                    border.width: closeButton.visualFocus ? 2 : 0
                    border.color: Theme.focus
                }
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.leftMargin: 24
            Layout.rightMargin: 24
            Layout.topMargin: 8
            spacing: 6
            visible: drawer.running.length === 0
            Row {
                spacing: 8
                Led {
                    anchors.verticalCenter: parent.verticalCenter
                    color: Theme.idle
                    glow: false
                }
                Text {
                    text: qsTr("Nothing running")
                    font.family: Theme.sans
                    font.pixelSize: 14
                    font.weight: Font.Medium
                    color: Theme.text
                }
            }
            Text {
                Layout.fillWidth: true
                text: qsTr("Deep scans, partition searches, copies and the saving of found files run here while you look at other drives. When one ends it's noted below. Each write to a drive gets its Undo button here.")
                font.family: Theme.sans
                font.pixelSize: 13
                color: Theme.text2
                wrapMode: Text.Wrap
            }
        }

        // Scans still going.
        Repeater {
            model: drawer.running
            delegate: Rectangle {
                id: job
                required property var modelData
                readonly property var progress: modelData.progress || {}
                Layout.fillWidth: true
                Layout.leftMargin: 24
                Layout.rightMargin: 24
                Layout.topMargin: 8
                implicitHeight: jobBody.implicitHeight + 20
                radius: 4
                color: "transparent"
                border.width: 1
                border.color: Theme.warn
                ColumnLayout {
                    id: jobBody
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: 10
                    anchors.leftMargin: 12
                    spacing: 4
                    Row {
                        spacing: 8
                        Led {
                            anchors.verticalCenter: parent.verticalCenter
                            color: Theme.warn
                            glow: false
                        }
                        Text {
                            text: Theme.isFilesJob(job.modelData) ? Theme.filesJobTitle(job.modelData)
                                : job.modelData.kind === "partition-search" ? Theme.searchJobTitle(job.modelData)
                                : job.modelData.kind === "deep-scan"
                                ? qsTr("Deep scan · %1").arg(Desktop.fileName(job.modelData.path) || job.modelData.path)
                                : qsTr("Saving %1 files · %2").arg((job.modelData.params.files || []).length)
                                      .arg(Desktop.fileName(job.modelData.params.destination) || job.modelData.params.destination)
                            font.family: Theme.sans
                            font.pixelSize: 14
                            font.weight: Font.Medium
                            color: Theme.text
                        }
                    }
                    Text {
                        Layout.fillWidth: true
                        text: {
                            const p = job.progress
                            if (Theme.isFilesJob(job.modelData))
                                return Theme.filesJobProgress(job.modelData)
                            if (job.modelData.kind === "partition-search")
                                return Theme.searchJobProgress(job.modelData)
                            if (job.modelData.state === "stopping")
                                return qsTr("Stopping…")
                            if (!(p.total > 0))
                                return qsTr("Starting…")
                            const bits = [Math.floor(p.done / p.total * 100) + "%"]
                            if (job.modelData.kind !== "deep-scan") {
                                bits.push(qsTr("%1 of %2 files").arg(p.files || 0).arg(p.count || 0))
                                if (p.eta !== undefined)
                                    bits.push(p.eta < 60 ? qsTr("under a minute left") : qsTr("about %1 min left").arg(Math.ceil(p.eta / 60)))
                                return bits.join(" · ")
                            }
                            // The first pass only looks for the block size; it saves nothing.
                            if (p.phase === "blocksize")
                                return bits.concat([qsTr("finding the block size")]).join(" · ")
                            // After PhotoRec: putting files in pieces back together.
                            if (p.phase === "rebuild")
                                return bits.concat([qsTr("reading for pieces")]).join(" · ")
                            if (p.phase === "photos")
                                return bits.concat([qsTr("following photos")]).join(" · ")
                            if (p.phase === "documents")
                                return bits.concat([qsTr("following documents")]).join(" · ")
                            if (p.phase === "pdfs")
                                return bits.concat([qsTr("following PDFs")]).join(" · ")
                            if (p.phase === "movies")
                                return bits.concat([qsTr("following videos")]).join(" · ")
                            if (p.phase === "pngs")
                                return bits.concat([qsTr("following PNG pictures")]).join(" · ")
                            if (p.phase === "sounds")
                                return bits.concat([qsTr("following sound files")]).join(" · ")
                            if (p.phase === "recordings")
                                return bits.concat([qsTr("following recordings")]).join(" · ")
                            if (p.phase === "archives")
                                return bits.concat([qsTr("following compressed files")]).join(" · ")
                            if (p.phase === "databases")
                                return bits.concat([qsTr("following databases")]).join(" · ")
                            if (p.phase === "7z")
                                return bits.concat([qsTr("following 7z archives")]).join(" · ")
                            if (p.phase === "joining")
                                return bits.concat([qsTr("joining pieces")]).join(" · ")
                            bits.push(p.files === 1 ? qsTr("1 file") : qsTr("%1 files").arg(Theme.grouped(p.files || 0)))
                            if (p.eta !== undefined && p.phase !== "bruteforce")
                                bits.push(p.eta < 60 ? qsTr("under a minute left") : qsTr("about %1 min left").arg(Math.ceil(p.eta / 60)))
                            return bits.join(" · ")
                        }
                        font.family: Theme.mono
                        font.pixelSize: 12
                        color: Theme.text2
                        elide: Text.ElideRight
                    }
                    Row {
                        Layout.topMargin: 4
                        spacing: 8
                        SButton {
                            text: Theme.jobTab(job.modelData).length > 0 ? qsTr("Show") : qsTr("Open folder")
                            onClicked: {
                                const tab = Theme.jobTab(job.modelData)
                                if (tab.length > 0) {
                                    drawer.showJob(job.modelData.path, tab)
                                    drawer.close()
                                } else {
                                    Desktop.openFolder(job.modelData.params.destination)
                                }
                            }
                        }
                        SButton {
                            kind: "quiet"
                            text: qsTr("Stop")
                            enabled: job.modelData.state === "running" || job.modelData.state === "starting"
                            onClicked: Engine.stopJob(job.modelData.id)
                        }
                    }
                }
            }
        }

        // Writes to drives this session, newest first, each with its Undo.
        SectionLabel {
            Layout.leftMargin: 24
            Layout.topMargin: 22
            Layout.bottomMargin: 2
            visible: Engine.writes.length > 0
            text: qsTr("Written to drives")
        }
        Repeater {
            model: Engine.writes.slice().reverse()
            delegate: Rectangle {
                id: write
                required property var modelData
                Layout.fillWidth: true
                Layout.leftMargin: 24
                Layout.rightMargin: 24
                Layout.topMargin: 6
                implicitHeight: writeBody.implicitHeight + 20
                radius: 4
                color: "transparent"
                border.width: 1
                border.color: Theme.line
                ColumnLayout {
                    id: writeBody
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: 10
                    anchors.leftMargin: 12
                    spacing: 4
                    Text {
                        Layout.fillWidth: true
                        text: qsTr("%1 · %2").arg(write.modelData.what.charAt(0).toUpperCase() + write.modelData.what.slice(1))
                                             .arg(write.modelData.name)
                        font.family: Theme.sans
                        font.pixelSize: 14
                        font.weight: Font.Medium
                        color: Theme.text
                        elide: Text.ElideRight
                    }
                    Text {
                        Layout.fillWidth: true
                        text: (write.modelData.undone ? qsTr("Written at %1, undone") : qsTr("Written at %1"))
                                  .arg(new Date(write.modelData.made).toLocaleTimeString(Qt.locale(), "HH:mm:ss"))
                              + " · " + qsTr("%n bytes", "", write.modelData.result.written || 0)
                        font.family: Theme.mono
                        font.pixelSize: 12
                        color: Theme.text2
                    }
                    Text {
                        Layout.fillWidth: true
                        text: qsTr("Backup: %1").arg(write.modelData.backup)
                        font.family: Theme.mono
                        font.pixelSize: 11
                        color: Theme.text3
                        elide: Text.ElideMiddle
                    }
                    Row {
                        Layout.topMargin: 4
                        spacing: 8
                        visible: !write.modelData.undone
                        SButton {
                            text: qsTr("Undo…")
                            Accessible.description: qsTr("Puts back the sectors this write replaced")
                            onClicked: undoConfirm.ask(write.modelData)
                        }
                    }
                }
            }
        }

        SectionLabel {
            Layout.leftMargin: 24
            Layout.topMargin: 22
            Layout.bottomMargin: 6
            text: qsTr("This session")
        }

        ListView {
            id: list
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.leftMargin: 24
            Layout.rightMargin: 16
            clip: true
            model: events
            spacing: 6
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar {}
            Accessible.role: Accessible.List
            Accessible.name: qsTr("What happened in this session")
            delegate: RowLayout {
                id: event
                required property string time
                required property string text
                width: ListView.view.width - 8
                spacing: 12
                Text {
                    Layout.alignment: Qt.AlignTop
                    text: event.time
                    font.family: Theme.mono
                    font.pixelSize: 12
                    color: Theme.text3
                }
                Text {
                    Layout.fillWidth: true
                    text: event.text
                    font.family: Theme.sans
                    font.pixelSize: 13
                    color: Theme.text
                    wrapMode: Text.Wrap
                }
            }
        }

        SButton {
            Layout.leftMargin: 24
            Layout.topMargin: 8
            Layout.bottomMargin: 18
            kind: "link"
            text: qsTr("Open the full log")
            onClicked: Desktop.openLog()
        }
    }

    // Undo writes to the drive too: asked first, with the red button.
    Popup {
        id: undoConfirm
        property var write: null
        property bool working: false
        property string problem: ""
        function ask(w) {
            write = w
            working = false
            problem = ""
            open()
        }
        parent: Overlay.overlay
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        width: Math.min(480, (parent ? parent.width : 520) - 60)
        padding: 22
        closePolicy: working ? Popup.NoAutoClose : Popup.CloseOnEscape
        Overlay.modal: Rectangle { color: Theme.dark ? "#A0000000" : "#591F1E1B" }
        background: Rectangle {
            radius: 6
            color: Theme.surface
            border.width: 1
            border.color: Theme.frameLine
        }
        contentItem: ColumnLayout {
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
                    : qsTr("Salvor puts back what %1 held before %2 was written, from the backup. It checks first that nothing else has written there since.")
                          .arg(undoConfirm.write.name).arg(undoConfirm.write.what)
                font.family: Theme.sans
                font.pixelSize: 13
                color: Theme.text2
                wrapMode: Text.Wrap
            }
            Callout {
                Layout.fillWidth: true
                visible: undoConfirm.problem.length > 0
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
                    text: qsTr("Cancel")
                    enabled: !undoConfirm.working
                    onClicked: undoConfirm.close()
                }
                SButton {
                    kind: "danger"
                    text: qsTr("Undo the write")
                    busy: undoConfirm.working
                    enabled: !undoConfirm.working
                    onClicked: {
                        undoConfirm.working = true
                        const w = undoConfirm.write
                        Engine.undoWrite(w.id, (result, error) => {
                            undoConfirm.working = false
                            if (error.code) {
                                undoConfirm.problem = error.code === "drive_changed"
                                    ? qsTr("Something has written to those sectors since, and undoing would overwrite it. %1").arg(error.message)
                                    : error.message
                                drawer.undone(w.path, qsTr("Couldn't undo the write to %1: %2").arg(w.name).arg(error.message), false)
                                return
                            }
                            undoConfirm.close()
                            drawer.undone(w.path, qsTr("Undid the write to %1: %2 put back as it was").arg(w.name).arg(w.what), true)
                        })
                    }
                }
            }
        }
    }
}
