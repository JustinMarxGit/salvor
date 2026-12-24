pragma ComponentBehavior: Bound
// Deep scan (PhotoRec): what to scan, which file types and what happens to the files
// found; then the scan's progress, and what it found. The scan runs in the engine as a
// job, so it carries on while you look at other drives or tabs. By default it lists
// what it finds, and the person chooses what to save (found/FoundFilesView); PhotoRec's
// own way, saving every file as it's found, is the other choice.
import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import Salvor
import "../guide/guide.mjs" as Plan

ColumnLayout {
    id: deepScan
    property string path: ""
    // The open_source reply.
    property var result: null
    // The partition chosen on the map (its number in the table), or -1 for none.
    property int selectedIndex: -1
    // A feature chosen in search.
    property string highlight: ""
    signal select(int index)
    // Identify files on a scan's folder.
    signal identify(var paths)
    // Fix a video file, on a video (or none yet).
    signal fixVideo(string path)
    spacing: 18

    readonly property var source: result ? result.source : null
    readonly property int sectorSize: source && source.sector_size ? source.sector_size : 512

    // ---- the job for this drive ----------------------------------------------------------
    readonly property var job: {
        const jobs = Engine.jobs
        for (let i = jobs.length - 1; i >= 0; i--) {
            if (jobs[i].path === path && jobs[i].kind === "deep-scan")
                return jobs[i]
        }
        return null
    }
    // An earlier search of this drive whose list is being shown (Searches.latest()).
    property var pastSearch: null
    readonly property string view: job !== null ? (job.state === "finished" ? "finished" : "running")
                                                 : (pastSearch !== null ? "past" : "setup")
    property string refusal: ""
    // A job that listed what it found: the list.
    function catalogueOf(job) {
        const f = job && job.finished ? job.finished : {}
        return f.catalogue ? Desktop.joinPath(f.destination || job.params.destination, f.catalogue) : ""
    }

    Connections {
        target: Engine
        function onJobRefused(path, message, kind, id, params) {
            if (path === deepScan.path && kind === "deep-scan")
                deepScan.refusal = message
        }
    }
    onPathChanged: {
        refusal = ""
        pastSearch = null
        placeLook = placeLook + 1
    }

    // ---- what to scan --------------------------------------------------------------------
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
    readonly property var freeFilesystems: ["fat12", "fat16", "fat32", "exfat", "ntfs", "ext2", "ext3", "ext4"]
    readonly property bool freeAllowed: part !== null && freeFilesystems.indexOf(part.fs) >= 0
    property string space: "free"
    readonly property string spaceUsed: freeAllowed ? space : "whole"
    // Empty: from the partition's filesystem.
    property string fsChoice: ""
    readonly property string filesystem: fsChoice.length > 0 ? fsChoice
        : (part !== null && /^ext[234]$/.test(part.fs) ? "ext" : "other")
    property int paranoid: 1
    property bool keepCorrupted: false
    property bool lowmem: false
    // Rebuild fragmented files (deep_scan's rebuild): videos, photos and documents in
    // pieces, put back together after the scan, with working videos from the same app as
    // references.
    property bool rebuild: false
    property var references: []
    readonly property bool rebuildUsed: rebuild && listing
    readonly property real scanSize: part !== null ? part.size : (source ? source.size : 0)

    onPartChanged: {
        fsChoice = ""
        // Once the bindings that follow the partition have.
        Qt.callLater(checkTrim)
    }

    // ---- expert settings (Settings → Expert mode) -------------------------------------
    readonly property bool expert: AppSettings.expertMode
    // Part of the drive, in sectors, both ends included (PhotoRec's hidden A key).
    property bool regionOn: false
    property string regionFirst: ""
    property string regionLast: ""
    // Bytes; empty for PhotoRec to find them.
    property string blocksizeText: ""
    property string blockOffsetText: "0"
    property bool unformat: false
    // none, group or inode, and its number.
    property string extLimit: "none"
    property string extNumber: ""
    property bool leftover: false

    readonly property real driveSectors: source ? Math.floor(source.size / sectorSize) : 0
    readonly property bool fatPart: part !== null && /^fat(12|16|32)$/.test(part.fs)
    readonly property bool extPart: part !== null && /^ext[234]$/.test(part.fs)
    readonly property bool regionUsed: expert && regionOn && part === null
    readonly property bool blocksizeUsed: expert && blocksizeText.trim().length > 0
    readonly property bool unformatUsed: expert && unformat && fatPart
    readonly property bool extLimitUsed: expert && extPart && extLimit !== "none"
    readonly property bool leftoverUsed: expert && leftover && !listing
    function wholeNumber(text) {
        const t = String(text).trim()
        return /^[0-9]+$/.test(t) ? Number(t) : NaN
    }
    readonly property real blocksizeValue: wholeNumber(blocksizeText)
    readonly property bool blocksizeBad: blocksizeUsed && (isNaN(blocksizeValue) || blocksizeValue < sectorSize
        || blocksizeValue > 1048576 || (blocksizeValue & (blocksizeValue - 1)) !== 0)
    readonly property real blockOffsetValue: wholeNumber(blockOffsetText.trim().length > 0 ? blockOffsetText : "0")
    readonly property bool blockOffsetBad: blocksizeUsed && !blocksizeBad
        && (isNaN(blockOffsetValue) || blockOffsetValue >= blocksizeValue || blockOffsetValue % sectorSize !== 0)
    readonly property string expertProblem: {
        if (regionUsed) {
            const first = wholeNumber(regionFirst)
            const last = wholeNumber(regionLast)
            if (isNaN(first) || isNaN(last))
                return qsTr("Give the first and last sector of the part of the drive to scan.")
            if (last < first)
                return qsTr("The last sector of the part to scan comes before the first.")
            if (last >= driveSectors)
                return qsTr("The drive ends at sector %1: the part to scan can't go past it.").arg(Theme.grouped(driveSectors - 1))
        }
        if (blocksizeBad)
            return qsTr("The block size must be a power of two from %1 to 1048576 bytes, such as 4096.").arg(sectorSize)
        if (blockOffsetBad)
            return qsTr("Blocks can start at byte 0 to %1, in steps of %2.").arg(blocksizeValue - sectorSize).arg(sectorSize)
        if (extLimitUsed && isNaN(wholeNumber(extNumber)))
            return extLimit === "group" ? qsTr("Give the number of the block group to scan.")
                                        : qsTr("Give the number of the inode whose group to scan.")
        return ""
    }

    // ---- TRIM: is the free space blank? -------------------------------------------------
    // trim_check's answers, by drive and partition, while Salvor runs.
    property var trimChecks: ({})
    readonly property string trimKey: part !== null ? path + "@" + part.start : ""
    readonly property var trim: trimKey.length > 0 && trimChecks[trimKey] !== undefined ? trimChecks[trimKey] : null
    readonly property bool trimBlank: trim !== null && trim.free_known === true && trim.samples > 0
                                      && trim.blank === trim.samples
    function checkTrim() {
        const p = part
        if (p === null || freeFilesystems.indexOf(p.fs) < 0 || Engine.state !== Engine.Ready)
            return
        const key = path + "@" + p.start
        if (trimChecks[key] !== undefined)
            return
        const done = Object.assign({}, trimChecks)
        done[key] = null
        trimChecks = done
        Engine.call("trim_check", { path: path, partition: { start: p.start, size: p.size } }, (result, error) => {
            // A check that failed (no admin access yet) is tried again later.
            const checks = Object.assign({}, deepScan.trimChecks)
            if (error && error.code)
                delete checks[key]
            else
                checks[key] = result
            deepScan.trimChecks = checks
        })
    }
    Connections {
        target: Engine
        function onStateChanged() {
            Qt.callLater(deepScan.checkTrim)
        }
    }

    // ---- a scan that stopped and can carry on --------------------------------------------
    readonly property var stoppedScan: view === "setup" && placeLook >= 0 && path.length > 0 ? Searches.stopped(path, source || {}) : ({})
    readonly property bool canCarryOn: stoppedScan.folder !== undefined
    // Carries on a scan from where it stopped, with its first request; into destination
    // when the first folder filled up (a scan that saves every file).
    function carryOn(scan, destination) {
        refusal = ""
        const request = Object.assign({}, scan.request)
        request.path = deepScan.path
        request.resume_from = scan.folder
        request.destination = destination && destination.length > 0 ? destination : scan.folder
        request.map_cells = deepScan.mapCells
        if (!scan.listed) {
            const info = Desktop.folderInfo(request.destination, path)
            if (info.problem) {
                refusal = info.problem
                return false
            }
        }
        pastSearch = null
        if (job !== null && job.state === "finished")
            Engine.forgetJob(job.id)
        Searches.noteScan(request, source ? Theme.sourceName(source) : Desktop.fileName(path), source || {})
        Engine.startDeepScan(request)
        return true
    }
    function forgetStopped(scan) {
        Searches.forgetScan(scan.folder)
        placeLook = placeLook + 1
    }

    // Screenshot aids: SALVOR_DEV_DEEPSCAN_FOLDER sets the folder,
    // SALVOR_DEV_DEEPSCAN_REBUILD=1 ticks Files in pieces, and
    // SALVOR_DEV_DEEPSCAN_START=1 starts the scan as soon as it can.
    property bool devStarted: false
    Component.onCompleted: {
        if (Desktop.devOption("deepscan_folder").length > 0)
            folder = Desktop.devOption("deepscan_folder")
        if (Desktop.devOption("deepscan_rebuild") === "1")
            rebuild = true
    }
    onBlockerChanged: {
        if (Desktop.devOption("deepscan_start") === "1" && !devStarted && blocker.length === 0 && view === "setup" && result !== null) {
            devStarted = true
            start()
        }
    }

    // ---- what happens to the files ---------------------------------------------------------
    // list: a list of what it finds, to choose from (save: "list"); everything: every
    // file saved into a folder as it's found, PhotoRec's way.
    property string saveMode: "list"
    readonly property bool listing: saveMode === "list"
    // Where a listing search keeps its list: Salvor's cache unless that won't do.
    property string searchPlace: ""
    property int placeLook: 0
    readonly property var placeInfo: placeLook >= 0 && path.length > 0 ? Searches.placeInfo(searchPlace, path) : null
    readonly property string placeProblem: placeInfo && placeInfo.problem ? placeInfo.problem : ""
    // The newest earlier search of this drive with a list, offered in the setup.
    readonly property var lastSearch: view === "setup" && placeLook >= 0 && path.length > 0 ? Searches.latest(path, source || {}) : ({})

    // ---- where the files go ----------------------------------------------------------------
    property string folder: AppSettings.recoveryFolder
    // Bumped to look at the folder again (free space changes).
    property int folderLook: 0
    readonly property var folderInfo: folderLook >= 0 && folder.length > 0 ? Desktop.folderInfo(folder, path) : null
    readonly property string folderProblem: folderInfo && folderInfo.problem ? folderInfo.problem : ""

    readonly property string blocker: {
        if (Engine.state !== Engine.Ready)
            return qsTr("Salvor's engine isn't running.")
        if (Engine.formats.length === 0)
            return qsTr("Waiting for PhotoRec's list of file types.")
        if (types.count === 0)
            return qsTr("Choose at least one file type.")
        if (sigs.hasProblems)
            return qsTr("Fix the lines marked in your own signatures, or clear them.")
        if (expertProblem.length > 0)
            return expertProblem
        if (listing)
            return placeProblem
        if (folder.length === 0)
            return qsTr("Choose a folder for the recovered files.")
        if (folderProblem.length > 0)
            return folderProblem
        return ""
    }

    function partName(p) {
        const name = Theme.partitionName(deepScan.path, p.index)
        return name.length > 0 ? name : qsTr("Partition")
    }
    function partText(p) {
        const bits = [p.fs_name || p.fs]
        if (p.label)
            bits.push(p.label)
        bits.push(Theme.bytes(p.size))
        return bits.join(" · ")
    }
    // What a job scanned, in a few words.
    function scopeText(params) {
        if (!params || !params.partition)
            return qsTr("Whole drive")
        for (const p of deepScan.parts) {
            if (p.start === params.partition.start)
                return partName(p) + " · " + (p.fs_name || p.fs)
        }
        return qsTr("Partition at sector %1").arg(Theme.grouped(params.partition.start))
    }

    // Skip the guide: what it chose so far (GuidePage.carried()).
    function applyGuide(choices) {
        space = choices.space
        fsChoice = ""
        saveMode = "list"
        searchPlace = choices.searchPlace
        placeLook = placeLook + 1
        rebuild = choices.rebuild === true
        if (choices.formats !== null && choices.formats.length > 0) {
            const chosen = {}
            for (const i of choices.formats)
                chosen[i] = true
            types.chosen = chosen
        }
    }

    function start() {
        refusal = ""
        folderLook++
        placeLook = placeLook + 1
        if (blocker.length > 0)
            return
        let destination = folder
        if (listing) {
            const drive = source ? Theme.sourceName(source) : Desktop.fileName(path)
            const name = Plan.runFolderName(source && source.image ? drive.replace(/\.[^.]{1,5}$/, "") : drive, new Date())
            destination = Searches.create(searchPlace, name, path, drive, source || {})
            if (destination.length === 0) {
                refusal = qsTr("Salvor couldn't make a folder for the search in %1. Choose another place for its list.")
                    .arg(placeInfo ? placeInfo.folder : searchPlace)
                return
            }
        } else {
            AppSettings.recoveryFolder = folder
        }
        pastSearch = null
        const request = {
            path: deepScan.path,
            partition: part !== null ? { start: part.start, size: part.size } : null,
            destination: destination,
            save: saveMode,
            space: spaceUsed,
            filesystem: filesystem,
            paranoid: paranoid,
            keep_corrupted: keepCorrupted,
            lowmem: lowmem,
            formats: types.chosenIndexes(),
            map_cells: deepScan.mapCells
        }
        // Your own signatures are looked for whatever types are chosen.
        if (sigs.forScan.length > 0) {
            request.signatures = sigs.forScan
            const custom = Engine.formats.find(f => f.extension === "custom")
            if (custom !== undefined && request.formats.indexOf(custom.index) < 0)
                request.formats = request.formats.concat([custom.index]).sort((a, b) => a - b)
        }
        if (regionUsed) {
            const first = wholeNumber(regionFirst)
            request.region = { start: first, size: (wholeNumber(regionLast) - first + 1) * sectorSize }
        }
        if (blocksizeUsed) {
            request.blocksize = blocksizeValue
            request.block_offset = blockOffsetValue
        }
        if (extLimitUsed) {
            if (extLimit === "group")
                request.ext_group = wholeNumber(extNumber)
            else
                request.ext_inode = wholeNumber(extNumber)
        }
        if (rebuildUsed) {
            request.rebuild = true
            if (references.length > 0)
                request.references = references
        }
        if (unformatUsed || leftoverUsed) {
            request.expert = true
            request.unformat = unformatUsed
            request.leftover = leftoverUsed
        }
        Searches.noteScan(request, source ? Theme.sourceName(source) : Desktop.fileName(path), source || {})
        Engine.startDeepScan(request)
    }

    // ---- the sector map --------------------------------------------------------------------
    // 40 squares across, 12 down, as in the design.
    readonly property int mapCells: 480
    // Phases whose progress counts photos or pieces rather than bytes of the drive.
    function countsThings(phase) {
        return phase === "joining" || phase === "photos" || phase === "documents" || phase === "pdfs" || phase === "movies"
            || phase === "pngs" || phase === "sounds" || phase === "recordings" || phase === "archives" || phase === "databases"
            || phase === "7z"
    }
    // The bytes a job's map covers: the partition, or the whole drive.
    function jobSize(job) {
        if (!job)
            return 0
        // Following photos and joining count photos and pieces, not bytes.
        if (job.progress && job.progress.total > 0 && !countsThings(job.progress.phase))
            return job.progress.total
        if (job.params && job.params.partition)
            return job.params.partition.size
        return source ? source.size : 0
    }
    // How many parts have been read: the main pass reads front to back, and the passes
    // after it go back over what it left; finding the block size saves nothing.
    function mapScanned(job, count) {
        if (!job)
            return 0
        if (job.state === "finished" && job.finished && job.finished.result === "completed")
            return count
        const phases = job.phases || []
        if (phases.indexOf("bruteforce") >= 0 || phases.indexOf("keep_corrupted") >= 0 || phases.indexOf("rebuild") >= 0)
            return count
        const p = job.progress || {}
        if (p.phase === "main" && p.total > 0)
            return Math.min(count, Math.floor(p.done / p.total * count))
        return 0
    }
    function mapReading(job, count) {
        const p = job && job.state !== "finished" && job.progress ? job.progress : {}
        if (!(p.total > 0) || countsThings(p.phase))
            return -1
        return Math.min(count - 1, Math.floor(p.done / p.total * count))
    }

    // 18 min 04 s, 1 h 05 min, 42 s.
    function duration(seconds) {
        const s = Math.max(0, Math.round(seconds))
        if (s < 60)
            return qsTr("%1 s").arg(s)
        const m = Math.floor(s / 60)
        if (m < 60)
            return qsTr("%1 min %2 s").arg(m).arg(String(s % 60).padStart(2, "0"))
        return qsTr("%1 h %2 min").arg(Math.floor(m / 60)).arg(String(m % 60).padStart(2, "0"))
    }
    function timeLeft(seconds) {
        if (seconds === undefined || seconds === null)
            return "–"
        if (seconds < 60)
            return qsTr("under a minute")
        const m = Math.ceil(seconds / 60)
        if (m < 90)
            return qsTr("about %1 min").arg(m)
        return qsTr("about %1 h %2 min").arg(Math.floor(m / 60)).arg(String(m % 60).padStart(2, "0"))
    }
    function typeRows(types) {
        if (!types)
            return []
        return Object.keys(types).map(k => ({ extension: k, count: types[k] }))
            .sort((a, b) => b.count - a.count || a.extension.localeCompare(b.extension))
    }

    // Which section a feature from search lives in.
    readonly property string marked: {
        switch (highlight) {
        case "deep-scan.scope": case "deep-scan.free-or-whole": return "scope"
        case "deep-scan.ext-mode": return "filesystem"
        case "deep-scan.file-types": case "deep-scan.file-types-default": case "deep-scan.custom-signatures": return "types"
        case "deep-scan.paranoid": case "deep-scan.keep-corrupted": case "deep-scan.low-memory": return "options"
        case "deep-scan.region": case "deep-scan.block-size": case "deep-scan.fat-unformat":
        case "deep-scan.ext-group": case "deep-scan.leftover-data": return "expert"
        case "rebuild.start": case "rebuild.matroska": case "rebuild.jpeg": case "rebuild.zip": case "rebuild.pdf":
        case "rebuild.reference-files": return "rebuild"
        case "deep-scan.resume": return "resume"
        case "deep-scan.trim-check": return "scope"
        // In list mode the destination is hidden: the choice between the two shows.
        case "deep-scan.destination": return listing ? "save" : "destination"
        case "deep-scan.list-first": return "save"
        case "deep-scan.start": return "start"
        default: return ""
        }
    }

    // ---- pieces -----------------------------------------------------------------------------
    component Heading: Text {
        font.family: Theme.sans
        font.pixelSize: 15
        font.weight: Font.DemiBold
        color: Theme.text
        Accessible.role: Accessible.Heading
    }
    component Note: Text {
        Layout.fillWidth: true
        font.family: Theme.sans
        font.pixelSize: 13
        color: Theme.text2
        wrapMode: Text.Wrap
    }
    // A section of the setup, with an accent bar when search brought you to it.
    component Section: ColumnLayout {
        id: section
        property string name: ""
        property string title: ""
        default property alias content: body.data
        Layout.fillWidth: true
        spacing: 8
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Rectangle {
                visible: deepScan.marked === section.name
                implicitWidth: 3
                implicitHeight: 14
                color: Theme.accent
            }
            SectionLabel { text: section.title }
        }
        ColumnLayout {
            id: body
            Layout.fillWidth: true
            spacing: 8
        }
    }
    // One stat: a small caps label and a value.
    component Stat: ColumnLayout {
        id: stat
        property string label: ""
        property string value: ""
        Layout.fillWidth: true
        Layout.preferredWidth: 1
        spacing: 2
        SectionLabel {
            text: stat.label
            font.letterSpacing: 0.6
        }
        Text {
            Layout.fillWidth: true
            text: stat.value
            font.family: Theme.mono
            font.pixelSize: 15
            color: Theme.text
            elide: Text.ElideRight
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
    // Files by type: PhotoRec's extension, what it is, how many.
    component TypeTable: Rectangle {
        id: table
        property var rows: []
        property string countTitle: qsTr("Files")
        Layout.fillWidth: true
        implicitHeight: tableRows.implicitHeight + 2
        radius: 4
        color: Theme.field
        border.width: 1
        border.color: Theme.line
        clip: true
        readonly property int total: rows.reduce((n, r) => n + r.count, 0)

        ColumnLayout {
            id: tableRows
            x: 1
            y: 1
            width: table.width - 2
            spacing: 0

            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 32
                color: Theme.tableHead
                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 12
                    anchors.rightMargin: 12
                    spacing: 10
                    SectionLabel { Layout.preferredWidth: 60; text: qsTr("Type"); font.letterSpacing: 0.6 }
                    SectionLabel { Layout.fillWidth: true; text: qsTr("What it is"); font.letterSpacing: 0.6 }
                    SectionLabel { text: table.countTitle; font.letterSpacing: 0.6 }
                }
            }
            Text {
                Layout.fillWidth: true
                Layout.margins: 12
                visible: table.rows.length === 0
                text: qsTr("Nothing yet.")
                font.family: Theme.sans
                font.pixelSize: 13
                color: Theme.text2
            }
            Repeater {
                model: table.rows.slice(0, 40)
                delegate: Rectangle {
                    id: typeRow
                    required property var modelData
                    Layout.fillWidth: true
                    implicitHeight: 30
                    color: "transparent"
                    Rectangle {
                        anchors.top: parent.top
                        width: parent.width
                        height: 1
                        color: Theme.lineSoft
                    }
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 12
                        anchors.rightMargin: 12
                        spacing: 10
                        Text {
                            Layout.preferredWidth: 60
                            text: typeRow.modelData.extension
                            font.family: Theme.mono
                            font.pixelSize: 13
                            color: Theme.text
                            elide: Text.ElideRight
                        }
                        Text {
                            Layout.fillWidth: true
                            text: Theme.typeName(typeRow.modelData.extension)
                            font.family: Theme.sans
                            font.pixelSize: 13
                            color: Theme.text2
                            elide: Text.ElideRight
                        }
                        Text {
                            text: Theme.grouped(typeRow.modelData.count)
                            font.family: Theme.mono
                            font.pixelSize: 13
                            color: Theme.text
                        }
                    }
                }
            }
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 32
                visible: table.rows.length > 0
                color: "transparent"
                Rectangle {
                    anchors.top: parent.top
                    width: parent.width
                    height: 1
                    color: Theme.line
                }
                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 12
                    anchors.rightMargin: 12
                    Text {
                        Layout.fillWidth: true
                        text: table.rows.length > 40 ? qsTr("Total (%1 types)").arg(table.rows.length) : qsTr("Total")
                        font.family: Theme.sans
                        font.pixelSize: 13
                        font.weight: Font.DemiBold
                        color: Theme.text
                    }
                    Text {
                        text: Theme.grouped(table.total)
                        font.family: Theme.mono
                        font.pixelSize: 13
                        font.weight: Font.DemiBold
                        color: Theme.text
                    }
                }
            }
        }
    }

    // ---- title ------------------------------------------------------------------------------
    RowLayout {
        spacing: 10
        Text {
            text: qsTr("Deep scan")
            font.family: Theme.sans
            font.pixelSize: 18
            font.weight: Font.DemiBold
            color: Theme.text
            Accessible.role: Accessible.Heading
        }
        Tag { text: "PhotoRec" }
    }

    // =========================================================================================
    // Setup
    // =========================================================================================
    ColumnLayout {
        Layout.fillWidth: true
        Layout.maximumWidth: 900
        visible: deepScan.view === "setup"
        spacing: 22

        Note {
            Layout.topMargin: -12
            Layout.maximumWidth: 720
            text: qsTr("Reads every sector and finds files by what's inside them, even after a format or when the filesystem is damaged. It only reads the drive. The files get new names: the sector each started at.")
        }

        // A scan of this drive that stopped part-way, and can carry on from there.
        ColumnLayout {
            Layout.fillWidth: true
            Layout.maximumWidth: 720
            visible: deepScan.canCarryOn
            spacing: 6
            RowLayout {
                spacing: 8
                visible: deepScan.marked === "resume"
                Rectangle {
                    implicitWidth: 3
                    implicitHeight: 14
                    color: Theme.accent
                }
                SectionLabel { text: qsTr("Carry on") }
            }
            Callout {
                id: stoppedCallout
                Layout.fillWidth: true
                readonly property var scan: deepScan.stoppedScan
                readonly property bool full: scan.result === "no_space"
                tone: full ? "warn" : "info"
                title: scan.started
                    ? qsTr("The search of %1 stopped part-way").arg(scan.started.toLocaleString(Qt.locale(), "d MMM yyyy, HH:mm"))
                    : qsTr("A search of this drive stopped part-way")
                text: scan.listed
                    ? qsTr("PhotoRec noted where it stopped. Carry on from there with the same settings; the files it found stay in its list.")
                    : full ? qsTr("The folder it saved to, %1, filled up. Choose a folder with more room and it carries on from where it stopped, with the same settings.").arg(scan.folder || "")
                    : qsTr("Its files are in %1. Carry on from where it stopped, with the same settings, in that folder or another.").arg(scan.folder || "")
                SButton {
                    text: qsTr("Carry on")
                    visible: !stoppedCallout.full || stoppedCallout.scan.listed
                    enabled: Engine.state === Engine.Ready
                    onClicked: deepScan.carryOn(deepScan.stoppedScan, "")
                }
                SButton {
                    text: qsTr("Carry on in another folder…")
                    visible: !stoppedCallout.scan.listed
                    enabled: Engine.state === Engine.Ready
                    onClicked: {
                        carryDialog.scan = deepScan.stoppedScan
                        carryDialog.open()
                    }
                }
                SButton {
                    kind: "quiet"
                    text: qsTr("Show the files")
                    visible: stoppedCallout.scan.listed && deepScan.lastSearch.folder === stoppedCallout.scan.folder
                    onClicked: deepScan.pastSearch = deepScan.lastSearch
                }
                SButton {
                    kind: "quiet"
                    text: qsTr("Forget it")
                    onClicked: deepScan.forgetStopped(deepScan.stoppedScan)
                }
            }
        }

        // An earlier search of this drive, whose files can still be saved.
        Callout {
            Layout.fillWidth: true
            Layout.maximumWidth: 720
            visible: deepScan.lastSearch.catalogue !== undefined && deepScan.lastSearch.folder !== deepScan.stoppedScan.folder
            tone: "info"
            title: qsTr("This drive was searched on %1").arg(deepScan.lastSearch.started
                ? deepScan.lastSearch.started.toLocaleString(Qt.locale(), "d MMM yyyy, HH:mm") : "")
            text: deepScan.lastSearch.result === "completed" || deepScan.lastSearch.result === "stopped"
                ? (deepScan.lastSearch.files === 1 ? qsTr("It found 1 file. You can still choose files from it and save them.")
                   : qsTr("It found %1 files. You can still choose files from it and save them.").arg(Theme.grouped(deepScan.lastSearch.files)))
                : qsTr("Its list of files is still there. You can choose files from it and save them.")
            SButton {
                text: qsTr("Show the files")
                onClicked: deepScan.pastSearch = deepScan.lastSearch
            }
        }

        Section {
            name: "scope"
            title: qsTr("What to scan")
            Repeater {
                model: deepScan.parts
                delegate: Option {
                    required property var modelData
                    text: deepScan.partName(modelData)
                    detail: deepScan.partText(modelData)
                    current: deepScan.part !== null && deepScan.part.index === modelData.index && deepScan.part.start === modelData.start
                    onClicked: deepScan.select(modelData.index)
                }
            }
            Option {
                text: qsTr("Whole drive")
                detail: (deepScan.source ? Theme.bytes(deepScan.source.size) + " · " : "")
                        + qsTr("every sector, partitions and the gaps between them")
                current: deepScan.part === null
                onClicked: deepScan.select(-1)
            }
            Note {
                visible: deepScan.parts.length > 0
                text: qsTr("You can also pick a partition on the map above.")
                font.pixelSize: 12
                color: Theme.text3
            }

            RowLayout {
                Layout.topMargin: 6
                visible: deepScan.part !== null
                spacing: 14
                Text {
                    text: qsTr("Space")
                    font.family: Theme.sans
                    font.pixelSize: 14
                    color: Theme.text
                }
                SChoice {
                    enabled: deepScan.freeAllowed
                    opacity: enabled ? 1 : 0.5
                    options: [{ value: "free", label: qsTr("Free space only") },
                              { value: "whole", label: qsTr("Whole partition") }]
                    value: deepScan.spaceUsed
                    onPicked: value => deepScan.space = value
                }
            }
            Note {
                visible: deepScan.part !== null
                text: !deepScan.freeAllowed
                    ? qsTr("Free space only needs a filesystem Salvor can read (FAT, exFAT, NTFS or ext2/3/4), so the whole partition is scanned.")
                    : deepScan.spaceUsed === "free"
                        ? qsTr("Only the space the filesystem says is unused: where deleted files were. Faster, and it doesn't bring back files that are still there.")
                        : qsTr("Every sector of the partition, used or not: for a partition that was formatted or whose filesystem is damaged.")
            }
            Callout {
                Layout.fillWidth: true
                Layout.topMargin: 4
                visible: deepScan.trimBlank
                tone: "warn"
                title: qsTr("The free space here is blank")
                text: deepScan.source && deepScan.source.trim === true
                    ? qsTr("Salvor read %1 places in the free space, where deleted files would be, and every one was empty. This drive erases deleted files (TRIM), so they're most likely gone for good: look for other copies first, in backups, cloud storage, phones or email. A scan can still find files that weren't deleted.").arg(deepScan.trim ? deepScan.trim.samples : 0)
                    : qsTr("Salvor read %1 places in the free space, where deleted files would be, and every one was empty. The drive may have erased deleted files (SSDs and memory cards often do), or that space was never used. A free-space scan will most likely find nothing; the whole partition can still have files that weren't deleted.").arg(deepScan.trim ? deepScan.trim.samples : 0)
            }
        }

        Section {
            name: "filesystem"
            title: qsTr("Filesystem")
            RowLayout {
                spacing: 14
                SChoice {
                    options: [{ value: "ext", label: "ext2 / ext3 / ext4" }, { value: "other", label: qsTr("Any other") }]
                    value: deepScan.filesystem
                    onPicked: value => deepScan.fsChoice = value
                }
                Text {
                    Layout.fillWidth: true
                    text: deepScan.fsChoice.length > 0 ? ""
                        : deepScan.part !== null ? qsTr("Chosen from the partition's filesystem") : qsTr("For a whole drive, usually Any other")
                    font.family: Theme.sans
                    font.pixelSize: 12
                    color: Theme.text3
                }
            }
            Note {
                text: qsTr("For ext2/3/4, PhotoRec skips the blocks the filesystem keeps for its own bookkeeping, so files come back in one piece more often.")
            }
        }

        Section {
            name: "types"
            title: qsTr("File types")
            DeepScanTypes {
                id: types
                Layout.fillWidth: true
                formats: Engine.formats
                categories: Engine.formatCategories
            }
            Rectangle {
                Layout.fillWidth: true
                Layout.topMargin: 6
                implicitHeight: 1
                color: Theme.lineSoft
            }
            DeepScanSignatures {
                id: sigs
                Layout.fillWidth: true
                // Open when search brought you here, or a line needs fixing.
                open: deepScan.highlight === "deep-scan.custom-signatures" || hasProblems
            }
        }

        Section {
            name: "options"
            title: qsTr("Checks")
            SChoice {
                options: [{ value: "1", label: qsTr("Check files") },
                          { value: "2", label: qsTr("Check, and rebuild fragments") },
                          { value: "0", label: qsTr("Don't check") }]
                value: String(deepScan.paranoid)
                onPicked: value => deepScan.paranoid = Number(value)
            }
            Note {
                text: deepScan.paranoid === 1 ? qsTr("Each file is checked as it's found, and files that are clearly broken are left out. PhotoRec calls this Paranoid.")
                    : deepScan.paranoid === 2 ? qsTr("Also tries to put fragmented files (mostly photos) back together, a block at a time. Much slower; PhotoRec calls this brute force.")
                    : qsTr("Every file found is kept, broken or not. Faster, with more files that won't open.")
            }
            SCheck {
                Layout.topMargin: 4
                text: qsTr("Keep partly recovered files")
                description: qsTr("Files that fail the checks are kept too, with names starting with b. Worth it when part of a file is better than none.")
                checked: deepScan.keepCorrupted
                onToggled: deepScan.keepCorrupted = checked
            }
            RowLayout {
                visible: AppSettings.expertMode
                spacing: 10
                SCheck {
                    text: qsTr("Use less memory")
                    description: qsTr("For very large drives on a computer short of memory. Slower.")
                    checked: deepScan.lowmem
                    onToggled: deepScan.lowmem = checked
                }
                Tag {
                    Layout.alignment: Qt.AlignTop
                    text: qsTr("Expert")
                }
            }
        }

        Section {
            name: "rebuild"
            title: qsTr("Files in pieces")
            SCheck {
                text: qsTr("Rebuild videos, photos, documents and sound found in pieces")
                description: deepScan.listing
                    ? qsTr("A file deleted from a busy drive or a card that was filled again is often in pieces, and other tools recover only the first. After the scan, Salvor reads the space again and puts back together the types chosen above: MKV and WebM videos, joined only where the video's own checksums prove the pieces belong together; JPEG photos, joined where the rows of the picture meet as smoothly as the photo's own rows do; Word, Excel, PowerPoint, OpenDocument and other ZIP-based documents, joined only where the checksum each part keeps proves it; PDFs, each part put where the PDF's own table says, joined where the part across the break reads right, with any part that can't be found left blank so the rest still opens; MP4, MOV and AVI videos, each frame put where the video's own index says; PNG pictures and Ogg and FLAC sound, joined only where their own checksums prove it; and MP3s, joined where their frames follow on, then checked against the file's own checksum once it is whole. The search takes about twice as long.")
                    : qsTr("Needs List them, then choose, below.")
                enabled: deepScan.listing
                checked: deepScan.rebuildUsed
                onToggled: deepScan.rebuild = checked
            }
            ColumnLayout {
                Layout.fillWidth: true
                Layout.leftMargin: 28
                visible: deepScan.rebuildUsed
                spacing: 6
                Note {
                    text: qsTr("Working videos from the same app or camera help, if you have any. One made with the same settings lends its header to a video whose own is gone, and pieces that turn out to be copies of it are left out.")
                    font.pixelSize: 12
                }
                Repeater {
                    model: deepScan.references
                    delegate: RowLayout {
                        id: reference
                        required property string modelData
                        required property int index
                        Layout.fillWidth: true
                        spacing: 8
                        Text {
                            Layout.fillWidth: true
                            text: reference.modelData
                            font.family: Theme.mono
                            font.pixelSize: 12
                            color: Theme.text
                            elide: Text.ElideMiddle
                        }
                        SButton {
                            kind: "quiet"
                            text: qsTr("Remove")
                            Accessible.name: qsTr("Remove %1").arg(Desktop.fileName(reference.modelData))
                            onClicked: deepScan.references = deepScan.references.filter((r, i) => i !== reference.index)
                        }
                    }
                }
                SButton {
                    text: qsTr("Add working videos…")
                    onClicked: referencesDialog.open()
                }
            }
            RowLayout {
                Layout.fillWidth: true
                Layout.topMargin: 4
                spacing: 10
                Note {
                    text: qsTr("Already have a video that won't play, or can't be skipped through? Salvor can fix MKV, WebM, MP4 and MOV videos without a scan.")
                    font.pixelSize: 12
                }
                SButton {
                    id: fixVideoButton
                    text: qsTr("Fix a video file…")
                    onClicked: deepScan.fixVideo("")
                }
            }
            FileDialog {
                id: referencesDialog
                title: qsTr("Choose working videos from the same app or camera")
                fileMode: FileDialog.OpenFiles
                nameFilters: [qsTr("MKV and WebM videos (*.mkv *.webm *.MKV *.WEBM)"), qsTr("All files (*)")]
                onAccepted: {
                    const added = selectedFiles.map(url => Desktop.localPath(url)).filter(p => deepScan.references.indexOf(p) < 0)
                    deepScan.references = deepScan.references.concat(added).slice(0, 64)
                }
            }
        }

        Section {
            name: "expert"
            visible: deepScan.expert
            title: qsTr("Expert")
            Note {
                text: qsTr("PhotoRec's expert choices. Left as they are, PhotoRec decides.")
                font.pixelSize: 12
                color: Theme.text3
            }

            // Part of the drive.
            SCheck {
                text: qsTr("Scan only part of the drive")
                description: deepScan.part === null
                    ? qsTr("From one sector to another, both included, as if it were a partition. For a partition the table no longer shows.")
                    : qsTr("Choose Whole drive above to mark out part of it.")
                enabled: deepScan.part === null
                checked: deepScan.regionOn && deepScan.part === null
                onToggled: deepScan.regionOn = checked
            }
            RowLayout {
                Layout.leftMargin: 26
                visible: deepScan.regionUsed
                spacing: 8
                Text { text: qsTr("Sectors"); font.family: Theme.sans; font.pixelSize: 13; color: Theme.text2 }
                SField {
                    mono: true
                    implicitWidth: 150
                    placeholderText: qsTr("First sector")
                    text: deepScan.regionFirst
                    onTextEdited: deepScan.regionFirst = text
                    wrong: text.length > 0 && isNaN(deepScan.wholeNumber(text))
                }
                Text { text: "–"; font.family: Theme.mono; font.pixelSize: 13; color: Theme.text2 }
                SField {
                    mono: true
                    implicitWidth: 150
                    placeholderText: qsTr("Last sector")
                    text: deepScan.regionLast
                    onTextEdited: deepScan.regionLast = text
                    wrong: text.length > 0 && isNaN(deepScan.wholeNumber(text))
                }
                Text {
                    text: {
                        const first = deepScan.wholeNumber(deepScan.regionFirst)
                        const last = deepScan.wholeNumber(deepScan.regionLast)
                        return !isNaN(first) && !isNaN(last) && last >= first
                            ? Theme.bytes((last - first + 1) * deepScan.sectorSize)
                            : qsTr("of %1").arg(Theme.grouped(deepScan.driveSectors))
                    }
                    font.family: Theme.mono
                    font.pixelSize: 12
                    color: Theme.text3
                }
            }

            // Block size and offset.
            RowLayout {
                Layout.topMargin: 6
                spacing: 8
                Text { text: qsTr("Block size"); font.family: Theme.sans; font.pixelSize: 14; color: Theme.text }
                SField {
                    mono: true
                    implicitWidth: 190
                    placeholderText: qsTr("found by PhotoRec")
                    text: deepScan.blocksizeText
                    onTextEdited: deepScan.blocksizeText = text
                    wrong: deepScan.blocksizeBad
                }
                Text { text: qsTr("bytes, starting at byte"); font.family: Theme.sans; font.pixelSize: 13; color: Theme.text2; visible: deepScan.blocksizeUsed }
                SField {
                    visible: deepScan.blocksizeUsed
                    mono: true
                    implicitWidth: 100
                    text: deepScan.blockOffsetText
                    onTextEdited: deepScan.blockOffsetText = text
                    wrong: deepScan.blockOffsetBad
                }
            }
            Note {
                text: qsTr("PhotoRec looks for the start of a file only at the start of a block. It works out the filesystem's block size by itself; give it here when that went wrong, e.g. 4096 for most NTFS and ext4.")
                font.pixelSize: 12
                color: Theme.text3
            }

            // FAT unformat.
            SCheck {
                Layout.topMargin: 6
                visible: deepScan.fatPart
                text: qsTr("Try to unformat FAT first")
                description: qsTr("Before the main pass, looks for the folders of a FAT partition that was formatted (quick format), to bring files back whole and in their folders.")
                checked: deepScan.unformat
                onToggled: deepScan.unformat = checked
            }

            // One ext block group.
            ColumnLayout {
                Layout.topMargin: 6
                visible: deepScan.extPart
                spacing: 6
                RowLayout {
                    spacing: 10
                    Text { text: qsTr("ext2/3/4"); font.family: Theme.sans; font.pixelSize: 14; color: Theme.text }
                    SChoice {
                        options: [{ value: "none", label: qsTr("Every block group") },
                                  { value: "group", label: qsTr("One block group") },
                                  { value: "inode", label: qsTr("An inode's group") }]
                        value: deepScan.extLimit
                        onPicked: value => deepScan.extLimit = value
                    }
                    SField {
                        visible: deepScan.extLimit !== "none"
                        mono: true
                        implicitWidth: 120
                        placeholderText: deepScan.extLimit === "group" ? qsTr("Group") : qsTr("Inode")
                        text: deepScan.extNumber
                        onTextEdited: deepScan.extNumber = text
                        wrong: text.length > 0 && isNaN(deepScan.wholeNumber(text))
                    }
                }
                Note {
                    text: qsTr("Scans just the block group where a file lived (debugfs or the log tells you its inode), much faster than the whole partition.")
                    font.pixelSize: 12
                    color: Theme.text3
                }
            }

            // Leftover data.
            SCheck {
                Layout.topMargin: 6
                text: qsTr("Keep what no file claimed")
                description: deepScan.listing
                    ? qsTr("Needs Save every file, below.")
                    : qsTr("Once the scan finishes, the data no recovered file took is saved as image_remaining.dd, for other tools to look through.")
                enabled: !deepScan.listing
                checked: deepScan.leftover && !deepScan.listing
                onToggled: deepScan.leftover = checked
            }
        }

        Section {
            name: "save"
            title: qsTr("What happens to the files")
            Option {
                text: qsTr("List them, then choose")
                detail: qsTr("See everything it finds, then save the files you want, under names you choose")
                current: deepScan.saveMode === "list"
                onClicked: deepScan.saveMode = "list"
            }
            Option {
                text: qsTr("Save every file")
                detail: qsTr("PhotoRec's way: every file it finds goes into a folder you choose first")
                current: deepScan.saveMode === "everything"
                onClicked: deepScan.saveMode = "everything"
            }
            Note {
                visible: deepScan.listing && deepScan.placeProblem.length === 0 && deepScan.placeInfo !== null
                text: qsTr("While it searches, Salvor keeps its list in %1, and nothing is copied off the drive until you choose. Each file it finds is checked there first, then removed.")
                    .arg(deepScan.placeInfo ? deepScan.placeInfo.folder : "")
                font.pixelSize: 12
                color: Theme.text3
            }
            Callout {
                Layout.fillWidth: true
                visible: deepScan.listing && deepScan.placeProblem.length > 0
                tone: "warn"
                title: qsTr("Salvor needs a place on another drive for its list")
                text: deepScan.placeProblem
                SButton {
                    text: qsTr("Choose a place…")
                    onClicked: placeDialog.open()
                }
            }
        }

        Section {
            name: "destination"
            visible: !deepScan.listing
            title: qsTr("Save recovered files to")
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 34
                    radius: 4
                    color: Theme.field
                    border.width: 1
                    border.color: deepScan.folderProblem.length > 0 ? Theme.warn : Theme.inputLine
                    Text {
                        anchors.fill: parent
                        anchors.leftMargin: 10
                        anchors.rightMargin: 10
                        verticalAlignment: Text.AlignVCenter
                        text: deepScan.folder.length > 0 ? deepScan.folder : qsTr("No folder chosen")
                        font.family: deepScan.folder.length > 0 ? Theme.mono : Theme.sans
                        font.pixelSize: 13
                        color: deepScan.folder.length > 0 ? Theme.text : Theme.text3
                        elide: Text.ElideMiddle
                    }
                }
                SButton {
                    text: qsTr("Choose folder…")
                    onClicked: folderDialog.open()
                }
            }
            RowLayout {
                visible: deepScan.folderInfo !== null
                spacing: 8
                Led {
                    Layout.alignment: Qt.AlignVCenter
                    color: deepScan.folderProblem.length > 0 ? Theme.warn : Theme.ok
                    glow: false
                }
                Text {
                    Layout.fillWidth: true
                    text: {
                        const info = deepScan.folderInfo
                        if (!info)
                            return ""
                        if (deepScan.folderProblem.length > 0)
                            return deepScan.folderProblem
                        const name = info.volume ? info.volume + " · " : ""
                        return name + qsTr("%1 free").arg(Theme.bytes(info.free))
                    }
                    font.family: Theme.sans
                    font.pixelSize: 13
                    color: deepScan.folderProblem.length > 0 ? Theme.text : Theme.text2
                    wrapMode: Text.Wrap
                }
            }
            Note {
                visible: deepScan.folderInfo !== null && deepScan.folderProblem.length === 0 && deepScan.folderInfo.free < deepScan.scanSize
                text: qsTr("There's less room there than the %1 being scanned. If the folder fills up, the scan stops and keeps what it found.").arg(Theme.bytes(deepScan.scanSize))
            }
            Note {
                text: qsTr("Salvor makes recup_dir.1, recup_dir.2 and so on inside it, 500 files to a folder, with PhotoRec's log and report beside them.")
                font.pixelSize: 12
                color: Theme.text3
            }
        }

        Callout {
            Layout.fillWidth: true
            visible: deepScan.refusal.length > 0
            tone: "warn"
            title: qsTr("The scan didn't start")
            text: deepScan.refusal
        }

        RowLayout {
            spacing: 14
            Rectangle {
                visible: deepScan.marked === "start"
                implicitWidth: 3
                implicitHeight: 30
                color: Theme.accent
            }
            SButton {
                text: qsTr("Start deep scan")
                font.pixelSize: 14
                font.weight: Font.Medium
                enabled: deepScan.blocker.length === 0
                onClicked: deepScan.start()
            }
            Text {
                Layout.fillWidth: true
                text: deepScan.blocker.length > 0 ? deepScan.blocker
                    : qsTr("Scans %1 of %2. It keeps running while you look at other drives.")
                        .arg(Theme.bytes(deepScan.scanSize)).arg(deepScan.part !== null ? deepScan.partName(deepScan.part) : qsTr("the whole drive"))
                font.family: Theme.sans
                font.pixelSize: 13
                color: Theme.text2
                wrapMode: Text.Wrap
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.topMargin: 10
            spacing: 10
            visible: coming.features.length > 0
            SectionLabel { text: qsTr("Coming to this tab") }
            ComingTab {
                id: coming
                Layout.fillWidth: true
                intro: false
                onlyPlanned: true
                tab: Theme.tab("deep-scan")
                highlight: deepScan.highlight
            }
        }
    }

    FolderDialog {
        id: placeDialog
        title: qsTr("Where can Salvor keep its list while it searches?")
        currentFolder: Desktop.fileUrl(deepScan.searchPlace.length > 0 ? deepScan.searchPlace : Desktop.homeFolder())
        onAccepted: {
            deepScan.searchPlace = Desktop.localPath(selectedFolder)
            deepScan.placeLook = deepScan.placeLook + 1
        }
    }

    FolderDialog {
        id: carryDialog
        property var scan: ({})
        title: qsTr("Where should the scan carry on saving files?")
        currentFolder: Desktop.fileUrl(Desktop.homeFolder())
        onAccepted: deepScan.carryOn(scan, Desktop.localPath(selectedFolder))
    }

    FolderDialog {
        id: folderDialog
        title: qsTr("Where should the recovered files go?")
        currentFolder: Desktop.fileUrl(deepScan.folder.length > 0 ? deepScan.folder : Desktop.homeFolder())
        onAccepted: {
            deepScan.folder = Desktop.localPath(selectedFolder)
            deepScan.folderLook++
        }
    }

    // =========================================================================================
    // Running
    // =========================================================================================
    GridLayout {
        id: runningView
        Layout.fillWidth: true
        visible: deepScan.view === "running"
        columns: deepScan.width > 1000 ? 2 : 1
        columnSpacing: 28
        rowSpacing: 24

        ColumnLayout {
            id: running
            Layout.alignment: Qt.AlignTop
            Layout.fillWidth: true
            spacing: 14
            readonly property var progress: deepScan.job && deepScan.job.progress ? deepScan.job.progress : ({})
            readonly property var params: deepScan.job ? deepScan.job.params : ({})
            readonly property real percent: progress.total > 0 ? Math.min(100, progress.done / progress.total * 100) : 0
            readonly property string phase: progress.phase || ""

            Note {
                Layout.topMargin: -8
                text: {
                    const p = running.params
                    const bits = [deepScan.scopeText(p)]
                    bits.push(p.space === "free" ? qsTr("free space only") : (p.partition ? qsTr("whole partition") : ""))
                    bits.push(p.formats ? qsTr("%1 file types").arg(p.formats.length) : "")
                    bits.push(p.paranoid === 2 ? qsTr("checks and brute force") : (p.paranoid === 1 ? qsTr("checks on") : qsTr("no checks")))
                    if (p.region)
                        bits.push(qsTr("from sector %1, %2").arg(Theme.grouped(p.region.start)).arg(Theme.bytes(p.region.size)))
                    if (p.blocksize)
                        bits.push(qsTr("%1-byte blocks").arg(p.blocksize))
                    if (p.ext_group !== undefined)
                        bits.push(qsTr("block group %1").arg(p.ext_group))
                    if (p.ext_inode !== undefined)
                        bits.push(qsTr("inode %1's group").arg(p.ext_inode))
                    if (p.resume_from)
                        bits.push(qsTr("carrying on"))
                    return bits.filter(b => b.length > 0).join(" · ")
                }
            }

            // The passes, in order.
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                Repeater {
                    model: [
                        { id: "blocksize", title: qsTr("Block size"), wanted: true },
                        { id: "main", title: qsTr("Main pass"), wanted: true },
                        { id: "bruteforce", title: qsTr("Brute force"), wanted: running.params.paranoid === 2 },
                        { id: "keep_corrupted", title: qsTr("Partly recovered"), wanted: running.params.keep_corrupted === true },
                        { id: "rebuild", title: qsTr("Files in pieces"), wanted: running.params.rebuild === true }
                    ]
                    delegate: Rectangle {
                        id: step
                        required property var modelData
                        required property int index
                        // Rebuilding reads the space, follows the photos, documents, PDFs,
                        // MP4/AVI videos, PNG pictures, sound files, recordings, gzip files,
                        // databases and 7z archives and joins the pieces: one step.
                        readonly property bool current: running.phase === modelData.id
                            || (modelData.id === "rebuild"
                                && ["joining", "photos", "documents", "pdfs", "movies", "pngs", "sounds", "recordings", "archives", "databases", "7z"].indexOf(running.phase) >= 0)
                        readonly property bool seen: deepScan.job !== null && deepScan.job.phases.indexOf(modelData.id) >= 0
                        readonly property string label: current ? (deepScan.job.state === "stopping" ? qsTr("Stopping…") : qsTr("Running"))
                            : seen ? qsTr("Done")
                            : !modelData.wanted ? qsTr("Off")
                            : modelData.id === "blocksize" && running.phase.length > 0 ? qsTr("Not needed")
                            : qsTr("Waiting")
                        Layout.fillWidth: true
                        Layout.preferredWidth: 1
                        implicitHeight: stepText.implicitHeight + 16
                        radius: 4
                        color: current ? Theme.warnWash : "transparent"
                        border.width: 1
                        border.color: current ? Theme.warn : Theme.line
                        ColumnLayout {
                            id: stepText
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            anchors.leftMargin: 10
                            anchors.rightMargin: 10
                            spacing: 2
                            SectionLabel {
                                Layout.fillWidth: true
                                text: (step.index + 1) + " · " + step.modelData.title
                                color: step.current ? Theme.text : Theme.text3
                                elide: Text.ElideRight
                            }
                            RowLayout {
                                spacing: 6
                                Led {
                                    visible: step.current || step.seen
                                    color: step.current ? Theme.warn : Theme.ok
                                    glow: false
                                    implicitWidth: 7
                                    implicitHeight: 7
                                }
                                Text {
                                    text: step.label
                                    font.family: Theme.sans
                                    font.pixelSize: 13
                                    color: step.current || step.seen ? Theme.text : Theme.text2
                                }
                            }
                        }
                    }
                }
            }

            RowLayout {
                Layout.topMargin: 4
                spacing: 16
                Text {
                    text: deepScan.job && deepScan.job.state === "starting" ? "–" : Math.floor(running.percent) + "%"
                    font.family: Theme.mono
                    font.pixelSize: 44
                    font.weight: Font.Medium
                    color: Theme.text
                }
                Text {
                    Layout.alignment: Qt.AlignBottom
                    Layout.bottomMargin: 6
                    Layout.fillWidth: true
                    text: running.phase === "joining" && running.progress.total > 0
                        ? qsTr("joining pieces: %1 of %2").arg(Theme.grouped(running.progress.done)).arg(Theme.grouped(running.progress.total))
                        : running.phase === "photos" && running.progress.total > 0
                        ? qsTr("following photos: %1 of %2").arg(Theme.grouped(running.progress.done)).arg(Theme.grouped(running.progress.total))
                        : running.phase === "documents" && running.progress.total > 0
                        ? qsTr("following documents: %1 of %2").arg(Theme.grouped(running.progress.done)).arg(Theme.grouped(running.progress.total))
                        : running.phase === "pdfs" && running.progress.total > 0
                        ? qsTr("following PDFs: %1 of %2").arg(Theme.grouped(running.progress.done)).arg(Theme.grouped(running.progress.total))
                        : running.phase === "movies" && running.progress.total > 0
                        ? qsTr("following videos: %1 of %2").arg(Theme.grouped(running.progress.done)).arg(Theme.grouped(running.progress.total))
                        : running.phase === "pngs" && running.progress.total > 0
                        ? qsTr("following PNG pictures: %1 of %2").arg(Theme.grouped(running.progress.done)).arg(Theme.grouped(running.progress.total))
                        : running.phase === "sounds" && running.progress.total > 0
                        ? qsTr("following sound files: %1 of %2").arg(Theme.grouped(running.progress.done)).arg(Theme.grouped(running.progress.total))
                        : running.phase === "recordings" && running.progress.total > 0
                        ? qsTr("following recordings: %1 of %2").arg(Theme.grouped(running.progress.done)).arg(Theme.grouped(running.progress.total))
                        : running.phase === "archives" && running.progress.total > 0
                        ? qsTr("following gzip files: %1 of %2").arg(Theme.grouped(running.progress.done)).arg(Theme.grouped(running.progress.total))
                        : running.phase === "databases" && running.progress.total > 0
                        ? qsTr("following databases: %1 of %2").arg(Theme.grouped(running.progress.done)).arg(Theme.grouped(running.progress.total))
                        : running.phase === "7z" && running.progress.total > 0
                        ? qsTr("following 7z archives: %1 of %2").arg(Theme.grouped(running.progress.done)).arg(Theme.grouped(running.progress.total))
                        : running.phase === "rebuild" && running.progress.total > 0
                        ? qsTr("reading for pieces: %1 of %2").arg(Theme.bytes(running.progress.done)).arg(Theme.bytes(running.progress.total))
                        : running.progress.total > 0
                        ? qsTr("sector %1 of %2").arg(Theme.grouped(running.progress.done / deepScan.sectorSize))
                              .arg(Theme.grouped(running.progress.total / deepScan.sectorSize))
                        : (deepScan.job && deepScan.job.state === "starting" ? qsTr("Starting PhotoRec…") : qsTr("Opening the drive…"))
                    font.family: Theme.mono
                    font.pixelSize: 13
                    color: Theme.text2
                    elide: Text.ElideRight
                }
            }
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 8
                radius: 2
                color: Theme.hover
                Accessible.role: Accessible.ProgressBar
                Accessible.name: qsTr("Scan progress")
                Accessible.description: Math.floor(running.percent) + "%"
                Rectangle {
                    width: parent.width * running.percent / 100
                    height: parent.height
                    radius: 2
                    color: Theme.accent
                }
            }

            RowLayout {
                Layout.fillWidth: true
                Layout.topMargin: 4
                spacing: 12
                Stat { label: qsTr("Elapsed"); value: running.progress.elapsed !== undefined ? deepScan.duration(running.progress.elapsed) : "–" }
                Stat { label: qsTr("Time left"); value: running.phase === "bruteforce" ? qsTr("can't tell") : deepScan.timeLeft(running.progress.eta) }
                Stat {
                    label: running.phase === "blocksize" ? qsTr("Headers seen") : qsTr("Files found")
                    value: running.progress.files !== undefined ? Theme.grouped(running.progress.files) : "–"
                }
            }
            Note {
                visible: running.phase === "blocksize"
                text: qsTr("First PhotoRec reads the start of the scan to learn the filesystem's block size. It saves nothing in this pass; the main pass starts again from the beginning.")
            }
            Note {
                visible: running.phase === "bruteforce"
                text: qsTr("Brute force tries the blocks after each damaged file one at a time, so the position moves back and forth.")
            }
            Note {
                visible: ["rebuild", "joining", "photos", "documents", "pdfs", "movies", "pngs", "sounds", "recordings", "archives", "databases", "7z"].indexOf(running.phase) >= 0
                text: running.phase === "rebuild"
                    ? qsTr("PhotoRec has finished. Salvor is reading the same space again for every piece of a video, photo, document, picture, sound file, recording, gzip file or database of the types chosen, wherever it lies.")
                    : running.phase === "photos"
                    ? qsTr("Following each photo from its start for as long as its data runs on, to see where it breaks off.")
                    : running.phase === "documents"
                    ? qsTr("Following each document from its start, part by part: each part is checked against the checksum the document keeps for it, and where one breaks off, the piece that carries it on is the one that checks out.")
                    : running.phase === "pdfs"
                    ? qsTr("Following each PDF with its own table of where every part starts: where the file breaks off, the piece that carries it on is the one the part across the break reads right in, packed parts checked to their checksum. A part that can't be found is left blank, so the rest still open.")
                    : running.phase === "movies"
                    ? qsTr("Following each MP4, MOV and AVI video with its own index of where every frame is: where the video breaks off, the piece that carries it on is the one its next frames check out in. Frames that can't be found are left blank, so the rest still play.")
                    : running.phase === "pngs"
                    ? qsTr("Following each PNG picture part by part: each part carries a checksum, so where a picture breaks off, the piece that carries it on is the one whose next part checks out.")
                    : running.phase === "sounds"
                    ? qsTr("Following each Ogg, FLAC and MP3 file frame by frame: where one breaks off, the piece that carries it on is the one whose next frame is the one due there and checks out.")
                    : running.phase === "archives"
                    ? qsTr("Following each gzip file from its start, unpacking as it goes: where one breaks off, the piece that carries it on is the one whose data unpacks into the file's XML carrying on correctly, and the checksum at its end must then prove every join.")
                    : running.phase === "7z"
                    ? qsTr("Following each 7z archive from its start, unpacking as it goes, with the list of what's in it from its end: where one breaks off, the piece that carries it on is the one whose data unpacks without error up to the next point the archive marks off, and the checksum of every file in it must then prove the joins. Parts that can't be found are left blank.")
                    : running.phase === "databases"
                    ? qsTr("Following each SQLite database page by page from its start: each page must be what the page that points to it says, such as rows numbered between two others or the rest of a long row. Where one isn't, the piece that carries the database on is looked up by the rows that page must hold. Pages that can't be found are left blank.")
                    : running.phase === "recordings"
                    ? qsTr("Following each TV or camcorder recording (TS, M2TS) packet by packet: where one breaks off, the piece that carries it on is the one whose packets go on counting each of the recording's streams from where it left off, with its times following on, and only when no other piece fits as well.")
                    : deepScan.job && deepScan.job.phases.indexOf("photos") >= 0
                    ? qsTr("Joining the pieces of photos: where a photo breaks off, the piece that follows is the one whose first rows meet the picture above as smoothly as the photo's own rows do, and clearly better than any other.")
                    : qsTr("Joining pieces that belong together: each join must line up with the drive's blocks, and the video's own checksums must agree.")
            }

            DeepScanMap {
                id: runningMap
                Layout.fillWidth: true
                Layout.topMargin: 8
                cells: deepScan.job && deepScan.job.map ? deepScan.job.map : []
                types: deepScan.job && deepScan.job.mapTypes ? deepScan.job.mapTypes : []
                size: deepScan.jobSize(deepScan.job)
                partition: !!running.params.partition
                scanned: deepScan.mapScanned(deepScan.job, runningMap.count)
                reading: deepScan.mapReading(deepScan.job, runningMap.count)
                live: true
            }

            Note {
                visible: running.params.save === "list"
                Layout.topMargin: 6
                text: qsTr("Salvor is making a list of what it finds. When it's done you choose the files to save, and where.")
            }
            Rectangle {
                Layout.fillWidth: true
                Layout.topMargin: 6
                visible: running.params.save !== "list"
                implicitHeight: saving.implicitHeight + 22
                radius: 4
                color: "transparent"
                border.width: 1
                border.color: Theme.line
                RowLayout {
                    id: saving
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.leftMargin: 14
                    anchors.rightMargin: 14
                    spacing: 12
                    Text {
                        text: qsTr("Saving to")
                        font.family: Theme.sans
                        font.pixelSize: 13
                        color: Theme.text2
                    }
                    Text {
                        Layout.fillWidth: true
                        text: running.params.destination || ""
                        font.family: Theme.mono
                        font.pixelSize: 13
                        color: Theme.text
                        elide: Text.ElideMiddle
                    }
                    SButton {
                        text: qsTr("Open folder")
                        onClicked: Desktop.openFolder(running.params.destination)
                    }
                }
            }

            RowLayout {
                Layout.topMargin: 4
                spacing: 14
                SButton {
                    text: deepScan.job && deepScan.job.state === "stopping" ? qsTr("Stopping…") : qsTr("Stop scan")
                    font.pixelSize: 14
                    enabled: deepScan.job !== null && (deepScan.job.state === "running" || deepScan.job.state === "starting")
                    onClicked: Engine.stopJob(deepScan.job.id)
                }
                Note {
                    text: deepScan.job && deepScan.job.state === "stopping"
                        ? qsTr("PhotoRec is finishing the block it's on and noting where it stopped.")
                        : running.params.save === "list" ? qsTr("You can still save the files found so far.")
                        : qsTr("The files found so far stay in the folder.")
                }
            }
        }

        ColumnLayout {
            Layout.alignment: Qt.AlignTop
            Layout.fillWidth: runningView.columns === 1
            Layout.preferredWidth: 340
            spacing: 10
            Heading { text: qsTr("Found so far") }
            TypeTable { rows: deepScan.typeRows(running.progress.types) }
            Note {
                text: qsTr("By PhotoRec's own type names: riff is a WAV, AVI or CDR file, for example.")
                font.pixelSize: 12
                color: Theme.text3
            }

            Heading {
                Layout.topMargin: 12
                visible: newestFiles.count > 0
                text: qsTr("Newest files")
            }
            ColumnLayout {
                Layout.fillWidth: true
                visible: newestFiles.count > 0
                spacing: 0
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 1
                    color: Theme.line
                }
                Repeater {
                    id: newestFiles
                    model: deepScan.job && deepScan.job.newest ? deepScan.job.newest : []
                    delegate: ColumnLayout {
                        id: newestRow
                        required property var modelData
                        Layout.fillWidth: true
                        spacing: 0
                        RowLayout {
                            Layout.fillWidth: true
                            Layout.topMargin: 6
                            Layout.bottomMargin: 6
                            Layout.leftMargin: 2
                            Layout.rightMargin: 2
                            spacing: 12
                            Text {
                                Layout.fillWidth: true
                                text: String(newestRow.modelData.file).split("/").pop()
                                font.family: Theme.mono
                                font.pixelSize: 12
                                color: Theme.text
                                elide: Text.ElideMiddle
                            }
                            Text {
                                text: Theme.bytes(newestRow.modelData.size)
                                font.family: Theme.mono
                                font.pixelSize: 12
                                color: Theme.text2
                            }
                        }
                        Rectangle {
                            Layout.fillWidth: true
                            implicitHeight: 1
                            color: Theme.line
                        }
                    }
                }
            }
            Note {
                visible: newestFiles.count > 0
                text: qsTr("Names are the sector each file started at, the PhotoRec way.")
                font.pixelSize: 12
                color: Theme.text3
            }
        }
    }

    // =========================================================================================
    // Finished
    // =========================================================================================
    GridLayout {
        id: finishedView
        Layout.fillWidth: true
        visible: deepScan.view === "finished"
        columns: deepScan.width > 1000 ? 2 : 1
        columnSpacing: 28
        rowSpacing: 24

        readonly property var done: deepScan.job && deepScan.job.finished ? deepScan.job.finished : ({})
        // Files in pieces: what came of videos, photos, documents and PDFs (null for a kind
        // not rebuilt), and whether there was anything of each to tell.
        readonly property var rebuiltVideos: done.rebuilt && done.rebuilt.videos ? done.rebuilt.videos : null
        readonly property var rebuiltPhotos: done.rebuilt && done.rebuilt.photos ? done.rebuilt.photos : null
        readonly property var rebuiltDocuments: done.rebuilt && done.rebuilt.documents ? done.rebuilt.documents : null
        readonly property var rebuiltPdfs: done.rebuilt && done.rebuilt.pdfs ? done.rebuilt.pdfs : null
        readonly property var rebuiltMovies: done.rebuilt && done.rebuilt.movies ? done.rebuilt.movies : null
        readonly property var rebuiltPngs: done.rebuilt && done.rebuilt.pngs ? done.rebuilt.pngs : null
        readonly property var rebuiltSounds: done.rebuilt && done.rebuilt.sounds ? done.rebuilt.sounds : null
        readonly property var rebuiltRecordings: done.rebuilt && done.rebuilt.recordings ? done.rebuilt.recordings : null
        readonly property var rebuiltArchives: done.rebuilt && done.rebuilt.archives ? done.rebuilt.archives : null
        readonly property var rebuiltDatabases: done.rebuilt && done.rebuilt.databases ? done.rebuilt.databases : null
        readonly property var rebuiltSevenZip: done.rebuilt && done.rebuilt["7z"] ? done.rebuilt["7z"] : null
        readonly property bool videosInPieces: rebuiltVideos !== null
            && rebuiltVideos.files + rebuiltVideos.pieces + rebuiltVideos.headerless + rebuiltVideos.copies + rebuiltVideos.clusters > 0
        readonly property bool photosInPieces: rebuiltPhotos !== null
            && rebuiltPhotos.files + rebuiltPhotos.partial + rebuiltPhotos.broken + rebuiltPhotos.unsupported > 0
        readonly property bool documentsInPieces: rebuiltDocuments !== null
            && rebuiltDocuments.files + rebuiltDocuments.partial + rebuiltDocuments.broken + rebuiltDocuments.unsupported
               + (rebuiltDocuments.missed || 0) > 0
        readonly property bool pdfsInPieces: rebuiltPdfs !== null
            && rebuiltPdfs.files + rebuiltPdfs.partial + rebuiltPdfs.broken + rebuiltPdfs.missed > 0
        readonly property bool moviesInPieces: rebuiltMovies !== null
            && rebuiltMovies.files + rebuiltMovies.partial + rebuiltMovies.broken + rebuiltMovies.missed > 0
        readonly property bool pngsInPieces: rebuiltPngs !== null
            && rebuiltPngs.files + rebuiltPngs.partial + rebuiltPngs.broken + rebuiltPngs.missed > 0
        readonly property bool soundsInPieces: rebuiltSounds !== null
            && rebuiltSounds.files + rebuiltSounds.partial + rebuiltSounds.broken + rebuiltSounds.missed > 0
        readonly property bool recordingsInPieces: rebuiltRecordings !== null
            && rebuiltRecordings.files + rebuiltRecordings.partial + rebuiltRecordings.broken + rebuiltRecordings.missed > 0
        readonly property bool archivesInPieces: rebuiltArchives !== null
            && rebuiltArchives.files + rebuiltArchives.partial + rebuiltArchives.broken + rebuiltArchives.missed > 0
        readonly property bool databasesInPieces: rebuiltDatabases !== null
            && rebuiltDatabases.files + rebuiltDatabases.partial + rebuiltDatabases.broken + rebuiltDatabases.missed > 0
        readonly property bool sevenZipInPieces: rebuiltSevenZip !== null
            && rebuiltSevenZip.files + rebuiltSevenZip.partial + rebuiltSevenZip.broken + rebuiltSevenZip.missed > 0
        // How many kinds were rebuilt: with one, its own callout says when it had nothing;
        // with more, one callout says it for all of them.
        readonly property int kindsRebuilt: (rebuiltVideos !== null ? 1 : 0) + (rebuiltPhotos !== null ? 1 : 0)
            + (rebuiltDocuments !== null ? 1 : 0) + (rebuiltPdfs !== null ? 1 : 0) + (rebuiltMovies !== null ? 1 : 0)
            + (rebuiltPngs !== null ? 1 : 0) + (rebuiltSounds !== null ? 1 : 0) + (rebuiltRecordings !== null ? 1 : 0)
            + (rebuiltArchives !== null ? 1 : 0) + (rebuiltDatabases !== null ? 1 : 0) + (rebuiltSevenZip !== null ? 1 : 0)
        readonly property bool anyInPieces: videosInPieces || photosInPieces || documentsInPieces || pdfsInPieces
            || moviesInPieces || pngsInPieces || soundsInPieces || recordingsInPieces || archivesInPieces || databasesInPieces
            || sevenZipInPieces
        readonly property string outcome: done.result || ""
        readonly property int files: done.files || 0
        readonly property bool listed: deepScan.job !== null && deepScan.job.params.save === "list"
        // This scan, to carry on from where it stopped.
        readonly property var stoppedHere: deepScan.job !== null
            ? { folder: done.destination || deepScan.job.params.destination, request: deepScan.job.params, listed: listed }
            : ({})

        ColumnLayout {
            Layout.alignment: Qt.AlignTop
            Layout.fillWidth: true
            spacing: 16

            Callout {
                Layout.fillWidth: true
                tone: finishedView.outcome === "completed" ? "ok" : (finishedView.outcome === "stopped" ? "info" : "warn")
                title: {
                    switch (finishedView.outcome) {
                    case "completed":
                        return finishedView.files === 0 ? qsTr("Scan finished: no files found")
                            : finishedView.listed ? (finishedView.files === 1 ? qsTr("Scan finished: 1 file found")
                                                     : qsTr("Scan finished: %1 files found").arg(Theme.grouped(finishedView.files)))
                            : finishedView.files === 1 ? qsTr("Scan finished: 1 file recovered")
                            : qsTr("Scan finished: %1 files recovered").arg(Theme.grouped(finishedView.files))
                    case "stopped": return qsTr("Scan stopped")
                    case "no_space": return finishedView.listed ? qsTr("Salvor ran out of room for its list") : qsTr("The folder filled up")
                    case "cannot_write": return qsTr("Salvor couldn't save files there")
                    default: return qsTr("The scan didn't finish")
                    }
                }
                text: {
                    const d = finishedView.done
                    if (d.message)
                        return d.message
                    if (finishedView.listed)
                        return finishedView.files === 0
                            ? qsTr("PhotoRec read everything it was asked to and found no files of the chosen types. Try the whole partition or the whole drive, or more file types.")
                            : qsTr("Tick the files you want below, then save them. Double-click a name to change it.")
                    if (finishedView.outcome === "stopped")
                        return finishedView.files === 1 ? qsTr("The file it found is in the folder.")
                            : qsTr("The %1 files it found are in the folder.").arg(Theme.grouped(finishedView.files))
                    if (finishedView.files === 0)
                        return qsTr("PhotoRec read everything it was asked to and found no files of the chosen types. Try the whole partition or the whole drive, or more file types.")
                    return qsTr("Open the folder to see them. Photos and documents are easiest to sort by type or date.")
                }
            }

            // What came of the files in pieces: videos, photos, documents, PDFs and MP4/AVI
            // videos each, or one line when none had any.
            Callout {
                Layout.fillWidth: true
                readonly property var how: finishedView.rebuiltVideos
                visible: how !== null && (finishedView.videosInPieces || finishedView.kindsRebuilt === 1)
                tone: how && how.files + how.pieces > 0 ? "ok" : "info"
                title: !how ? ""
                    : how.files + how.pieces === 0 ? qsTr("No videos in pieces could be rebuilt")
                    : how.files === 1 ? qsTr("1 video rebuilt from pieces")
                    : how.files > 0 ? qsTr("%1 videos rebuilt from pieces").arg(how.files)
                    : how.pieces === 1 ? qsTr("1 piece of video found on its own")
                    : qsTr("%1 pieces of video found on their own").arg(how.pieces)
                text: {
                    if (!how)
                        return ""
                    const bits = []
                    if (how.proven + how.likely > 0)
                        bits.push(how.likely === 0 ? qsTr("Every join is proven by the videos' own checksums.")
                                  : qsTr("%1 joins proven by the videos' checksums, %2 resting on their structure and timing.").arg(how.proven).arg(how.likely))
                    if (how.files > 0 && how.pieces > 0)
                        bits.push(how.pieces === 1 ? qsTr("1 more piece couldn't be joined to anything, and is listed on its own.")
                                  : qsTr("%1 more pieces couldn't be joined to anything, and are listed on their own.").arg(how.pieces))
                    if (how.headerless > 0)
                        bits.push(qsTr("%n more had no header left to play with: add a working video from the same app and search again.", "", how.headerless))
                    if (how.copies > 0)
                        bits.push(how.copies === 1 ? qsTr("1 was a copy of a working video you gave, and is left out.")
                                  : qsTr("%1 were copies of the working videos you gave, and are left out.").arg(how.copies))
                    if (how.files + how.pieces === 0 && how.headerless === 0 && how.copies === 0)
                        bits.push(how.clusters > 0 ? qsTr("Pieces of video were found, but none could be proven to belong together.")
                                                  : qsTr("No pieces of MKV or WebM video were found in the space searched."))
                    if (how.files + how.pieces > 0)
                        bits.push(qsTr("They're in the list below, with how each was put together."))
                    return bits.join(" ")
                }
            }

            Callout {
                Layout.fillWidth: true
                readonly property var how: finishedView.rebuiltPhotos
                readonly property int rebuilt: how ? how.files + how.partial : 0
                visible: how !== null && (finishedView.photosInPieces || finishedView.kindsRebuilt === 1)
                tone: rebuilt > 0 ? "ok" : "info"
                title: !how ? ""
                    : rebuilt === 1 ? qsTr("1 photo rebuilt from pieces")
                    : rebuilt > 0 ? qsTr("%1 photos rebuilt from pieces").arg(rebuilt)
                    : how.broken > 0 ? qsTr("No photos in pieces could be rebuilt")
                    : qsTr("No photos in pieces")
                text: {
                    if (!how)
                        return ""
                    const bits = []
                    if (rebuilt > 0) {
                        if (how.partial === 0)
                            bits.push(rebuilt === 1 ? qsTr("The whole picture is there.") : qsTr("Every one is the whole picture."))
                        else if (how.files === 0)
                            bits.push(rebuilt === 1 ? qsTr("Only part of the picture could be found: the rest was overwritten, or is in pieces that couldn't be placed.")
                                      : qsTr("Only part of each picture could be found: the rest was overwritten, or is in pieces that couldn't be placed."))
                        else
                            bits.push(qsTr("%1 whole, %2 only in part: the rest was overwritten, or is in pieces that couldn't be placed.").arg(how.files).arg(how.partial))
                        bits.push(qsTr("Photos have no checksums, so each join rests on how the rows of the picture meet. Look at them before relying on them."))
                    } else if (how.broken > 0) {
                        bits.push(how.broken === 1 ? qsTr("A photo broke off, but no piece on the drive could be found to follow it. PhotoRec's own list has what it could recover of it.")
                                  : qsTr("%1 photos broke off, but no piece on the drive could be found to follow them. PhotoRec's own list has what it could recover of them.").arg(how.broken))
                    } else {
                        bits.push(qsTr("Every JPEG photo found was in one piece, so PhotoRec's own list has them whole."))
                    }
                    if (how.unsupported > 0)
                        bits.push(how.unsupported === 1 ? qsTr("1 more uses a kind of JPEG coding Salvor can't follow yet (progressive, or 12-bit), and is as PhotoRec found it.")
                                  : qsTr("%1 more use a kind of JPEG coding Salvor can't follow yet (progressive, or 12-bit), and are as PhotoRec found them.").arg(how.unsupported))
                    if (rebuilt > 0)
                        bits.push(qsTr("They're in the list below, with how each was put together."))
                    return bits.join(" ")
                }
            }

            Callout {
                Layout.fillWidth: true
                readonly property var how: finishedView.rebuiltDocuments
                readonly property int rebuilt: how ? how.files + how.partial : 0
                visible: how !== null && (finishedView.documentsInPieces || finishedView.kindsRebuilt === 1)
                tone: rebuilt > 0 ? "ok" : "info"
                title: !how ? ""
                    : rebuilt === 1 ? qsTr("1 document rebuilt from pieces")
                    : rebuilt > 0 ? qsTr("%1 documents rebuilt from pieces").arg(rebuilt)
                    : how.broken > 0 ? qsTr("No documents in pieces could be rebuilt")
                    : qsTr("No documents in pieces")
                text: {
                    if (!how)
                        return ""
                    const bits = []
                    if (rebuilt > 0) {
                        if (how.partial === 0)
                            bits.push(rebuilt === 1 ? qsTr("Every part of it is there.") : qsTr("Every part of each one is there."))
                        else if (how.files === 0)
                            bits.push(rebuilt === 1 ? qsTr("Only some of its parts could be found: the rest were overwritten, or are in pieces that couldn't be placed. It opens with what's there.")
                                      : qsTr("Only some of their parts could be found: the rest were overwritten, or are in pieces that couldn't be placed. Each opens with what's there."))
                        else
                            bits.push(qsTr("%1 whole, %2 with only some of their parts: those open with what's there.").arg(how.files).arg(how.partial))
                        bits.push(qsTr("Every part was checked against the checksum the document keeps for it."))
                    } else if (how.broken > 0) {
                        bits.push(how.broken === 1 ? qsTr("A document broke off, but the rest of it couldn't be found on the drive. PhotoRec's own list has what it could recover of it.")
                                  : qsTr("%1 documents broke off, but the rest of them couldn't be found on the drive. PhotoRec's own list has what it could recover of them.").arg(how.broken))
                    } else if (!(how.missed > 0)) {
                        bits.push(qsTr("Every Word, Excel, PowerPoint, OpenDocument or other ZIP-based file found was in one piece, so PhotoRec's own list has them whole."))
                    }
                    if (how.missed > 0)
                        bits.push(how.missed === 1 ? qsTr("1 whole document was missing from PhotoRec's own list, and is listed too, every part checked.")
                                  : qsTr("%1 whole documents were missing from PhotoRec's own list, and are listed too, every part checked.").arg(how.missed))
                    if (how.unsupported > 0)
                        bits.push(how.unsupported === 1 ? qsTr("1 more is encrypted, or packed in a way Salvor can't check yet, and is as PhotoRec found it.")
                                  : qsTr("%1 more are encrypted, or packed in a way Salvor can't check yet, and are as PhotoRec found them.").arg(how.unsupported))
                    if (rebuilt > 0 || how.missed > 0)
                        bits.push(qsTr("They're in the list below, with how each was put together."))
                    return bits.join(" ")
                }
            }

            Callout {
                Layout.fillWidth: true
                readonly property var how: finishedView.rebuiltPdfs
                readonly property int rebuilt: how ? how.files + how.partial : 0
                visible: how !== null && (finishedView.pdfsInPieces || finishedView.kindsRebuilt === 1)
                tone: rebuilt > 0 ? "ok" : "info"
                title: !how ? ""
                    : rebuilt === 1 ? qsTr("1 PDF rebuilt from pieces")
                    : rebuilt > 0 ? qsTr("%1 PDFs rebuilt from pieces").arg(rebuilt)
                    : how.broken > 0 ? qsTr("No PDFs in pieces could be rebuilt")
                    : qsTr("No PDFs in pieces")
                text: {
                    if (!how)
                        return ""
                    const bits = []
                    if (rebuilt > 0) {
                        if (how.partial === 0)
                            bits.push(rebuilt === 1 ? qsTr("Every part of it is there.") : qsTr("Every part of each one is there."))
                        else if (how.files === 0)
                            bits.push(rebuilt === 1 ? qsTr("Some of its parts couldn't be found, and are left blank so the rest still opens: a picture, a font or a page may be missing.")
                                      : qsTr("Some of their parts couldn't be found, and are left blank so the rest still opens: a picture, a font or a page may be missing."))
                        else
                            bits.push(qsTr("%1 whole, %2 with parts that couldn't be found left blank: those open with what's there.").arg(how.files).arg(how.partial))
                        if (how.joins > 0)
                            bits.push(qsTr("Each join is where the part that crosses it reads as a PDF should; where that part is packed, it unpacks right through to its checksum."))
                    } else if (how.broken > 0) {
                        bits.push(how.broken === 1 ? qsTr("A PDF broke off, but the rest of it, or the table at its end that says where each part starts, couldn't be found on the drive. PhotoRec's own list has what it could recover of it.")
                                  : qsTr("%1 PDFs broke off, but the rest of them, or the tables at their ends that say where each part starts, couldn't be found on the drive. PhotoRec's own list has what it could recover of them.").arg(how.broken))
                    } else if (!(how.missed > 0)) {
                        bits.push(qsTr("Every PDF found was in one piece, so PhotoRec's own list has them whole."))
                    }
                    if (how.missed > 0)
                        bits.push(how.missed === 1 ? qsTr("1 whole PDF was missing from PhotoRec's own list, and is listed too.")
                                  : qsTr("%1 whole PDFs were missing from PhotoRec's own list, and are listed too.").arg(how.missed))
                    if (rebuilt > 0 || how.missed > 0)
                        bits.push(qsTr("They're in the list below, with how each was put together."))
                    return bits.join(" ")
                }
            }

            Callout {
                Layout.fillWidth: true
                readonly property var how: finishedView.rebuiltMovies
                readonly property int rebuilt: how ? how.files + how.partial : 0
                visible: how !== null && (finishedView.moviesInPieces || finishedView.kindsRebuilt === 1)
                tone: rebuilt > 0 ? "ok" : "info"
                title: !how ? ""
                    : rebuilt === 1 ? qsTr("1 MP4, MOV or AVI video rebuilt from pieces")
                    : rebuilt > 0 ? qsTr("%1 MP4, MOV and AVI videos rebuilt from pieces").arg(rebuilt)
                    : how.broken > 0 ? qsTr("No MP4, MOV or AVI videos in pieces could be rebuilt")
                    : qsTr("No MP4, MOV or AVI videos in pieces")
                text: {
                    if (!how)
                        return ""
                    const bits = []
                    if (rebuilt > 0) {
                        if (how.partial === 0)
                            bits.push(rebuilt === 1 ? qsTr("Every frame of it is there.") : qsTr("Every frame of each one is there."))
                        else if (how.files === 0)
                            bits.push(rebuilt === 1 ? qsTr("Some of its frames couldn't be found, and are left blank so the rest still plays: the picture may freeze or break up there.")
                                      : qsTr("Some of their frames couldn't be found, and are left blank so the rest still plays: the picture may freeze or break up there."))
                        else
                            bits.push(qsTr("%1 with every frame, %2 with frames that couldn't be found left blank: those play with what's there.").arg(how.files).arg(how.partial))
                        if (how.joins > 0)
                            bits.push(qsTr("Each piece was placed where the video's own index says its frames are, and checked frame by frame. These videos keep no checksums, so the frame that crosses a join may glitch for a moment."))
                    } else if (how.broken > 0) {
                        bits.push(how.broken === 1 ? qsTr("A video broke off, but the rest of it, or the index that says where each frame is, couldn't be found on the drive. PhotoRec's own list has what it could recover of it.")
                                  : qsTr("%1 videos broke off, but the rest of them, or the indexes that say where each frame is, couldn't be found on the drive. PhotoRec's own list has what it could recover of them.").arg(how.broken))
                    } else if (!(how.missed > 0)) {
                        bits.push(qsTr("Every MP4, MOV and AVI video found was in one piece, so PhotoRec's own list has them whole."))
                    }
                    if (how.missed > 0)
                        bits.push(how.missed === 1 ? qsTr("1 whole video was missing from PhotoRec's own list, and is listed too.")
                                  : qsTr("%1 whole videos were missing from PhotoRec's own list, and are listed too.").arg(how.missed))
                    if (rebuilt > 0 || how.missed > 0)
                        bits.push(qsTr("They're in the list below, with how each was put together."))
                    return bits.join(" ")
                }
            }

            Callout {
                Layout.fillWidth: true
                readonly property var how: finishedView.rebuiltPngs
                readonly property int rebuilt: how ? how.files + how.partial : 0
                visible: how !== null && (finishedView.pngsInPieces || finishedView.kindsRebuilt === 1)
                tone: rebuilt > 0 ? "ok" : "info"
                title: !how ? ""
                    : rebuilt === 1 ? qsTr("1 PNG picture rebuilt from pieces")
                    : rebuilt > 0 ? qsTr("%1 PNG pictures rebuilt from pieces").arg(rebuilt)
                    : how.broken > 0 ? qsTr("No PNG pictures in pieces could be rebuilt")
                    : qsTr("No PNG pictures in pieces")
                text: {
                    if (!how)
                        return ""
                    const bits = []
                    if (rebuilt > 0) {
                        if (how.partial === 0)
                            bits.push(rebuilt === 1 ? qsTr("The whole picture is there.") : qsTr("Every one is the whole picture."))
                        else if (how.files === 0)
                            bits.push(rebuilt === 1 ? qsTr("Only the top of the picture could be found: it ends where a piece couldn't be found, and opens with the rows it has.")
                                      : qsTr("Only the top of each picture could be found: each ends where a piece couldn't be found, and opens with the rows it has."))
                        else
                            bits.push(qsTr("%1 whole, %2 only down to where a piece couldn't be found: those open with the rows they have.").arg(how.files).arg(how.partial))
                        if (how.joins > 0)
                            bits.push(how.proven === how.joins ? qsTr("Every join was checked against the picture's own checksums.")
                                      : qsTr("%1 of %2 joins were checked against the picture's own checksums.").arg(how.proven).arg(how.joins))
                    } else if (how.broken > 0) {
                        bits.push(how.broken === 1 ? qsTr("A PNG picture broke off, but no piece on the drive could be found to carry it on. PhotoRec's own list has what it could recover of it.")
                                  : qsTr("%1 PNG pictures broke off, but no piece on the drive could be found to carry them on. PhotoRec's own list has what it could recover of them.").arg(how.broken))
                    } else if (!(how.missed > 0)) {
                        bits.push(qsTr("Every PNG picture found was in one piece, so PhotoRec's own list has them whole."))
                    }
                    if (how.missed > 0)
                        bits.push(how.missed === 1 ? qsTr("1 whole picture was missing from PhotoRec's own list, and is listed too.")
                                  : qsTr("%1 whole pictures were missing from PhotoRec's own list, and are listed too.").arg(how.missed))
                    if (rebuilt > 0 || how.missed > 0)
                        bits.push(qsTr("They're in the list below, with how each was put together."))
                    return bits.join(" ")
                }
            }

            Callout {
                Layout.fillWidth: true
                readonly property var how: finishedView.rebuiltSounds
                readonly property int rebuilt: how ? how.files + how.partial : 0
                visible: how !== null && (finishedView.soundsInPieces || finishedView.kindsRebuilt === 1)
                tone: rebuilt > 0 ? "ok" : "info"
                title: !how ? ""
                    : rebuilt === 1 ? qsTr("1 sound file rebuilt from pieces")
                    : rebuilt > 0 ? qsTr("%1 sound files rebuilt from pieces").arg(rebuilt)
                    : how.broken > 0 ? qsTr("No sound files in pieces could be rebuilt")
                    : qsTr("No sound files in pieces")
                text: {
                    if (!how)
                        return ""
                    const bits = []
                    if (rebuilt > 0) {
                        if (how.partial === 0)
                            bits.push(rebuilt === 1 ? qsTr("It plays to the end.") : qsTr("Every one plays to the end."))
                        else if (how.files === 0)
                            bits.push(rebuilt === 1 ? qsTr("Part of it couldn't be found: an Ogg or FLAC file plays on after a short gap, an MP3 stops there.")
                                      : qsTr("Parts of them couldn't be found: Ogg and FLAC files play on after a short gap, MP3s stop there."))
                        else
                            bits.push(qsTr("%1 play to the end, %2 have a gap or stop early where a piece couldn't be found.").arg(how.files).arg(how.partial))
                        if (how.joins > 0)
                            bits.push(how.proven === how.joins ? qsTr("Every join was checked against the file's own checksums.")
                                      : qsTr("%1 of %2 joins were checked against the file's own checksums; the rest rest on how the frames follow each other, so listen to those files before relying on them.").arg(how.proven).arg(how.joins))
                    } else if (how.broken > 0) {
                        bits.push(how.broken === 1 ? qsTr("A sound file broke off, but no piece on the drive could be found to carry it on. PhotoRec's own list has what it could recover of it.")
                                  : qsTr("%1 sound files broke off, but no piece on the drive could be found to carry them on. PhotoRec's own list has what it could recover of them.").arg(how.broken))
                    } else if (!(how.missed > 0)) {
                        bits.push(qsTr("Every Ogg, FLAC and MP3 file found was in one piece, so PhotoRec's own list has them whole."))
                    }
                    if (how.missed > 0)
                        bits.push(how.missed === 1 ? qsTr("1 whole sound file was missing from PhotoRec's own list, and is listed too.")
                                  : qsTr("%1 whole sound files were missing from PhotoRec's own list, and are listed too.").arg(how.missed))
                    if (rebuilt > 0 || how.missed > 0)
                        bits.push(qsTr("They're in the list below, with how each was put together."))
                    return bits.join(" ")
                }
            }

            Callout {
                Layout.fillWidth: true
                readonly property var how: finishedView.rebuiltRecordings
                readonly property int rebuilt: how ? how.files + how.partial : 0
                visible: how !== null && (finishedView.recordingsInPieces || finishedView.kindsRebuilt === 1)
                tone: rebuilt > 0 ? "ok" : "info"
                title: !how ? ""
                    : rebuilt === 1 ? qsTr("1 recording rebuilt from pieces")
                    : rebuilt > 0 ? qsTr("%1 recordings rebuilt from pieces").arg(rebuilt)
                    : qsTr("No recordings in pieces")
                text: {
                    if (!how)
                        return ""
                    const bits = []
                    if (rebuilt > 0) {
                        if (how.partial === 0)
                            bits.push(rebuilt === 1 ? qsTr("It runs to its end.") : qsTr("Every one runs to its end."))
                        else if (how.files === 0)
                            bits.push(rebuilt === 1 ? qsTr("It stops where the next piece couldn't be found.")
                                      : qsTr("Each stops where its next piece couldn't be found."))
                        else
                            bits.push(qsTr("%1 run to their end, %2 stop where the next piece couldn't be found.").arg(how.files).arg(how.partial))
                        if (how.joins > 0)
                            bits.push(qsTr("A recording has no checksums of its own, so each join rests on its streams' packet counts and times carrying on, with no other piece fitting as well. Watch them through before relying on them."))
                    } else if (!(how.missed > 0)) {
                        bits.push(qsTr("No piece on the drive was found to carry on any TS or M2TS recording, so PhotoRec's own list has them as it found them."))
                    }
                    if (how.missed > 0)
                        bits.push(how.missed === 1 ? qsTr("1 recording was missing from PhotoRec's own list, and is listed too.")
                                  : qsTr("%1 recordings were missing from PhotoRec's own list, and are listed too.").arg(how.missed))
                    if (rebuilt > 0 || how.missed > 0)
                        bits.push(qsTr("They're in the list below, with how each was put together."))
                    return bits.join(" ")
                }
            }

            Callout {
                Layout.fillWidth: true
                readonly property var how: finishedView.rebuiltArchives
                readonly property int rebuilt: how ? how.files + how.partial : 0
                visible: how !== null && (finishedView.archivesInPieces || finishedView.kindsRebuilt === 1)
                tone: rebuilt > 0 ? "ok" : "info"
                title: !how ? ""
                    : rebuilt === 1 ? qsTr("1 gzip file rebuilt from pieces")
                    : rebuilt > 0 ? qsTr("%1 gzip files rebuilt from pieces").arg(rebuilt)
                    : how.broken > 0 ? qsTr("No gzip files in pieces could be rebuilt")
                    : qsTr("No gzip files in pieces")
                text: {
                    if (!how)
                        return ""
                    const bits = []
                    if (rebuilt > 0) {
                        if (how.partial === 0)
                            bits.push(rebuilt === 1 ? qsTr("It unpacks to its end, and the checksum there proves every join.")
                                      : qsTr("Every one unpacks to its end, and the checksum there proves every join."))
                        else if (how.files === 0)
                            bits.push(rebuilt === 1 ? qsTr("It stops where the next piece couldn't be found. What's there unpacks, but without its end its joins can't be proven, so check it before relying on it.")
                                      : qsTr("Each stops where its next piece couldn't be found. What's there unpacks, but without their ends their joins can't be proven, so check them before relying on them."))
                        else
                            bits.push(qsTr("%1 unpack to their end, with every join proven by their checksum; %2 stop where the next piece couldn't be found, so their joins can't be proven.").arg(how.files).arg(how.partial))
                    } else if (how.broken > 0) {
                        bits.push(how.broken === 1 ? qsTr("A gzip file broke off, but no piece on the drive could be checked to carry it on. PhotoRec's own list has what it could recover of it.")
                                  : qsTr("%1 gzip files broke off, but no piece on the drive could be checked to carry them on. PhotoRec's own list has what it could recover of them.").arg(how.broken))
                    } else if (!(how.missed > 0)) {
                        bits.push(qsTr("Every gzip file found was in one piece, so PhotoRec's own list has them whole."))
                    }
                    if (rebuilt === 0 && how.broken > 0)
                        bits.push(qsTr("Only gzip files with XML inside (GnuCash books, compressed SVG pictures, .xml.gz files) can be checked piece by piece."))
                    if (how.missed > 0)
                        bits.push(how.missed === 1 ? qsTr("1 whole gzip file that PhotoRec missed or listed at the wrong size is listed too.")
                                  : qsTr("%1 whole gzip files that PhotoRec missed or listed at the wrong size are listed too.").arg(how.missed))
                    if (rebuilt > 0 || how.missed > 0)
                        bits.push(qsTr("They're in the list below, with how each was put together."))
                    return bits.join(" ")
                }
            }

            Callout {
                Layout.fillWidth: true
                readonly property var how: finishedView.rebuiltDatabases
                readonly property int rebuilt: how ? how.files + how.partial : 0
                visible: how !== null && (finishedView.databasesInPieces || finishedView.kindsRebuilt === 1)
                tone: rebuilt > 0 ? "ok" : "info"
                title: !how ? ""
                    : rebuilt === 1 ? qsTr("1 database rebuilt from pieces")
                    : rebuilt > 0 ? qsTr("%1 databases rebuilt from pieces").arg(rebuilt)
                    : how.broken > 0 ? qsTr("No databases in pieces could be rebuilt")
                    : qsTr("No databases in pieces")
                text: {
                    if (!how)
                        return ""
                    const bits = []
                    if (rebuilt > 0) {
                        // a database carries no checksum: its pages agreeing is the best sign
                        if (how.partial === 0)
                            bits.push(rebuilt === 1 ? qsTr("Every page it uses is back, and each fits where the database says it goes.")
                                      : qsTr("Every page they use is back, and each fits where its database says it goes."))
                        else if (how.files === 0)
                            bits.push(rebuilt === 1 ? qsTr("Pages that couldn't be found are left blank, and pages that don't fit together may come from another copy of the same database.")
                                      : qsTr("In each, pages that couldn't be found are left blank, and pages that don't fit together may come from another copy of the same database."))
                        else
                            bits.push(qsTr("%1; %2.")
                                      .arg(how.files === 1 ? qsTr("1 has every page back, each where it fits")
                                           : qsTr("%1 have every page back, each where it fits").arg(how.files))
                                      .arg(how.partial === 1 ? qsTr("1 has pages left blank, or pages that may come from another copy")
                                           : qsTr("%1 have pages left blank, or pages that may come from another copy").arg(how.partial)))
                        bits.push(rebuilt === 1 ? qsTr("Nothing in a database proves its pieces were joined right, so check it in the app that uses it before relying on it.")
                                  : qsTr("Nothing in a database proves its pieces were joined right, so check each in the app that uses it before relying on it."))
                    } else if (how.broken > 0) {
                        bits.push(how.broken === 1 ? qsTr("A database broke off, but no piece on the drive could be checked to carry it on. PhotoRec's own list has what it could recover of it.")
                                  : qsTr("%1 databases broke off, but no piece on the drive could be checked to carry them on. PhotoRec's own list has what it could recover of them.").arg(how.broken))
                    } else if (!(how.missed > 0)) {
                        bits.push(qsTr("Every database found was in one piece, so PhotoRec's own list has them whole."))
                    }
                    if (how.missed > 0)
                        bits.push(how.missed === 1 ? qsTr("1 whole database that PhotoRec missed is listed too.")
                                  : qsTr("%1 whole databases that PhotoRec missed are listed too.").arg(how.missed))
                    if (rebuilt > 0 || how.missed > 0)
                        bits.push(qsTr("They're in the list below, with how each was put together."))
                    return bits.join(" ")
                }
            }

            Callout {
                Layout.fillWidth: true
                readonly property var how: finishedView.rebuiltSevenZip
                readonly property int rebuilt: how ? how.files + how.partial : 0
                visible: how !== null && (finishedView.sevenZipInPieces || finishedView.kindsRebuilt === 1)
                tone: rebuilt > 0 ? "ok" : "info"
                title: !how ? ""
                    : rebuilt === 1 ? qsTr("1 7z archive rebuilt from pieces")
                    : rebuilt > 0 ? qsTr("%1 7z archives rebuilt from pieces").arg(rebuilt)
                    : how.broken > 0 ? qsTr("No 7z archives in pieces could be rebuilt")
                    : qsTr("No 7z archives in pieces")
                text: {
                    if (!how)
                        return ""
                    const bits = []
                    if (rebuilt > 0) {
                        // every file in a 7z archive has its own checksum
                        if (how.partial === 0)
                            bits.push(rebuilt === 1 ? qsTr("Every file in it unpacks and matches its checksum, which proves every join.")
                                      : qsTr("Every file in them unpacks and matches its checksum, which proves every join."))
                        else if (how.files === 0)
                            bits.push(rebuilt === 1 ? qsTr("Some of the files in it match their checksums; parts that couldn't be found are left blank, so the files there won't open.")
                                      : qsTr("Some of the files in each match their checksums; parts that couldn't be found are left blank, so the files there won't open."))
                        else
                            bits.push(qsTr("%1; %2.")
                                      .arg(how.files === 1 ? qsTr("1 has every file matching its checksum")
                                           : qsTr("%1 have every file matching its checksum").arg(how.files))
                                      .arg(how.partial === 1 ? qsTr("1 has only some, with the parts not found left blank")
                                           : qsTr("%1 have only some, with the parts not found left blank").arg(how.partial)))
                        if (how.partial > 0)
                            bits.push(qsTr("7-Zip can still take out the files that check out."))
                    } else if (how.broken > 0) {
                        bits.push(how.broken === 1 ? qsTr("A 7z archive broke off, but no piece on the drive could be checked to carry it on. PhotoRec's own list has what it could recover of it.")
                                  : qsTr("%1 7z archives broke off, but no piece on the drive could be checked to carry them on. PhotoRec's own list has what it could recover of them.").arg(how.broken))
                        bits.push(qsTr("Only archives packed the usual way (LZMA or LZMA2, not encrypted) can be followed piece by piece."))
                    } else if (!(how.missed > 0)) {
                        bits.push(qsTr("Every 7z archive found was in one piece, so PhotoRec's own list has them whole."))
                    }
                    if (how.missed > 0)
                        bits.push(how.missed === 1 ? qsTr("1 whole 7z archive that PhotoRec missed is listed too.")
                                  : qsTr("%1 whole 7z archives that PhotoRec missed are listed too.").arg(how.missed))
                    if (rebuilt > 0 || how.missed > 0)
                        bits.push(qsTr("They're in the list below, with how each was put together."))
                    return bits.join(" ")
                }
            }

            Callout {
                Layout.fillWidth: true
                // Each kind rebuilt, by name, and as what was found whole of it.
                readonly property var kinds: [
                    finishedView.rebuiltVideos !== null ? "videos" : "",
                    finishedView.rebuiltPhotos !== null ? "photos" : "",
                    finishedView.rebuiltDocuments !== null ? "documents" : "",
                    finishedView.rebuiltPdfs !== null ? "pdfs" : "",
                    finishedView.rebuiltMovies !== null ? "movies" : "",
                    finishedView.rebuiltPngs !== null ? "pngs" : "",
                    finishedView.rebuiltSounds !== null ? "sounds" : "",
                    finishedView.rebuiltRecordings !== null ? "recordings" : "",
                    finishedView.rebuiltArchives !== null ? "archives" : "",
                    finishedView.rebuiltDatabases !== null ? "databases" : "",
                    finishedView.rebuiltSevenZip !== null ? "7z" : ""].filter(k => k !== "")
                function names(list, last) {
                    return list.length <= 1 ? (list[0] || "") : last.arg(list.slice(0, -1).join(", ")).arg(list[list.length - 1])
                }
                // MKV videos and MP4/AVI ones are told apart only when both were looked for
                readonly property bool bothVideos: kinds.indexOf("videos") >= 0 && kinds.indexOf("movies") >= 0
                readonly property var plural: ({ videos: bothVideos ? qsTr("MKV videos") : qsTr("videos"), photos: qsTr("photos"),
                                                 documents: qsTr("documents"), pdfs: qsTr("PDFs"),
                                                 movies: bothVideos ? qsTr("MP4, MOV or AVI videos") : qsTr("videos"),
                                                 pngs: qsTr("PNG pictures"), sounds: qsTr("sound files"),
                                                 recordings: qsTr("TS or M2TS recordings"), archives: qsTr("gzip files"),
                                                 databases: qsTr("databases"), "7z": qsTr("7z archives") })
                readonly property var single: ({ photos: qsTr("JPEG photo"), documents: qsTr("ZIP-based document (Word, Excel, OpenDocument…)"), pdfs: qsTr("PDF"),
                                                 movies: qsTr("MP4, MOV or AVI video"), pngs: qsTr("PNG picture"),
                                                 sounds: qsTr("Ogg, FLAC and MP3 file"), recordings: qsTr("TS and M2TS recording"),
                                                 archives: qsTr("gzip file"), databases: qsTr("SQLite database"),
                                                 "7z": qsTr("7z archive") })
                readonly property var whole: kinds.filter(k => k !== "videos").map(k => single[k])
                visible: finishedView.kindsRebuilt > 1 && !finishedView.anyInPieces
                tone: "info"
                title: qsTr("No %1 in pieces").arg(names(kinds.map(k => plural[k]), qsTr("%1 or %2")))
                text: kinds.indexOf("videos") >= 0
                    ? qsTr("No pieces of MKV or WebM video were found, and every %1 found was in one piece: PhotoRec's own list has them whole.")
                        .arg(names(whole, qsTr("%1 and %2")))
                    : qsTr("Every %1 found was in one piece: PhotoRec's own list has them whole.").arg(names(whole, qsTr("%1 and %2")))
            }

            RowLayout {
                Layout.fillWidth: true
                visible: finishedView.done.files !== undefined
                spacing: 12
                Stat { label: qsTr("Files"); value: Theme.grouped(finishedView.files) }
                Stat { label: qsTr("Size"); value: Theme.bytes(finishedView.done.bytes || 0) }
                Stat { label: qsTr("Time"); value: deepScan.duration(finishedView.done.elapsed || 0) }
                Stat {
                    visible: !finishedView.listed
                    label: qsTr("Folders")
                    value: {
                        const d = finishedView.done
                        if (!d.first_folder)
                            return "–"
                        return d.first_folder === d.last_folder ? "recup_dir." + d.first_folder
                            : "recup_dir." + d.first_folder + " – " + d.last_folder
                    }
                }
            }

            DeepScanMap {
                id: finishedMap
                Layout.fillWidth: true
                visible: deepScan.job !== null && !!deepScan.job.map && deepScan.job.map.length > 0
                cells: deepScan.job && deepScan.job.map ? deepScan.job.map : []
                types: deepScan.job && deepScan.job.mapTypes ? deepScan.job.mapTypes : []
                size: deepScan.jobSize(deepScan.job)
                partition: deepScan.job !== null && !!deepScan.job.params.partition
                scanned: deepScan.mapScanned(deepScan.job, finishedMap.count)
                reading: -1
                live: false
            }

            Rectangle {
                Layout.fillWidth: true
                visible: !finishedView.listed && (finishedView.done.destination || "").length > 0
                implicitHeight: folderRow.implicitHeight + 22
                radius: 4
                color: "transparent"
                border.width: 1
                border.color: Theme.line
                RowLayout {
                    id: folderRow
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.leftMargin: 14
                    anchors.rightMargin: 14
                    spacing: 12
                    Text {
                        text: qsTr("Saved in")
                        font.family: Theme.sans
                        font.pixelSize: 13
                        color: Theme.text2
                    }
                    Text {
                        Layout.fillWidth: true
                        text: finishedView.done.destination || ""
                        font.family: Theme.mono
                        font.pixelSize: 13
                        color: Theme.text
                        elide: Text.ElideMiddle
                    }
                    SButton {
                        text: qsTr("Open folder")
                        onClicked: Desktop.openFolder(finishedView.done.destination)
                    }
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                visible: finishedView.done.session_saved === true
                spacing: 8
                Note {
                    text: finishedView.outcome === "no_space" && !finishedView.listed
                        ? qsTr("PhotoRec noted where it stopped. Choose a folder with more room and the scan carries on from there.")
                        : qsTr("PhotoRec noted where it stopped, so the scan can carry on from there, now or later.")
                }
                RowLayout {
                    spacing: 10
                    SButton {
                        text: qsTr("Carry on")
                        visible: finishedView.outcome !== "no_space" || finishedView.listed
                        enabled: Engine.state === Engine.Ready
                        onClicked: deepScan.carryOn(finishedView.stoppedHere, "")
                    }
                    SButton {
                        text: qsTr("Carry on in another folder…")
                        visible: !finishedView.listed
                        enabled: Engine.state === Engine.Ready
                        onClicked: {
                            carryDialog.scan = finishedView.stoppedHere
                            carryDialog.open()
                        }
                    }
                }
            }
            Text {
                Layout.fillWidth: true
                visible: finishedView.done.leftover !== undefined
                text: finishedView.done.leftover
                    ? qsTr("Data no file claimed: %1 (%2), beside the files.").arg(finishedView.done.leftover.file).arg(Theme.bytes(finishedView.done.leftover.bytes))
                    : ""
                font.family: Theme.sans
                font.pixelSize: 13
                color: Theme.text2
                wrapMode: Text.Wrap
            }

            RowLayout {
                spacing: 10
                SButton {
                    text: qsTr("New scan")
                    onClicked: {
                        deepScan.refusal = ""
                        Engine.forgetJob(deepScan.job.id)
                    }
                }
                SButton {
                    kind: "quiet"
                    text: qsTr("Check the recovered files…")
                    visible: finishedView.files > 0 && !finishedView.listed && (finishedView.done.destination || "").length > 0
                    onClicked: deepScan.identify([finishedView.done.destination])
                }
                Text {
                    text: AppSettings.toolLog === "none"
                        ? qsTr("Report: report.xml, beside the files.")
                        : qsTr("Report and log: report.xml and %1, beside the files.").arg(AppSettings.toolLogName)
                    visible: finishedView.files > 0 && !finishedView.listed
                    font.family: Theme.sans
                    font.pixelSize: 12
                    color: Theme.text3
                }
            }
        }

        ColumnLayout {
            Layout.alignment: Qt.AlignTop
            Layout.fillWidth: finishedView.columns === 1
            Layout.preferredWidth: 340
            spacing: 10
            visible: finishedView.files > 0 && !finishedView.listed
            Heading { text: qsTr("Recovered") }
            TypeTable { rows: deepScan.typeRows(finishedView.done.types) }
            Note {
                text: qsTr("By each file's extension. Names are the sector each file started at, the PhotoRec way.")
                font.pixelSize: 12
                color: Theme.text3
            }
        }
    }

    // =========================================================================================
    // The files a search found (save: "list"), also while it runs, and an earlier search's
    // =========================================================================================
    readonly property string browsedCatalogue: {
        if (view === "past")
            return pastSearch.catalogue
        if ((view === "running" || view === "finished") && job.params.save === "list")
            return Desktop.joinPath(job.params.destination, "found.jsonl")
        return ""
    }
    ColumnLayout {
        Layout.fillWidth: true
        Layout.topMargin: deepScan.view === "past" ? 0 : 10
        visible: deepScan.browsedCatalogue.length > 0
        spacing: 12
        RowLayout {
            Layout.fillWidth: true
            spacing: 12
            Heading {
                Layout.fillWidth: true
                text: deepScan.view === "running" ? qsTr("Found so far")
                    : deepScan.view === "past" && deepScan.pastSearch.started
                        ? qsTr("Files found on %1").arg(deepScan.pastSearch.started.toLocaleString(Qt.locale(), "d MMM yyyy, HH:mm"))
                    : qsTr("Files found")
            }
            SButton {
                visible: deepScan.view === "past"
                text: qsTr("Back")
                onClicked: deepScan.pastSearch = null
            }
        }
        Note {
            visible: deepScan.view === "running"
            text: qsTr("You can save files while it searches, though the search slows down while they're read.")
        }
        FoundFilesView {
            Layout.fillWidth: true
            catalogue: deepScan.browsedCatalogue
            sourcePath: deepScan.path
            sourceName: deepScan.source ? Theme.sourceName(deepScan.source) : Desktop.fileName(deepScan.path)
            live: deepScan.view === "running"
        }
    }
}
