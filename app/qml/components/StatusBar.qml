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
    // Settings at a section: read-only mode's line opens Safety.
    signal settingsWanted(string section)
    // In the guide: only what a beginner needs (a search running, read-only, the
    // permission); pending changes, the log, Expert and versions wait for the tools.
    property bool simple: false
    // The open source is an EnCase image (E01), which Salvor only reads.
    property bool ewfImage: false
    implicitHeight: 30
    color: Theme.panel
    // Too little room for every line in full (a running job's line needs some too): the
    // admin link, the pending line and the versions shorten first, then the read-only line.
    // An E01's line is longer than the usual green one.
    readonly property bool tight: width < (runningJob !== null ? 1500 : 1200) + (ewfImage ? 160 : 0)
    readonly property bool cramped: width < (runningJob !== null ? 1100 : 1000) + (ewfImage ? 160 : 0)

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
            // Shortened rather than pushing the rest off the window.
            Layout.fillWidth: true
            Layout.minimumWidth: 160
            Layout.maximumWidth: Math.ceil(implicitWidth)
            Accessible.role: Accessible.Button
            Accessible.name: scanText.text
            ToolTip.visible: hovered && scanText.truncated
            ToolTip.delay: 600
            ToolTip.text: scanText.text
            onClicked: {
                const tab = Theme.jobTab(status.runningJob)
                if (tab.length > 0)
                    status.showJob(status.runningJob.path, tab)
                else
                    Desktop.openFolder(status.runningJob.params.destination)
            }
            contentItem: RowLayout {
                spacing: 6
                Led {
                    Layout.preferredWidth: 7
                    Layout.preferredHeight: 7
                    glow: false
                    color: Theme.accent
                }
                StatusText {
                    id: scanText
                    Layout.fillWidth: true
                    elide: Text.ElideRight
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
                        if (job.kind === "repair")
                            return Theme.repairJobTitle(job) + " · " + Theme.repairJobProgress(job)
                        if (job.kind === "image")
                            return Theme.imageJobTitle(job) + " · " + Theme.imageJobProgress(job)
                        if (job.kind === "fix-video")
                            return Theme.fixJobTitle(job) + " · " + Theme.fixJobProgress(job)
                        if (job.kind !== "deep-scan")
                            return job.state === "stopping" ? qsTr("Stopping saving")
                                : qsTr("Saving %1 files · %2", "", (job.params.files || []).length).arg((job.params.files || []).length).arg(percent)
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
            visible: status.simple || (!Engine.readOnly && !status.ewfImage)
            spacing: 6
            Led {
                anchors.verticalCenter: parent.verticalCenter
                width: 7
                height: 7
                glow: false
                color: Theme.ok
            }
            // The guide has no Write button to wait for.
            StatusText {
                text: status.simple ? qsTr("Read-only: Salvor never changes the drive it reads")
                    : status.cramped ? qsTr("Nothing written yet") : qsTr("Read-only until you press Write")
            }
        }
        // An E01 can't be written whatever the settings say: a lock, with nowhere to turn it off.
        Row {
            visible: !status.simple && !Engine.readOnly && status.ewfImage
            spacing: 6
            Accessible.role: Accessible.StaticText
            Accessible.name: ewfText.text
            Glyph {
                anchors.verticalCenter: parent.verticalCenter
                name: "lock"
                size: 12
                color: Theme.text
            }
            StatusText {
                id: ewfText
                text: status.cramped ? qsTr("E01: read only") : qsTr("Read-only: E01 images can't be written")
                color: Theme.text
            }
        }
        // Read-only mode (Settings → Safety): a lock, not the everyday green light, and a
        // way to where it's turned off.
        AbstractButton {
            id: readOnlyLine
            HandCursor {}
            visible: !status.simple && Engine.readOnly
            hoverEnabled: true
            Accessible.role: Accessible.Button
            Accessible.name: readOnlyText.text
            Accessible.description: qsTr("Opens Settings, Safety, where read-only mode is turned off")
            onClicked: status.settingsWanted("safety")
            contentItem: Row {
                spacing: 6
                Glyph {
                    anchors.verticalCenter: parent.verticalCenter
                    name: "lock"
                    size: 12
                    color: Theme.text
                }
                StatusText {
                    id: readOnlyText
                    text: status.cramped ? qsTr("Read-only mode") : qsTr("Read-only mode on")
                    color: Theme.text
                    font.underline: readOnlyLine.hovered || readOnlyLine.visualFocus
                }
            }
        }
        StatusText {
            visible: !status.simple && Object.keys(Engine.pending).length === 0
            text: qsTr("No changes waiting")
        }
        // What would be written, in one line however many drives: the tab it's reviewed on.
        AbstractButton {
            id: pendingLine
            HandCursor {}
            readonly property var entries: Object.keys(Engine.pending).map(path => Engine.pending[path])
            visible: !status.simple && entries.length > 0
            hoverEnabled: true
            Layout.fillWidth: true
            Layout.minimumWidth: 140
            Layout.maximumWidth: Math.ceil(implicitWidth)
            Accessible.role: Accessible.Button
            Accessible.name: pendingText.text
            // Drives with something waiting: a drive can have a table and a repair.
            readonly property int drives: entries.map(e => e.path).filter((p, i, all) => all.indexOf(p) === i).length
            // Changes on E01 images only: they can be looked at but never written.
            readonly property bool lookOnly: entries.length > 0 && entries.every(e => e.readOnly === true)
            onClicked: if (entries.length > 0) status.showJob(entries[0].path, entries[0].tab || "partitions")
            ToolTip.visible: hovered
            ToolTip.delay: 600
            ToolTip.text: entries.length > 1 ? entries.map(e => e.name).filter((n, i, all) => all.indexOf(n) === i).join(", ")
                : entries.length === 1 && (Engine.readOnly || entries[0].readOnly === true)
                    ? (entries[0].tab === "repair" ? qsTr("%1: review it on the Repair tab").arg(entries[0].name)
                                                   : qsTr("%1: review it on the Partitions tab").arg(entries[0].name))
                : entries.length === 1 ? (entries[0].tab === "repair" ? qsTr("%1: review and write it on the Repair tab").arg(entries[0].name)
                                                                     : qsTr("%1: review and write it on the Partitions tab").arg(entries[0].name)) : ""
            contentItem: RowLayout {
                spacing: 6
                Led {
                    Layout.preferredWidth: 7
                    Layout.preferredHeight: 7
                    glow: false
                    color: Theme.warn
                    hollow: pendingLine.lookOnly
                }
                StatusText {
                    id: pendingText
                    Layout.fillWidth: true
                    elide: Text.ElideRight
                    font.underline: pendingLine.hovered
                    text: {
                        const e = pendingLine.entries
                        if (e.length === 0)
                            return ""
                        const look = pendingLine.lookOnly
                        if (e.length > 1 && pendingLine.drives > 1)
                            return look ? qsTr("To review: changes to %n drives", "", pendingLine.drives)
                                        : qsTr("Not written: changes to %n drives", "", pendingLine.drives)
                        // One drive: its table and a repair can both be waiting.
                        const changes = e.reduce((n, x) => n + x.changes, 0)
                        // Narrow: the drive is in the tooltip.
                        if (status.tight)
                            return look ? qsTr("%n changes to review", "", changes) : qsTr("%n changes not written", "", changes)
                        return (look ? qsTr("To review: %n changes to %1", "", changes)
                                     : qsTr("Not written: %n changes to %1", "", changes)).arg(e[0].name)
                    }
                }
            }
            background: Rectangle {
                color: "transparent"
                border.width: pendingLine.visualFocus ? 2 : 0
                border.color: Theme.focus
                radius: 3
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
            text: Engine.elevating ? qsTr("Asking for your permission…")
                : status.tight ? qsTr("Allow Salvor to read drives") : qsTr("Disk images only · Allow Salvor to read drives")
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
        // Shortened, not cut off at the window's edge, only when the bar is cramped: until
        // then the scan line gives way first. Rounded up: the layout rounds widths down,
        // and a fraction of a pixel short is enough for the text to be shortened.
        StatusText {
            visible: !status.simple
            Layout.fillWidth: true
            Layout.minimumWidth: status.cramped ? 80 : Math.ceil(implicitWidth)
            Layout.preferredWidth: Math.ceil(implicitWidth)
            Layout.maximumWidth: Math.ceil(implicitWidth)
            elide: Text.ElideRight
            text: {
                const core = Engine.info.core ? Engine.info.core.version : ""
                // TestDisk's version is in About too.
                return core.length > 0 && !status.tight ? qsTr("Salvor %1 · TestDisk %2").arg(Desktop.version).arg(core)
                                       : qsTr("Salvor %1").arg(Desktop.version)
            }
        }
    }
}
