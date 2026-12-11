pragma ComponentBehavior: Bound
// The guided start: "What happened to your data?" Each answer opens the right tab
// with safe settings.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Salvor

Rectangle {
    id: page
    signal choose(string tab)
    signal skip()
    color: Theme.surface

    readonly property var answers: [
        { tab: "files", title: qsTr("I deleted files by mistake"),
          text: qsTr("Browse the drive and copy deleted files back. If they no longer show up there, a deep scan finds them by their contents."),
          tag: qsTr("Files · Deep scan") },
        { tab: "deep-scan", title: qsTr("I formatted a drive or memory card"),
          text: qsTr("Formatting usually leaves the files where they were. A deep scan reads every sector and rebuilds them."),
          tag: qsTr("Deep scan · PhotoRec") },
        { tab: "partitions", title: qsTr("A partition or drive letter disappeared"),
          text: qsTr("Search the drive for lost partitions and put the partition table back."),
          tag: qsTr("Partitions · Analyse") },
        { tab: "repair", title: qsTr("Windows says “You need to format the disk”"),
          text: qsTr("Usually a damaged boot sector. Salvor compares it with the backup copy on the drive and can rebuild it."),
          tag: qsTr("Repair · Boot sector") },
        { tab: "create-image", title: qsTr("The drive is failing: clicking, very slow or read errors"),
          text: qsTr("Copy it to an image file first, while it still reads, then recover from the copy."),
          tag: qsTr("Create image") }
    ]

    ScrollView {
        id: scroll
        anchors.fill: parent
        contentWidth: availableWidth

        ColumnLayout {
            x: 56
            width: Math.min(880, scroll.availableWidth - 112)
            spacing: 0

            Item { implicitHeight: 44 }
            SectionLabel {
                text: qsTr("Guided start")
                Layout.bottomMargin: 10
            }
            Text {
                Layout.fillWidth: true
                text: qsTr("What happened to your data?")
                font.family: Theme.sans
                font.pixelSize: 34
                font.weight: Font.DemiBold
                font.letterSpacing: -0.3
                color: Theme.text
                wrapMode: Text.Wrap
                Accessible.role: Accessible.Heading
            }
            Text {
                Layout.fillWidth: true
                Layout.maximumWidth: 640
                Layout.topMargin: 12
                Layout.bottomMargin: 28
                text: qsTr("Pick the closest match and Salvor opens the right tool with safe settings. Nothing is written to any drive unless you press a red Write button.")
                font.family: Theme.sans
                font.pixelSize: 16
                color: Theme.text2
                wrapMode: Text.Wrap
                lineHeight: 1.1
            }

            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 1
                color: Theme.line
            }
            Repeater {
                model: page.answers
                delegate: ColumnLayout {
                    id: answer
                    required property var modelData
                    required property int index
                    Layout.fillWidth: true
                    spacing: 0
                    AbstractButton {
                        id: rowButton
                        HandCursor {}
                        Layout.fillWidth: true
                        hoverEnabled: true
                        padding: 16
                        leftPadding: 12
                        rightPadding: 12
                        onClicked: page.choose(answer.modelData.tab)
                        Accessible.role: Accessible.Button
                        Accessible.name: answer.modelData.title
                        Accessible.description: answer.modelData.text
                        background: Rectangle {
                            color: rowButton.hovered ? Theme.hover : "transparent"
                            border.width: rowButton.visualFocus ? 2 : 0
                            border.color: Theme.focus
                        }
                        contentItem: RowLayout {
                            spacing: 16
                            Text {
                                Layout.preferredWidth: 40
                                text: String(answer.index + 1).padStart(2, "0")
                                font.family: Theme.mono
                                font.pixelSize: 12
                                color: Theme.text3
                            }
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 2
                                Text {
                                    Layout.fillWidth: true
                                    text: answer.modelData.title
                                    font.family: Theme.sans
                                    font.pixelSize: 17
                                    font.weight: Font.Medium
                                    color: Theme.text
                                    wrapMode: Text.Wrap
                                }
                                Text {
                                    Layout.fillWidth: true
                                    text: answer.modelData.text
                                    font.family: Theme.sans
                                    font.pixelSize: 14
                                    color: Theme.text2
                                    wrapMode: Text.Wrap
                                }
                            }
                            Tag {
                                text: answer.modelData.tag
                            }
                            Glyph {
                                name: "chevron"
                                size: 14
                            }
                        }
                    }
                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: 1
                        color: Theme.line
                    }
                }
            }

            Flow {
                Layout.fillWidth: true
                Layout.topMargin: 22
                spacing: 28
                SButton {
                    kind: "link"
                    text: qsTr("Skip this, show my drives")
                    font.pixelSize: 14
                    font.weight: Font.Medium
                    onClicked: page.skip()
                }
                SCheck {
                    checked: AppSettings.startScreen === "drives"
                    onToggled: AppSettings.startScreen = checked ? "drives" : "guided"
                    text: qsTr("Always open straight to the drive list")
                    ink: Theme.text2
                }
            }

            Callout {
                Layout.fillWidth: true
                Layout.maximumWidth: 640
                Layout.topMargin: 32
                tone: "info"
                text: qsTr("Recovering the drive Salvor is running from? Start Salvor from a USB stick instead, so nothing new gets written over what you want back.")
            }
            Item { implicitHeight: 40 }
        }
    }
}
