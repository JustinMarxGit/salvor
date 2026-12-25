pragma ComponentBehavior: Bound
// Help → User guide (F1): docs/guide, built in (UserGuide), opened at the page for where
// you are. Laid out like Settings: the pages on the left, with the open page's sections
// under it to jump to, and the page on the right, drawn in Salvor's own type a block at a
// time, so headings are headings and list items list items to a screen reader.
//
// Keys: Tab stops at the page list's current entry, Open this page on GitHub, Close and
// the page. In the list (a tree), Up and Down go page to page, Right goes into the open
// page's sections and Left back out, Home and End go to the first and last page, Enter or
// Space goes into the page. In the page, Up and Down move a block at a time (a screen
// reader reads each), Return follows the block's link (or offers its links to choose
// from), Page Up, Page Down, Space, Home and End scroll.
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
        navAt = pageAt()
        // A page opened from a link or F1 may be below the list's fold.
        Qt.callLater(() => revealEntry(navAt))
    }
    // Scrolls the page list to an entry; for the open page, with as many of its sections
    // as fit, so Right has somewhere to go that can be seen.
    function revealEntry(index) {
        const entry = entries[index]
        if (entry && entry.kind === "page" && entry.file === file)
            nav.positionViewAtIndex(index + entries.filter(e => e.kind === "section").length, ListView.Contain)
        nav.positionViewAtIndex(index, ListView.Contain)
    }
    // Follows a link of the page: another page of the guide, or a web page in the browser.
    function follow(target, keyboard) {
        if (/^[a-z-]+\.md$/i.test(target)) {
            go(target)
            if (keyboard)
                page.forceActiveFocus(Qt.TabFocusReason)
        } else {
            Qt.openUrlExternally(target)
        }
    }
    // Return on a block: its link, or a choice of its links.
    function openLinks(from, links) {
        if (links.length === 1)
            follow(links[0].target, true)
        else if (links.length > 1)
            linkChooser.show(from, links)
    }
    // Where the open page is in the page list.
    function pageAt() {
        return Math.max(0, entries.findIndex(e => e.kind === "page" && e.file === file))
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
    // The keys of the page list. Opening a page rebuilds the list (its sections move to
    // under it), so focus follows once it has been.
    function moveTo(index) {
        choose(index)
        Qt.callLater(focusEntry)
    }
    // Up and Down on a page: the page before or after it (by: -1 or 1); Home and End: the
    // first or last (to: 0 or pages.length - 1).
    function openPage(to) {
        if (to < 0 || to >= pages.length)
            return
        go(pages[to].file)
        Qt.callLater(focusEntry)
    }
    // Returns whether the key was one of the list's own.
    function navKey(index, key) {
        if (![Qt.Key_Up, Qt.Key_Down, Qt.Key_Left, Qt.Key_Right, Qt.Key_Home, Qt.Key_End].includes(key))
            return false
        const entry = entries[index]
        const at = pages.findIndex(p => p.file === file)
        if (key === Qt.Key_Home || key === Qt.Key_End) {
            openPage(key === Qt.Key_Home ? 0 : pages.length - 1)
        } else if (entry.kind === "page") {
            const next = entries[index + 1]
            if (key === Qt.Key_Up || key === Qt.Key_Down)
                openPage(at + (key === Qt.Key_Up ? -1 : 1))
            else if (key === Qt.Key_Right && next && next.kind === "section")
                moveTo(index + 1)
        } else if (key === Qt.Key_Left) {
            navAt = pageAt()
            Qt.callLater(focusEntry)
        } else if (key === Qt.Key_Up) {
            // From the first section, back up to its page.
            if (entries[index - 1].kind === "section")
                moveTo(index - 1)
            else
                navKey(index, Qt.Key_Left)
        } else if (key === Qt.Key_Down) {
            // From the last section, on to the next page.
            const next = entries[index + 1]
            if (next && next.kind === "section")
                moveTo(index + 1)
            else
                openPage(at + 1)
        }
        return true
    }
    function focusEntry() {
        revealEntry(navAt)
        const item = nav.itemAtIndex(navAt)
        if (!item)
            return
        // A rebuilt list may already have given the entry focus, for no reason a ring
        // shows for: take it off and back, so it's keyboard focus.
        if (item.activeFocus && !item.visualFocus)
            item.focus = false
        item.forceActiveFocus(Qt.TabFocusReason)
    }
    // Enter or Space on an entry: open it and go into the page, at its heading for a section.
    function goInto(index) {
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
            Accessible.focusable: true
            Accessible.name: (block.kind === "ol" ? block.number + ". " : "") + block.info.plain
            // Links to a screen reader, and Return to follow them.
            readonly property var links: block.info.links || []
            Accessible.description: links.length === 1 ? qsTr("Link to %1. Return opens it.").arg(links[0].label)
                                    : links.length > 1 ? qsTr("Links to %1. Return chooses one.").arg(links.map(l => l.label).join(", "))
                                    : ""
            Keys.onReturnPressed: event => {
                event.accepted = links.length > 0
                dialog.openLinks(words, links)
            }
            Keys.onEnterPressed: event => {
                event.accepted = links.length > 0
                dialog.openLinks(words, links)
            }
            onLinkActivated: link => dialog.follow(link, false)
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

    // Return on a block with several links: which one to follow.
    Popup {
        id: linkChooser
        property var links: []
        property Item from: null
        property bool followed: false
        function show(item, list) {
            from = item
            links = list
            followed = false
            const at = item.mapToItem(Overlay.overlay, 0, item.height + 6)
            x = Math.max(12, Math.min(at.x, Overlay.overlay.width - implicitWidth - 12))
            y = Math.max(12, Math.min(at.y, Overlay.overlay.height - implicitHeight - 12))
            open()
        }
        function step(from, by) {
            const next = choices.itemAt(from + by)
            if (next)
                next.forceActiveFocus(Qt.TabFocusReason)
        }
        parent: Overlay.overlay
        modal: true
        dim: false
        focus: true
        padding: 6
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        onOpened: Qt.callLater(() => linkChooser.step(-1, 1))
        onClosed: {
            if (!followed && from)
                from.forceActiveFocus(Qt.TabFocusReason)
        }
        background: Rectangle {
            radius: 6
            color: Theme.surface
            border.width: 1
            border.color: Theme.frameLine
        }
        contentItem: ColumnLayout {
            spacing: 2
            Accessible.role: Accessible.PopupMenu
            Accessible.name: qsTr("Links in this part")
            SectionLabel {
                Layout.leftMargin: 8
                Layout.topMargin: 4
                Layout.bottomMargin: 2
                text: qsTr("Go to")
            }
            Repeater {
                id: choices
                model: linkChooser.links
                delegate: AbstractButton {
                    id: choice
                    HandCursor {}
                    required property var modelData
                    required property int index
                    readonly property bool guidePage: /^[a-z-]+\.md$/i.test(modelData.target)
                    Layout.fillWidth: true
                    Layout.minimumWidth: 200
                    hoverEnabled: true
                    focusPolicy: Qt.StrongFocus
                    padding: 8
                    leftPadding: 10
                    rightPadding: 14
                    Accessible.role: Accessible.MenuItem
                    Accessible.name: modelData.label
                    Accessible.description: guidePage ? qsTr("Page of this guide") : qsTr("Opens in your browser")
                    onClicked: {
                        linkChooser.followed = true
                        linkChooser.close()
                        dialog.follow(modelData.target, true)
                    }
                    Keys.onUpPressed: linkChooser.step(index, -1)
                    Keys.onDownPressed: linkChooser.step(index, 1)
                    contentItem: Text {
                        text: choice.modelData.label + (choice.guidePage ? "" : " ↗")
                        font.family: Theme.sans
                        font.pixelSize: 14
                        color: Theme.text
                    }
                    background: Rectangle {
                        radius: 4
                        color: choice.hovered ? Theme.panelHover : "transparent"
                        border.width: choice.visualFocus ? 2 : 0
                        border.color: Theme.focus
                    }
                }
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
                    Accessible.role: Accessible.Tree
                    Accessible.name: qsTr("Pages of the user guide")
                    readonly property bool overflows: contentHeight > height
                    // Always shown when the list is longer than the room, so entries below
                    // the fold aren't hidden without a sign.
                    ScrollBar.vertical: ScrollBar {
                        policy: nav.overflows ? ScrollBar.AlwaysOn : ScrollBar.AsNeeded
                    }
                    // A hairline between the list and what's under it (on the list itself,
                    // not its content, so it stays at the edge).
                    Rectangle {
                        parent: nav
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        height: 1
                        color: Theme.line
                        z: 2
                    }
                    delegate: AbstractButton {
                        id: entry
                        HandCursor {}
                        required property var modelData
                        required property int index
                        readonly property bool section: modelData.kind === "section"
                        readonly property bool current: section ? dialog.navAt === index : modelData.file === dialog.file
                        // A hairline between the start pages, the tabs' pages and the rest.
                        readonly property bool divider: index > 0 && index <= dialog.entries.length
                                                        && dialog.entries[index - 1].group !== modelData.group
                        // Clear of the scroll bar while it shows.
                        width: ListView.view.width - (nav.overflows ? 12 : 0)
                        // Kept while it has focus, until focus has moved to the new entry.
                        focusPolicy: index === dialog.navAt || activeFocus ? Qt.StrongFocus : Qt.NoFocus
                        hoverEnabled: true
                        topInset: divider ? 13 : 0
                        topPadding: topInset + (section ? 4 : 8)
                        bottomPadding: section ? 4 : 8
                        leftPadding: section ? 26 : 12
                        rightPadding: 8
                        // Qt before 6.12 has no expanded state to give, so the description
                        // says where Right and Left go.
                        readonly property bool open: !section && modelData.file === dialog.file
                                                     && index + 1 < dialog.entries.length
                                                     && dialog.entries[index + 1].kind === "section"
                        Accessible.role: Accessible.TreeItem
                        Accessible.name: modelData.title
                        Accessible.description: section ? qsTr("Section of this page. Left goes back to the page.")
                                                : open ? qsTr("Open. Right goes to its sections.") : ""
                        Accessible.selected: current
                        // From the keyboard (Space, or Enter), into the page as well.
                        onClicked: visualFocus ? dialog.goInto(index) : dialog.choose(index)
                        Keys.onReturnPressed: dialog.goInto(index)
                        Keys.onEnterPressed: dialog.goInto(index)
                        Keys.onPressed: event => {
                            if (event.modifiers === Qt.NoModifier && dialog.navKey(index, event.key))
                                event.accepted = true
                        }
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
                        // Clear of the page's focus ring.
                        rightPadding: 6
                    }

                    Column {
                        id: column
                        x: 28
                        y: 8
                        // About 70 characters a line, comfortable to read.
                        width: Math.min(flick.width - 56, 500)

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
