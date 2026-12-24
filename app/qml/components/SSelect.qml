pragma ComponentBehavior: Bound
// A dropdown in the house style: the choice and a chevron, with the list opening under
// it. Up and Down change the choice without opening it, as a native one does.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Salvor

AbstractButton {
    id: select
    HandCursor {}
    // [{ value, label }]
    property var options: []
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
    onClicked: menu.open()
    Keys.onUpPressed: step(-1)
    Keys.onDownPressed: step(1)

    contentItem: RowLayout {
        spacing: 6
        Text {
            Layout.fillWidth: true
            text: select.currentLabel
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
        width: Math.max(select.width, 150)
        padding: 4
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent
        onOpened: rows.currentIndex = Math.max(0, select.currentIndex)
        onClosed: select.forceActiveFocus()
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
                Accessible.name: modelData.label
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
                }
                background: Rectangle {
                    radius: 3
                    color: row.ListView.isCurrentItem ? Theme.hover : "transparent"
                }
            }
        }
    }
}
