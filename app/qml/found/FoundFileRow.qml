pragma ComponentBehavior: Bound
// One found file in the list: whether it's chosen, its thumbnail or kind, the name it
// will be saved under (edited in place), what it is, its size and the date inside it.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Salvor

Rectangle {
    id: row
    required property int index
    required property int fileId
    required property string name
    required property string stem
    required property string ext
    required property string foundName
    required property bool renamed
    required property real size
    required property var date
    required property string kind
    required property bool chosen
    required property bool broken
    required property url preview
    required property string savedAs
    required property bool damaged
    required property var rebuilt
    readonly property bool isRebuilt: rebuilt !== undefined && rebuilt.pieces !== undefined

    // The browser: FoundFilesView.
    property var browser
    readonly property bool current: browser.currentRow === index
    readonly property bool editing: browser.editId === fileId
    implicitHeight: 34
    color: current ? Theme.selected : (hover.hovered ? Theme.hover : "transparent")
    Accessible.role: Accessible.ListItem
    Accessible.name: name + ", " + Theme.typeName(ext) + ", " + Theme.bytes(size)
        + (chosen ? ", " + qsTr("chosen") : "") + (savedAs.length > 0 ? ", " + qsTr("saved") : "")
        + (isRebuilt ? ", " + Theme.rebuiltText(rebuilt) : "")

    HoverHandler { id: hover }
    TapHandler {
        onTapped: row.browser.select(row.index)
        onDoubleTapped: row.browser.startRename(row.index)
    }

    Rectangle {
        anchors.bottom: parent.bottom
        width: parent.width
        height: 1
        color: Theme.lineSoft
    }
    // The row the details are for: the fill alone barely shows in dark.
    Rectangle {
        visible: row.current
        width: 3
        height: parent.height
        color: Theme.accentText
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: 10
        anchors.rightMargin: 12
        spacing: 10

        // Chosen or not.
        AbstractButton {
            id: box
            HandCursor {}
            implicitWidth: 22
            implicitHeight: 22
            Accessible.role: Accessible.CheckBox
            Accessible.name: qsTr("Choose %1").arg(row.name)
            Accessible.checked: row.chosen
            onClicked: row.browser.files.setChosen(row.index, !row.chosen)
            background: Item {}
            contentItem: Item {
                Rectangle {
                    anchors.centerIn: parent
                    width: 16
                    height: 16
                    radius: 3
                    color: row.chosen ? Theme.text : Theme.field
                    border.width: box.visualFocus ? 2 : 1
                    border.color: box.visualFocus ? Theme.focus : Theme.buttonLine
                    Glyph {
                        anchors.centerIn: parent
                        visible: row.chosen
                        name: "check"
                        size: 12
                        color: Theme.surface
                    }
                }
            }
        }

        // The photo's own thumbnail, or its kind.
        Rectangle {
            implicitWidth: 26
            implicitHeight: 26
            radius: 2
            color: thumb.status === Image.Ready ? "transparent" : Theme.kindColor(row.kind === "audio" ? "other" : row.kind)
            clip: true
            Image {
                id: thumb
                anchors.fill: parent
                source: row.preview
                sourceSize.width: 52
                sourceSize.height: 52
                fillMode: Image.PreserveAspectCrop
                asynchronous: true
                cache: false
            }
            Text {
                anchors.centerIn: parent
                visible: thumb.status !== Image.Ready
                // (of tar.gz or xml.gz, the first part: TAR, XML)
                text: row.ext.split(".")[0].slice(0, 4).toUpperCase()
                font.family: Theme.mono
                font.pixelSize: 8
                font.weight: Font.Medium
                color: "#FFFFFF"
            }
        }

        // The name, or the field to change it.
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            visible: !row.editing
            Text {
                Layout.fillWidth: row.renamed ? false : true
                Layout.maximumWidth: row.renamed ? Math.ceil(implicitWidth) : -1
                Layout.preferredWidth: row.renamed ? Math.ceil(implicitWidth) : -1
                text: row.name
                font.family: Theme.mono
                font.pixelSize: 13
                color: Theme.text
                elide: Text.ElideMiddle
            }
            Text {
                Layout.fillWidth: true
                visible: row.renamed
                text: qsTr("was %1").arg(row.foundName)
                font.family: Theme.mono
                font.pixelSize: 11
                color: Theme.text3
                elide: Text.ElideRight
            }
        }
        Loader {
            Layout.fillWidth: true
            active: row.editing
            visible: active
            sourceComponent: RowLayout {
                spacing: 2
                TextField {
                    id: field
                    Layout.fillWidth: true
                    font.family: Theme.mono
                    font.pixelSize: 13
                    color: Theme.text
                    selectionColor: Theme.accent
                    selectedTextColor: "#FFFFFF"
                    leftPadding: 6
                    rightPadding: 6
                    topPadding: 3
                    bottomPadding: 3
                    Accessible.name: qsTr("New name for %1").arg(row.foundName)
                    // What was typed before the list moved, or the name as it is.
                    Component.onCompleted: {
                        const draft = row.browser.editDraft
                        text = draft !== null ? draft : row.stem
                        forceActiveFocus()
                        if (draft === null)
                            selectAll()
                    }
                    onTextEdited: row.browser.editDraft = text
                    Keys.onReturnPressed: row.browser.finishRename(row.fileId, text, true)
                    Keys.onEnterPressed: row.browser.finishRename(row.fileId, text, true)
                    Keys.onEscapePressed: row.browser.cancelRename()
                    onActiveFocusChanged: {
                        if (!activeFocus && row.editing)
                            row.browser.finishRename(row.fileId, text, false)
                    }
                    background: Rectangle {
                        radius: 3
                        color: Theme.field
                        border.width: 2
                        border.color: Theme.focus
                    }
                }
                Text {
                    visible: row.ext.length > 0
                    text: "." + row.ext
                    font.family: Theme.mono
                    font.pixelSize: 13
                    color: Theme.text2
                }
            }
        }

        // Saved, put back together from pieces, or only partly there. Never more than
        // about half the row, so the name keeps its room; the details give it whole.
        Text {
            Layout.maximumWidth: Math.round(row.width * 0.45)
            elide: Text.ElideRight
            visible: row.savedAs.length > 0 || row.broken || row.isRebuilt
            text: row.savedAs.length > 0 ? (row.damaged ? qsTr("Saved, with gaps") : qsTr("Saved"))
                : row.isRebuilt ? Theme.rebuiltText(row.rebuilt)
                : qsTr("Partly recovered")
            font.family: Theme.sans
            font.pixelSize: 12
            color: row.savedAs.length > 0 && !row.damaged ? Theme.okText
                 : row.isRebuilt ? (Theme.rebuiltDoubtful(row.rebuilt) ? Theme.warnText : Theme.text2)
                 : Theme.warnText
        }
        Text {
            Layout.preferredWidth: 150
            visible: row.browser.wideRows
            text: Theme.typeName(row.ext) || row.ext.toUpperCase()
            font.family: Theme.sans
            font.pixelSize: 12
            color: Theme.text2
            elide: Text.ElideRight
        }
        Text {
            Layout.preferredWidth: 72
            text: Theme.bytes(row.size)
            font.family: Theme.mono
            font.pixelSize: 12
            color: Theme.text2
            horizontalAlignment: Text.AlignRight
        }
        Text {
            Layout.preferredWidth: 96
            visible: row.browser.wideRows
            text: row.date ? row.date.toLocaleDateString(Qt.locale(), "d MMM yyyy") : "–"
            font.family: Theme.mono
            font.pixelSize: 12
            color: row.date ? Theme.text2 : Theme.text3
            horizontalAlignment: Text.AlignRight
        }
    }
}
