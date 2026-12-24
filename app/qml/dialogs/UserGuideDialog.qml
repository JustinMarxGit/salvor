pragma ComponentBehavior: Bound
// Help → User guide (F1): docs/guide, built in (UserGuide), opened at the page for where
// you are. Laid out like Settings: the pages on the left, the page on the right, drawn in
// Salvor's own type one block at a time, so headings are headings to a screen reader.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Salvor

Popup {
    id: dialog
    property string file: "README.md"
    readonly property var pages: UserGuide.pages
    readonly property int index: Math.max(0, pages.findIndex(p => p.file === file))
    readonly property var blocks: UserGuide.blocks(file, Theme.mono, Theme.accentText)
    // Below the title, which is drawn with the Close button.
    readonly property var body: blocks.filter(b => b.kind !== "h1")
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
    closePolicy: Popup.CloseOnEscape
    Overlay.modal: Rectangle { color: Theme.scrim }
    // Focus starts on the page itself, so the arrow keys scroll it straight away.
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
                spacing: 2

                SectionLabel {
                    Layout.leftMargin: 8
                    Layout.bottomMargin: 6
                    text: qsTr("User guide")
                }
                Repeater {
                    model: dialog.pages
                    delegate: AbstractButton {
                        id: pageButton
                        HandCursor {}
                        required property var modelData
                        required property int index
                        readonly property bool current: dialog.index === index
                        Layout.fillWidth: true
                        hoverEnabled: true
                        padding: 7
                        leftPadding: 12
                        Accessible.role: Accessible.PageTab
                        Accessible.name: modelData.title
                        Accessible.selected: current
                        onClicked: dialog.go(modelData.file)
                        // Up and Down go through the pages, as in a list.
                        Keys.onUpPressed: if (index > 0) nextItemInFocusChain(false).forceActiveFocus(Qt.TabFocusReason)
                        Keys.onDownPressed: if (index < dialog.pages.length - 1) nextItemInFocusChain(true).forceActiveFocus(Qt.TabFocusReason)
                        contentItem: Text {
                            text: pageButton.modelData.title
                            font.family: Theme.sans
                            font.pixelSize: 14
                            font.weight: pageButton.current ? Font.DemiBold : Font.Normal
                            color: Theme.text
                            elide: Text.ElideRight
                        }
                        background: Rectangle {
                            radius: 4
                            color: pageButton.current ? Theme.selected : (pageButton.hovered ? Theme.panelHover : "transparent")
                            border.width: pageButton.visualFocus ? 2 : 0
                            border.color: Theme.focus
                            Rectangle {
                                visible: pageButton.current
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
                Layout.leftMargin: 32
                Layout.rightMargin: 12
                Layout.topMargin: 12
                Text {
                    Layout.fillWidth: true
                    text: dialog.blocks.length > 0 && dialog.blocks[0].kind === "h1" ? dialog.blocks[0].text : ""
                    textFormat: Text.RichText
                    font.family: Theme.sans
                    font.pixelSize: 22
                    font.weight: Font.DemiBold
                    color: Theme.text
                    wrapMode: Text.Wrap
                    Accessible.role: Accessible.Heading
                    Accessible.name: dialog.blocks.length > 0 ? dialog.blocks[0].plain : ""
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

            // The page scrolls with the arrow keys, Page Up and Down, Space, Home and End
            // once it has focus (it takes it when the guide opens, and with Tab); the ring
            // shows when that came from the keyboard.
            Control {
                id: page
                Layout.fillWidth: true
                Layout.fillHeight: true
                focusPolicy: Qt.StrongFocus
                padding: 0
                Accessible.role: Accessible.Document
                Accessible.name: dialog.blocks.length > 0 ? dialog.blocks[0].plain : ""
                Keys.onUpPressed: dialog.scrollBy(-48)
                Keys.onDownPressed: dialog.scrollBy(48)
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
                        x: 32
                        y: 8
                        // A comfortable line length to read: about 75 characters.
                        width: Math.min(flick.width - 64, 660)

                        Repeater {
                            model: dialog.body
                            delegate: Item {
                                id: block
                                required property var modelData
                                required property int index
                                readonly property string kind: modelData.kind
                                readonly property bool item: kind === "li" || kind === "ol"
                                readonly property string before: index > 0 ? dialog.body[index - 1].kind : ""
                                width: column.width
                                implicitHeight: words.implicitHeight + words.y
                                Text {
                                    visible: block.item
                                    y: words.y
                                    width: 22
                                    text: block.kind === "ol" ? block.modelData.number + "." : "•"
                                    font: words.font
                                    lineHeight: words.lineHeight
                                    color: Theme.text3
                                    Accessible.ignored: true
                                }
                                Text {
                                    id: words
                                    x: block.item ? 22 : 0
                                    // Space above: more before a heading than within a list.
                                    y: block.kind === "h2" ? (block.index === 0 ? 10 : 30)
                                       : block.kind === "h3" ? 20
                                       : block.item && (block.before === "li" || block.before === "ol") ? 6
                                       : block.item || block.before === "h2" || block.before === "h3" ? 10 : 14
                                    width: parent.width - x
                                    text: block.modelData.text
                                    textFormat: Text.RichText
                                    wrapMode: Text.Wrap
                                    font.family: Theme.sans
                                    font.pixelSize: block.kind === "h2" ? 17 : block.kind === "h3" ? 15 : 14
                                    font.weight: block.kind === "h2" || block.kind === "h3" ? Font.DemiBold : Font.Normal
                                    lineHeight: block.kind === "h2" || block.kind === "h3" ? 1.15 : 1.4
                                    color: Theme.text
                                    Accessible.role: block.kind.startsWith("h") ? Accessible.Heading
                                                     : block.item ? Accessible.ListItem : Accessible.StaticText
                                    Accessible.name: block.modelData.plain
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
