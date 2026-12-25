pragma ComponentBehavior: Bound
// One drive or image file: its name and facts, the partition map, and a tab for
// each thing you can do with it.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Salvor

Rectangle {
    id: page
    property string path: ""
    // The open_source reply (docs/protocol.md); null while it's being read.
    property var result: null
    property bool loading: false
    property string error: ""
    property string tab: "overview"
    // A feature chosen in search, highlighted on its tab.
    property string highlight: ""
    property int selectedIndex: -1
    // What the sources panel knows about this drive before it's opened.
    property var listed: null
    signal tabChosen(string tab)
    signal copied()
    signal retry()
    // Open a file as a source (an image just made).
    signal openWanted(string file)
    // Identify files, on these files or folders (none: the person chooses).
    signal identify(var paths)
    signal fixVideo(string path)
    // Overview → Partition table → Change…
    signal changeTable()
    // A line for Activity from a tab, and whether it's worth a toast too.
    signal noted(string text, bool toast)
    // Settings at a section, e.g. "safety" (read-only mode is turned off there).
    signal settingsWanted(string section)
    color: Theme.surface

    readonly property var source: result ? result.source : listed

    onPathChanged: {
        selectedIndex = -1
        filesTab.found = null
    }
    // Screenshot aid: SALVOR_DEV_PARTITION picks a partition by its number once open.
    property bool devPicked: false
    onResultChanged: {
        // Read again (after a write, say): a found partition is in the table now, or gone;
        // one at an offset may be somewhere else when the drive is read another way.
        filesTab.found = null
        repairTab.found = null
        const dev = Desktop.devOption("partition")
        if (result && dev.length > 0 && !devPicked) {
            devPicked = true
            selectedIndex = Number(dev)
        }
    }

    // One tab sending you to another. Its button goes with the tab, so focus follows to the
    // new tab's own button (with the ring if a key pressed it). Create image comes only from
    // an E01's "Make a plain copy…", which copies the whole image, not the part chosen.
    property int focusReason: Qt.OtherFocusReason
    function goTo(to) {
        const f = page.Window.activeFocusItem
        // A list has no visualFocus of its own: one that takes Tab focus had keys pressed in it.
        focusReason = f !== null && (f.visualFocus === true || (f.visualFocus === undefined && f.activeFocusOnTab))
            ? Qt.TabFocusReason : Qt.OtherFocusReason
        if (to === "create-image")
            selectedIndex = -1
        page.tabChosen(to)
    }
    onTabChanged: Qt.callLater(() => {
        const reason = focusReason
        focusReason = Qt.OtherFocusReason
        const f = page.Window.activeFocusItem
        if (!page.visible || (f !== null && f.visible && f.activeFocusOnTab))
            return
        for (let i = 0; i < tabRepeater.count; ++i) {
            const b = tabRepeater.itemAt(i)
            if (b !== null && b.current) {
                b.forceActiveFocus(reason)
                return
            }
        }
        if (diskToolsTab.current)
            diskToolsTab.forceActiveFocus(reason)
    })

    // Skip the guide: the part of the drive, and the Deep scan settings, it chose.
    function applyGuide(choices) {
        selectedIndex = choices.partIndex
        deepScanTab.applyGuide(choices)
    }

    component PageTab: AbstractButton {
        id: tabButton
        HandCursor {}
        property var entry: ({})
        readonly property bool current: page.tab === entry.id
        hoverEnabled: true
        padding: 10
        leftPadding: 12
        rightPadding: 12
        Accessible.role: Accessible.PageTab
        Accessible.name: entry.title
        Accessible.selected: current
        onClicked: page.tabChosen(entry.id)
        contentItem: Text {
            text: tabButton.entry.title
            font.family: Theme.sans
            font.pixelSize: 14
            font.weight: tabButton.current ? Font.DemiBold : Font.Normal
            color: tabButton.current || tabButton.hovered ? Theme.text : Theme.text2
        }
        background: Item {
            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: 2
                color: Theme.accent
                visible: tabButton.current
            }
            Rectangle {
                anchors.fill: parent
                anchors.margins: 2
                radius: 3
                color: "transparent"
                border.width: 2
                border.color: Theme.focus
                visible: tabButton.visualFocus
            }
        }
    }

    // Scrolls so top to bottom shows (top first, if they don't fit), as focus moves there:
    // focus alone doesn't scroll the page. A moment later, once the layout has placed
    // what just appeared.
    function reveal(top, bottom) {
        revealTimer.top = top
        revealTimer.bottom = bottom
        revealTimer.restart()
    }
    Timer {
        id: revealTimer
        property Item top: null
        property Item bottom: null
        interval: 80
        onTriggered: {
            const flick = scroll.contentItem as Flickable
            if (flick === null || top === null || bottom === null || !top.visible)
                return
            const y0 = top.mapToItem(flick.contentItem, 0, 0).y - 16
            const y1 = bottom.mapToItem(flick.contentItem, 0, bottom.height).y + 16
            let y = flick.contentY
            if (y1 > y + flick.height)
                y = y1 - flick.height
            if (y0 < y)
                y = y0
            flick.contentY = Math.max(0, Math.min(y, flick.contentHeight - flick.height))
        }
    }

    ScrollView {
        id: scroll
        anchors.fill: parent
        contentWidth: availableWidth
        clip: true

        ColumnLayout {
            x: 28
            width: scroll.availableWidth - 56
            spacing: 0

            Item { implicitHeight: 20 }

            // ---- name, facts and partition table ---------------------------------
            RowLayout {
                Layout.fillWidth: true
                spacing: 18
                Text {
                    Layout.alignment: Qt.AlignBaseline
                    // The name keeps its room; the facts beside it give way first.
                    Layout.minimumWidth: Math.min(implicitWidth, 280)
                    Layout.preferredWidth: implicitWidth
                    Layout.maximumWidth: 480
                    text: page.source ? Theme.sourceName(page.source) : Desktop.fileName(page.path)
                    font.family: Theme.sans
                    font.pixelSize: 22
                    font.weight: Font.DemiBold
                    color: Theme.text
                    elide: Text.ElideMiddle
                    Accessible.role: Accessible.Heading
                }
                Text {
                    Layout.alignment: Qt.AlignBaseline
                    Layout.fillWidth: true
                    Layout.minimumWidth: 60
                    Layout.preferredWidth: implicitWidth
                    text: {
                        const s = page.source
                        if (!s)
                            return page.path
                        const bits = [Theme.bytes(s.size)]
                        if (!s.image && Theme.busLabel(s.bus).length > 0)
                            bits.push(Theme.busLabel(s.bus))
                        if (s.sector_size)
                            bits.push(qsTr("%1-byte sectors").arg(s.sector_size))
                        bits.push(s.path)
                        return bits.join(" · ")
                    }
                    font.family: Theme.mono
                    font.pixelSize: 12
                    color: Theme.text2
                    elide: Text.ElideMiddle
                }
                Text {
                    Layout.alignment: Qt.AlignBaseline
                    visible: page.result !== null
                    textFormat: Text.StyledText
                    // Read another way than TestDisk's (Disk tools), every tab is: said here,
                    // where the line isn't cut short.
                    text: page.result
                        ? qsTr("Partition table <b>%1</b>, %2").arg(Theme.tableText(page.result.table))
                              .arg(page.result.table.chosen ? qsTr("your choice")
                                   : (page.result.table.detected ? qsTr("detected") : qsTr("guessed")))
                          + (page.source && Object.keys(Engine.chosenDisk(page.source)).length > 0
                             ? " · " + qsTr("read as set in Disk tools") : "")
                        : ""
                    font.family: Theme.sans
                    font.pixelSize: 13
                    color: Theme.text2
                    linkColor: Theme.text
                    ToolTip.visible: tableHover.hovered && page.result !== null && (!page.result.table.detected || page.result.table.chosen)
                    ToolTip.delay: 500
                    ToolTip.text: page.result && page.result.table.chosen
                        ? qsTr("You chose this type on the Overview tab, and every tab reads the drive this way.")
                        : qsTr("TestDisk didn't recognise a partition table, so it assumed this type. Partition search works either way.")
                    HoverHandler { id: tableHover }
                }
            }

            // ---- the map ------------------------------------------------------------
            // On the Partitions tab, the list there: found partitions drawn as found.
            PartitionMap {
                Layout.fillWidth: true
                Layout.topMargin: 14
                visible: page.result !== null
                result: page.tab === "partitions" && partitionsTab.mapResult !== null ? partitionsTab.mapResult : page.result
                selectedIndex: page.selectedIndex
                onPartitionClicked: index => page.selectedIndex = page.selectedIndex === index ? -1 : index
            }

            // While the drive is being read, a plain strip where the map will be.
            Rectangle {
                Layout.fillWidth: true
                Layout.topMargin: 14
                implicitHeight: 50
                visible: page.result === null
                radius: 3
                color: Theme.field
                border.width: 1
                border.color: page.error.length > 0 ? Theme.line : Theme.mapLine
                Text {
                    anchors.centerIn: parent
                    text: page.loading ? qsTr("Reading the partition table…") : ""
                    font.family: Theme.mono
                    font.pixelSize: 12
                    color: Theme.text2
                }
            }

            // ---- tabs ---------------------------------------------------------------
            Item {
                Layout.fillWidth: true
                Layout.topMargin: 16
                implicitHeight: tabRow.implicitHeight

                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: 1
                    color: Theme.line
                }

                RowLayout {
                    id: tabRow
                    width: parent.width
                    spacing: 2
                    Accessible.role: Accessible.PageTabList
                    Accessible.name: qsTr("Tools for this drive")

                    Repeater {
                        id: tabRepeater
                        model: Theme.tabs.slice(0, Theme.tabs.length - 1)
                        delegate: PageTab {
                            required property var modelData
                            entry: modelData
                        }
                    }
                    // Disk tools sits apart, at the right.
                    Item { Layout.fillWidth: true }
                    PageTab {
                        id: diskToolsTab
                        entry: Theme.tabs[Theme.tabs.length - 1]
                    }
                }
            }

            // ---- the tab's page -------------------------------------------------------
            Item { implicitHeight: 18 }

            Callout {
                Layout.fillWidth: true
                visible: page.error.length > 0
                tone: "warn"
                title: qsTr("Salvor couldn't read this drive")
                text: page.error
                SButton {
                    text: qsTr("Try again")
                    onClicked: page.retry()
                }
            }

            OverviewTab {
                Layout.fillWidth: true
                visible: page.tab === "overview" && page.result !== null
                result: page.result
                selectedIndex: page.selectedIndex
                highlight: page.highlight
                onSelect: index => page.selectedIndex = page.selectedIndex === index ? -1 : index
                onCopied: page.copied()
                onChangeTable: page.changeTable()
                onOpenTab: tab => page.goTo(tab)
            }

            PartitionsTab {
                id: partitionsTab
                Layout.fillWidth: true
                visible: page.tab === "partitions" && page.result !== null
                path: page.path
                result: page.result
                selectedIndex: page.selectedIndex
                highlight: page.highlight
                onSelect: index => page.selectedIndex = page.selectedIndex === index ? -1 : index
                onOpenTab: tab => page.goTo(tab)
                onBrowse: part => {
                    // One the table has is browsed as it is; a found one as the search gave it.
                    filesTab.found = part.found ? part : null
                    page.selectedIndex = part.index
                    page.goTo("files")
                }
                onNoted: (text, toast) => page.noted(text, toast)
                onReopen: page.retry()
                onSettingsWanted: section => page.settingsWanted(section)
                onRevealWanted: (top, bottom) => page.reveal(top, bottom)
            }

            DeepScanTab {
                id: deepScanTab
                Layout.fillWidth: true
                visible: page.tab === "deep-scan" && page.result !== null
                path: page.path
                result: page.result
                selectedIndex: page.selectedIndex
                highlight: page.highlight
                onSelect: index => page.selectedIndex = index
                onIdentify: paths => page.identify(paths)
                onFixVideo: path => page.fixVideo(path)
            }

            FilesTab {
                id: filesTab
                Layout.fillWidth: true
                visible: page.tab === "files" && page.result !== null
                path: page.path
                result: page.result
                selectedIndex: page.selectedIndex
                highlight: page.highlight
                onSelect: index => page.selectedIndex = index
                onOpenTab: tab => page.goTo(tab)
                onReopen: page.retry()
            }

            RepairTab {
                id: repairTab
                Layout.fillWidth: true
                visible: page.tab === "repair" && page.result !== null
                path: page.path
                result: page.result
                selectedIndex: page.selectedIndex
                highlight: page.highlight
                onSelect: index => page.selectedIndex = index
                onOpenTab: tab => page.goTo(tab)
                onReopen: page.retry()
                onNoted: (text, toast) => page.noted(text, toast)
                onSettingsWanted: section => page.settingsWanted(section)
                onRevealWanted: (top, bottom) => page.reveal(top, bottom)
            }

            CreateImageTab {
                Layout.fillWidth: true
                visible: page.tab === "create-image" && page.result !== null
                path: page.path
                result: page.result
                selectedIndex: page.selectedIndex
                highlight: page.highlight
                onSelect: index => page.selectedIndex = index
                onOpenTab: tab => page.goTo(tab)
                onOpenWanted: file => page.openWanted(file)
                onNoted: (text, toast) => page.noted(text, toast)
                onSettingsWanted: section => page.settingsWanted(section)
                onRevealWanted: (top, bottom) => page.reveal(top, bottom)
            }

            DiskToolsTab {
                Layout.fillWidth: true
                visible: page.tab === "disk-tools"
                path: page.path
                result: page.result
                highlight: page.highlight
                onIdentify: paths => page.identify(paths)
                onFixVideo: path => page.fixVideo(path)
                onReopen: page.retry()
                // A partition at a place given by hand: Files and Repair take it as they
                // take one a search found.
                onBrowse: part => {
                    filesTab.found = part
                    page.selectedIndex = part.index
                    page.goTo("files")
                }
                onRepair: part => {
                    repairTab.found = part
                    page.selectedIndex = part.index
                    page.goTo("repair")
                }
                onNoted: (text, toast) => page.noted(text, toast)
                onRevealWanted: (top, bottom) => page.reveal(top, bottom)
            }

            ComingTab {
                Layout.fillWidth: true
                visible: ["overview", "partitions", "files", "deep-scan", "repair", "create-image", "disk-tools"].indexOf(page.tab) < 0
                tab: Theme.tab(page.tab)
                highlight: page.highlight
            }

            Item { implicitHeight: 28 }
        }
    }
}
