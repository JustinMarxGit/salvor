pragma ComponentBehavior: Bound
// Create image (TestDisk's Image Creation): the drive, or one partition, copied byte for
// byte to an image file while it still reads. Recovery then works from the copy, so a
// failing drive is read once. Runs as a job (create_image): it keeps going while other
// tabs and drives are open, Stop keeps what's copied, and the same file carries it on.
// A part-made image is carried on only into a file Salvor began for that drive and part
// (AppSettings.imagesBegun) or one the user picks. Only reads the drive.
import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import Salvor
import "image.mjs" as I

ColumnLayout {
    id: tab
    property string path: ""
    // The open_source reply.
    property var result: null
    // The partition chosen on the map (its number in the table), or -1 for the whole drive.
    property int selectedIndex: -1
    // A feature chosen in search.
    property string highlight: ""
    signal select(int index)
    signal openTab(string tab)
    // Open a file as a source (the image just made).
    signal openWanted(string file)
    signal noted(string text, bool toast)
    signal settingsWanted(string section)
    // Scroll an item into view (SourcePage.reveal).
    signal revealWanted(Item top, Item bottom)
    spacing: 16

    readonly property var source: result ? result.source : null
    readonly property string sourceName: source ? Theme.sourceName(source) : ""

    // ---- what to copy ----------------------------------------------------------------------
    readonly property var parts: result
        ? result.partitions.filter(p => p.status !== "extended" && p.status !== "extended_in_extended" && p.status !== "deleted")
        : []
    readonly property var part: {
        for (const p of parts) {
            if (p.index === selectedIndex)
                return p
        }
        return null
    }
    readonly property double total: part !== null ? part.size : (source ? source.size : 0)
    function partName(p) {
        const name = Theme.partitionName(tab.path, p.index)
        return name.length > 0 ? name : qsTr("Partition")
    }
    // "sdb1", or "partition 1" where the map says #1.
    function partWords(p) {
        const name = partName(p)
        return name.startsWith("#") ? qsTr("partition %1").arg(p.index) : name
    }
    function partText(p) {
        const bits = [p.fs_name || p.fs]
        if (p.label)
            bits.push(p.label)
        bits.push(Theme.bytes(p.size))
        return bits.join(" · ")
    }
    // What a job copies, in a few words.
    function scopeWords(params) {
        if (!params || !params.partition)
            return qsTr("the whole drive")
        for (const p of parts) {
            if (p.start === params.partition.start && p.size === params.partition.size)
                return partWords(p)
        }
        return qsTr("the partition starting at %1").arg(Theme.bytes(params.partition.start))
    }
    // Up and down through the choices, as in a list of radio buttons.
    function stepChoice(step) {
        const order = [-1].concat(parts.map(p => p.index))
        const at = Math.max(0, order.indexOf(part !== null ? part.index : -1))
        const next = Math.min(order.length - 1, Math.max(0, at + step))
        select(order[next])
        Qt.callLater(() => {
            const item = next === 0 ? wholeOption : partOptions.itemAt(next - 1)
            if (item)
                item.forceActiveFocus()
        })
    }

    // ---- where it goes ---------------------------------------------------------------------
    // The file chosen, by drive and what's copied; otherwise one named for them, in the
    // folder found files are saved to, or the home folder.
    property var files: ({})
    readonly property string scopeKey: path + "|" + I.scopeOf(part)
    readonly property string baseFolder: AppSettings.saveFolder.length > 0 ? AppSettings.saveFolder : Desktop.homeFolder()
    readonly property string offeredName: {
        let base = source && source.image ? sourceName.replace(/\.[^.]{1,5}$/, "") : sourceName
        // Cards read through one reader share its model name: the serial number's end tells
        // their images apart.
        if (source && !source.image && source.serial)
            base += " " + String(source.serial).slice(-4)
        return I.fileName(part !== null ? base + " " + (part.label || qsTr("partition %1").arg(part.index)) : base, new Date())
    }
    // Desktop's answers aren't live: read again when the file or a job changes.
    property int look: 0
    readonly property var begunList: {
        try {
            const list = JSON.parse(AppSettings.imagesBegun || "[]")
            return Array.isArray(list) ? list : []
        } catch (e) {
            return []
        }
    }
    readonly property string driveKey: I.driveKey(source)
    // A part-made image of this drive and part that Salvor began, still there to carry on
    // (unless the callout above offers it already).
    readonly property string begunFile: {
        const r = I.begunFor(begunList, driveKey, I.scopeOf(part))
        if (r === null || look < 0 || (ended !== null && r.file === endedFile))
            return ""
        return I.fileState(Desktop.fileSize(r.file), total) === "carry" ? r.file : ""
    }
    // Otherwise a name no file has: a file with a likely name may be another drive's.
    readonly property string freeFile: {
        const first = Desktop.joinPath(baseFolder, offeredName)
        for (let n = 1; look >= 0 && n <= 99; n++) {
            const name = I.numbered(first, n)
            if (Desktop.fileSize(name) < 0)
                return name
        }
        return first
    }
    readonly property bool picked: files[scopeKey] !== undefined
    readonly property string file: picked ? files[scopeKey] : (begunFile.length > 0 ? begunFile : freeFile)
    readonly property double existing: look >= 0 && file.length > 0 ? Desktop.fileSize(file) : -1
    readonly property string fileState: I.fileState(existing, total)
    readonly property var folderInfo: look >= 0 && file.length > 0 ? Desktop.folderInfo(Desktop.parentFolder(file), path) : null
    readonly property string fatWords: folderInfo !== null && I.overFatLimit(folderInfo.fs, total)
        ? qsTr("That drive is formatted FAT32, which can't hold a file over 4 GB, and this image is %1. Save it on a drive formatted NTFS, exFAT or ext4.").arg(Theme.bytes(total))
        : ""
    // What's wrong with the place, said by the folder; "" when it will do.
    readonly property string folderProblem: folderInfo && folderInfo.problem ? folderInfo.problem : fatWords
    readonly property double need: Math.max(0, total - Math.max(0, existing))
    readonly property bool roomShort: folderInfo !== null && folderProblem.length === 0 && fileState !== "done" && folderInfo.free < need
    // Once the names above have settled: freeFile reads look, so not while it's worked out.
    onFileChanged: Qt.callLater(lookAgain)
    function lookAgain() {
        look++
    }
    onVisibleChanged: if (visible) {
        look++
        revealStart()
    }
    onPathChanged: {
        refusal = ""
        formWanted = false
    }

    // ---- the job -----------------------------------------------------------------------------
    // This drive's latest image job: running, or how the last one ended.
    readonly property var job: {
        for (let i = Engine.jobs.length - 1; i >= 0; i--) {
            if (Engine.jobs[i].kind === "image" && Engine.jobs[i].path === path)
                return Engine.jobs[i]
        }
        return null
    }
    readonly property var running: job !== null && job.state !== "finished" ? job : null
    readonly property var ended: job !== null && job.state === "finished" ? job : null
    readonly property var progress: running !== null ? (running.progress || {}) : ({})
    readonly property string runningState: running !== null ? running.state : ""
    onRunningStateChanged: {
        if (runningState === "stopping")
            Accessible.announce(qsTr("Stopping. What's copied so far is kept."))
        // Recorded once the engine has taken it: a start that's refused leaves the record
        // of an earlier part-made image alone.
        if (runningState === "running") {
            const params = running.params
            AppSettings.imagesBegun = JSON.stringify(I.remember(begunList, {
                drive: driveKey, scope: I.scopeOf(params.partition || null), file: params.destination,
                total: params.partition ? params.partition.size : (source ? source.size : 0)
            }))
        }
    }
    onRunningChanged: {
        if (running !== null) {
            formWanted = false
            if (followFocus)
                Qt.callLater(() => {
                    stopButton.forceActiveFocus(Qt.TabFocusReason)
                    tab.followFocus = false
                })
        }
    }
    // The first progress of each job, by id, for the speed.
    property var firstSamples: ({})
    onProgressChanged: {
        if (running !== null && progress.done !== undefined && firstSamples[running.id] === undefined) {
            const next = Object.assign({}, firstSamples)
            next[running.id] = { done: progress.done, elapsed: progress.elapsed }
            firstSamples = next
        }
    }
    readonly property double bytesPerSecond: running !== null ? I.speed(firstSamples[running.id], progress) : 0
    readonly property double percent: progress.total > 0 ? Math.min(100, progress.done / progress.total * 100) : 0
    // Why the engine refused the last start, until the next.
    property string refusal: ""
    // Keyboard focus follows a job started here: to Stop, then to the way on.
    property bool followFocus: false
    property bool stopHadFocus: false
    Connections {
        target: Engine
        function onJobEnded(job) {
            if (job.kind !== "image" || job.path !== tab.path)
                return
            const f = job.finished || {}
            // A finished image, or a file that isn't one to carry on, is offered no more.
            if (f.result === "completed" || ["not_this_image", "exists", "same_file"].indexOf(f.code) >= 0)
                AppSettings.imagesBegun = JSON.stringify(I.forget(tab.begunList, tab.driveKey, I.scopeOf(job.params.partition || null)))
            tab.look++
            // Focus moves on only from Stop (or from nowhere), never from where the user is.
            if (tab.visible && (tab.followFocus || tab.stopHadFocus || !tab.Window.activeFocusItem))
                Qt.callLater(tab.focusEnded)
            tab.followFocus = false
            tab.stopHadFocus = false
        }
        function onJobRefused(path, message, kind) {
            if (path === tab.path && kind === "image") {
                tab.refusal = message
                tab.followFocus = false
            }
        }
    }

    // ---- how the last image of this drive ended ------------------------------------------------
    readonly property var endedF: ended !== null ? (ended.finished || {}) : ({})
    readonly property string endedFile: ended !== null ? (ended.params.destination || "") : ""
    readonly property bool endedThere: look >= 0 && endedFile.length > 0 && Desktop.fileExists(endedFile)
    // done, stopped, full (the drive it went to filled), wrongFile (the file isn't one to
    // write or carry on) or failed.
    readonly property string endedAs: ended === null ? ""
        : endedF.result === "completed" ? "done"
        : endedF.result === "stopped" ? "stopped"
        : endedF.code === "no_space" ? "full"
        : ["not_this_image", "exists", "same_file"].indexOf(endedF.code) >= 0 ? "wrongFile"
        : "failed"
    readonly property bool canCarry: (endedAs === "stopped" || endedAs === "full") && endedThere
    readonly property var endedFolder: canCarry && look >= 0 ? Desktop.folderInfo(Desktop.parentFolder(endedFile), path) : null
    readonly property double endedLeft: canCarry ? Math.max(0, (endedF.total || 0) - Math.max(0, Desktop.fileSize(endedFile))) : 0
    readonly property string engineWords: Engine.state === Engine.Starting
        ? qsTr("Salvor's engine is still starting.") : qsTr("Salvor's engine isn't running.")
    // Why the stopped image can't be carried on now; "" when it can.
    readonly property string carryProblem: {
        if (!canCarry)
            return ""
        if (Engine.state !== Engine.Ready)
            return engineWords
        if (endedFolder && endedFolder.problem)
            return endedFolder.problem
        if (endedAs === "full" && endedFolder && endedFolder.free < 1048576)
            return qsTr("That drive is still full. Free some space on it, or move the file to a bigger drive and choose it under Make a different image.")
        return ""
    }
    readonly property string wrongFileWords: Theme.imageFailure(endedF, scopeWords(ended ? ended.params : null))
    // The form for a new image: shown unless a finished or stopped image above has the way
    // on, until "Make a different image".
    property bool formWanted: false
    readonly property bool formShown: running === null && (ended === null || formWanted || endedAs === "failed")
    onPartChanged: if (visible && ended !== null)
        formWanted = true

    // What stops Start, in a sentence; "" when it can start.
    readonly property string blocker: {
        if (Engine.state !== Engine.Ready)
            return engineWords
        if (running !== null)
            return qsTr("An image of this drive is being made.")
        if (total <= 0)
            return qsTr("There's nothing to copy.")
        if (file.length === 0)
            return qsTr("Choose where to save the image.")
        if (folderProblem.length > 0)
            return folderProblem
        if (fileState === "done")
            return qsTr("A file that size is already there, so there's nothing to add to it. Choose another name for a new image.")
        if (endedAs === "wrongFile" && endedFile === file)
            return wrongFileWords
        return ""
    }

    function start(file, resume) {
        const params = { path: path, destination: file, resume: resume }
        if (part !== null)
            params.partition = { start: part.start, size: part.size }
        begin(params)
    }
    // A stopped or interrupted job carried on, to the file it was writing.
    function carryOn(job) {
        const params = Object.assign({}, job.params)
        params.resume = true
        begin(params)
    }
    function begin(params) {
        refusal = ""
        followFocus = true
        Engine.createImage(params)
    }
    // After a job, focus goes to the way on.
    function focusEnded() {
        for (const b of [openButton, carryButton, chooseButton, differentButton, startButton]) {
            if (b.visible && b.enabled) {
                b.forceActiveFocus(Qt.TabFocusReason)
                return
            }
        }
    }
    function say(text) {
        Accessible.announce(text)
    }
    function chooseFile() {
        formWanted = true
        fileDialog.open()
    }
    function duration(seconds) {
        const s = Math.max(0, Math.round(seconds))
        if (s < 1)
            return qsTr("under a second")
        if (s < 60)
            return qsTr("%1 s").arg(s)
        const m = Math.floor(s / 60)
        if (m < 60)
            return qsTr("%1 min %2 s").arg(m).arg(String(s % 60).padStart(2, "0"))
        return qsTr("%1 h %2 min").arg(Math.floor(m / 60)).arg(String(m % 60).padStart(2, "0"))
    }
    function timeLeft(seconds) {
        if (seconds < 0)
            return "–"
        if (seconds < 60)
            return qsTr("under a minute")
        const m = Math.ceil(seconds / 60)
        if (m < 90)
            return qsTr("about %1 min").arg(m)
        return qsTr("about %1 h %2 min").arg(Math.floor(m / 60)).arg(String(m % 60).padStart(2, "0"))
    }

    // ---- what search brings you to ------------------------------------------------------------
    readonly property string marked: highlight === "image.create" ? "start" : ""
    onMarkedChanged: revealStart()
    // The Start row brought into view and focused.
    function revealStart() {
        if (!visible || marked !== "start" || running !== null)
            return
        if (ended !== null)
            formWanted = true
        Qt.callLater(() => {
            tab.revealWanted(startRow, startRow)
            if (startButton.enabled)
                startButton.forceActiveFocus(Qt.TabFocusReason)
        })
    }

    // ---- pieces ---------------------------------------------------------------------------------
    component Note: Text {
        Layout.fillWidth: true
        font.family: Theme.sans
        font.pixelSize: 13
        color: Theme.text2
        wrapMode: Text.Wrap
    }
    component Section: ColumnLayout {
        id: section
        property string title: ""
        default property alias content: body.data
        Layout.fillWidth: true
        spacing: 8
        SectionLabel { text: section.title }
        ColumnLayout {
            id: body
            Layout.fillWidth: true
            spacing: 8
        }
    }
    component Stat: ColumnLayout {
        id: stat
        property string label: ""
        property string value: ""
        Layout.fillWidth: true
        Layout.preferredWidth: 1
        spacing: 2
        Accessible.role: Accessible.StaticText
        Accessible.name: label + ": " + value
        SectionLabel {
            text: stat.label
            font.letterSpacing: 0.6
            Accessible.ignored: true
        }
        Text {
            Layout.fillWidth: true
            text: stat.value
            font.family: Theme.mono
            font.pixelSize: 15
            color: Theme.text
            elide: Text.ElideRight
            Accessible.ignored: true
        }
    }
    // A row to choose: a round indicator, a title and a line of detail.
    component Option: AbstractButton {
        id: option
        HandCursor {}
        property bool current: false
        property string detail: ""
        Layout.fillWidth: true
        hoverEnabled: true
        padding: 8
        leftPadding: 12
        rightPadding: 12
        Accessible.role: Accessible.RadioButton
        Accessible.name: text + ", " + detail
        Accessible.checked: current
        Keys.onDownPressed: tab.stepChoice(1)
        Keys.onUpPressed: tab.stepChoice(-1)
        background: Rectangle {
            radius: 4
            color: option.current ? Theme.selected : (option.hovered ? Theme.hover : Theme.field)
            border.width: option.visualFocus ? 2 : 1
            border.color: option.visualFocus ? Theme.focus : (option.current ? Theme.buttonLine : Theme.line)
        }
        contentItem: RowLayout {
            spacing: 10
            Rectangle {
                Layout.alignment: Qt.AlignVCenter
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
            Text {
                text: option.text
                font.family: Theme.mono
                font.pixelSize: 13
                font.weight: Font.Medium
                color: Theme.text
            }
            Text {
                Layout.fillWidth: true
                text: option.detail
                font.family: Theme.sans
                font.pixelSize: 13
                color: Theme.text2
                elide: Text.ElideRight
            }
        }
    }

    // ---- intro --------------------------------------------------------------------------------
    RowLayout {
        Layout.fillWidth: true
        spacing: 10
        Text {
            text: qsTr("Create image")
            font.family: Theme.sans
            font.pixelSize: 18
            font.weight: Font.DemiBold
            color: Theme.text
            Accessible.role: Accessible.Heading
        }
        Tag { text: "TestDisk · Image Creation" }
    }
    Note {
        Layout.maximumWidth: 760
        Layout.topMargin: -8
        text: qsTr("Copy the drive, or one partition, into an image file: an exact copy, byte for byte, that Salvor opens in the drive's place. Recover from the copy instead, and the drive is read only once, which matters most when it's failing. Only reads the drive.")
    }

    // ---- how the last image of this drive ended ----------------------------------------------
    Callout {
        id: endedCallout
        Layout.fillWidth: true
        readonly property var f: tab.endedF
        readonly property string gone: qsTr("The file isn't there any more: it was moved or deleted.")
        visible: tab.ended !== null && tab.running === null
        announced: true
        tone: tab.endedAs === "done" && !(f.read_errors > 0) ? "ok" : tab.endedAs === "stopped" ? "info" : "warn"
        title: tab.endedAs === "done" ? (f.read_errors > 0 ? qsTr("The image is made, with parts the drive couldn't read") : qsTr("The image is made"))
            : tab.endedAs === "stopped" ? qsTr("Stopped at %1 of %2").arg(Theme.bytes(f.bytes || 0)).arg(Theme.bytes(f.total || 0))
            : tab.endedAs === "full" ? qsTr("The drive you're saving to is full")
            : qsTr("The image wasn't made")
        detail: (tab.endedAs === "done" || tab.endedAs === "stopped" || tab.endedAs === "full") && tab.endedThere ? tab.endedFile : ""
        text: {
            if (tab.ended === null)
                return ""
            const whole = !tab.ended.params.partition
            const of = tab.scopeWords(tab.ended.params)
            if (tab.endedAs === "done") {
                const made = whole ? qsTr("%1 of the whole drive copied in %2.").arg(Theme.bytes(f.bytes || 0)).arg(tab.duration(f.elapsed || 0))
                    : qsTr("%1 of %2 copied in %3.").arg(Theme.bytes(f.bytes || 0)).arg(of).arg(tab.duration(f.elapsed || 0))
                if (!tab.endedThere)
                    return made + " " + gone
                if (f.read_errors > 0)
                    return made + " " + qsTr("%1 reads failed: those parts are blank in the image.", "", f.read_errors).arg(Theme.grouped(f.read_errors))
                        + " " + qsTr("Recover from the image; files that were over those parts may be damaged.")
                return made + " " + (whole ? qsTr("Open it to recover from the copy; the drive can be put away.") : qsTr("Open it to recover from the copy."))
            }
            if (tab.endedAs === "stopped" || tab.endedAs === "full") {
                if (!tab.endedThere)
                    return gone
                const kept = tab.endedAs === "full"
                    ? qsTr("%1 of %2 is copied and kept in this file:").arg(Theme.bytes(f.bytes || 0)).arg(of)
                    : qsTr("What's copied of %1 is kept in this file:").arg(of)
                if (tab.carryProblem.length > 0)
                    return tab.carryProblem + " " + kept
                const room = tab.endedFolder && tab.endedFolder.free < tab.endedLeft
                    ? " " + qsTr("There's room there for %1 of the %2 still to copy: it stops again if that fills.").arg(Theme.bytes(tab.endedFolder.free)).arg(Theme.bytes(tab.endedLeft))
                    : ""
                return kept + " " + qsTr("carry on to finish the image.") + room
            }
            return Theme.imageFailure(f, of)
        }
        SButton {
            id: openButton
            visible: tab.endedAs === "done" && tab.endedThere
            kind: tab.formShown ? "default" : "primary"
            text: qsTr("Open the image")
            onClicked: tab.openWanted(tab.endedFile)
        }
        SButton {
            id: carryButton
            visible: tab.canCarry
            kind: tab.formShown ? "default" : "primary"
            text: qsTr("Carry on")
            enabled: tab.carryProblem.length === 0
            onClicked: tab.carryOn(tab.ended)
        }
        SButton {
            id: chooseButton
            visible: tab.endedAs === "wrongFile"
            kind: tab.formShown ? "default" : "primary"
            text: qsTr("Choose another file…")
            onClicked: tab.chooseFile()
        }
        SButton {
            id: differentButton
            visible: !tab.formShown && tab.endedAs !== "wrongFile"
            kind: openButton.visible || carryButton.visible ? "default" : "primary"
            text: qsTr("Make a different image…")
            onClicked: {
                tab.formWanted = true
                Qt.callLater(() => wholeOption.forceActiveFocus())
            }
        }
        SButton {
            visible: tab.endedThere && tab.endedAs !== "wrongFile"
            kind: "quiet"
            text: qsTr("Show in folder")
            onClicked: Desktop.openFolder(Desktop.parentFolder(tab.endedFile))
        }
    }

    Callout {
        Layout.fillWidth: true
        visible: tab.refusal.length > 0 && tab.running === null
        announced: true
        tone: "warn"
        title: qsTr("The image didn't start")
        text: tab.refusal
    }

    // ---- running ------------------------------------------------------------------------------
    Rectangle {
        Layout.fillWidth: true
        visible: tab.running !== null
        implicitHeight: runningColumn.implicitHeight + 28
        radius: 4
        color: Theme.surface
        border.width: 1
        border.color: Theme.line
        onVisibleChanged: if (visible && tab.running)
            Accessible.announce(qsTr("Copying %1 to an image").arg(tab.scopeWords(tab.running.params)))
        ColumnLayout {
            id: runningColumn
            x: 16
            y: 14
            width: parent.width - 32
            spacing: 10
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                Led {
                    Layout.preferredWidth: 8
                    Layout.preferredHeight: 8
                    color: Theme.accent
                }
                Text {
                    Layout.fillWidth: true
                    text: tab.runningState === "starting" ? qsTr("Starting…")
                        : tab.runningState === "stopping" ? qsTr("Stopping…")
                        : tab.running ? qsTr("Copying %1 to an image").arg(tab.scopeWords(tab.running.params)) : ""
                    font.family: Theme.sans
                    font.pixelSize: 15
                    font.weight: Font.DemiBold
                    color: Theme.text
                    Accessible.role: Accessible.Heading
                }
                SButton {
                    id: stopButton
                    text: qsTr("Stop")
                    // Stays enabled while stopping, so keyboard focus stays on it.
                    Accessible.description: tab.runningState === "stopping" ? qsTr("Stopping")
                        : qsTr("Keeps what's copied so far; you can carry on into the same file later")
                    onActiveFocusChanged: if (visible)
                        tab.stopHadFocus = activeFocus
                    onClicked: if (tab.runningState === "starting" || tab.runningState === "running")
                        Engine.stopJob(tab.running.id)
                }
            }
            Text {
                Layout.fillWidth: true
                text: tab.running ? tab.running.params.destination : ""
                font.family: Theme.mono
                font.pixelSize: 12
                color: Theme.text2
                elide: Text.ElideMiddle
            }
            RowLayout {
                Layout.topMargin: 4
                spacing: 16
                Text {
                    text: tab.runningState === "starting" || !(tab.progress.total > 0) ? "–" : Math.floor(tab.percent) + "%"
                    font.family: Theme.mono
                    font.pixelSize: 44
                    font.weight: Font.Medium
                    color: Theme.text
                    Accessible.ignored: true
                }
                Text {
                    Layout.alignment: Qt.AlignBottom
                    Layout.bottomMargin: 6
                    Layout.fillWidth: true
                    text: tab.progress.total > 0 ? qsTr("%1 of %2 copied").arg(Theme.bytes(tab.progress.done)).arg(Theme.bytes(tab.progress.total)) : ""
                    font.family: Theme.mono
                    font.pixelSize: 13
                    color: Theme.text2
                    wrapMode: Text.Wrap
                }
            }
            ProgressBar {
                id: bar
                Layout.fillWidth: true
                from: 0
                to: 100
                value: tab.percent
                Accessible.name: qsTr("Image progress")
                background: Rectangle {
                    implicitHeight: 8
                    radius: 2
                    color: Theme.hover
                    border.width: 1
                    border.color: Theme.line
                }
                contentItem: Item {
                    implicitHeight: 8
                    Rectangle {
                        width: bar.visualPosition * parent.width
                        height: parent.height
                        radius: 2
                        color: Theme.accent
                    }
                }
            }
            RowLayout {
                Layout.fillWidth: true
                Layout.topMargin: 4
                spacing: 12
                Stat { label: qsTr("Speed"); value: tab.bytesPerSecond > 0 ? qsTr("%1/s").arg(Theme.bytes(tab.bytesPerSecond)) : "–" }
                Stat { label: qsTr("Time left"); value: tab.timeLeft(I.secondsLeft(tab.bytesPerSecond, tab.progress.done, tab.progress.total)) }
                Stat { label: qsTr("Read errors"); value: tab.progress.read_errors !== undefined ? Theme.grouped(tab.progress.read_errors) : "–" }
            }
            Note {
                visible: tab.progress.read_errors > 0
                color: Theme.text
                text: qsTr("Some parts of the drive won't read. Salvor goes past them and leaves those parts blank in the image, so everything else stays in place; files in those parts may be damaged.")
            }
            Note {
                visible: tab.progress.read_errors > 0
                font.pixelSize: 12
                color: Theme.text3
                text: qsTr("TestDisk skips 10 MiB past a place that fails, then reads back towards it from the far side.")
            }
            Note {
                font.pixelSize: 12
                text: qsTr("It keeps going while you look at other tabs and drives. Stop keeps what's copied so far; you can carry on into the same file later.")
            }
        }
    }

    // ---- what to copy, and where ---------------------------------------------------------------
    Section {
        visible: tab.formShown
        title: qsTr("What to copy")
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 8
            Accessible.role: Accessible.Grouping
            Accessible.name: qsTr("What to copy")
            Option {
                id: wholeOption
                text: qsTr("Whole drive")
                detail: (tab.source ? Theme.bytes(tab.source.size) + " · " : "")
                        + qsTr("everything on it, including space no partition uses")
                current: tab.part === null
                onClicked: tab.select(-1)
            }
            Repeater {
                id: partOptions
                model: tab.parts
                delegate: Option {
                    required property var modelData
                    text: tab.partName(modelData)
                    detail: tab.partText(modelData)
                    current: tab.part !== null && tab.part.index === modelData.index && tab.part.start === modelData.start
                    onClicked: tab.select(modelData.index)
                }
            }
        }
        Note {
            font.pixelSize: 12
            color: Theme.text3
            text: tab.parts.length > 0
                ? qsTr("The whole drive is usually best: the Partitions tab can then search the copy for lost partitions too. You can also pick a partition on the map above.")
                : qsTr("The whole drive is copied: TestDisk lists no partitions on it.")
        }
    }

    Section {
        visible: tab.formShown
        title: qsTr("Where to save it")
        RowLayout {
            Layout.fillWidth: true
            spacing: 10
            // The file, shown as a field; choosing it is the button's (or a click's) job.
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 34
                radius: 4
                color: Theme.field
                border.width: 1
                border.color: tab.folderProblem.length > 0 || tab.fileState === "done" ? Theme.warn : Theme.inputLine
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    x: 10
                    width: parent.width - 20
                    text: tab.file
                    font.family: Theme.mono
                    font.pixelSize: 13
                    color: Theme.text
                    elide: Text.ElideMiddle
                }
                HandCursor {}
                TapHandler {
                    onTapped: fileDialog.open()
                }
            }
            SButton {
                text: qsTr("Choose file…")
                Accessible.description: qsTr("Saves to %1").arg(tab.file)
                onClicked: fileDialog.open()
            }
        }
        RowLayout {
            Layout.fillWidth: true
            visible: tab.folderInfo !== null
            spacing: 8
            Led {
                Layout.alignment: Qt.AlignTop
                Layout.topMargin: 5
                color: tab.folderProblem.length > 0 || tab.fileState === "done" || tab.roomShort ? Theme.warn : Theme.ok
                glow: false
            }
            Text {
                Layout.fillWidth: true
                text: {
                    const info = tab.folderInfo
                    if (!info)
                        return ""
                    if (tab.folderProblem.length > 0)
                        return tab.folderProblem
                    const name = info.volume ? info.volume + " · " : ""
                    return name + qsTr("%1 free").arg(Theme.bytes(info.free)) + " · "
                        + (tab.fileState === "done" ? qsTr("a file that size is already there") : qsTr("needs %1").arg(Theme.bytes(tab.need)))
                }
                font.family: Theme.sans
                font.pixelSize: 13
                color: tab.folderProblem.length > 0 ? Theme.text : Theme.text2
                wrapMode: Text.Wrap
            }
        }
        Note {
            visible: tab.fileState === "carry"
            color: Theme.text
            text: !tab.picked
                ? qsTr("Salvor began this image earlier (%1 of %2 copied). It carries on from where it stopped, after checking that the file's start matches %3.")
                    .arg(Theme.bytes(tab.existing)).arg(Theme.bytes(tab.total)).arg(tab.part !== null ? tab.partWords(tab.part) : qsTr("the drive"))
                : qsTr("A part-made file is already there (%1 of %2). If it's an image of %3, Salvor carries it on from where it stopped, after checking that its start matches.")
                    .arg(Theme.bytes(tab.existing)).arg(Theme.bytes(tab.total)).arg(tab.part !== null ? tab.partWords(tab.part) : qsTr("this drive"))
        }
        Note {
            visible: tab.roomShort
            text: qsTr("There's less room there than the %1 the image needs. If that drive fills up, Salvor stops and keeps what's copied: free some space, or move the file, then carry on.").arg(Theme.bytes(tab.need))
        }
        Note {
            font.pixelSize: 12
            color: Theme.text3
            text: qsTr("Save it on another drive, never the one being copied. The image takes %1, the full size of %2, however much is on it.")
                .arg(Theme.bytes(tab.total)).arg(tab.part !== null ? tab.partWords(tab.part) : qsTr("the drive"))
        }
    }

    RowLayout {
        id: startRow
        visible: tab.formShown
        spacing: 14
        Rectangle {
            visible: tab.marked === "start"
            implicitWidth: 3
            implicitHeight: 30
            color: Theme.accent
        }
        SButton {
            id: startButton
            kind: "primary"
            text: tab.fileState === "carry" ? qsTr("Carry on") : qsTr("Create the image")
            enabled: tab.blocker.length === 0
            Accessible.description: tab.blocker
            onClicked: tab.start(tab.file, tab.fileState === "carry")
        }
        Text {
            Layout.fillWidth: true
            // A problem with the place is said by the folder, above.
            text: tab.blocker.length > 0 && tab.blocker === tab.folderProblem ? qsTr("Choose somewhere else to save it (see above).")
                : tab.blocker.length > 0 ? tab.blocker
                : tab.fileState === "carry" ? qsTr("Copies the remaining %1 of %2.").arg(Theme.bytes(tab.need)).arg(tab.part !== null ? tab.partWords(tab.part) : qsTr("the whole drive"))
                : qsTr("Copies %1 of %2.").arg(Theme.bytes(tab.need)).arg(tab.part !== null ? tab.partWords(tab.part) : qsTr("the whole drive"))
            font.family: Theme.sans
            font.pixelSize: 13
            color: tab.blocker.length > 0 ? Theme.text : Theme.text2
            wrapMode: Text.Wrap
        }
    }

    FileDialog {
        id: fileDialog
        title: qsTr("Where should the image go?")
        fileMode: FileDialog.SaveFile
        // An image begun there is carried on, not replaced: the tab says which.
        options: FileDialog.DontConfirmOverwrite
        defaultSuffix: "img"
        nameFilters: [qsTr("Disk images (*.img *.dd)"), qsTr("All files (*)")]
        currentFolder: Desktop.fileUrl(Desktop.parentFolder(tab.file))
        selectedFile: Desktop.fileUrl(tab.file)
        onAccepted: {
            const next = Object.assign({}, tab.files)
            next[tab.scopeKey] = Desktop.localPath(selectedFile)
            tab.files = next
            tab.look++
            // Say what the new place means: a problem, or an image to carry on.
            Qt.callLater(() => {
                if (tab.blocker.length > 0)
                    tab.say(tab.blocker)
                else if (tab.fileState === "carry")
                    tab.say(qsTr("A part-made file is already there: Salvor carries it on."))
            })
        }
    }

    // ---- screenshot aid ---------------------------------------------------------------------------
    // SALVOR_DEV_IMAGE=<file>[;start|;stop]: the image file to offer, and start it (images
    // only); stop stops it 3 s later.
    Timer {
        id: devTimer
        interval: 400
        running: tab.visible && tab.result !== null && Desktop.devOption("IMAGE").length > 0 && !tab.devDone
        onTriggered: tab.devStart()
    }
    Timer {
        id: devStopTimer
        interval: 3000
        onTriggered: if (tab.running !== null)
            Engine.stopJob(tab.running.id)
    }
    property bool devDone: false
    function devStart() {
        devDone = true
        const [chosen, step] = Desktop.devOption("IMAGE").split(";")
        if (chosen.length > 0) {
            const next = Object.assign({}, files)
            next[scopeKey] = chosen
            files = next
            look++
        }
        if (step === "start" || step === "stop") {
            if (path.startsWith("/dev/"))
                console.warn("SALVOR_DEV_IMAGE: start refused, the source isn't an image file")
            else if (blocker.length === 0) {
                start(tab.file, tab.fileState === "carry")
                if (step === "stop")
                    devStopTimer.start()
            }
        }
    }
}
