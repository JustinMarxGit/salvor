pragma ComponentBehavior: Bound
// Review changes: what writing the partition table does, before anything reaches the
// drive. TestDisk makes the table on a staging disk (stage_partitions); this shows its
// lines, what changes, the bytes before and after, and where the backup goes. Only the
// red Write here writes (commit), and only after the backup is saved.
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
    // What changes, in words, from the tab: ["PHOTOS is added", ...].
    property var summary: []
    property bool maxExtended: false
    property var staged: null
    property bool staging: false
    property bool writing: false
    property var problem: null
    // Written: commit's reply, and what was staged.
    signal written(var result, var staged)

    function show(drivePath, driveSource, tableType, list, words) {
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
    function stage() {
        staging = true
        staged = null
        problem = null
        const at = path
        Engine.call("stage_partitions", { path: at, table: table, partitions: partitions, max_extended: maxExtended }, (result, error) => {
            if (at !== dialog.path)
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
        Engine.writeChanges({ path: path, changes: staged.changes, size: source.size }, qsTr("the partition table"), (result, error) => {
            dialog.writing = false
            if (error.code) {
                dialog.problem = error
                return
            }
            dialog.close()
            dialog.written(result, done)
        })
    }

    readonly property bool needsAdmin: source !== null && !source.image && !Engine.admin
    readonly property var rows: staged ? P.changedRows(staged.changes, 12) : ({ rows: [], more: false })
    readonly property int sectors: staged && source ? P.sectorCount(staged.changes, source.sector_size) : 0
    readonly property bool nothing: staged !== null && staged.changes.length === 0

    function hexLine(bytes, differs, mark) {
        return bytes.map((b, k) => differs[k] ? "<b><font color=\"" + mark + "\">" + b + "</font></b>" : b).join(" ")
    }

    modal: true
    focus: true
    // Sized and placed in the window, not the tab that opens it.
    parent: Overlay.overlay
    anchors.centerIn: Overlay.overlay
    width: Math.min(760, (parent ? parent.width : 820) - 60)
    height: Math.min(implicitHeight, (parent ? parent.height : 800) - 60)
    padding: 22
    closePolicy: writing ? Popup.NoAutoClose : Popup.CloseOnEscape
    Overlay.modal: Rectangle { color: Theme.dark ? "#A0000000" : "#591F1E1B" }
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

    contentItem: ColumnLayout {
        spacing: 14

        RowLayout {
            Layout.fillWidth: true
            spacing: 10
            Text {
                text: qsTr("Write this partition table?")
                font.family: Theme.sans
                font.pixelSize: 18
                font.weight: Font.DemiBold
                color: Theme.text
                Accessible.role: Accessible.Heading
            }
            Tag { text: "TestDisk · Write" }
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

                Body {
                    text: qsTr("Salvor writes the table below to %1. First it saves the sectors as they are now, so Undo in Activity can put them back.")
                        .arg(dialog.source ? Theme.sourceName(dialog.source) : dialog.path)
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
                            required property string modelData
                            Layout.fillWidth: true
                            spacing: 8
                            Rectangle {
                                Layout.alignment: Qt.AlignTop
                                Layout.topMargin: 7
                                implicitWidth: 5
                                implicitHeight: 5
                                radius: 2.5
                                color: Theme.text2
                            }
                            Text {
                                Layout.fillWidth: true
                                text: point.modelData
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
                ColumnLayout {
                    Layout.fillWidth: true
                    visible: dialog.staged !== null && dialog.staged.lines.length > 0
                    spacing: 6
                    Heading { text: qsTr("The new table, as TestDisk shows it") }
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
                    visible: dialog.staged !== null && dialog.staged.extended.can_choose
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
                ColumnLayout {
                    Layout.fillWidth: true
                    visible: dialog.staged !== null && !dialog.nothing
                    spacing: 6
                    Heading {
                        text: dialog.sectors === 1 ? qsTr("1 sector changes")
                                                   : qsTr("%1 sectors change").arg(dialog.sectors)
                    }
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
                                        text: "<font color=\"" + Theme.text3 + "\">" + Theme.grouped(hexRow.modelData.offset).padStart(15, " ").replace(/ /g, "&nbsp;")
                                              + "&nbsp;&nbsp;" + qsTr("now") + "&nbsp;</font>"
                                              + dialog.hexLine(hexRow.modelData.old, hexRow.modelData.differs, Theme.text)
                                        font.family: Theme.mono
                                        font.pixelSize: 12
                                        color: Theme.text2
                                    }
                                    Text {
                                        textFormat: Text.StyledText
                                        text: "<font color=\"" + Theme.text3 + "\">" + "&nbsp;".repeat(17) + qsTr("new") + "&nbsp;</font>"
                                              + dialog.hexLine(hexRow.modelData.new, hexRow.modelData.differs, Theme.accent)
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
                        text: qsTr("Offsets are in bytes from the start of the drive; the bytes that change are marked.")
                    }
                }

                Callout {
                    Layout.fillWidth: true
                    visible: dialog.nothing
                    tone: "info"
                    title: qsTr("The drive already holds this table")
                    text: qsTr("Writing it would change nothing, so there's nothing to write.")
                }

                // Where the backup goes.
                RowLayout {
                    Layout.fillWidth: true
                    visible: dialog.staged !== null && !dialog.nothing
                    spacing: 10
                    Body {
                        text: qsTr("Backup before writing: %1").arg(Engine.backupFolder())
                        elide: Text.ElideMiddle
                        wrapMode: Text.NoWrap
                    }
                }

                Callout {
                    Layout.fillWidth: true
                    visible: dialog.needsAdmin && dialog.staged !== null && !dialog.nothing
                    tone: "warn"
                    title: qsTr("Writing to a drive needs admin access")
                    text: qsTr("Salvor reads this drive through its images-only engine. Allow it to use drives, then write.")
                    SButton {
                        text: Engine.elevating ? qsTr("Asking for your permission…") : qsTr("Allow Salvor to use drives")
                        enabled: Engine.canElevate && !Engine.elevating
                        onClicked: Engine.grantAdmin()
                    }
                }

                Callout {
                    Layout.fillWidth: true
                    visible: dialog.problem !== null
                    tone: "warn"
                    title: dialog.problem === null ? ""
                        : dialog.problem.code === "in_use" ? qsTr("Something is using this drive")
                        : dialog.problem.code === "drive_changed" ? qsTr("The drive changed since the search")
                        : dialog.problem.code === "write_failed" || dialog.problem.code === "verify_failed" || dialog.problem.code === "worker_failed"
                        ? qsTr("The write didn't finish") : qsTr("Nothing was written")
                    text: dialog.problem === null ? ""
                        : dialog.problem.code === "in_use"
                        ? qsTr("Unmount its partitions (or close what has them open), then write again. %1").arg(dialog.problem.message)
                        : dialog.problem.code === "drive_changed"
                        ? qsTr("The sectors no longer hold what TestDisk read, so nothing was written. Search again. %1").arg(dialog.problem.message)
                        : dialog.problem.message
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 10
            Item { Layout.fillWidth: true }
            SButton {
                text: qsTr("Cancel")
                enabled: !dialog.writing
                onClicked: dialog.close()
            }
            SButton {
                kind: "danger"
                text: qsTr("Write partition table")
                busy: dialog.writing
                enabled: dialog.staged !== null && !dialog.nothing && !dialog.staging && !dialog.writing && !dialog.needsAdmin
                Accessible.description: qsTr("Writes to the drive")
                onClicked: dialog.write()
            }
        }
    }
}
