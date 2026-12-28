pragma ComponentBehavior: Bound
// Settings → About → Licences: what Salvor is made of on the left, the licence of the one
// picked on the right (Licences.cpp).
//
// Keys: Tab stops at the list's current entry, Close and the text. In the list, Up, Down,
// Home and End pick another; in the text, the arrows, Page Up and Page Down read on.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Salvor

Popup {
    id: dialog
    property int at: 0
    readonly property var entries: Licences.entries
    readonly property var current: entries[at]
    // What had focus before, to go back to when it closes (WCAG 2.4.3).
    property Item opener: null
    property bool keys: false

    function show(from, keyboard) {
        opener = from || null
        keys = keyboard === true
        at = 0
        nav.positionViewAtBeginning()
        open()
    }
    function pick(index, keyboard) {
        at = Math.max(0, Math.min(entries.length - 1, index))
        nav.positionViewAtIndex(at, ListView.Contain)
        if (keyboard)
            Qt.callLater(() => {
                const item = nav.itemAtIndex(dialog.at)
                if (item)
                    item.button.forceActiveFocus(Qt.TabFocusReason)
            })
    }
    function groupTitle(group) {
        return group === "salvor" ? qsTr("Salvor") : group === "bundled" ? qsTr("Included libraries") : qsTr("Licence texts")
    }

    // The window's size, not that of Settings, which opens it: licences are 80 columns wide.
    parent: Overlay.overlay
    modal: true
    focus: true
    anchors.centerIn: Overlay.overlay
    width: Math.min(960, (parent ? parent.width : 1000) - 60)
    height: Math.min(720, (parent ? parent.height : 780) - 60)
    padding: 0
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    Overlay.modal: Rectangle { color: Theme.scrim }
    onOpened: {
        nav.positionViewAtIndex(at, ListView.Contain)
        const item = nav.itemAtIndex(at)
        if (item)
            item.button.forceActiveFocus(keys ? Qt.TabFocusReason : Qt.OtherFocusReason)
    }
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
        Accessible.role: Accessible.Dialog
        Accessible.name: qsTr("Licences")

        Rectangle {
            Layout.fillHeight: true
            Layout.preferredWidth: 236
            color: Theme.panel
            topLeftRadius: 6
            bottomLeftRadius: 6

            ListView {
                id: nav
                anchors.fill: parent
                anchors.margins: 12
                clip: true
                spacing: 1
                boundsBehavior: Flickable.StopAtBounds
                model: dialog.entries
                Accessible.role: Accessible.List
                Accessible.name: qsTr("What Salvor is made of")
                readonly property bool overflows: contentHeight > height
                ScrollBar.vertical: ScrollBar {
                    policy: nav.overflows ? ScrollBar.AlwaysOn : ScrollBar.AsNeeded
                }
                delegate: ColumnLayout {
                    id: row
                    required property var modelData
                    required property int index
                    readonly property bool first: index === 0 || dialog.entries[index - 1].group !== modelData.group
                    width: ListView.view.width - (nav.overflows ? 12 : 0)
                    spacing: 4
                    readonly property alias button: entry
                    SectionLabel {
                        visible: row.first
                        Layout.leftMargin: 8
                        Layout.topMargin: row.index === 0 ? 6 : 16
                        Layout.bottomMargin: 2
                        text: dialog.groupTitle(row.modelData.group)
                    }
                    AbstractButton {
                        id: entry
                        HandCursor {}
                        readonly property bool current: dialog.at === row.index
                        Layout.fillWidth: true
                        focusPolicy: current || activeFocus ? Qt.StrongFocus : Qt.NoFocus
                        hoverEnabled: true
                        topPadding: 6
                        bottomPadding: 6
                        leftPadding: 12
                        rightPadding: 8
                        Accessible.role: Accessible.ListItem
                        Accessible.name: row.modelData.name
                        Accessible.description: row.modelData.licence
                        Accessible.selected: current
                        onClicked: dialog.pick(row.index, false)
                        Keys.onPressed: event => {
                            const to = event.key === Qt.Key_Up ? row.index - 1 : event.key === Qt.Key_Down ? row.index + 1
                                     : event.key === Qt.Key_Home ? 0 : event.key === Qt.Key_End ? dialog.entries.length - 1 : -2
                            if (to === -2)
                                return
                            event.accepted = true
                            dialog.pick(to, true)
                        }
                        contentItem: ColumnLayout {
                            spacing: 0
                            Text {
                                Layout.fillWidth: true
                                text: row.modelData.name
                                font.family: Theme.sans
                                font.pixelSize: 13
                                font.weight: entry.current ? Font.DemiBold : Font.Normal
                                color: Theme.text
                                elide: Text.ElideRight
                            }
                            Text {
                                Layout.fillWidth: true
                                visible: text.length > 0
                                text: row.modelData.licence
                                font.family: Theme.sans
                                font.pixelSize: 12
                                color: Theme.text2
                                elide: Text.ElideRight
                            }
                        }
                        background: Rectangle {
                            radius: 4
                            color: entry.current ? Theme.selected : entry.hovered ? Theme.panelHover : "transparent"
                            border.width: entry.visualFocus ? 2 : 0
                            border.color: Theme.focus
                            Rectangle {
                                visible: entry.current
                                width: 3
                                height: parent.height
                                radius: 1
                                color: Theme.accent
                            }
                        }
                    }
                }
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0
            RowLayout {
                Layout.fillWidth: true
                Layout.margins: 14
                Layout.leftMargin: 22
                spacing: 10
                Text {
                    Layout.fillWidth: true
                    text: dialog.current.name
                    font.family: Theme.sans
                    font.pixelSize: 18
                    font.weight: Font.DemiBold
                    color: Theme.text
                    elide: Text.ElideRight
                    Accessible.role: Accessible.Heading
                }
                SButton {
                    id: closeButton
                    text: qsTr("Close")
                    onClicked: dialog.close()
                }
            }
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 1
                color: Theme.line
            }
            ScrollView {
                id: scroll
                Layout.fillWidth: true
                Layout.fillHeight: true
                contentWidth: availableWidth
                TextArea {
                    id: words
                    text: dialog.visible ? Licences.text(dialog.current.file) : ""
                    onTextChanged: cursorPosition = 0
                    textFormat: TextEdit.PlainText
                    readOnly: true
                    selectByMouse: true
                    selectByKeyboard: true
                    // Tab moves on, round to the picked entry, rather than into the text.
                    Keys.onTabPressed: dialog.pick(dialog.at, true)
                    Keys.onBacktabPressed: closeButton.forceActiveFocus(Qt.BacktabFocusReason)
                    wrapMode: TextEdit.Wrap
                    leftPadding: 22
                    rightPadding: 22
                    topPadding: 16
                    bottomPadding: 16
                    font.family: Theme.mono
                    font.pixelSize: 12
                    color: Theme.text
                    selectionColor: Theme.selected
                    selectedTextColor: Theme.text
                    Accessible.name: qsTr("Licence of %1").arg(dialog.current.name)
                    background: Rectangle {
                        color: "transparent"
                        border.width: words.activeFocus ? 2 : 0
                        border.color: Theme.focus
                    }
                }
            }
        }
    }
}
