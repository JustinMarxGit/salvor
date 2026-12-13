pragma ComponentBehavior: Bound
// The title bar: mark and name (back to the guided start), search (Ctrl K), and
// Activity, Settings and Help.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Salvor

Rectangle {
    id: bar
    signal home()
    signal chosen(var feature)
    signal activity()
    signal settings()
    signal help(Item anchor)
    function focusSearch() {
        field.forceActiveFocus()
        field.selectAll()
    }
    function showHelp() {
        bar.help(helpButton)
    }
    function search(text) {
        field.forceActiveFocus()
        field.text = text
    }

    implicitHeight: 55
    color: Theme.surface

    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: 1
        color: Theme.line
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: 20
        anchors.rightMargin: 20
        spacing: 20

        AbstractButton {
            id: homeButton
            HandCursor {}
            Layout.minimumWidth: 140
            implicitHeight: 34
            hoverEnabled: true
            Accessible.role: Accessible.Button
            Accessible.name: qsTr("Salvor start")
            onClicked: bar.home()
            contentItem: Row {
                spacing: 10
                Logo { anchors.verticalCenter: parent.verticalCenter }
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: "SALVOR"
                    font.family: Theme.mono
                    font.weight: Font.DemiBold
                    font.pixelSize: 14
                    font.letterSpacing: 2.2
                    color: Theme.text
                }
            }
            background: Rectangle {
                radius: 4
                color: "transparent"
                border.width: homeButton.visualFocus ? 2 : 0
                border.color: Theme.focus
            }
        }

        Rectangle {
            id: searchBox
            Layout.fillWidth: true
            Layout.maximumWidth: 560
            implicitHeight: 34
            radius: 4
            color: Theme.field
            border.width: field.activeFocus ? 2 : 1
            border.color: field.activeFocus ? Theme.focus : Theme.inputLine

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 10
                anchors.rightMargin: 8
                spacing: 8
                Glyph {
                    name: "search"
                    color: Theme.text3
                }
                TextField {
                    id: field
                    Layout.fillWidth: true
                    placeholderText: qsTr("Search tools and settings, e.g. “Rebuild BS” or “paranoid”")
                    placeholderTextColor: Theme.text3
                    color: Theme.text
                    selectionColor: Theme.accent
                    selectedTextColor: "#FFFFFF"
                    font.family: Theme.sans
                    font.pixelSize: 13
                    background: null
                    leftPadding: 0
                    Accessible.name: qsTr("Search tools and settings")
                    onTextChanged: {
                        results.model = SearchIndex.find(text, 12)
                        results.currentIndex = 0
                        if (text.length > 0)
                            popup.open()
                        else
                            popup.close()
                    }
                    Keys.onDownPressed: results.incrementCurrentIndex()
                    Keys.onUpPressed: results.decrementCurrentIndex()
                    Keys.onReturnPressed: bar.pick(results.currentIndex)
                    Keys.onEnterPressed: bar.pick(results.currentIndex)
                    Keys.onEscapePressed: {
                        text = ""
                        focus = false
                    }
                }
                Rectangle {
                    implicitWidth: kbd.implicitWidth + 10
                    implicitHeight: kbd.implicitHeight + 2
                    radius: 3
                    color: "transparent"
                    border.width: 1
                    border.color: Theme.inputLine
                    Text {
                        id: kbd
                        anchors.centerIn: parent
                        text: "Ctrl K"
                        font.family: Theme.mono
                        font.pixelSize: 11
                        color: Theme.text2
                    }
                }
            }

            Popup {
                id: popup
                y: searchBox.height + 4
                width: searchBox.width
                padding: 4
                closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent
                background: Rectangle {
                    radius: 4
                    color: Theme.field
                    border.width: 1
                    border.color: Theme.inputLine
                }
                contentItem: ColumnLayout {
                    spacing: 0
                    Text {
                        Layout.fillWidth: true
                        Layout.margins: 10
                        visible: results.count === 0
                        text: qsTr("Nothing matches “%1”. Try a TestDisk or PhotoRec name too.").arg(field.text)
                        font.family: Theme.sans
                        font.pixelSize: 13
                        color: Theme.text2
                        wrapMode: Text.Wrap
                    }
                    ListView {
                        id: results
                        Layout.fillWidth: true
                        Layout.preferredHeight: Math.min(contentHeight, 420)
                        clip: true
                        boundsBehavior: Flickable.StopAtBounds
                        highlightMoveDuration: 0
                        Accessible.role: Accessible.List
                        Accessible.name: qsTr("Search results")
                        delegate: ItemDelegate {
                            id: row
                            HandCursor {}
                            required property var modelData
                            required property int index
                            width: ListView.view.width
                            padding: 8
                            hoverEnabled: true
                            highlighted: ListView.isCurrentItem
                            onClicked: bar.pick(row.index)
                            Accessible.name: row.modelData.title + ", " + row.modelData.place
                            background: Rectangle {
                                radius: 3
                                color: row.highlighted || row.hovered ? Theme.hover : "transparent"
                            }
                            contentItem: RowLayout {
                                spacing: 10
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 1
                                    Text {
                                        Layout.fillWidth: true
                                        text: row.modelData.title
                                        font.family: Theme.sans
                                        font.pixelSize: 14
                                        font.weight: Font.Medium
                                        color: row.modelData.available ? Theme.text : Theme.text2
                                        elide: Text.ElideRight
                                    }
                                    Text {
                                        Layout.fillWidth: true
                                        text: row.modelData.place
                                        font.family: Theme.sans
                                        font.pixelSize: 12
                                        color: Theme.text3
                                        elide: Text.ElideRight
                                    }
                                }
                                Tag {
                                    visible: row.modelData.writes
                                    text: qsTr("Writes")
                                    ink: Theme.danger
                                }
                                Tag {
                                    visible: row.modelData.expert
                                    text: qsTr("Expert")
                                }
                                Tag {
                                    visible: !row.modelData.available
                                    text: qsTr("Coming · %1").arg(row.modelData.milestone)
                                }
                            }
                        }
                    }
                }
            }
        }

        Row {
            Layout.alignment: Qt.AlignRight
            spacing: 4
            SButton {
                kind: "quiet"
                text: qsTr("Activity")
                onClicked: bar.activity()
            }
            SButton {
                kind: "quiet"
                text: qsTr("Settings")
                onClicked: bar.settings()
            }
            SButton {
                id: helpButton
                kind: "quiet"
                text: qsTr("Help")
                onClicked: bar.help(helpButton)
            }
        }
    }

    function pick(index) {
        if (index < 0 || index >= results.count)
            return
        const feature = results.model[index]
        popup.close()
        field.text = ""
        field.focus = false
        bar.chosen(feature)
    }
}
