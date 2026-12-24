pragma ComponentBehavior: Bound
// The guided recovery's answers and what follows from them: the step, the drive and the
// part of it, the kinds of file, and the search. GuidePage lays the guide out
// and the steps (Guide*Step) each show and change a part of this. It is a type of its
// own so that the steps can name it: a step naming GuidePage, which makes the steps,
// is a cycle that Qt 6.8 refuses to load. What the guide chooses for people (what to
// scan, which formats, folder names) is in guide.mjs, where tests check it.
import QtQuick
import Salvor
import "guide.mjs" as Plan
import "../pages/repair.mjs" as Repair

Item {
    id: wizard
    // Whether the guide is on screen.
    property bool shown: true
    // A line for the Activity panel.
    signal noted(string text)
    // Leave the guide for a tab of the full interface (a route below).
    signal leaveWanted(string tab)
    // Scroll a step's item into view (GuidePage).
    signal revealWanted(Item item)

    // ---- the steps ----------------------------------------------------------------------
    // 0 What happened · 1 Drive · 2 What to look for · 3 Search · 4 Your files
    property int step: 0
    readonly property var stepTitles: [qsTr("What happened"), qsTr("Drive"), qsTr("What to look for"),
                                       qsTr("Search"), qsTr("Your files")]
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
                return Engine.outdated ? qsTr("Restart Salvor to go on.")
                     : Engine.state === Engine.Failed ? qsTr("Salvor's engine isn't running.")
                     : Engine.state === Engine.Starting ? qsTr("Waiting for Salvor's engine…") : qsTr("Reading the drive…")
            if (driveResult === null)
                return qsTr("Salvor couldn't read this drive.")
            // the check that decides whether Repair is offered: Next waits for it, so the
            // offer can't be skipped by pressing on
            if (bootKey.length > 0 && bootChecks[bootKey] === undefined && Engine.state !== Engine.Failed && !Engine.outdated)
                return qsTr("Checking the start of %1…").arg(partWords(bootTarget))
            return ""
        case 2:
            if (Engine.state !== Engine.Ready || Engine.formats.length === 0)
                return qsTr("Waiting for Salvor's engine…")
            return kinds.length === 0 ? qsTr("Choose at least one kind of file.") : ""
        case 3:
            if (searchState !== "ready")
                return ""
            if (Engine.state !== Engine.Ready)
                return qsTr("Salvor's engine isn't running.")
            if (Engine.elevating)
                return qsTr("Waiting for the password prompt…")
            return formatIndexes.length === 0 ? qsTr("Choose at least one kind of file.") : placeProblem
        default:
            return ""
        }
    }

    function next() {
        if (blocker.length === 0 && step < 3)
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
            placeLook = placeLook + 1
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
        // A drive read again may have been repaired since; another drive starts from the
        // recommended way.
        bootChecks = ({})
        lastBoot = undefined
        choiceFor = ""
        takeRoute = true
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
    // In a sentence: its label or name, else "partition 1" where the map says #1.
    function partWords(p) {
        const title = partTitle(p)
        return title.startsWith("#") ? qsTr("partition %1").arg(p.index) : title
    }
    // Where the search reads, in a few words.
    function scopeText() {
        if (part === null)
            return qsTr("the whole drive, every part of it")
        if (scope.space === "free")
            return qsTr("the free space of %1, where deleted files are").arg(partWords(part))
        return qsTr("all of %1 (%2)").arg(partWords(part)).arg(Theme.bytes(part.size))
    }

    // ---- a better tool for it ----------------------------------------------------------------
    // Once the drive is read, the tab that usually does better than the guide's search
    // ({tab, feature, partIndex, fix}, Plan.route), or null. The drive step asks which way
    // to go, the tab chosen first; the footer's button follows the choice.
    readonly property var route: driveResult !== null ? Plan.route(situation, driveResult.source, parts, part, boot) : null
    readonly property string routeTab: route !== null ? route.tab : ""
    // The recommended way is chosen first; the user's choice stays while the same tab is
    // offered (another part checked, say), and a different tab starts from it again.
    property bool takeRoute: true
    property string choiceFor: ""
    onRouteTabChanged: if (routeTab.length > 0 && routeTab !== choiceFor) {
        takeRoute = true
        choiceFor = routeTab
    }
    // The footer's button leaves the guide for the tab.
    readonly property bool leavesForRoute: step === 1 && route !== null && takeRoute

    // "Format this disk" goes to Repair only when the boot sector is damaged and there's a
    // fix: the partition it would open is checked first, as the Repair tab checks it.
    readonly property var bootTarget: situation === "format-prompt" && driveResult !== null && parts.length > 0
        ? (part !== null ? part : Plan.suggestedPart(situation, parts)) : null
    readonly property string bootKey: bootTarget !== null ? drivePath + "|" + bootTarget.start + ":" + bootTarget.size : ""
    // check_boot replies by bootKey: the state, null when it couldn't be read; undefined
    // while it's asked.
    property var bootChecks: ({})
    // While another part of the same drive is checked, the last answer stands, so the
    // question doesn't vanish and come back; Next waits for the new one (blocker).
    property var lastBoot: undefined
    readonly property var boot: bootKey.length === 0 ? undefined
        : bootChecks[bootKey] !== undefined ? bootChecks[bootKey] : lastBoot
    property bool bootAsking: false
    // What the check found when it offers no repair, said on the drive step so the check
    // step 1 promised is seen to have run. Empty while it runs or when Repair is offered.
    readonly property string bootFinding: {
        if (bootKey.length === 0 || route !== null)
            return ""
        const b = bootChecks[bootKey]
        if (b === undefined)
            return ""
        const where = partWords(bootTarget)
        if (b === null)
            return qsTr("Salvor couldn't check the start of %1, so the guide's search is the way on.").arg(where)
        const h = Repair.health(b)
        if (h === "")
            return qsTr("Salvor can't check the start of this kind of partition, so the guide's search is the way on.")
        if (h === "bad")
            return qsTr("The record at the start of %1 that tells the computer how to open it is damaged, and Repair has no fix it can make for it, so the guide's search is the way on.").arg(where)
        return qsTr("Salvor checked the record at the start of %1 that tells the computer how to open it, and it looks fine, so the damage is further in. The guide's search is the way on.").arg(where)
    }
    onBootKeyChanged: checkBoot()
    function checkBoot() {
        if (bootKey.length === 0 || bootChecks[bootKey] !== undefined || bootAsking || Engine.state !== Engine.Ready)
            return
        const key = bootKey
        const target = bootTarget
        bootAsking = true
        Engine.call("check_boot", { path: drivePath, partition: { start: target.start, size: target.size }, expert: AppSettings.expertMode }, (reply, error) => {
            const next = Object.assign({}, wizard.bootChecks)
            next[key] = error && error.code ? null : reply
            wizard.bootChecks = next
            if (key === wizard.bootKey)
                wizard.lastBoot = next[key]
            wizard.bootAsking = false
            // the part may have changed meanwhile
            wizard.checkBoot()
            wizard.devCheck()
        })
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

    // ---- where the search keeps its list ------------------------------------------------------
    // Salvor's cache (Searches.root()) unless that won't do, for instance because it's on
    // the drive being searched; then the person chooses a place. Nothing is saved for
    // them until they choose files at the end.
    property string searchPlace: ""
    // Bumped to look at the place again (free space changes).
    property int placeLook: 0
    function choosePlace(path: string): void {
        searchPlace = path
        placeLook = placeLook + 1
    }
    readonly property var placeInfo: placeLook >= 0 && drivePath.length > 0 ? Searches.placeInfo(searchPlace, drivePath) : null
    readonly property string placeProblem: placeInfo && placeInfo.problem ? placeInfo.problem : ""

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

    // The list of what the search found, once it has started.
    readonly property string catalogue: params !== null ? Desktop.joinPath(params.destination, "found.jsonl") : ""

    function startSearch() {
        refusal = ""
        placeLook = placeLook + 1
        if (blocker.length > 0) {
            refusal = blocker
            return
        }
        // Named after the drive, or an image file without its extension.
        const name = Plan.runFolderName(driveSource && driveSource.image ? driveName.replace(/\.[^.]{1,5}$/, "") : driveName, new Date())
        const folder = Searches.create(searchPlace, name, drivePath, driveName, driveSource || {})
        if (folder.length === 0) {
            refusal = qsTr("Salvor couldn't make a folder for the search in %1. Choose another place for it.")
                .arg(placeInfo ? placeInfo.folder : searchPlace)
            return
        }
        params = Plan.scanParams(drivePath, situation, part, wholeAnyway, formatIndexes, folder, mapCells,
                                 Plan.rebuilds(kinds))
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
        step = 3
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
        searchPlace = ""
        step = 0
    }

    // The choices so far, for the full interface's Deep scan tab.
    function carried() {
        return {
            partIndex: part !== null ? part.index : -1,
            space: scope.space,
            formats: kinds.length > 0 ? formatIndexes : null,
            rebuild: Plan.rebuilds(kinds),
            searchPlace: searchPlace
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
        function onJobRefused(path, message, kind, id, params) {
            // Refused as it was asked for (id 0, while starting), or by the engine later.
            if (kind !== "deep-scan" || path !== wizard.drivePath || !(wizard.starting || (id > 0 && id === wizard.jobId)))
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
            if (wizard.step === 3)
                wizard.step = 4
        }
        function onFormatsChanged() {
            wizard.devCheck()
        }
        function onStateChanged() {
            if (Engine.state === Engine.Ready && wizard.driveReading && wizard.drivePath.length > 0)
                Engine.openSource(wizard.drivePath)
            wizard.checkBoot()
        }
    }

    // Screenshot aid: SALVOR_DEV_GUIDE=<step>[:<situation>[:<kinds>]], with an image on the
    // command line as the drive, e.g. search:deleted:photos,video. SALVOR_DEV_DEEPSCAN_FOLDER
    // moves the search folders (SearchFolders) and SALVOR_DEV_DEEPSCAN_START=1 starts the
    // search.
    property bool devStarted: false
    function devStart(spec, path) {
        const bits = spec.split(":")
        const names = ["situation", "drive", "kinds", "search", "results"]
        if (bits.length > 1 && bits[1].length > 0)
            chooseSituation(bits[1])
        if (bits.length > 2 && bits[2].length > 0)
            kinds = bits[2].split(",")
        if (path.length > 0)
            chooseDrive(path)
        step = Math.max(0, Math.min(3, names.indexOf(bits[0])))
    }
    function devCheck() {
        // SALVOR_DEV_GUIDE_ROUTE=1: take the recommended tab once the drive is read.
        if (Desktop.devOption("guide_route") === "1" && route !== null && step === 1)
            leaveWanted(route.tab)
        if (Desktop.devOption("deepscan_start") === "1" && !devStarted && step === 3 && driveResult !== null
                && Engine.formats.length > 0 && blocker.length === 0) {
            devStarted = true
            startSearch()
        }
    }
}
