pragma ComponentBehavior: Bound
// A dropdown in the house style: the choice (its short form, when it has one) and a
// chevron, with the list opening under it. Up and Down change the choice without opening it, as a native one does, unless
// arrows is false (in a list whose rows take Up and Down). Options can carry a hint, a
// second, quieter part shown in the open list: "Primary · P".
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Salvor

AbstractButton {
    id: select
    HandCursor {}
    // [{ value, label, short, hint }]
    property var options: []
    property bool arrows: true
    property var value
    // What it's for, for screen readers: "Status of partition 2".
    property string label: ""
    // Drawn quieter, as on a row that's dimmed.
    property bool dim: false
    signal picked(var value)

    readonly property int currentIndex: {
        for (let i = 0; i < options.length; i++) {
            if (options[i].value === value)
                return i
        }
        return -1
    }
    readonly property string currentLabel: currentIndex >= 0 ? options[currentIndex].label : ""
    // In the closed box, an option's short form when it has one.
    readonly property string currentShort: currentIndex >= 0 ? (options[currentIndex].short || options[currentIndex].label) : ""

    function step(by) {
        const i = currentIndex + by
        if (i >= 0 && i < options.length)
            picked(options[i].value)
    }

    implicitWidth: 130
    hoverEnabled: true
    focusPolicy: Qt.StrongFocus
    topPadding: 4
    bottomPadding: 4
    leftPadding: 8
    rightPadding: 6
    Accessible.role: Accessible.ComboBox
    Accessible.name: label.length > 0 ? label + ": " + currentLabel : currentLabel
    opacity: enabled ? 1 : 0.5
    onClicked: openMenu()
    Keys.onUpPressed: event => {
        event.accepted = arrows
        if (arrows)
            step(-1)
    }
    Keys.onDownPressed: event => {
        event.accepted = arrows
        if (arrows)
            step(1)
    }
    // Focus goes back where it was when the menu closes: the select, or the list it sits in.
    property Item returnFocus: null
    function openMenu() {
        returnFocus = select.Window.activeFocusItem
        menu.open()
    }

    contentItem: RowLayout {
        spacing: 6
        Text {
            Layout.fillWidth: true
            text: select.currentShort
            font.family: Theme.sans
            font.pixelSize: 13
            color: select.dim ? Theme.text2 : Theme.text
            elide: Text.ElideRight
        }
        Glyph {
            name: "chevron"
            size: 12
            rotation: 90
            color: Theme.text2
        }
    }

    background: Rectangle {
        radius: 3
        color: select.dim ? Theme.tableHead : (select.hovered ? Theme.hover : Theme.field)
        border.width: 1
        border.color: Theme.inputLine
        Rectangle {
            anchors.fill: parent
            anchors.margins: -3
            radius: 5
            color: "transparent"
            border.width: 2
            border.color: Theme.focus
            visible: select.visualFocus
        }
    }

    Popup {
        id: menu
        y: select.height + 2
        width: Math.max(select.width, rows.widest + 16)
        padding: 4
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent
        margins: 8
        onOpened: rows.currentIndex = Math.max(0, select.currentIndex)
        onClosed: {
            if (select.returnFocus !== null && select.returnFocus.visible)
                select.returnFocus.forceActiveFocus()
            else
                select.forceActiveFocus()
        }
        background: Rectangle {
            radius: 4
            color: Theme.field
            border.width: 1
            border.color: Theme.boxLine
        }
        contentItem: ListView {
            id: rows
            implicitHeight: contentHeight
            interactive: false
            focus: true
            model: select.options
            keyNavigationEnabled: true
            // The widest row, so the hints aren't cut.
            property real widest: 150
            onCountChanged: widest = 150
            Accessible.role: Accessible.List
            Accessible.name: select.label
            Keys.onReturnPressed: rows.choose(currentIndex)
            Keys.onEnterPressed: rows.choose(currentIndex)
            Keys.onSpacePressed: rows.choose(currentIndex)
            function choose(i) {
                menu.close()
                if (i >= 0 && i < select.options.length)
                    select.picked(select.options[i].value)
            }
            delegate: AbstractButton {
                id: row
                HandCursor {}
                required property var modelData
                required property int index
                readonly property bool current: row.modelData.value === select.value
                width: ListView.view.width
                hoverEnabled: true
                focusPolicy: Qt.NoFocus
                padding: 6
                leftPadding: 8
                Accessible.role: Accessible.ListItem
                Accessible.name: (modelData.hint || "").length > 0 ? modelData.label + ", " + modelData.hint : modelData.label
                Accessible.selected: current
                onClicked: rows.choose(index)
                onHoveredChanged: if (hovered) rows.currentIndex = index
                contentItem: RowLayout {
                    spacing: 8
                    Item {
                        implicitWidth: 12
                        implicitHeight: 12
                        Glyph {
                            anchors.centerIn: parent
                            visible: row.current
                            name: "check"
                            size: 12
                        }
                    }
                    Text {
                        Layout.fillWidth: true
                        text: row.modelData.label
                        font.family: Theme.sans
                        font.pixelSize: 13
                        color: Theme.text
                    }
                    Text {
                        visible: (row.modelData.hint || "").length > 0
                        text: row.modelData.hint || ""
                        font.family: Theme.mono
                        font.pixelSize: 11
                        color: Theme.text2
                    }
                }
                Component.onCompleted: rows.widest = Math.max(rows.widest, implicitWidth)
                background: Rectangle {
                    radius: 3
                    color: row.ListView.isCurrentItem ? Theme.hover : "transparent"
                    // Where the keyboard is: a ring, as the fill alone can't be seen in dark.
                    border.width: row.ListView.isCurrentItem && rows.activeFocus ? 2 : 0
                    border.color: Theme.focus
                }
            }
        }
    }
}
