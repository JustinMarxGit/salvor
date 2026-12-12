pragma ComponentBehavior: Bound
// The guided recovery's answers and what follows from them: the step, the drive and the
// part of it, the kinds of file, the folder, and the search. GuidePage lays the guide out
// and the steps (Guide*Step) each show and change a part of this. It is a type of its
// own so that the steps can name it: a step naming GuidePage, which makes the steps,
// is a cycle that Qt 6.8 refuses to load. What the guide chooses for people (what to
// scan, which formats, folder names) is in guide.mjs, where tests check it.
import QtQuick
import Salvor
import "guide.mjs" as Plan

Item {
    id: wizard
    // Whether the guide is on screen: the clock for the next folder's name runs only then.
    property bool shown: true
    // A line for the Activity panel.
    signal noted(string text)

    // ---- the steps ----------------------------------------------------------------------
    // 0 What happened · 1 Drive · 2 What to look for · 3 Where to save · 4 Search · 5 Your files
    property int step: 0
    readonly property var stepTitles: [qsTr("What happened"), qsTr("Drive"), qsTr("What to look for"),
                                       qsTr("Where to save"), qsTr("Search"), qsTr("Your files")]
    // Once a search starts, the choices it was started with stay as they were; the last
    // step offers what to do next.
    readonly property bool locked: searchState !== "ready"

    // Why the way on is closed, in a few words; empty when it's open.
    readonly property string blocker: {
        switch (step) {
        case 0:
            return situation.length === 0 ? qsTr("Choose what happened to go on.") : ""
        case 1:
            if (drivePath.length === 0)
                return qsTr("Choose the drive to go on.")
            if (driveReading)
                return qsTr("Reading the drive…")
            if (driveResult === null)
                return qsTr("Salvor couldn't read this drive.")
            return ""
        case 2:
            if (Engine.state !== Engine.Ready || Engine.formats.length === 0)
                return qsTr("Waiting for Salvor's engine…")
            return kinds.length === 0 ? qsTr("Choose at least one kind of file.") : ""
        case 3:
            return folderProblem
        case 4:
            if (searchState !== "ready")
                return ""
            if (Engine.state !== Engine.Ready)
                return qsTr("Salvor's engine isn't running.")
            if (Engine.elevating)
                return qsTr("Waiting for the password prompt…")
            return formatIndexes.length === 0 ? qsTr("Choose at least one kind of file.") : folderProblem
        default:
            return ""
        }
    }

    function next() {
        if (blocker.length === 0 && step < 4)
            step++
    }
    function back() {
        if (step > 0 && !locked)
            step--
    }
    function canGoTo(index) {
        return !locked && index < step
    }
    function goTo(index) {
        if (canGoTo(index))
            step = index
    }
    onStepChanged: {
        if (step === 3)
            folderLook++
    }

    // ---- what happened -------------------------------------------------------------------
    property string situation: ""
    function chooseSituation(id) {
        if (situation === id)
            return
        situation = id
        kinds = Plan.startingKinds(id)
        suggestPart()
    }

    // ---- the drive -----------------------------------------------------------------------
    property string drivePath: ""
    // The open_source reply for it, once read.
    property var driveResult: null
    property bool driveReading: false
    property string driveError: ""
    // What the drive list says about it before it's read.
    readonly property var driveListed: {
        for (const d of Engine.drives.concat(Engine.volumes)) {
            if (d.path === drivePath)
                return d
        }
        return null
    }
    readonly property var driveSource: driveResult ? driveResult.source : driveListed
    readonly property string driveName: driveSource ? Theme.sourceName(driveSource) : Desktop.fileName(drivePath)
    readonly property bool driveIsSystem: driveSource !== null && driveSource.system === true

    function chooseDrive(path) {
        if (path === drivePath && (driveResult !== null || driveReading))
            return
        drivePath = path
        readDrive()
    }
    function readDrive() {
        driveResult = null
        driveError = ""
        driveReading = true
        part = null
        wholeAnyway = false
        // Read once the engine is up (it may be starting, or restarting with admin access).
        if (Engine.state === Engine.Ready)
            Engine.openSource(drivePath)
    }

    // ---- the part of the drive -------------------------------------------------------------
    readonly property var parts: driveResult ? Plan.usableParts(driveResult.partitions) : []
    readonly property bool asksForPart: Plan.asksForPart(situation, parts)
    // A partition from driveResult, or null for the whole drive.
    property var part: null
    // The person asked for all of the partition, not only its free space.
    property bool wholeAnyway: false
    readonly property var scope: Plan.scope(situation, part, wholeAnyway)
    readonly property real searchSize: part !== null ? part.size : (driveSource ? driveSource.size : 0)

    function suggestPart() {
        part = Plan.suggestedPart(situation, parts)
        wholeAnyway = false
    }
    function choosePart(p) {
        part = p
        wholeAnyway = false
    }
    // A partition as people know it: its label or name, else sdb1.
    function partTitle(p) {
        if (p.label)
            return p.label
        if (p.name)
            return p.name
        const name = Theme.partitionName(drivePath, p.index)
        return name.length > 0 ? name : qsTr("Partition")
    }
    function partFacts(p) {
        return (p.fs_name || p.fs) + " · " + Theme.bytes(p.size)
    }
    // Where the search reads, in a few words.
    function scopeText() {
        if (part === null)
            return qsTr("the whole drive, every part of it")
        if (scope.space === "free")
            return qsTr("the free space of %1, where deleted files are").arg(partTitle(part))
        return qsTr("all of %1 (%2)").arg(partTitle(part)).arg(Theme.bytes(part.size))
    }

    // ---- what to look for ------------------------------------------------------------------
    // Some of Plan.kinds.
    property var kinds: []
    readonly property var formatIndexes: Plan.formatsFor(Engine.formats, kinds)
    function toggleKind(kind) {
        kinds = Plan.toggleKind(kinds, kind)
    }
    // In a sentence: "photos and videos".
    readonly property var kindWords: ({
        photos: qsTr("photos"), video: qsTr("videos"), audio: qsTr("music and recordings"),
        documents: qsTr("documents"), everything: qsTr("every kind of file Salvor knows")
    })
    function kindsText(list) {
        const words = list.map(k => kindWords[k] || k)
        if (words.length <= 1)
            return words.join("")
        return qsTr("%1 and %2").arg(words.slice(0, -1).join(", ")).arg(words[words.length - 1])
    }
    // A found file's categories, by the type it was saved or counted as: jpg, riff, docx.
    function categoriesOf(type) {
        const saved = Theme.savedTypes[type]
        if (saved !== undefined)
            return [saved[1]]
        const format = Theme.typeFormat(type)
        return format !== null && format.categories ? format.categories : []
    }
    function countByKind(types) {
        return Plan.countByKind(types, t => wizard.categoriesOf(t), kinds)
    }

    // ---- where to save ---------------------------------------------------------------------
    // The folder chosen; empty for the suggested one. Each search gets its own folder in it.
    property string folder: ""
    readonly property string suggestedFolder: AppSettings.recoveryFolder.length > 0 ? AppSettings.recoveryFolder
        // A folder in the home folder; Salvor makes it when the search starts.
        : Desktop.joinPath(Desktop.homeFolder(), qsTr("Recovered files"))
    readonly property string baseFolder: folder.length > 0 ? folder : suggestedFolder
    // Bumped to look at the folder again (free space changes).
    property int folderLook: 0
    // A folder chosen in the folder dialog: look at it.
    function chooseFolder(path: string): void {
        folder = path
        folderLook++
    }
    readonly property var folderInfo: {
        if (folderLook < 0 || baseFolder.length === 0)
            return null
        const info = Desktop.folderInfo(baseFolder, drivePath)
        if (info.exists)
            return info
        // A folder Salvor makes when the search starts: what matters is where it would go.
        const above = Desktop.folderInfo(Desktop.parentFolder(baseFolder), drivePath)
        above.willMake = true
        return above
    }
    readonly property string folderProblem: folderInfo && folderInfo.problem ? folderInfo.problem : ""
    // Named after the drive, or an image file without its extension.
    readonly property string runFolderName: Plan.runFolderName(driveSource && driveSource.image ? driveName.replace(/\.[^.]{1,5}$/, "") : driveName,
                                                               clock.now)
    // The time in the name of the next search's folder, kept to the minute.
    QtObject {
        id: clock
        property date now: new Date()
    }
    Timer {
        interval: 20000
        running: wizard.shown && wizard.step >= 3 && wizard.searchState === "ready"
        repeat: true
        onTriggered: clock.now = new Date()
    }

    // ---- the search ------------------------------------------------------------------------
    readonly property int mapCells: 480
    // ready (not started) · running · done
    property string searchState: "ready"
    property int jobId: 0
    // The guide's job in Engine.jobs, and a copy once it has ended (the Deep scan tab
    // can forget it).
    readonly property var liveJob: {
        for (const j of Engine.jobs) {
            if (j.id === jobId)
                return j
        }
        return null
    }
    property var endedJob: null
    readonly property var job: liveJob !== null ? liveJob : endedJob
    // The last search's deep_scan request.
    property var params: null
    property string refusal: ""
    property bool starting: false

    function startSearch() {
        refusal = ""
        folderLook++
        if (blocker.length > 0) {
            refusal = blocker
            return
        }
        clock.now = new Date()
        const run = Desktop.joinPath(baseFolder, runFolderName)
        if (!Desktop.makeFolder(run)) {
            refusal = qsTr("Salvor couldn't make the folder %1. Choose another place to save to.").arg(run)
            return
        }
        const check = Desktop.folderInfo(run, drivePath)
        if (check.problem) {
            refusal = check.problem
            return
        }
        AppSettings.recoveryFolder = baseFolder
        params = Plan.scanParams(drivePath, situation, part, wholeAnyway, formatIndexes, run, mapCells)
        starting = true
        const id = Engine.startDeepScan(params)
        starting = false
        if (id > 0) {
            jobId = id
            endedJob = null
            searchState = "running"
        }
    }
    function stopSearch() {
        if (searchState === "running")
            Engine.stopJob(jobId)
    }

    // What the results page offers when a search didn't find enough.
    function searchWider(how) {
        if (how === "whole-part")
            wholeAnyway = true
        else if (how === "whole-drive")
            choosePart(null)
        else if (how === "everything")
            kinds = ["everything"]
        searchState = "ready"
        refusal = ""
        step = 4
    }
    function startOver() {
        situation = ""
        drivePath = ""
        driveResult = null
        driveError = ""
        driveReading = false
        part = null
        wholeAnyway = false
        kinds = []
        searchState = "ready"
        jobId = 0
        endedJob = null
        params = null
        refusal = ""
        step = 0
    }

    // The choices so far, for the full interface's Deep scan tab.
    function carried() {
        return {
            partIndex: part !== null ? part.index : -1,
            space: scope.space,
            formats: kinds.length > 0 ? formatIndexes : null,
            folder: folderInfo && !folderInfo.willMake && folderProblem.length === 0 ? baseFolder : ""
        }
    }

    Connections {
        target: Engine
        function onSourceOpened(path, result) {
            if (path !== wizard.drivePath || !wizard.driveReading)
                return
            wizard.driveResult = result
            wizard.driveReading = false
            wizard.suggestPart()
            wizard.noted(qsTr("Guided recovery read %1: %2").arg(Theme.sourceName(result.source)).arg(Theme.bytes(result.source.size)))
            wizard.devCheck()
        }
        function onSourceFailed(path, message) {
            if (path !== wizard.drivePath || !wizard.driveReading)
                return
            wizard.driveReading = false
            wizard.driveError = message
            wizard.noted(qsTr("Guided recovery couldn't read %1: %2").arg(path).arg(message))
        }
        function onJobRefused(path, message) {
            if (path !== wizard.drivePath || !(wizard.starting || wizard.searchState === "running"))
                return
            wizard.refusal = message
            wizard.searchState = "ready"
            wizard.jobId = 0
        }
        function onJobEnded(job) {
            if (job.id !== wizard.jobId || wizard.searchState !== "running")
                return
            wizard.endedJob = job
            wizard.searchState = "done"
            if (wizard.step === 4)
                wizard.step = 5
        }
        function onFormatsChanged() {
            wizard.devCheck()
        }
        function onStateChanged() {
            if (Engine.state === Engine.Ready && wizard.driveReading && wizard.drivePath.length > 0)
                Engine.openSource(wizard.drivePath)
        }
    }

    // Screenshot aid: SALVOR_DEV_GUIDE=<step>[:<situation>[:<kinds>]], with an image on the
    // command line as the drive, e.g. search:deleted:photos,video. SALVOR_DEV_DEEPSCAN_FOLDER
    // sets the folder and SALVOR_DEV_DEEPSCAN_START=1 starts the search.
    property bool devStarted: false
    function devStart(spec, path) {
        const bits = spec.split(":")
        const names = ["situation", "drive", "kinds", "folder", "search", "results"]
        if (bits.length > 1 && bits[1].length > 0)
            chooseSituation(bits[1])
        if (bits.length > 2 && bits[2].length > 0)
            kinds = bits[2].split(",")
        if (Desktop.devOption("deepscan_folder").length > 0)
            folder = Desktop.devOption("deepscan_folder")
        if (path.length > 0)
            chooseDrive(path)
        step = Math.max(0, Math.min(4, names.indexOf(bits[0])))
    }
    function devCheck() {
        if (Desktop.devOption("deepscan_start") === "1" && !devStarted && step === 4 && driveResult !== null
                && Engine.formats.length > 0 && blocker.length === 0) {
            devStarted = true
            startSearch()
        }
    }
}
