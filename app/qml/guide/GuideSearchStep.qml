pragma ComponentBehavior: Bound
// Guided recovery, step 4: what the search will do, in plain words, then the search
// itself: how far it is, how long is left and what it has found, by kind of file. The
// search lists what it finds; nothing is copied off the drive until the last step.
import QtQuick
import QtQuick.Dialogs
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
    // The main pass and the reading for pieces of videos, photos and documents go front to
    // back, so they have a percent.
    readonly property bool measured: (phase === "main" || phase === "rebuild") && progress.total > 0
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
            return qsTr("About %n minutes left", "", m)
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
                        { label: qsTr("Looking for"), value: page.capitalised(page.guide.kindsText(page.guide.kinds)), mono: false }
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
        Text {
            Layout.fillWidth: true
            text: qsTr("It makes a list of what it finds. Nothing is copied off %1 until you choose the files you want at the end.").arg(page.guide.driveName)
            font.family: Theme.sans
            font.pixelSize: 14
            color: Theme.text2
            wrapMode: Text.Wrap
        }

        // Where the list goes, when Salvor's usual place won't do.
        Callout {
            Layout.fillWidth: true
            Layout.topMargin: 6
            visible: page.guide.placeProblem.length > 0
            tone: "warn"
            title: page.guide.searchPlace.length > 0 ? qsTr("Salvor can't keep its list there")
                                                     : qsTr("Salvor needs a place on another drive while it searches")
            text: page.guide.placeProblem + " " + qsTr("A folder on a USB drive or an external drive will do.")
            SButton {
                text: qsTr("Choose a place…")
                onClicked: placeDialog.open()
            }
        }
        Text {
            Layout.fillWidth: true
            visible: page.guide.placeProblem.length === 0 && page.guide.placeInfo !== null
            text: qsTr("While it searches, Salvor keeps its list in %1.").arg(page.guide.placeInfo ? page.guide.placeInfo.folder : "")
            font.family: Theme.sans
            font.pixelSize: 12
            color: Theme.text3
            wrapMode: Text.WrapAnywhere
        }
        FolderDialog {
            id: placeDialog
            title: qsTr("Where can Salvor keep its list while it searches?")
            currentFolder: Desktop.fileUrl(page.guide.searchPlace.length > 0 ? page.guide.searchPlace : Desktop.homeFolder())
            onAccepted: page.guide.choosePlace(Desktop.localPath(selectedFolder))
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
                    return qsTr("Salvor is finishing the part it's reading. The files found so far stay on the list.")
                switch (page.phase) {
                case "blocksize": return qsTr("Getting ready: Salvor is learning how the drive stores files. Nothing is saved yet.")
                case "main": return qsTr("Reading the drive and recognising files by what's inside them.")
                case "bruteforce": return qsTr("Putting broken files back together, a piece at a time.")
                case "keep_corrupted": return qsTr("Listing the files that are only partly there.")
                case "rebuild": return qsTr("Reading the drive again for pieces of videos, photos, documents, pictures, sound, recordings, compressed files, databases, 7z and RAR archives, to put them back together.")
                case "photos": return qsTr("Following each photo from its start, to see where it breaks off.")
                case "documents": return qsTr("Following each document from its start, to see where it breaks off.")
                case "pdfs": return qsTr("Following each PDF from its start, to see where it breaks off.")
                case "movies": return qsTr("Following each MP4, MOV or AVI video frame by frame, to see where it breaks off.")
                case "pngs": return qsTr("Following each PNG picture part by part, to see where it breaks off.")
                case "sounds": return qsTr("Following each Ogg, FLAC and MP3 file frame by frame, to see where it breaks off.")
                case "recordings": return qsTr("Following each TV or camcorder recording packet by packet, to see where it breaks off.")
                case "archives": return qsTr("Following each compressed (.gz) file from its start, to see where it breaks off.")
                case "databases": return qsTr("Following each database page by page from its start, to see where it breaks off.")
                case "7z": return qsTr("Following each 7z archive from its start, to see where it breaks off.")
                case "rar": return qsTr("Following each RAR archive file by file from its start, to see where it breaks off.")
                case "joining": return qsTr("Joining the pieces that belong together.")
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
            size: page.measured ? page.progress.total : page.guide.searchSize
            partition: page.guide.params !== null && page.guide.params.partition !== null
            scanned: page.measured && page.phase === "main" ? Math.min(map.count, Math.floor(page.progress.done / page.progress.total * map.count))
                : (page.job && page.job.phases && (page.job.phases.indexOf("bruteforce") >= 0 || page.job.phases.indexOf("keep_corrupted") >= 0
                                                     || page.job.phases.indexOf("rebuild") >= 0) ? map.count : 0)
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
        }
        Callout {
            Layout.fillWidth: true
            Layout.topMargin: 14
            visible: page.confirmStop
            tone: "info"
            title: qsTr("Stop searching?")
            text: qsTr("You can still save the files found so far. Searching again starts from the beginning.")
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
