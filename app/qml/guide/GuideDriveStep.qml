pragma ComponentBehavior: Bound
// Guided recovery, step 2: which drive, and which part of it when there's more than
// one. Reading drives needs admin access, so that's asked for here, in plain words.
import QtQuick
import QtQuick.Dialogs
import QtQuick.Layouts
import Salvor

ColumnLayout {
    id: page
    required property GuideState guide
    Layout.fillWidth: true
    spacing: 8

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
    Connections {
        target: Engine
        function onAdminFailed(message) {
            page.adminMessage = message
        }
    }

    // What kind of drive it is, as people would say it.
    function driveKind(d) {
        if (d.system)
            return qsTr("The drive this computer runs from")
        switch (d.bus) {
        case "usb": return qsTr("USB drive or card reader")
        case "sd": return qsTr("Memory card")
        case "sata": case "nvme": case "scsi": case "sas": return qsTr("Inside this computer")
        case "virtio": case "virtual": return qsTr("Virtual drive")
        default: return Theme.busLabel(d.bus)
        }
    }
    readonly property bool chosenIsImage: guide.drivePath.length > 0 && guide.driveListed === null
        && (guide.driveResult === null || guide.driveResult.source.image === true)
    readonly property var warnings: {
        const result = guide.driveResult
        if (!result)
            return []
        const wanted = ["bitlocker"]
        if (guide.situation === "deleted" || guide.situation === "formatted" || guide.situation === "not-sure")
            wanted.push("trim")
        return result.warnings.filter(w => wanted.indexOf(w.code) >= 0)
    }

    GuideHeading {
        title: qsTr("Which drive were the files on?")
        text: qsTr("Connect it now if it isn't. Salvor only reads it: nothing on it is changed.")
    }

    // ---- reaching the drives ----
    Text {
        Layout.fillWidth: true
        visible: Engine.state === Engine.Starting
        text: qsTr("Starting Salvor's engine…")
        font.family: Theme.sans
        font.pixelSize: 14
        color: Theme.text2
    }
    Callout {
        Layout.fillWidth: true
        visible: Engine.state === Engine.Failed
        tone: "warn"
        title: Engine.outdated ? qsTr("Salvor needs to restart") : qsTr("Salvor's engine isn't running")
        text: Engine.problem
        SButton {
            kind: "primary"
            text: Engine.outdated ? qsTr("Restart Salvor") : qsTr("Try again")
            onClicked: page.engineAgain()
        }
    }
    Callout {
        Layout.fillWidth: true
        Layout.bottomMargin: 6
        visible: Engine.state === Engine.Ready && !Engine.admin
        tone: page.adminMessage.length > 0 || Engine.outdated ? "warn" : "info"
        title: Engine.outdated ? qsTr("Salvor needs to restart") : qsTr("Salvor needs your permission to read drives")
        text: page.adminMessage.length > 0 ? page.adminMessage
            : Engine.canElevate ? qsTr("Your computer asks for your password once. Salvor uses it only to read drives, never to change them.")
            : qsTr("Reading drives needs admin rights, and this computer has no way to ask for them (polkit isn't installed). Start Salvor as an administrator, or open a disk image file instead.")
        SButton {
            visible: Engine.canElevate
            // the step's main action only until something is chosen: then it's Next
            kind: page.guide.drivePath.length === 0 || Engine.outdated ? "primary" : "default"
            enabled: !Engine.elevating
            text: Engine.outdated ? qsTr("Restart Salvor")
                : Engine.elevating ? qsTr("Waiting for the password prompt…") : qsTr("Allow Salvor to read drives")
            onClicked: {
                if (Engine.outdated) {
                    page.engineAgain()
                    return
                }
                page.adminMessage = ""
                Engine.grantAdmin()
            }
        }
    }

    // ---- the drives ----
    // The chosen drive drawn to scale, the part to be searched at full strength.
    Component {
        id: stripOfChosen
        DriveStrip {
            result: page.guide.driveResult
            selectedIndex: page.guide.part !== null ? page.guide.part.index : -1
        }
    }
    GuideChoice {
        visible: page.chosenIsImage
        text: Desktop.fileName(page.guide.drivePath)
        detail: qsTr("Disk image file")
        facts: page.guide.driveResult ? Theme.bytes(page.guide.driveResult.source.size) : ""
        chosen: true
        below: page.guide.driveResult !== null ? stripOfChosen : null
    }
    Repeater {
        model: Engine.drives
        delegate: GuideChoice {
            required property var modelData
            text: Theme.sourceName(modelData)
            detail: page.driveKind(modelData)
            facts: Theme.bytes(modelData.size)
            tag: modelData.system ? qsTr("System") : ""
            chosen: page.guide.drivePath === modelData.path
            below: chosen && page.guide.driveResult !== null ? stripOfChosen : null
            onClicked: page.guide.chooseDrive(modelData.path)
        }
    }
    SectionLabel {
        Layout.topMargin: 10
        visible: Engine.volumes.length > 0
        text: qsTr("Drive letters")
    }
    Repeater {
        model: Engine.volumes
        delegate: GuideChoice {
            required property var modelData
            text: modelData.path.replace("\\\\.\\", "")
            detail: qsTr("Drive letter")
            facts: Theme.bytes(modelData.size)
            tag: modelData.system ? qsTr("System") : ""
            chosen: page.guide.drivePath === modelData.path
            onClicked: page.guide.chooseDrive(modelData.path)
        }
    }
    Text {
        Layout.fillWidth: true
        visible: Engine.state === Engine.Ready && Engine.admin && Engine.drives.length === 0
        text: Engine.listing ? qsTr("Looking for drives…") : qsTr("No drives found. Connect the drive or card reader, then press Refresh.")
        font.family: Theme.sans
        font.pixelSize: 14
        color: Theme.text2
        wrapMode: Text.Wrap
    }
    Flow {
        Layout.fillWidth: true
        Layout.topMargin: 6
        spacing: 24
        SButton {
            visible: Engine.state === Engine.Ready && Engine.admin
            kind: "link"
            enabled: !Engine.listing
            text: Engine.listing ? qsTr("Looking for drives…") : qsTr("Refresh")
            onClicked: Engine.refreshSources()
        }
        SButton {
            visible: Engine.state === Engine.Ready
            kind: "link"
            text: qsTr("Recover from a disk image file instead…")
            onClicked: imageDialog.open()
        }
    }

    // ---- the drive chosen ----
    RowLayout {
        Layout.topMargin: 14
        // the drive is read once the engine is up
        visible: page.guide.driveReading && Engine.state === Engine.Ready
        spacing: 10
        Led {
            color: Theme.warn
            glow: false
        }
        Text {
            text: qsTr("Reading %1…").arg(page.guide.driveName)
            font.family: Theme.sans
            font.pixelSize: 14
            color: Theme.text2
        }
    }
    Callout {
        Layout.fillWidth: true
        Layout.topMargin: 14
        visible: page.guide.driveError.length > 0
        tone: "warn"
        title: qsTr("Salvor couldn't read this drive")
        text: page.guide.driveError
        SButton {
            text: qsTr("Try again")
            onClicked: page.guide.readDrive()
        }
    }

    Callout {
        Layout.fillWidth: true
        Layout.topMargin: 14
        visible: page.guide.driveIsSystem
        tone: "warn"
        title: qsTr("This is the drive your computer runs from")
        text: qsTr("Your computer writes to it all the time, which can overwrite deleted files. The safest way is to shut down and connect this drive to another computer. If you go on, close your other programs, and save what Salvor finds to a different drive.")
    }
    Repeater {
        model: page.warnings
        delegate: Callout {
            required property var modelData
            Layout.fillWidth: true
            Layout.topMargin: 6
            tone: "warn"
            title: modelData.title
            text: modelData.text
        }
    }

    // Which part of the drive.
    ColumnLayout {
        Layout.fillWidth: true
        Layout.topMargin: 22
        visible: page.guide.driveResult !== null && page.guide.asksForPart
        spacing: 8
        Text {
            Layout.fillWidth: true
            text: qsTr("Which part of the drive?")
            font.family: Theme.sans
            font.pixelSize: 20
            font.weight: Font.DemiBold
            color: Theme.text
            Accessible.role: Accessible.Heading
        }
        Text {
            Layout.fillWidth: true
            Layout.bottomMargin: 6
            text: qsTr("This drive is divided into %1 parts. Files are usually on the biggest one; if you're not sure, search the whole drive.", "", page.guide.parts.length).arg(page.guide.parts.length)
            font.family: Theme.sans
            font.pixelSize: 15
            color: Theme.text2
            wrapMode: Text.Wrap
        }
        Repeater {
            model: page.guide.parts
            delegate: GuideChoice {
                required property var modelData
                text: page.guide.partTitle(modelData)
                detail: qsTr("%1 file system").arg(modelData.fs_name || modelData.fs)
                facts: Theme.bytes(modelData.size)
                chosen: page.guide.part !== null && page.guide.part.start === modelData.start
                onClicked: page.guide.choosePart(modelData)
            }
        }
        GuideChoice {
            text: qsTr("The whole drive")
            detail: qsTr("Every part of it, for when you're not sure. Takes longer.")
            facts: page.guide.driveSource ? Theme.bytes(page.guide.driveSource.size) : ""
            chosen: page.guide.part === null
            onClicked: page.guide.choosePart(null)
        }
    }
    // what the boot check found, when it offers no repair (GuideState.bootFinding)
    Text {
        Layout.fillWidth: true
        Layout.maximumWidth: 640
        Layout.topMargin: 14
        visible: text.length > 0
        text: page.guide.bootFinding
        font.family: Theme.sans
        font.pixelSize: 14
        color: Theme.text2
        wrapMode: Text.Wrap
    }
    Text {
        Layout.fillWidth: true
        Layout.topMargin: 14
        visible: page.guide.driveResult !== null && !page.guide.asksForPart && page.guide.route === null
        text: page.guide.situation === "lost-partition"
            ? qsTr("Salvor will search the whole drive, %1, since its map of parts can't be trusted.").arg(Theme.bytes(page.guide.searchSize))
            : page.guide.part !== null
                ? qsTr("Salvor will search %1 (%2).").arg(page.guide.partTitle(page.guide.part)).arg(Theme.bytes(page.guide.part.size))
                : qsTr("Salvor will search the whole drive, %1.").arg(Theme.bytes(page.guide.searchSize))
        font.family: Theme.sans
        font.pixelSize: 14
        color: Theme.text2
        wrapMode: Text.Wrap
    }
    // the file system in small type, with what it is, for whoever wonders
    Text {
        Layout.fillWidth: true
        Layout.topMargin: -2
        readonly property string fs: page.guide.part !== null ? (page.guide.part.fs_name || page.guide.part.fs || "") : ""
        visible: page.guide.driveResult !== null && !page.guide.asksForPart && page.guide.situation !== "lost-partition"
            && page.guide.route === null && fs.length > 0 && fs.toLowerCase() !== "unknown"
        readonly property var source: page.guide.driveSource
        text: (source && source.image ? qsTr("File system: %1, the way the image keeps track of its files.")
             : source && source.bus === "sd" ? qsTr("File system: %1, the way the card keeps track of its files.")
             : qsTr("File system: %1, the way the drive keeps track of its files.")).arg(fs)
        font.family: Theme.sans
        font.pixelSize: 12
        color: Theme.text3
        wrapMode: Text.Wrap
    }

    // How to get them back, when a tab usually does better than the search (GuideState.route):
    // asked like the part of the drive, the tab first; the footer's button follows.
    ColumnLayout {
        id: routeQuestion
        Layout.fillWidth: true
        Layout.topMargin: 22
        readonly property var route: page.guide.route
        readonly property string routeTab: page.guide.routeTab
        readonly property string name: page.guide.driveName
        readonly property string partName: route !== null && route.tab === "repair" && page.guide.bootTarget !== null
            ? page.guide.partWords(page.guide.bootTarget) : ""
        visible: route !== null
        spacing: 8
        // Said and brought into view once, when it appears.
        onRouteTabChanged: if (routeTab.length > 0)
            Qt.callLater(() => {
                page.guide.revealWanted(routeQuestion)
                Accessible.announce(routeHeading.text + ". " + routeLead.text)
            })
        Text {
            id: routeHeading
            Layout.fillWidth: true
            text: qsTr("How do you want to get them back?")
            font.family: Theme.sans
            font.pixelSize: 20
            font.weight: Font.DemiBold
            color: Theme.text
            Accessible.role: Accessible.Heading
        }
        Text {
            id: routeLead
            Layout.fillWidth: true
            Layout.maximumWidth: 640
            Layout.bottomMargin: 6
            readonly property var route: routeQuestion.route
            text: route === null ? ""
                : route.tab === "partitions" && page.guide.situation === "format-prompt"
                    ? qsTr("Salvor finds no parts on %1, so its map of them is probably damaged. Partitions, Salvor's tool for lost parts, looks for them. If it finds one, you can copy the files straight off it, names and all, without changing the drive; it goes back on the map only if you press Write.").arg(routeQuestion.name)
                : route.tab === "partitions"
                    ? qsTr("Partitions, Salvor's tool for lost parts, looks for the lost part on %1. If it finds it, you can copy the files straight off it, names and all, without changing the drive. It goes back on the drive's map only if you press Write.").arg(routeQuestion.name)
                : route.tab === "repair" && route.fix === "rebuild"
                    ? qsTr("The record at the start of %1 that tells the computer how to open it is damaged, and there's no good backup of it. Repair, Salvor's tool for this, can often rebuild it from what the partition still holds. You look over the change first; nothing is written until you press Write.").arg(routeQuestion.partName)
                : route.tab === "repair"
                    ? qsTr("The record at the start of %1 that tells the computer how to open it is damaged, but its backup copy is good. Repair, Salvor's tool for this, can put the backup back. You look over the change first; nothing is written until you press Write.").arg(routeQuestion.partName)
                : qsTr("A failing drive can get worse each time it's read. Create image, Salvor's tool for this, copies all of %1 into one image file on another drive, reading it one time; then you recover from the copy instead. The other drive needs %2 free.").arg(routeQuestion.name).arg(Theme.bytes(page.guide.driveSource ? page.guide.driveSource.size : 0))
            font.family: Theme.sans
            font.pixelSize: 15
            color: Theme.text2
            wrapMode: Text.Wrap
        }
        GuideChoice {
            readonly property var route: routeQuestion.route
            text: route === null ? ""
                : route.tab === "partitions" ? (page.guide.situation === "format-prompt" ? qsTr("Look for the missing parts") : qsTr("Look for the lost part"))
                : route.tab === "repair" ? qsTr("Repair %1").arg(routeQuestion.partName)
                : qsTr("Copy the whole drive first")
            detail: route === null ? ""
                : route.tab === "partitions" ? qsTr("Opens Partitions · keeps the files' names")
                : route.tab === "repair" ? (route.fix === "rebuild" ? qsTr("Opens Repair · rebuilt from what the partition holds") : qsTr("Opens Repair · from its backup copy, names and all"))
                : qsTr("Opens Create image · then you recover from the copy")
            tag: qsTr("Recommended")
            chosen: page.guide.takeRoute
            onClicked: page.guide.takeRoute = true
        }
        GuideChoice {
            text: routeQuestion.routeTab === "create-image" ? qsTr("Search the drive now") : qsTr("Copy the files out, without their names")
            detail: routeQuestion.routeTab === "create-image"
                ? qsTr("The guide reads the drive one time, for just the kinds of files you choose, without their names.")
                : qsTr("For the kinds of files you choose, the guide searches %1.").arg(page.guide.scopeText())
            chosen: !page.guide.takeRoute
            onClicked: page.guide.takeRoute = false
        }
    }

    FileDialog {
        id: imageDialog
        title: qsTr("Open a disk image")
        nameFilters: [qsTr("Disk images (*.img *.dd *.raw *.bin *.iso *.dsk *.001)"), qsTr("All files (*)")]
        onAccepted: {
            const path = Desktop.localPath(selectedFile)
            AppSettings.addRecentImage(path)
            page.guide.chooseDrive(path)
        }
    }
}
