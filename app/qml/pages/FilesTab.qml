pragma ComponentBehavior: Bound
// Files (TestDisk's List and Undelete): a partition's folders as its filesystem has them,
// deleted files included where it keeps them, and copying what you tick to another drive.
// On NTFS, deleted files are found in the MFT instead (TestDisk's NTFS Undelete). Every
// read happens in the engine; nothing here writes to the drive.
import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import Salvor

ColumnLayout {
    id: filesTab
    property string path: ""
    // The open_source reply.
    property var result: null
    // The partition chosen on the map (its number in the table), or -1 for none.
    property int selectedIndex: -1
    // A feature chosen in search.
    property string highlight: ""
    signal select(int index)
    // Another tab: Deep scan, when this partition can't be browsed.
    signal openTab(string tab)
    // Read the drive again (its partitions changed).
    signal reopen()
    spacing: 16

    readonly property var source: result ? result.source : null
    readonly property string sourceName: source ? Theme.sourceName(source) : ""

    // ---- which partition ------------------------------------------------------------------
    // A partition the Partitions tab found that the table doesn't have yet (with TestDisk's
    // record, td), browsed before anything is written: TestDisk's P on its list. Or one at
    // a place given on Disk tools (Look at an offset, atOffset).
    property var found: null
    readonly property var parts: (result
        ? result.partitions.filter(p => p.status !== "extended" && p.status !== "extended_in_extended" && p.status !== "deleted")
        : []).concat(found !== null ? [found] : [])
    readonly property var part: {
        for (const p of parts) {
            if (p.index === selectedIndex)
                return p
        }
        return null
    }
    readonly property var browsable: ["fat12", "fat16", "fat32", "exfat", "ntfs", "ext2", "ext3", "ext4"]
    readonly property var fsNames: ({ fat12: "FAT12", fat16: "FAT16", fat32: "FAT32", exfat: "exFAT", ntfs: "NTFS",
                                      ext2: "ext2", ext3: "ext3", ext4: "ext4" })

    // sdb1 on Linux; on an image or a drive with no table, its label or filesystem.
    function partName(p) {
        const name = Theme.partitionName(filesTab.path, p.index)
        return name.length > 0 ? name : (p.label || p.fs_name || qsTr("Partition"))
    }
    function partText(p) {
        const bits = [p.fs_name || p.fs || qsTr("unknown filesystem")]
        if (p.label && p.label !== partName(p))
            bits.push(p.label)
        bits.push(Theme.bytes(p.size))
        if (p.atOffset === true)
            bits.push(qsTr("at sector %1, not in the table").arg(Theme.grouped(p.start)))
        else if (p.found === true)
            bits.push(qsTr("found by a search, not in the table yet"))
        return bits.join(" · ")
    }

    // ---- how it's read ----------------------------------------------------------------------
    // TestDisk's Type: a filesystem to read it as, whatever its boot sector says; "" as found.
    property string treatAs: ""
    property bool showDeleted: false
    property bool showStreams: false
    property bool systemFiles: false
    readonly property bool showSystem: AppSettings.expertMode && systemFiles
    readonly property string readAs: treatAs.length > 0 ? treatAs : (part !== null ? part.fs || "" : "")
    readonly property bool ntfs: listed !== null ? listed.can_show.streams === true : readAs === "ntfs"

    // The folders from the root to the one shown: [{inode, name}], [] for the root.
    property var trail: []
    // The last list_dir reply, and what went wrong with the last one.
    property var listed: null
    property var problem: null
    property bool reading: false
    property int request: 0
    // Showing the deleted NTFS files found, instead of a folder.
    property bool deletedView: false

    function partitionParams() {
        const where = { start: part.start, size: part.size }
        if (part.td !== undefined) {
            // As the search gave it, with any status, type or filesystem chosen since.
            where.td = part.td
            where.status = part.status
            if (part.set_type !== undefined)
                where.set_type = part.set_type
            if (part.set_fs !== undefined)
                where.set_fs = part.set_fs
        }
        const params = { path: path, partition: where }
        if (treatAs.length > 0)
            params.treat_as = treatAs
        return params
    }
    function viewParams() {
        return Object.assign(partitionParams(), { deleted: showDeleted, streams: showStreams, system: showSystem })
    }
    function folderOf(steps) {
        return steps.length === 0 ? "/" : "/" + steps.map(s => s.name).join("/")
    }

    // Lists a folder: steps from the root to it.
    function read(steps) {
        if (part === null)
            return
        const ask = viewParams()
        if (steps.length > 0)
            ask.inode = steps[steps.length - 1].inode
        const n = request + 1
        request = n
        reading = true
        Engine.call("list_dir", ask, (reply, error) => {
            if (n !== filesTab.request)
                return
            filesTab.reading = false
            if (error && error.code) {
                filesTab.problem = error
                // A folder inside that can't be read leaves the one shown as it was.
                if (steps.length === 0 || filesTab.listed === null) {
                    filesTab.listed = null
                    files.clear()
                }
                return
            }
            const from = filesTab.deletedView ? "" : files.folder
            files.show(filesTab.folderOf(steps), reply.entries)
            filesTab.problem = null
            filesTab.deletedView = false
            filesTab.trail = steps
            filesTab.listed = reply
            // Back up a level: the folder you came out of is the current row.
            let row = files.count > 0 ? 0 : -1
            for (let i = 0; i < files.count; i++) {
                if (from.length > 0 && files.entry(i).path === from) {
                    row = i
                    break
                }
            }
            list.currentIndex = row
            if (row >= 0)
                list.positionViewAtIndex(row, ListView.Contain)
        })
    }
    function reload() {
        read(trail)
    }
    function start() {
        trail = []
        listed = null
        problem = null
        deletedView = false
        files.clear()
        read([])
    }
    function openRow(row) {
        const e = files.entry(row)
        if (deletedView || e.kind !== "folder")
            return
        read(trail.concat([{ inode: e.inode, name: e.name }]))
    }
    function goUp() {
        if (deletedView) {
            reload()
            return
        }
        if (trail.length > 0)
            read(trail.slice(0, trail.length - 1))
    }

    onPartChanged: {
        treatAs = ""
        showStreams = false
        deletedFound = []
        deletedFor = -1
        if (part !== null)
            start()
        else {
            request = request + 1
            reading = false
            listed = null
            problem = null
            files.clear()
        }
    }
    onPathChanged: {
        found = null
        copyRefusal = ""
        lastCopy = null
        lastList = null
    }
    onShowDeletedChanged: if (listed !== null && !deletedView) reload()
    onShowStreamsChanged: if (listed !== null && !deletedView) reload()
    onShowSystemChanged: if (listed !== null && !deletedView) reload()
    // Admin access granted: what couldn't be opened may open now.
    Connections {
        target: Engine
        function onStateChanged() {
            if (filesTab.part !== null && filesTab.problem !== null && Engine.state === Engine.Ready)
                filesTab.start()
        }
    }

    FileBrowserModel { id: files }

    // ---- find, and ticking by name ----------------------------------------------------------
    property bool findMissed: false
    function findNext(backwards) {
        const row = files.find(findField.text, list.currentIndex, backwards)
        findMissed = findField.text.trim().length > 0 && row < 0
        if (row >= 0) {
            list.currentIndex = row
            list.positionViewAtIndex(row, ListView.Contain)
        }
    }
    property string tickNote: ""
    function tickMatching(chosen) {
        const text = patternField.text.trim()
        if (text.length === 0)
            return
        const n = files.chooseMatching(text, chosen)
        tickNote = n === 0 ? qsTr("No names here match.")
            : chosen ? (n === 1 ? qsTr("Ticked 1.") : qsTr("Ticked %1.").arg(Theme.grouped(n)))
                     : (n === 1 ? qsTr("Unticked 1.") : qsTr("Unticked %1.").arg(Theme.grouped(n)))
    }

    // ---- deleted NTFS files -------------------------------------------------------------------
    // All the scan found, for the partition it scanned (its start sector).
    property var deletedFound: []
    property real deletedFor: -1
    property string deletedName: ""
    property real deletedMin: 0
    property string deletedProblem: ""
    readonly property var deletedJob: {
        for (const j of Engine.jobs) {
            if (j.kind === "ntfs-deleted" && j.path === path && j.state !== "finished")
                return j
        }
        return null
    }
    function nameMatches(name, text) {
        const t = text.trim()
        if (t.length === 0)
            return true
        if (/[*?]/.test(t)) {
            const re = new RegExp("^" + t.replace(/[.+^${}()|[\]\\]/g, "\\$&").replace(/\*/g, ".*").replace(/\?/g, ".") + "$", "i")
            return re.test(name)
        }
        return name.toLowerCase().indexOf(t.toLowerCase()) >= 0
    }
    readonly property var deletedShown: deletedFound.filter(e => e.size >= deletedMin && nameMatches(e.name, deletedName))
    onDeletedShownChanged: if (deletedView) files.showDeleted(deletedShown)
    function findDeleted() {
        deletedProblem = ""
        Engine.findNtfsDeleted(partitionParams())
    }
    function showFound() {
        deletedView = true
        files.showDeleted(deletedShown)
        list.currentIndex = files.count > 0 ? 0 : -1
    }

    // ---- copying ---------------------------------------------------------------------------------
    property bool keepFolders: true
    property var pendingItems: []
    property string copyRefusal: ""
    property var lastCopy: null
    readonly property var copyJob: {
        for (const j of Engine.jobs) {
            if (j.kind === "copy" && j.path === path && j.state !== "finished")
                return j
        }
        return null
    }
    readonly property bool copying: copyJob !== null

    function itemsText(items) {
        const folders = items.filter(i => i.kind === "folder").length
        const plain = items.length - folders
        if (folders === 0)
            return plain === 1 ? qsTr("1 file") : qsTr("%1 files").arg(Theme.grouped(plain))
        if (plain === 0)
            return folders === 1 ? qsTr("1 folder") : qsTr("%1 folders").arg(Theme.grouped(folders))
        return qsTr("%1 and %2").arg(plain === 1 ? qsTr("1 file") : qsTr("%1 files").arg(Theme.grouped(plain)))
                                .arg(folders === 1 ? qsTr("1 folder") : qsTr("%1 folders").arg(Theme.grouped(folders)))
    }
    function itemsBytes(items) {
        let bytes = 0
        for (const i of items)
            bytes += i.size || 0
        return bytes
    }
    function folderTakes(folder, items) {
        const info = Desktop.folderInfo(folder, path)
        return !info.problem && !(info.free < itemsBytes(items))
    }
    // Copies straight away to the folder Salvor was told to remember; otherwise asks.
    function copy(items) {
        if (items.length === 0 || copying)
            return
        pendingItems = items
        const remembered = AppSettings.saveFolder
        if (AppSettings.saveAlways && remembered.length > 0 && folderTakes(remembered, items))
            startCopy(remembered, true)
        else
            copyDialog.ask(remembered)
    }
    function startCopy(folder, always) {
        AppSettings.saveFolder = folder
        AppSettings.saveAlways = always
        lastCopy = null
        copyRefusal = ""
        Engine.copyFiles(Object.assign(viewParams(), { destination: folder, keep_folders: keepFolders, items: pendingItems }))
    }

    // ---- a list of every file ------------------------------------------------------------------
    property var lastList: null
    property string listProblem: ""
    readonly property var listJob: {
        for (const j of Engine.jobs) {
            if (j.kind === "file-list" && j.path === path && j.state !== "finished")
                return j
        }
        return null
    }
    function saveList(file) {
        const info = Desktop.folderInfo(Desktop.parentFolder(file), path)
        if (info.problem) {
            listProblem = info.problem
            return
        }
        listProblem = ""
        lastList = null
        Engine.saveFileList(Object.assign(viewParams(), { file: file }))
    }

    Connections {
        target: Engine
        function onJobRefused(path, message, kind, id, params) {
            if (path !== filesTab.path)
                return
            if (kind === "copy")
                filesTab.copyRefusal = message
            else if (kind === "ntfs-deleted")
                filesTab.deletedProblem = message
            else if (kind === "file-list")
                filesTab.listProblem = message
        }
        function onJobEnded(job) {
            if (job.path !== filesTab.path)
                return
            const f = job.finished || {}
            if (job.kind === "copy") {
                filesTab.lastCopy = job
                // All of it copied: start afresh. Otherwise the ticks stay, to try again.
                if (f.result === "completed" && (f.failed || []).length === 0)
                    files.chooseNone()
            } else if (job.kind === "file-list") {
                filesTab.lastList = job
            } else if (job.kind === "ntfs-deleted") {
                if (f.result === "failed") {
                    filesTab.deletedProblem = f.message || qsTr("Salvor couldn't search this partition's MFT.")
                    return
                }
                filesTab.deletedFound = f.entries || []
                filesTab.deletedFor = job.params.partition ? job.params.partition.start : -1
                if (filesTab.part !== null && filesTab.deletedFor === filesTab.part.start)
                    filesTab.showFound()
            }
        }
    }

    // Which part of the tab a feature from search lives in.
    readonly property string marked: {
        switch (highlight) {
        case "files.browse": case "files.select": return "list"
        case "files.find": return "find"
        case "files.deleted": case "files.system-files": case "files.treat-as": return "view"
        case "files.ntfs-undelete": return "undelete"
        case "files.copy": case "files.export-list": return "copy"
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
    // The accent bar beside the part search brought you to.
    component Mark: Rectangle {
        property string name: ""
        visible: filesTab.marked === name
        implicitWidth: 3
        implicitHeight: 14
        color: Theme.accent
    }
    // A row to choose: a round indicator, a title and a line of detail.
    component Option: AbstractButton {
        id: option
        HandCursor {}
        property bool current: false
        property string detail: ""
        property color swatch: "transparent"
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
            Rectangle {
                visible: option.swatch.a > 0
                implicitWidth: 4
                implicitHeight: 16
                radius: 1
                color: option.swatch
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
    // A tick box drawn like the found-files list's.
    component TickBox: AbstractButton {
        id: tick
        HandCursor {}
        property bool ticked: false
        implicitWidth: 22
        implicitHeight: 22
        Accessible.role: Accessible.CheckBox
        Accessible.checked: ticked
        background: Item {}
        contentItem: Item {
            Rectangle {
                anchors.centerIn: parent
                width: 16
                height: 16
                radius: 3
                color: tick.ticked ? Theme.text : Theme.field
                opacity: tick.enabled ? 1 : 0.4
                border.width: tick.visualFocus ? 2 : 1
                border.color: tick.visualFocus ? Theme.focus : Theme.buttonLine
                Glyph {
                    anchors.centerIn: parent
                    visible: tick.ticked
                    name: "check"
                    size: 12
                    color: Theme.surface
                }
            }
        }
    }
    // A column heading that sorts by it: names A to Z, biggest first, newest first.
    component SortHead: AbstractButton {
        id: head
        HandCursor {}
        property string key: ""
        property bool alignRight: false
        readonly property bool current: files.sort === key
        implicitHeight: 22
        padding: 0
        Accessible.role: Accessible.ColumnHeader
        Accessible.name: qsTr("Order by %1").arg(text)
        Accessible.checked: current
        onClicked: files.sort = key
        background: Item {}
        contentItem: SectionLabel {
            horizontalAlignment: head.alignRight ? Text.AlignRight : Text.AlignLeft
            verticalAlignment: Text.AlignVCenter
            text: head.text + (head.current ? " ↓" : "")
            font.letterSpacing: 0.6
            color: head.current || head.hovered ? Theme.text : Theme.text2
        }
    }
    // One entry in the list.
    component FileRow: Rectangle {
        id: row
        required property int index
        required property string name
        required property string kind
        required property real size
        required property var date
        required property bool deleted
        required property bool stream
        required property bool chosen
        required property string parentName
        readonly property bool current: list.currentIndex === index
        readonly property bool folder: kind === "folder"
        readonly property bool copyable: kind === "file" || kind === "folder"
        implicitHeight: 30
        color: current ? Theme.selected : (hover.hovered ? Theme.hover : "transparent")
        Accessible.role: Accessible.ListItem
        Accessible.name: name + ", " + (folder ? qsTr("folder") : Theme.bytes(size))
            + (deleted ? ", " + qsTr("deleted") : "") + (chosen ? ", " + qsTr("ticked") : "")

        HoverHandler { id: hover }
        TapHandler {
            onTapped: {
                list.currentIndex = row.index
                list.forceActiveFocus()
            }
            onDoubleTapped: filesTab.openRow(row.index)
        }
        Rectangle {
            anchors.bottom: parent.bottom
            width: parent.width
            height: 1
            color: Theme.lineSoft
        }
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 10
            anchors.rightMargin: 12
            spacing: 10
            TickBox {
                ticked: row.chosen
                enabled: row.copyable
                Accessible.name: qsTr("Tick %1").arg(row.name)
                onClicked: files.setChosen(row.index, !row.chosen)
            }
            // A folder, or the file's extension.
            Text {
                Layout.preferredWidth: 34
                text: row.folder ? "DIR" : row.kind === "link" ? "LINK"
                    : row.name.indexOf(".") > 0 ? row.name.split(".").pop().slice(0, 4).toUpperCase() : ""
                font.family: Theme.mono
                font.pixelSize: 10
                font.weight: Font.Medium
                font.letterSpacing: 0.4
                color: row.folder ? Theme.text : Theme.text3
            }
            Text {
                Layout.fillWidth: true
                text: row.name
                font.family: Theme.sans
                font.pixelSize: 13
                font.weight: row.folder ? Font.Medium : Font.Normal
                font.strikeout: false
                color: row.deleted ? Theme.text2 : Theme.text
                elide: Text.ElideMiddle
            }
            Text {
                visible: filesTab.deletedView && row.parentName.length > 0
                Layout.maximumWidth: 180
                text: qsTr("in %1").arg(row.parentName)
                font.family: Theme.sans
                font.pixelSize: 12
                color: Theme.text3
                elide: Text.ElideMiddle
            }
            Tag {
                visible: row.deleted && !filesTab.deletedView
                text: qsTr("deleted")
            }
            Tag {
                visible: row.stream
                text: qsTr("data stream")
            }
            Glyph {
                visible: row.folder && !filesTab.deletedView
                name: "chevron"
                size: 12
                color: Theme.text3
            }
            Text {
                Layout.preferredWidth: 76
                horizontalAlignment: Text.AlignRight
                text: row.folder ? "" : Theme.bytes(row.size)
                font.family: Theme.mono
                font.pixelSize: 12
                color: Theme.text2
            }
            Text {
                Layout.preferredWidth: 128
                visible: listFrame.width >= 620
                horizontalAlignment: Text.AlignRight
                text: row.date ? row.date.toLocaleString(Qt.locale(), "d MMM yyyy HH:mm") : ""
                font.family: Theme.mono
                font.pixelSize: 12
                color: Theme.text2
            }
        }
    }

    // ---- intro --------------------------------------------------------------------------------
    RowLayout {
        Layout.fillWidth: true
        spacing: 10
        Text {
            text: qsTr("Files")
            font.family: Theme.sans
            font.pixelSize: 18
            font.weight: Font.DemiBold
            color: Theme.text
            Accessible.role: Accessible.Heading
        }
        Tag { text: "TestDisk · List · Undelete" }
    }
    Note {
        Layout.maximumWidth: 760
        Layout.topMargin: -8
        text: qsTr("Browse a partition the way its filesystem sees it, deleted files included where it still has them, and copy what you need to another drive. Nothing is written to this drive.")
    }

    // ---- choose a partition --------------------------------------------------------------------
    ColumnLayout {
        Layout.fillWidth: true
        visible: filesTab.part === null
        spacing: 8
        RowLayout {
            spacing: 8
            Mark { name: "list" }
            SectionLabel { text: qsTr("Which partition") }
        }
        Repeater {
            model: filesTab.parts
            delegate: Option {
                required property var modelData
                text: filesTab.partName(modelData)
                detail: filesTab.partText(modelData)
                    + (filesTab.browsable.indexOf(modelData.fs) < 0 ? " · " + qsTr("not a filesystem Salvor can browse") : "")
                swatch: Theme.fsColor(modelData.fs)
                onClicked: filesTab.select(modelData.index)
            }
        }
        Note {
            visible: filesTab.parts.length > 0
            text: qsTr("You can also pick a partition on the map above. Salvor browses FAT, exFAT, NTFS and ext2/3/4; for anything else, or a partition that was formatted, use Deep scan.")
            font.pixelSize: 12
            color: Theme.text3
        }
        Callout {
            Layout.fillWidth: true
            visible: filesTab.result !== null && filesTab.parts.length === 0
            tone: "info"
            title: qsTr("There are no partitions to browse")
            text: qsTr("Salvor found no partitions on this drive. The Partitions tab will look for lost ones; Deep scan finds files without them.")
            SButton {
                text: qsTr("Go to Deep scan")
                onClicked: filesTab.openTab("deep-scan")
            }
        }
    }

    // ---- the partition chosen ---------------------------------------------------------------------
    ColumnLayout {
        Layout.fillWidth: true
        visible: filesTab.part !== null
        spacing: 12

        // Where you are: the partition, then each folder down to this one.
        RowLayout {
            Layout.fillWidth: true
            spacing: 6
            SButton {
                kind: "quiet"
                text: qsTr("Up")
                enabled: (filesTab.trail.length > 0 || filesTab.deletedView) && !filesTab.reading
                Accessible.name: qsTr("Up a folder")
                onClicked: filesTab.goUp()
            }
            Flow {
                Layout.fillWidth: true
                spacing: 4
                Repeater {
                    model: filesTab.part === null ? [] : [{ name: filesTab.partName(filesTab.part), depth: 0 }]
                        .concat(filesTab.trail.map((s, i) => ({ name: s.name, depth: i + 1 })))
                        .concat(filesTab.deletedView ? [{ name: qsTr("Deleted files found"), depth: -1 }] : [])
                    delegate: Row {
                        id: crumb
                        required property var modelData
                        required property int index
                        spacing: 4
                        Glyph {
                            visible: crumb.index > 0
                            anchors.verticalCenter: parent.verticalCenter
                            name: "chevron"
                            size: 11
                            color: Theme.text3
                        }
                        SButton {
                            kind: "link"
                            text: crumb.modelData.name
                            font.family: Theme.mono
                            font.pixelSize: 13
                            enabled: crumb.modelData.depth >= 0 && !filesTab.reading
                                     && (crumb.modelData.depth < filesTab.trail.length || filesTab.deletedView)
                            onClicked: filesTab.read(filesTab.trail.slice(0, crumb.modelData.depth))
                        }
                    }
                }
            }
            Text {
                text: filesTab.reading ? qsTr("Reading…") : ""
                font.family: Theme.mono
                font.pixelSize: 12
                color: Theme.text3
            }
            SButton {
                kind: "quiet"
                text: qsTr("Other partition")
                onClicked: filesTab.select(-1)
            }
        }

        // How it's read and what's shown, in groups that wrap rather than widen the page.
        Flow {
            Layout.fillWidth: true
            spacing: 12
            RowLayout {
                height: 28
                spacing: 18
                Mark { name: "view" }
                Text {
                    textFormat: Text.StyledText
                    text: filesTab.treatAs.length > 0
                        ? qsTr("Read as <b>%1</b>, your choice").arg(filesTab.fsNames[filesTab.treatAs])
                        : filesTab.part !== null && filesTab.fsNames[filesTab.part.fs]
                            ? qsTr("Read as <b>%1</b>, as found").arg(filesTab.fsNames[filesTab.part.fs])
                            : qsTr("No filesystem recognised")
                    font.family: Theme.sans
                    font.pixelSize: 13
                    color: Theme.text2
                }
                // Not in the table: said here too, as Repair says it.
                Text {
                    visible: filesTab.part !== null && (filesTab.part.atOffset === true || filesTab.part.found === true)
                    text: filesTab.part === null ? ""
                        : filesTab.part.atOffset === true ? qsTr("At sector %1, not in the table").arg(Theme.grouped(filesTab.part.start))
                        : qsTr("Found by a search, not in the table yet")
                    font.family: Theme.sans
                    font.pixelSize: 13
                    color: Theme.text3
                }
                SButton {
                    kind: "link"
                    text: qsTr("Treat as…")
                    font.pixelSize: 13
                    onClicked: treatDialog.ask(filesTab.part, filesTab.treatAs)
                }
            }
            RowLayout {
                height: 28
                spacing: 18
                // From the same facts as its boxes (a child's visible is false while this is hidden).
                visible: filesTab.listed !== null && !filesTab.deletedView
                         && (filesTab.listed.can_show.deleted === true || filesTab.ntfs)
                SCheck {
                    visible: filesTab.listed !== null && filesTab.listed.can_show.deleted === true && !filesTab.deletedView
                    text: qsTr("Show deleted files")
                    font.pixelSize: 13
                    checked: filesTab.showDeleted
                    onToggled: filesTab.showDeleted = checked
                }
                SCheck {
                    visible: filesTab.ntfs && filesTab.listed !== null && !filesTab.deletedView
                    text: qsTr("Show data streams")
                    font.pixelSize: 13
                    checked: filesTab.showStreams
                    onToggled: filesTab.showStreams = checked
                    ToolTip.visible: hovered
                    ToolTip.delay: 600
                    ToolTip.text: qsTr("NTFS can keep more than one stream of data in a file (Alternate Data Streams), such as where a download came from.")
                }
                RowLayout {
                    visible: AppSettings.expertMode && filesTab.ntfs && filesTab.listed !== null && !filesTab.deletedView
                    spacing: 6
                    SCheck {
                        text: qsTr("System files")
                        font.pixelSize: 13
                        checked: filesTab.systemFiles
                        onToggled: filesTab.systemFiles = checked
                    }
                    Tag { text: qsTr("Expert") }
                }
            }
        }

        // What went wrong reading it.
        Callout {
            id: problemBox
            Layout.fillWidth: true
            visible: filesTab.problem !== null
            readonly property string code: filesTab.problem ? filesTab.problem.code : ""
            tone: "warn"
            title: {
                switch (code) {
                case "unsupported": return qsTr("Salvor can't browse this partition")
                case "damaged": return filesTab.listed !== null ? qsTr("That folder can't be read") : qsTr("The filesystem can't be read")
                case "not_built": return qsTr("This copy of Salvor can't read this filesystem")
                case "open_failed": return qsTr("Salvor couldn't open the drive")
                case "no_partition": return qsTr("The partition isn't where it was")
                default: return qsTr("The folder couldn't be listed")
                }
            }
            text: {
                const bits = [filesTab.problem ? filesTab.problem.message : ""]
                if (code === "damaged" && filesTab.listed === null)
                    bits.push(qsTr("If you know which filesystem it had, Treat as… reads it as that. Deep scan finds files by their contents, whatever state the filesystem is in."))
                if (code === "open_failed" && !Engine.admin && Engine.canElevate)
                    bits.push(qsTr("Reading a drive needs your permission."))
                return bits.join(" ")
            }
            SButton {
                visible: problemBox.code === "open_failed" && !Engine.admin && Engine.canElevate
                text: qsTr("Allow Salvor to read drives")
                onClicked: Engine.grantAdmin()
            }
            SButton {
                visible: problemBox.code === "no_partition"
                text: qsTr("Read the drive again")
                onClicked: filesTab.reopen()
            }
            SButton {
                visible: problemBox.code === "damaged" || problemBox.code === "unsupported"
                text: qsTr("Treat as…")
                onClicked: treatDialog.ask(filesTab.part, filesTab.treatAs)
            }
            SButton {
                visible: ["unsupported", "damaged", "not_built"].indexOf(problemBox.code) >= 0
                text: qsTr("Go to Deep scan")
                onClicked: filesTab.openTab("deep-scan")
            }
            SButton {
                visible: ["open_failed", "worker_failed", "damaged"].indexOf(problemBox.code) >= 0 && filesTab.listed === null
                kind: "quiet"
                text: qsTr("Try again")
                onClicked: filesTab.start()
            }
        }

        // Find, and tick by name: two groups that wrap in a narrow window.
        Flow {
            id: findRow
            Layout.fillWidth: true
            visible: filesTab.listed !== null || filesTab.deletedView
            spacing: 22
            RowLayout {
                id: findGroup
                spacing: 8
                Mark { name: "find" }
                SField {
                    id: findField
                    Layout.preferredWidth: 220
                    placeholderText: qsTr("Find a name here")
                    wrong: filesTab.findMissed
                    onTextChanged: filesTab.findMissed = false
                    onAccepted: filesTab.findNext(false)
                    Keys.onEscapePressed: list.forceActiveFocus()
                    Keys.onUpPressed: filesTab.findNext(true)
                    Keys.onDownPressed: filesTab.findNext(false)
                }
                SButton {
                    kind: "quiet"
                    text: qsTr("Previous")
                    enabled: findField.text.trim().length > 0
                    onClicked: filesTab.findNext(true)
                }
                SButton {
                    kind: "quiet"
                    text: qsTr("Next")
                    enabled: findField.text.trim().length > 0
                    onClicked: filesTab.findNext(false)
                }
            }
            RowLayout {
                spacing: 8
                SField {
                    id: patternField
                    Layout.preferredWidth: 200
                    mono: text.length > 0
                    placeholderText: qsTr("Tick by name, e.g. *.jpg")
                    onTextChanged: filesTab.tickNote = ""
                    onAccepted: filesTab.tickMatching(true)
                }
                SButton {
                    kind: "quiet"
                    text: qsTr("Tick")
                    enabled: patternField.text.trim().length > 0
                    onClicked: filesTab.tickMatching(true)
                }
                SButton {
                    kind: "quiet"
                    text: qsTr("Untick")
                    enabled: patternField.text.trim().length > 0
                    onClicked: filesTab.tickMatching(false)
                }
            }
            Text {
                visible: text.length > 0
                width: Math.min(implicitWidth, findRow.width)
                height: findGroup.height
                verticalAlignment: Text.AlignVCenter
                text: filesTab.findMissed ? qsTr("No name here has “%1” in it.").arg(findField.text.trim()) : filesTab.tickNote
                font.family: Theme.sans
                font.pixelSize: 12
                color: Theme.text2
                elide: Text.ElideRight
            }
        }

        // The deleted NTFS files found: which to show.
        Flow {
            Layout.fillWidth: true
            visible: filesTab.deletedView
            spacing: 16
            RowLayout {
                height: 32
                spacing: 10
                Text {
                    text: filesTab.deletedFound.length === 1 ? qsTr("1 deleted file found")
                        : qsTr("%1 deleted files found").arg(Theme.grouped(filesTab.deletedFound.length))
                    font.family: Theme.sans
                    font.pixelSize: 13
                    font.weight: Font.Medium
                    color: Theme.text
                }
                SField {
                    Layout.preferredWidth: 200
                    placeholderText: qsTr("Only names with…")
                    text: filesTab.deletedName
                    onTextEdited: filesTab.deletedName = text
                }
            }
            RowLayout {
                height: 32
                spacing: 10
                SChoice {
                    options: [{ value: "0", label: qsTr("Any size") }, { value: "10000", label: qsTr("10 KB+") },
                              { value: "1000000", label: qsTr("1 MB+") }, { value: "100000000", label: qsTr("100 MB+") }]
                    value: String(filesTab.deletedMin)
                    onPicked: value => filesTab.deletedMin = Number(value)
                }
                Text {
                    visible: filesTab.deletedShown.length !== filesTab.deletedFound.length
                    text: qsTr("%1 shown").arg(Theme.grouped(filesTab.deletedShown.length))
                    font.family: Theme.sans
                    font.pixelSize: 12
                    color: Theme.text2
                }
            }
            SButton {
                kind: "quiet"
                text: qsTr("Back to the folders")
                onClicked: filesTab.goUp()
            }
        }

        // The list.
        Rectangle {
            id: listFrame
            Layout.fillWidth: true
            visible: filesTab.listed !== null || filesTab.deletedView
            implicitHeight: listColumn.implicitHeight + 2
            radius: 4
            color: Theme.field
            border.width: 1
            border.color: filesTab.marked === "list" ? Theme.accent : Theme.line
            clip: true

            ColumnLayout {
                id: listColumn
                x: 1
                y: 1
                width: parent.width - 2
                spacing: 0

                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 30
                    color: Theme.tableHead
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 10
                        anchors.rightMargin: 12
                        spacing: 10
                        TickBox {
                            ticked: files.allShownChosen
                            enabled: files.count > 0
                            Accessible.name: qsTr("Tick everything shown")
                            onClicked: files.chooseShown(!files.allShownChosen)
                        }
                        Item { implicitWidth: 34 }
                        SortHead {
                            Layout.fillWidth: true
                            key: "name"
                            text: qsTr("Name")
                        }
                        SortHead {
                            Layout.preferredWidth: 76
                            key: "size"
                            alignRight: true
                            text: qsTr("Size")
                        }
                        SortHead {
                            Layout.preferredWidth: 128
                            visible: listFrame.width >= 620
                            key: "date"
                            alignRight: true
                            text: qsTr("Modified")
                        }
                    }
                }

                ListView {
                    id: list
                    Layout.fillWidth: true
                    implicitHeight: Math.min(Math.max(files.count, 1) * 30, 30 * 14)
                    clip: true
                    model: files
                    boundsBehavior: Flickable.StopAtBounds
                    keyNavigationEnabled: true
                    highlightFollowsCurrentItem: false
                    activeFocusOnTab: true
                    Accessible.role: Accessible.List
                    Accessible.name: filesTab.deletedView ? qsTr("Deleted files found") : qsTr("Files and folders in %1").arg(files.folder)
                    ScrollBar.vertical: ScrollBar { policy: list.contentHeight > list.height ? ScrollBar.AlwaysOn : ScrollBar.AsNeeded }
                    delegate: FileRow {
                        width: list.width - (list.contentHeight > list.height ? 10 : 0)
                    }
                    // TestDisk's keys: Space or : ticks, a ticks all, Enter opens a folder,
                    // Backspace goes up, / finds, n and N find again, c copies this one and
                    // C what's ticked.
                    Keys.onPressed: event => {
                        const row = list.currentIndex
                        const entry = row >= 0 ? files.entry(row) : null
                        if ((event.key === Qt.Key_Space || event.text === ":") && entry) {
                            files.setChosen(row, !entry.chosen)
                            if (event.text === ":" && row < files.count - 1)
                                list.currentIndex = row + 1
                        } else if (event.text === "a") {
                            files.chooseShown(!files.allShownChosen)
                        } else if ((event.key === Qt.Key_Return || event.key === Qt.Key_Enter || event.key === Qt.Key_Right) && entry) {
                            filesTab.openRow(row)
                        } else if (event.key === Qt.Key_Backspace || event.key === Qt.Key_Left) {
                            filesTab.goUp()
                        } else if (event.text === "/") {
                            findField.forceActiveFocus()
                            findField.selectAll()
                        } else if (event.text === "n" || event.text === "N") {
                            filesTab.findNext(event.text === "N")
                        } else if (event.text === "c" && entry) {
                            filesTab.copy(files.itemsFor(row))
                        } else if (event.text === "C") {
                            filesTab.copy(files.chosenItems())
                        } else {
                            return
                        }
                        event.accepted = true
                    }

                    Text {
                        anchors.centerIn: parent
                        visible: files.count === 0
                        text: filesTab.deletedView
                            ? (filesTab.deletedFound.length === 0 ? qsTr("No deleted files with data left were found.") : qsTr("None of them match."))
                            : filesTab.showDeleted ? qsTr("This folder is empty.") : qsTr("This folder is empty. Deleted files show with Show deleted files.")
                        font.family: Theme.sans
                        font.pixelSize: 13
                        color: Theme.text2
                    }
                }
            }
        }
        Note {
            visible: listFrame.visible && !filesTab.deletedView && files.deletedCount > 0 && /^fat/.test(filesTab.readAs)
            text: qsTr("FAT forgets the first letter of a deleted file's name, so it shows as _. Deleted files are copied with the _: rename them afterwards. A deleted file's data may since have been used by another file; if one doesn't open, Deep scan may find it whole.")
        }
        Text {
            Layout.fillWidth: true
            visible: listFrame.visible
            text: qsTr("Keys: Space ticks · A ticks all · Enter opens a folder · Backspace goes up · / finds, N finds again · C copies this one, Shift+C what's ticked")
            font.family: Theme.sans
            font.pixelSize: 12
            color: Theme.text3
            wrapMode: Text.Wrap
        }

        // ---- deleted NTFS files -----------------------------------------------------------------
        ColumnLayout {
            Layout.fillWidth: true
            visible: filesTab.ntfs && filesTab.listed !== null && !filesTab.deletedView
            spacing: 8
            RowLayout {
                spacing: 8
                Mark { name: "undelete" }
                SectionLabel { text: qsTr("Deleted files") }
            }
            Note {
                text: filesTab.deletedJob !== null ? ""
                    : qsTr("NTFS takes a deleted file out of its folder, so it doesn't show above. Salvor can look through the partition's file records (the MFT) for files that were deleted but whose data hasn't been used again.")
                visible: text.length > 0
            }
            RowLayout {
                spacing: 12
                SButton {
                    visible: filesTab.deletedJob === null
                    text: filesTab.deletedFor === (filesTab.part ? filesTab.part.start : -2) ? qsTr("Look again") : qsTr("Find deleted files")
                    enabled: Engine.state === Engine.Ready
                    onClicked: filesTab.findDeleted()
                }
                SButton {
                    visible: filesTab.deletedJob === null && filesTab.deletedFor === (filesTab.part ? filesTab.part.start : -2)
                    kind: "quiet"
                    text: filesTab.deletedFound.length === 1 ? qsTr("Show the 1 found") : qsTr("Show the %1 found").arg(Theme.grouped(filesTab.deletedFound.length))
                    onClicked: filesTab.showFound()
                }
                Text {
                    visible: filesTab.deletedJob !== null
                    text: {
                        const j = filesTab.deletedJob
                        const p = j && j.progress ? j.progress : {}
                        if (j && j.state === "stopping")
                            return qsTr("Stopping…")
                        if (!(p.total > 0))
                            return qsTr("Reading the file records…")
                        return qsTr("Reading file records: %1 of %2").arg(Theme.grouped(p.done)).arg(Theme.grouped(p.total))
                    }
                    font.family: Theme.mono
                    font.pixelSize: 13
                    color: Theme.text
                }
                SButton {
                    visible: filesTab.deletedJob !== null
                    text: qsTr("Stop")
                    enabled: filesTab.deletedJob !== null && filesTab.deletedJob.state !== "stopping"
                    onClicked: Engine.stopJob(filesTab.deletedJob.id)
                }
            }
            Text {
                Layout.fillWidth: true
                visible: filesTab.deletedProblem.length > 0
                text: filesTab.deletedProblem
                font.family: Theme.sans
                font.pixelSize: 13
                color: Theme.dangerText
                wrapMode: Text.Wrap
            }
        }

        // ---- ticking and copying ----------------------------------------------------------------
        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: 4
            visible: filesTab.listed !== null || filesTab.deletedView
            spacing: 10
            Mark { name: "copy" }
            Text {
                Layout.fillWidth: true
                text: {
                    const n = files.chosenCount
                    if (n === 0)
                        return qsTr("Tick the files and folders to copy. A folder is copied with everything in it.")
                    const items = files.chosenItems()
                    const bits = [qsTr("%1 ticked").arg(filesTab.itemsText(items))]
                    const bytes = filesTab.itemsBytes(items)
                    if (bytes > 0)
                        bits.push(files.chosenFolders > 0 ? qsTr("%1 plus the folders").arg(Theme.bytes(bytes)) : Theme.bytes(bytes))
                    if (files.chosenElsewhere > 0)
                        bits.push(qsTr("%1 in other folders").arg(Theme.grouped(files.chosenElsewhere)))
                    return bits.join(" · ")
                }
                font.family: Theme.sans
                font.pixelSize: 13
                color: Theme.text2
                wrapMode: Text.Wrap
            }
            SButton {
                kind: "quiet"
                visible: files.chosenCount > 0
                text: qsTr("Clear")
                onClicked: files.chooseNone()
            }
            SButton {
                text: qsTr("Save file list…")
                enabled: filesTab.listJob === null && !filesTab.deletedView && Engine.state === Engine.Ready
                onClicked: listDialog.open()
                ToolTip.visible: hovered
                ToolTip.delay: 600
                ToolTip.text: qsTr("Every file and folder on the partition, with its size and date, in a CSV file a spreadsheet opens.")
            }
            SButton {
                kind: "primary"
                text: files.chosenCount === 0 ? qsTr("Copy to…") : qsTr("Copy %1 to…").arg(filesTab.itemsText(files.chosenItems()))
                font.pixelSize: 14
                font.weight: Font.Medium
                enabled: files.chosenCount > 0 && !filesTab.copying && Engine.state === Engine.Ready
                onClicked: filesTab.copy(files.chosenItems())
            }
        }
        RowLayout {
            Layout.fillWidth: true
            visible: (filesTab.listed !== null || filesTab.deletedView) && AppSettings.saveAlways && AppSettings.saveFolder.length > 0 && !filesTab.copying
            spacing: 8
            Text {
                Layout.fillWidth: true
                text: (filesTab.keepFolders ? qsTr("Copies go to %1 without asking, in the folders they're in.")
                                            : qsTr("Copies go to %1 without asking, all in that folder."))
                        .arg(AppSettings.saveFolder)
                font.family: Theme.sans
                font.pixelSize: 12
                color: Theme.text3
                elide: Text.ElideMiddle
            }
            SButton {
                kind: "link"
                text: qsTr("Change")
                font.pixelSize: 12
                onClicked: {
                    filesTab.pendingItems = files.chosenItems()
                    copyDialog.ask(AppSettings.saveFolder)
                }
            }
        }

        // Copying.
        ColumnLayout {
            id: copyingBox
            Layout.fillWidth: true
            visible: filesTab.copying
            spacing: 6
            readonly property var progress: filesTab.copyJob && filesTab.copyJob.progress ? filesTab.copyJob.progress : ({})
            RowLayout {
                Layout.fillWidth: true
                spacing: 12
                Text {
                    Layout.fillWidth: true
                    text: {
                        const p = copyingBox.progress
                        if (filesTab.copyJob && filesTab.copyJob.state === "stopping")
                            return qsTr("Stopping…")
                        if (p.phase !== "copying")
                            return p.files > 0 ? qsTr("Counting what to copy: %1 files so far").arg(Theme.grouped(p.files))
                                               : qsTr("Counting what to copy…")
                        const bits = [qsTr("Copying %1 of %2").arg(Theme.grouped(Math.min(p.files_done + 1, p.files))).arg(Theme.grouped(p.files))]
                        if (p.bytes > 0)
                            bits.push(Math.floor(p.bytes_done / p.bytes * 100) + "%")
                        if (p.current)
                            bits.push(p.current)
                        return bits.join(" · ")
                    }
                    font.family: Theme.mono
                    font.pixelSize: 13
                    color: Theme.text
                    elide: Text.ElideMiddle
                }
                SButton {
                    text: qsTr("Stop")
                    enabled: filesTab.copyJob !== null && (filesTab.copyJob.state === "running" || filesTab.copyJob.state === "starting")
                    onClicked: Engine.stopJob(filesTab.copyJob.id)
                }
            }
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 6
                radius: 2
                color: Theme.hover
                Accessible.role: Accessible.ProgressBar
                Accessible.name: qsTr("Copying progress")
                Rectangle {
                    readonly property var p: copyingBox.progress
                    width: p.phase === "copying" && p.bytes > 0 ? parent.width * Math.min(1, p.bytes_done / p.bytes) : 0
                    height: parent.height
                    radius: 2
                    color: Theme.accent
                }
            }
        }

        Callout {
            Layout.fillWidth: true
            visible: filesTab.copyRefusal.length > 0
            tone: "warn"
            title: qsTr("Nothing was copied")
            text: filesTab.copyRefusal
        }

        // How the last copy went.
        Callout {
            id: copied
            Layout.fillWidth: true
            visible: filesTab.lastCopy !== null && !filesTab.copying
            readonly property var f: filesTab.lastCopy && filesTab.lastCopy.finished ? filesTab.lastCopy.finished : ({})
            readonly property int count: f.copied || 0
            readonly property int total: f.files || 0
            readonly property var failed: f.failed || []
            readonly property string destination: f.destination || (filesTab.lastCopy ? filesTab.lastCopy.params.destination : "")
            tone: f.result === "completed" && failed.length === 0 ? "ok" : (f.result === "stopped" ? "info" : "warn")
            title: {
                switch (f.result) {
                case "completed":
                    return count === 1 ? qsTr("Copied 1 file") : qsTr("Copied %1 files").arg(Theme.grouped(count))
                case "stopped":
                    return qsTr("Copying stopped: %1 of %2 files copied").arg(Theme.grouped(count)).arg(Theme.grouped(total))
                case "no_space":
                    return qsTr("The folder's drive is full: %1 of %2 files copied").arg(Theme.grouped(count)).arg(Theme.grouped(total))
                default:
                    return count > 0 ? qsTr("%1 of %2 files copied").arg(Theme.grouped(count)).arg(Theme.grouped(total))
                                     : qsTr("The files weren't copied")
                }
            }
            function reason(r) {
                switch (r) {
                case "partly_read": return qsTr("the drive couldn't read all of it (the rest is blank)")
                case "unreadable": return qsTr("it couldn't be read")
                case "too_deep": return qsTr("its folders go more than 64 deep")
                case "not_built": return qsTr("this copy of Salvor can't undelete NTFS files")
                case "no_space": return qsTr("the drive was full")
                case "cannot_write": return qsTr("it couldn't be written there")
                default: return r
                }
            }
            text: {
                const bits = []
                if (f.message)
                    bits.push(f.message)
                if (count > 0)
                    bits.push(qsTr("They're in %1.").arg(destination))
                if (failed.length > 0)
                    bits.push(failed.length === 1 ? qsTr("%1: %2.").arg(failed[0].path).arg(reason(failed[0].reason))
                        : qsTr("%1 had problems; the first, %2: %3.").arg(failed.length).arg(failed[0].path).arg(reason(failed[0].reason)))
                return bits.join(" ")
            }
            SButton {
                visible: copied.count > 0
                text: qsTr("Open the folder")
                onClicked: Desktop.openFolder(copied.destination)
            }
            SButton {
                visible: copied.f.result === "no_space"
                text: qsTr("Choose another folder…")
                onClicked: {
                    filesTab.pendingItems = files.chosenItems()
                    copyDialog.ask("")
                }
            }
        }

        // The list of every file.
        RowLayout {
            Layout.fillWidth: true
            visible: filesTab.listJob !== null
            spacing: 12
            Text {
                Layout.fillWidth: true
                text: {
                    const j = filesTab.listJob
                    const p = j && j.progress ? j.progress : {}
                    if (j && j.state === "stopping")
                        return qsTr("Stopping…")
                    return qsTr("Listing every file: %1 files in %2 folders so far").arg(Theme.grouped(p.files || 0)).arg(Theme.grouped(p.folders || 0))
                }
                font.family: Theme.mono
                font.pixelSize: 13
                color: Theme.text
                elide: Text.ElideRight
            }
            SButton {
                text: qsTr("Stop")
                enabled: filesTab.listJob !== null && filesTab.listJob.state !== "stopping"
                onClicked: Engine.stopJob(filesTab.listJob.id)
            }
        }
        Callout {
            Layout.fillWidth: true
            visible: filesTab.listProblem.length > 0
            tone: "warn"
            title: qsTr("The list wasn't saved")
            text: filesTab.listProblem
        }
        Callout {
            id: listSaved
            Layout.fillWidth: true
            visible: filesTab.lastList !== null && filesTab.listJob === null
            readonly property var f: filesTab.lastList && filesTab.lastList.finished ? filesTab.lastList.finished : ({})
            tone: f.result === "completed" && !(f.unreadable > 0) ? "ok" : (f.result === "stopped" ? "info" : "warn")
            title: f.result === "completed" ? qsTr("The file list is saved")
                 : f.result === "stopped" ? qsTr("Listing stopped: what was listed is saved")
                 : qsTr("The file list wasn't saved")
            text: {
                const bits = []
                if (f.message)
                    bits.push(f.message)
                if (f.result === "completed" || f.result === "stopped")
                    bits.push(qsTr("%1 files and %2 folders, in %3.").arg(Theme.grouped(f.files || 0)).arg(Theme.grouped(f.folders || 0)).arg(f.file || ""))
                if (f.unreadable > 0)
                    bits.push(f.unreadable === 1 ? qsTr("1 folder couldn't be read, so what's in it isn't listed.")
                                                 : qsTr("%1 folders couldn't be read, so what's in them isn't listed.").arg(f.unreadable))
                return bits.join(" ")
            }
            SButton {
                visible: (listSaved.f.result === "completed" || listSaved.f.result === "stopped") && (listSaved.f.file || "").length > 0
                text: qsTr("Open it")
                onClicked: Desktop.openFile(listSaved.f.file)
            }
        }
    }

    // ---- dialogs -------------------------------------------------------------------------------
    SaveFoundDialog {
        id: copyDialog
        sourcePath: filesTab.path
        sourceName: filesTab.sourceName
        count: filesTab.pendingItems.length
        bytes: filesTab.itemsBytes(filesTab.pendingItems)
        heading: qsTr("Copy %1").arg(filesTab.itemsText(filesTab.pendingItems))
        // An item inside a folder, to show what keeping the folders means.
        readonly property var inside: filesTab.pendingItems.find(i => (i.path || "").lastIndexOf("/") > 0) || null
        showOptions: inside !== null
        options: [
            SCheck {
                text: qsTr("Keep the folders they're in")
                description: copyDialog.inside === null ? ""
                    : filesTab.keepFolders
                    ? qsTr("%1 goes into a %2 folder there, as on the drive.").arg(copyDialog.inside.name)
                          .arg(copyDialog.inside.path.slice(1, copyDialog.inside.path.lastIndexOf("/")))
                    : qsTr("%1 goes straight into the folder you choose.").arg(copyDialog.inside.name)
                checked: filesTab.keepFolders
                onToggled: filesTab.keepFolders = checked
            }
        ]
        onSave: (folder, always) => filesTab.startCopy(folder, always)
    }

    FileDialog {
        id: listDialog
        title: qsTr("Save the list of every file")
        fileMode: FileDialog.SaveFile
        defaultSuffix: "csv"
        nameFilters: [qsTr("CSV files (*.csv)")]
        currentFolder: Desktop.fileUrl(AppSettings.saveFolder.length > 0 ? AppSettings.saveFolder : Desktop.homeFolder())
        selectedFile: Desktop.fileUrl(Desktop.joinPath(AppSettings.saveFolder.length > 0 ? AppSettings.saveFolder : Desktop.homeFolder(),
            (filesTab.part !== null ? filesTab.partName(filesTab.part) + (filesTab.part.label ? " " + filesTab.part.label : "") : "partition") + " files.csv"))
        onAccepted: filesTab.saveList(Desktop.localPath(selectedFile))
    }

    TreatAsDialog {
        id: treatDialog
        onChosen: fs => {
            if (fs !== filesTab.treatAs || filesTab.problem !== null) {
                filesTab.treatAs = fs
                filesTab.deletedFound = []
                filesTab.deletedFor = -1
                filesTab.start()
            }
        }
    }

    // Screenshot aid: SALVOR_DEV_FILES=<steps>, run once the root is listed, separated by
    // ";": open:<folder name>, deleted (Show deleted files), tick:<pattern>, find:<text>,
    // copy (Copy to…), treat (Treat as…), undelete (Find deleted files).
    property bool devDone: false
    onListedChanged: {
        const spec = Desktop.devOption("files")
        if (devDone || spec.length === 0 || filesTab.listed === null)
            return
        devDone = true
        devSteps(spec.split(";"))
    }
    function devSteps(steps) {
        if (steps.length === 0)
            return
        const [step, ...rest] = steps
        const [verb, arg] = [step.split(":")[0], step.split(":").slice(1).join(":")]
        const next = () => Qt.callLater(() => devTimer.after(() => filesTab.devSteps(rest)))
        if (verb === "open") {
            for (let i = 0; i < files.count; i++) {
                if (files.entry(i).name === arg)
                    openRow(i)
            }
        } else if (verb === "deleted") {
            showDeleted = true
        } else if (verb === "tick") {
            patternField.text = arg
            tickMatching(true)
        } else if (verb === "find") {
            findField.text = arg
            findNext(false)
        } else if (verb === "copy") {
            copy(files.chosenItems())
        } else if (verb === "treat") {
            treatDialog.ask(filesTab.part, filesTab.treatAs)
        } else if (verb === "undelete") {
            findDeleted()
        }
        next()
    }
    Timer {
        id: devTimer
        property var then: null
        interval: 600
        function after(f) {
            then = f
            restart()
        }
        onTriggered: if (then) then()
    }
}
