// The strip under the title bar when a new version is out, on its way or ready, and
// when an update the user started didn't work. Settings → Updates has the rest.
import QtQuick
import QtQuick.Layouts
import Salvor

Rectangle {
    id: banner
    readonly property string version: Updater.newVersion
    readonly property bool open: Updater.state === Updater.Available || Updater.state === Updater.Ready
    // Something the user started didn't work; the problem says what.
    readonly property bool alert: open && Updater.alert
    readonly property string message: {
        switch (Updater.state) {
        case Updater.Downloading:
            return qsTr("Downloading Salvor %1…").arg(version)
        case Updater.Installing:
            return qsTr("Starting Salvor %1. This window closes once it's running.").arg(version)
        case Updater.Ready:
            return alert ? Updater.problem : qsTr("Salvor %1 is downloaded and checked. Restart Salvor to start using it.").arg(version)
        case Updater.Available:
            if (alert)
                return Updater.problem
            if (Updater.kind === "package")
                return qsTr("Salvor %1 is out. Your package manager will offer it.").arg(version)
            return qsTr("Salvor %1 is out.").arg(version)
        }
        return ""
    }

    visible: Updater.attention
    implicitHeight: visible ? Math.max(44, row.implicitHeight + 14) : 0
    color: alert ? Theme.warnWash : Theme.infoWash
    Accessible.role: Accessible.AlertMessage
    Accessible.name: message

    Rectangle {
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        height: 1
        color: banner.alert ? Theme.warnWashLine : Theme.line
    }
    // How much has arrived, along the bottom edge.
    Rectangle {
        visible: Updater.state === Updater.Downloading
        anchors.left: parent.left
        anchors.bottom: parent.bottom
        height: 2
        width: parent.width * Updater.progress
        color: Theme.accent
    }

    RowLayout {
        id: row
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        anchors.leftMargin: 20
        anchors.rightMargin: 14
        spacing: 10

        Led {
            Layout.alignment: Qt.AlignVCenter
            color: banner.alert ? Theme.warn : Theme.accent
        }
        Text {
            Layout.fillWidth: true
            text: banner.message
            font.family: Theme.sans
            font.pixelSize: 13
            color: Theme.text
            wrapMode: Text.Wrap
            maximumLineCount: 3
            elide: Text.ElideRight
        }
        Text {
            visible: Updater.state === Updater.Downloading
            text: qsTr("%1 %").arg(Math.floor(Updater.progress * 100))
            font.family: Theme.mono
            font.pixelSize: 12
            color: Theme.text2
        }
        SButton {
            visible: banner.open && !banner.alert && Updater.notes.toString().length > 0
            kind: "quiet"
            text: Updater.canDownload || Updater.kind === "package" ? qsTr("What's new") : qsTr("Open the release page")
            onClicked: Qt.openUrlExternally(Updater.notes)
        }
        SButton {
            visible: Updater.state === Updater.Available && Updater.canDownload && !Updater.rolledBack
            text: banner.alert ? qsTr("Try again") : qsTr("Download")
            onClicked: Updater.download()
        }
        SButton {
            visible: Updater.state === Updater.Ready
            text: banner.alert ? qsTr("Try again") : qsTr("Restart now")
            onClicked: Updater.install()
        }
        SButton {
            visible: Updater.state === Updater.Downloading
            kind: "quiet"
            text: qsTr("Cancel")
            onClicked: Updater.cancel()
        }
        SButton {
            visible: banner.alert && Updater.rolledBack
            kind: "quiet"
            text: qsTr("Open the log")
            onClicked: Desktop.openLog()
        }
        SButton {
            visible: banner.open
            kind: "quiet"
            text: banner.alert ? qsTr("OK") : qsTr("Later")
            onClicked: Updater.dismiss()
        }
    }
}
