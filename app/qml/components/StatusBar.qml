// Bottom line: what Salvor may do to drives right now, admin access, the log, versions.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Salvor

Rectangle {
    id: status
    signal grantAdmin()
    // A running job was clicked: show its drive's tab (a scan, or the Files tab's jobs) or
    // its folder (saving).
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
                if (status.runningJob.kind === "deep-scan" || Theme.isFilesJob(status.runningJob))
                    status.showJob(status.runningJob.path, status.runningJob.kind === "deep-scan" ? "deep-scan" : "files")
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
            visible: !status.simple
            text: qsTr("No pending changes")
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
