pragma ComponentBehavior: Bound
// Guided recovery, step 5: what the search will do, in plain words, then the search
// itself: how far it is, how long is left and what it has found, by kind of file.
import QtQuick
import QtQuick.Layouts
import Salvor

ColumnLayout {
    id: page
    required property GuideState guide
    Layout.fillWidth: true
    spacing: 10

    readonly property var job: guide.job
    readonly property var progress: job && job.progress ? job.progress : ({})
    readonly property string phase: progress.phase || ""
    readonly property bool stopping: job !== null && job.state === "stopping"
    // The block-size pass reads the start of the drive and saves nothing; the main pass
    // then starts from the beginning, so only the main pass shows a percentage.
    readonly property bool measured: phase === "main" && progress.total > 0
    readonly property real percent: measured ? Math.min(100, progress.done / progress.total * 100) : 0
    // By extension as saved (a riff is a .wav), so the counts match the end's; PhotoRec's
    // own format names until the first file is saved.
    readonly property var counts: guide.countByKind(job && job.saved && Object.keys(job.saved).length > 0 ? job.saved : progress.types)
    property bool confirmStop: false
    onJobChanged: {
        if (job === null || job.state !== "running")
            confirmStop = false
    }

    function capitalised(text) {
        return text.length > 0 ? text.charAt(0).toUpperCase() + text.slice(1) : text
    }

    // About 12 minutes, about 2 hours 5 minutes.
    function timeLeft(seconds) {
        if (seconds === undefined || seconds === null)
            return ""
        if (seconds < 60)
            return qsTr("Less than a minute left")
        const m = Math.ceil(seconds / 60)
        if (m < 90)
            return m === 1 ? qsTr("About a minute left") : qsTr("About %1 minutes left").arg(m)
        return qsTr("About %1 h %2 min left").arg(Math.floor(m / 60)).arg(String(m % 60).padStart(2, "0"))
    }
    function elapsed(seconds) {
        const s = Math.max(0, Math.round(seconds || 0))
        const m = Math.floor(s / 60)
        if (m === 0)
            return qsTr("%1 s so far").arg(s)
        if (m < 60)
            return qsTr("%1 min %2 s so far").arg(m).arg(String(s % 60).padStart(2, "0"))
        return qsTr("%1 h %2 min so far").arg(Math.floor(m / 60)).arg(String(m % 60).padStart(2, "0"))
    }

    component Fact: RowLayout {
        id: fact
        property string label: ""
        property string value: ""
        property bool mono: false
        Layout.fillWidth: true
        spacing: 16
        SectionLabel {
            Layout.preferredWidth: 120
            Layout.alignment: Qt.AlignTop
            Layout.topMargin: 3
            text: fact.label
        }
        Text {
            Layout.fillWidth: true
            text: fact.value
            font.family: fact.mono ? Theme.mono : Theme.sans
            font.pixelSize: fact.mono ? 14 : 15
            color: Theme.text
            wrapMode: fact.mono ? Text.WrapAnywhere : Text.Wrap
        }
    }

    // =========================================================================================
    // Before the search
    // =========================================================================================
    ColumnLayout {
        Layout.fillWidth: true
        visible: page.guide.searchState === "ready"
        spacing: 12

        GuideHeading {
            title: qsTr("Ready to search")
            text: qsTr("Here's what Salvor will do. Nothing on %1 is changed: it is only read.").arg(page.guide.driveName)
        }

        Rectangle {
            Layout.fillWidth: true
            implicitHeight: facts.implicitHeight + 1
            color: "transparent"
            ColumnLayout {
                id: facts
                width: parent.width
                spacing: 0
                Repeater {
                    model: [
                        { label: qsTr("Drive"), value: page.guide.driveName + " · " + Theme.bytes(page.guide.driveSource ? page.guide.driveSource.size : 0), mono: false },
                        { label: qsTr("Searching"), value: page.capitalised(page.guide.scopeText()), mono: false },
                        { label: qsTr("Looking for"), value: page.capitalised(page.guide.kindsText(page.guide.kinds)), mono: false },
                        { label: qsTr("Saving to"), value: Desktop.joinPath(page.guide.baseFolder, page.guide.runFolderName), mono: true }
                    ]
                    delegate: ColumnLayout {
                        id: row
                        required property var modelData
                        Layout.fillWidth: true
                        spacing: 0
                        Rectangle {
                            Layout.fillWidth: true
                            implicitHeight: 1
                            color: Theme.line
                        }
                        Fact {
                            Layout.topMargin: 12
                            Layout.bottomMargin: 12
                            label: row.modelData.label
                            value: row.modelData.value
                            mono: row.modelData.mono
                        }
                    }
                }
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 1
                    color: Theme.line
                }
            }
        }

        Text {
            Layout.fillWidth: true
            Layout.topMargin: 4
            text: qsTr("Salvor reads every part it searches once, from start to end, and recognises files by what's inside them. It shows the time left once it's going.")
            font.family: Theme.sans
            font.pixelSize: 14
            color: Theme.text2
            wrapMode: Text.Wrap
        }

        Callout {
            Layout.fillWidth: true
            Layout.topMargin: 6
            visible: page.guide.refusal.length > 0
            tone: "warn"
            title: qsTr("The search didn't start")
            text: page.guide.refusal
        }
    }

    // =========================================================================================
    // Searching
    // =========================================================================================
    ColumnLayout {
        Layout.fillWidth: true
        visible: page.guide.searchState === "running"
        spacing: 12

        GuideHeading {
            Layout.bottomMargin: 4
            title: page.stopping ? qsTr("Stopping…") : qsTr("Searching %1").arg(page.guide.driveName)
            text: {
                if (page.stopping)
                    return qsTr("Salvor is finishing the part it's reading. The files found so far are kept.")
                switch (page.phase) {
                case "blocksize": return qsTr("Getting ready: Salvor is learning how the drive stores files. Nothing is saved yet.")
                case "main": return qsTr("Reading the drive and recognising files by what's inside them.")
                case "bruteforce": return qsTr("Putting broken files back together, a piece at a time.")
                case "keep_corrupted": return qsTr("Saving the files that are only partly there.")
                default: return qsTr("Starting…")
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 16
            Text {
                text: page.measured ? Math.floor(page.percent) + "%" : "–"
                font.family: Theme.mono
                font.pixelSize: 44
                font.weight: Font.Medium
                color: Theme.text
            }
            ColumnLayout {
                Layout.alignment: Qt.AlignBottom
                Layout.bottomMargin: 6
                Layout.fillWidth: true
                spacing: 2
                Text {
                    Layout.fillWidth: true
                    text: page.measured ? page.timeLeft(page.progress.eta) : ""
                    visible: text.length > 0
                    font.family: Theme.sans
                    font.pixelSize: 15
                    color: Theme.text
                }
                Text {
                    Layout.fillWidth: true
                    text: page.progress.elapsed !== undefined ? page.elapsed(page.progress.elapsed) : ""
                    font.family: Theme.sans
                    font.pixelSize: 13
                    color: Theme.text2
                }
            }
        }
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: 8
            radius: 2
            color: Theme.hover
            Accessible.role: Accessible.ProgressBar
            Accessible.name: qsTr("Search progress")
            Accessible.description: page.measured ? Math.floor(page.percent) + "%" : qsTr("Getting ready")
            Rectangle {
                width: parent.width * page.percent / 100
                height: parent.height
                radius: 2
                color: Theme.accent
            }
        }

        // Found so far, by kind.
        Text {
            Layout.topMargin: 16
            text: qsTr("Found so far")
            font.family: Theme.sans
            font.pixelSize: 15
            font.weight: Font.DemiBold
            color: Theme.text
            Accessible.role: Accessible.Heading
        }
        GuideCounts {
            Layout.fillWidth: true
            counts: page.counts
            kinds: page.guide.kinds
        }

        DeepScanMap {
            id: map
            Layout.fillWidth: true
            Layout.topMargin: 16
            cells: page.job && page.job.map ? page.job.map : []
            types: page.job && page.job.mapTypes ? page.job.mapTypes : []
            size: page.progress.total > 0 ? page.progress.total : page.guide.searchSize
            partition: page.guide.params !== null && page.guide.params.partition !== null
            scanned: page.measured ? Math.min(map.count, Math.floor(page.progress.done / page.progress.total * map.count))
                : (page.job && page.job.phases && (page.job.phases.indexOf("bruteforce") >= 0 || page.job.phases.indexOf("keep_corrupted") >= 0) ? map.count : 0)
            reading: page.measured ? Math.min(map.count - 1, Math.floor(page.progress.done / page.progress.total * map.count)) : -1
            live: true
        }

        RowLayout {
            Layout.topMargin: 14
            visible: !page.confirmStop
            spacing: 12
            SButton {
                text: page.stopping ? qsTr("Stopping…") : qsTr("Stop the search")
                font.pixelSize: 14
                enabled: page.job !== null && (page.job.state === "running" || page.job.state === "starting")
                onClicked: page.confirmStop = true
            }
            SButton {
                kind: "quiet"
                text: qsTr("Open the folder")
                font.pixelSize: 14
                enabled: page.guide.params !== null
                onClicked: Desktop.openFolder(page.guide.params.destination)
            }
        }
        Callout {
            Layout.fillWidth: true
            Layout.topMargin: 14
            visible: page.confirmStop
            tone: "info"
            title: qsTr("Stop searching?")
            text: qsTr("The files found so far are kept. Searching again starts from the beginning.")
            SButton {
                text: qsTr("Stop")
                onClicked: {
                    page.confirmStop = false
                    page.guide.stopSearch()
                }
            }
            SButton {
                kind: "quiet"
                text: qsTr("Keep searching")
                onClicked: page.confirmStop = false
            }
        }
    }
}
