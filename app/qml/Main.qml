// Salvor's window: the title bar with search, sources on the left, the chosen
// drive's page, and the status bar.
import QtQuick
import QtQuick.Controls
// Salvor draws its own controls on the Basic style; importing it here also makes
// the deployment tools (linuxdeploy, windeployqt) ship it.
import QtQuick.Controls.Basic
import QtQuick.Dialogs
import QtQuick.Layouts
import Salvor

ApplicationWindow {
    id: window
    width: 1280
    height: 820
    minimumWidth: 960
    minimumHeight: 600
    visible: true
    title: view === "source" && result ? qsTr("%1 – Salvor").arg(Theme.sourceName(result.source)) : "Salvor"
    color: Theme.canvas
    font.family: Theme.sans
    font.pixelSize: 14

    palette.window: Theme.canvas
    palette.windowText: Theme.text
    palette.base: Theme.field
    palette.alternateBase: Theme.surface
    palette.text: Theme.text
    palette.button: Theme.field
    palette.buttonText: Theme.text
    palette.brightText: "#FFFFFF"
    palette.highlight: Theme.accent
    // Qt's own windows (its folder picker) show a chosen row as this on a light tint of
    // the accent; Salvor's text fields set white on solid orange for themselves.
    palette.highlightedText: Theme.text
    palette.placeholderText: Theme.text3
    palette.toolTipBase: Theme.dark ? "#ECE9E2" : "#1F1E1B"
    palette.toolTipText: Theme.dark ? "#1F1E1B" : "#FAF9F6"
    palette.light: Theme.field
    palette.midlight: Theme.hover
    palette.mid: Theme.buttonLine
    palette.dark: Theme.text3
    palette.shadow: Theme.mapLine

    // "guide" (the guided recovery), "pick" (choose a drive) or "source" (a drive's page).
    property string view: "guide"
    // The tab search (or the guide, when skipped) asked for, used once a drive is chosen.
    property string pendingTab: ""
    property string currentPath: ""
    property var result: null
    property bool opening: false
    property string openError: ""
    property string tab: "overview"
    property string highlight: ""
    // Set while a refresh the user asked for runs, so its result can be announced.
    property bool refreshing: false

    // A drive or image named on the command line, opened once the engine is up.
    property string startupPath: Desktop.startupPath

    Component.onCompleted: {
        shareColours()
        // Searches' lists older than two weeks go (SearchFolders).
        Searches.tidy([])
        view = AppSettings.startScreen === "drives" || startupPath.length > 0 ? "pick" : "guide"
        // SALVOR_DEV_GUIDE=<step>[:<situation>[:<kinds>]]: the guide at that step, with the
        // image on the command line as its drive (GuidePage.devStart).
        if (Desktop.devOption("guide").length > 0) {
            view = "guide"
            guide.devStart(Desktop.devOption("guide"), startupPath)
            startupPath = ""
        }
        // SALVOR_DEV_SIZE=1280x1600 for a screenshot of a long page.
        const size = Desktop.devOption("size").split("x")
        if (size.length === 2) {
            width = Number(size[0])
            height = Number(size[1])
        }
        // Screenshot aids (SALVOR_DEV_TAB, SALVOR_DEV_PANEL, SALVOR_DEV_SEARCH).
        if (Desktop.devOption("tab").length > 0)
            pendingTab = Desktop.devOption("tab")
        const panel = Desktop.devOption("panel")
        if (panel === "activity")
            activityDrawer.open()
        else if (panel === "help")
            topBar.showHelp()
        else if (panel.startsWith("settings")) {
            // settings:<category>[:pick], pick opening the save folder's picker;
            // settings:about:licences[:<name>], the licences, at that one.
            settingsDialog.show(panel.split(":")[1] || "general")
            if (panel.split(":")[2] === "pick")
                settingsDialog.pickSaveFolder()
            else if (panel.split(":")[2] === "licences")
                settingsDialog.showLicences(panel.split(":")[3] || "")
        } else if (panel === "commandline") {
            commandLineDialog.show()
        } else if (panel.startsWith("userguide")) {
            // userguide[:<page>]: the user guide, at that page (README.md when not given).
            userGuideDialog.show(panel.split(":")[1] || "")
        } else if (panel.startsWith("fixvideo")) {
            // fixvideo[:<video>[|<working video>]]: Fix a video file, on that video, run
            // at once; fixvideo alone opens it empty; fixvideo-chosen:<video> chooses it
            // and waits.
            const wait = panel.startsWith("fixvideo-chosen:")
            const given = panel.slice(wait ? "fixvideo-chosen:".length : "fixvideo:".length).split("|")
            fixVideoDialog.show(given[0] || "")
            if (given.length > 1 && given[1].length > 0) {
                fixVideoDialog.reference = given[1]
                fixVideoDialog.referenceOpen = true
            }
            if ((given[0] || "").length > 0 && !wait)
                fixVideoDialog.runSoon()
        } else if (panel.startsWith("identify:")) {
            // identify:<folder>: Identify files on that folder, run at once.
            identifyDialog.show([panel.slice("identify:".length)])
            identifyDialog.run()
        }
        if (Desktop.devOption("search").length > 0)
            topBar.search(Desktop.devOption("search"))
    }

    // Windows Salvor doesn't draw itself take its colours too (Desktop.shareColours),
    // again whenever the theme changes, once the palette above has followed it.
    function shareColours() {
        Desktop.shareColours(palette)
    }
    Connections {
        target: Theme
        function onDarkChanged() {
            Qt.callLater(window.shareColours)
        }
    }

    function openStartupPath() {
        if (startupPath.length === 0 || Engine.state !== Engine.Ready)
            return
        const path = startupPath
        startupPath = ""
        openSource(path)
    }

    function openSource(path) {
        currentPath = path
        result = null
        openError = ""
        opening = true
        if (pendingTab.length > 0) {
            tab = pendingTab
            pendingTab = ""
        } else {
            highlight = ""
        }
        view = "source"
        activityDrawer.note(qsTr("Opening %1").arg(path))
        Engine.openSource(path)
    }

    // Search picks a tab; the drive is always chosen next, so nothing opens on a drive
    // the user didn't mean.
    function chooseTab(tabId) {
        pendingTab = tabId
        view = "pick"
    }

    // Skip the guide: its drive on the Deep scan tab, with the choices made so far, or
    // the drive list when no drive was chosen yet. With a tab the guide recommends
    // (guide.route), that tab instead, its partition chosen and the feature marked.
    function leaveGuide(routeTab) {
        const route = routeTab && guide.route !== null && guide.route.tab === routeTab ? guide.route : null
        const tabId = route !== null ? route.tab : "deep-scan"
        if (guide.drivePath.length === 0) {
            pendingTab = guide.situation.length > 0 ? "deep-scan" : ""
            view = "pick"
            return
        }
        highlight = route !== null ? route.feature : ""
        if (guide.driveResult !== null) {
            currentPath = guide.drivePath
            result = guide.driveResult
            openError = ""
            opening = false
            tab = tabId
            view = "source"
        } else {
            pendingTab = tabId
            openSource(guide.drivePath)
        }
        if (route !== null)
            sourcePage.selectedIndex = route.partIndex
        else if (guide.searchState === "ready")
            sourcePage.applyGuide(guide.carried())
    }

    // The user guide at the page for where you are: an open window's own page, or the
    // tab on show, or the guided recovery.
    function showUserGuide(from, keyboard) {
        if (userGuideDialog.opened)
            return
        const page = settingsDialog.opened ? "settings.md"
                   : fixVideoDialog.opened ? "fix-a-video.md"
                   : commandLineDialog.opened || identifyDialog.opened ? "disk-tools.md"
                   : UserGuide.pageFor(view, tab)
        userGuideDialog.show(page, from, keyboard)
    }
    function goToFeature(feature) {
        const place = feature.place
        const tabId = Theme.tabForPlace(place)
        // Identify files needs no drive: its window opens wherever you are.
        if (feature.id.startsWith("identify.")) {
            identifyDialog.show([])
            return
        }
        // So does Fix a video file.
        if (feature.id === "rebuild.fix-video") {
            fixVideoDialog.show("", window.currentPath, null, true)
            return
        }
        // And the user guide, at the page for where you are.
        if (feature.id === "app.user-guide") {
            window.showUserGuide(null, true)
            return
        }
        // So do the command lines' instructions.
        if (feature.id.startsWith("cli.")) {
            commandLineDialog.show(null, true)
            return
        }
        if (tabId.length > 0) {
            highlight = feature.id
            if (view === "source") {
                tab = tabId
            } else {
                chooseTab(tabId)
            }
        } else if (place.startsWith("Settings")) {
            const name = (place.split(" → ")[1] || "").split(" (")[0]
            settingsDialog.show(name.toLowerCase().replace(/ /g, "-"))
        } else if (feature.id === "sources.images") {
            imageDialog.open()
        } else if (feature.id === "sources.admin") {
            grantAdmin()
        } else if (place.startsWith("Sources")) {
            toast.show(qsTr("Drives and images are listed on the left"))
        } else if (place.startsWith("Activity")) {
            activityDrawer.open()
        } else if (place.startsWith("Guided recovery")) {
            view = "guide"
        } else if (place.startsWith("Help")) {
            topBar.showHelp()
        } else if (place.startsWith("Title bar")) {
            topBar.focusSearch()
        } else {
            toast.show(qsTr("%1: %2").arg(feature.title).arg(place))
        }
    }

    function grantAdmin() {
        sources.adminMessage = ""
        Engine.grantAdmin()
    }

    // Refresh drive list (and F5). The list often looks the same afterwards, so the
    // result is said in a toast.
    function refreshDrives() {
        if (Engine.state !== Engine.Ready)
            return
        refreshing = true
        Engine.refreshSources()
    }

    function listedSource(path) {
        for (const d of Engine.drives) {
            if (d.path === path)
                return d
        }
        for (const v of Engine.volumes) {
            if (v.path === path)
                return v
        }
        return null
    }

    Connections {
        target: Engine
        function onSourceOpened(path, result) {
            if (path !== window.currentPath)
                return
            window.result = result
            window.opening = false
            if (result.source.image)
                AppSettings.addRecentImage(path)
            // Screenshot aid: SALVOR_DEV_PANEL=table:<type> shows Change… with a type picked.
            if (Desktop.devOption("panel").startsWith("table:") && !tableDialog.visible) {
                tableDialog.show(result)
                tableDialog.picked = Desktop.devOption("panel").slice("table:".length)
            }
            const count = result.partitions.length
            activityDrawer.note(qsTr("Read %1: %2, %3, %4")
                .arg(Theme.sourceName(result.source)).arg(Theme.bytes(result.source.size))
                .arg(Theme.tableText(result.table))
                .arg(qsTr("%n partitions in the table", "", count)))
        }
        function onSourceFailed(path, message) {
            if (path !== window.currentPath)
                return
            window.opening = false
            window.openError = message
            activityDrawer.note(qsTr("Couldn't read %1: %2").arg(path).arg(message))
        }
        function onEngineMessage(text) {
            activityDrawer.note(text)
        }
        function onJobEnded(job) {
            const f = job.finished || {}
            const name = Desktop.fileName(job.path) || job.path
            const listed = job.params.save === "list"
            let text
            if (job.kind === "preview") {
                // A copy to look at: only a failure is worth a line.
                if (f.result !== "completed")
                    activityDrawer.note(qsTr("Couldn't read a found file from %1: %2").arg(name).arg(f.message || f.result || ""))
                return
            }
            if (job.kind === "partition-search") {
                text = Theme.searchJobEnded(job)
                activityDrawer.note(text)
                toast.show(text)
                return
            }
            if (job.kind === "repair") {
                // The Repair tab shows what it staged; Activity keeps the line.
                activityDrawer.note(Theme.repairJobEnded(job))
                return
            }
            if (job.kind === "image") {
                text = Theme.imageJobEnded(job)
                activityDrawer.note(text)
                toast.show(text)
                return
            }
            if (job.kind === "fix-video") {
                // The window says it all; Activity keeps the line, and a toast when the
                // window has been closed meanwhile.
                text = Theme.fixJobEnded(job)
                activityDrawer.note(text)
                if (!fixVideoDialog.visible)
                    toast.show(text)
                return
            }
            if (Theme.isFilesJob(job)) {
                text = Theme.filesJobEnded(job)
                activityDrawer.note(text)
                toast.show(text)
                return
            }
            if (job.kind === "save") {
                const asked = (job.params.files || []).length
                text = f.result === "completed" ? qsTr("Saved %n files in %1", "", f.files || 0).arg(f.destination)
                    : qsTr("Saved %1 of %n files in %2: %3", "", asked).arg(f.files || 0).arg(job.params.destination)
                          .arg(f.message || (f.result === "stopped" ? qsTr("stopped") : f.result || ""))
                activityDrawer.note(text)
                toast.show(text)
                return
            }
            // Searches still going aren't removed with the drive's older ones. A scan
            // that saves every file is noted too, while it can carry on.
            if (job.kind === "deep-scan")
                Searches.finish(job.params.destination, f,
                                Engine.jobs.filter(j => j.kind === "deep-scan" && j.state !== "finished").map(j => j.params.destination))
            switch (f.result) {
            case "completed":
                text = listed ? qsTr("Deep scan of %1 finished: %n files found", "", f.files || 0).arg(name)
                              : qsTr("Deep scan of %1 finished: %n files recovered", "", f.files || 0).arg(name)
                break
            case "stopped":
                text = listed ? qsTr("Deep scan of %1 stopped: %n files found", "", f.files || 0).arg(name)
                              : qsTr("Deep scan of %1 stopped: %n files recovered", "", f.files || 0).arg(name)
                break
            default:
                text = qsTr("Deep scan of %1 ended: %2").arg(name).arg(f.message || f.result || "")
            }
            activityDrawer.note(text)
            toast.show(text)
        }
        function onJobRefused(path, message, kind, id, params) {
            // The folder made for a search that didn't start.
            if (kind === "deep-scan" && params && params.save === "list")
                Searches.discard(params.destination)
            const name = Desktop.fileName(path) || path
            activityDrawer.note(kind === "deep-scan" ? qsTr("Deep scan of %1 didn't start: %2").arg(name).arg(message)
                                : kind === "copy" ? qsTr("Files from %1 weren't copied: %2").arg(name).arg(message)
                                : kind === "ntfs-deleted" ? qsTr("Finding deleted files on %1 didn't start: %2").arg(name).arg(message)
                                : kind === "file-list" ? qsTr("The list of files on %1 wasn't saved: %2").arg(name).arg(message)
                                : kind === "partition-search" ? qsTr("The partition search of %1 didn't start: %2").arg(name).arg(message)
                                : kind === "repair" ? qsTr("The repair on %1 didn't start: %2").arg(name).arg(message)
                                : kind === "image" ? qsTr("The image of %1 didn't start: %2").arg(name).arg(message)
                                : kind === "fix-video" ? qsTr("Fixing %1 didn't start: %2").arg(Desktop.fileName(params.file) || params.file).arg(message)
                                : qsTr("Files from %1 weren't saved: %2").arg(name).arg(message))
        }
        function onAdminFailed(message) {
            sources.adminMessage = message
            activityDrawer.note(message)
        }
        function onSourcesChanged() {
            if (!window.refreshing || Engine.listing)
                return
            window.refreshing = false
            const count = Engine.drives.length
            if (count === 0 && !Engine.admin)
                toast.show(qsTr("Drive list refreshed. Drives appear once you allow Salvor to read them."))
            else if (count === 0)
                toast.show(qsTr("Drive list refreshed: no drives found"))
            else
                toast.show(qsTr("Drive list refreshed: %n drives", "", count))
        }
        function onStateChanged() {
            // A refresh that was running ended with the engine it ran on.
            window.refreshing = false
            if (Engine.state === Engine.Ready)
                activityDrawer.note(Engine.admin ? qsTr("Engine running, with admin access") : qsTr("Engine running, images only"))
            else if (Engine.state === Engine.Failed)
                activityDrawer.note(qsTr("Engine stopped: %1").arg(Engine.problem))
            window.openStartupPath()
        }
    }

    header: ColumnLayout {
        spacing: 0
        TopBar {
            id: topBar
            Layout.fillWidth: true
            onHome: {
                window.pendingTab = ""
                window.view = "guide"
            }
            onChosen: feature => window.goToFeature(feature)
            onActivity: activityDrawer.opened ? activityDrawer.close() : activityDrawer.open()
            onSettings: settingsDialog.show()
            onHelp: anchor => helpMenu.showAt(anchor)
        }
        UpdateBanner {
            Layout.fillWidth: true
        }
    }

    // The updater saves nothing onto the drive being recovered from, nor onto one a scan
    // is reading, and installs nothing while a scan runs.
    Binding {
        target: Updater
        property: "sourcesInUse"
        value: {
            const paths = window.view === "source" && window.currentPath.length > 0 ? [window.currentPath] : []
            if (window.view === "guide" && guide.drivePath.length > 0)
                paths.push(guide.drivePath)
            for (const job of Engine.jobs) {
                if (job.state !== "finished" && paths.indexOf(job.path) < 0)
                    paths.push(job.path)
            }
            return paths
        }
    }
    Binding {
        target: Updater
        property: "jobRunning"
        value: Engine.jobRunning
    }
    // Settings → Safety: the engine holds read-only mode, not just the buttons.
    Binding {
        target: Engine
        property: "readOnly"
        value: AppSettings.readOnly
    }

    // A running job's drive, on its tab: Deep scan, or Files.
    function showJob(path, tab) {
        if (path === window.currentPath && window.view === "source") {
            window.tab = tab
        } else {
            window.pendingTab = tab
            window.openSource(path)
        }
    }

    footer: StatusBar {
        simple: window.view === "guide"
        ewfImage: window.view === "source" && window.result !== null && Theme.isEwf(window.result.source)
        onGrantAdmin: window.grantAdmin()
        onShowJob: (path, tab) => window.showJob(path, tab)
        onSettingsWanted: section => settingsDialog.show(section)
    }

    // Closing while a scan runs: the engine stops it (PhotoRec notes where), so ask.
    property bool closeAnyway: false
    onClosing: close => {
        if (Engine.jobRunning && !window.closeAnyway) {
            close.accepted = false
            quitDialog.open()
        }
    }

    Dialog {
        id: quitDialog
        anchors.centerIn: parent
        modal: true
        // A search; files being saved or copied; or a partition being read (deleted NTFS
        // files, a list of every file).
        readonly property var kinds: Engine.jobs.filter(j => j.state !== "finished" && j.kind !== "preview").map(j => j.kind)
        readonly property bool scanning: kinds.indexOf("deep-scan") >= 0
        readonly property string doing: scanning ? "scan" : kinds.indexOf("save") >= 0 ? "save"
                                      : kinds.indexOf("copy") >= 0 ? "copy"
                                      : kinds.indexOf("partition-search") >= 0 ? "search"
                                      : kinds.indexOf("image") >= 0 ? "image"
                                      : kinds.indexOf("repair") >= 0 ? "repair" : "read"
        title: doing === "scan" ? qsTr("A deep scan is running") : doing === "save" ? qsTr("Salvor is saving files")
             : doing === "copy" ? qsTr("Salvor is copying files") : doing === "search" ? qsTr("A partition search is running")
             : doing === "image" ? qsTr("Salvor is copying a drive to an image")
             : doing === "repair" ? qsTr("TestDisk is preparing a repair")
             : qsTr("Salvor is reading a partition")
        padding: 20
        width: Math.min(460, window.width - 40)
        // Kept going (or Escape): a "Restart Salvor" that led here waits for another go.
        onClosed: {
            if (!window.closeAnyway)
                Desktop.restartWhenClosed(false)
        }
        background: Rectangle {
            radius: 6
            color: Theme.surface
            border.width: 1
            border.color: Theme.line
        }
        header: Text {
            leftPadding: 20
            topPadding: 18
            text: quitDialog.title
            font.family: Theme.sans
            font.pixelSize: 16
            font.weight: Font.DemiBold
            color: Theme.text
        }
        contentItem: Text {
            text: quitDialog.doing === "scan" ? qsTr("Closing Salvor stops it. The files it found so far are kept.")
                : quitDialog.doing === "save" ? qsTr("Closing Salvor stops it. The files saved so far are kept.")
                : quitDialog.doing === "copy" ? qsTr("Closing Salvor stops it. The files copied so far are kept.")
                : quitDialog.doing === "search" ? qsTr("Closing Salvor stops it, and what it found so far is lost. Nothing has been written.")
                : quitDialog.doing === "image" ? qsTr("Closing Salvor stops it. What's copied so far is kept, and you can carry it on later from Create image.")
                : quitDialog.doing === "repair" ? qsTr("Closing Salvor stops it. Nothing has been written to the drive.")
                : qsTr("Closing Salvor stops it.")
            font.family: Theme.sans
            font.pixelSize: 14
            color: Theme.text2
            wrapMode: Text.Wrap
        }
        footer: Row {
            leftPadding: 20
            rightPadding: 20
            bottomPadding: 18
            spacing: 10
            layoutDirection: Qt.RightToLeft
            SButton {
                text: quitDialog.doing === "scan" ? qsTr("Stop the scan and close") : quitDialog.doing === "save" ? qsTr("Stop saving and close")
                    : quitDialog.doing === "copy" ? qsTr("Stop copying and close") : quitDialog.doing === "search" ? qsTr("Stop the search and close")
                    : qsTr("Stop and close")
                onClicked: {
                    window.closeAnyway = true
                    quitDialog.close()
                    window.close()
                }
            }
            SButton {
                kind: "quiet"
                text: quitDialog.doing === "scan" ? qsTr("Keep scanning") : quitDialog.doing === "save" ? qsTr("Keep saving")
                    : quitDialog.doing === "copy" ? qsTr("Keep copying") : quitDialog.doing === "search" ? qsTr("Keep searching")
                    : qsTr("Keep going")
                onClicked: quitDialog.close()
            }
        }
    }

    RowLayout {
        anchors.fill: parent
        spacing: 0

        // The guide has its own list of drives.
        SourcesPanel {
            id: sources
            visible: window.view !== "guide"
            Layout.fillHeight: true
            Layout.preferredWidth: 272
            currentPath: window.view === "source" ? window.currentPath : ""
            onOpen: path => window.openSource(path)
            onOpenImage: imageDialog.open()
            onRefresh: window.refreshDrives()
        }
        Rectangle {
            visible: window.view !== "guide"
            Layout.fillHeight: true
            implicitWidth: 1
            color: Theme.line
        }

        StackLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            currentIndex: window.view === "guide" ? 0 : (window.view === "pick" ? 1 : 2)

            GuidePage {
                id: guide
                onSkip: window.leaveGuide("")
                onLeave: tab => window.leaveGuide(tab)
                onNoted: text => activityDrawer.note(text)
            }
            PickSourcePage {
                tabTitle: window.pendingTab.length > 0 ? Theme.tab(window.pendingTab).title : ""
                onGuide: window.view = "guide"
            }
            SourcePage {
                id: sourcePage
                path: window.currentPath
                result: window.result
                loading: window.opening
                error: window.openError
                tab: window.tab
                highlight: window.highlight
                listed: window.listedSource(window.currentPath)
                onTabChosen: id => {
                    window.tab = id
                    window.highlight = ""
                }
                onCopied: toast.show(qsTr("Drive report copied"))
                onRetry: window.openSource(window.currentPath)
                onOpenWanted: file => window.openSource(file)
                onIdentify: paths => identifyDialog.show(paths)
                onFixVideo: path => fixVideoDialog.show(path, window.currentPath)
                onSettingsWanted: section => settingsDialog.show(section)
                onChangeTable: if (window.result !== null) tableDialog.show(window.result)
                onNoted: (text, toastToo) => {
                    activityDrawer.note(text)
                    if (toastToo)
                        toast.show(text)
                }
            }
        }
    }

    Toast {
        id: toast
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: 18
        z: 5
    }

    FileDialog {
        id: imageDialog
        title: qsTr("Open a disk image")
        nameFilters: Engine.imageNameFilters
        onAccepted: window.openSource(Desktop.localPath(selectedFile))
    }

    SettingsDialog { id: settingsDialog }
    IdentifyDialog { id: identifyDialog }
    FixVideoDialog { id: fixVideoDialog }
    // Read the drive again, the way just chosen.
    TableTypeDialog {
        id: tableDialog
        onChosen: window.openSource(window.currentPath)
    }
    ActivityDrawer {
        id: activityDrawer
        onShowJob: (path, tab) => window.showJob(path, tab)
        onSettingsWanted: section => settingsDialog.show(section)
        // Put back: the drive is read again if it's the one on show.
        onUndone: (path, text, ok) => {
            activityDrawer.note(text)
            toast.show(text)
            if (ok && path === window.currentPath && window.view === "source")
                window.openSource(path)
        }
        y: window.header.height
        height: window.height - window.header.height - window.footer.height
    }
    HelpMenu {
        id: helpMenu
        onAbout: settingsDialog.show("about")
        onGuide: window.view = "guide"
        onFixVideo: keyboard => fixVideoDialog.show("", window.currentPath, helpMenu.parent, keyboard)
        // Focus goes back to the Help button when it closes.
        onCommandLine: keyboard => commandLineDialog.show(helpMenu.parent, keyboard)
        onUserGuide: keyboard => window.showUserGuide(helpMenu.parent, keyboard)
    }
    CommandLineDialog { id: commandLineDialog }
    UserGuideDialog { id: userGuideDialog }
    Shortcut {
        sequence: "F1"
        // Also over Settings and the other windows, so it opens at their page.
        context: Qt.ApplicationShortcut
        onActivated: window.showUserGuide(null, true)
    }

    Shortcut {
        sequence: "Ctrl+K"
        context: Qt.ApplicationShortcut
        onActivated: topBar.focusSearch()
    }
    Shortcut {
        sequence: "Ctrl+,"
        onActivated: settingsDialog.show()
    }
    Shortcut {
        sequence: "F5"
        onActivated: window.refreshDrives()
    }
}
