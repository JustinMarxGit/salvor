pragma ComponentBehavior: Bound
// Help → User guide (F1): docs/guide, built in (UserGuide), opened at the page for where
// you are. Laid out like Settings: the pages on the left, with the open page's sections
// under it to jump to, and the page on the right, drawn in Salvor's own type a block at a
// time, so headings are headings and list items list items to a screen reader.
//
// Keys: Tab stops at the page list's current entry, the page and Close. In the list, Up
// and Down go through the pages and sections, Enter or Space goes into the page. In the
// page, Up and Down move a block at a time (a screen reader reads each), Page Up, Page
// Down, Space, Home and End scroll.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Salvor

Popup {
    id: dialog
    property string file: "README.md"
    readonly property var pages: UserGuide.pages
    // Links in underlined ink, as elsewhere in Salvor: orange marks where you are.
    readonly property var blocks: UserGuide.blocks(file, Theme.mono, Theme.text)
    readonly property bool hasTitle: blocks.length > 0 && blocks[0].kind === "h1"
    // Below the title: headings and paragraphs one by one, the items of a list together.
    readonly property var groups: {
        const out = []
        for (const b of blocks) {
            if (b.kind === "h1")
                continue
            const item = b.kind === "li" || b.kind === "ol"
            const last = out.length > 0 ? out[out.length - 1] : null
            if (item && last && last.kind === "list" && last.ordered === (b.kind === "ol"))
                last.items.push(b)
            else if (item)
                out.push({ kind: "list", ordered: b.kind === "ol", items: [b] })
            else
                out.push(b)
        }
        return out
    }
    // The page list: every page, and under the open one its sections (its ## headings).
    readonly property var entries: {
        const out = []
        for (const p of pages) {
            out.push({ kind: "page", file: p.file, title: p.title, group: p.group, at: -1 })
            if (p.file !== file)
                continue
            groups.forEach((g, i) => {
                if (g.kind === "h2")
                    out.push({ kind: "section", file: p.file, title: g.plain, group: p.group, at: i })
            })
        }
        return out
    }
    // The entry Tab stops at, and Up and Down move from.
    property int navAt: 0
    // What had focus before, to go back to when it closes (WCAG 2.4.3).
    property Item opener: null
    property bool keys: false

    // page: a file of docs/guide (README.md when not given); from: what to give focus back
    // to; keyboard: opened from the keyboard, so focus shows at once.
    function show(page, from, keyboard) {
        opener = from || (parent ? parent.Window.activeFocusItem : null)
        keys = keyboard === true
        go(page || "README.md")
        open()
    }
    function go(page) {
        file = page
        flick.contentY = 0
        navAt = Math.max(0, entries.findIndex(e => e.kind === "page" && e.file === file))
    }
    // An entry of the page list: a page opens, a section scrolls to its heading.
    function choose(index) {
        const entry = entries[index]
        if (entry.kind === "page") {
            go(entry.file)
        } else {
            navAt = index
            const heading = groupRepeater.itemAt(entry.at)
            if (heading)
                flick.contentY = Math.max(0, Math.min(flick.contentHeight - flick.height, heading.y + column.y))
        }
    }
    // Up and Down in the page list; the list is rebuilt when a page opens, so focus
    // follows once it has been.
    function step(by) {
        const index = navAt + by
        if (index < 0 || index >= entries.length)
            return
        choose(index)
        Qt.callLater(focusEntry)
    }
    function focusEntry() {
        nav.positionViewAtIndex(navAt, ListView.Contain)
        const item = nav.itemAtIndex(navAt)
        if (item)
            item.forceActiveFocus(Qt.TabFocusReason)
    }
    // Enter or Space on an entry: open it and go into the page, at its heading for a section.
    function enter(index) {
        choose(index)
        const entry = entries[navAt]
        const heading = entry && entry.kind === "section" ? groupRepeater.itemAt(entry.at) : null
        if (heading)
            heading.units()[0].forceActiveFocus(Qt.TabFocusReason)
        else
            page.forceActiveFocus(Qt.TabFocusReason)
    }

    // The blocks of the page in reading order (each the Text a screen reader reads).
    function units() {
        const out = []
        for (let i = 0; i < groupRepeater.count; ++i) {
            const group = groupRepeater.itemAt(i)
            if (group)
                out.push(...group.units())
        }
        return out
    }
    // Up and Down in the page: the next or previous block, from the first one in view.
    function read(by) {
        const list = units()
        let at = list.findIndex(u => u.activeFocus)
        if (at < 0)
            at = list.findIndex(u => u.mapToItem(flick.contentItem, 0, 0).y + u.height > flick.contentY + 4)
        else
            at += by
        if (at < 0 || at >= list.length)
            return
        list[at].forceActiveFocus(Qt.TabFocusReason)
        reveal(list[at])
    }
    function reveal(item) {
        const top = item.mapToItem(flick.contentItem, 0, 0).y
        const bottom = top + item.height
        const end = Math.max(0, flick.contentHeight - flick.height)
        if (top - 16 < flick.contentY)
            flick.contentY = Math.max(0, top - 16)
        else if (bottom + 16 > flick.contentY + flick.height)
            flick.contentY = Math.min(end, bottom + 16 - flick.height)
    }
    function scrollBy(dy) {
        flick.contentY = Math.max(0, Math.min(flick.contentHeight - flick.height, flick.contentY + dy))
    }

    modal: true
    focus: true
    anchors.centerIn: Overlay.overlay
    width: Math.min(1040, (parent ? parent.width : 1100) - 60)
    height: (parent ? parent.height : 800) - 60
    padding: 0
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    Overlay.modal: Rectangle { color: Theme.scrim }
    // Focus starts on the page itself, so the arrow keys work straight away.
    onOpened: page.forceActiveFocus(keys ? Qt.TabFocusReason : Qt.OtherFocusReason)
    onClosed: {
        if (opener && opener.visible)
            opener.forceActiveFocus(keys ? Qt.TabFocusReason : Qt.OtherFocusReason)
        opener = null
    }
    background: Rectangle {
        radius: 6
        color: Theme.surface
        border.width: 1
        border.color: Theme.frameLine
    }

    // A heading, paragraph or list item. gap: the space above it.
    component Block: Item {
        id: block
        required property var info
        property int number: 0
        property real gap: 0
        readonly property string kind: info.kind
        readonly property bool item: kind === "li" || kind === "ol"
        readonly property alias unit: words
        width: column.width
        implicitHeight: gap + words.implicitHeight
        Text {
            visible: block.item
            // Plain text sits 2 px higher than the rich text beside it at the same line height.
            y: words.y + (block.kind === "ol" ? 2 : 0)
            width: 22
            text: block.kind === "ol" ? block.number + "." : "•"
            font: words.font
            lineHeightMode: Text.FixedHeight
            lineHeight: words.lineHeight
            color: Theme.text3
            Accessible.ignored: true
        }
        Text {
            id: words
            x: block.item ? 22 : 0
            y: block.gap
            width: parent.width - x
            text: block.info.text
            textFormat: Text.RichText
            wrapMode: Text.Wrap
            font.family: Theme.sans
            font.pixelSize: block.kind === "h2" ? 18 : block.kind === "h3" ? 15 : 14
            font.weight: block.kind === "h2" || block.kind === "h3" ? Font.DemiBold : Font.Normal
            lineHeightMode: Text.FixedHeight
            lineHeight: block.kind === "h2" ? 24 : 21
            color: Theme.text
            Accessible.role: block.kind.startsWith("h") ? Accessible.Heading
                             : block.item ? Accessible.ListItem : Accessible.StaticText
            Accessible.name: (block.kind === "ol" ? block.number + ". " : "") + block.info.plain
            onLinkActivated: link => {
                if (/^[a-z-]+\.md$/i.test(link))
                    dialog.go(link)
                else
                    Qt.openUrlExternally(link)
            }
            HoverHandler {
                enabled: words.hoveredLink.length > 0
                cursorShape: Qt.PointingHandCursor
            }
            // Where Up and Down in the page have got to.
            Rectangle {
                anchors.fill: parent
                anchors.margins: -4
                radius: 4
                color: "transparent"
                border.width: 2
                border.color: Theme.focus
                visible: words.activeFocus
            }
        }
    }

    contentItem: RowLayout {
        spacing: 0

        // ---- the pages ----------------------------------------------------------------------
        Rectangle {
            Layout.fillHeight: true
            Layout.preferredWidth: 220
            color: Theme.panel
            topLeftRadius: 6
            bottomLeftRadius: 6

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 12
                anchors.topMargin: 18
                spacing: 8

                SectionLabel {
                    Layout.leftMargin: 8
                    text: qsTr("User guide")
                }
                ListView {
                    id: nav
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    spacing: 2
                    boundsBehavior: Flickable.StopAtBounds
                    model: dialog.entries
                    Accessible.role: Accessible.PageTabList
                    Accessible.name: qsTr("Pages of the user guide")
                    ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
                    delegate: AbstractButton {
                        id: entry
                        HandCursor {}
                        required property var modelData
                        required property int index
                        readonly property bool section: modelData.kind === "section"
                        readonly property bool current: section ? dialog.navAt === index : modelData.file === dialog.file
                        // A hairline between the start pages, the tabs' pages and the rest.
                        readonly property bool divider: index > 0 && dialog.entries[index - 1].group !== modelData.group
                        width: ListView.view.width
                        focusPolicy: index === dialog.navAt ? Qt.StrongFocus : Qt.NoFocus
                        hoverEnabled: true
                        topInset: divider ? 13 : 0
                        topPadding: topInset + (section ? 4 : 8)
                        bottomPadding: section ? 4 : 8
                        leftPadding: section ? 26 : 12
                        rightPadding: 8
                        Accessible.role: section ? Accessible.Link : Accessible.PageTab
                        Accessible.name: modelData.title
                        Accessible.description: section ? qsTr("Section of this page") : ""
                        Accessible.selected: !section && current
                        // From the keyboard (Space, or Enter), into the page as well.
                        onClicked: visualFocus ? dialog.enter(index) : dialog.choose(index)
                        Keys.onUpPressed: dialog.step(-1)
                        Keys.onDownPressed: dialog.step(1)
                        contentItem: Text {
                            text: entry.modelData.title
                            font.family: Theme.sans
                            font.pixelSize: entry.section ? 13 : 14
                            font.weight: entry.current && !entry.section ? Font.DemiBold : Font.Normal
                            color: entry.section && !entry.current ? Theme.text2 : Theme.text
                            wrapMode: Text.Wrap
                        }
                        background: Rectangle {
                            radius: 4
                            color: entry.current && !entry.section ? Theme.selected
                                   : entry.hovered ? Theme.panelHover : "transparent"
                            border.width: entry.visualFocus ? 2 : 0
                            border.color: Theme.focus
                            Rectangle {
                                visible: entry.current
                                width: entry.section ? 2 : 3
                                x: entry.section ? 14 : 0
                                height: parent.height
                                radius: 1
                                color: Theme.accent
                            }
                        }
                        Rectangle {
                            visible: entry.divider
                            x: 8
                            y: 6
                            width: parent.width - 16
                            height: 1
                            color: Theme.line
                        }
                    }
                }
                Text {
                    Layout.fillWidth: true
                    Layout.leftMargin: 8
                    text: qsTr("The guide is in English. It's also on GitHub, to read in a browser or print.")
                    font.family: Theme.sans
                    font.pixelSize: 12
                    color: Theme.text3
                    wrapMode: Text.Wrap
                }
                SButton {
                    Layout.leftMargin: 8
                    Layout.bottomMargin: 6
                    kind: "link"
                    text: qsTr("Open this page on GitHub")
                    Accessible.description: qsTr("Opens github.com in your browser")
                    onClicked: Qt.openUrlExternally("https://github.com/JustinMarxGit/salvor/blob/main/docs/guide/" + dialog.file)
                }
            }
        }
        Rectangle {
            Layout.fillHeight: true
            implicitWidth: 1
            color: Theme.line
        }

        // ---- the page -----------------------------------------------------------------------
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
                    text: dialog.hasTitle ? dialog.blocks[0].text : qsTr("User guide")
                    textFormat: Text.RichText
                    font.family: Theme.sans
                    font.pixelSize: 20
                    font.weight: Font.DemiBold
                    color: Theme.text
                    wrapMode: Text.Wrap
                    Accessible.role: Accessible.Heading
                    Accessible.name: dialog.hasTitle ? dialog.blocks[0].plain : text
                }
                AbstractButton {
                    id: closeButton
                    HandCursor {}
                    implicitWidth: 34
                    implicitHeight: 34
                    hoverEnabled: true
                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("Close the user guide")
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

            Control {
                id: page
                Layout.fillWidth: true
                Layout.fillHeight: true
                focusPolicy: Qt.StrongFocus
                padding: 0
                Accessible.role: Accessible.Document
                Accessible.name: dialog.hasTitle ? dialog.blocks[0].plain : ""
                Accessible.description: qsTr("Up and Down read it a part at a time")
                Keys.onUpPressed: dialog.read(-1)
                Keys.onDownPressed: dialog.read(1)
                Keys.onPressed: event => {
                    const pageStep = flick.height - 60
                    if (event.key === Qt.Key_PageDown || (event.key === Qt.Key_Space && !(event.modifiers & Qt.ShiftModifier)))
                        dialog.scrollBy(pageStep)
                    else if (event.key === Qt.Key_PageUp || event.key === Qt.Key_Space)
                        dialog.scrollBy(-pageStep)
                    else if (event.key === Qt.Key_Home)
                        flick.contentY = 0
                    else if (event.key === Qt.Key_End)
                        dialog.scrollBy(flick.contentHeight)
                    else
                        return
                    event.accepted = true
                    // Up and Down carry on from what's now in view.
                    if (!page.activeFocus)
                        page.forceActiveFocus(Qt.TabFocusReason)
                }

                contentItem: Flickable {
                    id: flick
                    contentHeight: column.implicitHeight + 48
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds
                    ScrollBar.vertical: ScrollBar {
                        policy: flick.contentHeight > flick.height ? ScrollBar.AlwaysOn : ScrollBar.AsNeeded
                        topPadding: 6
                        bottomPadding: 6
                        rightPadding: 2
                    }

                    Column {
                        id: column
                        x: 28
                        y: 8
                        // About 75 characters a line, comfortable to read.
                        width: Math.min(flick.width - 56, 540)

                        Text {
                            visible: dialog.blocks.length === 0
                            width: parent.width
                            topPadding: 6
                            text: qsTr("This page couldn't be read from Salvor's own files. Open it on GitHub instead, with the link at the bottom left.")
                            font.family: Theme.sans
                            font.pixelSize: 14
                            color: Theme.text2
                            wrapMode: Text.Wrap
                        }
                        Repeater {
                            id: groupRepeater
                            model: dialog.groups
                            delegate: Column {
                                id: group
                                required property var modelData
                                required property int index
                                readonly property bool list: modelData.kind === "list"
                                readonly property string before: index > 0
                                    ? (dialog.groups[index - 1].kind === "list" ? "li" : dialog.groups[index - 1].kind) : ""
                                // Space above: more before a heading, less after one.
                                readonly property real gap: index === 0 ? 4
                                    : modelData.kind === "h2" ? 28 : modelData.kind === "h3" ? 18
                                    : before === "h2" ? 8 : before === "h3" ? 6 : 12
                                function units() {
                                    if (!list)
                                        return [single.unit]
                                    const out = []
                                    for (let i = 0; i < items.count; ++i)
                                        out.push(items.itemAt(i).unit)
                                    return out
                                }
                                width: column.width
                                Accessible.role: list ? Accessible.List : Accessible.NoRole
                                Accessible.ignored: !list
                                Block {
                                    id: single
                                    visible: !group.list
                                    height: visible ? implicitHeight : 0
                                    info: group.list ? { kind: "p", text: "", plain: "" } : group.modelData
                                    gap: group.gap
                                }
                                Repeater {
                                    id: items
                                    model: group.list ? group.modelData.items : []
                                    delegate: Block {
                                        required property var modelData
                                        required property int index
                                        info: modelData
                                        number: modelData.number || 0
                                        gap: index === 0 ? group.gap : 6
                                    }
                                }
                            }
                        }
                    }
                }
                background: Rectangle {
                    color: "transparent"
                    Rectangle {
                        anchors.fill: parent
                        anchors.margins: 2
                        radius: 4
                        color: "transparent"
                        border.width: 2
                        border.color: Theme.focus
                        visible: page.visualFocus
                        z: 1
                    }
                }
            }
        }
    }
}
