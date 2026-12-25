pragma ComponentBehavior: Bound
// Review changes: what writing the partition table, or a repair, does before anything
// reaches the drive. TestDisk makes the table on a staging disk (stage_partitions), or
// the Repair tab has made the repair there already (stage_repair); this says what
// changes in words, with TestDisk's lines and the bytes before and after one click away,
// and where the backup goes. Only the red Write here writes (commit), and only after the
// backup is saved.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Salvor
import "../pages/partitions.mjs" as P

Popup {
    id: dialog
    property string path: ""
    // open_source's source: its size and sector size; whether it's an image.
    property var source: null
    property string table: ""
    // The list as the engine takes it back (partitions.mjs sendable).
    property var partitions: []
    // What changes, in words, from the tab: [{ text: "PHOTOS is added", tone: "add" }, ...];
    // tone "add", "warn" or "".
    property var summary: []
    property bool maxExtended: false
    // "table" (show: the partition table, staged here) or "repair" (showStaged: changes
    // the Repair tab staged, with its words).
    property string kind: "table"
    readonly property bool repair: kind === "repair"
    // A repair's words: what changes, the Write button, what Activity calls the write,
    // the pending entry it clears, and TestDisk's name for it.
    property string lead: ""
    property string writeText: ""
    property string what: ""
    property string pendingKey: ""
    property string tool: ""
    property var staged: null
    property bool staging: false
    property bool writing: false
    property var problem: null
    // Each staging request is numbered: only the latest one's reply counts (Cancel, an edit
    // and Review again must never arm Write with the earlier table).
    property int stageSeq: 0
    // The last write stopped partway: no Try again, the drive is read anew.
    readonly property bool partway: problem !== null && (problem.code === "write_failed" || problem.code === "verify_failed")
    // Written: commit's reply, and what was staged.
    signal written(var result, var staged)
    // The drive must be read again: it changed since the search, or a write stopped partway
    // and the drive may hold part of the new table.
    signal readAgain(string path)
    // Settings at a section: read-only mode is turned off in "safety".
    signal settingsWanted(string section)
    // Create image, for an E01: a plain copy can be repaired.
    signal createImageWanted()

    function show(drivePath, driveSource, tableType, list, words) {
        kind = "table"
        lead = ""
        writeText = ""
        what = ""
        pendingKey = ""
        tool = ""
        path = drivePath
        source = driveSource
        table = tableType
        partitions = list
        summary = words
        maxExtended = false
        staged = null
        problem = null
        writing = false
        open()
        stage()
    }
    // A repair the Repair tab staged: staged is {changes, lines}; texts {lead, writeText,
    // what, pending, tool}.
    function showStaged(drivePath, driveSource, stagedRepair, texts) {
        kind = "repair"
        path = drivePath
        source = driveSource
        table = ""
        partitions = []
        summary = []
        lead = texts.lead || ""
        writeText = texts.writeText || ""
        what = texts.what || ""
        pendingKey = texts.pending || ""
        tool = texts.tool || ""
        maxExtended = false
        staged = stagedRepair
        problem = null
        writing = false
        open()
    }
    function stage() {
        if (repair) {
            // Made already: Try again only clears what went wrong, for Write.
            problem = null
            return
        }
        staging = true
        staged = null
        problem = null
        const n = ++stageSeq
        Engine.call("stage_partitions", { path: path, table: table, partitions: partitions, max_extended: maxExtended }, (result, error) => {
            if (n !== dialog.stageSeq)
                return
            dialog.staging = false
            if (error.code)
                dialog.problem = error
            else
                dialog.staged = result
        })
    }
    function write() {
        writing = true
        problem = null
        const done = staged
        // The table as the system numbers its partitions, after the write and before it:
        // the engine tells the system one partition at a time when one is in use, and the
        // backup keeps the one before for Undo.
        const params = { path: path, changes: staged.changes, size: source.size,
                         layout: staged.layout || [], layout_before: staged.layout_before || [] }
        if (pendingKey.length > 0)
            params.pending = pendingKey
        Engine.writeChanges(params, what.length > 0 ? what : qsTr("the partition table"), (result, error) => {
            dialog.writing = false
            if (error.code) {
                dialog.problem = error
                if (error.code === "write_failed" || error.code === "verify_failed")
                    dialog.readAgain(dialog.path)
                return
            }
            dialog.close()
            dialog.written(result, done)
        })
    }

    readonly property bool needsAdmin: source !== null && !source.image && !Engine.admin
    readonly property bool canWrite: staged !== null && !nothing && !staging && !writing && !needsAdmin && !reviewOnly
    readonly property var rows: staged ? P.changedRows(staged.changes, 12) : ({ rows: [], more: false })
    // The offset column's width in characters, the same on both lines of each row.
    readonly property int offsetChars: rows.rows.reduce((n, r) => Math.max(n, Theme.grouped(r.offset).length), 0)
    readonly property int sectors: staged && source ? P.sectorCount(staged.changes, source.sector_size) : 0
    readonly property bool nothing: staged !== null && staged.changes.length === 0

    function hexLine(bytes, differs, mark) {
        return bytes.map((b, k) => differs[k] ? "<b><font color=\"" + mark + "\">" + b + "</font></b>" : b).join(" ")
    }
    // A row's start: its offset, right-aligned in the column, and "now" or "new" padded to
    // one width, so the bytes line up whatever the language.
    function rowHead(offset, word) {
        const label = word.padEnd(Math.max(qsTr("now").length, qsTr("new").length), " ")
        return (offset.length > 0 ? offset.padStart(offsetChars, " ") : " ".repeat(offsetChars)) + "  " + label + " "
    }

    modal: true
    focus: true
    margins: 16
    onOpened: cancelButton.forceActiveFocus()
    Connections {
        target: Engine
        function onReadOnlyChanged() {
            if (dialog.opened)
                Qt.callLater(() => (writeButton.visible && writeButton.enabled ? writeButton : cancelButton).forceActiveFocus())
        }
    }
    // Sized and placed in the window, not the tab that opens it.
    parent: Overlay.overlay
    anchors.centerIn: Overlay.overlay
    width: Math.min(760, (parent ? parent.width : 820) - 60)
    height: Math.min(implicitHeight, (parent ? parent.height : 800) - 60)
    padding: 22
    closePolicy: writing ? Popup.NoAutoClose : Popup.CloseOnEscape
    Overlay.modal: Rectangle { color: Theme.scrim }
    background: Rectangle {
        radius: 6
        color: Theme.surface
        border.width: 1
        border.color: Theme.frameLine
    }

    component Heading: Text {
        font.family: Theme.sans
        font.pixelSize: 14
        font.weight: Font.DemiBold
        color: Theme.text
        Accessible.role: Accessible.Heading
    }
    component Body: Text {
        Layout.fillWidth: true
        font.family: Theme.sans
        font.pixelSize: 13
        color: Theme.text2
        wrapMode: Text.Wrap
    }

    // Read-only mode, or an EnCase image (E01), which Salvor only reads: the dialog shows
    // what writing would do, and can't write.
    readonly property bool ewfImage: Theme.isEwf(source)
    readonly property bool reviewOnly: Engine.readOnly || ewfImage
    readonly property string heading: repair ? (reviewOnly ? qsTr("What this repair would change") : qsTr("Write this repair?"))
        : (reviewOnly ? qsTr("What writing this table would change") : qsTr("Write this partition table?"))
    contentItem: ColumnLayout {
        Accessible.role: Accessible.Dialog
        Accessible.name: dialog.heading
        spacing: 14

        RowLayout {
            Layout.fillWidth: true
            spacing: 10
            Text {
                text: dialog.heading
                font.family: Theme.sans
                font.pixelSize: 18
                font.weight: Font.DemiBold
                color: Theme.text
                Accessible.role: Accessible.Heading
            }
            Tag { text: dialog.repair ? "TestDisk · " + dialog.tool : "TestDisk · Write" }
        }

        Callout {
            Layout.fillWidth: true
            visible: dialog.reviewOnly
            announced: true
            tone: "info"
            title: dialog.ewfImage ? qsTr("Salvor only reads E01 images") : qsTr("Read-only mode is on")
            text: dialog.ewfImage
                ? (dialog.repair ? qsTr("An EnCase (E01) file is a sealed copy of a drive, made by forensic tools: Salvor reads it but never changes it. Below is what the repair would change. To make it, copy the image to a plain image file (.img) with Create image, open that copy, and repair it there.")
                                 : qsTr("An EnCase (E01) file is a sealed copy of a drive, made by forensic tools: Salvor reads it but never changes it. Below is what the new table would change. To write it, copy the image to a plain image file (.img) with Create image, open that copy, and search it again."))
                : qsTr("Salvor writes nothing to drives while it's on. What's below is exactly what would be written.")
            SButton {
                visible: !dialog.ewfImage
                text: qsTr("Safety settings…")
                Accessible.description: qsTr("Read-only mode is turned on and off there")
                onClicked: dialog.settingsWanted("safety")
            }
            SButton {
                visible: dialog.ewfImage
                text: qsTr("Make a plain copy…")
                Accessible.description: qsTr("Closes this and opens Create image, to copy this E01 to a plain image file that can be written")
                // The tab first, while this button still has focus: focus then follows to the
                // new tab, with its ring if a key pressed this.
                onClicked: {
                    dialog.createImageWanted()
                    dialog.close()
                }
            }
        }

        ScrollView {
            id: scroll
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.preferredHeight: body.implicitHeight
            contentWidth: availableWidth
            clip: true

            ColumnLayout {
                id: body
                width: scroll.availableWidth
                spacing: 14

                Text {
                    Layout.fillWidth: true
                    text: dialog.lead.length > 0 ? dialog.lead
                        : qsTr("Only the partition table changes. Nothing inside your partitions is touched, so the files on them stay as they are.")
                    font.family: Theme.sans
                    font.pixelSize: 14
                    color: Theme.text
                    wrapMode: Text.Wrap
                }
                Body {
                    // Nothing is ever written to an E01, so there's nothing to back up.
                    visible: !dialog.ewfImage
                    text: qsTr("Salvor saves the sectors it replaces first, so the write can be undone later, from here or from Activity.")
                }
                Text {
                    Layout.fillWidth: true
                    text: dialog.source === null ? dialog.path
                        : [Theme.sourceName(dialog.source), Theme.bytes(dialog.source.size), dialog.source.image ? "" : dialog.source.path,
                           dialog.source.serial ? qsTr("serial …%1").arg(String(dialog.source.serial).slice(-6)) : ""]
                              .filter(t => t.length > 0).join(" · ")
                    font.family: Theme.mono
                    font.pixelSize: 12
                    color: Theme.text2
                    elide: Text.ElideMiddle
                }

                // What changes, in words.
                ColumnLayout {
                    Layout.fillWidth: true
                    visible: dialog.summary.length > 0
                    spacing: 4
                    Repeater {
                        model: dialog.summary
                        delegate: RowLayout {
                            id: point
                            required property var modelData
                            Layout.fillWidth: true
                            spacing: 8
                            Led {
                                Layout.alignment: Qt.AlignTop
                                Layout.topMargin: 5
                                Layout.preferredWidth: 7
                                Layout.preferredHeight: 7
                                glow: false
                                color: point.modelData.tone === "warn" ? Theme.warn : point.modelData.tone === "add" ? Theme.accent : Theme.idle
                            }
                            Text {
                                Layout.fillWidth: true
                                text: point.modelData.text
                                font.family: Theme.sans
                                font.pixelSize: 13
                                color: Theme.text
                                wrapMode: Text.Wrap
                            }
                        }
                    }
                }

                Text {
                    visible: dialog.staging
                    text: qsTr("TestDisk is making the table…")
                    font.family: Theme.sans
                    font.pixelSize: 13
                    color: Theme.text2
                }

                // TestDisk's own lines for the table it made.
                Disclosure {
                    Layout.fillWidth: true
                    visible: dialog.staged !== null && dialog.staged.lines !== undefined && dialog.staged.lines.length > 0
                    title: qsTr("TestDisk's own view")
                    note: dialog.repair ? qsTr("the boot sector screen with the repair, as TestDisk shows it") : qsTr("the new table, as TestDisk shows it")
                    open: AppSettings.expertMode
                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: lines.implicitHeight + 16
                        radius: 4
                        color: Theme.field
                        border.width: 1
                        border.color: Theme.line
                        Text {
                            id: lines
                            x: 10
                            y: 8
                            width: parent.width - 20
                            text: dialog.staged ? dialog.staged.lines.join("\n") : ""
                            font.family: Theme.mono
                            font.pixelSize: 12
                            color: Theme.text
                            wrapMode: Text.NoWrap
                            elide: Text.ElideRight
                        }
                    }
                }

                // Intel: the extended partition as small or as large as it can be.
                ColumnLayout {
                    Layout.fillWidth: true
                    visible: dialog.staged !== null && dialog.staged.extended !== undefined && dialog.staged.extended.can_choose
                    spacing: 6
                    Heading { text: qsTr("Extended partition") }
                    Body {
                        text: qsTr("The logical partitions sit in an extended partition, which TestDisk makes for them. It can end with the last of them, or take all the free space after it.")
                    }
                    SChoice {
                        options: [{ value: "min", label: qsTr("As small as it can be") }, { value: "max", label: qsTr("As large as it can be") }]
                        value: dialog.maxExtended ? "max" : "min"
                        enabled: !dialog.staging && !dialog.writing
                        onPicked: v => {
                            dialog.maxExtended = v === "max"
                            dialog.stage()
                        }
                    }
                }

                // The bytes.
                Disclosure {
                    Layout.fillWidth: true
                    visible: dialog.staged !== null && !dialog.nothing
                    title: qsTr("The bytes that change")
                    note: qsTr("in %n sectors of the drive", "", dialog.sectors)
                    open: AppSettings.expertMode
                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: hex.implicitHeight + 16
                        radius: 4
                        color: Theme.field
                        border.width: 1
                        border.color: Theme.line
                        clip: true
                        ColumnLayout {
                            id: hex
                            x: 10
                            y: 8
                            width: parent.width - 20
                            spacing: 2
                            Repeater {
                                model: dialog.rows.rows
                                delegate: ColumnLayout {
                                    id: hexRow
                                    required property var modelData
                                    required property int index
                                    Layout.fillWidth: true
                                    Layout.topMargin: index > 0 ? 4 : 0
                                    spacing: 0
                                    Text {
                                        textFormat: Text.StyledText
                                        text: "<font color=\"" + Theme.text3 + "\">"
                                              + dialog.rowHead(Theme.grouped(hexRow.modelData.offset), qsTr("now")).replace(/ /g, "&nbsp;") + "</font>"
                                              + dialog.hexLine(hexRow.modelData.old, hexRow.modelData.differs, Theme.text)
                                        font.family: Theme.mono
                                        font.pixelSize: 12
                                        color: Theme.text2
                                    }
                                    Text {
                                        textFormat: Text.StyledText
                                        text: "<font color=\"" + Theme.text3 + "\">"
                                              + dialog.rowHead("", qsTr("new")).replace(/ /g, "&nbsp;") + "</font>"
                                              + dialog.hexLine(hexRow.modelData.new, hexRow.modelData.differs, Theme.accentText)
                                        font.family: Theme.mono
                                        font.pixelSize: 12
                                        color: Theme.text2
                                    }
                                }
                            }
                            Text {
                                visible: dialog.rows.more
                                text: qsTr("…and more. Every byte is in the backup.")
                                font.family: Theme.sans
                                font.pixelSize: 12
                                color: Theme.text3
                            }
                        }
                    }
                    Body {
                        font.pixelSize: 12
                        text: qsTr("Offsets are in bytes from the start of the drive; the bytes that change are in bold.")
                    }
                }

                Callout {
                    Layout.fillWidth: true
                    visible: dialog.nothing
                    tone: "info"
                    title: dialog.repair ? qsTr("The drive already holds this") : qsTr("The drive already holds this table")
                    text: qsTr("Writing it would change nothing, so there's nothing to write.")
                }

                // Where the backup goes.
                RowLayout {
                    Layout.fillWidth: true
                    visible: dialog.staged !== null && !dialog.nothing && !dialog.ewfImage
                    spacing: 10
                    Body {
                        Layout.fillWidth: false
                        text: qsTr("Backup before writing:")
                        wrapMode: Text.NoWrap
                    }
                    Body {
                        id: backupLine
                        text: Engine.backupFolder()
                        font.family: Theme.mono
                        font.pixelSize: 12
                        elide: Text.ElideMiddle
                        wrapMode: Text.NoWrap
                        HoverHandler { id: backupHover }
                        ToolTip.visible: backupHover.hovered && backupLine.truncated
                        ToolTip.delay: 500
                        ToolTip.text: Engine.backupFolder()
                    }
                }

                Callout {
                    Layout.fillWidth: true
                    visible: dialog.needsAdmin && !dialog.reviewOnly && dialog.staged !== null && !dialog.nothing
                    tone: "warn"
                    title: qsTr("Writing to a drive needs admin access")
                    text: qsTr("Salvor is running without it, so it can only read disk images. Allow it, then write: nothing reaches the drive until you press Write.")
                    SButton {
                        text: Engine.elevating ? qsTr("Asking for your permission…") : qsTr("Allow Salvor to read drives")
                        enabled: Engine.canElevate && !Engine.elevating
                        onClicked: Engine.grantAdmin()
                    }
                }

                Callout {
                    Layout.fillWidth: true
                    visible: dialog.problem !== null
                    announced: true
                    tone: "warn"
                    title: dialog.problem === null ? ""
                        : dialog.problem.code === "in_use" ? qsTr("Something is using this drive")
                        : dialog.problem.code === "system_disk" ? qsTr("Windows is running from this drive")
                        : dialog.problem.code === "ewf_image" ? qsTr("Salvor only reads E01 images")
                        : dialog.problem.code === "drive_changed" ? (dialog.repair ? qsTr("The drive changed since the repair was prepared") : qsTr("The drive changed since the search"))
                        : dialog.problem.code === "write_failed" || dialog.problem.code === "verify_failed" || dialog.problem.code === "worker_failed"
                        ? qsTr("The write didn't finish") : qsTr("Nothing was written")
                    text: dialog.problem === null ? ""
                        : dialog.problem.code === "in_use"
                        ? qsTr("A partition on it is open in another program, or mounted. Close what uses it (on Linux, unmount its partitions in your file manager; on Windows, close the files and windows open on its drive letters), then press Write again. Nothing was written. (%1)").arg(dialog.problem.message)
                        : dialog.problem.code === "drive_changed" && dialog.repair
                        ? qsTr("The sectors no longer hold what TestDisk read, so nothing was written. Read the drive again, then prepare the repair again. (%1)").arg(dialog.problem.message)
                        : dialog.problem.code === "drive_changed"
                        ? qsTr("The sectors no longer hold what TestDisk read, so nothing was written. Read the drive again, then search again. (%1)").arg(dialog.problem.message)
                        : (dialog.problem.code === "write_failed" || dialog.problem.code === "verify_failed") && dialog.repair
                        ? qsTr("Part of the repair may have reached the drive, so Salvor is reading it again. The backup was saved first: Undo in Activity puts back what the drive held. (%1)").arg(dialog.problem.message)
                        : dialog.problem.code === "write_failed" || dialog.problem.code === "verify_failed"
                        ? qsTr("Part of the table may have reached the drive, so Salvor is reading it again. The backup was saved first: Undo in Activity puts back what the drive held. (%1)").arg(dialog.problem.message)
                        : dialog.problem.message
                    SButton {
                        visible: dialog.problem !== null && dialog.problem.code !== "drive_changed" && dialog.problem.code !== "system_disk"
                                 && dialog.problem.code !== "ewf_image" && !dialog.partway
                        text: qsTr("Try again")
                        enabled: !dialog.staging && !dialog.writing
                        onClicked: dialog.stage()
                    }
                    SButton {
                        visible: dialog.problem !== null && dialog.problem.code === "drive_changed"
                        text: qsTr("Read the drive again")
                        onClicked: {
                            dialog.readAgain(dialog.path)
                            dialog.close()
                        }
                    }
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 10
            Item { Layout.fillWidth: true }
            SButton {
                id: cancelButton
                text: dialog.reviewOnly ? qsTr("Close") : qsTr("Cancel")
                enabled: !dialog.writing
                onClicked: dialog.close()
            }
            SButton {
                id: writeButton
                visible: !dialog.reviewOnly
                kind: "danger"
                text: dialog.writeText.length > 0 ? dialog.writeText : qsTr("Write partition table")
                busy: dialog.writing
                enabled: dialog.canWrite
                Accessible.description: qsTr("Writes to the drive")
                onClicked: dialog.write()
            }
        }
    }
}
