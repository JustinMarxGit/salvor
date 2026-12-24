pragma ComponentBehavior: Bound
// Partitions (TestDisk's Analyse): the table on the drive and its structure check,
// Quick and Deeper Search for partitions it lost, each one's status (TestDisk's P * L D
// keys work), its type, partitions added by hand, TestDisk's backup.log, and the table
// written back after Review changes. Every step runs TestDisk's own code in the engine;
// nothing reaches the drive before the red Write, and Undo in Activity puts it back.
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
    // A line for Activity, and whether it's worth a toast too.
    signal noted(string text, bool toast)
    // The drive was written: read it again.
    signal reopen()
    spacing: 16

    readonly property var source: result ? result.source : null
    readonly property string tableType: result ? result.table.type : ""
    readonly property bool gpt: tableType === "gpt"
    readonly property string driveName: source ? Theme.sourceName(source) : ""

    // ---- each drive's list ------------------------------------------------------------
    // By path, kept while you look at other drives: name; tableType; table (the partitions
    // on the drive, from check_partitions); messages (what TestDisk read about it); list
    // (the list here: the table, a search's results, edited); origins (where each came
    // from, by place); check ({valid, can_write, cannot_write} for the list); search (the
    // last one: depth, elapsed, result, beyond_end, geometry, found); busy; problem; seq.
    property var sessions: ({})
    property int seq: 0
    property var undoneSeen: []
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
            Engine.setPending(at, { path: at, name: s.name, what: "partition-table", changes: count })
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
        update(at, { name: driveName, tableType: type, busy: true, problem: null, seq: n, table: null, list: null,
                     origins: {}, search: null, check: null, messages: [] })
        Engine.call("check_partitions", { path: at, table: type }, (r, e) => {
            const s = tab.sessions[at]
            if (!s || s.seq !== n)
                return
            if (e.code) {
                tab.update(at, { busy: false, problem: e })
                return
            }
            tab.update(at, { busy: false, table: r.partitions, list: r.partitions, messages: r.messages || [],
                             check: { valid: r.valid, can_write: r.can_write, cannot_write: r.cannot_write || "" } })
        })
    }
    onVisibleChanged: Qt.callLater(ensure)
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
                tab.update(job.path, { problem: { code: f.code || "failed", message: f.message || "" } })
                return
            }
            const found = f.partitions || []
            tab.update(job.path, {
                list: found,
                origins: P.noteOrigins(s.origins || {}, found, depth > 0 ? "deeper" : "quick"),
                check: { valid: f.valid, can_write: f.can_write, cannot_write: f.cannot_write || "" },
                problem: null,
                search: { depth: depth, elapsed: f.elapsed || 0, result: f.result, beyond_end: f.beyond_end || [],
                          geometry: f.geometry || null, found: P.differences(found, s.table).added.length }
            })
        }
        // A write undone: the drive holds the old table again, so the list is read anew.
        function onWritesChanged() {
            for (const w of Engine.writes) {
                if (w.undone && tab.undoneSeen.indexOf(w.id) < 0) {
                    tab.undoneSeen = tab.undoneSeen.concat([w.id])
                    if (tab.sessions[w.path] !== undefined)
                        tab.forget(w.path)
                }
            }
            Qt.callLater(tab.ensure)
        }
        function onJobRefused(path, message, kind) {
            if (kind === "partition-search" && tab.sessions[path])
                tab.update(path, { problem: { code: "refused", message: message } })
        }
    }

    // The list changed here: checked again by TestDisk, which may name a partition anew
    // (a type chosen) and says whether the list can be written.
    function edit(newList, origins) {
        const at = path
        const n = nextSeq()
        update(at, { list: newList, seq: n, checking: true, origins: origins || session.origins })
        Engine.call("check_partitions", { path: at, table: tableType, partitions: P.sendable(newList) }, (r, e) => {
            const s = tab.sessions[at]
            if (!s || s.seq !== n)
                return
            if (e.code) {
                tab.update(at, { checking: false, problem: e })
                return
            }
            tab.update(at, { checking: false, problem: null, list: r.partitions,
                             check: { valid: r.valid, can_write: r.can_write, cannot_write: r.cannot_write || "" } })
        })
    }
    function setStatus(i, status) {
        if (i < 0 || i >= list.length || list[i].status === status)
            return
        edit(P.withStatus(list, i, status))
    }

    // ---- searching ------------------------------------------------------------------------
    property bool align: true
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
        Engine.searchPartitions({ path: path, table: tableType, depth: depth, align: align })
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
    function depthName(depth) {
        return depth === 0 ? qsTr("Quick Search") : qsTr("Deeper Search")
    }
    Shortcut {
        sequence: "F"
        enabled: tab.visible && tab.searching
        onActivated: Engine.controlJob(tab.searchJob.id, "skip")
    }
    Shortcut {
        sequences: ["+", "Shift++"]
        enabled: tab.visible && tab.searching
        onActivated: Engine.controlJob(tab.searchJob.id, "jump")
    }

    // ---- the rows ---------------------------------------------------------------------------
    // The row the keys act on, by place (the list is put in TestDisk's order after a check).
    property string currentKey: ""
    readonly property int currentRow: {
        for (let i = 0; i < list.length; i++) {
            if (P.placeKey(list[i]) === currentKey)
                return i
        }
        return -1
    }
    function statusLabel(status) {
        switch (status) {
        case "primary": return qsTr("Primary")
        case "bootable": return qsTr("Bootable")
        case "logical": return qsTr("Logical")
        case "extended": return qsTr("Extended")
        case "deleted": return qsTr("Deleted")
        default: return status
        }
    }
    // "PHOTOS", "PHOTOS and home", "DATA, PHOTOS and home".
    function listText(names) {
        if (names.length <= 1)
            return names.join("")
        return qsTr("%1 and %2").arg(names.slice(0, -1).join(", ")).arg(names[names.length - 1])
    }
    function partName(p) {
        return p.label || p.name || Theme.partitionName(path, p.index) || (p.fs_name ? p.fs_name + " " + Theme.bytes(p.size) : qsTr("the partition"))
    }
    readonly property var browsable: ["fat12", "fat16", "fat32", "exfat", "ntfs", "ext2", "ext3", "ext4"]
    function foundByText(p, i) {
        const over = P.overlaps(list, i)
        if (over.length > 0)
            return { text: qsTr("Overlaps %1").arg(partName(list[over[0]])), tone: "warn" }
        switch (P.foundBy(p, table, session && session.origins ? session.origins : {})) {
        case "table": return { text: qsTr("Current table"), tone: "idle" }
        case "backup_boot_sector": return { text: qsTr("Backup boot sector"), tone: "accent" }
        case "deeper": return { text: qsTr("Deeper Search"), tone: "accent" }
        case "file": return { text: qsTr("Backup file"), tone: "accent" }
        case "hand": return { text: qsTr("Added by hand"), tone: "accent" }
        default: return { text: qsTr("Quick Search"), tone: "accent" }
        }
    }

    // ---- types, adding, backups ---------------------------------------------------------------
    property var typesCache: ({})
    // partition_types for this table, then f(reply); cached.
    function withTypes(f) {
        const type = tableType
        if (typesCache[type] !== undefined) {
            f(typesCache[type])
            return
        }
        Engine.call("partition_types", { table: type }, (r, e) => {
            if (e.code)
                return
            const next = Object.assign({}, tab.typesCache)
            next[type] = r
            tab.typesCache = next
            f(r)
        })
    }
    function changeType(i) {
        const p = list[i]
        typeDialog.ask(p, partName(p), typesCache[tableType] || null, gpt)
        withTypes(r => typeDialog.setTypes(r))
    }
    function addPartition() {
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
            tab.currentKey = P.placeKey(p)
            tab.noted(qsTr("Added a partition to the list for %1: %2, sectors %3 to %4")
                          .arg(tab.driveName).arg(p.fs_name || qsTr("unknown filesystem"))
                          .arg(Theme.grouped(p.start)).arg(Theme.grouped(p.end)), false)
        })
    }
    function saveBackup(file) {
        Engine.call("save_partitions", { path: path, table: tableType, file: file, partitions: P.sendable(list) }, (r, e) => {
            const text = e.code ? qsTr("The partition list wasn't saved: %1").arg(e.message)
                                : r.partitions === 1 ? qsTr("Saved 1 partition to %1").arg(r.file)
                                : qsTr("Saved %1 partitions to %2").arg(r.partitions).arg(r.file)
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
    // What writing does, in words, for Review changes.
    function summary() {
        const d = P.differences(list, table)
        const out = []
        for (const p of d.added)
            out.push(qsTr("%1 is added, %2").arg(partName(p)).arg(statusLabel(p.status).toLowerCase()))
        for (const p of d.changed) {
            const t = table.find(x => P.placeKey(x) === P.placeKey(p))
            if (t.status !== p.status)
                out.push(qsTr("%1 becomes %2").arg(partName(p)).arg(statusLabel(p.status).toLowerCase()))
            else
                out.push(qsTr("%1 gets type %2").arg(partName(p)).arg(P.typeText(P.typeOf(p))))
        }
        for (const t of d.removed)
            out.push(qsTr("%1 leaves the table").arg(partName(t)))
        return out
    }
    function review() {
        reviewDialog.show(path, source, tableType, P.sendable(list), summary())
    }
    function wrote(r, staged) {
        const at = path
        const name = driveName
        forget(at)
        noted(qsTr("Wrote the partition table to %1 (%2 bytes). The sectors it replaced are in %3")
                  .arg(name).arg(r.written).arg(r.backup), true)
        if (r.reread === "failed")
            noted(qsTr("The system still shows the old partitions of %1 until it's unplugged or the computer restarts: %2")
                      .arg(name).arg(r.reread_message || ""), false)
        const rebuild = (staged.table || []).filter(p => p.backup_boot_sector === true).map(p => partName(p))
        if (rebuild.length > 0)
            noted(qsTr("%1 was found through its backup boot sector: its own boot sector needs rebuilding before the system can open it.")
                      .arg(rebuild.join(", ")), false)
        reopen()
    }

    // ---- what search brings you to ------------------------------------------------------------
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
                    text: tab.last !== null ? qsTr("Lost partitions") : qsTr("The partition table")
                    font.family: Theme.sans
                    font.pixelSize: 18
                    font.weight: Font.DemiBold
                    color: Theme.text
                    Accessible.role: Accessible.Heading
                }
                Tag { text: "TestDisk · Analyse" }
            }
            Note {
                text: {
                    if (!tab.ready)
                        return tab.busy ? qsTr("TestDisk is reading the partition table…") : ""
                    if (tab.searching)
                        return qsTr("%1 is looking across the whole drive for the start of every filesystem TestDisk knows.").arg(tab.depthName(tab.searchJob.params.depth || 0))
                    const l = tab.last
                    if (l === null) {
                        const n = tab.table.length
                        return (n === 0 ? qsTr("The table on this drive lists no partitions.")
                                : n === 1 ? qsTr("The table on this drive lists 1 partition.")
                                : qsTr("The table on this drive lists %1 partitions.").arg(n))
                            + " " + qsTr("Quick Search looks for partitions it has lost, and nothing is written until you say so.")
                    }
                    const how = l.result === "stopped" ? qsTr("%1 was stopped after %2").arg(tab.depthName(l.depth)).arg(tab.spanText(l.elapsed))
                                                       : qsTr("%1 finished in %2").arg(tab.depthName(l.depth)).arg(tab.spanText(l.elapsed))
                    if (l.found === 0)
                        return qsTr("%1 and found nothing the table doesn't list.").arg(how)
                            + (l.depth < 2 ? " " + qsTr("Deeper Search looks in more places, and inside the partitions it finds.") : "")
                    return (l.found === 1 ? qsTr("%1 and found 1 partition the table doesn't list.").arg(how)
                                          : qsTr("%1 and found %2 partitions the table doesn't list.").arg(how).arg(l.found))
                        + " " + qsTr("Set each one's status, then write the table.")
                }
            }
        }
        RowLayout {
            Layout.alignment: Qt.AlignBottom
            spacing: 8
            visible: tab.ready && !tab.searching
            SButton {
                text: tab.last === null ? qsTr("Quick Search") : tab.last.depth === 0 ? qsTr("Deeper Search") : qsTr("Search deeper again")
                enabled: Engine.state === Engine.Ready && !tab.busy
                onClicked: tab.search(tab.nextDepth)
                ToolTip.visible: hovered && tab.last !== null && tab.last.depth >= 1
                ToolTip.delay: 500
                ToolTip.text: qsTr("TestDisk's Deeper Search after a Deeper Search: more places on every track. Slow.")
            }
            SButton {
                kind: "link"
                text: qsTr("Search options")
                onClicked: options.open()
                Popup {
                    id: options
                    y: parent.height + 8
                    x: parent.width - width
                    width: 320
                    padding: 14
                    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent
                    background: Rectangle {
                        radius: 4
                        color: Theme.field
                        border.width: 1
                        border.color: Theme.boxLine
                    }
                    contentItem: ColumnLayout {
                        spacing: 10
                        SCheck {
                            Layout.fillWidth: true
                            text: qsTr("Align partitions")
                            description: qsTr("Round each partition's end up to a cylinder, or to 1 MiB for one that starts on a MiB, as TestDisk's Align does. Turn it off for partitions made by tools that don't align.")
                            checked: tab.align
                            onToggled: tab.align = checked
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
                        SButton {
                            kind: "link"
                            text: qsTr("Start again from the table on the drive")
                            Accessible.description: qsTr("Forgets the search results and the changes here")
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
        Layout.fillWidth: true
        visible: tab.session !== null && tab.session.problem !== null && tab.session.problem !== undefined
        tone: "warn"
        title: qsTr("TestDisk couldn't finish that")
        text: visible ? tab.session.problem.message : ""
        SButton {
            visible: !tab.ready
            text: qsTr("Try again")
            onClicked: tab.readTable()
        }
    }

    // ---- a search running ------------------------------------------------------------------------
    Rectangle {
        Layout.fillWidth: true
        visible: tab.searching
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
            RowLayout {
                Layout.fillWidth: true
                spacing: 10
                Led {
                    color: Theme.warn
                }
                Text {
                    Layout.fillWidth: true
                    text: tab.searchJob === null ? ""
                        : tab.searchJob.state === "stopping" ? qsTr("Stopping… TestDisk still looks where the table points.")
                        : (running.p.phase === "deeper" ? qsTr("Deeper Search") : qsTr("Quick Search"))
                          + (running.p.total > 0 ? " · " + Math.floor(running.p.done / running.p.total * 100) + "%" : "")
                    font.family: Theme.sans
                    font.pixelSize: 15
                    font.weight: Font.Medium
                    color: Theme.text
                }
                Text {
                    text: running.p.elapsed !== undefined ? tab.spanText(running.p.elapsed) : ""
                    font.family: Theme.mono
                    font.pixelSize: 12
                    color: Theme.text2
                }
            }
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 6
                radius: 3
                color: Theme.lineSoft
                Rectangle {
                    width: running.p.total > 0 ? parent.width * Math.min(1, running.p.done / running.p.total) : 0
                    height: parent.height
                    radius: 3
                    color: Theme.accent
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
            SectionLabel {
                Layout.topMargin: 4
                text: tab.searchJob && tab.searchJob.found.length > 0
                    ? qsTr("Found so far") : qsTr("Nothing found yet")
            }
            Text {
                Layout.fillWidth: true
                visible: tab.searchJob !== null && tab.searchJob.found.length > 0
                text: tab.searchJob ? tab.searchJob.found.slice(-12).join("\n") : ""
                font.family: Theme.mono
                font.pixelSize: 12
                color: Theme.text
                elide: Text.ElideRight
            }
            RowLayout {
                Layout.topMargin: 4
                spacing: 8
                SButton {
                    text: qsTr("Stop")
                    enabled: tab.searchJob !== null && tab.searchJob.state !== "stopping"
                    onClicked: Engine.stopJob(tab.searchJob.id)
                }
                SButton {
                    kind: "quiet"
                    text: qsTr("Skip ahead")
                    enabled: tab.searchJob !== null && tab.searchJob.state === "running"
                    Accessible.description: qsTr("On to the next place the table or a partition found points at. Key: F")
                    onClicked: Engine.controlJob(tab.searchJob.id, "skip")
                }
                SButton {
                    kind: "quiet"
                    text: qsTr("Jump 5% ahead")
                    enabled: tab.searchJob !== null && tab.searchJob.state === "running"
                    Accessible.description: qsTr("Key: +")
                    onClicked: Engine.controlJob(tab.searchJob.id, "jump")
                }
                Text {
                    Layout.leftMargin: 8
                    text: qsTr("TestDisk keys: F skips ahead · + jumps 5%")
                    font.family: Theme.mono
                    font.pixelSize: 12
                    color: Theme.text3
                }
            }
        }
    }

    // ---- the list -------------------------------------------------------------------------------
    Rectangle {
        id: grid
        Layout.fillWidth: true
        visible: tab.ready && !tab.searching
        implicitHeight: lines.implicitHeight + 2
        radius: 4
        color: Theme.field
        border.width: 1
        border.color: Theme.line
        clip: true
        // STATUS # FILESYSTEM LABEL START END SIZE FOUND-BY FILES
        readonly property var columns: [0.15, 0.05, 0.12, 0.12, 0.13, 0.13, 0.09, 0.15, 0.06]
        function w(column) {
            return (width - 28) * columns[column]
        }

        component Cell: Text {
            property int column: 0
            property bool alignEnd: false
            Layout.preferredWidth: grid.w(column)
            font.family: Theme.mono
            font.pixelSize: 13
            color: Theme.text
            elide: Text.ElideRight
            horizontalAlignment: alignEnd ? Text.AlignRight : Text.AlignLeft
            rightPadding: alignEnd ? 12 : 0
        }

        ColumnLayout {
            id: lines
            x: 1
            y: 1
            width: grid.width - 2
            spacing: 0

            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 34
                color: Theme.tableHead
                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 14
                    anchors.rightMargin: 14
                    spacing: 0
                    Repeater {
                        model: [qsTr("Status"), "#", qsTr("Filesystem"), qsTr("Label"), qsTr("Start sector"),
                                qsTr("End sector"), qsTr("Size"), qsTr("Found by"), qsTr("Files")]
                        delegate: Cell {
                            required property string modelData
                            required property int index
                            column: index
                            alignEnd: index >= 4 && index <= 6
                            horizontalAlignment: index >= 4 && index <= 6 || index === 8 ? Text.AlignRight : Text.AlignLeft
                            text: modelData
                            font.pixelSize: 11
                            font.weight: Font.Medium
                            font.letterSpacing: 0.6
                            font.capitalization: Font.AllUppercase
                            color: Theme.text3
                        }
                    }
                }
                Rectangle {
                    anchors.bottom: parent.bottom
                    width: parent.width
                    height: 1
                    color: Theme.line
                }
            }

            Repeater {
                model: tab.rows
                delegate: Rectangle {
                    id: row
                    required property var modelData
                    required property int index
                    readonly property bool dim: modelData.status === "deleted"
                    readonly property bool current: tab.currentRow === index
                    readonly property var by: tab.foundByText(modelData, index)
                    Layout.fillWidth: true
                    implicitHeight: 40
                    activeFocusOnTab: true
                    color: modelData.index === tab.selectedIndex ? Theme.selected
                         : (rowArea.containsMouse || current ? Theme.hover : "transparent")
                    Accessible.role: Accessible.Row
                    Accessible.name: [tab.statusLabel(modelData.status), modelData.fs_name || qsTr("Unknown"), modelData.label || "",
                                      Theme.bytes(modelData.size), by.text].filter(s => s.length > 0).join(", ")
                    onActiveFocusChanged: if (activeFocus) tab.currentKey = P.placeKey(modelData)
                    // TestDisk's keys on its list: P * L D, the arrows through the statuses.
                    Keys.onPressed: event => {
                        const s = P.keyStatus(row.modelData, event.text)
                        if (s !== null) {
                            tab.setStatus(row.index, s)
                            event.accepted = true
                        } else if (event.key === Qt.Key_Left || event.key === Qt.Key_Right) {
                            tab.setStatus(row.index, P.stepStatus(row.modelData, event.key === Qt.Key_Right ? 1 : -1))
                            event.accepted = true
                        } else if (event.key === Qt.Key_Up || event.key === Qt.Key_Down) {
                            const next = row.index + (event.key === Qt.Key_Down ? 1 : -1)
                            const target = row.parent.children.find(c => c.index === next && c.activeFocusOnTab)
                            if (target)
                                target.forceActiveFocus()
                            event.accepted = true
                        } else if (event.key === Qt.Key_T) {
                            tab.changeType(row.index)
                            event.accepted = true
                        }
                    }

                    MouseArea {
                        id: rowArea
                        anchors.fill: parent
                        hoverEnabled: true
                        onClicked: {
                            row.forceActiveFocus()
                            tab.select(row.modelData.index)
                        }
                        ToolTip.visible: containsMouse && (row.modelData.info || "").length > 0
                        ToolTip.delay: 600
                        ToolTip.text: row.modelData.info || ""
                    }

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 14
                        anchors.rightMargin: 14
                        spacing: 0
                        Item {
                            Layout.preferredWidth: grid.w(0)
                            implicitHeight: 30
                            SSelect {
                                anchors.verticalCenter: parent.verticalCenter
                                width: Math.min(parent.width - 10, 140)
                                options: (row.modelData.statuses || [row.modelData.status]).map(s => ({ value: s, label: tab.statusLabel(s) }))
                                value: row.modelData.status
                                dim: row.dim
                                label: qsTr("Status of %1").arg(tab.partName(row.modelData))
                                enabled: !tab.busy
                                onPicked: v => tab.setStatus(row.index, v)
                            }
                        }
                        Cell {
                            column: 1
                            text: row.modelData.index > 0 ? row.modelData.index : "–"
                            color: Theme.text2
                        }
                        Item {
                            Layout.preferredWidth: grid.w(2)
                            implicitHeight: 20
                            Row {
                                anchors.verticalCenter: parent.verticalCenter
                                width: parent.width
                                spacing: 7
                                Rectangle {
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 10
                                    height: 10
                                    color: Theme.fsColor(row.modelData.fs)
                                }
                                Text {
                                    width: parent.width - 17
                                    text: row.modelData.fs_name || qsTr("Unknown")
                                    font.family: Theme.sans
                                    font.pixelSize: 13
                                    color: row.dim ? Theme.text2 : Theme.text
                                    elide: Text.ElideRight
                                }
                            }
                        }
                        Cell {
                            column: 3
                            text: row.modelData.label || row.modelData.name || ""
                            font.family: Theme.sans
                            font.weight: Font.Medium
                            color: row.dim ? Theme.text2 : Theme.text
                        }
                        Cell {
                            column: 4
                            alignEnd: true
                            text: Theme.grouped(row.modelData.start)
                            color: row.dim ? Theme.text2 : Theme.text
                        }
                        Cell {
                            column: 5
                            alignEnd: true
                            text: Theme.grouped(row.modelData.end)
                            color: row.dim ? Theme.text2 : Theme.text
                        }
                        Cell {
                            column: 6
                            alignEnd: true
                            text: Theme.bytes(row.modelData.size)
                            color: row.dim ? Theme.text2 : Theme.text
                        }
                        Item {
                            Layout.preferredWidth: grid.w(7)
                            implicitHeight: 20
                            Row {
                                anchors.verticalCenter: parent.verticalCenter
                                width: parent.width
                                spacing: 7
                                Led {
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 7
                                    height: 7
                                    glow: false
                                    color: row.by.tone === "warn" ? Theme.warn : row.by.tone === "idle" ? Theme.idle : Theme.accent
                                }
                                Text {
                                    width: parent.width - 14
                                    text: row.by.text
                                    font.family: Theme.sans
                                    font.pixelSize: 13
                                    color: Theme.text2
                                    elide: Text.ElideRight
                                }
                            }
                        }
                        Item {
                            Layout.preferredWidth: grid.w(8)
                            implicitHeight: 20
                            SButton {
                                anchors.right: parent.right
                                anchors.verticalCenter: parent.verticalCenter
                                kind: "link"
                                text: qsTr("Browse")
                                visible: tab.browsable.indexOf(row.modelData.fs) >= 0
                                Accessible.name: qsTr("Browse the files on %1").arg(tab.partName(row.modelData))
                                onClicked: tab.browse(row.modelData)
                            }
                        }
                    }
                    Rectangle {
                        anchors.bottom: parent.bottom
                        width: parent.width
                        height: 1
                        color: Theme.lineSoft
                        visible: row.index < tab.rows.length - 1
                    }
                    Rectangle {
                        anchors.fill: parent
                        color: "transparent"
                        border.width: 2
                        border.color: Theme.focus
                        visible: row.activeFocus
                    }
                }
            }

            Note {
                Layout.margins: 14
                visible: tab.rows.length === 0
                text: tab.last === null ? qsTr("No partitions yet. Quick Search looks across the drive for them.")
                    : qsTr("No partitions found. Deeper Search looks harder; Deep scan finds files without them.")
            }
        }
    }

    // Change type and Add, and TestDisk's keys.
    RowLayout {
        Layout.fillWidth: true
        Layout.topMargin: -6
        visible: tab.ready && !tab.searching
        spacing: 8
        Mark { name: "tools" }
        SButton {
            text: qsTr("Change type…")
            enabled: tab.currentRow >= 0 && !tab.busy && tab.tableType !== "humax" && tab.tableType !== "none"
            Accessible.description: tab.currentRow < 0 ? qsTr("Choose a partition in the list first") : ""
            onClicked: tab.changeType(tab.currentRow)
        }
        SButton {
            text: qsTr("Add partition…")
            enabled: !tab.busy && tab.tableType !== "none"
            onClicked: tab.addPartition()
        }
        Item { Layout.fillWidth: true }
        Text {
            text: qsTr("TestDisk keys work here: P primary · * bootable · L logical · D deleted · T type")
            font.family: Theme.mono
            font.pixelSize: 12
            color: Theme.text3
            elide: Text.ElideRight
            Layout.maximumWidth: tab.width * 0.6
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
        Layout.fillWidth: true
        visible: tab.ready && !tab.searching && tab.check !== null && tab.check.can_write && P.written(tab.list).length > 0
        tone: tab.check !== null && tab.check.valid && !tab.untyped ? "ok" : "warn"
        title: tab.check === null ? ""
            : !tab.check.valid ? qsTr("This list can't be one partition table.")
            : tab.untyped ? qsTr("Some partitions have no type.")
            : qsTr("Structure is valid.")
        text: {
            if (tab.check === null)
                return ""
            if (!tab.check.valid)
                return qsTr("Some partitions overlap, or there are more primary partitions than the table holds. Set the ones that shouldn't be there to Deleted; TestDisk writes only a list that can be a table.")
            if (tab.untyped)
                return qsTr("A partition loaded from a backup file comes back without its GPT type. Choose one with Change type… before writing.")
            const d = P.differences(tab.list, tab.table)
            if (d.added.length + d.removed.length + d.changed.length === 0)
                return qsTr("This list is the table on the drive. Writing it again changes only what TestDisk corrects, such as a missing end mark; Review changes shows exactly what.")
            const names = d.added.map(p => tab.partName(p))
            const kept = tab.list.filter((p, i) => p.status === "deleted" && P.overlaps(tab.list, i).length > 0)
            let text = names.length === 0 ? qsTr("Writing this list changes the table on the drive.")
                : names.length === 1 ? qsTr("Writing this table brings %1 back as a partition you can open.").arg(names[0])
                : qsTr("Writing this table brings %1 back as partitions you can open.").arg(tab.listText(names))
            for (const p of kept)
                text += " " + qsTr("%1 stays deleted because it overlaps %2.").arg(tab.partName(p))
                    .arg(tab.partName(tab.list[P.overlaps(tab.list, tab.list.indexOf(p))[0]]))
            return text
        }
    }
    Callout {
        Layout.fillWidth: true
        visible: tab.ready && !tab.searching && tab.last !== null && tab.last.beyond_end.length > 0
        tone: "warn"
        title: qsTr("Some partitions end past the end of this drive")
        text: qsTr("The drive seems smaller than it was: it may have been copied to a smaller one, or part of it is hidden (HPA). They're left out of the list:") + "\n"
              + (tab.last !== null ? tab.last.beyond_end.join("\n") : "")
    }
    Callout {
        Layout.fillWidth: true
        visible: tab.ready && !tab.searching && tab.last !== null && tab.last.geometry !== null
        tone: "warn"
        title: qsTr("The partitions found suggest another geometry")
        text: tab.last !== null && tab.last.geometry !== null
            ? qsTr("The drive reports %1 heads, but the partitions found fit %2. Partitions on this kind of table are counted in cylinders, so the wrong number puts them in the wrong place.")
                  .arg(tab.last.geometry.heads).arg(tab.last.geometry.suggested_heads)
            : ""
    }
    ColumnLayout {
        Layout.fillWidth: true
        visible: tab.ready && !tab.searching && tab.last === null && tab.session.messages.length > 0
        spacing: 6
        SectionLabel { text: qsTr("What TestDisk read") }
        Text {
            Layout.fillWidth: true
            text: tab.session !== null && tab.session.messages ? tab.session.messages.join("\n") : ""
            font.family: Theme.mono
            font.pixelSize: 12
            color: Theme.text2
            wrapMode: Text.Wrap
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
            text: qsTr("Save backup")
            enabled: !tab.busy && !tab.searching && tab.list.length > 0
            Accessible.description: qsTr("Saves this list as TestDisk's backup.log, which TestDisk can load too")
            onClicked: saveDialog.open()
        }
        SButton {
            text: qsTr("Load backup…")
            enabled: !tab.busy && !tab.searching && tab.tableType !== "none"
            onClicked: openDialog.open()
        }
        Item { Layout.fillWidth: true }
        Text {
            Layout.maximumWidth: tab.width * 0.4
            text: tab.lastWrite !== null && !tab.lastWrite.undone && tab.changes === 0
                ? qsTr("Table written at %1. Undo is in Activity.").arg(new Date(tab.lastWrite.made).toLocaleTimeString(Qt.locale(), "HH:mm"))
                : tab.changes === 0 ? qsTr("Nothing has been written yet.")
                : tab.changes === 1 ? qsTr("1 change waiting. Nothing has been written yet.")
                : qsTr("%1 changes waiting. Nothing has been written yet.").arg(tab.changes)
            font.family: Theme.sans
            font.pixelSize: 13
            color: Theme.text2
            elide: Text.ElideRight
        }
        SButton {
            kind: "danger"
            text: qsTr("Write partition table…")
            enabled: tab.canWrite
            Accessible.description: qsTr("Shows what changes before anything is written")
            onClicked: tab.review()
        }
    }

    // Screenshot aid: SALVOR_DEV_PARTITIONS=<steps>, run once the table is read, separated
    // by ";": search[:depth] (waits for it to end), status:<row>:<status>, select:<row>,
    // type:<row> (Change type…), add (Add partition…), review (Write partition table…),
    // write (its red Write, once staged), browse:<row> (the Files tab on that partition),
    // load:<file> (a backup file's saves).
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
            currentKey = P.placeKey(list[Number(parts[1])])
        else if (parts[0] === "type")
            changeType(Number(parts[1]))
        else if (parts[0] === "add")
            addPartition()
        else if (parts[0] === "review")
            review()
        else if (parts[0] === "write") {
            devTimer.until(() => reviewDialog.staged !== null, () => {
                reviewDialog.write()
                tab.devSteps(rest)
            })
            return
        } else if (parts[0] === "browse")
            browse(rows[Number(parts[1])])
        else if (parts[0] === "load")
            readBackup(parts.slice(1).join(":"))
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
                tab.edit(P.withType(tab.list, i, code))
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
    }
    FileDialog {
        id: saveDialog
        title: qsTr("Save the partition list")
        fileMode: FileDialog.SaveFile
        defaultSuffix: "log"
        nameFilters: [qsTr("TestDisk backups (*.log)"), qsTr("All files (*)")]
        currentFolder: Desktop.fileUrl(AppSettings.saveFolder.length > 0 ? AppSettings.saveFolder : Desktop.homeFolder())
        selectedFile: Desktop.fileUrl(Desktop.joinPath(AppSettings.saveFolder.length > 0 ? AppSettings.saveFolder : Desktop.homeFolder(), "backup.log"))
        onAccepted: tab.saveBackup(Desktop.localPath(selectedFile))
    }
    FileDialog {
        id: openDialog
        title: qsTr("Load a saved partition list")
        fileMode: FileDialog.OpenFile
        nameFilters: [qsTr("TestDisk backups (*.log)"), qsTr("All files (*)")]
        currentFolder: Desktop.fileUrl(AppSettings.saveFolder.length > 0 ? AppSettings.saveFolder : Desktop.homeFolder())
        onAccepted: tab.readBackup(Desktop.localPath(selectedFile))
    }
}
