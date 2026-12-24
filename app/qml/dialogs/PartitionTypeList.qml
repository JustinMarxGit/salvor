pragma ComponentBehavior: Bound
// The types a partition can have in a kind of table (partition_types), to filter and
// pick from, with a code of your own where the table takes any (TestDisk's Proceed in
// its type list). For Change type and Add partition.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Salvor
import "../pages/partitions.mjs" as P

ColumnLayout {
    id: types
    // partition_types' reply, or null while it's coming.
    property var reply: null
    property bool gpt: false
    // The code picked: a number, a GUID, or null.
    property var picked: null
    // The partition's type now, marked in the list.
    property var current: null
    signal chosen(var code)
    // Double-click or Enter: picked and done.
    signal accepted()
    spacing: 8

    readonly property var codes: reply ? reply.codes : []
    readonly property string filter: filterField.text.trim().toLowerCase()
    readonly property var shown: filter.length === 0 ? codes
        : codes.filter(c => c.name.toLowerCase().indexOf(filter) >= 0 || P.typeText(c.code).toLowerCase().indexOf(filter) >= 0)
    readonly property var typed: reply && reply.any_code && typedField.text.trim().length > 0
        ? P.parseTypeCode(typedField.text, gpt) : null

    function same(a, b) {
        return typeof a === "string" && typeof b === "string" ? a.toUpperCase() === b.toUpperCase() : a === b
    }
    function nameOf(code) {
        for (const c of codes) {
            if (same(c.code, code))
                return c.name
        }
        return ""
    }
    function reset() {
        filterField.text = ""
        typedField.text = ""
    }
    // The current type in view, once the list is there.
    function showCurrent() {
        for (let i = 0; i < shown.length; i++) {
            if (same(shown[i].code, current)) {
                list.positionViewAtIndex(i, ListView.Center)
                return
            }
        }
    }
    function focusFilter() {
        filterField.forceActiveFocus()
    }
    onReplyChanged: Qt.callLater(showCurrent)

    SField {
        id: filterField
        Layout.fillWidth: true
        placeholderText: types.gpt ? qsTr("Filter by name or GUID") : qsTr("Filter by name or code")
        Accessible.name: types.gpt ? qsTr("Filter the types by name or GUID") : qsTr("Filter the types by name or code")
    }

    Rectangle {
        Layout.fillWidth: true
        implicitHeight: 220
        radius: 4
        color: Theme.field
        border.width: 1
        border.color: Theme.line
        clip: true

        Text {
            anchors.centerIn: parent
            width: parent.width - 24
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
            visible: types.reply === null || types.shown.length === 0
            text: types.reply === null ? qsTr("Reading TestDisk's list of types…")
                : types.reply.failed ? qsTr("TestDisk's list of types couldn't be read (%1). Type a code below instead.").arg(types.reply.failed)
                : qsTr("No type matches that.")
            font.family: Theme.sans
            font.pixelSize: 13
            color: Theme.text2
        }

        ListView {
            id: list
            anchors.fill: parent
            anchors.margins: 1
            clip: true
            model: types.shown
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar {}
            Accessible.role: Accessible.List
            Accessible.name: qsTr("Partition types")
            delegate: AbstractButton {
                id: row
                HandCursor {}
                required property var modelData
                readonly property bool isPicked: types.typed === null && types.same(types.picked, modelData.code)
                width: ListView.view.width
                hoverEnabled: true
                padding: 6
                leftPadding: 10
                rightPadding: 10
                Accessible.role: Accessible.RadioButton
                Accessible.name: modelData.name + ", " + P.typeText(modelData.code)
                Accessible.checked: isPicked
                onClicked: {
                    typedField.text = ""
                    types.chosen(modelData.code)
                }
                onDoubleClicked: {
                    types.chosen(modelData.code)
                    types.accepted()
                }
                contentItem: RowLayout {
                    spacing: 10
                    Text {
                        Layout.preferredWidth: types.gpt ? 300 : 28
                        text: P.typeText(row.modelData.code)
                        font.family: Theme.mono
                        font.pixelSize: types.gpt ? 11 : 12
                        color: Theme.text2
                    }
                    Text {
                        Layout.fillWidth: true
                        text: row.modelData.name
                        font.family: Theme.sans
                        font.pixelSize: 13
                        font.weight: row.isPicked ? Font.DemiBold : Font.Normal
                        color: Theme.text
                        elide: Text.ElideRight
                    }
                    Tag {
                        visible: types.same(types.current, row.modelData.code)
                        text: qsTr("now")
                    }
                }
                background: Rectangle {
                    color: row.isPicked ? Theme.selected : (row.hovered ? Theme.hover : "transparent")
                    border.width: row.visualFocus ? 2 : 0
                    border.color: Theme.focus
                    // The fill alone barely shows in dark: a bar marks the pick too.
                    Rectangle {
                        width: 3
                        height: parent.height
                        color: Theme.focus
                        visible: row.isPicked
                    }
                }
            }
        }
    }

    RowLayout {
        Layout.fillWidth: true
        visible: types.reply !== null && types.reply.any_code === true
        spacing: 10
        Text {
            text: types.gpt ? qsTr("Or type a GUID") : qsTr("Or type a code")
            font.family: Theme.sans
            font.pixelSize: 13
            color: Theme.text2
        }
        SField {
            id: typedField
            Layout.fillWidth: types.gpt
            implicitWidth: types.gpt ? 320 : 80
            mono: true
            placeholderText: types.gpt ? qsTr("e.g. %1").arg("0FC63DAF-8483-4772-8E79-3D69D8477DE4") : qsTr("e.g. %1").arg("83")
            Accessible.name: types.gpt ? qsTr("Or type a GUID") : qsTr("Or type a code")
            Accessible.description: types.gpt ? qsTr("A GPT type GUID") : qsTr("One byte in hex, 01 to FF")
            wrong: text.trim().length > 0 && types.typed === null
            // A code that stops being valid is no longer the one picked.
            onTextChanged: if (text.trim().length > 0) types.chosen(types.typed)
            onAccepted: if (types.typed !== null) types.accepted()
        }
        Text {
            Layout.fillWidth: true
            text: typedField.text.trim().length === 0 ? ""
                : types.typed === null ? (types.gpt ? qsTr("Not a GUID TestDisk takes.") : qsTr("A code is one byte, 01 to FF, in hex."))
                : (types.nameOf(types.typed) || qsTr("Not in TestDisk's list, but it takes it."))
            font.family: Theme.sans
            font.pixelSize: 12
            color: typedField.wrong ? Theme.dangerText : Theme.text2
            elide: Text.ElideRight
        }
    }
}
