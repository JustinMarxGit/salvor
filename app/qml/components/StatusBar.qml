pragma ComponentBehavior: Bound
// Bottom line: what Salvor may do to drives right now, admin access, the log, versions.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Salvor

Rectangle {
    id: status
    signal grantAdmin()
    // A running job was clicked: show its drive's tab (a scan, a partition search, or the
    // Files tab's jobs) or its folder (saving). Pending changes go to the Partitions tab.
    signal showJob(string path, string tab)
    // In the guide: only what a beginner needs (a search running, read-only, the
    // permission); pending changes, the log, Expert and versions wait for the tools.
    property bool simple: false
    implicitHeight: 30
    color: Theme.panel

    // The first scan still going, else files being saved, for the line at the left.
    readonly property var runningJob: {
        let saving = null
        for (const job of Engine.jobs) {
            if (job.state === "finished" || job.kind === "preview")
                continue
            if (job.kind === "deep-scan")
                return job
            if (saving === null)
                saving = job
        }
        return saving
    }

    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        height: 1
        color: Theme.line
    }

    component StatusText: Text {
        font.family: Theme.mono
        font.pixelSize: 12
        color: Theme.text2
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: 16
        anchors.rightMargin: 16
        spacing: 20

        AbstractButton {
            id: scanLine
            HandCursor {}
            visible: status.runningJob !== null
            hoverEnabled: true
            Accessible.role: Accessible.Button
            Accessible.name: scanText.text
            onClicked: {
                const tab = Theme.jobTab(status.runningJob)
                if (tab.length > 0)
                    status.showJob(status.runningJob.path, tab)
                else
                    Desktop.openFolder(status.runningJob.params.destination)
            }
            contentItem: Row {
                spacing: 6
                Led {
                    anchors.verticalCenter: parent.verticalCenter
                    width: 7
                    height: 7
                    glow: false
                    color: Theme.warn
                }
                StatusText {
                    id: scanText
                    font.underline: scanLine.hovered
                    text: {
                        const job = status.runningJob
                        if (!job)
                            return ""
                        const p = job.progress || {}
                        const percent = p.total > 0 ? Math.floor(p.done / p.total * 100) + "%" : "…"
                        const name = Desktop.fileName(job.path) || job.path
                        if (Theme.isFilesJob(job))
                            return Theme.filesJobTitle(job) + " · " + Theme.filesJobProgress(job)
                        if (job.kind === "partition-search")
                            return Theme.searchJobTitle(job) + " · " + Theme.searchJobProgress(job)
                        if (job.kind !== "deep-scan")
                            return job.state === "stopping" ? qsTr("Stopping saving")
                                : qsTr("Saving %1 files · %2").arg((job.params.files || []).length).arg(percent)
                        return job.state === "stopping" ? qsTr("Stopping deep scan · %1").arg(name)
                                                        : qsTr("Deep scan · %1 · %2").arg(name).arg(percent)
                    }
                }
            }
            background: Rectangle {
                color: "transparent"
                border.width: scanLine.visualFocus ? 2 : 0
                border.color: Theme.focus
                radius: 3
            }
        }
        Row {
            spacing: 6
            Led {
                anchors.verticalCenter: parent.verticalCenter
                width: 7
                height: 7
                glow: false
                color: Theme.ok
            }
            // The guide has no Write button to wait for.
            StatusText { text: status.simple ? qsTr("Read-only: Salvor never changes the drive it reads") : qsTr("Read-only until you press Write") }
        }
        StatusText {
            visible: !status.simple && Object.keys(Engine.pending).length === 0
            text: qsTr("No pending changes")
        }
        // What would be written to each drive: its Partitions tab.
        Repeater {
            model: status.simple ? [] : Object.keys(Engine.pending).map(path => Engine.pending[path])
            delegate: AbstractButton {
                id: pendingLine
                HandCursor {}
                required property var modelData
                hoverEnabled: true
                Accessible.role: Accessible.Button
                Accessible.name: pendingText.text
                onClicked: status.showJob(pendingLine.modelData.path, "partitions")
                ToolTip.visible: hovered
                ToolTip.delay: 600
                ToolTip.text: qsTr("Review and write it on the Partitions tab")
                contentItem: Row {
                    spacing: 6
                    Led {
                        anchors.verticalCenter: parent.verticalCenter
                        width: 7
                        height: 7
                        glow: false
                        color: Theme.warn
                    }
                    StatusText {
                        id: pendingText
                        font.underline: pendingLine.hovered
                        text: pendingLine.modelData.changes === 1
                            ? qsTr("Pending: partition table on %1, 1 change").arg(pendingLine.modelData.name)
                            : qsTr("Pending: partition table on %1, %2 changes").arg(pendingLine.modelData.name).arg(pendingLine.modelData.changes)
                    }
                }
                background: Rectangle {
                    color: "transparent"
                    border.width: pendingLine.visualFocus ? 2 : 0
                    border.color: Theme.focus
                    radius: 3
                }
            }
        }
        StatusText {
            visible: Engine.state === Engine.Ready && Engine.admin
            text: qsTr("Reading drives allowed")
        }
        SButton {
            visible: Engine.state === Engine.Ready && !Engine.admin
            kind: "link"
            font.family: Theme.mono
            font.pixelSize: 12
            text: Engine.elevating ? qsTr("Asking for your permission…") : qsTr("Disk images only · Allow Salvor to read drives")
            enabled: Engine.canElevate && !Engine.elevating
            onClicked: status.grantAdmin()
        }
        SButton {
            visible: !status.simple
            kind: "link"
            font.family: Theme.mono
            font.pixelSize: 12
            text: qsTr("Log")
            onClicked: Desktop.openLog()
        }

        Item { Layout.fillWidth: true }

        AbstractButton {
            id: expert
            visible: !status.simple
            HandCursor {}
            hoverEnabled: true
            checkable: true
            checked: AppSettings.expertMode
            onToggled: AppSettings.expertMode = checked
            Accessible.role: Accessible.CheckBox
            Accessible.name: qsTr("Expert mode")
            ToolTip.visible: hovered
            ToolTip.delay: 600
            ToolTip.text: qsTr("Shows expert-only controls in place, tagged Expert")
            contentItem: Row {
                spacing: 6
                Led {
                    anchors.verticalCenter: parent.verticalCenter
                    width: 7
                    height: 7
                    glow: false
                    hollow: !expert.checked
                    color: Theme.accent
                }
                StatusText { text: expert.checked ? qsTr("Expert on") : qsTr("Expert off") }
            }
            background: Rectangle {
                color: "transparent"
                border.width: expert.visualFocus ? 2 : 0
                border.color: Theme.focus
                radius: 3
            }
        }
        // Shortened, not cut off at the window's edge, when a running scan leaves too
        // little room. Rounded up: the layout rounds widths down, and a fraction of a
        // pixel short is enough for the text to be shortened.
        StatusText {
            visible: !status.simple
            Layout.fillWidth: true
            Layout.minimumWidth: 80
            Layout.preferredWidth: Math.ceil(implicitWidth)
            Layout.maximumWidth: Math.ceil(implicitWidth)
            elide: Text.ElideRight
            text: {
                const core = Engine.info.core ? Engine.info.core.version : ""
                return core.length > 0 ? qsTr("Salvor %1 · TestDisk %2").arg(Desktop.version).arg(core)
                                       : qsTr("Salvor %1").arg(Desktop.version)
            }
        }
    }
}
