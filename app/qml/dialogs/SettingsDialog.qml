pragma ComponentBehavior: Bound
// Settings holds defaults only; a drive's own values live on that drive's tabs.
// One category per tab-like area, in the order of the plan.
import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import Salvor

Popup {
    id: dialog
    property string category: "general"
    function show(name) {
        if (name)
            category = name
        open()
    }
    LicencesDialog { id: licencesDialog }
    // Screenshot aid (SALVOR_DEV_PANEL=settings:about:licences[:<name>]): the licences.
    function showLicences(name) {
        licencesDialog.show()
        licencesDialog.pick(Licences.entries.findIndex(e => e.name === name), false)
    }
    // Screenshot aid (SALVOR_DEV_PANEL=settings:deep-scan:pick): the folder picker.
    function pickSaveFolder() {
        saveFolderDialog.open()
    }

    modal: true
    focus: true
    // Opened for Safety (from Review or Undo, in read-only mode): straight to the switch.
    onOpened: if (category === "safety") readOnlyBox.forceActiveFocus(Qt.TabFocusReason)
    anchors.centerIn: Overlay.overlay
    width: Math.min(860, (parent ? parent.width : 900) - 80)
    height: Math.min(600, (parent ? parent.height : 640) - 60)
    padding: 0
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    Overlay.modal: Rectangle { color: Theme.scrim }
    background: Rectangle {
        radius: 6
        color: Theme.surface
        border.width: 1
        border.color: Theme.frameLine
    }

    readonly property var categories: [
        { id: "general", title: qsTr("General") },
        { id: "safety", title: qsTr("Safety") },
        { id: "partition-search", title: qsTr("Partition search") },
        { id: "deep-scan", title: qsTr("Deep scan") },
        { id: "logging", title: qsTr("Logging") },
        { id: "updates", title: qsTr("Updates") },
        { id: "about", title: qsTr("About") }
    ]
    readonly property int index: Math.max(0, categories.findIndex(c => c.id === category))

    // ---- building blocks --------------------------------------------------------------
    component Heading: Text {
        Layout.fillWidth: true
        font.family: Theme.sans
        font.pixelSize: 15
        font.weight: Font.DemiBold
        color: Theme.text
        wrapMode: Text.Wrap
        Accessible.role: Accessible.Heading
    }
    // Asked before going back to an older version, or trying one that failed here before.
    component AskFirst: Callout {
        id: ask
        property var what: null
        signal go()
        signal keep()
        tone: "warn"
        announced: true
        title: !what ? ""
            : what.older ? qsTr("Go back to Salvor %1?").arg(what.version)
            : qsTr("Try Salvor %1 again?").arg(what.version)
        text: !what ? ""
            : what.older ? qsTr("It's older than this copy, so anything added since won't be there. Your settings stay. Afterwards Salvor won't put up its update banner for %1, the version you're leaving, though it stays in this list; newer versions are offered as usual.").arg(Updater.installedVersion)
            : qsTr("It didn't start properly here last time, so Salvor went back to this version. If it fails again, Salvor goes back again.")
        onVisibleChanged: if (visible) Qt.callLater(() => askGo.forceActiveFocus(Qt.TabFocusReason))
        SButton {
            id: askGo
            text: !ask.what ? "" : (ask.what.older ? qsTr("Go back to %1") : qsTr("Try %1 again")).arg(ask.what.version)
            onClicked: ask.go()
        }
        SButton {
            kind: "quiet"
            text: qsTr("Keep this version")
            onClicked: ask.keep()
        }
    }
    component SubHeading: Text {
        Layout.fillWidth: true
        font.family: Theme.sans
        font.pixelSize: 13
        font.weight: Font.DemiBold
        color: Theme.text
        wrapMode: Text.Wrap
        Accessible.role: Accessible.Heading
    }
    component Body: Text {
        Layout.fillWidth: true
        Layout.maximumWidth: 560
        font.family: Theme.sans
        font.pixelSize: 13
        color: Theme.text2
        wrapMode: Text.Wrap
    }
    component Mono: TextEdit {
        Layout.fillWidth: true
        readOnly: true
        selectByMouse: true
        font.family: Theme.mono
        font.pixelSize: 12
        color: Theme.text
        selectionColor: Theme.accent
        selectedTextColor: "#FFFFFF"
        // Paths wrap after a / where they can, not in the middle of a name.
        wrapMode: TextEdit.WrapAtWordBoundaryOrAnywhere
    }
    // What's planned for this category but not built yet.
    component Planned: ColumnLayout {
        id: planned
        property string place: ""
        property string milestone: ""
        property string summary: ""
        readonly property var features: place.length > 0 ? SearchIndex.inPlace(place).filter(f => !f.available) : []
        Layout.fillWidth: true
        spacing: 8
        Callout {
            Layout.fillWidth: true
            tone: "info"
            title: planned.milestone.length > 0 ? qsTr("Coming with milestone %1").arg(planned.milestone) : qsTr("Coming later")
            text: planned.summary
        }
        Repeater {
            model: planned.features
            delegate: RowLayout {
                id: plannedRow
                required property var modelData
                Layout.fillWidth: true
                spacing: 10
                Text {
                    Layout.fillWidth: true
                    text: plannedRow.modelData.title
                    font.family: Theme.sans
                    font.pixelSize: 13
                    color: Theme.text2
                    elide: Text.ElideRight
                }
                Tag {
                    visible: plannedRow.modelData.writes
                    text: qsTr("Writes")
                    ink: Theme.danger
                }
                Tag { text: plannedRow.modelData.milestone }
            }
        }
    }

    contentItem: RowLayout {
        spacing: 0

        // ---- categories -----------------------------------------------------------------
        Rectangle {
            Layout.fillHeight: true
            Layout.preferredWidth: 200
            color: Theme.panel
            topLeftRadius: 6
            bottomLeftRadius: 6

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 12
                anchors.topMargin: 18
                spacing: 2

                SectionLabel {
                    Layout.leftMargin: 8
                    Layout.bottomMargin: 6
                    text: qsTr("Settings")
                }
                Repeater {
                    model: dialog.categories
                    delegate: AbstractButton {
                        id: categoryButton
                        HandCursor {}
                        required property var modelData
                        required property int index
                        readonly property bool current: dialog.index === index
                        Layout.fillWidth: true
                        hoverEnabled: true
                        padding: 8
                        leftPadding: 12
                        Accessible.role: Accessible.PageTab
                        Accessible.name: modelData.title
                        Accessible.selected: current
                        onClicked: dialog.category = modelData.id
                        contentItem: Text {
                            text: categoryButton.modelData.title
                            font.family: Theme.sans
                            font.pixelSize: 14
                            font.weight: categoryButton.current ? Font.DemiBold : Font.Normal
                            color: Theme.text
                        }
                        background: Rectangle {
                            radius: 4
                            color: categoryButton.current ? Theme.selected : (categoryButton.hovered ? Theme.panelHover : "transparent")
                            border.width: categoryButton.visualFocus ? 2 : 0
                            border.color: Theme.focus
                            Rectangle {
                                visible: categoryButton.current
                                width: 3
                                height: parent.height
                                radius: 1
                                color: Theme.accent
                            }
                        }
                    }
                }
                Item { Layout.fillHeight: true }
                Text {
                    Layout.fillWidth: true
                    Layout.leftMargin: 8
                    text: qsTr("Settings are defaults. A drive's own values are set on that drive's tabs.")
                    font.family: Theme.sans
                    font.pixelSize: 12
                    color: Theme.text3
                    wrapMode: Text.Wrap
                }
            }
        }
        Rectangle {
            Layout.fillHeight: true
            implicitWidth: 1
            color: Theme.line
        }

        // ---- the chosen category ------------------------------------------------------------
        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            RowLayout {
                Layout.fillWidth: true
                Layout.leftMargin: 28
                Layout.rightMargin: 12
                Layout.topMargin: 12
                Text {
                    Layout.fillWidth: true
                    text: dialog.categories[dialog.index].title
                    font.family: Theme.sans
                    font.pixelSize: 20
                    font.weight: Font.DemiBold
                    color: Theme.text
                    Accessible.role: Accessible.Heading
                }
                AbstractButton {
                    id: closeButton
                    HandCursor {}
                    implicitWidth: 34
                    implicitHeight: 34
                    hoverEnabled: true
                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("Close settings")
                    onClicked: dialog.close()
                    contentItem: Item {
                        Glyph {
                            anchors.centerIn: parent
                            name: "close"
                            size: 14
                        }
                    }
                    background: Rectangle {
                        radius: 4
                        color: closeButton.hovered ? Theme.hover : "transparent"
                        border.width: closeButton.visualFocus ? 2 : 0
                        border.color: Theme.focus
                    }
                }
            }

            ScrollView {
                id: scroll
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.topMargin: 14
                contentWidth: availableWidth
                clip: true

                // Tabbing to a control below the fold scrolls it into view.
                function keepInView(item) {
                    let inside = item
                    while (inside && inside !== pages)
                        inside = inside.parent
                    if (!inside)
                        return
                    const flick = scroll.contentItem
                    const top = item.mapToItem(flick.contentItem, 0, 0).y
                    const bottom = top + item.height
                    if (top < flick.contentY + 12)
                        flick.contentY = Math.max(0, top - 12)
                    else if (bottom > flick.contentY + flick.height - 24)
                        flick.contentY = Math.max(0, Math.min(flick.contentHeight - flick.height, bottom - flick.height + 24))
                }
                Connections {
                    target: scroll.Window.window
                    function onActiveFocusItemChanged() {
                        if (!dialog.opened)
                            return
                        scroll.keepInView(scroll.Window.window.activeFocusItem)
                        // A control that has only just appeared isn't laid out yet: look
                        // again once the layouts have settled.
                        settleTimer.restart()
                    }
                }
                Timer {
                    id: settleTimer
                    interval: 60
                    onTriggered: if (dialog.opened && scroll.Window.window)
                        scroll.keepInView(scroll.Window.window.activeFocusItem)
                }

                StackLayout {
                    id: pages
                    x: 28
                    width: scroll.availableWidth - 56
                    currentIndex: dialog.index

                    // General
                    ColumnLayout {
                        spacing: 8
                        Heading { text: qsTr("Theme") }
                        SChoice {
                            id: themeChoice
                            Accessible.name: qsTr("Theme")
                            options: [
                                { value: "system", label: qsTr("Follow the system") },
                                { value: "light", label: qsTr("Light") },
                                { value: "dark", label: qsTr("Dark") }
                            ]
                            value: AppSettings.theme
                            onPicked: value => AppSettings.theme = value
                        }
                        RowLayout {
                            Layout.topMargin: 18
                            spacing: 8
                            Heading {
                                Layout.fillWidth: false
                                text: qsTr("Language")
                            }
                            // The way back for someone who can't read the language chosen.
                            Text {
                                visible: Languages.current !== "en"
                                text: "Language"
                                font.family: Theme.sans
                                font.pixelSize: 12
                                color: Theme.text3
                                Accessible.ignored: true
                            }
                        }
                        SSelect {
                            Layout.preferredWidth: Math.max(themeChoice.width, 200)
                            topPadding: 7
                            bottomPadding: 7
                            // Up and Down would change the whole window's language at each press.
                            arrows: false
                            label: qsTr("Language")
                            options: Languages.options
                            value: AppSettings.language
                            onPicked: value => {
                                AppSettings.language = value
                                Languages.use(value)
                            }
                            Accessible.description: (untranslated.visible ? untranslated.text + " " : "")
                                                    + (testdiskWords.visible ? testdiskWords.text : "")
                        }
                        Body {
                            id: untranslated
                            visible: AppSettings.language === "" && !Languages.systemCovered
                            text: qsTr("This computer is set to %1, which Salvor isn't translated into yet, so it's in English.").arg(Languages.systemName)
                        }
                        Body {
                            id: testdiskWords
                            visible: Languages.current !== "en"
                            text: qsTr("Salvor uses TestDisk and PhotoRec to do the recovery. What they say themselves, such as the questions they ask during a repair, stays in English.")
                        }
                        SButton {
                            kind: "link"
                            text: qsTr("Help translate Salvor on GitHub")
                            Accessible.description: qsTr("Opens the guide to translating Salvor in your browser")
                            onClicked: Qt.openUrlExternally("https://github.com/JustinMarxGit/salvor/blob/main/docs/translating.md")
                        }
                        Heading {
                            Layout.topMargin: 18
                            text: qsTr("When Salvor opens")
                        }
                        SChoice {
                            Accessible.name: qsTr("When Salvor opens")
                            options: [
                                { value: "guided", label: qsTr("Guided recovery") },
                                { value: "drives", label: qsTr("Show the drive list") }
                            ]
                            value: AppSettings.startScreen
                            onPicked: value => AppSettings.startScreen = value
                        }
                        Body { text: qsTr("The guided recovery takes you through getting files back a step at a time, from what happened to opening the recovered files. Salvor's logo in the title bar and Help always take you back to it.") }
                        Heading {
                            Layout.topMargin: 18
                            text: qsTr("Expert mode")
                        }
                        SCheck {
                            checked: AppSettings.expertMode
                            onToggled: AppSettings.expertMode = checked
                            text: qsTr("Show expert controls")
                            description: qsTr("TestDisk's Expert mode. Expert-only controls appear in place, tagged Expert. The same switch is in the status bar.")
                        }
                        Item { implicitHeight: 24 }
                    }

                    // Safety
                    ColumnLayout {
                        spacing: 8
                        Body {
                            text: qsTr("Salvor only reads a drive until you review a change and press a red Write button, and the sectors it replaces are saved first, so the write can be undone.")
                        }
                        Body {
                            text: qsTr("Recovered files can't be saved to the drive they come from, and Salvor keeps its own log and settings off the drives you're recovering.")
                        }
                        Heading {
                            Layout.topMargin: 18
                            text: qsTr("Read-only mode")
                        }
                        SCheck {
                            id: readOnlyBox
                            checked: AppSettings.readOnly
                            onToggled: AppSettings.readOnly = checked
                            text: qsTr("Write nothing to any drive")
                            description: qsTr("Normally the red Write and Undo buttons change a drive. With this on, Salvor refuses every write, so neither can. You can still search, choose changes and see exactly what would be written.")
                        }
                        Heading {
                            Layout.topMargin: 18
                            text: qsTr("Backups before writing")
                        }
                        Body {
                            text: qsTr("Before each write, Salvor saves the sectors it replaces in this folder on this computer, never on the drive it writes to. Undo, in Activity, puts them back.")
                        }
                        RowLayout {
                            spacing: 8
                            Mono {
                                Layout.fillWidth: true
                                text: Engine.backupFolder()
                            }
                            SButton {
                                text: qsTr("Open folder")
                                Accessible.description: qsTr("Opens the backups folder in your file manager")
                                // Made here if no write has made it yet.
                                onClicked: {
                                    backupProblem.visible = !Desktop.makeFolder(Engine.backupFolder())
                                    if (!backupProblem.visible)
                                        Desktop.openFolder(Engine.backupFolder())
                                }
                            }
                        }
                        Body {
                            id: backupProblem
                            visible: false
                            text: qsTr("Salvor couldn't make this folder. Check that this computer's drive has room and that you can write to your home folder.")
                            color: Theme.text
                        }
                        Item { implicitHeight: 24 }
                    }

                    // Partition search
                    ColumnLayout {
                        spacing: 8
                        Body { text: qsTr("Every drive's partition search starts with these. To change them for one drive, use Search options on its Partitions tab.") }
                        Body {
                            text: qsTr("TestDisk asks for these each time. Its Expert mode is in General.")
                            font.pixelSize: 12
                            color: Theme.text3
                        }
                        SCheck {
                            Layout.topMargin: 10
                            checked: AppSettings.partitionAlign
                            onToggled: AppSettings.partitionAlign = checked
                            text: qsTr("Align partitions")
                            description: qsTr("Lines partitions up the way partitioning tools make them, so their ends match what's on the drive. Turn it off for partitions made by old or unusual tools. (TestDisk's Align: to a cylinder, or to 1 MiB for a partition that starts on a MiB.)")
                        }
                        SCheck {
                            visible: AppSettings.expertMode || AppSettings.partitionDump
                            checked: AppSettings.partitionDump
                            onToggled: AppSettings.partitionDump = checked
                            text: qsTr("Copy the sectors it checks into the log")
                            tag: qsTr("Expert")
                            description: qsTr("Copies each boot sector and superblock a search checks into Salvor's log on this computer, in hex, for someone helping you to read. It changes nothing a search finds. (TestDisk's Dump.)")
                        }
                        Item { implicitHeight: 24 }
                    }

                    // Deep scan
                    ColumnLayout {
                        spacing: 8
                        Heading { text: qsTr("Saving found files") }
                        SChoice {
                            Accessible.name: qsTr("Saving found files")
                            options: [
                                { value: "ask", label: qsTr("Ask where each time") },
                                { value: "always", label: qsTr("Always save to one folder") }
                            ]
                            value: AppSettings.saveAlways && AppSettings.saveFolder.length > 0 ? "always" : "ask"
                            onPicked: value => {
                                if (value === "ask")
                                    AppSettings.saveAlways = false
                                else if (AppSettings.saveFolder.length > 0)
                                    AppSettings.saveAlways = true
                                else
                                    saveFolderDialog.open()
                            }
                        }
                        RowLayout {
                            visible: AppSettings.saveAlways && AppSettings.saveFolder.length > 0
                            spacing: 8
                            Mono {
                                Layout.fillWidth: true
                                text: AppSettings.saveFolder
                            }
                            SButton {
                                text: qsTr("Change…")
                                onClicked: saveFolderDialog.open()
                            }
                        }
                        Body {
                            text: AppSettings.saveAlways && AppSettings.saveFolder.length > 0
                                ? qsTr("Files a search found are saved in this folder without asking. Salvor still asks when it's on the drive they come from, or doesn't have room for them.")
                                : qsTr("When you save files a search found, Salvor asks where to put them, offering the folder you used last.")
                        }
                        FolderDialog {
                            id: saveFolderDialog
                            title: qsTr("Where should found files be saved?")
                            currentFolder: Desktop.fileUrl(AppSettings.saveFolder.length > 0 ? AppSettings.saveFolder : Desktop.homeFolder())
                            onAccepted: {
                                AppSettings.saveFolder = Desktop.localPath(selectedFolder)
                                AppSettings.saveAlways = true
                            }
                        }

                        Heading {
                            Layout.topMargin: 18
                            text: qsTr("Search lists")
                        }
                        Mono { text: Searches.root() }
                        Body {
                            text: qsTr("A search that lists what it finds keeps its list here, unless this is on the drive being searched; then Salvor asks for another place, and looks after that one the same way. Salvor keeps the newest search of each drive, so you can come back to its files, and removes the others: a drive's earlier searches when it's searched again, and any search after 14 days.")
                        }
                        Row {
                            spacing: 8
                            SButton {
                                text: qsTr("Open the folder")
                                onClicked: {
                                    Desktop.makeFolder(Searches.root())
                                    Desktop.openFolder(Searches.root())
                                }
                            }
                        }

                        Heading {
                            Layout.topMargin: 18
                            text: qsTr("Checks")
                        }
                        Body { text: qsTr("Every deep scan starts with these. To change them for one scan, use Checks on its Deep scan tab. The guided recovery always checks files and keeps none that fail.") }
                        SChoice {
                            Accessible.name: qsTr("Checks")
                            options: [{ value: "1", label: qsTr("Check files") },
                                      { value: "2", label: qsTr("Check, and try joining pieces (slow)") },
                                      { value: "0", label: qsTr("Don't check") }]
                            value: String(AppSettings.scanParanoid)
                            onPicked: value => AppSettings.scanParanoid = Number(value)
                        }
                        Body {
                            text: AppSettings.scanParanoid === 1 ? qsTr("Each file is checked as it's found, and files that are clearly broken are left out. PhotoRec calls this Paranoid.")
                                : AppSettings.scanParanoid === 2 ? qsTr("Also tries to put fragmented files (mostly photos) back together, a block at a time. Much slower; PhotoRec calls this brute force.")
                                : qsTr("Every file found is kept, broken or not. Faster, with more files that won't open.")
                        }
                        SCheck {
                            Layout.topMargin: 4
                            checked: AppSettings.scanKeepCorrupted
                            onToggled: AppSettings.scanKeepCorrupted = checked
                            text: qsTr("Keep partly recovered files")
                            description: qsTr("Files that fail the checks are kept too, with names starting with b. Worth it when part of a file is better than none.")
                        }
                        SCheck {
                            visible: AppSettings.expertMode || AppSettings.scanLowMemory
                            checked: AppSettings.scanLowMemory
                            onToggled: AppSettings.scanLowMemory = checked
                            text: qsTr("Use less memory")
                            tag: qsTr("Expert")
                            description: qsTr("For very large drives on a computer short of memory. Slower.")
                        }
                        Body {
                            Layout.topMargin: 6
                            font.pixelSize: 12
                            color: Theme.text3
                            text: qsTr("The file types a scan starts with are kept on the Deep scan tab: choose them there and press Keep this as your usual. It also reads and saves PhotoRec's photorec.cfg.")
                        }
                        Item { implicitHeight: 24 }
                    }

                    // Logging
                    ColumnLayout {
                        spacing: 8
                        Heading { text: qsTr("Salvor's log") }
                        Mono { text: AppSettings.logFile }
                        Body {
                            text: AppSettings.portable
                                ? qsTr("This is a portable copy, so the log and settings are kept beside Salvor.")
                                : qsTr("Kept in Salvor's own folder, never on a drive you're recovering.")
                        }
                        Row {
                            spacing: 8
                            SButton {
                                text: qsTr("Open the log")
                                onClicked: Desktop.openLog()
                            }
                            SButton {
                                text: qsTr("Open its folder")
                                onClicked: Desktop.openLogFolder()
                            }
                            SButton {
                                kind: "quiet"
                                text: qsTr("Copy the path")
                                onClicked: Desktop.copyText(AppSettings.logFile)
                            }
                        }
                        Heading {
                            Layout.topMargin: 18
                            text: qsTr("Detail")
                        }
                        SCheck {
                            checked: AppSettings.debugLog
                            onToggled: AppSettings.debugLog = checked
                            text: qsTr("Log every request to the engine and its reply")
                            description: qsTr("TestDisk's /debug. Useful when reporting a problem; the log grows quickly.")
                        }
                        Heading {
                            Layout.topMargin: 18
                            text: qsTr("TestDisk's and PhotoRec's own logs")
                        }
                        Body {
                            text: qsTr("TestDisk and PhotoRec keep logs of their own, as they do without Salvor: what they found and did, in their words. They're never written to a drive you're recovering.")
                        }
                        SChoice {
                            Accessible.name: qsTr("TestDisk's and PhotoRec's own logs")
                            options: [
                                { value: "append", label: qsTr("Add to them") },
                                { value: "create", label: qsTr("Start new ones") },
                                { value: "none", label: qsTr("No logs") }
                            ]
                            value: AppSettings.toolLog
                            onPicked: value => AppSettings.toolLog = value
                        }
                        Body {
                            text: AppSettings.toolLog === "create"
                                ? qsTr("TestDisk's Create: testdisk.log starts again each time Salvor starts, and PhotoRec's log with each new scan. Carrying on a stopped scan still adds to its log.")
                                : (AppSettings.toolLog === "none"
                                   ? qsTr("TestDisk's No Log (/nolog): neither is kept. Salvor's own log above still is.")
                                   : qsTr("TestDisk's Append: each adds to the log that's already there."))
                        }

                        SubHeading {
                            Layout.topMargin: 12
                            text: qsTr("TestDisk's log")
                        }
                        Mono { text: Engine.testdiskLog }
                        Body {
                            text: qsTr("What TestDisk does on the Partitions, Repair, Create image and Disk tools tabs, kept beside the backups Salvor makes before it writes.")
                        }
                        Row {
                            id: testdiskLogRow
                            // Looked at again each time Logging is shown.
                            readonly property bool testdiskLogThere: dialog.opened && dialog.category === "logging"
                                                                     && Desktop.fileExists(Engine.testdiskLog)
                            spacing: 8
                            visible: AppSettings.toolLog !== "none" || testdiskLogThere
                            SButton {
                                enabled: testdiskLogRow.testdiskLogThere
                                text: qsTr("Open the log")
                                onClicked: Desktop.openFile(Engine.testdiskLog)
                            }
                            SButton {
                                text: qsTr("Open its folder")
                                onClicked: {
                                    const folder = Desktop.parentFolder(Engine.testdiskLog)
                                    Desktop.makeFolder(folder)
                                    Desktop.openFolder(folder)
                                }
                            }
                            SButton {
                                kind: "quiet"
                                text: qsTr("Copy the path")
                                Accessible.name: qsTr("Copy the path of TestDisk's log")
                                onClicked: Desktop.copyText(Engine.testdiskLog)
                            }
                        }
                        Body {
                            visible: AppSettings.toolLog !== "none" && !testdiskLogRow.testdiskLogThere
                            font.pixelSize: 12
                            color: Theme.text3
                            text: qsTr("Nothing has been logged yet: the log starts when TestDisk first reads a drive.")
                        }

                        SubHeading {
                            Layout.topMargin: 12
                            text: qsTr("PhotoRec's log")
                        }
                        Body {
                            text: qsTr("Each deep scan keeps PhotoRec's log beside the files it saves, or in the search's own folder when it lists what it finds first.")
                        }
                        RowLayout {
                            Layout.topMargin: 6
                            spacing: 10
                            visible: AppSettings.toolLog !== "none"
                            Text {
                                text: qsTr("File name")
                                font.family: Theme.sans
                                font.pixelSize: 13
                                color: Theme.text
                            }
                            SField {
                                id: logName
                                Layout.preferredWidth: 240
                                mono: true
                                text: AppSettings.toolLogName
                                wrong: !AppSettings.goodLogName(text)
                                Accessible.name: qsTr("Log file name")
                                onEditingFinished: {
                                    if (AppSettings.goodLogName(text))
                                        AppSettings.toolLogName = text
                                }
                            }
                            SButton {
                                kind: "quiet"
                                visible: AppSettings.toolLogName !== "photorec.log" || logName.text !== "photorec.log"
                                text: qsTr("Back to photorec.log")
                                onClicked: {
                                    AppSettings.toolLogName = "photorec.log"
                                    logName.text = "photorec.log"
                                }
                            }
                        }
                        Body {
                            visible: AppSettings.toolLog !== "none"
                            color: logName.wrong ? Theme.dangerText : Theme.text2
                            text: logName.wrong
                                ? qsTr("Use a name ending in .log, without a folder and without any of : < > \" | ? *")
                                : qsTr("TestDisk's /logname. Only a name: the log always goes beside what a scan saves.")
                        }
                        Item { implicitHeight: 24 }
                    }

                    // Updates
                    ColumnLayout {
                        id: updates
                        readonly property bool busy: Updater.state === Updater.Checking || Updater.state === Updater.Downloading
                                                     || Updater.state === Updater.Installing
                        readonly property string lastChecked: Updater.lastChecked.getTime()
                            ? Qt.formatDateTime(Updater.lastChecked, "d MMM yyyy, HH:mm") : ""
                        // Another version: what's waiting to be confirmed ({version, older, failed,
                        // file, from: the button that asked}), the version chosen, and why a file
                        // chosen can't be used.
                        property var pending: null
                        property string chosen: ""
                        property string fileProblem: ""
                        // Screenshot aids: SALVOR_DEV_UPDATE_PENDING=<version> asks about going back;
                        // SALVOR_DEV_UPDATE_CHOSEN=<version> shows what a chosen version is doing.
                        Component.onCompleted: {
                            const version = Desktop.devOption("update_pending")
                            if (version)
                                pending = { version: version, older: true, failed: false }
                            chosen = Desktop.devOption("update_chosen")
                        }
                        function choose(what) {
                            fileProblem = ""
                            if (what.older || what.failed)
                                pending = what    // AskFirst takes the keyboard to its first button
                            else
                                go(what)
                        }
                        function go(what) {
                            pending = null
                            chosen = what.version
                            if (what.file)
                                Updater.useFile(what.file)
                            else
                                Updater.installVersion(what.version)
                            // The keyboard goes to what happens next, under the list.
                            Qt.callLater(() => {
                                if (chosenCancel.visible)
                                    chosenCancel.forceActiveFocus(Qt.TabFocusReason)
                                else if (chosenRestart.visible)
                                    chosenRestart.forceActiveFocus(Qt.TabFocusReason)
                                else if (what.from)
                                    what.from.forceActiveFocus(Qt.TabFocusReason)
                            })
                        }
                        function keep() {
                            const from = pending ? pending.from : null
                            pending = null
                            if (from)
                                Qt.callLater(() => from.forceActiveFocus(Qt.TabFocusReason))
                        }
                        Connections {
                            target: dialog
                            // A question or a problem from last time isn't left waiting.
                            function onClosed() {
                                updates.pending = null
                                updates.fileProblem = ""
                                if (!updates.busy && Updater.state !== Updater.Ready)
                                    updates.chosen = ""
                            }
                        }
                        spacing: 8

                        Heading { text: qsTr("This copy") }
                        Mono { text: qsTr("Salvor %1 · build %2").arg(Desktop.version).arg(Desktop.buildId) }
                        Body {
                            text: {
                                switch (Updater.kind) {
                                case "appimage":
                                    return qsTr("An AppImage, %1. An update replaces this file, and the old one is put back if the new one doesn't start properly.").arg(Updater.location)
                                case "portable":
                                    return qsTr("A portable copy in %1. Updates are kept inside this folder.").arg(Updater.location)
                                case "setup":
                                    return qsTr("Installed for everyone on this computer, in %1. Updates run its installer, which asks for administrator permission.").arg(Updater.location)
                                case "package":
                                    return qsTr("Installed by your package manager, which keeps it up to date. Salvor tells you when a new version is out.")
                                case "off":
                                    return qsTr("Built without the updater.")
                                }
                                return qsTr("Salvor can't update this copy itself: it wasn't installed from one of Salvor's releases. It tells you when a new version is out.")
                            }
                        }

                        Callout {
                            visible: Updater.state === Updater.Disabled
                            Layout.fillWidth: true
                            Layout.topMargin: 10
                            title: qsTr("This copy can't check for updates")
                            text: Updater.problem + " " + qsTr("New versions are on GitHub.")
                            SButton {
                                text: qsTr("Open the releases page")
                                onClicked: Qt.openUrlExternally(Updater.releasesPage)
                            }
                        }

                        Heading {
                            visible: Updater.state !== Updater.Disabled
                            Layout.topMargin: 18
                            text: qsTr("New versions")
                        }
                        RowLayout {
                            visible: Updater.state !== Updater.Disabled
                            Layout.fillWidth: true
                            spacing: 10
                            Led {
                                Layout.alignment: Qt.AlignTop
                                Layout.topMargin: 6
                                color: {
                                    switch (Updater.state) {
                                    case Updater.UpToDate:
                                        return Theme.ok
                                    case Updater.Failed:
                                        return Theme.warn
                                    case Updater.Available:
                                    case Updater.Downloading:
                                    case Updater.Ready:
                                    case Updater.Installing:
                                        return Updater.alert ? Theme.warn : Theme.accent
                                    }
                                    return Theme.idle
                                }
                            }
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 2
                                Text {
                                    Layout.fillWidth: true
                                    font.family: Theme.sans
                                    font.pixelSize: 14
                                    color: Theme.text
                                    wrapMode: Text.Wrap
                                    text: {
                                        const v = Updater.newVersion
                                        switch (Updater.state) {
                                        case Updater.Checking:
                                            return qsTr("Checking…")
                                        case Updater.UpToDate:
                                            return qsTr("This is the newest version on its channel.")
                                        case Updater.Available:
                                            return Updater.rolledBack ? qsTr("Salvor %1 is out, but it didn't start properly on this computer.").arg(v)
                                                                      : qsTr("Salvor %1 is out.").arg(v)
                                        case Updater.Downloading:
                                            return qsTr("Downloading Salvor %1… %2 %").arg(v).arg(Math.floor(Updater.progress * 100))
                                        case Updater.Ready:
                                            return qsTr("Salvor %1 is downloaded and checked.").arg(v)
                                        case Updater.Installing:
                                            return qsTr("Starting Salvor %1…").arg(v)
                                        case Updater.Failed:
                                            return qsTr("The last check didn't work.")
                                        }
                                        return qsTr("Not checked since Salvor started.")
                                    }
                                }
                                Text {
                                    Layout.fillWidth: true
                                    visible: text.length > 0
                                    font.family: Theme.sans
                                    font.pixelSize: 13
                                    color: Theme.text2
                                    wrapMode: Text.Wrap
                                    text: Updater.problem.length > 0 ? Updater.problem
                                        : (updates.lastChecked.length > 0 ? qsTr("Last checked %1.").arg(updates.lastChecked) : "")
                                }
                            }
                        }
                        Row {
                            visible: Updater.state !== Updater.Disabled
                            Layout.topMargin: 4
                            spacing: 8
                            SButton {
                                text: qsTr("Check now")
                                enabled: !updates.busy
                                onClicked: Updater.check()
                            }
                            SButton {
                                visible: Updater.state === Updater.Available && Updater.canDownload
                                text: qsTr("Download")
                                onClicked: Updater.download()
                            }
                            SButton {
                                visible: Updater.state === Updater.Downloading
                                text: qsTr("Cancel")
                                onClicked: Updater.cancel()
                            }
                            SButton {
                                visible: Updater.state === Updater.Ready
                                text: qsTr("Restart now")
                                onClicked: Updater.install()
                            }
                            SButton {
                                visible: Updater.newVersion.length > 0 && Updater.notes.toString().length > 0
                                kind: "quiet"
                                text: Updater.canDownload || Updater.kind === "package" ? qsTr("What's new") : qsTr("Open the release page")
                                onClicked: Qt.openUrlExternally(Updater.notes)
                            }
                        }

                        Heading {
                            visible: Updater.state !== Updater.Disabled
                            Layout.topMargin: 18
                            text: qsTr("Channel")
                        }
                        SChoice {
                            visible: Updater.state !== Updater.Disabled
                            enabled: Updater.state !== Updater.Installing
                            Accessible.name: qsTr("Channel")
                            options: [
                                { value: "stable", label: qsTr("Releases") },
                                { value: "test", label: qsTr("Test builds") }
                            ]
                            value: Updater.channel
                            onPicked: value => Updater.channel = value
                        }
                        Body {
                            visible: Updater.state !== Updater.Disabled
                            text: qsTr("Test builds come before each release: new things sooner, and more bugs. Choose them to help try them out. Releases are always offered too, once they're newer than this copy.")
                        }

                        Heading {
                            visible: Updater.state !== Updater.Disabled
                            Layout.topMargin: 18
                            text: qsTr("Checking")
                        }
                        SCheck {
                            visible: Updater.state !== Updater.Disabled
                            checked: Updater.autoCheck
                            onToggled: Updater.autoCheck = checked
                            text: qsTr("Check for a new version once a day")
                            description: qsTr("Salvor downloads a small signed file from GitHub that names the newest version, and checks the signature before believing it. Nothing about you or your drives is sent. Nothing is downloaded or installed until you say so.")
                        }

                        // ---- Another version: a chosen release, or a file --------------------
                        Heading {
                            visible: Updater.canChooseVersion
                            Layout.topMargin: 18
                            text: qsTr("Another version")
                        }
                        Body {
                            visible: Updater.canChooseVersion
                            text: (Updater.canGoBack
                                   ? qsTr("Install a release other than the newest: to go back to one that worked better, or to try a test build without changing channel.")
                                   : qsTr("Install a particular newer release, such as a test build, without changing channel. Going back to an older version on Windows means installing it again from its release page."))
                                  + " " + qsTr("Each file is checked against its signature before it's used, and your settings stay as they are.")
                        }
                        Row {
                            visible: Updater.canChooseVersion
                            Layout.topMargin: 4
                            spacing: 8
                            SButton {
                                id: listButton
                                text: Updater.versions.length > 0 ? qsTr("Look again") : qsTr("Show the versions")
                                // listVersions() ignores presses while a list is coming, so the
                                // button stays on and keeps the keyboard's place.
                                enabled: !updates.busy || activeFocus
                                onClicked: Updater.listVersions()
                            }
                            SButton {
                                id: fileButton
                                text: qsTr("Install from a file…")
                                enabled: !updates.busy || activeFocus
                                onClicked: {
                                    releaseFileDialog.currentFolder = Desktop.fileUrl(Desktop.downloadsFolder())
                                    releaseFileDialog.open()
                                }
                            }
                        }
                        Body {
                            visible: Updater.canChooseVersion && (Updater.listing || Updater.versionsProblem.length > 0)
                            text: Updater.listing ? qsTr("Getting the list of releases from GitHub…") : Updater.versionsProblem
                        }
                        Connections {
                            target: Updater
                            function onVersionsChanged() {
                                if (!dialog.opened || dialog.category !== "updates")
                                    return
                                releaseList.Accessible.announce(Updater.listing ? qsTr("Getting the list of releases from GitHub…")
                                    : Updater.versionsProblem.length > 0 ? Updater.versionsProblem
                                    : qsTr("Releases listed, newest first."))
                            }
                        }
                        Callout {
                            visible: updates.fileProblem.length > 0
                            Layout.fillWidth: true
                            Layout.maximumWidth: 560
                            Layout.topMargin: 6
                            tone: "warn"
                            announced: true
                            title: qsTr("This file can't be installed")
                            text: updates.fileProblem
                        }
                        // The releases, newest first.
                        ColumnLayout {
                            visible: Updater.canChooseVersion && Updater.versions.length > 0
                            Layout.fillWidth: true
                            Layout.maximumWidth: 560
                            Layout.topMargin: 4
                            spacing: 0
                            id: releaseList
                            Accessible.role: Accessible.List
                            Accessible.name: qsTr("Releases")
                            Repeater {
                                model: Updater.versions
                                delegate: Rectangle {
                                    id: release
                                    required property var modelData
                                    required property int index
                                    readonly property bool blocked: modelData.older && !Updater.canGoBack
                                    readonly property bool asking: updates.pending !== null && !updates.pending.file
                                                                   && updates.pending.version === modelData.version
                                    // Downloaded and checked, waiting for a restart.
                                    readonly property bool ready: Updater.state === Updater.Ready && Updater.newVersion === modelData.version
                                    Layout.fillWidth: true
                                    implicitHeight: releaseColumn.implicitHeight
                                    color: asking ? Theme.selected : "transparent"
                                    radius: 4
                                    Accessible.role: Accessible.ListItem
                                    Accessible.name: qsTr("Salvor %1").arg(modelData.version) + (tags.text.length > 0 ? ", " + tags.text : "")
                                    Rectangle {
                                        anchors.top: parent.top
                                        width: parent.width
                                        height: 1
                                        color: Theme.line
                                        visible: release.index > 0 && !release.asking
                                    }
                                    ColumnLayout {
                                        id: releaseColumn
                                        width: parent.width
                                        spacing: 0
                                        RowLayout {
                                            Layout.fillWidth: true
                                            Layout.preferredHeight: 44
                                            Layout.leftMargin: 6
                                            Layout.rightMargin: 6
                                            spacing: 12
                                            Text {
                                                Layout.preferredWidth: 124
                                                text: release.modelData.version
                                                font.family: Theme.mono
                                                font.pixelSize: 13
                                                color: Theme.text
                                                elide: Text.ElideRight
                                            }
                                            Text {
                                                Layout.preferredWidth: 90
                                                text: release.modelData.date ? Qt.formatDate(release.modelData.date, "d MMM yyyy") : ""
                                                font.family: Theme.sans
                                                font.pixelSize: 13
                                                color: Theme.text2
                                            }
                                            Text {
                                                id: tags
                                                Layout.fillWidth: true
                                                text: release.modelData.installed ? qsTr("running now")
                                                    : release.ready ? qsTr("downloaded: restart to use it")
                                                    : release.modelData.failed ? qsTr("failed to start here last time")
                                                    : release.blocked ? qsTr("older: install it from its page")
                                                    : release.modelData.prerelease ? qsTr("test build") : ""
                                                font.family: Theme.sans
                                                font.pixelSize: 12
                                                color: release.modelData.failed ? Theme.text : Theme.text3
                                                wrapMode: Text.Wrap
                                                maximumLineCount: 2
                                                elide: Text.ElideRight
                                            }
                                            SButton {
                                                visible: release.modelData.notes.toString().length > 0
                                                kind: "link"
                                                text: release.blocked ? qsTr("Release page") : qsTr("What's new")
                                                Accessible.name: (release.blocked ? qsTr("Release page of %1") : qsTr("What's new in %1")).arg(release.modelData.version)
                                                Accessible.description: qsTr("Opens github.com in your browser")
                                                onClicked: Qt.openUrlExternally(release.modelData.notes)
                                            }
                                            // A fixed width, so the links line up whether or not a row has a button.
                                            Item {
                                                Layout.preferredWidth: Math.max(installButton.implicitWidth, restartButton.implicitWidth)
                                                Layout.preferredHeight: installButton.implicitHeight
                                                SButton {
                                                    id: restartButton
                                                    anchors.right: parent.right
                                                    visible: release.ready
                                                    text: qsTr("Restart now")
                                                    Accessible.name: qsTr("Restart now to use %1").arg(release.modelData.version)
                                                    onClicked: Updater.install()
                                                }
                                                SButton {
                                                    id: installButton
                                                    anchors.right: parent.right
                                                    visible: !release.modelData.installed && !release.blocked && !release.asking && !release.ready
                                                    enabled: !updates.busy || activeFocus
                                                    text: release.modelData.older ? qsTr("Go back") : qsTr("Install")
                                                    Accessible.name: (release.modelData.older ? qsTr("Go back to %1") : qsTr("Install %1")).arg(release.modelData.version)
                                                    Accessible.description: tags.text
                                                    onClicked: if (!updates.busy)
                                                        updates.choose({ version: release.modelData.version, older: release.modelData.older,
                                                                         failed: release.modelData.failed, from: installButton })
                                                }
                                            }
                                        }
                                        AskFirst {
                                            visible: release.asking
                                            Layout.fillWidth: true
                                            Layout.leftMargin: 6
                                            Layout.rightMargin: 6
                                            Layout.bottomMargin: 6
                                            what: release.asking ? updates.pending : null
                                            onGo: updates.go(updates.pending)
                                            onKeep: updates.keep()
                                        }
                                    }
                                }
                            }
                        }
                        // A file that's older, or failed before, asks here.
                        AskFirst {
                            visible: updates.pending !== null && !!updates.pending.file
                            Layout.fillWidth: true
                            Layout.maximumWidth: 560
                            Layout.topMargin: 6
                            what: visible ? updates.pending : null
                            onGo: updates.go(updates.pending)
                            onKeep: updates.keep()
                        }
                        // What a chosen version is doing, here where it was chosen (New versions
                        // above says the same).
                        Callout {
                            id: chosenStatus
                            visible: updates.chosen.length > 0 && text.length + title.length > 0
                            Layout.fillWidth: true
                            Layout.maximumWidth: 560
                            Layout.topMargin: 6
                            announced: true
                            tone: Updater.state === Updater.Ready ? "ok"
                                : Updater.state === Updater.Downloading || Updater.state === Updater.Installing ? "busy"
                                : (Updater.problem.length > 0 ? "warn" : "info")
                            title: Updater.state === Updater.Downloading ? qsTr("Downloading Salvor %1…").arg(Updater.newVersion || updates.chosen)
                                 : Updater.state === Updater.Ready ? qsTr("Salvor %1 is downloaded and checked.").arg(Updater.newVersion)
                                 : Updater.state === Updater.Installing ? qsTr("Starting Salvor %1…").arg(Updater.newVersion)
                                 : Updater.problem.length > 0 ? qsTr("Salvor %1 can't be installed").arg(updates.chosen) : ""
                            // The percentage is in detail, which isn't read out at every step.
                            detail: Updater.state === Updater.Downloading ? qsTr("%1 %").arg(Math.floor(Updater.progress * 100)) : ""
                            text: Updater.state === Updater.Downloading ? qsTr("Nothing changes until you restart Salvor.")
                                : Updater.state === Updater.Ready ? qsTr("Restart Salvor to start using it.")
                                : Updater.state === Updater.Installing ? "" : Updater.problem
                            SButton {
                                id: chosenCancel
                                visible: Updater.state === Updater.Downloading
                                text: qsTr("Cancel")
                                onClicked: Updater.cancel()
                                // Had the keyboard when it went (the download ended): it moves on
                                // to Restart now, or back to the list if the download didn't work.
                                property bool hadFocus: false
                                onActiveFocusChanged: if (activeFocus) hadFocus = true; else if (visible) hadFocus = false
                                onVisibleChanged: if (!visible && hadFocus) Qt.callLater(() => {
                                    hadFocus = false
                                    ;(chosenRestart.visible ? chosenRestart : listButton).forceActiveFocus(Qt.TabFocusReason)
                                })
                            }
                            SButton {
                                id: chosenRestart
                                visible: Updater.state === Updater.Ready
                                text: qsTr("Restart now")
                                onClicked: Updater.install()
                            }
                        }
                        FileDialog {
                            id: releaseFileDialog
                            title: qsTr("Choose a Salvor release file")
                            nameFilters: Updater.kind === "appimage" ? [qsTr("Salvor AppImage (*.AppImage)")]
                                : Updater.kind === "portable" ? [qsTr("Salvor portable zip (*.zip)")]
                                : [qsTr("Salvor installer (*.exe)")]
                            onAccepted: {
                                const path = Desktop.localPath(selectedFile)
                                const info = Updater.checkFile(path)
                                updates.fileProblem = info.ok ? "" : info.problem
                                if (info.ok)
                                    updates.choose({ version: info.version, older: info.older, failed: false, file: path, from: fileButton })
                            }
                        }
                        Item { implicitHeight: 24 }
                    }

                    // About
                    ColumnLayout {
                        spacing: 8
                        RowLayout {
                            spacing: 14
                            Logo {
                                size: 40
                            }
                            ColumnLayout {
                                spacing: 0
                                Text {
                                    text: "Salvor"
                                    font.family: Theme.sans
                                    font.pixelSize: 22
                                    font.weight: Font.DemiBold
                                    color: Theme.text
                                }
                                Text {
                                    text: qsTr("Data recovery built on TestDisk and PhotoRec")
                                    font.family: Theme.sans
                                    font.pixelSize: 13
                                    color: Theme.text2
                                }
                            }
                        }

                        Mono {
                            id: versions
                            Layout.topMargin: 12
                            text: {
                                const info = Engine.info
                                const libs = info.libraries || {}
                                const lines = [
                                    qsTr("Salvor        %1").arg(Desktop.version),
                                    qsTr("Build         %1").arg(Desktop.buildId),
                                    qsTr("TestDisk core %1").arg(info.core ? info.core.version + " (" + info.core.date + ")" : qsTr("engine not running")),
                                    qsTr("Libraries     ext2fs %1 · ntfs %2 · jpeg %3 · zlib %4")
                                        .arg(libs.ext2fs || "–").arg(libs.ntfs || "–").arg(libs.jpeg || "–").arg(libs.zlib || "–"),
                                    qsTr("Qt            %1").arg(Desktop.qtVersion),
                                    qsTr("System        %1").arg(info.os || Desktop.platform)
                                ]
                                return lines.join("\n")
                            }
                        }
                        SButton {
                            text: qsTr("Copy version details")
                            onClicked: Desktop.copyText(versions.text)
                        }

                        Heading {
                            Layout.topMargin: 18
                            text: qsTr("Licence")
                        }
                        Body { text: qsTr("Salvor is free software: you can share and change it under the GNU General Public License, version 3 or later. Its engine, which contains TestDisk and PhotoRec, is under the GPL version 2 or later. It comes with no warranty.") }

                        Heading {
                            Layout.topMargin: 18
                            text: qsTr("Credits")
                        }
                        Body { text: qsTr("TestDisk, PhotoRec and fidentify are by Christophe Grenier (CGSecurity) and their contributors. Salvor is an independent project, not affiliated with or endorsed by CGSecurity.") }
                        Body { text: qsTr("Salvor also uses Qt, FAAD2, libarchive, libjpeg-turbo, zlib, libsodium, cJSON and the IBM Plex typefaces.") + " Code from FAAD2 is copyright (c) Nero AG, www.nero.com."
                                    + (Desktop.platform === "windows" ? "" : " " + qsTr("On Linux it reads NTFS with libntfs-3g, ext2, ext3 and ext4 with e2fsprogs, and EnCase images with libewf.")) }
                        SButton {
                            id: licencesButton
                            Layout.topMargin: 6
                            text: qsTr("Licences…")
                            onClicked: licencesDialog.show(licencesButton, licencesButton.visualFocus)
                        }
                        SButton {
                            Layout.topMargin: 6
                            kind: "link"
                            text: "github.com/JustinMarxGit/salvor"
                            onClicked: Qt.openUrlExternally("https://github.com/JustinMarxGit/salvor")
                        }
                        Item { implicitHeight: 24 }
                    }
                }
            }
        }
    }
}
