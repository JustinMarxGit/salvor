// Nothing chosen yet: points at the sources panel, remembers which tab search asked
// for, and offers the guided recovery.
import QtQuick
import QtQuick.Layouts
import Salvor

Rectangle {
    id: page
    property string tabTitle: ""
    signal guide()
    color: Theme.surface

    ColumnLayout {
        x: 56
        y: 44
        width: Math.min(640, page.width - 112)
        spacing: 12

        SectionLabel { text: page.tabTitle.length > 0 ? page.tabTitle : qsTr("Drives and images") }
        Text {
            Layout.fillWidth: true
            text: qsTr("Pick the drive")
            font.family: Theme.sans
            font.pixelSize: 28
            font.weight: Font.DemiBold
            color: Theme.text
            Accessible.role: Accessible.Heading
        }
        Text {
            Layout.fillWidth: true
            text: page.tabTitle.length > 0
                ? qsTr("Choose the drive or memory card it happened on, from the list on the left. Salvor opens it on the %1 tab.").arg(page.tabTitle)
                : qsTr("Choose a drive, memory card or image file from the list on the left. Salvor only reads from it until you press a red Write button.")
            font.family: Theme.sans
            font.pixelSize: 16
            color: Theme.text2
            wrapMode: Text.Wrap
        }
        SButton {
            Layout.topMargin: 4
            kind: "link"
            text: qsTr("New to recovering files? Let Salvor take you through it, step by step")
            font.pixelSize: 14
            onClicked: page.guide()
        }
        Callout {
            Layout.fillWidth: true
            Layout.topMargin: 12
            visible: Engine.state === Engine.Ready && !Engine.admin
            tone: "info"
            title: qsTr("Don't see your drive?")
            text: qsTr("Drives appear once you allow Salvor to read them. Disk image files open without that.")
            SButton {
                visible: Engine.canElevate
                enabled: !Engine.elevating
                text: Engine.elevating ? qsTr("Waiting for the password prompt…") : qsTr("Allow Salvor to read drives")
                onClicked: Engine.grantAdmin()
            }
        }
    }
}
