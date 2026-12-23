pragma ComponentBehavior: Bound
// Left side: drives, Windows volumes and image files. Choosing one opens it.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Shapes
import Salvor

Rectangle {
    id: panel
    property string currentPath: ""
    property string adminMessage: ""
    // After an update while Salvor was open only a new start helps (the window still asks
    // first if something is running); otherwise the engine is started again.
    function engineAgain() {
        if (!Engine.outdated) {
            Engine.restart()
            return
        }
        Desktop.restartWhenClosed(true)
        Window.window.close()
    }
    signal open(string path)
    signal openImage()
    signal refresh()
    color: Theme.panel

    ScrollView {
        id: scroll
        anchors.fill: parent
        contentWidth: availableWidth
        clip: true

        ColumnLayout {
            width: scroll.availableWidth
            spacing: 2

            Item { implicitHeight: 12 }

            SectionLabel {
                Layout.leftMargin: 20
                Layout.bottomMargin: 4
                text: qsTr("Drives")
            }

            Text {
                Layout.fillWidth: true
                Layout.leftMargin: 20
                Layout.rightMargin: 20
                visible: Engine.state === Engine.Starting || (Engine.listing && Engine.drives.length === 0)
                text: Engine.state === Engine.Starting ? qsTr("Starting Salvor's engine…") : qsTr("Looking for drives…")
                font.family: Theme.sans
                font.pixelSize: 13
                color: Theme.text2
            }

            Callout {
                Layout.fillWidth: true
                Layout.leftMargin: 12
                Layout.rightMargin: 12
                visible: Engine.state === Engine.Failed
                tone: "warn"
                title: Engine.outdated ? qsTr("Salvor needs to restart") : qsTr("Salvor's engine isn't running")
                text: Engine.problem
                SButton {
                    text: Engine.outdated ? qsTr("Restart Salvor") : qsTr("Try again")
                    onClicked: panel.engineAgain()
                }
                SButton {
                    kind: "quiet"
                    text: qsTr("Open the log")
                    onClicked: Desktop.openLog()
                }
            }

            Callout {
                Layout.fillWidth: true
                Layout.leftMargin: 12
                Layout.rightMargin: 12
                Layout.bottomMargin: 6
                visible: Engine.state === Engine.Ready && !Engine.admin
                tone: panel.adminMessage.length > 0 || Engine.outdated ? "warn" : "info"
                title: Engine.outdated ? qsTr("Salvor needs to restart")
                     : Engine.drives.length > 0 ? qsTr("Some drives may be missing") : qsTr("Drives need your permission")
                text: {
                    if (panel.adminMessage.length > 0)
                        return panel.adminMessage
                    if (!Engine.canElevate)
                        return qsTr("Reading drives needs admin rights, and polkit (pkexec) isn't installed. Start Salvor as root, or open an image file.")
                    return qsTr("Reading drives needs admin rights. Image files open without them. Salvor only reads from drives until you press a red Write button.")
                }
                SButton {
                    visible: Engine.canElevate
                    text: Engine.outdated ? qsTr("Restart Salvor")
                        : Engine.elevating ? qsTr("Waiting for the password prompt…") : qsTr("Allow Salvor to read drives")
                    enabled: !Engine.elevating
                    onClicked: {
                        if (Engine.outdated) {
                            panel.engineAgain()
                            return
                        }
                        panel.adminMessage = ""
                        Engine.grantAdmin()
                    }
                }
            }

            Repeater {
                model: Engine.drives
                delegate: SourceRow {
                    required property var modelData
                    Layout.fillWidth: true
                    Layout.leftMargin: 12
                    Layout.rightMargin: 12
                    title: Theme.sourceName(modelData)
                    subtitle: Theme.sourceFacts(modelData)
                    system: modelData.system
                    ledColor: modelData.read_only === true ? Theme.warn : Theme.ok
                    selected: panel.currentPath === modelData.path
                    onClicked: panel.open(modelData.path)
                }
            }

            Text {
                Layout.fillWidth: true
                Layout.leftMargin: 20
                Layout.rightMargin: 20
                visible: Engine.state === Engine.Ready && Engine.admin && !Engine.listing && Engine.drives.length === 0
                text: qsTr("No drives found. Connect the drive or card reader, then refresh.")
                font.family: Theme.sans
                font.pixelSize: 13
                color: Theme.text2
                wrapMode: Text.Wrap
            }

            SectionLabel {
                Layout.leftMargin: 20
                Layout.topMargin: 18
                Layout.bottomMargin: 4
                visible: Engine.volumes.length > 0
                text: qsTr("Volumes")
            }

            Repeater {
                model: Engine.volumes
                delegate: SourceRow {
                    required property var modelData
                    Layout.fillWidth: true
                    Layout.leftMargin: 12
                    Layout.rightMargin: 12
                    title: modelData.path.replace("\\\\.\\", "")
                    subtitle: Theme.bytes(modelData.size)
                    system: modelData.system
                    selected: panel.currentPath === modelData.path
                    onClicked: panel.open(modelData.path)
                }
            }

            SectionLabel {
                Layout.leftMargin: 20
                Layout.topMargin: 18
                Layout.bottomMargin: 4
                text: qsTr("Images")
            }

            Repeater {
                model: AppSettings.recentImages
                delegate: SourceRow {
                    required property string modelData
                    Layout.fillWidth: true
                    Layout.leftMargin: 12
                    Layout.rightMargin: 12
                    image: true
                    title: Desktop.fileName(modelData)
                    subtitle: modelData
                    selected: panel.currentPath === modelData
                    onClicked: panel.open(modelData)
                }
            }

            AbstractButton {
                id: openImageButton
                HandCursor {}
                Layout.fillWidth: true
                Layout.leftMargin: 12
                Layout.rightMargin: 12
                Layout.topMargin: 6
                padding: 9
                leftPadding: 12
                hoverEnabled: true
                Accessible.role: Accessible.Button
                Accessible.name: qsTr("Open image…")
                onClicked: panel.openImage()
                contentItem: Row {
                    spacing: 8
                    Glyph {
                        anchors.verticalCenter: parent.verticalCenter
                        name: "plus"
                        size: 12
                    }
                    Text {
                        text: qsTr("Open image…")
                        font.family: Theme.sans
                        font.pixelSize: 13
                        color: Theme.text
                    }
                }
                background: Item {
                    Rectangle {
                        anchors.fill: parent
                        radius: 4
                        color: openImageButton.hovered ? Theme.panelHover : "transparent"
                    }
                    Shape {
                        anchors.fill: parent
                        ShapePath {
                            strokeColor: openImageButton.visualFocus ? Theme.focus : Theme.buttonLine
                            strokeWidth: openImageButton.visualFocus ? 2 : 1
                            strokeStyle: ShapePath.DashLine
                            dashPattern: [3, 3]
                            fillColor: "transparent"
                            startX: 0.5; startY: 0.5
                            PathLine { x: openImageButton.width - 0.5; y: 0.5 }
                            PathLine { x: openImageButton.width - 0.5; y: openImageButton.height - 0.5 }
                            PathLine { x: 0.5; y: openImageButton.height - 0.5 }
                            PathLine { x: 0.5; y: 0.5 }
                        }
                    }
                }
            }

            SButton {
                Layout.leftMargin: 20
                Layout.topMargin: 14
                kind: "link"
                visible: Engine.state === Engine.Ready
                text: qsTr("Refresh drive list")
                font.pixelSize: 12
                onClicked: panel.refresh()
            }

            Item { implicitHeight: 18 }
        }
    }
}
