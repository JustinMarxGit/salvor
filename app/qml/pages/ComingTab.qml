pragma ComponentBehavior: Bound
// A tab that isn't built yet. It says what the tab will do and lists every feature
// planned for it (from docs/feature-map.yaml), so testers can see where each TestDisk
// and PhotoRec feature will live.
import QtQuick
import QtQuick.Layouts
import Salvor

ColumnLayout {
    id: coming
    // An entry of Theme.tabs.
    property var tab: ({})
    // A feature id chosen in search; its row is marked.
    property string highlight: ""
    // The tab's name, what it does and the "not in this test build" note; a tab that is
    // partly built shows only the list.
    property bool intro: true
    // Only what isn't built yet.
    property bool onlyPlanned: false
    spacing: 12

    readonly property var allFeatures: tab.place ? SearchIndex.inPlace(tab.place).filter(f => !onlyPlanned || !f.available) : []
    // Expert-only items show with Expert mode on, as their controls will; the one that
    // search brought you to shows either way.
    readonly property var features: allFeatures.filter(f => !f.expert || AppSettings.expertMode || f.id === highlight)
    readonly property int hiddenExpert: allFeatures.length - features.length
    readonly property string milestone: {
        const planned = allFeatures.filter(f => !f.available && f.milestone.startsWith("M")).map(f => f.milestone).sort()
        return planned.length > 0 ? planned[0] : ""
    }

    // What follows the tab's own name in a place: "Results → Deeper Search".
    function within(place) {
        const parts = place.split(" → ")
        return parts.length > 1 ? parts.slice(1).join(" → ") : ""
    }

    RowLayout {
        visible: coming.intro
        spacing: 10
        Text {
            text: coming.tab.title || ""
            font.family: Theme.sans
            font.pixelSize: 18
            font.weight: Font.DemiBold
            color: Theme.text
            Accessible.role: Accessible.Heading
        }
        Tag {
            visible: (coming.tab.tool || "").length > 0
            text: coming.tab.tool || ""
        }
    }

    Text {
        Layout.fillWidth: true
        Layout.maximumWidth: 720
        visible: coming.intro
        text: coming.tab.text || ""
        font.family: Theme.sans
        font.pixelSize: 14
        color: Theme.text2
        wrapMode: Text.Wrap
    }

    Callout {
        Layout.fillWidth: true
        Layout.maximumWidth: 720
        Layout.topMargin: 4
        visible: coming.intro
        tone: "info"
        title: qsTr("Not in this test build yet")
        text: coming.milestone.length > 0
            ? qsTr("This tab arrives with milestone %1. Everything it will hold is listed below; search (Ctrl K) already finds each item and brings you here.").arg(coming.milestone)
            : qsTr("Everything this tab will hold is listed below; search (Ctrl K) already finds each item and brings you here.")
    }

    Rectangle {
        Layout.fillWidth: true
        Layout.topMargin: coming.intro ? 6 : 0
        implicitHeight: list.implicitHeight + 2
        visible: coming.features.length > 0
        radius: 4
        color: Theme.field
        border.width: 1
        border.color: Theme.line
        clip: true

        ColumnLayout {
            id: list
            x: 1
            y: 1
            width: parent.width - 2
            spacing: 0

            Repeater {
                model: coming.features
                delegate: Rectangle {
                    id: row
                    required property var modelData
                    required property int index
                    readonly property bool marked: modelData.id === coming.highlight
                    Layout.fillWidth: true
                    implicitHeight: rowContent.implicitHeight + 18
                    color: marked ? Theme.selected : "transparent"
                    Accessible.role: Accessible.ListItem
                    Accessible.name: modelData.title + (row.marked ? ", " + qsTr("the item you searched for") : "")

                    Rectangle {
                        visible: row.marked
                        width: 3
                        height: parent.height
                        color: Theme.accent
                    }

                    RowLayout {
                        id: rowContent
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.leftMargin: 14
                        anchors.rightMargin: 14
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
                                wrapMode: Text.Wrap
                            }
                            Text {
                                Layout.fillWidth: true
                                visible: text.length > 0
                                text: {
                                    const where = coming.within(row.modelData.place)
                                    const terms = (row.modelData.terms || []).slice(0, 3).join(", ")
                                    return [where, terms].filter(t => t.length > 0).join("  ·  ")
                                }
                                font.family: Theme.mono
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
                            visible: (row.modelData.platforms || []).length === 1
                            text: (row.modelData.platforms || []).length === 1 && row.modelData.platforms[0] === "linux"
                                  ? qsTr("Linux only") : qsTr("Windows only")
                        }
                        Tag {
                            text: row.modelData.available ? qsTr("Started") : row.modelData.milestone
                            ink: row.modelData.available ? Theme.ok : Theme.text2
                        }
                    }

                    Rectangle {
                        anchors.bottom: parent.bottom
                        width: parent.width
                        height: 1
                        color: Theme.lineSoft
                        visible: row.index < coming.features.length - 1
                    }
                }
            }
        }
    }

    RowLayout {
        visible: coming.hiddenExpert > 0
        spacing: 10
        Text {
            text: coming.hiddenExpert === 1 ? qsTr("1 more item is for Expert mode.")
                                            : qsTr("%1 more items are for Expert mode.").arg(coming.hiddenExpert)
            font.family: Theme.sans
            font.pixelSize: 13
            color: Theme.text2
        }
        SButton {
            kind: "link"
            text: qsTr("Turn on Expert mode")
            font.pixelSize: 13
            onClicked: AppSettings.expertMode = true
        }
    }
}
