pragma ComponentBehavior: Bound
// Help → Command-line tools: TestDisk's, PhotoRec's and fidentify's own command lines,
// built into salvor-engine (salvor-engine testdisk …, photorec …, fidentify …). Says
// what to type to start them on this copy, with examples that were tried as written,
// and that changes made with them skip Salvor's review, backup and Undo.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Salvor

Popup {
    id: dialog
    readonly property bool windows: Desktop.platform === "windows"
    readonly property string start: Engine.commandLine
    // On Linux the examples that read a drive start with sudo, so they run as copied.
    readonly property string admin: windows ? start : "sudo " + start
    readonly property string drive: windows ? "\\\\.\\PhysicalDrive1" : "/dev/sdb"
    // What had focus before, to go back to when it closes (WCAG 2.4.3).
    property Item opener: null
    property bool keys: false

    // from: what to give focus back to (default: what has it now); keyboard: opened
    // from the keyboard, so Close shows its focus ring at once.
    function show(from, keyboard) {
        opener = from || (parent ? parent.Window.activeFocusItem : null)
        keys = keyboard === true
        flick.contentY = 0
        open()
    }
    // Scrolled just far enough to show an item that has keyboard focus.
    function reveal(item) {
        const top = item.mapToItem(flick.contentItem, 0, 0).y
        const bottom = top + item.height
        const end = Math.max(0, flick.contentHeight - flick.height)
        if (top - 16 < flick.contentY)
            flick.contentY = Math.max(0, top - 16)
        else if (bottom + 16 > flick.contentY + flick.height)
            flick.contentY = Math.min(end, bottom + 16 - flick.height)
    }

    modal: true
    focus: true
    anchors.centerIn: Overlay.overlay
    margins: 16
    width: Math.min(680, (parent ? parent.width : 720) - 60)
    height: Math.min(implicitHeight, (parent ? parent.height : 760) - 60)
    padding: 0
    closePolicy: Popup.CloseOnEscape
    Overlay.modal: Rectangle { color: Theme.scrim }
    onOpened: closeButton.forceActiveFocus(keys ? Qt.TabFocusReason : Qt.OtherFocusReason)
    onClosed: {
        if (opener && opener.visible)
            opener.forceActiveFocus(keys || closeButton.visualFocus ? Qt.TabFocusReason : Qt.OtherFocusReason)
        opener = null
    }
    background: Rectangle {
        radius: 6
        color: Theme.surface
        border.width: 1
        border.color: Theme.frameLine
    }

    FontMetrics {
        id: mono
        font.family: Theme.mono
        font.pixelSize: 12
    }

    // Words of a command, laid out one by one so a line breaks only where the command
    // has a space (Qt would also break after a slash: "testdisk /" and "list").
    // With marks, DRIVE and FOLDER at the start of a word, the words to replace, are
    // drawn in the accent colour (only in the examples' own words, which are fixed).
    component Words: Flow {
        id: flow
        property string text: ""
        property color color: Theme.text
        property bool marks: false
        readonly property var list: text.length > 0 ? text.split(" ") : []
        Repeater {
            model: flow.list
            Text {
                required property string modelData
                required property int index
                // Each word carries the space after it: Flow's spacing would also open
                // a gap between lines.
                width: Math.min(implicitWidth + (index < flow.list.length - 1 ? mono.advanceWidth(" ") : 0), flow.width)
                text: flow.marks ? modelData.replace(/^(DRIVE|FOLDER)(?=\/|$)/, "<font color=\"" + Theme.accentText + "\">$1</font>")
                                 : modelData
                textFormat: flow.marks ? Text.StyledText : Text.PlainText
                wrapMode: Text.WrapAnywhere
                font: mono.font
                color: flow.color
                Accessible.ignored: true
            }
        }
    }

    // A command in a box with its own Copy button: the start every command shares
    // dimmed on its own line, then what this one adds, so the part that differs stands
    // out. Copy gives it whole, on one line.
    component Command: RowLayout {
        id: row
        property string lead: ""
        property string args: ""
        readonly property string command: lead.length > 0 && args.length > 0 ? lead + " " + args : lead + args
        readonly property bool hasDrive: /(^| )DRIVE( |$)/.test(args)
        readonly property bool hasFolder: /(^| )FOLDER( |\/|$)/.test(args)
        property string copyName: qsTr("Copy the command")
        // Brought into view when its Copy button gets focus from the keyboard: the
        // example with its label, not just the box.
        property Item revealItem: row
        Layout.fillWidth: true
        spacing: 8
        Rectangle {
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignTop
            implicitHeight: words.implicitHeight + 14
            radius: 4
            color: Theme.field
            border.width: 1
            border.color: Theme.boxLine
            Accessible.role: Accessible.StaticText
            Accessible.name: row.command
            Accessible.description: row.hasDrive && row.hasFolder ? qsTr("Put your own drive and folder in place of DRIVE and FOLDER")
                                    : row.hasDrive ? qsTr("Put your own drive or image file in place of DRIVE")
                                    : row.hasFolder ? qsTr("Put your own folder in place of FOLDER") : ""
            Column {
                id: words
                x: 7
                y: 7
                width: parent.width - 14
                spacing: 2
                Words {
                    width: parent.width
                    text: row.lead
                    color: row.args.length > 0 ? Theme.text3 : Theme.text
                }
                Words {
                    visible: row.args.length > 0
                    x: row.lead.length > 0 ? mono.advanceWidth("  ") : 0
                    width: parent.width - x
                    text: row.args
                    marks: true
                }
            }
        }
        SButton {
            id: copy
            Layout.alignment: Qt.AlignTop
            property bool copied: false
            // As wide as its longer label, so "Copied" doesn't squeeze the command.
            implicitWidth: Math.max(labels.advanceWidth(qsTr("Copy")), labels.advanceWidth(qsTr("Copied")))
                           + leftPadding + rightPadding
            text: copied ? qsTr("Copied") : qsTr("Copy")
            Accessible.name: row.copyName
            // Only for the keyboard: a click shouldn't move the button under the pointer.
            onActiveFocusChanged: if (activeFocus && (focusReason === Qt.TabFocusReason || focusReason === Qt.BacktabFocusReason))
                                      dialog.reveal(row.revealItem)
            onClicked: {
                Desktop.copyText(row.command)
                copied = true
                Accessible.announce(qsTr("Copied"))
                again.restart()
            }
            FontMetrics {
                id: labels
                font: copy.font
            }
            Timer {
                id: again
                interval: 1600
                onTriggered: copy.copied = false
            }
        }
    }

    component Example: ColumnLayout {
        id: example
        required property string label
        required property string args
        property bool readsDrive: true
        Layout.fillWidth: true
        spacing: 5
        Text {
            Layout.fillWidth: true
            text: example.label
            font.family: Theme.sans
            font.pixelSize: 13
            color: Theme.text
            wrapMode: Text.Wrap
        }
        Command {
            lead: example.readsDrive ? dialog.admin : dialog.start
            args: example.args
            copyName: qsTr("Copy: %1").arg(example.label)
            revealItem: example
        }
    }

    contentItem: ColumnLayout {
        spacing: 0
        Accessible.role: Accessible.Dialog
        Accessible.name: qsTr("Command-line tools")
        // The page scrolls by keyboard too (WCAG 2.1.1): keys the focused button leaves
        // alone come here.
        Keys.onPressed: event => {
            dialog.keys = true
            const end = Math.max(0, flick.contentHeight - flick.height)
            if (event.key === Qt.Key_Down)
                flick.contentY = Math.min(end, flick.contentY + 40)
            else if (event.key === Qt.Key_Up)
                flick.contentY = Math.max(0, flick.contentY - 40)
            else if (event.key === Qt.Key_PageDown)
                flick.contentY = Math.min(end, flick.contentY + flick.height - 40)
            else if (event.key === Qt.Key_PageUp)
                flick.contentY = Math.max(0, flick.contentY - flick.height + 40)
            else if (event.key === Qt.Key_Home)
                flick.contentY = 0
            else if (event.key === Qt.Key_End)
                flick.contentY = end
            else
                return
            event.accepted = true
        }

        Flickable {
            id: flick
            Layout.fillWidth: true
            Layout.fillHeight: true
            implicitHeight: body.implicitHeight + 44
            contentHeight: body.implicitHeight + 44
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar {
                policy: flick.contentHeight > flick.height ? ScrollBar.AlwaysOn : ScrollBar.AsNeeded
                topPadding: 6
                bottomPadding: 6
                rightPadding: 2
            }

            ColumnLayout {
                id: body
                x: 22
                y: 22
                width: flick.width - 44
                spacing: 12

                Text {
                    text: qsTr("Command-line tools")
                    font.family: Theme.sans
                    font.pixelSize: 18
                    font.weight: Font.DemiBold
                    color: Theme.text
                    Accessible.role: Accessible.Heading
                }
                Text {
                    Layout.fillWidth: true
                    text: qsTr("Salvor includes the command lines of TestDisk, PhotoRec and fidentify, for scripts and for people who know them. They take the original programs' options, without their text screens: with /cmd you give every step at once.")
                    font.family: Theme.sans
                    font.pixelSize: 13
                    color: Theme.text2
                    wrapMode: Text.Wrap
                }
                Callout {
                    Layout.fillWidth: true
                    Layout.topMargin: 2
                    tone: "warn"
                    title: qsTr("Changes made with these commands skip Salvor's safety steps")
                    text: qsTr("TestDisk's commands can change the drive: write a partition table, delete one, or repair a boot sector. Salvor doesn't show the change first, keep a backup of what it replaces, or offer Undo. To change a drive, use the Partitions and Repair tabs.")
                }

                SectionLabel {
                    Layout.topMargin: 6
                    text: qsTr("Start command")
                }
                Command {
                    lead: dialog.start
                    copyName: qsTr("Copy the start command")
                }
                Text {
                    Layout.fillWidth: true
                    text: qsTr("Follow it with testdisk, photorec or fidentify and their options.") + " "
                          + (dialog.windows
                             ? qsTr("Reading a drive, not just an image file, needs admin rights: open Command Prompt as administrator.")
                               + (dialog.start.startsWith("\"") ? " " + qsTr("In PowerShell, type & and a space before the command.") : "")
                             : qsTr("Reading a drive, not just an image file, needs admin rights, so the examples that read one start with sudo."))
                          + (Engine.commandLineMoves
                             ? " " + qsTr("The path names this version's folder, so it changes when Salvor updates: look here again after an update.")
                             : "")
                    font.family: Theme.sans
                    font.pixelSize: 13
                    color: Theme.text2
                    wrapMode: Text.Wrap
                }

                SectionLabel {
                    Layout.topMargin: 6
                    text: qsTr("Examples")
                }
                Text {
                    Layout.fillWidth: true
                    text: qsTr("Put your own drive or image file in place of DRIVE (a drive is named like %1), and a folder in place of FOLDER. Logs are written in the folder you run them from.").arg(dialog.drive)
                    font.family: Theme.sans
                    font.pixelSize: 13
                    color: Theme.text2
                    wrapMode: Text.Wrap
                }
                Example {
                    label: qsTr("List each drive and its partitions")
                    args: "testdisk /list"
                }
                Example {
                    label: qsTr("Look for lost partitions and write what's found to testdisk.log, changing nothing")
                    args: "testdisk /log /cmd DRIVE analyze,search"
                }
                Example {
                    label: qsTr("Recover every kind of file PhotoRec knows into FOLDER, which must already exist")
                    args: "photorec /log /d FOLDER/recup /cmd DRIVE fileopt,everything,enable,search"
                }
                Example {
                    label: qsTr("Check that the recovered files are whole")
                    args: "fidentify --check FOLDER"
                    readsDrive: false
                }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            implicitHeight: 1
            color: Theme.line
        }
        RowLayout {
            Layout.fillWidth: true
            Layout.margins: 14
            Layout.leftMargin: 22
            Layout.rightMargin: 22
            spacing: 10
            SButton {
                kind: "link"
                text: qsTr("TestDisk's guide to scripted runs")
                Accessible.description: qsTr("Opens cgsecurity.org in your browser")
                onClicked: Qt.openUrlExternally("https://www.cgsecurity.org/testdisk_doc/scripted_run.html")
            }
            Item { Layout.fillWidth: true }
            SButton {
                id: closeButton
                text: qsTr("Close")
                onClicked: dialog.close()
            }
        }
    }
}
