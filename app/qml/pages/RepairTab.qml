pragma ComponentBehavior: Bound
// Repair (TestDisk's Advanced: Boot and Superblock, and MBR Code): a partition's boot
// sector and its backup as TestDisk reads them, the repairs it offers for them, an ext
// partition's backup superblocks with the fsck command, and standard boot code for the
// drive. Every repair is prepared on a staging disk first (stage_repair): the tab shows
// what the partition looks like with it, and only the red Write in Review changes
// writes it.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Salvor
import "repair.mjs" as R

ColumnLayout {
    id: tab
    property string path: ""
    // The open_source reply.
    property var result: null
    // The partition chosen on the map (its number in the table), or -1 for none.
    property int selectedIndex: -1
    // A feature chosen in search.
    property string highlight: ""
    signal select(int index)
    signal openTab(string tab)
    // Read the drive again (a repair was written).
    signal reopen()
    signal noted(string text, bool toast)
    signal settingsWanted(string section)
    // Scroll so these are in view (top first).
    signal revealWanted(Item top, Item bottom)
    spacing: 16

    readonly property var source: result ? result.source : null
    // An EnCase image (E01) is only read, like any drive while read-only mode is on.
    readonly property bool ewfImage: Theme.isEwf(source)
    readonly property bool reviewOnly: Engine.readOnly || ewfImage
    // What preparing a repair leads to: a Write, or (E01, read-only mode) only a look.
    readonly property string prepareWords: ewfImage ? qsTr("Shows what would change. Salvor only reads E01 images, so nothing is written.")
        : Engine.readOnly ? qsTr("Shows what would change. Read-only mode is on, so nothing is written.")
        : qsTr("Nothing is written until you review it and press Write")
    readonly property string sourceName: source ? Theme.sourceName(source) : ""
    readonly property string tableType: result && result.table ? result.table.type : ""

    // ---- which partition ------------------------------------------------------------------
    // One at a place given on Disk tools (Look at an offset): not in the table, sent with
    // TestDisk's record (td), as TestDisk's addpart adds it for its Advanced menu.
    property var found: null
    onPathChanged: found = null
    readonly property var parts: (result
        ? result.partitions.filter(p => p.status !== "extended" && p.status !== "extended_in_extended" && p.status !== "deleted")
        : []).concat(found !== null ? [found] : [])
    // The partition as the engine takes it: its place, or TestDisk's record for one not in
    // the table.
    function where(p) {
        const at = { start: p.start, size: p.size }
        if (p.td !== undefined) {
            at.td = p.td
            at.status = p.status
        }
        return at
    }
    readonly property var part: {
        for (const p of parts) {
            if (p.index === selectedIndex)
                return p
        }
        return null
    }
    function keyOf(p) {
        return p === null ? "" : path + "|" + p.start + "|" + p.size
    }
    readonly property string partKey: keyOf(part)

    // sdb1 on Linux, #1 on an image, as the map shows it; its label or filesystem with
    // no number.
    function partName(p) {
        const name = Theme.partitionName(tab.path, p.index)
        return name.length > 0 ? name : (p.label || p.fs_name || qsTr("Partition"))
    }
    // The same in a sentence: "sdb1", or "partition 1" where the map says #1.
    function partWords(p) {
        const name = Theme.partitionName(tab.path, p.index)
        return name.startsWith("#") ? qsTr("partition %1").arg(p.index) : partName(p)
    }
    function partText(p) {
        const type = types[keyOf(p)]
        const fs = p.fs_name || p.fs || qsTr("unknown filesystem")
        const bits = [type ? qsTr("%1, read as %2").arg(fs).arg(typeName(type)) : fs]
        // Not twice when the label is already its name (a partition not in the table).
        if (p.label && p.label !== partName(p))
            bits.push(p.label)
        bits.push(Theme.bytes(p.size))
        if (p.atOffset === true)
            bits.push(qsTr("at sector %1, not in the table").arg(Theme.grouped(p.start)))
        return bits.join(" · ")
    }
    // The command line's name for it: /dev/sdb1 on Linux; on an image there is none until
    // it's attached, so the command says where it goes.
    function deviceName(p) {
        const name = Theme.partitionName(tab.path, p.index)
        return path.startsWith("/dev/") && name.length > 0 && !name.startsWith("#") ? "/dev/" + name : qsTr("<partition>")
    }

    // ---- what the tab knows, by drive and partition ---------------------------------------
    // check_boot by partition key: { checking, state, problem }.
    property var checks: ({})
    // TestDisk's Type chosen per partition key: a treat_as name, or absent.
    property var types: ({})
    readonly property string treatAs: types[partKey] || ""
    // ext_superblocks by partition key: { finding, result, problem }.
    property var supers: ({})
    // The repair prepared on each drive, by path: { key, part, action, treatAs, finished
    // (stage_repair's job_finished) }. One at a time: it's written or put aside before the
    // next is prepared, as TestDisk writes each before the next.
    property var prepared: ({})
    // The repair being prepared on each drive, by path: { id (the job), key, action }.
    property var preparing: ({})
    // What the last repair asked for on a partition came to, when it wasn't prepared:
    // { tone, title, text } by partition key.
    property var outcomes: ({})
    // The partition's files read through the prepared repair, by path: { reading,
    // entries, problem }.
    property var previews: ({})

    readonly property var check: checks[partKey] || null
    readonly property var bootState: check && check.state ? check.state : null
    readonly property var ready: prepared[path] || null
    // The repair last written on each drive, by path: { id (the write), key, what }. Shown
    // with Undo until another write on the drive, or the undo.
    property var writtenRepairs: ({})
    readonly property var lastWrite: {
        for (let i = Engine.writes.length - 1; i >= 0; i--) {
            if (Engine.writes[i].path === path)
                return Engine.writes[i]
        }
        return null
    }
    readonly property var wroteNow: {
        const w = writtenRepairs[path]
        return w !== undefined && lastWrite !== null && lastWrite.id === w.id && !lastWrite.undone ? w : null
    }
    readonly property bool readyHere: ready !== null && ready.key === partKey
    readonly property var busy: preparing[path] || null
    readonly property var busyJob: busy === null ? null : (Engine.jobs.find(j => j.id === busy.id) || null)
    readonly property var preview: previews[path] || null
    readonly property var supersHere: supers[partKey] || null
    readonly property string kind: bootState ? (bootState.kind || "") : ""
    readonly property string health: R.health(bootState)
    readonly property string suggested: R.suggestion(bootState)
    readonly property var offered: R.repairs(bootState)
    // The usual fix, when TestDisk offers it now and nothing else is under way.
    readonly property bool suggestedNow: suggested.length > 0 && offered.indexOf(suggested) >= 0
                                         && busy === null && ready === null && Engine.state === Engine.Ready
                                         && !(suggested === "rebuild" && settingsOffered)
    // An Expert rebuild that made nothing left its settings under its outcome: rebuilding
    // goes through them, not the plain Rebuild.
    readonly property bool settingsOffered: outcomes[partKey] !== undefined && outcomes[partKey].finished !== undefined
    // The usual fix waits for TestDisk's Type: it doesn't know the filesystem, and offers
    // the fix once told (a damaged FAT32 boot sector with a good backup).
    readonly property bool typeNeeded: treatAs.length === 0 && R.heldFix(bootState).length > 0
                                       && (kind === "fat32" || kind === "ntfs" || kind === "exfat")

    // Each request's stamp: a reply is kept only while its request is the latest for its
    // partition. The engine answers each in its own process, so replies can come back out
    // of order (a check made before a Type was chosen arriving after the one made with it).
    property int stamps: 0
    function put(map, key, value) {
        const next = Object.assign({}, map)
        if (value === undefined)
            delete next[key]
        else
            next[key] = value
        return next
    }
    function partitionParams(p) {
        const params = { path: path, partition: where(p), expert: AppSettings.expertMode }
        const type = types[keyOf(p)]
        if (type)
            params.treat_as = type
        return params
    }

    // Reads the boot sector screen of the partition shown, once (again with force).
    function checkPart(force) {
        if (!visible || part === null || Engine.state !== Engine.Ready)
            return
        const key = partKey
        if (!force && checks[key] && (checks[key].checking || checks[key].state || checks[key].problem))
            return
        const p = part
        const stamp = ++stamps
        checks = put(checks, key, { checking: true, stamp: stamp })
        Engine.call("check_boot", partitionParams(p), (reply, error) => {
            if (!tab.checks[key] || tab.checks[key].stamp !== stamp)
                return
            tab.checks = tab.put(tab.checks, key, error && error.code ? { problem: error } : { state: reply })
        })
    }
    onVisibleChanged: {
        checkPart(false)
        Qt.callLater(devStart)
        focusMarked()
    }
    onPartKeyChanged: checkPart(false)
    Connections {
        target: Engine
        function onStateChanged() {
            tab.checkPart(false)
        }
        function onJobEnded(job) {
            if (job.kind !== "repair")
                return
            const at = job.path
            const was = tab.preparing[at]
            if (!was || was.id !== job.id)
                return
            tab.preparing = tab.put(tab.preparing, at, undefined)
            tab.prepareEnded(at, was, job.finished || {})
        }
        function onJobRefused(at, message, kind, id) {
            if (kind !== "repair")
                return
            const was = tab.preparing[at]
            if (!was || (id !== 0 && was.id !== id))
                return
            tab.preparing = tab.put(tab.preparing, at, undefined)
            tab.outcomes = tab.put(tab.outcomes, was.key, { tone: "warn", title: qsTr("The repair didn't start"), text: message })
        }
        function onWriteUndone(id, at) {
            // The drive holds what it did before: what the tab read of it is out of date.
            tab.forgetDrive(at)
        }
    }
    // Expert mode adds Init Root to FAT12/16: read the partition again.
    Connections {
        target: AppSettings
        function onExpertModeChanged() {
            tab.checks = ({})
            tab.checkPart(false)
        }
    }
    // A drive read again (after a write here or elsewhere): read its boot sectors again
    // when they're shown.
    onResultChanged: {
        const next = {}
        for (const k in checks) {
            if (!k.startsWith(path + "|"))
                next[k] = checks[k]
        }
        checks = next
        checkPart(false)
        Qt.callLater(devStart)
    }
    function forgetDrive(at) {
        const keep = map => {
            const next = {}
            for (const k in map) {
                if (!k.startsWith(at + "|"))
                    next[k] = map[k]
            }
            return next
        }
        checks = keep(checks)
        supers = keep(supers)
        outcomes = keep(outcomes)
        checkPart(false)
    }

    // ---- preparing, previewing, writing ------------------------------------------------------
    // extra: Rebuild's Expert settings, { numbers, answers }, from the settings shown with
    // the last rebuild. In Expert mode a rebuild always asks for them (numbers, even
    // empty), so TestDisk says what it worked out.
    function prepare(action, extra) {
        if (busy !== null || ready !== null)
            return
        const drive = action === "mbr_code" || action === "delete_table"
        const p = part
        const key = drive ? path + "|drive" : partKey
        const params = drive ? { path: path, action: action } : Object.assign(partitionParams(p), { action: action })
        if (action === "rebuild" && (AppSettings.expertMode || extra)) {
            params.numbers = extra && extra.numbers ? extra.numbers : {}
            if (extra && extra.answers && Object.keys(extra.answers).length > 0)
                params.answers = extra.answers
        } else if (action === "repair_mft" && extra) {
            params.answers = extra.answers
        }
        // The MFT's two choices come back when the one prepared here is discarded.
        const choice = action === "repair_mft" && extra ? outcomes[key] : undefined
        outcomes = put(outcomes, key, undefined)
        const id = Engine.stageRepair(params)
        if (id > 0)
            preparing = put(preparing, path, { id: id, key: key, action: action, part: drive ? null : p, treatAs: params.treat_as || "", choice: choice })
    }
    // The rebuild again with other Expert settings, in place of the one prepared here.
    function rebuildWith(numbers, answers) {
        if (busy !== null || (ready !== null && !readyHere))
            return
        if (readyHere)
            discard()
        prepare("rebuild", { numbers: numbers, answers: answers })
    }
    function stopPreparing() {
        if (busy !== null)
            Engine.stopJob(busy.id)
    }
    function prepareEnded(at, was, f) {
        if (f.result === "completed" && f.changed) {
            prepared = put(prepared, at, { key: was.key, part: was.part, action: was.action, treatAs: was.treatAs, choice: was.choice, finished: f })
            // The drive's name, as the Partitions tab's entry has it.
            const name = source && at === path ? Theme.sourceName(source) : (Desktop.fileName(at) || at)
            Engine.setPending(at + "#repair", { path: at, name: name, what: "repair", changes: 1, tab: "repair",
                                                readOnly: at === path && tab.ewfImage })
            readPreview(at)
            if (at === path)
                Qt.callLater(() => {
                    const card = was.key === at + "|drive" ? preparedDrive : preparedPart
                    if (!card.visible)
                        return
                    tab.revealWanted(card, card)
                    card.focusReview()
                    Accessible.announce((tab.reviewOnly ? qsTr("Prepared: %1. Nothing is written here.")
                                                        : qsTr("Prepared: %1. Nothing is written yet.")).arg(Theme.repairName(was.action)))
                })
            return
        }
        const said = (f.messages || []).join(" ").trim()
        const mft = was.action === "repair_mft" ? R.mftChoice(f) : null
        const words = mft !== null
            ? { tone: "warn", mft: mft,
                title: mft.copies === "both" ? qsTr("TestDisk can't tell which copy of the MFT is right")
                                             : qsTr("TestDisk can't read the files with either copy of the MFT"),
                text: (mft.copies === "both"
                       ? qsTr("It reads the partition's files with the MFT and with its mirror, but the two differ. Nothing was changed. If the partition opens in Windows, let Windows check it instead (chkdsk).")
                       : qsTr("The MFT and its mirror both look damaged. Nothing was changed. Copy what you can off the partition first: Deep scan finds files without the MFT."))
                      + (mft.asks ? "" : " " + qsTr("Expert mode (in Salvor's Settings) lets you choose which copy to keep.")) }
            : f.result === "completed" && said.length > 0 && f.numbers
            ? { tone: "warn", title: qsTr("TestDisk built nothing with these settings"),
                text: qsTr("It said: “%1”. Fill in a setting below it couldn't work out, or change one you know is wrong, and rebuild.").arg(said) }
            : f.result === "completed" && said.length > 0
            ? { tone: "warn", title: qsTr("TestDisk made no change"), text: qsTr("It said: “%1”.").arg(said) }
            : f.result === "completed"
            ? { tone: "ok", title: qsTr("Nothing needed changing"), text: qsTr("TestDisk made no change: what it would write is on the drive already.") }
            : f.result === "stopped"
            ? { tone: "info", title: qsTr("Stopped"), text: qsTr("Nothing was changed.") }
            : f.code === "not_offered"
            ? { tone: "warn", title: qsTr("TestDisk doesn't offer that here now"), text: f.message || "" }
            : { tone: "warn", title: qsTr("The repair couldn't be prepared"), text: f.message || f.result || "" }
        // An Expert rebuild that made nothing: its settings stay, to try others.
        if (f.result === "completed" && f.numbers)
            words.finished = f
        outcomes = put(outcomes, was.key, words)
    }
    // The partition's root folder as it reads with the prepared repair.
    function readPreview(at) {
        const r = prepared[at]
        if (!r || !r.part) {
            previews = put(previews, at, undefined)
            return
        }
        previews = put(previews, at, { reading: true })
        const params = { path: at, partition: where(r.part), changes: r.finished.changes }
        if (r.treatAs)
            params.treat_as = r.treatAs
        Engine.call("list_dir", params, (reply, error) => {
            if (!tab.prepared[at] || tab.prepared[at] !== r)
                return
            tab.previews = tab.put(tab.previews, at, error && error.code ? { problem: error }
                : { entries: (reply.entries || []).filter(e => !e.deleted && e.name !== "." && e.name !== "..") })
        })
    }
    function discard() {
        if (ready !== null && ready.choice)
            outcomes = put(outcomes, ready.key, ready.choice)
        prepared = put(prepared, path, undefined)
        previews = put(previews, path, undefined)
        Engine.discardPending(path + "#repair")
    }
    // What Review changes says the repair does.
    function reviewWords(r) {
        const name = r.part ? partWords(r.part) : sourceName
        switch (r.action) {
        case "copy_from_backup": return qsTr("Only the boot sector of %1 changes: its backup is copied over it. The files on the partition aren't touched.").arg(name)
        case "copy_to_backup": return qsTr("Only the backup of %1's boot sector changes: the boot sector is copied over it. The files on the partition aren't touched.").arg(name)
        case "rebuild": return R.newRootOffer(r.finished.asked) !== null && R.newRootOffer(r.finished.asked).answer
            ? qsTr("The boot sector of %1 changes, to the one TestDisk rebuilt from what the partition holds, and TestDisk adds a new root folder in free space holding the folders it found (with their entries in the FAT). The files on the partition aren't moved.").arg(name)
            : qsTr("Only the boot sector of %1 changes, to the one TestDisk rebuilt from what the partition holds. The files on the partition aren't touched.").arg(name)
        case "repair_fat": return qsTr("The file allocation tables of %1 change: TestDisk makes its copies agree and clears entries that lead nowhere. Files whose entries are cleared may not open afterwards.").arg(name)
        case "repair_mft": {
            const kept = R.mftKept(r.finished.asked)
            const why = kept !== null && kept.chosen ? qsTr("You chose the copy to keep; TestDisk couldn't tell which is right.")
                                                     : qsTr("TestDisk could read the files with the copy it keeps.")
            return (kept !== null && kept.keep === "mirror"
                ? qsTr("Only the first records of the MFT of %1 change: the MFT's mirror is copied over them.").arg(name)
                : qsTr("Only the MFT's mirror on %1 changes: the first records of the MFT are copied over it.").arg(name)) + " " + why
        }
        case "init_root": return qsTr("The root folder of %1 is emptied. What was in it is no longer listed there; copy what you can off the partition first.").arg(name)
        case "mbr_code": return qsTr("Only the start-up code in the first sector of %1 changes. The partition table in the same sector stays as it is.").arg(name)
        case "delete_table": {
            const lost = (tab.result ? tab.result.partitions : [])
                .filter(p => p.status !== "extended" && p.status !== "extended_in_extended" && p.status !== "deleted")
                .map(p => {
                    const id = partName(p)
                    const label = p.label && p.label !== id ? " " + p.label : ""
                    return qsTr("%1 (%2, %3)").arg(id + label).arg(p.fs_name || p.fs).arg(Theme.bytes(p.size))
                })
            return (lost.length > 1
                ? qsTr("The partition table of %1 is emptied, so these disappear from the drive's map: %2.").arg(name).arg(lost.join("; "))
                : lost.length === 1
                ? qsTr("The partition table of %1 is emptied, so %2 disappears from the drive's map.").arg(name).arg(lost[0])
                : qsTr("The partition table of %1 is emptied.").arg(name))
                + " " + qsTr("Their files stay where they are, but the computer won't find them until the partitions are put back (Partitions, Quick Search). To keep a record of where they were first, use Disk tools → Save each partition's header.")
        }
        default: return ""
        }
    }
    function writtenWhat(r) {
        const name = r.part ? partWords(r.part) : sourceName
        switch (r.action) {
        case "repair_fat": return qsTr("the FAT of %1").arg(name)
        case "repair_mft": return qsTr("the MFT of %1").arg(name)
        case "init_root": return qsTr("the root folder of %1").arg(name)
        case "mbr_code": return qsTr("the start-up code of %1").arg(name)
        case "delete_table": return qsTr("the partition table of %1").arg(name)
        case "copy_to_backup": return qsTr("the backup boot sector of %1").arg(name)
        default: return qsTr("the boot sector of %1").arg(name)
        }
    }
    // What Review changes says the repair gives, from the prepared card: " Once written, …".
    function gains(r) {
        const after = r.finished.after || null
        const label = kind === "hfs" ? qsTr("volume header") : qsTr("boot sector")
        const boot = after && after.boot ? (after.boot === "ok" ? qsTr("good") : qsTr("damaged")) : ""
        const n = preview && preview.entries ? preview.entries.length : 0
        const items = qsTr("%n items", "", n)
        if (boot.length > 0 && n > 0)
            return " " + qsTr("Once written, TestDisk reads the %1 as %2, and Salvor reads %3 in the partition's root folder.").arg(label).arg(boot).arg(items)
        if (boot.length > 0)
            return " " + qsTr("Once written, TestDisk reads the %1 as %2.").arg(label).arg(boot)
        if (n > 0)
            return " " + qsTr("Once written, Salvor reads %1 in the partition's root folder.").arg(items)
        return ""
    }
    function review() {
        const r = ready
        if (r === null)
            return
        const after = r.finished.after || null
        reviewDialog.showStaged(path, source, { changes: r.finished.changes, lines: after ? after.lines : [] }, {
            lead: reviewWords(r) + gains(r),
            writeText: r.action === "mbr_code" ? qsTr("Write start-up code")
                : r.action === "delete_table" ? qsTr("Delete the partition table") : qsTr("Write the repair"),
            what: writtenWhat(r),
            pending: path + "#repair",
            tool: Theme.repairTool(r.action)
        })
    }
    function written(r, result) {
        prepared = put(prepared, path, undefined)
        previews = put(previews, path, undefined)
        writtenRepairs = put(writtenRepairs, path, { id: lastWrite !== null ? lastWrite.id : -1, key: r.key,
                                                     what: writtenWhat(r), bytes: result.written })
        // A boot sector put back or rebuilt says which filesystem it is again: TestDisk
        // needs no Type.
        if (r.action === "copy_from_backup" || r.action === "rebuild")
            types = put(types, r.key, undefined)
        noted(qsTr("Wrote %1 (%2). The sectors it replaced are in %3").arg(writtenWhat(r)).arg(Theme.bytes(result.written)).arg(result.backup), true)
        forgetDrive(path)
        reopen()
    }

    // ---- ext superblocks ------------------------------------------------------------------------
    function findSuperblocks() {
        const key = partKey
        const p = part
        const stamp = ++stamps
        supers = put(supers, key, { finding: true, stamp: stamp })
        Engine.call("ext_superblocks", partitionParams(p), (reply, error) => {
            if (!tab.supers[key] || tab.supers[key].stamp !== stamp)
                return
            tab.supers = tab.put(tab.supers, key, error && error.code ? { problem: error } : { result: reply })
        })
    }

    // ---- what search brings you to ------------------------------------------------------------
    // Brought to the boot sector (by search, or from the guide): the way on focused once
    // the check shows it, so the keyboard starts there.
    property string focusedFor: ""
    function focusMarked() {
        if (!visible || marked !== "boot" || focusedFor === highlight)
            return
        const target = tab.typeNeeded && treatButton.visible ? treatButton : suggestedButton.visible ? suggestedButton : null
        if (target === null)
            return
        focusedFor = highlight
        Qt.callLater(() => target.forceActiveFocus(Qt.TabFocusReason))
    }
    onMarkedChanged: {
        if (marked.length === 0)
            focusedFor = ""
        // Opened again even after it was closed by hand (which ends its binding).
        if (marked === "drive")
            wholeDrive.open = true
        focusMarked()
    }
    readonly property string marked: {
        switch (highlight) {
        case "repair.boot-sectors": return "boot"
        case "repair.boot-to-backup": case "repair.backup-to-boot": case "repair.rebuild-boot":
        case "repair.fat-tables": case "repair.init-root": case "repair.mft": case "repair.rebuild-expert": return "repairs"
        case "repair.dump": return "sectors"
        case "repair.rebuild-preview": return "prepared"
        case "repair.ext-superblocks": return "superblocks"
        case "repair.mbr-code": case "repair.delete-table": return "drive"
        default: return ""
        }
    }

    // ---- pieces -----------------------------------------------------------------------------
    component Note: Text {
        Layout.fillWidth: true
        font.family: Theme.sans
        font.pixelSize: 13
        color: Theme.text2
        wrapMode: Text.Wrap
    }
    // A change to the whole drive (TestDisk's MBR Code or Delete): what it does, and Prepare.
    // Both are for MBR (Intel) tables only, as in TestDisk.
    component DriveAction: Rectangle {
        id: act
        property string action: ""
        property string note: ""
        property bool expert: false
        Layout.fillWidth: true
        implicitHeight: actLine.implicitHeight + 20
        radius: 4
        color: Theme.field
        border.width: 1
        border.color: Theme.line
        RowLayout {
            id: actLine
            x: 14
            y: 10
            width: parent.width - 28
            spacing: 14
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 3
                RowLayout {
                    spacing: 8
                    Text {
                        text: Theme.repairName(act.action)
                        font.family: Theme.sans
                        font.pixelSize: 14
                        font.weight: Font.Medium
                        color: Theme.text
                    }
                    Text {
                        text: Theme.repairTool(act.action)
                        font.family: Theme.mono
                        font.pixelSize: 11
                        color: Theme.text3
                    }
                    Tag {
                        visible: act.expert
                        text: qsTr("Expert")
                    }
                }
                Note {
                    text: tab.tableType === "intel" ? act.note
                        : qsTr("Only for drives with an MBR partition table: this one has %1.").arg(tab.result && tab.result.table ? tab.result.table.name : "")
                }
            }
            SButton {
                Layout.alignment: Qt.AlignVCenter
                visible: tab.tableType === "intel"
                text: qsTr("Prepare…")
                enabled: tab.busy === null && tab.ready === null && Engine.state === Engine.Ready
                Accessible.name: qsTr("Prepare: %1").arg(Theme.repairName(act.action))
                Accessible.description: tab.prepareWords
                onClicked: tab.prepare(act.action)
            }
        }
    }
    component Mark: Rectangle {
        property string name: ""
        visible: tab.marked === name
        implicitWidth: 3
        implicitHeight: 14
        color: Theme.accent
    }
    component Heading: RowLayout {
        id: heading
        property string text: ""
        property string tool: ""
        property string mark: ""
        spacing: 8
        Mark { name: heading.mark }
        SectionLabel { text: heading.text }
        Item { Layout.fillWidth: true }
        Text {
            visible: heading.tool.length > 0
            text: heading.tool
            font.family: Theme.mono
            font.pixelSize: 11
            color: Theme.text3
        }
    }
    // One copy of the boot sector: an LED, what it is, how it reads, where it is.
    component CopyLine: RowLayout {
        id: copyLine
        property string label: ""
        property string status: ""   // ok, bad, or "" for no copy
        property var sector: null
        spacing: 10
        Accessible.role: Accessible.StaticText
        Accessible.name: label + ": " + statusText.text
        Led {
            Layout.preferredWidth: 8
            Layout.preferredHeight: 8
            glow: false
            hollow: copyLine.status === ""
            color: copyLine.status === "ok" ? Theme.ok : copyLine.status === "bad" ? Theme.warn : Theme.idle
        }
        Text {
            Layout.preferredWidth: 150
            text: copyLine.label
            font.family: Theme.sans
            font.pixelSize: 13
            color: Theme.text
        }
        Text {
            id: statusText
            Layout.preferredWidth: 120
            text: copyLine.status === "ok" ? qsTr("Good") : copyLine.status === "bad" ? qsTr("Damaged") : qsTr("None kept")
            font.family: Theme.sans
            font.pixelSize: 13
            font.weight: copyLine.status === "bad" ? Font.DemiBold : Font.Normal
            color: copyLine.status === "" ? Theme.text3 : Theme.text
        }
        Text {
            Layout.fillWidth: true
            visible: copyLine.sector !== null
            text: copyLine.sector ? qsTr("at byte %1").arg(Theme.grouped(copyLine.sector.offset)) : ""
            font.family: Theme.mono
            font.pixelSize: 12
            color: Theme.text3
            elide: Text.ElideRight
        }
    }
    // A sector as a hex view.
    component Dump: Rectangle {
        id: dump
        property var sector: null
        property var marks: []
        readonly property var rows: sector && sector.bytes ? R.dumpRows(sector.bytes, sector.offset, 64) : ({ rows: [], more: false })
        Layout.fillWidth: true
        implicitHeight: dumpColumn.implicitHeight + 16
        radius: 4
        color: Theme.field
        border.width: 1
        border.color: Theme.line
        clip: true
        ColumnLayout {
            id: dumpColumn
            x: 10
            y: 8
            width: parent.width - 20
            spacing: 0
            Text {
                visible: dump.sector !== null && !dump.sector.bytes
                text: qsTr("This copy couldn't be read.")
                font.family: Theme.sans
                font.pixelSize: 12
                color: Theme.text2
            }
            Repeater {
                model: dump.rows.rows
                delegate: Text {
                    id: dumpRow
                    required property var modelData
                    readonly property bool differs: dumpRow.modelData.zeros === undefined && dump.marks.indexOf(dumpRow.modelData.offset - dump.sector.offset) >= 0
                    textFormat: Text.PlainText
                    text: dumpRow.modelData.zeros !== undefined
                        ? Theme.grouped(dumpRow.modelData.offset).padStart(11, " ") + "  " + qsTr("%n bytes of zeros", "", dumpRow.modelData.zeros * 16)
                        : Theme.grouped(dumpRow.modelData.offset).padStart(11, " ") + "  " + dumpRow.modelData.hex + "  " + dumpRow.modelData.text
                    font.family: Theme.mono
                    font.pixelSize: 12
                    font.weight: dumpRow.differs ? Font.DemiBold : Font.Normal
                    color: dumpRow.modelData.zeros !== undefined ? Theme.text3 : dumpRow.differs ? Theme.text : Theme.text2
                }
            }
            Text {
                visible: dump.rows.more
                text: qsTr("…and more.")
                font.family: Theme.sans
                font.pixelSize: 12
                color: Theme.text3
            }
        }
    }
    // A block of TestDisk's own text.
    component Lines: Rectangle {
        id: linesBox
        property var lines: []
        Layout.fillWidth: true
        implicitHeight: linesText.implicitHeight + 16
        radius: 4
        color: Theme.field
        border.width: 1
        border.color: Theme.line
        Text {
            id: linesText
            x: 10
            y: 8
            width: parent.width - 20
            text: linesBox.lines.join("\n")
            font.family: Theme.mono
            font.pixelSize: 12
            color: Theme.text
            wrapMode: Text.Wrap
        }
    }

    // ---- intro --------------------------------------------------------------------------------
    RowLayout {
        Layout.fillWidth: true
        spacing: 10
        Text {
            text: qsTr("Repair")
            font.family: Theme.sans
            font.pixelSize: 18
            font.weight: Font.DemiBold
            color: Theme.text
            Accessible.role: Accessible.Heading
        }
        Tag { text: "TestDisk · Advanced" }
    }
    Note {
        Layout.maximumWidth: 760
        Layout.topMargin: -8
        text: tab.ewfImage ? qsTr("Check a partition's boot sector, the record the system reads first to open it, against its backup, and see what TestDisk would put right.")
            : tab.reviewOnly ? qsTr("Check a partition's boot sector, the record the system reads first to open it, against its backup, and see what TestDisk would put right. Each repair is prepared and shown to you; here nothing is written.")
            : qsTr("Check a partition's boot sector, the record the system reads first to open it, against its backup, and put right what TestDisk can. Each repair is prepared and shown to you first; nothing is written until you press Write.")
    }
    Callout {
        Layout.fillWidth: true
        Layout.maximumWidth: 760
        visible: tab.ewfImage
        tone: "info"
        title: qsTr("Salvor only reads E01 images")
        text: qsTr("Repairs can be prepared and looked at here, but never written into an E01. To repair what's in it, make a plain copy with Create image, open the copy and repair that.")
        SButton {
            text: qsTr("Make a plain copy…")
            Accessible.description: qsTr("Opens Create image, to copy this E01 to a plain image file that can be written")
            onClicked: tab.openTab("create-image")
        }
    }

    // ---- choose a partition --------------------------------------------------------------------
    ColumnLayout {
        Layout.fillWidth: true
        visible: tab.part === null
        spacing: 8
        SectionLabel { text: qsTr("Which partition") }
        Repeater {
            model: tab.parts
            delegate: AbstractButton {
                id: option
                HandCursor {}
                required property var modelData
                Layout.fillWidth: true
                hoverEnabled: true
                padding: 8
                leftPadding: 12
                rightPadding: 12
                text: tab.partName(modelData)
                Accessible.role: Accessible.Button
                Accessible.name: text + ", " + tab.partText(modelData)
                onClicked: tab.select(modelData.index)
                background: Rectangle {
                    radius: 4
                    color: option.hovered ? Theme.hover : Theme.field
                    border.width: option.visualFocus ? 2 : 1
                    border.color: option.visualFocus ? Theme.focus : Theme.line
                }
                contentItem: RowLayout {
                    spacing: 10
                    Rectangle {
                        implicitWidth: 4
                        implicitHeight: 16
                        radius: 1
                        color: Theme.fsColor(option.modelData.fs)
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
                        text: tab.partText(option.modelData)
                        font.family: Theme.sans
                        font.pixelSize: 13
                        color: Theme.text2
                        elide: Text.ElideRight
                    }
                }
            }
        }
        Note {
            visible: tab.parts.length > 0
            text: qsTr("You can also pick a partition on the map above. A partition a search found has to be written to the table first (Partitions); then it can be repaired here.")
            font.pixelSize: 12
            color: Theme.text3
        }
        Callout {
            Layout.fillWidth: true
            visible: tab.result !== null && tab.parts.length === 0
            tone: "info"
            title: qsTr("There are no partitions to repair")
            text: qsTr("The drive's table lists none. The Partitions tab looks for lost ones; once they're written back, their boot sectors can be checked here.")
            SButton {
                text: qsTr("Go to Partitions")
                onClicked: tab.openTab("partitions")
            }
        }
    }

    // ---- the partition chosen ---------------------------------------------------------------------
    ColumnLayout {
        id: chosen
        Layout.fillWidth: true
        visible: tab.part !== null
        spacing: 14

        RowLayout {
            Layout.fillWidth: true
            spacing: 10
            Rectangle {
                implicitWidth: 4
                implicitHeight: 18
                radius: 1
                color: tab.part ? Theme.fsColor(tab.part.fs) : "transparent"
            }
            Text {
                text: tab.part ? tab.partName(tab.part) : ""
                font.family: Theme.mono
                font.pixelSize: 14
                font.weight: Font.Medium
                color: Theme.text
            }
            Text {
                Layout.fillWidth: true
                text: tab.part ? tab.partText(tab.part) : ""
                font.family: Theme.sans
                font.pixelSize: 13
                color: Theme.text2
                elide: Text.ElideRight
            }
            SButton {
                kind: "quiet"
                text: qsTr("Another partition")
                onClicked: tab.select(-1)
            }
        }

        Text {
            visible: tab.check !== null && tab.check.checking === true
            text: qsTr("TestDisk is reading the boot sector…")
            font.family: Theme.sans
            font.pixelSize: 13
            color: Theme.text2
        }
        Callout {
            Layout.fillWidth: true
            visible: tab.check !== null && tab.check.problem !== undefined
            announced: true
            tone: "warn"
            title: qsTr("TestDisk couldn't read this partition")
            text: tab.check && tab.check.problem ? tab.check.problem.message : ""
            SButton {
                text: qsTr("Try again")
                onClicked: tab.checkPart(true)
            }
        }

        // No boot sector screen: say why, and where to go instead.
        Callout {
            Layout.fillWidth: true
            visible: tab.bootState !== null && !tab.bootState.kind
            tone: "info"
            title: qsTr("TestDisk has no boot sector repair for this partition")
            text: tab.part && tab.part.fs !== "unknown"
                ? qsTr("It repairs the boot sectors of FAT, exFAT and NTFS, HFS volume headers and ext superblocks, and this one holds %1. Deep scan finds files on any partition.").arg(tab.part.fs_name || tab.part.fs)
                : qsTr("TestDisk can't tell what this partition holds: its type and its first sectors don't say. If you know, Treat as… tells it; Deep scan finds files without it.")
            SButton {
                text: qsTr("Treat as…")
                onClicked: treatAsDialog.ask(tab.part, tab.treatAs)
            }
            SButton {
                text: qsTr("Go to Deep scan")
                onClicked: tab.openTab("deep-scan")
            }
        }

        // ---- the boot sector and its backup ----
        ColumnLayout {
            Layout.fillWidth: true
            visible: tab.bootState !== null && tab.bootState.boot !== undefined
            spacing: 10
            Heading {
                Layout.fillWidth: true
                mark: "boot"
                text: tab.kind === "hfs" ? qsTr("Volume header") : qsTr("Boot sector")
                tool: tab.kind === "hfs" ? "TestDisk · Superblock" : "TestDisk · Boot"
            }
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: copies.implicitHeight + 24
                radius: 4
                color: Theme.panel
                border.width: 1
                border.color: Theme.line
                ColumnLayout {
                    id: copies
                    x: 14
                    y: 12
                    width: parent.width - 28
                    spacing: 6
                    CopyLine {
                        Layout.fillWidth: true
                        label: tab.kind === "hfs" ? qsTr("Volume header") : qsTr("Boot sector")
                        status: tab.bootState ? tab.bootState.boot || "" : ""
                        sector: tab.bootState && tab.bootState.sectors && tab.bootState.sectors.length > 0 ? tab.bootState.sectors[0] : null
                    }
                    CopyLine {
                        Layout.fillWidth: true
                        label: qsTr("Backup")
                        status: tab.bootState ? tab.bootState.backup || "" : ""
                        sector: tab.bootState && tab.bootState.sectors && tab.bootState.sectors.length > 1 ? tab.bootState.sectors[1] : null
                    }
                    Rectangle {
                        Layout.fillWidth: true
                        Layout.topMargin: 4
                        Layout.bottomMargin: 2
                        implicitHeight: 1
                        color: Theme.line
                    }
                    Note {
                        color: Theme.text
                        text: {
                            const name = tab.part ? tab.partWords(tab.part) : ""
                            switch (tab.health) {
                            case "ok":
                                return tab.bootState.backup === "ok"
                                    ? qsTr("Both copies are good and the same, so nothing here needs repairing. If %1 still won't open, the damage is further in: see what the Files tab can read of it first.").arg(name)
                                    : qsTr("The boot sector is good, so nothing here needs repairing. This filesystem keeps no backup of it.")
                            case "differ":
                                return qsTr("Both copies are good, but they aren't the same. That's often harmless (the system updates one and not the other), but if %1 won't open, one of them is out of date.").arg(name)
                            case "backup":
                                return qsTr("The boot sector is good, but its backup is damaged. %1 opens; copying the boot sector over the backup gives it a good spare again.").arg(name)
                            case "bad":
                                return tab.bootState.backup === "ok"
                                    ? qsTr("The boot sector is damaged, so the system can't open %1, but its backup is good. Putting the backup back is the usual fix.").arg(name)
                                    : qsTr("The boot sector is damaged and there's no good backup, so the system can't open %1. TestDisk can rebuild it from what the partition still holds.").arg(name)
                            default:
                                return ""
                            }
                        }
                    }
                    RowLayout {
                        Layout.topMargin: 6
                        visible: tab.suggestedNow
                        spacing: 12
                        SButton {
                            id: suggestedButton
                            kind: "primary"
                            onVisibleChanged: tab.focusMarked()
                            text: qsTr("%1…").arg(Theme.repairName(tab.suggested))
                            Accessible.name: qsTr("Prepare: %1").arg(Theme.repairName(tab.suggested))
                            Accessible.description: tab.prepareWords
                            onClicked: tab.prepare(tab.suggested)
                        }
                        Note {
                            Layout.fillWidth: false
                            font.pixelSize: 12
                            color: Theme.text2
                            text: tab.reviewOnly ? qsTr("Prepared, then shown to you.")
                                : qsTr("Prepared and shown to you first: nothing is written until you press Write.")
                        }
                    }
                }
            }

            // TestDisk doesn't know the filesystem: it offers less until told.
            Callout {
                Layout.fillWidth: true
                visible: tab.bootState !== null && tab.bootState.fs_known === false && tab.treatAs.length === 0
                tone: "warn"
                title: qsTr("TestDisk can't tell which filesystem this is")
                text: tab.kind === "fat32" && tab.bootState.backup === "ok"
                    ? qsTr("The boot sector that would say is the damaged one, so TestDisk won't put the backup back until it knows. The partition's type says FAT32.")
                    : qsTr("The boot sector that would say is the damaged one, so TestDisk offers less until it knows. If you know what the partition held, tell it.")
                SButton {
                    id: treatButton
                    visible: tab.kind === "fat32" || tab.kind === "ntfs" || tab.kind === "exfat"
                    kind: tab.typeNeeded ? "primary" : "default"
                    onVisibleChanged: tab.focusMarked()
                    text: tab.kind === "fat32" ? qsTr("Treat it as FAT32") : tab.kind === "ntfs" ? qsTr("Treat it as NTFS") : qsTr("Treat it as exFAT")
                    onClicked: tab.chooseType(tab.kind)
                }
                SButton {
                    text: qsTr("Treat as…")
                    onClicked: treatAsDialog.ask(tab.part, tab.treatAs)
                }
            }
            RowLayout {
                Layout.fillWidth: true
                visible: tab.treatAs.length > 0
                spacing: 10
                Text {
                    Layout.fillWidth: true
                    text: qsTr("Read as %1, as you chose (TestDisk's Type). Choosing writes nothing.").arg(tab.typeName(tab.treatAs))
                    font.family: Theme.sans
                    font.pixelSize: 12
                    color: Theme.text2
                    wrapMode: Text.Wrap
                }
                SButton {
                    kind: "link"
                    font.pixelSize: 12
                    text: qsTr("Read it as it is")
                    onClicked: tab.chooseType("")
                }
            }
        }

        // ---- what TestDisk offers: in view when something needs repairing; behind a
        // closed disclosure when nothing does, so a healthy partition isn't repaired by
        // mistake ----
        readonly property bool needed: (tab.health === "bad" || tab.health === "backup" || tab.health === "differ") && !tab.typeNeeded
        Heading {
            Layout.fillWidth: true
            visible: tab.offered.length > 0 && chosen.needed
            mark: "repairs"
            text: qsTr("Repairs TestDisk offers")
        }
        Disclosure {
            id: otherRepairs
            Layout.fillWidth: true
            visible: tab.offered.length > 0 && !chosen.needed
            title: qsTr("Repairs TestDisk offers")
            note: tab.typeNeeded ? qsTr("the usual fix comes once TestDisk knows the filesystem") : qsTr("none needed now")
            open: tab.marked === "repairs"
        }
        ColumnLayout {
            Layout.fillWidth: true
            visible: tab.offered.length > 0 && (chosen.needed || otherRepairs.open)
            spacing: 8
            Repeater {
                model: tab.offered
                delegate: Rectangle {
                    id: repairRow
                    required property string modelData
                    readonly property bool suggested: tab.suggested === modelData
                    readonly property bool risky: modelData === "repair_fat" || modelData === "init_root"
                    Layout.fillWidth: true
                    implicitHeight: repairLine.implicitHeight + 20
                    radius: 4
                    color: Theme.field
                    border.width: 1
                    border.color: suggested ? Theme.buttonLine : Theme.line
                    RowLayout {
                        id: repairLine
                        x: 14
                        y: 10
                        width: parent.width - 28
                        spacing: 14
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 3
                            RowLayout {
                                spacing: 8
                                Text {
                                    text: Theme.repairName(repairRow.modelData)
                                    font.family: Theme.sans
                                    font.pixelSize: 14
                                    font.weight: Font.Medium
                                    color: Theme.text
                                }
                                Text {
                                    text: Theme.repairTool(repairRow.modelData)
                                    font.family: Theme.mono
                                    font.pixelSize: 11
                                    color: Theme.text3
                                }
                                Tag {
                                    visible: repairRow.suggested
                                    text: qsTr("Suggested")
                                    ink: Theme.text
                                }
                                Tag {
                                    visible: repairRow.modelData === "init_root"
                                    text: qsTr("Expert")
                                }
                            }
                            Note {
                                text: {
                                    switch (repairRow.modelData) {
                                    case "copy_from_backup": return qsTr("Copies the backup over the damaged boot sector, so the system can open the partition again.")
                                    case "copy_to_backup": return qsTr("Copies the boot sector over its backup, so the backup is a good spare again.")
                                    case "rebuild": return qsTr("TestDisk works out a new boot sector from what the partition holds (where its tables are, its cluster size). You see what it reads with it before anything is written.")
                                        + " " + (AppSettings.expertMode ? qsTr("In Expert mode you also see the settings it used, and can change them.")
                                                 : qsTr("Expert mode (in Salvor's Settings) shows the settings it uses, to change them."))
                                    case "repair_fat": return qsTr("Makes the two copies of the file allocation table agree and clears entries that lead nowhere. TestDisk calls it dangerous: copy what you can off the partition first.")
                                    case "repair_mft": return qsTr("The MFT lists every file on NTFS, and NTFS keeps a mirror of its first records. TestDisk copies whichever it can read the files with over the other.")
                                    case "init_root": return qsTr("Empties a root folder full of broken entries so the partition opens again. What was in the root is no longer listed; copy what you can first.")
                                    default: return ""
                                    }
                                }
                            }
                        }
                        SButton {
                            Layout.alignment: Qt.AlignVCenter
                            text: qsTr("Prepare…")
                            enabled: tab.busy === null && tab.ready === null && Engine.state === Engine.Ready
                                     && !(repairRow.modelData === "rebuild" && tab.settingsOffered)
                            Accessible.name: qsTr("Prepare: %1").arg(Theme.repairName(repairRow.modelData))
                            Accessible.description: tab.prepareWords
                            onClicked: tab.prepare(repairRow.modelData)
                        }
                    }
                }
            }
            Note {
                visible: tab.ready !== null && !tab.readyHere
                font.pixelSize: 12
                color: Theme.text3
                text: (tab.reviewOnly ? qsTr("A repair is prepared on this drive (%1). Discard it before preparing another.")
                                      : qsTr("A repair is waiting to be written on this drive (%1). Write it or discard it before preparing another."))
                    .arg(tab.ready && tab.ready.part ? tab.partWords(tab.ready.part) : tab.sourceName)
            }
        }

        // ---- a repair being prepared, or prepared ----
        Rectangle {
            Layout.fillWidth: true
            visible: tab.busy !== null && tab.busy.key === tab.partKey
            onVisibleChanged: if (visible && tab.busy)
                Accessible.announce(Theme.repairDoing(tab.busy.action) + "…")
            implicitHeight: busyRow.implicitHeight + 24
            radius: 4
            color: Theme.panel
            border.width: 1
            border.color: Theme.line
            RowLayout {
                id: busyRow
                x: 14
                y: 12
                width: parent.width - 28
                spacing: 12
                Led {
                    Layout.preferredWidth: 8
                    Layout.preferredHeight: 8
                    Layout.alignment: Qt.AlignTop
                    Layout.topMargin: 6
                    color: Theme.accent
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 2
                    Text {
                        text: tab.busy ? Theme.repairDoing(tab.busy.action) + "…" : ""
                        font.family: Theme.sans
                        font.pixelSize: 14
                        font.weight: Font.Medium
                        color: Theme.text
                    }
                    Text {
                        text: tab.busyJob ? Theme.repairJobProgress(tab.busyJob) : qsTr("Starting…")
                        font.family: Theme.sans
                        font.pixelSize: 12
                        color: Theme.text2
                    }
                }
                SButton {
                    text: qsTr("Stop")
                    enabled: tab.busyJob !== null && tab.busyJob.state === "running"
                    onClicked: tab.stopPreparing()
                }
            }
        }
        Callout {
            Layout.fillWidth: true
            visible: tab.outcomes[tab.partKey] !== undefined
            announced: true
            tone: tab.outcomes[tab.partKey] ? tab.outcomes[tab.partKey].tone : "info"
            title: tab.outcomes[tab.partKey] ? tab.outcomes[tab.partKey].title : ""
            text: tab.outcomes[tab.partKey] ? tab.outcomes[tab.partKey].text : ""
        }
        // Repair the MFT in Expert mode, when TestDisk can't tell: its two choices.
        ColumnLayout {
            id: mftChoice
            readonly property var choice: tab.outcomes[tab.partKey] && tab.outcomes[tab.partKey].mft ? tab.outcomes[tab.partKey].mft : null
            Layout.fillWidth: true
            visible: choice !== null && choice.asks && AppSettings.expertMode
            spacing: 8
            RowLayout {
                spacing: 8
                SectionLabel { text: qsTr("Choose the copy to keep") }
                Tag { text: qsTr("Expert") }
            }
            Note { text: qsTr("Salvor prepares your choice and shows the files in the root folder as they'd read with it. Nothing is written until you press Write, so you can look at one, discard it, and look at the other.") }
            Flow {
                Layout.fillWidth: true
                spacing: 8
                SButton {
                    text: qsTr("Keep the MFT…")
                    enabled: tab.busy === null && tab.ready === null && Engine.state === Engine.Ready
                    Accessible.description: qsTr("Copies the MFT over its mirror (Fix MFT mirror using MFT). %1").arg(tab.prepareWords)
                    onClicked: tab.prepare("repair_mft", { answers: R.mftAnswers("mft") })
                }
                SButton {
                    text: qsTr("Keep the mirror…")
                    enabled: tab.busy === null && tab.ready === null && Engine.state === Engine.Ready
                    Accessible.description: qsTr("Copies the mirror over the MFT (Fix MFT using MFT mirror). %1").arg(tab.prepareWords)
                    onClicked: tab.prepare("repair_mft", { answers: R.mftAnswers("mirror") })
                }
            }
        }
        ColumnLayout {
            Layout.fillWidth: true
            visible: outcomeSettings.finished !== null
            spacing: 10
            RowLayout {
                spacing: 8
                SectionLabel { text: qsTr("Settings TestDisk tried") }
                Tag { text: qsTr("Expert") }
            }
            RebuildSettings {
                id: outcomeSettings
                Layout.fillWidth: true
                finished: tab.outcomes[tab.partKey] && tab.outcomes[tab.partKey].finished ? tab.outcomes[tab.partKey].finished : null
                sectorSize: tab.source ? tab.source.sector_size : 512
                built: false
                replaces: false
                busy: tab.busy !== null || tab.ready !== null
                onRebuild: (numbers, answers) => tab.rebuildWith(numbers, answers)
            }
        }
        Prepared {
            id: preparedPart
            Layout.fillWidth: true
            visible: tab.readyHere
        }
        Written {
            Layout.fillWidth: true
            visible: tab.wroteNow !== null && tab.wroteNow.key === tab.partKey
        }

        // ---- TestDisk's own view, and the sectors ----
        Disclosure {
            Layout.fillWidth: true
            visible: tab.bootState !== null && tab.bootState.lines !== undefined && tab.bootState.lines.length > 0
            title: qsTr("TestDisk's own view")
            note: qsTr("its boot sector screen, as it shows it")
            open: AppSettings.expertMode
            Lines { lines: tab.bootState && tab.bootState.lines ? tab.bootState.lines : [] }
        }
        Disclosure {
            Layout.fillWidth: true
            visible: tab.bootState !== null && tab.bootState.sectors !== undefined && tab.bootState.sectors.length > 0
            title: qsTr("The sectors, byte by byte")
            note: tab.bootState && tab.bootState.sectors && tab.bootState.sectors.length > 1 ? qsTr("both copies; rows where they differ are in bold") : qsTr("TestDisk's Dump")
            Mark { name: "sectors" }
            Repeater {
                model: tab.bootState && tab.bootState.sectors ? tab.bootState.sectors : []
                delegate: ColumnLayout {
                    id: sectorBox
                    required property var modelData
                    required property int index
                    Layout.fillWidth: true
                    spacing: 4
                    SectionLabel {
                        text: (sectorBox.index === 0 ? (tab.kind === "hfs" ? qsTr("Volume header") : qsTr("Boot sector")) : qsTr("Backup"))
                            + " · " + qsTr("at byte %1").arg(Theme.grouped(sectorBox.modelData.offset))
                    }
                    Dump {
                        sector: sectorBox.modelData
                        marks: tab.bootState.sectors.length > 1 ? R.differingRows(tab.bootState.sectors[0].bytes, tab.bootState.sectors[1].bytes) : []
                    }
                }
            }
            Note {
                font.pixelSize: 12
                text: qsTr("Offsets are in bytes from the start of the drive.")
            }
        }

        // ---- ext superblocks ----
        ColumnLayout {
            Layout.fillWidth: true
            visible: tab.kind === "ext"
            spacing: 10
            Heading {
                Layout.fillWidth: true
                mark: "superblocks"
                text: qsTr("Backup superblocks")
                tool: "TestDisk · Superblock"
            }
            Note {
                Layout.maximumWidth: 760
                text: qsTr("ext2, ext3 and ext4 keep copies of their superblock, the record of how the filesystem is laid out, further into the partition. When the first one is damaged and the system can't open the partition, fsck can repair it from a copy.")
            }
            RowLayout {
                visible: tab.supersHere === null || tab.supersHere.problem !== undefined
                spacing: 10
                SButton {
                    kind: "primary"
                    text: qsTr("Find the copies")
                    enabled: Engine.state === Engine.Ready
                    onClicked: tab.findSuperblocks()
                }
                Note {
                    Layout.fillWidth: false
                    text: qsTr("Only reads.")
                    color: Theme.text3
                }
            }
            Text {
                visible: tab.supersHere !== null && tab.supersHere.finding === true
                text: qsTr("TestDisk is looking for them…")
                font.family: Theme.sans
                font.pixelSize: 13
                color: Theme.text2
            }
            Callout {
                Layout.fillWidth: true
                visible: tab.supersHere !== null && tab.supersHere.problem !== undefined
                announced: true
                tone: "warn"
                title: qsTr("TestDisk couldn't look for them")
                text: tab.supersHere && tab.supersHere.problem ? tab.supersHere.problem.message : ""
            }
            Superblocks {
                Layout.fillWidth: true
                visible: tab.supersHere !== null && tab.supersHere.result !== undefined
                found: tab.supersHere && tab.supersHere.result ? tab.supersHere.result : null
            }
        }
    }

    // ---- the whole drive ---------------------------------------------------------------------------
    ColumnLayout {
        Layout.fillWidth: true
        Layout.topMargin: 10
        visible: tab.result !== null
        spacing: 8
        Disclosure {
            id: wholeDrive
            Layout.fillWidth: true
            title: qsTr("The whole drive")
            note: AppSettings.expertMode || tab.highlight === "repair.delete-table"
                ? qsTr("its start-up code and its partition table (TestDisk's MBR Code and Delete)")
                : qsTr("its start-up code (TestDisk's MBR Code)")
            open: tab.marked === "drive"
            Mark { name: "drive" }
            DriveAction {
                action: "mbr_code"
                note: qsTr("Replaces the start-up code in the drive's first sector with TestDisk's standard code, and keeps the partition table. For a drive that started the computer before and no longer does, once its partitions are back.")
            }
            // Rarely what recovery needs, so in Expert mode (or when search asks for it).
            DriveAction {
                action: "delete_table"
                expert: true
                visible: AppSettings.expertMode || tab.highlight === "repair.delete-table"
                note: qsTr("Empties the partition table, so every partition disappears from the drive's map; their files stay where they are. For a table so damaged that Partitions should start from nothing: Quick Search then puts back what it finds. To keep a record of where they were first, use Disk tools → Save each partition's header.")
            }
        }
        Rectangle {
            Layout.fillWidth: true
            visible: tab.busy !== null && tab.busy.key === tab.path + "|drive"
            implicitHeight: 40
            radius: 4
            color: Theme.panel
            border.width: 1
            border.color: Theme.line
            Text {
                anchors.verticalCenter: parent.verticalCenter
                x: 14
                text: tab.busy !== null ? Theme.repairDoing(tab.busy.action) + "…" : ""
                font.family: Theme.sans
                font.pixelSize: 13
                color: Theme.text2
            }
        }
        Callout {
            Layout.fillWidth: true
            visible: tab.outcomes[tab.path + "|drive"] !== undefined
            announced: true
            tone: tab.outcomes[tab.path + "|drive"] ? tab.outcomes[tab.path + "|drive"].tone : "info"
            title: tab.outcomes[tab.path + "|drive"] ? tab.outcomes[tab.path + "|drive"].title : ""
            text: tab.outcomes[tab.path + "|drive"] ? tab.outcomes[tab.path + "|drive"].text : ""
        }
        Prepared {
            id: preparedDrive
            Layout.fillWidth: true
            visible: tab.ready !== null && tab.ready.key === tab.path + "|drive"
        }
        Written {
            Layout.fillWidth: true
            visible: tab.wroteNow !== null && tab.wroteNow.key === tab.path + "|drive"
        }
    }

    // ---- a repair just written: what, and Undo ----
    component Written: Callout {
        announced: true
        tone: "ok"
        title: qsTr("The repair is written")
        text: tab.wroteNow === null ? ""
            : qsTr("Salvor wrote %1 (%2) and kept the sectors it replaced, so the write can be undone, even after Salvor restarts.")
                .arg(tab.wroteNow.what).arg(Theme.bytes(tab.wroteNow.bytes))
        SButton {
            kind: "quiet"
            text: qsTr("Undo this write…")
            Accessible.description: qsTr("Puts back the sectors this write replaced. Writes to the drive.")
            onClicked: undoDialog.ask(tab.lastWrite)
        }
    }

    // ---- a prepared repair: what it does, what TestDisk then reads, Review and write ----
    component Prepared: Rectangle {
        id: preparedBox
        readonly property var r: tab.ready
        readonly property var after: preparedBox.r && preparedBox.r.finished.after ? preparedBox.r.finished.after : null
        property alias settings: preparedSettings
        property alias settingsOpen: settingsShown.open
        implicitHeight: preparedColumn.implicitHeight + 28
        radius: 4
        color: Theme.surface
        border.width: 1
        border.color: Theme.buttonLine
        Accessible.role: Accessible.Grouping
        Accessible.name: qsTr("Prepared repair")
        function focusReview() {
            reviewButton.forceActiveFocus(Qt.TabFocusReason)
        }
        ColumnLayout {
            id: preparedColumn
            x: 16
            y: 14
            width: parent.width - 32
            spacing: 10
            RowLayout {
                spacing: 8
                Mark { name: "prepared" }
                Led {
                    Layout.preferredWidth: 8
                    Layout.preferredHeight: 8
                    glow: false
                    hollow: true
                    color: Theme.text
                }
                Text {
                    text: preparedBox.r ? qsTr("Prepared: %1").arg(Theme.repairName(preparedBox.r.action)) : ""
                    font.family: Theme.sans
                    font.pixelSize: 15
                    font.weight: Font.DemiBold
                    color: Theme.text
                    Accessible.role: Accessible.Heading
                }
            }
            Note {
                color: Theme.text
                text: (tab.reviewOnly ? qsTr("Nothing is written here. TestDisk made the change on a copy of the sectors it touches (%1).")
                                      : qsTr("Nothing has been written yet. TestDisk made the change on a copy of the sectors it touches (%1)."))
                    .arg(preparedBox.r ? Theme.bytes(preparedBox.r.finished.bytes) : "")
            }
            // How the boot sector reads with it.
            RowLayout {
                visible: preparedBox.after !== null && preparedBox.after.boot !== undefined
                spacing: 18
                Text {
                    text: tab.reviewOnly ? qsTr("With this repair:") : qsTr("Once written:")
                    font.family: Theme.sans
                    font.pixelSize: 13
                    color: Theme.text2
                }
                Repeater {
                    model: preparedBox.after && preparedBox.after.boot !== undefined
                        ? [{ label: tab.kind === "hfs" ? qsTr("Volume header") : qsTr("Boot sector"), status: preparedBox.after.boot },
                           { label: qsTr("Backup"), status: preparedBox.after.backup || "" }] : []
                    delegate: RowLayout {
                        id: afterLine
                        required property var modelData
                        spacing: 6
                        // Hollow: what TestDisk expects, not what the drive holds yet.
                        Led {
                            Layout.preferredWidth: 7
                            Layout.preferredHeight: 7
                            glow: false
                            hollow: true
                            color: afterLine.modelData.status === "ok" ? Theme.ok : afterLine.modelData.status === "bad" ? Theme.warn : Theme.idle
                        }
                        Text {
                            text: afterLine.modelData.label + ": " + (afterLine.modelData.status === "ok" ? qsTr("good") : afterLine.modelData.status === "bad" ? qsTr("damaged") : qsTr("none kept"))
                            font.family: Theme.sans
                            font.pixelSize: 13
                            color: Theme.text
                        }
                    }
                }
            }
            // The files it can see with it.
            ColumnLayout {
                Layout.fillWidth: true
                visible: tab.preview !== null
                spacing: 4
                Text {
                    Layout.fillWidth: true
                    text: !tab.preview ? ""
                        : tab.preview.reading ? qsTr("Reading the partition's files with the repair…")
                        : tab.preview.problem ? qsTr("Salvor still can't read the partition's files with this repair.")
                        : tab.preview.entries.length === 0 ? qsTr("With the repair, the partition opens, and its root folder is empty.")
                        : qsTr("With the repair, Salvor reads the partition's files: %n items in its root folder.", "", tab.preview.entries.length)
                    font.family: Theme.sans
                    font.pixelSize: 13
                    font.weight: Font.Medium
                    color: Theme.text
                    wrapMode: Text.Wrap
                }
                Note {
                    visible: tab.preview !== null && tab.preview.problem !== undefined
                    font.pixelSize: 12
                    text: tab.preview && tab.preview.problem ? tab.preview.problem.message : ""
                }
                Flow {
                    Layout.fillWidth: true
                    visible: tab.preview !== null && tab.preview.entries !== undefined && tab.preview.entries.length > 0
                    spacing: 6
                    Repeater {
                        model: tab.preview && tab.preview.entries ? tab.preview.entries.slice(0, 12) : []
                        delegate: Rectangle {
                            id: entryChip
                            required property var modelData
                            implicitWidth: entryText.implicitWidth + 14
                            implicitHeight: 22
                            radius: 3
                            color: Theme.field
                            border.width: 1
                            border.color: Theme.lineSoft
                            Text {
                                id: entryText
                                anchors.centerIn: parent
                                text: entryChip.modelData.name + (entryChip.modelData.kind === "folder" ? "/" : "")
                                font.family: Theme.mono
                                font.pixelSize: 12
                                color: Theme.text
                            }
                        }
                    }
                    Text {
                        visible: tab.preview !== null && tab.preview.entries !== undefined && tab.preview.entries.length > 12
                        height: 22
                        verticalAlignment: Text.AlignVCenter
                        text: tab.preview && tab.preview.entries ? qsTr("and %1 more").arg(tab.preview.entries.length - 12) : ""
                        font.family: Theme.sans
                        font.pixelSize: 12
                        color: Theme.text3
                    }
                }
            }
            Note {
                visible: settingsShown.visible && preparedSettings.offer !== null && !preparedSettings.offer.answer
                font.pixelSize: 12
                text: qsTr("TestDisk couldn't find the root folder. Under Settings TestDisk used, below, you can have it make a new one from the folders it found.")
            }
            // Rebuild in Expert mode: the settings TestDisk used, to change and rebuild.
            Disclosure {
                id: settingsShown
                Layout.fillWidth: true
                visible: preparedBox.r !== null && preparedBox.r.action === "rebuild" && preparedSettings.numbers.length > 0
                title: qsTr("Settings TestDisk used")
                note: preparedSettings.changed ? qsTr("changed, not rebuilt yet") : qsTr("Expert: change one and rebuild")
                open: preparedSettings.wanted
                RebuildSettings {
                    id: preparedSettings
                    Layout.fillWidth: true
                    finished: preparedBox.r && preparedBox.r.action === "rebuild" ? preparedBox.r.finished : null
                    sectorSize: tab.source ? tab.source.sector_size : 512
                    busy: tab.busy !== null
                    onRebuild: (numbers, answers) => tab.rebuildWith(numbers, answers)
                }
            }
            // What TestDisk asked on the way, and what Salvor answered.
            Disclosure {
                id: askedShown
                readonly property var asked: preparedBox.r ? preparedBox.r.finished.asked : []
                readonly property int no: asked.filter(a => !a.answer).length
                Layout.fillWidth: true
                visible: preparedBox.r !== null && askedShown.asked.length > 0
                title: qsTr("What TestDisk asked")
                note: askedShown.no > 0
                    ? (askedShown.asked.length === 1 ? qsTr("1 question, answered no")
                       : qsTr("%n questions, %1 answered no", "", askedShown.asked.length).arg(askedShown.no))
                    : qsTr("%n questions, answered yes so you can see the result", "", askedShown.asked.length)
                Repeater {
                    model: preparedBox.r ? preparedBox.r.finished.asked : []
                    delegate: Text {
                        id: askedLine
                        required property var modelData
                        Layout.fillWidth: true
                        text: askedLine.modelData.question.replace(/\s*\(Y\/N\)\s*$/, "") + " — " + (askedLine.modelData.answer ? qsTr("yes") : qsTr("no"))
                        font.family: Theme.mono
                        font.pixelSize: 12
                        color: Theme.text
                        wrapMode: Text.Wrap
                    }
                }
            }
            Disclosure {
                Layout.fillWidth: true
                visible: preparedBox.r !== null && preparedBox.r.finished.messages.length > 0
                title: qsTr("TestDisk's messages")
                Lines { lines: preparedBox.r ? preparedBox.r.finished.messages : [] }
            }
            RowLayout {
                Layout.topMargin: 4
                spacing: 10
                SButton {
                    id: reviewButton
                    // Settings changed but not rebuilt with: what's prepared isn't what they say.
                    readonly property bool waiting: settingsShown.visible && preparedSettings.changed
                    // Nor is writing the way on while the partition still can't be read with it.
                    kind: waiting || tab.reviewOnly || (tab.preview !== null && tab.preview.problem !== undefined) ? "default" : "primary"
                    enabled: !waiting
                    text: tab.reviewOnly ? qsTr("Review the changes…") : qsTr("Review and write…")
                    Accessible.description: waiting ? qsTr("Rebuild with the changed settings first, or put them back")
                        : tab.reviewOnly ? qsTr("Shows the bytes that would change; nothing is written")
                        : qsTr("Shows the bytes that change; nothing is written until you press Write there")
                    onClicked: tab.review()
                }
                SButton {
                    kind: "quiet"
                    text: qsTr("Discard this repair")
                    Accessible.description: qsTr("Forgets the prepared repair; nothing was written")
                    onClicked: tab.discard()
                }
            }
        }
    }

    // ---- ext superblocks found ----
    component CommandLine: RowLayout {
        id: commandLine
        property string command: ""
        property string name: ""
        spacing: 10
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: 34
            radius: 4
            color: Theme.field
            border.width: 1
            border.color: commandInput.activeFocus ? Theme.focus : Theme.inputLine
            TextInput {
                id: commandInput
                anchors.verticalCenter: parent.verticalCenter
                x: 10
                width: parent.width - 20
                text: commandLine.command
                readOnly: true
                selectByMouse: true
                activeFocusOnTab: true
                font.family: Theme.mono
                font.pixelSize: 13
                color: Theme.text
                clip: true
                Accessible.role: Accessible.EditableText
                Accessible.name: commandLine.name
            }
        }
        SButton {
            text: qsTr("Copy")
            Accessible.name: qsTr("Copy the %1").arg(commandLine.name)
            onClicked: {
                Desktop.copyText(commandLine.command)
                tab.noted(qsTr("Copied: %1").arg(commandLine.command), true)
            }
        }
    }
    component Superblocks: ColumnLayout {
        id: sbView
        property var found: null
        readonly property var first: sbView.found ? R.firstBackup(sbView.found.superblocks) : null
        readonly property string command: sbView.found && tab.part ? R.fsckCommand(sbView.found.fsck, sbView.first, tab.deviceName(tab.part)) : ""
        readonly property string checkCommand: sbView.found && tab.part ? R.fsckCommand(sbView.found.fsck, sbView.first, tab.deviceName(tab.part), "-n") : ""
        // TestDisk lists the main superblock (0) only while it reads as ext.
        readonly property bool mainGood: sbView.found !== null && sbView.found.superblocks.some(sb => sb.superblock === 0)
        spacing: 10
        RowLayout {
            visible: sbView.found !== null && sbView.found.superblocks.length > 0
            spacing: 8
            Led {
                Layout.preferredWidth: 8
                Layout.preferredHeight: 8
                glow: false
                color: sbView.mainGood ? Theme.ok : Theme.warn
            }
            Text {
                text: sbView.mainGood ? qsTr("Main superblock: good. Nothing here needs repairing.")
                                      : qsTr("Main superblock: damaged. TestDisk found only the backups.")
                font.family: Theme.sans
                font.pixelSize: 13
                font.weight: sbView.mainGood ? Font.Normal : Font.DemiBold
                color: Theme.text
                Accessible.role: Accessible.StaticText
                Accessible.name: text
            }
        }
        Callout {
            Layout.fillWidth: true
            visible: sbView.found !== null && sbView.found.superblocks.length === 0
            tone: "warn"
            title: qsTr("TestDisk found no superblock")
            text: qsTr("Neither the first superblock nor a copy reads as ext2, ext3 or ext4. If the partition was another filesystem, Deep scan still finds its files.")
        }
        Rectangle {
            Layout.fillWidth: true
            visible: sbView.found !== null && sbView.found.superblocks.length > 0
            implicitHeight: sbColumn.implicitHeight + 16
            radius: 4
            color: Theme.field
            border.width: 1
            border.color: Theme.line
            ColumnLayout {
                id: sbColumn
                x: 12
                y: 8
                width: parent.width - 24
                spacing: 2
                RowLayout {
                    spacing: 0
                    SectionLabel { Layout.preferredWidth: 150; text: qsTr("Superblock"); Accessible.role: Accessible.ColumnHeader }
                    SectionLabel { Layout.preferredWidth: 110; text: qsTr("Block size"); Accessible.role: Accessible.ColumnHeader }
                    SectionLabel { Layout.fillWidth: true; text: qsTr("At byte"); Accessible.role: Accessible.ColumnHeader }
                }
                Repeater {
                    model: sbView.found ? sbView.found.superblocks : []
                    delegate: RowLayout {
                        id: sbRow
                        required property var modelData
                        required property int index
                        spacing: 0
                        Accessible.role: Accessible.Row
                        Accessible.name: qsTr("Superblock %1, block size %2").arg(sbRow.modelData.superblock).arg(sbRow.modelData.blocksize)
                        // As fsck -b and -B take them: no spaces.
                        Text {
                            Layout.preferredWidth: 150
                            text: String(sbRow.modelData.superblock) + (sbRow.modelData.superblock === 0 ? "  " + qsTr("(main)") : "")
                            font.family: Theme.mono
                            font.pixelSize: 12
                            color: Theme.text
                        }
                        Text {
                            Layout.preferredWidth: 110
                            text: String(sbRow.modelData.blocksize)
                            font.family: Theme.mono
                            font.pixelSize: 12
                            color: Theme.text2
                        }
                        Text {
                            Layout.fillWidth: true
                            text: Theme.grouped(sbRow.modelData.offset)
                            font.family: Theme.mono
                            font.pixelSize: 12
                            color: Theme.text2
                        }
                    }
                }
            }
        }
        // fsck writes to the partition itself, outside Salvor: no Review, no backup, no Undo.
        Disclosure {
            Layout.fillWidth: true
            visible: sbView.command.length > 0
            title: qsTr("Repair it from a backup with fsck")
            note: sbView.mainGood ? qsTr("not needed now") : ""
            open: !sbView.mainGood
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                Tag {
                    text: qsTr("Writes")
                    ink: Theme.danger
                }
                Note {
                    color: Theme.text
                    text: qsTr("fsck changes the partition as it runs, outside Salvor: nothing is kept to undo it. Make an image of the drive first (Create image) if what's on it matters.")
                }
            }
            Text {
                Layout.topMargin: 4
                text: qsTr("1. See what it would change, without changing anything:")
                font.family: Theme.sans
                font.pixelSize: 13
                color: Theme.text
            }
            CommandLine {
                Layout.fillWidth: true
                command: sbView.checkCommand
                name: qsTr("fsck check command")
            }
            Text {
                Layout.topMargin: 4
                text: qsTr("2. Repair it from the first backup (superblock %1):").arg(sbView.first ? sbView.first.superblock : "")
                font.family: Theme.sans
                font.pixelSize: 13
                color: Theme.text
            }
            CommandLine {
                Layout.fillWidth: true
                command: sbView.command
                name: qsTr("fsck repair command")
            }
            Note {
                font.pixelSize: 12
                text: tab.path.startsWith("/dev/")
                    ? qsTr("Run them as an administrator, with the partition unmounted. -n only reads; -p repairs what's safe without asking (leave it out to be asked about each fix). If this backup doesn't help, try the next one in the list.")
                    : qsTr("fsck runs on Linux, on the partition itself: on an image, attach it first (losetup -P) and use its partition, unmounted, in place of <partition>. -n only reads; -p repairs what's safe without asking. If this backup doesn't help, try the next one in the list.")
            }
        }
        Disclosure {
            Layout.fillWidth: true
            visible: sbView.found !== null && sbView.found.lines.length > 0
            title: qsTr("TestDisk's own view")
            open: AppSettings.expertMode
            Lines { lines: sbView.found ? sbView.found.lines : [] }
        }
    }

    // ---- TestDisk's Type ----
    function chooseType(fs) {
        const key = partKey
        types = put(types, key, fs.length > 0 ? fs : undefined)
        checks = put(checks, key, undefined)
        supers = put(supers, key, undefined)
        outcomes = put(outcomes, key, undefined)
        checkPart(false)
    }
    function typeName(fs) {
        const k = treatAsDialog.kinds.find(k => k.fs === fs)
        return k ? k.name : fs
    }
    TreatAsDialog {
        id: treatAsDialog
        onChosen: fs => tab.chooseType(fs)
    }

    UndoWriteDialog {
        id: undoDialog
        onSettingsWanted: section => tab.settingsWanted(section)
        onDone: (at, text, ok) => {
            tab.noted(text, true)
            if (ok)
                tab.reopen()
        }
    }
    ReviewChangesDialog {
        id: reviewDialog
        onWritten: (result, staged) => {
            const r = tab.prepared[tab.path]
            if (r)
                tab.written(r, result)
        }
        onReadAgain: at => {
            tab.discard()
            tab.forgetDrive(at)
            tab.reopen()
        }
        onSettingsWanted: section => tab.settingsWanted(section)
        onCreateImageWanted: tab.openTab("create-image")
    }

    // ---- screenshot aid ---------------------------------------------------------------------------
    // SALVOR_DEV_REPAIR=<steps>, run once the drive is open and the tab shows, separated by
    // ";": select:<index> (a partition by its number), type:<fs> (Treat as), prepare:<action>
    // (waits for it), review (Review and write…), write (its red Write, on an image file
    // only), supers (Find the copies); for Rebuild's Expert settings, set:<site>=<text>
    // (types in a box) and again:<site>=<n>,…,newroot (rebuilds with them, and waits).
    property bool devDone: false
    function devStart() {
        const spec = Desktop.devOption("repair")
        if (devDone || spec.length === 0 || !visible || result === null)
            return
        devDone = true
        devSteps(spec.split(";"))
    }
    function devSteps(steps) {
        if (steps.length === 0)
            return
        const [step, ...rest] = steps
        const parts = step.split(":")
        const next = () => devTimer.after(() => tab.devSteps(rest))
        if (parts[0] === "select")
            select(Number(parts[1]))
        else if (parts[0] === "type")
            chooseType(parts[1])
        else if (parts[0] === "prepare") {
            devTimer.until(() => tab.bootState !== null, () => {
                tab.prepare(parts[1])
                devTimer.until(() => tab.busy === null && (tab.preview === null || !tab.preview.reading), () => tab.devSteps(rest))
            })
            return
        } else if (parts[0] === "keep") {
            prepare("repair_mft", { answers: R.mftAnswers(parts[1]) })
            devTimer.until(() => tab.busy === null && (tab.preview === null || !tab.preview.reading), () => tab.devSteps(rest))
            return
        } else if (parts[0] === "discard") {
            discard()
        } else if (parts[0] === "again") {
            const numbers = {}
            let answers = {}
            for (const item of (parts[1] || "").split(",").filter(x => x.length > 0)) {
                const [site, value] = item.split("=")
                if (site === "newroot")
                    answers = R.newRootAnswers(true)
                else
                    numbers[site] = Number(value)
            }
            rebuildWith(numbers, answers)
            devTimer.until(() => tab.busy === null && (tab.preview === null || !tab.preview.reading), () => tab.devSteps(rest))
            return
        } else if (parts[0] === "set") {
            const [site, value] = (parts[1] || "").split("=")
            preparedPart.settingsOpen = true
            preparedPart.settings.texts = Object.assign({}, preparedPart.settings.texts, { [site]: value })
        } else if (parts[0] === "review")
            review()
        else if (parts[0] === "write") {
            if (!(source && source.image)) {
                console.warn("SALVOR_DEV_REPAIR: write refused, the source isn't an image file")
                return
            }
            devTimer.until(() => reviewDialog.opened, () => {
                if (reviewDialog.canWrite)
                    reviewDialog.write()
                tab.devSteps(rest)
            })
            return
        } else if (parts[0] === "supers") {
            devTimer.until(() => tab.bootState !== null, () => {
                tab.findSuperblocks()
                devTimer.until(() => tab.supersHere !== null && !tab.supersHere.finding, () => tab.devSteps(rest))
            })
            return
        }
        next()
    }
    Timer {
        id: devTimer
        interval: 400
        property var test: null
        property var then: null
        function after(f) {
            test = () => true
            then = f
            start()
        }
        function until(t, f) {
            test = t
            then = f
            start()
        }
        onTriggered: {
            if (test && test()) {
                const f = then
                test = null
                then = null
                f()
            } else if (test)
                start()
        }
    }
}
