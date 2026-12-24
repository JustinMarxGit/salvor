pragma ComponentBehavior: Bound
// Disk tools: Identify files, the sector viewer (TestDisk's hidden Editor), each
// partition's header saved to header.log (its /saveheader), how Salvor reads the drive
// (its Geometry, /safe and /direct; shut until changed, as it changes every tab) and a
// partition at a sector given by hand (its addpart, Expert). Everything here reads; nothing on the drive changes. (Delete the partition
// table sits beside the start-up code on Repair → The whole drive, as TestDisk keeps
// Delete beside MBR Code.) The rules are in disktools.mjs, where tests check them.
import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import Salvor
import "disktools.mjs" as D

ColumnLayout {
    id: tools
    property string path: ""
    property var result: null
    // A feature chosen in search.
    property string highlight: ""
    signal identify(var paths)
    signal fixVideo(string path)
    // Read the drive again (it's read another way now).
    signal reopen()
    // Open a partition not in the table in Files or Repair.
    signal browse(var part)
    signal repair(var part)
    signal noted(string text, bool toast)
    // Scroll so these are in view (top first).
    signal revealWanted(Item top, Item bottom)
    spacing: 18

    readonly property var tab: Theme.tab("disk-tools")
    readonly property var source: result ? result.source : null
    readonly property string sourceName: source ? Theme.sourceName(source) : ""
    readonly property bool linux: Qt.platform.os === "linux"

    readonly property string marked: {
        switch (highlight) {
        case "disk-tools.geometry": case "disk-tools.os-geometry": case "disk-tools.direct-io": return "reading"
        case "disk-tools.sector-viewer": return "sectors"
        case "disk-tools.look-at-offset": return "offset"
        case "disk-tools.save-headers": return "headers"
        default: return highlight.startsWith("identify.") ? "identify" : ""
        }
    }
    onMarkedChanged: revealMarked()
    onVisibleChanged: {
        revealMarked()
        Qt.callLater(devStart)
    }
    function revealMarked() {
        const item = marked === "reading" ? readingSection : marked === "sectors" ? sectorSection
            : marked === "offset" ? offsetSection : marked === "headers" ? headersSection
            : marked === "identify" ? identifySection : null
        if (marked === "reading")
            readingForm.open = true
        if (visible && item !== null && item.visible)
            Qt.callLater(() => {
                tools.revealWanted(item, item)
                // Its first control takes the focus, shown, as the other tabs do it.
                const first = marked === "reading" ? cylinders : marked === "sectors" ? lbaField
                    : marked === "offset" ? offsetStart : marked === "headers" ? headersButton : identifyButton
                if (first.visible && first.enabled)
                    first.forceActiveFocus(Qt.TabFocusReason)
            })
    }

    // Screenshot aid: SALVOR_DEV_DISKTOOLS, steps split by ";" once the drive is open:
    // open (the reading form), heads:N or sectorsize:N (typed in it), use (Read the drive
    // this way), sector:N (shown in the viewer), focusdump (the bytes focused), offset:N
    // (looked at), browse or repair (what was found there, opened in Files or Repair),
    // show:<section> (scrolled to: reading, sectors, offset, headers).
    property bool devDone: false
    function devStart() {
        const spec = Desktop.devOption("disktools")
        if (devDone || spec.length === 0 || !visible || result === null || Engine.state !== Engine.Ready)
            return
        devDone = true
        devSteps(spec.split(";"))
    }
    function devSteps(steps) {
        if (steps.length === 0)
            return
        const [step, ...rest] = steps
        const [name, value] = step.split(":")
        if (name === "open")
            readingForm.open = true
        else if (name === "use")
            useForm()
        else if (name === "focusdump")
            dump.forceActiveFocus(Qt.TabFocusReason)
        else if (name === "heads")
            setForm("heads", value)
        else if (name === "sectorsize")
            setForm("sectorSize", Number(value))
        else if (name === "sector") {
            lbaField.text = value
            goToLba()
        } else if (name === "offset") {
            offsetStart.text = value
            lookAtOffset()
        } else if ((name === "browse" || name === "repair") && offsetFound !== null) {
            if (name === "browse")
                tools.browse(offsetFound.partition)
            else
                tools.repair(offsetFound.partition)
        } else if (name === "show") {
            const item = { reading: readingSection, sectors: sectorSection, offset: offsetSection, headers: headersSection }[value]
            if (item)
                tools.revealWanted(item, item)
        }
        devTimer.rest = rest
        devTimer.start()
    }
    Timer {
        id: devTimer
        property var rest: []
        interval: 900
        onTriggered: tools.devSteps(rest)
    }
    Connections {
        target: Engine
        function onStateChanged() { Qt.callLater(tools.devStart) }
    }

    // A drive opened or read again: what was shown for another drive goes.
    onPathChanged: {
        sector = null
        sectorProblem = ""
        offsetFound = null
        offsetProblem = ""
        headersSaved = ""
        headersProblem = ""
        loadForm()
    }
    onSourceChanged: loadForm()
    // Read again, perhaps another way: a sector or a partition shown may be elsewhere now.
    onResultChanged: {
        sector = null
        offsetFound = null
        Qt.callLater(devStart)
    }

    // ---- how Salvor reads the drive ---------------------------------------------------------
    readonly property var chosen: source ? Engine.chosenDisk(source) : ({})
    property var form: D.form({})
    function loadForm() {
        form = D.form(source ? Engine.chosenDisk(source) : {})
    }
    function setForm(name, value) {
        const next = Object.assign({}, form)
        next[name] = value
        form = next
    }
    readonly property string formProblem: D.problem(form)
    readonly property bool formEdited: !D.same(D.options(form), chosen)
    readonly property bool anyChosen: Object.keys(chosen).length > 0
    function useForm() {
        if (formProblem.length > 0 || source === null)
            return
        Engine.chooseDisk(source, D.options(form))
        tools.noted(qsTr("Reading %1 again the way you chose.").arg(sourceName), true)
        tools.reopen()
    }
    function forgetForm() {
        if (source === null)
            return
        Engine.chooseDisk(source, {})
        form = D.form({})
        tools.noted(qsTr("Reading %1 again as TestDisk works it out.").arg(sourceName), true)
        tools.reopen()
    }

    // ---- the sector viewer ----------------------------------------------------------------
    property var sector: null
    property string sectorProblem: ""
    property bool reading: false
    readonly property var sectorRows: sector ? D.hexRows(D.bytes(sector.data)) : []
    // What the drive really holds: after a reading change TestDisk counts whole cylinders,
    // which can be more (read_sectors gives both).
    readonly property real realSectors: sector ? Math.min(sector.sectors, sector.real_sectors || sector.sectors) : 0
    // Which way the sector was asked for, so the boxes it came from are marked.
    property string sectorAsked: ""
    readonly property real driveSectors: result && source && source.sector_size ? Math.floor(source.size / source.sector_size) : 0
    function readSector(where, log) {
        if (Engine.state !== Engine.Ready || reading)
            return
        reading = true
        const at = path
        Engine.call("read_sectors", Object.assign({ path: at, count: 1, log: log === true }, where), (r, e) => {
            if (at !== tools.path)
                return
            tools.reading = false
            if (e && e.code) {
                tools.sectorProblem = e.message || e.code
                return
            }
            tools.sectorProblem = ""
            tools.sector = r
            if (log === true)
                tools.noted(qsTr("Sector %1 is in the log now.").arg(Theme.grouped(r.lba)), true)
            else
                Accessible.announce(qsTr("Sector %1").arg(Theme.grouped(r.lba)))
        })
    }
    function goToLba() {
        const n = D.whole(lbaField.text)
        sectorAsked = "lba"
        if (isNaN(n)) {
            sectorProblem = qsTr("Type a sector number: digits only.")
            return
        }
        readSector({ lba: n })
    }
    function goToChs() {
        const c = D.whole(cylField.text)
        const h = D.whole(headField.text)
        const s = D.whole(secField.text)
        sectorAsked = "chs"
        if (isNaN(c) || isNaN(h) || isNaN(s) || s < 1) {
            sectorProblem = qsTr("Type the cylinder, the head and the sector: whole numbers, the sector from 1.")
            return
        }
        readSector({ chs: { cylinder: c, head: h, sector: s } })
    }
    function stepSector(by) {
        if (sector !== null)
            readSector({ lba: D.step(sector.lba, by, realSectors) })
    }

    // ---- a partition at an offset -----------------------------------------------------------
    property var offsetFound: null
    property string offsetProblem: ""
    property bool looking: false
    function lookAtOffset() {
        const start = D.whole(offsetStart.text)
        const sectors = offsetSize.text.trim().length > 0 ? D.whole(offsetSize.text) : 0
        if (isNaN(start) || isNaN(sectors)) {
            offsetProblem = qsTr("Type the first sector, and the size in sectors if you know it: whole numbers.")
            return
        }
        const params = { path: path, start: start }
        if (sectors > 0)
            params.size = sectors * (source && source.sector_size ? source.sector_size : 512)
        looking = true
        offsetFound = null
        offsetProblem = ""
        const at = path
        Engine.call("look_at_offset", params, (r, e) => {
            if (at !== tools.path)
                return
            tools.looking = false
            if (e && e.code) {
                tools.offsetProblem = e.message || e.code
                return
            }
            // Not in the table: numbered apart from the table's, and said where it is.
            tools.offsetFound = { found: r.found, partition: Object.assign({}, r.partition, { index: -10, atOffset: true }) }
            Accessible.announce(r.found ? qsTr("Found %1 at sector %2").arg(r.partition.fs_name || r.partition.fs).arg(Theme.grouped(start))
                                        : qsTr("Salvor recognises no filesystem there"))
        })
    }

    // ---- header.log -------------------------------------------------------------------------
    property string headersSaved: ""
    property string headersProblem: ""
    property bool saving: false
    function saveHeaders(folder) {
        const info = Desktop.folderInfo(folder, path)
        if (info.problem) {
            headersProblem = info.problem
            return
        }
        saving = true
        headersSaved = ""
        headersProblem = ""
        const at = path
        Engine.call("check_partitions", { path: at, headers: folder }, (r, e) => {
            if (at !== tools.path)
                return
            tools.saving = false
            if (e && e.code) {
                tools.headersProblem = e.message || e.code
                return
            }
            tools.headersSaved = r.headers || ""
            tools.noted(qsTr("Saved header.log in %1.").arg(folder), true)
        })
    }

    // ---- pieces -----------------------------------------------------------------------------
    component Note: Text {
        Layout.fillWidth: true
        font.family: Theme.sans
        font.pixelSize: 13
        color: Theme.text2
        wrapMode: Text.Wrap
    }
    component FieldLabel: Text {
        font.family: Theme.sans
        font.pixelSize: 13
        color: Theme.text2
    }
    // A section: its label, marked when search brought you to it, and what's in it.
    component Section: ColumnLayout {
        id: section
        property string title: ""
        property string name: ""
        property string tag: ""
        default property alias content: body.data
        Layout.fillWidth: true
        Layout.maximumWidth: 760
        Layout.topMargin: 10
        spacing: 8
        RowLayout {
            spacing: 8
            Rectangle {
                visible: tools.marked === section.name
                implicitWidth: 3
                implicitHeight: 14
                color: Theme.accent
            }
            SectionLabel { text: section.title }
            Tag {
                visible: section.tag.length > 0
                text: section.tag
            }
        }
        ColumnLayout {
            id: body
            Layout.fillWidth: true
            spacing: 10
        }
    }
    // A line of warning: an amber LED and plain words. For a caution, not an error.
    component Warning: RowLayout {
        id: warning
        property string text: ""
        Layout.fillWidth: true
        visible: text.length > 0
        spacing: 8
        onTextChanged: if (text.length > 0 && tools.visible) Accessible.announce(text)
        Led {
            Layout.alignment: Qt.AlignTop
            Layout.topMargin: 5
            color: Theme.warn
        }
        Text {
            Layout.fillWidth: true
            text: warning.text
            font.family: Theme.sans
            font.pixelSize: 13
            color: Theme.text
            wrapMode: Text.Wrap
            Accessible.role: Accessible.AlertMessage
        }
    }
    // What's wrong, in red, under what it's about; read out when it appears.
    component Problem: Text {
        Layout.fillWidth: true
        visible: text.length > 0
        font.family: Theme.sans
        font.pixelSize: 13
        color: Theme.dangerText
        wrapMode: Text.Wrap
        Accessible.role: Accessible.AlertMessage
        Accessible.name: text
        onTextChanged: if (text.length > 0 && tools.visible) Accessible.announce(text)
    }
    // A bordered card for a result; edged in the focus colour while what's in it has focus.
    component Card: Rectangle {
        property bool focused: false
        Layout.fillWidth: true
        radius: 4
        color: Theme.field
        border.width: focused ? 2 : 1
        border.color: focused ? Theme.focus : Theme.line
    }

    // ---- the page -----------------------------------------------------------------------------
    RowLayout {
        spacing: 10
        Text {
            text: tools.tab.title || ""
            font.family: Theme.sans
            font.pixelSize: 18
            font.weight: Font.DemiBold
            color: Theme.text
            Accessible.role: Accessible.Heading
        }
        Tag { text: tools.tab.tool || "" }
    }
    Note {
        Layout.maximumWidth: 760
        visible: tools.result !== null
        text: qsTr("Tools for looking at %1 closely. They only read: nothing on the drive changes here.").arg(tools.sourceName)
    }

    // ---- Identify files ----
    Section {
        id: identifySection
        title: qsTr("Identify files")
        name: "identify"
        Note {
            text: qsTr("What files really are, from what's inside them, the way PhotoRec recognises them: for files with the wrong extension or none, and to check recovered files are whole. It works on any files on this computer, not just this drive.")
        }
        SButton {
            id: identifyButton
            text: qsTr("Identify files…")
            onClicked: tools.identify([])
        }
    }

    // ---- Fix a video file (needs no drive: it's here beside Identify files) ----
    Section {
        title: qsTr("Fix a video file")
        name: "fix-video"
        Note {
            text: qsTr("For an MKV, WebM, MP4 or MOV video that won't play, doesn't show how long it is, or can't be skipped through. Salvor saves a fixed copy. It works on any video on this computer, not just this drive.")
        }
        SButton {
            text: qsTr("Fix a video file…")
            onClicked: tools.fixVideo("")
        }
    }

    // ---- the sector viewer (TestDisk's Editor) ----
    Section {
        id: sectorSection
        title: qsTr("Sector viewer")
        name: "sectors"
        visible: tools.result !== null
        Note {
            text: qsTr("A sector at a time, as bytes, the way TestDisk's Editor shows it. It shows the drive as it is: changes waiting to be written aren't in it.")
        }
        // By number, or by place; side by side when there's room.
        Flow {
            Layout.fillWidth: true
            spacing: 28
            GridLayout {
                columns: 2
                columnSpacing: 10
                rowSpacing: 4
                FieldLabel { text: qsTr("Sector number") }
                Item { implicitWidth: 1; implicitHeight: 1 }
                SField {
                    id: lbaField
                    Layout.preferredWidth: 150
                    mono: true
                    placeholderText: tools.driveSectors > 0 ? qsTr("0 to %1").arg(Theme.grouped(tools.driveSectors - 1)) : "0"
                    Accessible.name: qsTr("Sector number")
                    wrong: tools.sectorProblem.length > 0 && tools.sectorAsked === "lba"
                    Accessible.description: wrong ? tools.sectorProblem : ""
                    onAccepted: tools.goToLba()
                }
                SButton {
                    text: qsTr("Show")
                    enabled: !tools.reading && Engine.state === Engine.Ready
                    Accessible.name: qsTr("Show this sector")
                    onClicked: tools.goToLba()
                }
            }
            // By place in the geometry: for old drives and TestDisk's own numbers, so Expert.
            GridLayout {
                visible: AppSettings.expertMode
                columns: 4
                columnSpacing: 10
                rowSpacing: 4
                FieldLabel { text: qsTr("Cylinder") }
                FieldLabel { text: qsTr("Head") }
                FieldLabel { text: qsTr("Sector, from 1") }
                Tag { text: qsTr("Expert") }
                SField {
                    id: cylField
                    Layout.preferredWidth: 90
                    mono: true
                    wrong: tools.sectorProblem.length > 0 && tools.sectorAsked === "chs"
                    Accessible.description: wrong ? tools.sectorProblem : ""
                    Accessible.name: qsTr("Cylinder")
                    onAccepted: tools.goToChs()
                }
                SField {
                    id: headField
                    Layout.preferredWidth: 70
                    mono: true
                    wrong: tools.sectorProblem.length > 0 && tools.sectorAsked === "chs"
                    Accessible.description: wrong ? tools.sectorProblem : ""
                    Accessible.name: qsTr("Head")
                    onAccepted: tools.goToChs()
                }
                SField {
                    id: secField
                    Layout.preferredWidth: 100
                    mono: true
                    wrong: tools.sectorProblem.length > 0 && tools.sectorAsked === "chs"
                    Accessible.description: wrong ? tools.sectorProblem : ""
                    Accessible.name: qsTr("Sector in the track, from 1")
                    onAccepted: tools.goToChs()
                }
                SButton {
                    text: qsTr("Show this place")
                    enabled: !tools.reading && Engine.state === Engine.Ready
                    Accessible.name: qsTr("Show the sector at this cylinder, head and sector")
                    onClicked: tools.goToChs()
                }
            }
        }
        Problem { text: tools.sectorProblem }
        Card {
            visible: tools.sector !== null
            focused: dump.activeFocus
            implicitHeight: viewer.implicitHeight + 24
            ColumnLayout {
                id: viewer
                x: 14
                y: 12
                width: parent.width - 28
                spacing: 10
                // The buttons go under the heading when the window is narrow.
                GridLayout {
                    Layout.fillWidth: true
                    columns: viewer.width > 640 ? 4 : 3
                    columnSpacing: 10
                    rowSpacing: 8
                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.columnSpan: viewer.width > 640 ? 1 : 3
                        spacing: 2
                        Text {
                            Layout.fillWidth: true
                            text: !tools.sector ? ""
                                : tools.realSectors < tools.sector.sectors
                                    ? qsTr("Sector %1 of %2 (TestDisk counts %3)").arg(Theme.grouped(tools.sector.lba))
                                        .arg(Theme.grouped(tools.realSectors)).arg(Theme.grouped(tools.sector.sectors))
                                    : qsTr("Sector %1 of %2").arg(Theme.grouped(tools.sector.lba)).arg(Theme.grouped(tools.sector.sectors))
                            font.family: Theme.sans
                            font.pixelSize: 13
                            font.weight: Font.Medium
                            color: Theme.text
                            wrapMode: Text.Wrap
                        }
                        Text {
                            Layout.fillWidth: true
                            text: tools.sector
                                ? qsTr("cylinder %1, head %2, sector %3 · %4 bytes")
                                    .arg(tools.sector.chs.cylinder).arg(tools.sector.chs.head).arg(tools.sector.chs.sector)
                                    .arg(tools.sector.sector_size)
                                : ""
                            font.family: Theme.sans
                            font.pixelSize: 12
                            color: Theme.text2
                            wrapMode: Text.Wrap
                        }
                    }
                    SButton {
                        text: qsTr("Previous")
                        enabled: tools.sector !== null && tools.sector.lba > 0 && !tools.reading
                        Accessible.name: qsTr("Previous sector")
                        onClicked: tools.stepSector(-1)
                    }
                    SButton {
                        text: qsTr("Next")
                        enabled: tools.sector !== null && tools.sector.lba < tools.realSectors - 1 && !tools.reading
                        Accessible.name: qsTr("Next sector")
                        onClicked: tools.stepSector(1)
                    }
                    SButton {
                        kind: "quiet"
                        text: qsTr("Add to the log")
                        enabled: tools.sector !== null && !tools.reading
                        Accessible.description: qsTr("TestDisk's Dump: the sector in hex goes to Salvor's log")
                        onClicked: tools.readSector({ lba: tools.sector.lba }, true)
                    }
                }
                // 32 rows show at once (a 512-byte sector); bigger sectors scroll in here.
                Flickable {
                    id: dumpView
                    readonly property real rowHeight: dump.rows > 0 ? dump.implicitHeight / dump.rows : 16
                    Layout.fillWidth: true
                    Layout.preferredHeight: Math.min(dump.implicitHeight, rowHeight * 32)
                    contentHeight: dump.implicitHeight
                    contentWidth: width
                    interactive: dump.implicitHeight > height + 1
                    boundsBehavior: Flickable.StopAtBounds
                    clip: true
                    ScrollBar.vertical: ScrollBar { policy: dumpView.interactive ? ScrollBar.AlwaysOn : ScrollBar.AlwaysOff }
                    TextEdit {
                        id: dump
                        readonly property int rows: tools.sectorRows.length
                        width: dumpView.width - 14
                        text: tools.sectorRows.join("\n")
                        readOnly: true
                        selectByMouse: true
                        activeFocusOnTab: true
                        textFormat: TextEdit.PlainText
                        font.family: Theme.mono
                        font.pixelSize: 12
                        color: Theme.text
                        selectionColor: Theme.selected
                        selectedTextColor: Theme.text
                        Accessible.role: Accessible.StaticText
                        Accessible.name: tools.sector ? qsTr("Sector %1 as bytes").arg(Theme.grouped(tools.sector.lba)) : ""
                        Accessible.description: qsTr("Page Up and Page Down show the sector before and after; Up and Down move through a long one")
                        // Page Up and Down change the sector; Up, Down, Home and End move
                        // through a long one (bigger than 512 bytes) a row at a time.
                        Keys.onPressed: event => {
                            const bottom = Math.max(0, dumpView.contentHeight - dumpView.height)
                            if (event.key === Qt.Key_PageDown)
                                tools.stepSector(1)
                            else if (event.key === Qt.Key_PageUp)
                                tools.stepSector(-1)
                            else if (event.key === Qt.Key_Down)
                                dumpView.contentY = Math.min(bottom, dumpView.contentY + dumpView.rowHeight)
                            else if (event.key === Qt.Key_Up)
                                dumpView.contentY = Math.max(0, dumpView.contentY - dumpView.rowHeight)
                            else if (event.key === Qt.Key_Home)
                                dumpView.contentY = 0
                            else if (event.key === Qt.Key_End)
                                dumpView.contentY = bottom
                            else
                                return
                            event.accepted = true
                        }
                    }
                }
                Note {
                    text: qsTr("Offsets count in hex from the start of the sector. With the bytes chosen, Page Up and Page Down show the sector before and after, and Up and Down move through a long one. Add to the log is TestDisk's Dump: the sector goes into Salvor's log (Log, at the bottom of the window).")
                    font.pixelSize: 12
                    color: Theme.text3
                }
            }
        }
    }

    // ---- header.log (/saveheader) ----
    Section {
        id: headersSection
        title: qsTr("Save each partition's header")
        name: "headers"
        visible: tools.result !== null
        Note {
            text: qsTr("For each partition in the drive's table, a line saying where it is and its first 256 sectors (128 KiB) go into header.log, in a folder you choose on another drive, the way TestDisk's /saveheader keeps them. A record of how the drive starts, before anything changes, or for someone helping you.")
        }
        RowLayout {
            spacing: 10
            SButton {
                id: headersButton
                text: tools.saving ? qsTr("Saving…") : qsTr("Save header.log…")
                enabled: !tools.saving && Engine.state === Engine.Ready
                onClicked: headersDialog.open()
            }
            Text {
                Layout.fillWidth: true
                visible: tools.headersSaved.length > 0
                text: tools.headersSaved
                font.family: Theme.mono
                font.pixelSize: 12
                color: Theme.text2
                elide: Text.ElideMiddle
            }
            SButton {
                visible: tools.headersSaved.length > 0
                kind: "link"
                text: qsTr("Show in folder")
                onClicked: Desktop.openFolder(Desktop.parentFolder(tools.headersSaved))
            }
        }
        Problem { text: tools.headersProblem }
    }

    // ---- how Salvor reads the drive (Geometry, /safe, /direct) ----
    Section {
        id: readingSection
        title: qsTr("How Salvor reads this drive")
        name: "reading"
        visible: tools.result !== null
        Text {
            Layout.fillWidth: true
            text: {
                const g = tools.result && tools.result.geometry ? tools.result.geometry : null
                if (!g || !tools.source)
                    return ""
                const now = qsTr("%1 cylinders · %2 heads · %3 sectors per track · %4-byte sectors")
                    .arg(Theme.grouped(g.cylinders)).arg(g.heads).arg(g.sectors).arg(tools.source.sector_size)
                return (tools.anyChosen ? qsTr("Read now: %1 (your choice)") : qsTr("Read now: %1 (as TestDisk works it out)")).arg(now)
            }
            font.family: Theme.mono
            font.pixelSize: 12
            color: Theme.text2
            wrapMode: Text.Wrap
        }
        // Changing it changes every tab, so it starts shut unless it's been changed.
        Disclosure {
            id: readingForm
            Layout.fillWidth: true
            title: qsTr("Change how it's read")
            note: qsTr("only when partitions show in the wrong places")
            open: tools.anyChosen || tools.marked === "reading"
            Note {
                text: qsTr("TestDisk works out a drive's geometry (its cylinders, heads and sectors per track) and its sector size. When it gets them wrong, partitions show in the wrong places: set them here. Every tab reads the drive this way until you change it back.")
            }
            GridLayout {
                columns: 4
                columnSpacing: 12
                rowSpacing: 4
                FieldLabel { text: qsTr("Cylinders") }
                FieldLabel { text: qsTr("Heads") }
                FieldLabel { text: qsTr("Sectors per track") }
                FieldLabel { text: qsTr("Sector size") }
                SField {
                    id: cylinders
                    Layout.preferredWidth: 130
                    mono: true
                    text: tools.form.cylinders
                    placeholderText: tools.result && tools.result.geometry ? String(tools.result.geometry.cylinders) : ""
                    Accessible.name: qsTr("Cylinders")
                    Accessible.description: wrong ? tools.formProblem : ""
                    wrong: text.trim().length > 0 && !(D.whole(text) > 0)
                    onTextEdited: tools.setForm("cylinders", text)
                    onAccepted: tools.useForm()
                }
                SField {
                    Layout.preferredWidth: 90
                    mono: true
                    text: tools.form.heads
                    placeholderText: tools.result && tools.result.geometry ? String(tools.result.geometry.heads) : ""
                    Accessible.name: qsTr("Heads, 1 to 255")
                    Accessible.description: wrong ? tools.formProblem : ""
                    wrong: text.trim().length > 0 && !(D.whole(text) > 0 && D.whole(text) <= 255)
                    onTextEdited: tools.setForm("heads", text)
                    onAccepted: tools.useForm()
                }
                SField {
                    Layout.preferredWidth: 120
                    mono: true
                    text: tools.form.sectors
                    placeholderText: tools.result && tools.result.geometry ? String(tools.result.geometry.sectors) : ""
                    Accessible.name: qsTr("Sectors per track")
                    Accessible.description: wrong ? tools.formProblem : ""
                    wrong: text.trim().length > 0 && !(D.whole(text) > 0)
                    onTextEdited: tools.setForm("sectors", text)
                    onAccepted: tools.useForm()
                }
                SSelect {
                    Layout.preferredWidth: 200
                    Layout.preferredHeight: cylinders.implicitHeight
                    label: qsTr("Sector size")
                    value: tools.form.sectorSize
                    options: [{ value: 0, label: qsTr("As found (%1 bytes)", "", tools.source && !tools.chosen.sector_size ? tools.source.sector_size : 512).arg(tools.source && !tools.chosen.sector_size ? tools.source.sector_size : 512),
                                short: qsTr("As found") }]
                        .concat(D.sectorSizes.map(n => ({ value: n, label: qsTr("%1 bytes", "", n).arg(n) })))
                    onPicked: value => tools.setForm("sectorSize", value)
                }
            }
            // The problem in place of the hint, right under the boxes.
            Problem { text: tools.formProblem }
            Note {
                visible: tools.formProblem.length === 0
                text: qsTr("Leave a box empty to keep what TestDisk works out. With any change, TestDisk sizes the drive in whole cylinders (cylinders × heads × sectors per track), which can come to more than it holds; reads past its real end fail.")
                font.pixelSize: 12
                color: Theme.text3
            }
            Warning {
                text: tools.form.sectorSize > 0 && tools.source && tools.form.sectorSize !== tools.source.sector_size
                    ? qsTr("A wrong sector size puts every partition and file in the wrong place. Choose one only when you know the drive's real sector size, such as 4096 for some drives in USB cases.")
                    : ""
            }
            SCheck {
                text: qsTr("Don't work out the geometry from the partition table")
                description: qsTr("TestDisk's /safe: the geometry comes from the system alone, for a table whose numbers are wrong.")
                checked: tools.form.safe
                onToggled: tools.setForm("safe", checked)
            }
            SCheck {
                visible: tools.linux
                text: qsTr("Read past the system's cache")
                description: qsTr("TestDisk's /direct: every read goes to the drive itself. Slower; for checking what the drive really returns.")
                checked: tools.form.direct
                onToggled: tools.setForm("direct", checked)
            }
            RowLayout {
                spacing: 10
                SButton {
                    kind: tools.formEdited ? "primary" : "default"
                    text: qsTr("Read the drive this way")
                    enabled: tools.formEdited && tools.formProblem.length === 0 && Engine.state === Engine.Ready
                    Accessible.description: qsTr("Opens the drive again with these settings; nothing on it changes")
                    onClicked: tools.useForm()
                }
                SButton {
                    visible: tools.anyChosen
                    text: qsTr("Use TestDisk's settings again")
                    enabled: Engine.state === Engine.Ready
                    onClicked: tools.forgetForm()
                }
            }
        }
    }

    // ---- a partition at a sector (addpart, Expert) ----
    Section {
        id: offsetSection
        title: qsTr("Open a partition at a sector")
        name: "offset"
        tag: qsTr("Expert")
        visible: tools.result !== null && (AppSettings.expertMode || tools.marked === "offset")
        Note {
            text: qsTr("For a partition no table or search shows, when you know the sector it starts at (TestDisk's addpart). Salvor looks for a filesystem there; Files and Repair can then open it. Nothing is added to the drive's table.")
        }
        GridLayout {
            columns: 3
            columnSpacing: 10
            rowSpacing: 4
            FieldLabel { text: qsTr("First sector") }
            FieldLabel { text: qsTr("Size in sectors") }
            Item { implicitWidth: 1; implicitHeight: 1 }
            SField {
                id: offsetStart
                Layout.preferredWidth: 150
                mono: true
                placeholderText: qsTr("e.g. %1").arg("2048")
                Accessible.name: qsTr("First sector")
                wrong: tools.offsetProblem.length > 0 && !offsetSize.wrong
                Accessible.description: wrong ? tools.offsetProblem : ""
                onAccepted: tools.lookAtOffset()
            }
            SField {
                id: offsetSize
                Layout.preferredWidth: 150
                mono: true
                placeholderText: qsTr("optional")
                Accessible.name: qsTr("Size in sectors, optional")
                wrong: text.trim().length > 0 && !(D.whole(text) > 0)
                Accessible.description: wrong ? qsTr("The size must be a whole number of sectors above 0.") : ""
                onAccepted: tools.lookAtOffset()
            }
            SButton {
                text: tools.looking ? qsTr("Looking…") : qsTr("Look there")
                enabled: !tools.looking && Engine.state === Engine.Ready
                onClicked: tools.lookAtOffset()
            }
        }
        Problem { text: tools.offsetProblem }
        Card {
            visible: tools.offsetFound !== null
            implicitHeight: offsetLine.implicitHeight + 20
            RowLayout {
                id: offsetLine
                x: 14
                y: 10
                width: parent.width - 28
                spacing: 14
                Led {
                    Layout.alignment: Qt.AlignTop
                    Layout.topMargin: 5
                    color: tools.offsetFound && tools.offsetFound.found ? Theme.ok : Theme.idle
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 3
                    Text {
                        Layout.fillWidth: true
                        readonly property var p: tools.offsetFound ? tools.offsetFound.partition : null
                        text: p === null ? ""
                            : tools.offsetFound.found
                                ? [p.fs_name || p.fs, p.label || "", Theme.bytes(p.size)].filter(s => s.length > 0).join(" · ")
                                : qsTr("No filesystem Salvor recognises")
                        font.family: Theme.sans
                        font.pixelSize: 14
                        font.weight: Font.Medium
                        color: Theme.text
                        wrapMode: Text.Wrap
                    }
                    Note {
                        text: !tools.offsetFound ? ""
                            : tools.offsetFound.found
                                ? qsTr("Starts at sector %1. Files lists what's in it; Repair checks its boot sector.").arg(Theme.grouped(tools.offsetFound.partition.start))
                                : qsTr("Nothing at sector %1 says what it is. Files and Repair can still open it if you tell them the filesystem (Treat as…).").arg(Theme.grouped(tools.offsetFound.partition.start))
                    }
                }
                SButton {
                    Layout.alignment: Qt.AlignVCenter
                    kind: tools.offsetFound && tools.offsetFound.found ? "primary" : "default"
                    text: qsTr("Browse files")
                    onClicked: tools.browse(tools.offsetFound.partition)
                }
                SButton {
                    Layout.alignment: Qt.AlignVCenter
                    text: qsTr("Open in Repair")
                    onClicked: tools.repair(tools.offsetFound.partition)
                }
            }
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
            tab: tools.tab
            highlight: tools.highlight
        }
    }

    FolderDialog {
        id: headersDialog
        title: qsTr("Where should header.log go?")
        currentFolder: Desktop.fileUrl(Desktop.homeFolder())
        onAccepted: tools.saveHeaders(Desktop.localPath(selectedFolder))
    }
}
