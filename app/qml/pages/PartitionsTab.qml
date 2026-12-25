pragma ComponentBehavior: Bound
// Partitions (TestDisk's Analyse): the table on the drive and its structure check,
// Quick and Deeper Search for partitions it lost, whether each one is kept or left out
// (TestDisk's statuses, its arrow keys step through them), its type, partitions added by
// hand, TestDisk's backup.log, and the table written back after Review changes. Every
// step runs TestDisk's own code in the engine; nothing reaches the drive before the red
// Write, and Undo puts it back.
import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import Salvor
import "partitions.mjs" as P

ColumnLayout {
    id: tab
    property string path: ""
    // The open_source reply.
    property var result: null
    property int selectedIndex: -1
    property string highlight: ""
    signal select(int index)
    // Browse: a partition from the list (found ones carry td), for the Files tab.
    signal browse(var partition)
    // Another tab of this drive, by its key.
    signal openTab(string tab)
    // A line for Activity, and whether it's worth a toast too.
    signal noted(string text, bool toast)
    // The drive was written, or a write undone: read it again.
    signal reopen()
    // Settings at a section ("safety"): read-only mode is turned off there.
    signal settingsWanted(string section)
    spacing: 16

    readonly property var source: result ? result.source : null
    // An EnCase image (E01) is only read, like any drive while read-only mode is on.
    readonly property bool ewfImage: Theme.isEwf(source)
    readonly property bool reviewOnly: Engine.readOnly || ewfImage
    readonly property string tableType: result ? result.table.type : ""
    readonly property bool gpt: tableType === "gpt"
    readonly property string driveName: source ? Theme.sourceName(source) : ""
    readonly property bool expert: AppSettings.expertMode
    readonly property string keyHelp: qsTr("TestDisk's keys on the list: ← → or Space keep or leave out · Alt+↓ every choice · T type · P browse files · A add · B save the list · L load one · Enter review the write")

    // ---- each drive's list ------------------------------------------------------------
    // By path, kept while you look at other drives: name; tableType; table (the partitions
    // on the drive, from check_partitions); messages (what TestDisk read about it); list
    // (the list here: the table, a search's results, edited); origins (where each came
    // from, by place); check ({valid, can_write, cannot_write} for the list); search (the
    // last one: depth, elapsed, result, beyond_end, geometry, found, lines); busy; problem
    // ({code, message, retry}); seq.
    property var sessions: ({})
    property int seq: 0
    // A write just finished: its note takes the focus when it shows.
    property bool focusWritten: false
    readonly property var session: sessions[path] !== undefined ? sessions[path] : null
    readonly property var table: session !== null && session.table ? session.table : []
    readonly property var list: session !== null && session.list ? session.list : []
    readonly property var rows: P.numbered(list, table)
    readonly property int changes: session !== null && session.table ? P.changeCount(list, table) : 0
    readonly property var check: session !== null && session.check ? session.check : null
    readonly property var last: session !== null && session.search ? session.search : null
    readonly property bool busy: session !== null && (session.busy === true || session.checking === true)
    readonly property bool ready: session !== null && session.table !== undefined && session.table !== null
    // The map while this tab shows: the list, found partitions marked.
    readonly property var mapResult: result !== null && ready ? ({ source: result.source, partitions: rows }) : null

    function nextSeq() {
        seq += 1
        return seq
    }
    function update(at, values) {
        const next = Object.assign({}, sessions)
        next[at] = Object.assign({}, next[at] || {}, values)
        sessions = next
        publish(at)
    }
    function forget(at) {
        const next = Object.assign({}, sessions)
        delete next[at]
        sessions = next
        Engine.discardPending(at)
    }
    // The status bar's pending changes: a list that differs from the drive's table.
    function publish(at) {
        const s = sessions[at]
        if (!s || !s.table || !s.list) {
            Engine.discardPending(at)
            return
        }
        const count = P.changeCount(s.list, s.table)
        if (count === 0)
            Engine.discardPending(at)
        else
            Engine.setPending(at, { path: at, name: s.name, what: "partition-table", changes: count, readOnly: s.ewf === true })
    }

    // Reads the table on the drive when the tab first shows it, or its type changed.
    function ensure() {
        if (!visible || result === null || Engine.state !== Engine.Ready || path.length === 0)
            return
        if (session !== null && session.tableType === tableType)
            return
        readTable()
    }
    function readTable() {
        const at = path
        const type = tableType
        const n = nextSeq()
        update(at, { name: driveName, ewf: tab.ewfImage, tableType: type, busy: true, problem: null, seq: n, table: null, list: null,
                     origins: {}, search: null, check: null, messages: [] })
        Engine.call("check_partitions", { path: at, table: type }, (r, e) => {
            const s = tab.sessions[at]
            if (!s || s.seq !== n)
                return
            if (e.code) {
                tab.update(at, { busy: false, problem: { code: e.code, message: e.message, retry: "read" } })
                return
            }
            tab.update(at, { busy: false, table: r.partitions, list: r.partitions, messages: r.messages || [],
                             check: { valid: r.valid, can_write: r.can_write, cannot_write: r.cannot_write || "" } })
        })
    }
    onVisibleChanged: {
        Qt.callLater(ensure)
        focusMarked()
    }
    onResultChanged: Qt.callLater(ensure)
    onPathChanged: {
        currentKey = ""
        Qt.callLater(ensure)
    }
    Connections {
        target: Engine
        function onStateChanged() {
            Qt.callLater(tab.ensure)
        }
        function onJobEnded(job) {
            if (job.kind !== "partition-search")
                return
            const s = tab.sessions[job.path]
            if (!s || !s.table || s.tableType !== job.params.table)
                return
            const f = job.finished || {}
            const depth = job.params.depth || 0
            if (f.result === "failed") {
                tab.update(job.path, { problem: { code: f.code || "failed", message: f.message || "", retry: "search", depth: depth } })
                return
            }
            // The partitions the drive's table lists keep the status they have there; only
            // what was found takes TestDisk's. Ones added by hand or from a backup file stay.
            const kept = P.keepDriveStatus(f.partitions || [], s.table)
            const origins = s.origins || {}
            const found = kept.list.concat((s.list || []).filter(p => (origins[P.placeKey(p)] === "hand" || origins[P.placeKey(p)] === "file")
                                                                       && !kept.list.some(q => P.placeKey(q) === P.placeKey(p))))
                .sort((a, b) => a.start - b.start || a.end - b.end)
            tab.update(job.path, {
                origins: P.noteOrigins(origins, found, depth > 0 ? "deeper" : "quick"),
                check: { valid: f.valid, can_write: f.can_write, cannot_write: f.cannot_write || "" },
                problem: null,
                search: { depth: depth, elapsed: f.elapsed || 0, result: f.result, beyond_end: f.beyond_end || [],
                          geometry: f.geometry || null, found: P.differences(found, s.table).added.length,
                          lines: f.found || [], dump: job.params.dump === true, align: job.params.align !== false }
            })
            if (kept.changed > 0 || found.length !== (f.partitions || []).length)
                tab.edit(job.path, found)
            else
                tab.update(job.path, { list: found })
            // The result, read out where it's shown (it replaces the running panel in place).
            if (job.path === tab.path && tab.visible)
                Qt.callLater(() => introNote.Accessible.announce(introNote.text))
        }
        // A write undone just now: the drive holds the old table again, so the list is
        // read anew. (Writes undone in an earlier session say nothing about this one's lists.)
        function onWriteUndone(id, path) {
            const undone = Object.assign({}, tab.undoneNow)
            undone[path] = id
            tab.undoneNow = undone
            if (tab.sessions[path] !== undefined)
                tab.forget(path)
            Qt.callLater(tab.ensure)
        }
        function onJobRefused(path, message, kind) {
            if (kind === "partition-search" && tab.sessions[path])
                tab.update(path, { problem: { code: "refused", message: message, retry: "" } })
        }
    }

    // The list changed: checked again by TestDisk, which may name a partition anew (a type
    // chosen) and says whether the list can be written.
    function edit(at, newList, origins) {
        const n = nextSeq()
        update(at, { list: newList, seq: n, checking: true, origins: origins || sessions[at].origins })
        Engine.call("check_partitions", { path: at, table: sessions[at].tableType, partitions: P.sendable(newList) }, (r, e) => {
            const s = tab.sessions[at]
            if (!s || s.seq !== n)
                return
            if (e.code) {
                tab.update(at, { checking: false, problem: { code: e.code, message: e.message, retry: "" } })
                return
            }
            tab.update(at, { checking: false, problem: null, list: r.partitions,
                             check: { valid: r.valid, can_write: r.can_write, cannot_write: r.cannot_write || "" } })
        })
    }
    function setStatus(i, status) {
        if (i < 0 || i >= list.length || list[i].status === status || busy)
            return
        edit(path, P.withStatus(list, i, status))
    }

    // ---- searching ------------------------------------------------------------------------
    // Each drive's search options this session (TestDisk's Align and Dump), apart from its
    // session so reading the table again keeps them. A drive starts from Settings →
    // Partition search.
    property var searchOptions: ({})
    readonly property bool align: optionFor("align", AppSettings.partitionAlign)
    readonly property bool dump: optionFor("dump", AppSettings.partitionDump)
    function optionFor(name, fallback) {
        const o = searchOptions[path]
        return o !== undefined && o[name] !== undefined ? o[name] : fallback
    }
    function setOption(name, value) {
        const next = Object.assign({}, searchOptions)
        next[path] = Object.assign({}, next[path] || {}, { [name]: value })
        searchOptions = next
    }
    readonly property var searchJob: {
        let found = null
        for (const job of Engine.jobs) {
            if (job.kind === "partition-search" && job.path === path)
                found = job
        }
        return found
    }
    readonly property bool searching: searchJob !== null && searchJob.state !== "finished"
    readonly property int nextDepth: last === null ? 0 : Math.min(2, last.depth + 1)
    function search(depth) {
        update(path, { problem: null })
        // A new search moves on from the last write: its note gives way to the results.
        if (afterWrites[path] !== undefined) {
            const next = Object.assign({}, afterWrites)
            delete next[path]
            afterWrites = next
        }
        if (undoneNow[path] !== undefined) {
            const undone = Object.assign({}, undoneNow)
            delete undone[path]
            undoneNow = undone
        }
        Engine.searchPartitions({ path: path, table: tableType, depth: depth, align: align, dump: dump })
    }
    function spanText(seconds) {
        const s = Math.max(0, Math.round(seconds || 0))
        if (s < 1)
            return qsTr("under a second")
        if (s < 60)
            return qsTr("%1 s").arg(s)
        if (s < 3600)
            return qsTr("%1 min %2 s").arg(Math.floor(s / 60)).arg(s % 60)
        return qsTr("%1 h %2 min").arg(Math.floor(s / 3600)).arg(Math.floor(s / 60) % 60)
    }
    // Time left, once the search has run long enough to tell: "about 4 min left".
    function leftText(p) {
        if (!(p.total > 0) || !(p.done > 0) || !(p.elapsed >= 5))
            return ""
        const part = p.done / p.total
        if (part < 0.01 || part >= 1)
            return ""
        const left = p.elapsed * (1 - part) / part
        if (left < 60)
            return qsTr("under a minute left")
        if (left < 3600)
            return qsTr("about %1 min left").arg(Math.ceil(left / 60))
        return qsTr("about %1 h %2 min left").arg(Math.floor(left / 3600)).arg(Math.ceil(left / 60) % 60)
    }
    function depthName(depth) {
        return depth === 0 ? qsTr("Quick Search") : qsTr("Deeper Search")
    }
    // TestDisk's F and + while searching, only with the focus in the search's panel (single
    // keys mustn't act from anywhere in the window: WCAG 2.1.4). The panel takes the focus
    // when a search starts.
    function within(item, root) {
        for (let i = item; i; i = i.parent) {
            if (i === root)
                return true
        }
        return false
    }
    readonly property bool searchKeys: tab.visible && tab.searching && within(Window.activeFocusItem, runningPanel)
    Shortcut {
        sequence: "F"
        enabled: tab.searchKeys
        onActivated: Engine.controlJob(tab.searchJob.id, "skip")
    }
    Shortcut {
        sequences: ["+", "Shift++"]
        enabled: tab.searchKeys
        onActivated: Engine.controlJob(tab.searchJob.id, "jump")
    }

    // ---- the rows ---------------------------------------------------------------------------
    // The row the keys act on, by its key (rows keep theirs while the list is edited).
    property string currentKey: ""
    readonly property var rowAt: {
        const m = {}
        for (const r of rows)
            m[r.key] = r
        return m
    }
    readonly property var listIndexOf: {
        const m = {}
        rows.forEach((r, i) => m[r.key] = i)
        return m
    }
    readonly property int currentRow: listIndexOf[currentKey] !== undefined ? listIndexOf[currentKey] : -1
    // Change type: the row chosen, or the only one there is.
    readonly property int typeRow: currentRow >= 0 ? currentRow : (list.length === 1 ? 0 : -1)
    readonly property bool typesWork: !busy && tableType !== "humax" && tableType !== "none"
    readonly property bool canChangeType: typeRow >= 0 && typesWork
    readonly property bool canAdd: !busy && tableType !== "none"

    // A status in plain words, in the menu ("Keep, starts the computer") and in the box,
    // where it's shorter ("Keep, boots"); TestDisk's name and letter go beside it.
    function statusText(status) {
        switch (status) {
        case "primary": return qsTr("Keep")
        case "bootable": return qsTr("Keep, starts the computer")
        case "logical": return qsTr("Keep, inside the extended part")
        case "extended": return qsTr("Keep, holds the logical ones")
        case "deleted": return qsTr("Leave out")
        default: return status
        }
    }
    function statusShort(status) {
        switch (status) {
        case "bootable": return qsTr("Keep, boots")
        case "logical": return qsTr("Keep, logical")
        case "extended": return qsTr("Keep, extended")
        default: return statusText(status)
        }
    }
    function statusHint(status) {
        if (gpt)
            return status === "deleted" ? "D" : "P"
        switch (status) {
        case "primary": return qsTr("Primary · P")
        case "bootable": return qsTr("Bootable · *")
        case "logical": return qsTr("Logical · L")
        case "extended": return qsTr("Extended · E")
        case "deleted": return qsTr("Deleted · D")
        default: return ""
        }
    }
    // What a status makes a partition, for Review: "becomes the partition the computer starts from".
    function statusPhrase(status) {
        switch (status) {
        case "primary": return qsTr("a primary partition")
        case "bootable": return qsTr("the partition the computer starts from")
        case "logical": return qsTr("a logical partition, inside the extended part")
        case "extended": return qsTr("the extended partition")
        default: return statusText(status).toLowerCase()
        }
    }
    // "PHOTOS", "PHOTOS and home", "DATA, PHOTOS and home".
    function listText(names) {
        if (names.length <= 1)
            return names.join("")
        return qsTr("%1 and %2").arg(names.slice(0, -1).join(", ")).arg(names[names.length - 1])
    }
    // A partition's name: its label, else its number and filesystem ("#1 exFAT"), else
    // its filesystem and size. p is a row (it has index) or a partition of the list.
    function partName(p) {
        if (p.label)
            return p.label
        if (p.name)
            return p.name
        const number = Theme.partitionName(path, p.index)
        const fs = p.fs_name || qsTr("unknown filesystem")
        return number.length > 0 ? qsTr("%1 %2").arg(number).arg(fs) : qsTr("%1 %2").arg(fs).arg(Theme.bytes(p.size))
    }
    function rowOf(p) {
        const r = rowAt[P.rowKeys([p])[0]]
        return r !== undefined ? r : p
    }
    readonly property var browsable: ["fat12", "fat16", "fat32", "exfat", "ntfs", "ext2", "ext3", "ext4"]
    function foundByText(p, i) {
        const over = P.overlaps(list, i)
        if (over.length > 0)
            return { text: qsTr("Overlaps %1").arg(partName(rowOf(list[over[0]]))), tone: "warn" }
        switch (P.foundBy(p, table, session && session.origins ? session.origins : {})) {
        case "table": return { text: qsTr("Current table"), tone: "idle" }
        case "backup_boot_sector": return { text: qsTr("Backup boot sector"), tone: "accent" }
        case "deeper": return { text: qsTr("Deeper Search"), tone: "accent" }
        case "file": return { text: qsTr("Saved list"), tone: "accent" }
        case "hand": return { text: qsTr("Added by hand"), tone: "accent" }
        default: return { text: qsTr("Quick Search"), tone: "accent" }
        }
    }

    // ---- types, adding, saved lists ---------------------------------------------------------
    property var typesCache: ({})
    // partition_types for this table, then f(reply); cached.
    function withTypes(f) {
        const type = tableType
        if (typesCache[type] !== undefined) {
            f(typesCache[type])
            return
        }
        Engine.call("partition_types", { table: type }, (r, e) => {
            // Without TestDisk's list (the engine restarting, say) the rest still works:
            // names fall back to codes, and the type dialogs say why the list is empty.
            if (e.code) {
                f({ codes: [], filesystems: [], any_code: true, failed: e.message || qsTr("TestDisk's list of types couldn't be read.") })
                return
            }
            const next = Object.assign({}, tab.typesCache)
            next[type] = r
            tab.typesCache = next
            f(r)
        })
    }
    // A type's name from TestDisk's list, with its code: "Linux (83)".
    function typeName(code) {
        const types = typesCache[tableType]
        let name = ""
        if (types) {
            for (const c of types.codes) {
                if (typeof c.code === "string" && typeof code === "string" ? c.code.toUpperCase() === code.toUpperCase() : c.code === code)
                    name = c.name
            }
        }
        return name.length > 0 ? qsTr("%1 (%2)").arg(name).arg(P.typeText(code)) : P.typeText(code)
    }
    function changeType(i) {
        if (i < 0 || i >= list.length || !typesWork)
            return
        const p = list[i]
        typeDialog.ask(p, partName(rowOf(p)), typesCache[tableType] || null, gpt)
        withTypes(r => typeDialog.setTypes(r))
    }
    function addPartition() {
        if (!canAdd)
            return
        // Where a new one most likely starts: after the last partition, on a MiB.
        let after = 0
        for (const p of P.written(list))
            after = Math.max(after, p.end + 1)
        const sector = source.sector_size
        const mib = Math.floor(1048576 / sector)
        const suggested = after === 0 ? mib : Math.ceil(after / mib) * mib
        addDialog.ask(typesCache[tableType] || null, gpt, tableType === "intel" || tableType === "sun",
                      result.geometry, source.size, sector, suggested)
        withTypes(r => addDialog.setTypes(r))
    }
    function added(start, end, type) {
        const at = path
        const params = { path: at, table: tableType, start: start, end: end, partitions: P.sendable(list) }
        if (type !== null && type !== undefined)
            params.type = type
        Engine.call("add_partition", params, (r, e) => {
            if (e.code) {
                addDialog.failed(e.code === "already_listed" ? qsTr("The list has that partition already.") : e.message)
                return
            }
            addDialog.succeeded()
            const p = r.partitions[r.added]
            const origins = Object.assign({}, tab.sessions[at].origins || {})
            origins[P.placeKey(p)] = "hand"
            tab.update(at, { list: r.partitions, origins: origins, problem: null,
                             check: { valid: r.valid, can_write: r.can_write, cannot_write: r.cannot_write || "" } })
            tab.currentKey = P.rowKeys([p])[0]
            tab.noted(qsTr("Added a partition to the list for %1: %2, sectors %3 to %4")
                          .arg(tab.driveName).arg(p.fs_name || qsTr("unknown filesystem"))
                          .arg(Theme.grouped(p.start)).arg(Theme.grouped(p.end)), false)
        })
    }
    function saveBackup(file) {
        Engine.call("save_partitions", { path: path, table: tableType, file: file, partitions: P.sendable(list) }, (r, e) => {
            const text = e.code ? qsTr("The partition list wasn't saved: %1").arg(e.message)
                                : qsTr("Saved %n partitions to %1", "", r.partitions).arg(r.file)
            tab.noted(text, true)
        })
    }
    function readBackup(file) {
        Engine.call("load_partitions", { path: path, table: tableType, file: file }, (r, e) => {
            if (e.code) {
                tab.noted(qsTr("Couldn't read %1: %2").arg(file).arg(e.message), true)
                return
            }
            if (r.backups.length === 0) {
                tab.noted(qsTr("%1 holds no saved partition lists TestDisk can read.").arg(file), true)
                return
            }
            loadDialog.show(file, r.backups)
        })
    }
    function loadBackup(index) {
        const at = path
        Engine.call("load_partitions", { path: at, table: tableType, file: loadDialog.file, choose: index,
                                         partitions: P.sendable(list) }, (r, e) => {
            if (e.code) {
                loadDialog.failed(e.message)
                return
            }
            loadDialog.succeeded()
            tab.update(at, { list: r.partitions, problem: null,
                             origins: P.noteOrigins(tab.sessions[at].origins || {}, r.partitions, "file"),
                             check: { valid: r.valid, can_write: r.can_write, cannot_write: r.cannot_write || "" } })
            tab.noted(qsTr("Loaded a saved partition list for %1 from %2").arg(tab.driveName).arg(loadDialog.file), false)
        })
    }

    // ---- writing --------------------------------------------------------------------------------
    readonly property var lastWrite: {
        for (let i = Engine.writes.length - 1; i >= 0; i--) {
            if (Engine.writes[i].path === path)
                return Engine.writes[i]
        }
        return null
    }
    readonly property bool untyped: gpt && list.some(p => p.status !== "deleted" && /^[0-]+$/.test(String(P.typeOf(p))))
    readonly property bool canWrite: ready && !busy && !searching && check !== null && check.valid && check.can_write
                                     && P.written(list).length > 0 && !untyped
    // What writing does, in words, for Review changes: [{ text, tone }], tone "add", "warn"
    // or "" (a change of status or type).
    function summary() {
        const d = P.differences(list, table)
        const out = []
        for (const p of d.added) {
            const r = rowOf(p)
            out.push({ tone: "add", text: p.status === "primary" ? qsTr("%1 is added").arg(partName(r))
                                          : qsTr("%1 is added, as %2").arg(partName(r)).arg(statusPhrase(p.status)) })
            if (p.backup_boot_sector === true)
                out.push({ tone: "warn", text: qsTr("%1 was found through its backup boot sector, so its own boot sector is damaged: after writing, the system can't open it until that's rebuilt. Its files can be copied off with Browse.").arg(partName(r)) })
        }
        for (const p of d.changed) {
            const t = table.find(x => P.placeKey(x) === P.placeKey(p))
            const r = rowOf(p)
            if (t.status !== p.status)
                out.push({ tone: "", text: qsTr("%1 becomes %2").arg(partName(r)).arg(statusPhrase(p.status)) })
            if (String(P.typeOf(t)).toUpperCase() !== String(P.typeOf(p)).toUpperCase())
                out.push({ tone: "", text: qsTr("%1 gets type %2, was %3").arg(partName(r)).arg(typeName(P.typeOf(p))).arg(typeName(P.typeOf(t))) })
        }
        for (const t of d.removed)
            out.push({ tone: "warn", text: qsTr("%1 leaves the table. Its files stay where they are, but the system can't open it until it's back in a table.").arg(partName(rowOf(t))) })
        // And what stays, so nobody wonders about the partitions they use now.
        const changedKeys = d.changed.concat(d.removed).map(p => P.placeKey(p))
        const same = table.filter(t => changedKeys.indexOf(P.placeKey(t)) < 0).map(t => partName(rowOf(t)))
        if (same.length === 1)
            out.push({ tone: "", text: qsTr("%1 stays as it is").arg(same[0]) })
        else if (same.length > 1)
            out.push({ tone: "", text: qsTr("%1 stay as they are").arg(listText(same)) })
        return out
    }
    function review() {
        if (!canWrite)
            return
        withTypes(() => reviewDialog.show(path, source, tableType, P.sendable(list), tab.summary()))
    }
    // Writes undone in this session, by drive: the write's id.
    property var undoneNow: ({})
    readonly property var afterUndo: {
        const id = undoneNow[path]
        const w = lastWrite
        return id !== undefined && w !== null && w.id === id && w.undone
               && (w.undo_reread === "failed" || w.undo_reread === "partly") ? w : null
    }
    // How the system took the table on the drive after a write or an undo, when it didn't
    // fully: { reread, message, kept: [names] }, or null.
    readonly property var systemView: {
        if (afterWrite !== null && changes === 0 && (afterWrite.reread === "failed" || afterWrite.reread === "partly"))
            return { reread: afterWrite.reread, message: afterWrite.reread_message, kept: keptNames(afterWrite.reread_kept), undo: false }
        if (afterUndo !== null)
            return { reread: afterUndo.undo_reread, message: afterUndo.undo_reread_message || "",
                     kept: keptNames(afterUndo.undo_reread_kept || []), undo: true }
        return null
    }
    // "#1 exFAT (sdb1)": as this list names the partition, with the system's name.
    function keptNames(kept) {
        const sector = source ? source.sector_size : 512
        return (kept || []).map(k => {
            const row = k.start === undefined ? undefined : rows.find(r => r.status !== "deleted" && r.start * sector === k.start)
            return row !== undefined ? qsTr("%1 (%2)").arg(partName(row)).arg(k.name) : k.name
        })
    }
    signal revealWanted(Item top, Item bottom)

    // After a write, by drive: { id (the write), names (put back), keys, reread, reread_message, reread_kept, rebuild }.
    property var afterWrites: ({})
    readonly property var afterWrite: {
        const a = afterWrites[path]
        return a !== undefined && lastWrite !== null && lastWrite.id === a.id && !lastWrite.undone ? a : null
    }
    function wrote(r, staged) {
        const at = path
        const name = driveName
        const d = P.differences(list, table)
        const after = {
            id: lastWrite !== null ? lastWrite.id : -1,
            names: d.added.map(p => partName(rowOf(p))),
            keys: d.added.map(p => P.placeKey(p)),
            reread: r.reread || "",
            reread_message: r.reread_message || "",
            reread_kept: r.reread_kept || [],
            rebuild: (staged.table || []).filter(p => p.backup_boot_sector === true).map(p => partName(rowOf(p)))
        }
        const next = Object.assign({}, afterWrites)
        next[at] = after
        afterWrites = next
        focusWritten = true
        forget(at)
        noted(qsTr("Wrote the partition table to %1 (%2). The sectors it replaced are in %3")
                  .arg(name).arg(Theme.bytes(r.written)).arg(r.backup), false)
        if (r.reread === "failed")
            noted(qsTr("The system still shows the old partitions of %1 until it's unplugged or the computer restarts: %2")
                      .arg(name).arg(r.reread_message || ""), false)
        else if (r.reread === "partly")
            noted(qsTr("After the write to %1, the system kept some partitions where they were: %2").arg(name).arg(r.reread_message || ""), false)
        reopen()
    }

    // ---- what search brings you to ------------------------------------------------------------
    // Brought to the search (by search, or from the guide): its button focused once it
    // shows, so the keyboard starts there.
    property string focusedFor: ""
    function focusMarked() {
        if (!visible || marked !== "search" || focusedFor === highlight || !searchButton.visible || !searchButton.enabled)
            return
        focusedFor = highlight
        Qt.callLater(() => searchButton.forceActiveFocus(Qt.TabFocusReason))
    }
    onMarkedChanged: {
        if (marked.length === 0)
            focusedFor = ""
        focusMarked()
    }
    readonly property string marked: {
        switch (highlight) {
        case "partitions.quick-search": case "partitions.deeper-search": case "partitions.search-controls": return "search"
        case "partitions.results": case "partitions.browse-found": case "partitions.analyse": return "results"
        case "partitions.change-type": case "partitions.add": return "tools"
        case "partitions.backup-save": case "partitions.backup-load": case "partitions.write": case "partitions.extended": return "write"
        default: return ""
        }
    }
    component Mark: Rectangle {
        property string name: ""
        visible: tab.marked === name
        implicitWidth: 3
        implicitHeight: 18
        color: Theme.accent
    }
    component Note: Text {
        Layout.fillWidth: true
        font.family: Theme.sans
        font.pixelSize: 13
        color: Theme.text2
        wrapMode: Text.Wrap
    }
    component Lines: Text {
        Layout.fillWidth: true
        font.family: Theme.mono
        font.pixelSize: 12
        color: Theme.text2
        wrapMode: Text.WrapAnywhere
    }

    // ---- heading ------------------------------------------------------------------------------------
    RowLayout {
        Layout.fillWidth: true
        spacing: 12
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 4
            RowLayout {
                spacing: 10
                Mark { name: "search" }
                Text {
                    text: qsTr("Lost partitions")
                    font.family: Theme.sans
                    font.pixelSize: 18
                    font.weight: Font.DemiBold
                    color: Theme.text
                    Accessible.role: Accessible.Heading
                }
                Tag { text: "TestDisk · Analyse" }
            }
            Note {
                id: introNote
                text: {
                    if (!tab.ready)
                        return tab.busy ? qsTr("TestDisk is reading the partition table…") : ""
                    if (tab.searching)
                        return qsTr("%1 is looking across the whole drive for the start of every filesystem TestDisk knows.").arg(tab.depthName(tab.searchJob.params.depth || 0))
                    const l = tab.last
                    if (l === null) {
                        const n = tab.table.length
                        return (n === 0 ? qsTr("The table on this drive lists no partitions.")
                                : qsTr("The table on this drive lists %n partitions.", "", n))
                            + " " + qsTr("Quick Search looks across the drive for partitions it has lost. Nothing is written until you say so.")
                    }
                    const how = l.result === "stopped" ? qsTr("%1 was stopped after %2").arg(tab.depthName(l.depth)).arg(tab.spanText(l.elapsed))
                                                       : qsTr("%1 finished in %2").arg(tab.depthName(l.depth)).arg(tab.spanText(l.elapsed))
                    // Dump: where the sectors went (Log, in the status bar).
                    const dumped = (l.dump ? " " + qsTr("The sectors it checked are in Salvor's log.") : "")
                        + (l.align !== tab.align ? " " + qsTr("Search again to use the new Align setting.") : "")
                    if (l.found === 0)
                        return qsTr("%1 and found nothing the table doesn't list.").arg(how)
                            + (l.depth < 2 ? " " + qsTr("Deeper Search looks in more places, and inside the partitions it finds.") : "") + dumped
                    return qsTr("%1 and found %n partitions the table doesn't list.", "", l.found).arg(how)
                        + " " + qsTr("Each is set to Keep or Leave out as TestDisk suggests. To check one, Browse it: if your files are there, keep it; if it's empty or the names are garbled, choose Leave out.") + dumped
                }
            }
        }
        RowLayout {
            Layout.alignment: Qt.AlignBottom
            spacing: 8
            visible: tab.ready && !tab.searching
            SButton {
                id: searchButton
                // The way on, until a search has run (and not over a write that just worked).
                kind: tab.last === null && tab.afterWrite === null ? "primary" : "default"
                onVisibleChanged: tab.focusMarked()
                onEnabledChanged: tab.focusMarked()
                text: tab.last === null ? qsTr("Quick Search") : tab.last.depth === 0 ? qsTr("Deeper Search") : qsTr("Search deeper again")
                enabled: Engine.state === Engine.Ready && !tab.busy
                onClicked: tab.search(tab.nextDepth)
                ToolTip.visible: (hovered || visualFocus) && tab.last !== null
                ToolTip.delay: 500
                ToolTip.text: tab.last !== null && tab.last.depth >= 1
                    ? qsTr("TestDisk's Deeper Search after a Deeper Search: more places on every track. Slow.")
                    : qsTr("Looks at more places, and inside the partitions it finds. Slower than Quick Search.")
            }
            SButton {
                id: optionsButton
                kind: "link"
                text: qsTr("Search options")
                onClicked: options.open()
                Popup {
                    id: options
                    y: parent.height + 8
                    x: parent.width - width
                    width: 340
                    padding: 14
                    margins: 8
                    focus: true
                    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent
                    onOpened: alignBox.forceActiveFocus()
                    onClosed: if (optionsButton.visible) optionsButton.forceActiveFocus()
                    background: Rectangle {
                        radius: 4
                        color: Theme.field
                        border.width: 1
                        border.color: Theme.boxLine
                    }
                    contentItem: ColumnLayout {
                        spacing: 10
                        Text {
                            Layout.fillWidth: true
                            text: qsTr("For this drive, from its next search. Every drive starts with Settings → Partition search.")
                            font.family: Theme.sans
                            font.pixelSize: 12
                            color: Theme.text2
                            wrapMode: Text.Wrap
                        }
                        SCheck {
                            id: alignBox
                            Layout.fillWidth: true
                            textWidth: options.availableWidth - 26
                            text: qsTr("Align partitions")
                            description: qsTr("Lines partitions up the way partitioning tools make them, so their ends match what's on the drive. Turn it off for partitions made by old or unusual tools. (TestDisk's Align: to a cylinder, or to 1 MiB for a partition that starts on a MiB.)")
                            checked: tab.align
                            onToggled: tab.setOption("align", checked)
                        }
                        SCheck {
                            Layout.fillWidth: true
                            visible: AppSettings.expertMode || tab.dump
                            textWidth: options.availableWidth - 26
                            text: qsTr("Copy the sectors it checks into the log")
                            tag: qsTr("Expert")
                            description: qsTr("Copies each boot sector and superblock the search checks into Salvor's log on this computer, in hex, for someone helping you to read. It changes nothing the search finds. (TestDisk's Dump.)")
                            checked: tab.dump
                            onToggled: tab.setOption("dump", checked)
                        }
                        SButton {
                            visible: tab.last !== null && tab.last.depth > 0
                            kind: "link"
                            text: qsTr("Run Quick Search instead")
                            onClicked: {
                                options.close()
                                tab.search(0)
                            }
                        }
                        // TestDisk writes a table that's already there again to correct it
                        // (a missing end mark, say); Review shows exactly what changes.
                        SButton {
                            visible: tab.changes === 0 && tab.canWrite
                            kind: "link"
                            text: qsTr("Write this table again…")
                            onClicked: {
                                options.close()
                                tab.review()
                            }
                        }
                        SButton {
                            kind: "link"
                            text: tab.changes > 0 ? qsTr("Discard the changes here and start again")
                                : tab.last !== null ? qsTr("Forget the search and start again")
                                : qsTr("Read the table on the drive again")
                            Accessible.description: qsTr("Reads the table on the drive again, forgetting any search results and changes here")
                            onClicked: {
                                options.close()
                                tab.readTable()
                            }
                        }
                    }
                }
            }
        }
    }

    Callout {
        id: problemCallout
        Layout.fillWidth: true
        announced: true
        readonly property var problem: tab.session !== null && tab.session.problem ? tab.session.problem : null
        visible: problem !== null
        tone: "warn"
        title: problem === null ? ""
            : problem.retry === "search" ? qsTr("The search didn't finish")
            : problem.retry === "read" ? qsTr("TestDisk couldn't read the partition table")
            : qsTr("TestDisk couldn't finish that")
        text: {
            if (problem === null)
                return ""
            switch (problem.code) {
            case "open_failed": return qsTr("Salvor couldn't open the drive. If it was unplugged, plug it in again and try again. (%1)").arg(problem.message)
            case "read_failed": return qsTr("The drive didn't read where TestDisk looked, which can mean it's failing. Copy it to an image first (Create image), then search the copy. (%1)").arg(problem.message)
            case "drive_changed": return qsTr("Something wrote to the drive while TestDisk was looking at it. Start again from the table on the drive.")
            default: return problem.message
            }
        }
        SButton {
            visible: problemCallout.problem !== null && (problemCallout.problem.retry === "read" || problemCallout.problem.retry === "search")
            text: qsTr("Try again")
            onClicked: {
                const p = tab.session.problem
                if (p.retry === "read" || p.code === "drive_changed")
                    tab.readTable()
                else
                    tab.search(p.depth || 0)
            }
        }
    }

    // ---- a search running ------------------------------------------------------------------------
    Rectangle {
        id: runningPanel
        Layout.fillWidth: true
        visible: tab.searching
        onVisibleChanged: if (visible) Qt.callLater(() => stopButton.forceActiveFocus(Qt.TabFocusReason))
        implicitHeight: running.implicitHeight + 28
        radius: 4
        color: Theme.field
        border.width: 1
        border.color: Theme.line
        readonly property var progress: tab.searchJob && tab.searchJob.progress ? tab.searchJob.progress : ({})

        ColumnLayout {
            id: running
            x: 14
            y: 14
            width: parent.width - 28
            spacing: 10
            readonly property var p: parent.progress
            readonly property var places: tab.searchJob && tab.searchJob.places ? tab.searchJob.places : []
            RowLayout {
                Layout.fillWidth: true
                spacing: 10
                Led {
                    color: Theme.accent
                }
                Text {
                    Layout.fillWidth: true
                    text: tab.searchJob === null ? ""
                        : tab.searchJob.state === "stopping" ? qsTr("Stopping… TestDisk still looks where the table points.")
                        : (running.p.phase === "deeper" ? qsTr("Deeper Search") : qsTr("Quick Search"))
                          + (running.p.total > 0 ? " · " + Math.floor(running.p.done / running.p.total * 100) + "%" : "")
                    font.family: Theme.sans
                    font.pixelSize: 16
                    font.weight: Font.Medium
                    color: Theme.text
                    elide: Text.ElideRight
                }
                Text {
                    text: [running.p.elapsed !== undefined ? tab.spanText(running.p.elapsed) : "", tab.leftText(running.p)]
                        .filter(s => s.length > 0).join(" · ")
                    font.family: Theme.mono
                    font.pixelSize: 12
                    color: Theme.text2
                }
            }
            // The track's outline shows how far there is to go; the fill is the deeper
            // orange, 3:1 or more against the track in both themes.
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 6
                radius: 3
                color: Theme.line
                border.width: 1
                border.color: Theme.inputLine
                Accessible.role: Accessible.ProgressBar
                Accessible.name: running.p.total > 0 ? qsTr("Search progress: %1%").arg(Math.floor(running.p.done / running.p.total * 100))
                                                     : qsTr("Search progress")
                Rectangle {
                    width: running.p.total > 0 ? parent.width * Math.min(1, running.p.done / running.p.total) : 0
                    height: parent.height
                    radius: 3
                    color: Theme.accentText
                }
            }
            Text {
                text: running.p.total > 0 && tab.source
                    ? qsTr("Sector %1 of %2").arg(Theme.grouped(Math.floor(running.p.done / tab.source.sector_size)))
                          .arg(Theme.grouped(Math.floor(running.p.total / tab.source.sector_size)))
                    : qsTr("Starting…")
                font.family: Theme.mono
                font.pixelSize: 12
                color: Theme.text2
            }

            // What it has found, in plain words: one line per partition, however often found.
            SectionLabel {
                Layout.topMargin: 4
                text: running.places.length > 0 ? qsTr("Found so far") : qsTr("Nothing found yet")
            }
            Repeater {
                model: running.places.slice(-10)
                delegate: RowLayout {
                    id: place
                    required property var modelData
                    Layout.fillWidth: true
                    spacing: 8
                    Rectangle {
                        implicitWidth: 10
                        implicitHeight: 10
                        color: Theme.fsColor(place.modelData.fs)
                    }
                    Text {
                        Layout.fillWidth: true
                        text: [place.modelData.label || place.modelData.fs_name || qsTr("Unknown filesystem"),
                               place.modelData.label ? place.modelData.fs_name : "",
                               Theme.bytes(place.modelData.size),
                               tab.source ? qsTr("at %1 into the drive").arg(Theme.bytes(place.modelData.start * tab.source.sector_size)) : ""]
                            .filter(s => s.length > 0).join(" · ")
                        font.family: Theme.sans
                        font.pixelSize: 13
                        color: Theme.text
                        elide: Text.ElideRight
                    }
                    Text {
                        text: place.modelData.in_table ? qsTr("in the table already")
                            : tab.expert && place.modelData.hits > 1 ? qsTr("found %n times", "", place.modelData.hits) : ""
                        font.family: Theme.sans
                        font.pixelSize: 12
                        color: Theme.text2
                    }
                }
            }
            Note {
                visible: running.places.length > 10
                text: qsTr("…and %1 more. The full list shows when the search ends.").arg(running.places.length - 10)
            }

            Disclosure {
                Layout.fillWidth: true
                visible: tab.searchJob !== null && tab.searchJob.found.length > 0
                title: qsTr("TestDisk's own view")
                note: tab.searchJob !== null ? qsTr("its last lines") : ""
                open: tab.expert
                Lines {
                    text: tab.searchJob ? tab.searchJob.found.join("\n") : ""
                    color: Theme.text
                }
            }

            Flow {
                Layout.fillWidth: true
                Layout.topMargin: 4
                spacing: 8
                SButton {
                    id: stopButton
                    text: qsTr("Stop")
                    enabled: tab.searchJob !== null && tab.searchJob.state !== "stopping"
                    Accessible.description: qsTr("TestDisk still looks where the table points, then shows what it found")
                    onClicked: Engine.stopJob(tab.searchJob.id)
                }
                SButton {
                    kind: "quiet"
                    text: qsTr("Skip ahead")
                    enabled: tab.searchJob !== null && tab.searchJob.state === "running"
                    Accessible.description: qsTr("On to the next place a partition is likely to start. Key: F")
                    onClicked: Engine.controlJob(tab.searchJob.id, "skip")
                }
                SButton {
                    kind: "quiet"
                    text: qsTr("Jump 5% ahead")
                    enabled: tab.searchJob !== null && tab.searchJob.state === "running"
                    Accessible.description: qsTr("Key: +")
                    onClicked: Engine.controlJob(tab.searchJob.id, "jump")
                }
            }
            Note {
                font.pixelSize: 12
                text: qsTr("Stop keeps what's been found so far. Skip ahead moves on to the next place a partition is likely to start; Jump passes over 5% of the drive. Both leave the places between unsearched. TestDisk's keys here: F and +.")
            }
        }
    }

    // ---- the list -------------------------------------------------------------------------------
    // Rows keep their place in this model while the list is edited, so the row you're on
    // (and the keyboard's focus) stays put; their partitions come from rowAt.
    ListModel { id: rowKeys }
    property bool syncing: false
    function syncRows() {
        syncing = true
        const keys = rows.map(r => r.key)
        const wanted = {}
        for (const k of keys)
            wanted[k] = true
        for (let i = rowKeys.count - 1; i >= 0; i--) {
            if (wanted[rowKeys.get(i).key] !== true)
                rowKeys.remove(i)
        }
        for (let i = 0; i < keys.length; i++) {
            if (i < rowKeys.count && rowKeys.get(i).key === keys[i])
                continue
            let from = -1
            for (let k = i + 1; k < rowKeys.count; k++) {
                if (rowKeys.get(k).key === keys[i]) {
                    from = k
                    break
                }
            }
            if (from >= 0)
                rowKeys.move(from, i, 1)
            else
                rowKeys.insert(i, { key: keys[i] })
        }
        syncing = false
        const at = listIndexOf[currentKey]
        if (at !== undefined)
            rowList.currentIndex = at
        else if (rowKeys.count > 0)
            rowList.currentIndex = Math.min(Math.max(0, rowList.currentIndex), rowKeys.count - 1)
    }
    onRowsChanged: syncRows()
    // A partition picked on the map is the row the keys act on too.
    onSelectedIndexChanged: {
        const r = rows.find(x => x.index === selectedIndex)
        if (r !== undefined && r.key !== currentKey) {
            currentKey = r.key
            rowList.currentIndex = listIndexOf[r.key]
            rowList.positionViewAtIndex(rowList.currentIndex, ListView.Contain)
        }
    }

    Rectangle {
        id: grid
        Layout.fillWidth: true
        visible: tab.ready && !tab.searching
        implicitHeight: 2 + headHeight + rowList.height + (tab.rows.length === 0 ? empty.implicitHeight : 0)
                        + (hscroll.contentWidth > hscroll.width ? 12 : 0)
        radius: 4
        color: Theme.field
        border.width: 1
        border.color: Theme.line
        Accessible.role: Accessible.Table
        Accessible.name: qsTr("Partitions")

        readonly property int headHeight: 32
        readonly property int rowHeight: 38
        readonly property int maxRows: 12
        // Columns: STATUS # FILESYSTEM LABEL START END SIZE FOUND-BY FILES. The numbers
        // get the room their longest value needs; filesystem, label and found by share
        // the rest. When even their least doesn't fit, End sector goes (it's in each row's
        // tooltip), and then the table scrolls sideways.
        FontMetrics {
            id: digits
            font.family: Theme.mono
            font.pixelSize: 12
        }
        FontMetrics {
            id: heads
            font.family: Theme.mono
            font.pixelSize: 11
        }
        function numberWidth(values, header) {
            let chars = 0
            for (const v of values)
                chars = Math.max(chars, v.length)
            return Math.ceil(Math.max(chars * digits.averageCharacterWidth, header.length * (heads.averageCharacterWidth + 0.6))) + 14
        }
        FontMetrics {
            id: statusFont
            font.family: Theme.sans
            font.pixelSize: 13
        }
        // The status box fits the longest label its rows can show ("Keep, extended" on an
        // MBR drive with logical partitions; GPT has just Keep and Leave out): the label
        // plus the box's padding and arrow (32) and the cell's gap (10).
        readonly property real statusW: {
            const seen = {}
            let widest = statusFont.advanceWidth(tab.statusShort("deleted"))
            for (const r of tab.rows) {
                for (const st of P.menuStatuses(r)) {
                    if (seen[st] === true)
                        continue
                    seen[st] = true
                    widest = Math.max(widest, statusFont.advanceWidth(tab.statusShort(st)))
                }
            }
            return Math.ceil(widest) + 42
        }
        readonly property real numberW: 28
        readonly property real startW: numberWidth(tab.rows.map(r => Theme.grouped(r.start)), qsTr("Start sector"))
        readonly property real endW: numberWidth(tab.rows.map(r => Theme.grouped(r.end)), qsTr("End sector"))
        readonly property real sizeW: numberWidth(tab.rows.map(r => Theme.bytes(r.size)), qsTr("Size"))
        readonly property real filesW: 56
        readonly property real flexMin: 78 + 56 + 100
        readonly property real inner: width - 2 - 28
        readonly property real fixedWithEnd: statusW + numberW + startW + endW + sizeW + filesW
        readonly property bool showEnd: inner >= fixedWithEnd + flexMin
        readonly property real fixed: fixedWithEnd - (showEnd ? 0 : endW)
        readonly property real contentInner: Math.max(inner, fixed + flexMin)
        readonly property real spare: contentInner - fixed - flexMin
        readonly property real fsW: 78 + spare * 0.36
        readonly property real labelW: 56 + spare * 0.36
        readonly property real byW: 100 + spare * 0.28
        readonly property real tableWidth: contentInner + 28

        component Cell: Text {
            property real cellWidth: 0
            property bool alignEnd: false
            Layout.preferredWidth: cellWidth
            font.family: Theme.mono
            font.pixelSize: 12
            color: Theme.text
            elide: Text.ElideRight
            horizontalAlignment: alignEnd ? Text.AlignRight : Text.AlignLeft
            rightPadding: alignEnd ? 12 : 0
        }
        component HeadCell: Cell {
            font.pixelSize: 11
            font.weight: Font.Medium
            font.letterSpacing: 0.6
            font.capitalization: Font.AllUppercase
            color: Theme.text3
            Accessible.role: Accessible.ColumnHeader
            Accessible.name: text
        }

        Flickable {
            id: hscroll
            anchors.fill: parent
            anchors.margins: 1
            contentWidth: grid.tableWidth
            contentHeight: height
            flickableDirection: Flickable.HorizontalFlick
            boundsBehavior: Flickable.StopAtBounds
            interactive: contentWidth > width
            clip: true
            ScrollBar.horizontal: ScrollBar {
                policy: hscroll.contentWidth > hscroll.width ? ScrollBar.AlwaysOn : ScrollBar.AlwaysOff
            }

            Column {
                width: grid.tableWidth

                Rectangle {
                    width: parent.width
                    height: grid.headHeight
                    color: Theme.tableHead
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 14
                        anchors.rightMargin: 14
                        spacing: 0
                        HeadCell { cellWidth: grid.statusW; text: qsTr("Status") }
                        HeadCell { cellWidth: grid.numberW; text: "#" }
                        HeadCell { cellWidth: grid.fsW; text: qsTr("Filesystem") }
                        HeadCell { cellWidth: grid.labelW; text: qsTr("Label") }
                        HeadCell { cellWidth: grid.startW; alignEnd: true; text: qsTr("Start sector") }
                        HeadCell { cellWidth: grid.endW; alignEnd: true; text: qsTr("End sector"); visible: grid.showEnd }
                        HeadCell { cellWidth: grid.sizeW; alignEnd: true; text: qsTr("Size") }
                        HeadCell { cellWidth: grid.byW; text: qsTr("Found by") }
                        HeadCell { cellWidth: grid.filesW; text: qsTr("Files"); horizontalAlignment: Text.AlignRight }
                    }
                    Rectangle {
                        anchors.bottom: parent.bottom
                        width: parent.width
                        height: 1
                        color: Theme.line
                    }
                }

                ListView {
                    id: rowList
                    width: parent.width
                    height: Math.min(count, grid.maxRows) * grid.rowHeight
                    model: rowKeys
                    clip: true
                    interactive: contentHeight > height
                    boundsBehavior: Flickable.StopAtBounds
                    keyNavigationEnabled: true
                    activeFocusOnTab: true
                    currentIndex: 0
                    highlightMoveDuration: 0
                    Accessible.role: Accessible.List
                    Accessible.name: qsTr("Partitions")
                    Accessible.description: tab.keyHelp
                    ScrollBar.vertical: ScrollBar {}
                    onCurrentIndexChanged: {
                        if (!tab.syncing && currentIndex >= 0 && currentIndex < rowKeys.count)
                            tab.currentKey = rowKeys.get(currentIndex).key
                    }
                    // Tabbing into the list chooses the row it lands on.
                    onActiveFocusChanged: {
                        if (activeFocus && tab.currentRow < 0 && currentIndex >= 0 && currentIndex < rowKeys.count)
                            tab.currentKey = rowKeys.get(currentIndex).key
                    }
                    // TestDisk's keys on its list of partitions.
                    Keys.onPressed: event => {
                        if (event.modifiers & (Qt.ControlModifier | Qt.MetaModifier))
                            return
                        const i = tab.currentRow
                        const p = i >= 0 ? tab.list[i] : null
                        if (event.key === Qt.Key_Down && (event.modifiers & Qt.AltModifier)) {
                            if (rowList.currentItem)
                                rowList.currentItem.openStatus()
                        } else if (event.key === Qt.Key_Right || event.key === Qt.Key_Plus || event.key === Qt.Key_Space) {
                            if (p !== null)
                                tab.setStatus(i, P.stepStatus(p, 1))
                        } else if (event.key === Qt.Key_Left || event.key === Qt.Key_Minus) {
                            if (p !== null)
                                tab.setStatus(i, P.stepStatus(p, -1))
                        } else if (event.key === Qt.Key_T) {
                            tab.changeType(i)
                        } else if (event.key === Qt.Key_P) {
                            if (p !== null && tab.browsable.indexOf(p.fs) >= 0)
                                tab.browse(tab.rows[i])
                        } else if (event.key === Qt.Key_A) {
                            tab.addPartition()
                        } else if (event.key === Qt.Key_B) {
                            if (tab.list.length > 0)
                                saveDialog.open()
                        } else if (event.key === Qt.Key_L) {
                            if (tab.canAdd)
                                openDialog.open()
                        } else if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                            if (tab.canWrite && tab.changes > 0)
                                tab.review()
                        } else {
                            return
                        }
                        event.accepted = true
                    }

                    delegate: Rectangle {
                        id: row
                        required property string key
                        required property int index
                        readonly property var p: tab.rowAt[key] || null
                        readonly property int at: tab.listIndexOf[key] !== undefined ? tab.listIndexOf[key] : -1
                        readonly property bool dim: p !== null && p.status === "deleted"
                        readonly property bool isCurrent: ListView.isCurrentItem
                        readonly property bool chosen: p !== null && p.index === tab.selectedIndex
                        readonly property var by: p !== null && at >= 0 ? tab.foundByText(p, at) : ({ text: "", tone: "idle" })
                        width: grid.tableWidth
                        height: grid.rowHeight
                        color: chosen ? Theme.selected : (rowArea.containsMouse || (isCurrent && rowList.activeFocus) ? Theme.hover : "transparent")
                        Accessible.role: Accessible.Row
                        Accessible.name: p === null ? "" : [tab.statusText(p.status), p.fs_name || qsTr("Unknown"), p.label || "",
                                          Theme.bytes(p.size), qsTr("sectors %1 to %2").arg(Theme.grouped(p.start)).arg(Theme.grouped(p.end)),
                                          by.text].filter(s => s.length > 0).join(", ")
                        Accessible.description: p !== null ? p.info || "" : ""
                        function openStatus() {
                            statusSelect.openMenu()
                        }

                        MouseArea {
                            id: rowArea
                            anchors.fill: parent
                            hoverEnabled: true
                            onClicked: {
                                rowList.currentIndex = row.index
                                rowList.forceActiveFocus()
                                if (row.p !== null)
                                    tab.select(row.p.index)
                            }
                            ToolTip.visible: containsMouse && row.p !== null
                            ToolTip.delay: 700
                            ToolTip.text: row.p === null ? ""
                                : [qsTr("Sectors %1 to %2").arg(Theme.grouped(row.p.start)).arg(Theme.grouped(row.p.end)), row.p.info || ""]
                                    .filter(s => s.length > 0).join("\n")
                        }
                        // The one picked on the map: a bar as well as the fill.
                        Rectangle {
                            width: 3
                            height: parent.height
                            color: Theme.accent
                            visible: row.chosen
                        }

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 14
                            anchors.rightMargin: 14
                            spacing: 0
                            visible: row.p !== null
                            Item {
                                Layout.preferredWidth: grid.statusW
                                implicitHeight: 28
                                SSelect {
                                    id: statusSelect
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: parent.width - 10
                                    arrows: false
                                    focusPolicy: Qt.NoFocus
                                    options: row.p === null ? [] : P.menuStatuses(row.p).map(s => ({ value: s, label: tab.statusText(s),
                                                                                                    short: tab.statusShort(s), hint: tab.statusHint(s) }))
                                    value: row.p !== null ? row.p.status : ""
                                    label: row.p !== null ? qsTr("Keep or leave out %1").arg(tab.partName(row.p)) : ""
                                    enabled: !tab.busy
                                    onPicked: v => tab.setStatus(row.at, v)
                                }
                            }
                            Cell {
                                cellWidth: grid.numberW
                                // Not in the drive's table yet: found, added or loaded.
                                text: row.p !== null && row.p.index > 0 ? row.p.index : qsTr("new")
                                color: Theme.text2
                            }
                            Item {
                                Layout.preferredWidth: grid.fsW
                                implicitHeight: 20
                                Row {
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: parent.width - 8
                                    spacing: 7
                                    Rectangle {
                                        anchors.verticalCenter: parent.verticalCenter
                                        width: 10
                                        height: 10
                                        color: row.p !== null ? Theme.fsColor(row.p.fs) : "transparent"
                                        opacity: row.dim ? 0.5 : 1
                                    }
                                    Text {
                                        width: parent.width - 17
                                        text: row.p !== null ? row.p.fs_name || qsTr("Unknown") : ""
                                        font.family: Theme.sans
                                        font.pixelSize: 13
                                        color: row.dim ? Theme.text2 : Theme.text
                                        elide: Text.ElideRight
                                    }
                                }
                            }
                            Cell {
                                id: labelCell
                                cellWidth: grid.labelW
                                rightPadding: 8
                                text: row.p !== null ? row.p.label || row.p.name || "" : ""
                                font.family: Theme.sans
                                font.pixelSize: 13
                                font.weight: Font.Medium
                                font.strikeout: row.dim
                                color: row.dim ? Theme.text2 : Theme.text
                                // Cut short in a narrow window: the whole name on hover.
                                HoverHandler { id: labelHover; enabled: labelCell.truncated }
                                ToolTip.visible: labelCell.truncated && labelHover.hovered
                                ToolTip.delay: 600
                                ToolTip.text: labelCell.text
                            }
                            Cell {
                                cellWidth: grid.startW
                                alignEnd: true
                                text: row.p !== null ? Theme.grouped(row.p.start) : ""
                                color: row.dim ? Theme.text2 : Theme.text
                            }
                            Cell {
                                cellWidth: grid.endW
                                visible: grid.showEnd
                                alignEnd: true
                                text: row.p !== null ? Theme.grouped(row.p.end) : ""
                                color: row.dim ? Theme.text2 : Theme.text
                            }
                            Cell {
                                cellWidth: grid.sizeW
                                alignEnd: true
                                text: row.p !== null ? Theme.bytes(row.p.size) : ""
                                font.strikeout: row.dim
                                color: row.dim ? Theme.text2 : Theme.text
                            }
                            Item {
                                Layout.preferredWidth: grid.byW
                                implicitHeight: 20
                                Row {
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: parent.width - 8
                                    spacing: 7
                                    Led {
                                        anchors.verticalCenter: parent.verticalCenter
                                        width: 7
                                        height: 7
                                        glow: false
                                        color: row.by.tone === "warn" ? Theme.warn : row.by.tone === "idle" ? Theme.idle : Theme.accent
                                    }
                                    Text {
                                        id: byText
                                        width: parent.width - 14
                                        text: row.by.text
                                        font.family: Theme.sans
                                        font.pixelSize: 13
                                        color: Theme.text2
                                        elide: Text.ElideRight
                                        // "Overlaps …" cut short in a narrow window: whole on hover.
                                        HoverHandler { id: byHover; enabled: byText.truncated }
                                        ToolTip.visible: byText.truncated && byHover.hovered
                                        ToolTip.delay: 600
                                        ToolTip.text: byText.text
                                    }
                                }
                            }
                            Item {
                                Layout.preferredWidth: grid.filesW
                                implicitHeight: 20
                                SButton {
                                    anchors.right: parent.right
                                    anchors.verticalCenter: parent.verticalCenter
                                    kind: "link"
                                    text: qsTr("Browse")
                                    focusPolicy: Qt.NoFocus
                                    visible: row.p !== null && tab.browsable.indexOf(row.p.fs) >= 0
                                    Accessible.name: row.p !== null ? qsTr("Browse the files on %1").arg(tab.partName(row.p)) : ""
                                    onClicked: tab.browse(row.p)
                                }
                                Text {
                                    anchors.right: parent.right
                                    anchors.verticalCenter: parent.verticalCenter
                                    visible: row.p !== null && tab.browsable.indexOf(row.p.fs) < 0
                                    text: "–"
                                    font.family: Theme.mono
                                    font.pixelSize: 12
                                    color: Theme.text3
                                    HoverHandler { id: noFiles }
                                    ToolTip.visible: noFiles.hovered
                                    ToolTip.delay: 400
                                    ToolTip.text: qsTr("Salvor can't list the files on this filesystem. Deep scan can still find them.")
                                }
                            }
                        }
                        Rectangle {
                            anchors.bottom: parent.bottom
                            width: parent.width
                            height: 1
                            color: Theme.lineSoft
                            visible: row.index < rowList.count - 1
                        }
                        Rectangle {
                            anchors.fill: parent
                            color: "transparent"
                            border.width: 2
                            border.color: Theme.focus
                            visible: row.isCurrent && rowList.activeFocus
                        }
                    }
                }

                ColumnLayout {
                    id: empty
                    width: hscroll.width
                    visible: tab.rows.length === 0
                    spacing: 10
                    // The search button is the one above the list.
                    Note {
                        Layout.leftMargin: 14
                        Layout.rightMargin: 14
                        Layout.topMargin: 14
                        Layout.bottomMargin: 14
                        text: tab.last === null ? qsTr("No partitions yet. Quick Search, above, looks across the drive for them.")
                            : tab.last.depth < 2 ? qsTr("No partitions found. Deeper Search, above, looks harder; Deep scan finds files without them.")
                            : qsTr("No partitions found. Deep scan finds files by their contents, without them.")
                    }
                }
            }
        }
    }

    // Change type and Add, and TestDisk's keys.
    ColumnLayout {
        Layout.fillWidth: true
        Layout.topMargin: -6
        visible: tab.ready && !tab.searching
        spacing: 6
        Flow {
            Layout.fillWidth: true
            spacing: 8
            Mark { name: "tools" }
            SButton {
                text: qsTr("Change type…")
                enabled: tab.canChangeType
                Accessible.description: tab.typeRow < 0 ? qsTr("Choose a partition in the list first") : ""
                onClicked: tab.changeType(tab.typeRow)
            }
            SButton {
                text: qsTr("Add partition…")
                enabled: tab.canAdd
                onClicked: tab.addPartition()
            }
        }
        Note {
            font.pixelSize: 12
            color: Theme.text3
            text: (tab.typeRow < 0 && tab.list.length > 1 ? qsTr("Choose a partition in the list to change its type.") + " " : "")
                + tab.keyHelp
        }
    }

    // ---- what TestDisk says about the list --------------------------------------------------------
    Callout {
        Layout.fillWidth: true
        visible: tab.ready && !tab.searching && tab.check !== null && !tab.check.can_write
        tone: "info"
        title: qsTr("TestDisk doesn't write this kind of table")
        text: tab.check !== null ? tab.check.cannot_write : ""
    }
    Callout {
        id: verdict
        Layout.fillWidth: true
        readonly property var d: P.differences(tab.list, tab.table)
        readonly property bool same: d.added.length + d.removed.length + d.changed.length === 0
        // The first partition it brings back that can be browsed, for the way that writes nothing.
        readonly property var browseFirst: tab.rows.find(r => r.found && r.status !== "deleted" && tab.browsable.indexOf(r.fs) >= 0) || null
        visible: tab.ready && !tab.searching && tab.check !== null && tab.check.can_write && P.written(tab.list).length > 0
                 && !written.visible && !(same && tab.last === null && tab.check.valid && !tab.untyped)
        tone: tab.check === null ? "info" : !tab.check.valid || tab.untyped ? "warn" : same ? "info" : "ok"
        title: tab.check === null ? ""
            : !tab.check.valid ? qsTr("These partitions can't all be in one table")
            : tab.untyped ? qsTr("Some partitions have no type")
            : same ? qsTr("Nothing to write")
            : tab.reviewOnly ? qsTr("Ready to review the table") : qsTr("Ready to write the table")
        text: {
            if (tab.check === null)
                return ""
            if (!tab.check.valid)
                return qsTr("Some overlap, or there are more primary partitions than the table holds. Choose Leave out for the ones that shouldn't be there; TestDisk writes only a list that can be a table.")
            if (tab.untyped)
                return qsTr("A partition loaded from a saved list comes back without its GPT type. Choose one with Change type… before writing.")
            if (same)
                return qsTr("This list is the table on the drive.")
            const names = d.added.map(p => tab.partName(tab.rowOf(p)))
            const kept = tab.list.filter((p, i) => p.status === "deleted" && P.overlaps(tab.list, i).length > 0)
            let text = names.length === 0 ? (tab.reviewOnly ? qsTr("This list would change the table on the drive.")
                                                            : qsTr("Writing this list changes the table on the drive."))
                : tab.reviewOnly ? qsTr("This table would bring %1 back as partitions you can open.", "", names.length).arg(tab.listText(names))
                : qsTr("Writing this table brings %1 back as partitions you can open.", "", names.length).arg(tab.listText(names))
            for (const p of kept)
                text += " " + qsTr("%1 stays out because it overlaps %2.").arg(tab.partName(tab.rowOf(p)))
                    .arg(tab.partName(tab.rowOf(tab.list[P.overlaps(tab.list, tab.list.indexOf(p))[0]])))
            if (browseFirst !== null)
                text += " " + qsTr("Safest first: browse %1 and copy what matters to another drive, which writes nothing to this one.").arg(tab.partName(browseFirst))
            text += " " + (tab.ewfImage ? qsTr("Salvor only reads E01 images, so Review shows what would change and writes nothing. To fix the table, make a plain copy with Create image, then open the copy and search it again.")
                           : Engine.readOnly ? qsTr("Read-only mode is on, so Review shows exactly what would change and writes nothing.")
                           : qsTr("The red Write button shows exactly what changes before anything is written."))
            return text
        }
        SButton {
            visible: verdict.browseFirst !== null && verdict.d.added.length > 0
            text: verdict.browseFirst !== null ? qsTr("Browse %1").arg(tab.partName(verdict.browseFirst)) : ""
            onClicked: tab.browse(verdict.browseFirst)
        }
        SButton {
            visible: tab.ewfImage
            text: qsTr("Make a plain copy…")
            Accessible.description: qsTr("Opens Create image, to copy this E01 to a plain image file that can be written")
            onClicked: tab.openTab("create-image")
        }
    }

    // After a write: it worked, and what still needs doing.
    Callout {
        id: written
        Layout.fillWidth: true
        visible: tab.ready && !tab.searching && tab.afterWrite !== null && tab.changes === 0
        announced: true
        tone: "ok"
        // Just written: the Write button has gone, so focus goes to what comes next.
        onVisibleChanged: if (visible && tab.focusWritten) {
            tab.focusWritten = false
            Qt.callLater(() => {
                tab.revealWanted(written, systemCallout.visible ? systemCallout : written)
                ;(writtenBrowse.visible ? writtenBrowse : writtenUndo).forceActiveFocus(Qt.TabFocusReason)
            })
        }
        readonly property var firstRow: tab.afterWrite === null ? null
            : tab.rows.find(r => tab.afterWrite.keys.indexOf(P.placeKey(r)) >= 0 && tab.browsable.indexOf(r.fs) >= 0) || null
        title: qsTr("The partition table is written")
        text: tab.afterWrite === null ? ""
            : (tab.afterWrite.names.length === 0 ? qsTr("The drive holds the table shown here.")
               : qsTr("%1 are back in the table.", "", tab.afterWrite.names.length).arg(tab.listText(tab.afterWrite.names)))
              + " " + qsTr("Salvor kept the sectors it replaced, so the write can be undone, even after Salvor restarts.")
        SButton {
            id: writtenBrowse
            visible: written.firstRow !== null
            text: written.firstRow !== null ? qsTr("Browse %1").arg(tab.partName(written.firstRow)) : ""
            onClicked: tab.browse(written.firstRow)
        }
        SButton {
            id: writtenUndo
            kind: "quiet"
            text: qsTr("Undo this write…")
            Accessible.description: qsTr("Puts back the sectors this write replaced. Writes to the drive.")
            onClicked: undoDialog.ask(tab.lastWrite)
        }
    }
    // The system didn't take the whole table (Linux, a partition in use; or it couldn't
    // re-read at all): what that means and what to do, in the list's own names.
    Callout {
        id: systemCallout
        Layout.fillWidth: true
        readonly property var v: tab.systemView
        visible: tab.ready && !tab.searching && v !== null
        announced: true
        tone: "warn"
        title: v === null ? ""
            : v.reread === "failed" ? (v.undo ? qsTr("The system still shows the partitions as they were before the undo")
                                              : qsTr("The system still shows the old partitions"))
            : v.kept.length === 1 ? qsTr("The system still sees %1 where it was").arg(v.kept[0])
            : qsTr("The system still sees some partitions where they were")
        text: {
            if (v === null)
                return ""
            const after = qsTr("Salvor already reads the table on the drive.")
            if (v.reread === "failed")
                return qsTr("Unplug the drive and plug it in again, or restart the computer, before you open its partitions in other programs.")
                    + " " + after + (v.message.length > 0 ? " (" + v.message + ")" : "")
            return qsTr("Something on this computer is using %1, so the system left them where they were and took the rest of the table. Before you open this drive's partitions in other programs, close what's using them, then unplug the drive and plug it in again, or restart.", "", Math.max(1, v.kept.length))
                .arg(v.kept.length === 0 ? qsTr("a partition") : tab.listText(v.kept)) + " " + after
        }
    }
    Callout {
        Layout.fillWidth: true
        visible: written.visible && tab.afterWrite.rebuild.length > 0
        tone: "warn"
        title: written.visible && tab.afterWrite.rebuild.length === 1 ? qsTr("%1 needs its boot sector rebuilt").arg(tab.afterWrite.rebuild[0])
                                                                      : qsTr("Some partitions need their boot sector rebuilt")
        text: written.visible ? qsTr("%1 was found through a backup boot sector, so the boot sector at its start is damaged and the system can't open it yet. The Repair tab puts it back from its backup or rebuilds it; Browse here copies its files off meanwhile.")
                                    .arg(tab.listText(tab.afterWrite.rebuild)) : ""
        SButton {
            text: qsTr("Open Repair")
            onClicked: tab.openTab("repair")
        }
    }

    Callout {
        Layout.fillWidth: true
        visible: tab.ready && !tab.searching && tab.last !== null && tab.last.beyond_end.length > 0
        tone: "warn"
        title: qsTr("Some partitions end past the end of this drive")
        text: qsTr("The drive seems smaller than it was: it may have been copied to a smaller one, or part of it is hidden. They're left out of the list; TestDisk's own view below shows them.")
    }
    Callout {
        Layout.fillWidth: true
        // An E01 records no drive layout (TestDisk reads it with one head), and nothing is
        // written to it, so the layout has nothing to put in the wrong place.
        visible: tab.ready && !tab.searching && tab.last !== null && tab.last.geometry !== null && !tab.ewfImage
        tone: "warn"
        title: qsTr("The partitions found suggest another drive layout")
        text: tab.last !== null && tab.last.geometry !== null
            ? qsTr("This kind of table counts in cylinders, and the partitions found fit %2 heads per cylinder, not the %1 the drive reports. With the wrong number, partitions are put in the wrong place. Choosing the geometry comes with Disk tools.")
                  .arg(tab.last.geometry.heads).arg(tab.last.geometry.suggested_heads)
            : ""
    }

    // TestDisk's own text, for those who read it.
    Disclosure {
        id: ownView
        Layout.fillWidth: true
        readonly property var lines: {
            if (!tab.ready || tab.searching)
                return []
            if (tab.last !== null)
                return tab.last.lines.concat(tab.last.beyond_end.length > 0 ? [qsTr("Past the end of the drive:")].concat(tab.last.beyond_end) : [])
            return tab.session !== null && tab.session.messages ? tab.session.messages : []
        }
        visible: lines.length > 0
        title: qsTr("TestDisk's own view")
        note: tab.last !== null ? qsTr("what the search found, as TestDisk shows it") : qsTr("what TestDisk read in the table")
        open: tab.expert
        Lines {
            text: ownView.lines.join("\n")
        }
    }

    // ---- save, load and write -----------------------------------------------------------------
    Rectangle {
        Layout.fillWidth: true
        Layout.topMargin: 4
        implicitHeight: 1
        color: Theme.line
        visible: tab.ready
    }
    RowLayout {
        Layout.fillWidth: true
        visible: tab.ready
        spacing: 10
        Mark { name: "write" }
        SButton {
            text: qsTr("Save this list…")
            enabled: !tab.busy && !tab.searching && tab.list.length > 0
            Accessible.description: qsTr("Saves the list as TestDisk's backup.log, to load later here or in TestDisk")
            onClicked: saveDialog.open()
        }
        SButton {
            text: qsTr("Load a saved list…")
            enabled: !tab.busy && !tab.searching && tab.canAdd
            onClicked: openDialog.open()
        }
        Text {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignRight
            // Narrow: one short line between the buttons.
            text: tab.changes === 0 ? qsTr("Nothing to write.")
                : tab.ewfImage ? (tab.width < 820 ? qsTr("E01 images are only read")
                                  : qsTr("Salvor only reads E01 images, so nothing can be written. Review shows what would be."))
                : Engine.readOnly ? (tab.width < 820 ? qsTr("Read-only mode is on")
                                    : qsTr("Read-only mode is on, so nothing can be written. Review shows what would be."))
                : tab.width < 820 ? qsTr("%n changes, not written", "", tab.changes)
                : qsTr("%n changes waiting. Nothing has been written yet.", "", tab.changes)
            font.family: Theme.sans
            font.pixelSize: 13
            color: Theme.text2
            wrapMode: Text.Wrap
        }
        SButton {
            visible: tab.changes > 0
            kind: tab.reviewOnly ? "default" : "danger"
            text: tab.reviewOnly ? qsTr("Review the changes…") : qsTr("Write partition table…")
            enabled: tab.canWrite
            Accessible.description: tab.ewfImage ? qsTr("Shows what would be written. Salvor only reads E01 images, so nothing is.")
                : Engine.readOnly ? qsTr("Shows what would be written. Read-only mode is on, so nothing is.")
                : qsTr("Shows what changes before anything is written")
            onClicked: tab.review()
        }
    }

    // Screenshot aid: SALVOR_DEV_PARTITIONS=<steps>, run once the table is read, separated
    // by ";": search[:depth] (waits for it to end), status:<row>:<status>, select:<row>,
    // type:<row> (Change type…), add (Add partition…), review (Write partition table…),
    // write (its red Write, once staged), browse:<row> (the Files tab on that partition),
    // load:<file> (a backup file's saves), options (Search options), focus (the list),
    // reread:<partly|failed> (after write: shows how a real drive's system could have taken
    // it, which an image never does; nothing is written), reveal (scrolls to the result of
    // the write, as focusing it after a real write does).
    property bool devDone: false
    onReadyChanged: {
        const spec = Desktop.devOption("partitions")
        if (devDone || spec.length === 0 || !ready)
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
        if (parts[0] === "search") {
            search(Number(parts[1] || 0))
            devTimer.until(() => !tab.searching && !tab.busy, () => tab.devSteps(rest))
            return
        }
        if (parts[0] === "status")
            setStatus(Number(parts[1]), parts[2])
        else if (parts[0] === "select")
            currentKey = rows[Number(parts[1])].key
        else if (parts[0] === "type")
            changeType(Number(parts[1]))
        else if (parts[0] === "add")
            addPartition()
        else if (parts[0] === "review")
            review()
        else if (parts[0] === "write") {
            // Screenshots write to image files only, and only as the button could.
            if (!(result && result.source && result.source.image)) {
                console.warn("SALVOR_DEV_PARTITIONS: write refused, the source isn't an image file")
                return
            }
            devTimer.until(() => reviewDialog.staged !== null, () => {
                if (reviewDialog.canWrite)
                    reviewDialog.write()
                tab.devSteps(rest)
            })
            return
        } else if (parts[0] === "browse")
            browse(rows[Number(parts[1])])
        else if (parts[0] === "load")
            readBackup(parts.slice(1).join(":"))
        else if (parts[0] === "options")
            options.open()
        else if (parts[0] === "focus")
            rowList.forceActiveFocus(Qt.TabFocusReason)
        else if (parts[0] === "reveal" && written.visible)
            revealWanted(written, systemCallout.visible ? systemCallout : written)
        else if (parts[0] === "reread") {
            devTimer.until(() => tab.afterWrite !== null, () => {
                const shown = Object.assign({}, tab.afterWrites)
                const first = tab.rows.find(r => r.status !== "deleted")
                shown[tab.path] = Object.assign({}, tab.afterWrites[tab.path], {
                    reread: parts[1],
                    reread_kept: parts[1] === "partly" && first ? [{ number: 1, name: "sdb1", start: first.start * tab.source.sector_size }] : [],
                    reread_message: parts[1] === "partly"
                        ? "The system knows the new table except partition sdb1: something is using it (Device or resource busy), so the system keeps its old place until it restarts or the drive is plugged in again."
                        : "The system is still using a partition on this drive, so it keeps the old partition list until it restarts or the drive is plugged in again."
                })
                tab.afterWrites = shown
                tab.devSteps(rest)
            })
            return
        }
        next()
    }
    Timer {
        id: devTimer
        property var then: null
        property var test: null
        interval: 700
        function after(f) {
            test = null
            then = f
            restart()
        }
        function until(t, f) {
            test = t
            then = f
            restart()
        }
        onTriggered: {
            if (test !== null && !test()) {
                restart()
                return
            }
            if (then)
                then()
        }
    }

    // ---- dialogs ---------------------------------------------------------------------------------
    PartitionTypeDialog {
        id: typeDialog
        onChosen: code => {
            const i = tab.list.indexOf(typeDialog.partition)
            if (i >= 0)
                tab.edit(tab.path, P.withType(tab.list, i, code))
        }
    }
    AddPartitionDialog {
        id: addDialog
        onAdd: (start, end, type) => tab.added(start, end, type)
    }
    LoadBackupDialog {
        id: loadDialog
        onChosen: index => tab.loadBackup(index)
    }
    ReviewChangesDialog {
        id: reviewDialog
        onWritten: (r, staged) => tab.wrote(r, staged)
        onReadAgain: at => {
            tab.forget(at)
            tab.reopen()
        }
        onSettingsWanted: section => tab.settingsWanted(section)
        onCreateImageWanted: tab.openTab("create-image")
    }
    UndoWriteDialog {
        id: undoDialog
        onSettingsWanted: section => tab.settingsWanted(section)
        onDone: (path, text, ok) => {
            tab.noted(text, true)
            if (ok)
                tab.reopen()
        }
    }
    FileDialog {
        id: saveDialog
        title: qsTr("Save the partition list")
        fileMode: FileDialog.SaveFile
        defaultSuffix: "log"
        nameFilters: [qsTr("TestDisk partition lists (*.log)"), qsTr("All files (*)")]
        currentFolder: Desktop.fileUrl(AppSettings.saveFolder.length > 0 ? AppSettings.saveFolder : Desktop.homeFolder())
        selectedFile: Desktop.fileUrl(Desktop.joinPath(AppSettings.saveFolder.length > 0 ? AppSettings.saveFolder : Desktop.homeFolder(), "backup.log"))
        onAccepted: tab.saveBackup(Desktop.localPath(selectedFile))
    }
    FileDialog {
        id: openDialog
        title: qsTr("Load a saved partition list")
        fileMode: FileDialog.OpenFile
        nameFilters: [qsTr("TestDisk partition lists (*.log)"), qsTr("All files (*)")]
        currentFolder: Desktop.fileUrl(AppSettings.saveFolder.length > 0 ? AppSettings.saveFolder : Desktop.homeFolder())
        onAccepted: tab.readBackup(Desktop.localPath(selectedFile))
    }
}
