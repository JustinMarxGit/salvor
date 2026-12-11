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
    title: result ? qsTr("%1 – Salvor").arg(Theme.sourceName(result.source)) : "Salvor"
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
    palette.highlightedText: "#FFFFFF"
    palette.placeholderText: Theme.text3
    palette.toolTipBase: Theme.dark ? "#ECE9E2" : "#1F1E1B"
    palette.toolTipText: Theme.dark ? "#1F1E1B" : "#FAF9F6"
    palette.light: Theme.field
    palette.midlight: Theme.hover
    palette.mid: Theme.buttonLine
    palette.dark: Theme.text3
    palette.shadow: Theme.mapLine

    // "start" (What happened?), "pick" (choose a drive) or "source" (a drive's page).
    property string view: "start"
    // The tab the guided start or search asked for, used once a drive is chosen.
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
        view = AppSettings.startScreen === "drives" || startupPath.length > 0 ? "pick" : "start"
        // Screenshot aids (SALVOR_DEV_TAB, SALVOR_DEV_PANEL, SALVOR_DEV_SEARCH).
        if (Desktop.devOption("tab").length > 0)
            pendingTab = Desktop.devOption("tab")
        const panel = Desktop.devOption("panel")
        if (panel === "activity")
            activityDrawer.open()
        else if (panel === "help")
            topBar.showHelp()
        else if (panel.startsWith("settings"))
            settingsDialog.show(panel.split(":")[1] || "general")
        if (Desktop.devOption("search").length > 0)
            topBar.search(Desktop.devOption("search"))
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

    // The guided start and search both pick a tab; the drive is always chosen next,
    // so nothing opens on a drive the user didn't mean.
    function chooseTab(tabId) {
        pendingTab = tabId
        view = "pick"
    }

    function goToFeature(feature) {
        const place = feature.place
        const tabId = Theme.tabForPlace(place)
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
            const count = result.partitions.length
            activityDrawer.note(qsTr("Read %1: %2, %3, %4")
                .arg(Theme.sourceName(result.source)).arg(Theme.bytes(result.source.size))
                .arg(Theme.tableText(result.table))
                .arg(count === 1 ? qsTr("1 partition in the table") : qsTr("%1 partitions in the table").arg(count)))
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
                toast.show(qsTr("Drive list refreshed. Drives appear once Salvor has admin access."))
            else if (count === 0)
                toast.show(qsTr("Drive list refreshed: no drives found"))
            else
                toast.show(count === 1 ? qsTr("Drive list refreshed: 1 drive")
                                       : qsTr("Drive list refreshed: %1 drives").arg(count))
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
                window.view = "start"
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

    // The updater saves nothing onto the drive being recovered from.
    Binding {
        target: Updater
        property: "sourcesInUse"
        value: window.view === "source" && window.currentPath.length > 0 ? [window.currentPath] : []
    }

    footer: StatusBar {
        onGrantAdmin: window.grantAdmin()
    }

    RowLayout {
        anchors.fill: parent
        spacing: 0

        SourcesPanel {
            id: sources
            Layout.fillHeight: true
            Layout.preferredWidth: 272
            currentPath: window.view === "source" ? window.currentPath : ""
            onOpen: path => window.openSource(path)
            onOpenImage: imageDialog.open()
            onRefresh: window.refreshDrives()
        }
        Rectangle {
            Layout.fillHeight: true
            implicitWidth: 1
            color: Theme.line
        }

        StackLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            currentIndex: window.view === "start" ? 0 : (window.view === "pick" ? 1 : 2)

            StartPage {
                onChoose: tab => window.chooseTab(tab)
                onSkip: {
                    window.pendingTab = ""
                    window.view = window.currentPath.length > 0 ? "source" : "pick"
                }
            }
            PickSourcePage {
                tabTitle: window.pendingTab.length > 0 ? Theme.tab(window.pendingTab).title : ""
            }
            SourcePage {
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
        nameFilters: [qsTr("Disk images (*.img *.dd *.raw *.bin *.iso *.dsk *.001)"), qsTr("All files (*)")]
        onAccepted: window.openSource(Desktop.localPath(selectedFile))
    }

    SettingsDialog { id: settingsDialog }
    ActivityDrawer {
        id: activityDrawer
        y: window.header.height
        height: window.height - window.header.height - window.footer.height
    }
    HelpMenu {
        id: helpMenu
        onAbout: settingsDialog.show("about")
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
