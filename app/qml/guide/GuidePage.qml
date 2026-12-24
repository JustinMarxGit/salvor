pragma ComponentBehavior: Bound
// Guided recovery: one question at a time, in plain words, from what happened to the
// recovered files, for someone who has never recovered a file. Skip the guide opens
// the full interface with the choices made so far (Main.qml). This file lays the guide
// out; the answers and what follows from them are in GuideState, and the steps are the
// Guide*Step files.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Salvor

Rectangle {
    id: page
    color: Theme.surface
    // Leave the guide for the full interface; Main reads the choices.
    signal skip()
    // Leave for a tab the guide recommends (GuideState.route).
    signal leave(string tab)
    // A line for the Activity panel.
    signal noted(string text)

    GuideState {
        id: wizard
        shown: page.visible
        onNoted: text => page.noted(text)
        onLeaveWanted: tab => page.leave(tab)
    }

    // What Main reads when the guide is skipped, and the screenshot aid (GuideState).
    readonly property string drivePath: wizard.drivePath
    readonly property var driveResult: wizard.driveResult
    readonly property string situation: wizard.situation
    readonly property string searchState: wizard.searchState
    readonly property var route: wizard.route
    function carried() {
        return wizard.carried()
    }
    function devStart(spec, path) {
        wizard.devStart(spec, path)
    }
    // Leaving for a tab the guide recommends: the button, and what happens there.
    function routeButton(tab) {
        return tab === "partitions" ? qsTr("Go to Partitions") : tab === "repair" ? qsTr("Go to Repair") : qsTr("Go to Create image")
    }
    // What to press on arrival: on Repair, Treat it as… first when TestDisk holds the fix
    // back until it knows the filesystem (named as the Repair tab names it), else the fix.
    function routeWhere(route) {
        if (route === null)
            return ""
        const kind = route.typeFirst === "fat32" ? "FAT32" : route.typeFirst === "ntfs" ? "NTFS" : "exFAT"
        const there = route.tab === "partitions" ? qsTr("there, press Quick Search")
            : route.tab === "repair" && route.typeFirst ? qsTr("there, press Treat it as %1, then the fix").arg(kind)
            : route.tab === "repair" ? qsTr("there, press %1").arg(Theme.repairName(route.fix))
            : qsTr("there, press Create the image")
        return qsTr("This leaves the guide: %1. To come back, click Salvor at the top left.").arg(there)
    }

    // Each step starts at the top.
    Connections {
        target: wizard
        function onStepChanged() {
            (scroll.contentItem as Flickable).contentY = 0
        }
        function onRevealWanted(item) {
            revealTimer.item = item
            revealTimer.restart()
        }
    }
    // Scrolled just far enough to show an item, as when a recommended tab appears: once
    // the layout has made room for it.
    Timer {
        id: revealTimer
        property Item item: null
        interval: 80
        onTriggered: {
            const flick = scroll.contentItem as Flickable
            if (!item || !item.visible)
                return
            const top = item.mapToItem(flick.contentItem, 0, 0).y
            const bottom = top + item.height
            // its top stays in view when it's taller than the view
            if (bottom > flick.contentY + flick.height)
                flick.contentY = Math.min(top - 16, bottom - flick.height + 16, Math.max(0, flick.contentHeight - flick.height))
        }
    }

    // ---- the margin notes ------------------------------------------------------------------
    readonly property var notes: [
        [{ title: qsTr("Salvor only reads"),
           text: qsTr("It never changes the drive you're recovering from. The files you choose from what it finds are saved to a different drive.") },
         { title: qsTr("Act soon"),
           text: qsTr("Every file saved onto that drive from now on can land on top of the ones you want back.") }],
        [{ title: qsTr("Can't see your drive?"),
           // Refresh is there only once Salvor may read drives
           text: Engine.admin
               ? qsTr("Plug it in, wait a few seconds, then press Refresh. Memory cards need a card reader. Phones and tablets don't show up as drives: Salvor can only search their memory card, if they have one.")
               : Engine.canElevate
                   ? qsTr("Plug it in, then press Allow Salvor to read drives: drives show up once it can. Memory cards need a card reader. Phones and tablets don't show up as drives: Salvor can only search their memory card, if they have one.")
                   : qsTr("Plug it in. Drives show up once Salvor can read them: the note beside the list says how. Memory cards need a card reader. Phones and tablets don't show up as drives: Salvor can only search their memory card, if they have one.") },
         { title: qsTr("Parts of a drive"),
           text: qsTr("A drive can be divided into parts (partitions), each with its own name or drive letter. Salvor asks which one when there's more than one.") }],
        [{ title: qsTr("Why choose?"),
           text: qsTr("Salvor recognises files by what's inside them. Asking only for what you need keeps the results easier to go through; the search takes about as long either way.") },
         { title: qsTr("New names"),
           text: qsTr("Files come back with numbers for names and without their folders, because the drive's list of names is usually what was lost. You can rename the ones you keep.") }],
        [{ title: qsTr("How long?"),
           text: qsTr("Salvor reads the drive from start to end once. Big drives take hours; the time left shows once it's going.") },
         { title: qsTr("Nothing copied yet"),
           text: qsTr("Salvor makes a list of what it finds. You choose what to save, and where, when it's done.") },
         { title: qsTr("Keep using your computer"),
           text: qsTr("You can work while it searches. Just don't save anything onto the drive being searched.") },
         { title: qsTr("Stopping"),
           text: qsTr("You can stop at any time. The files found so far stay on the list.") }],
        [{ title: qsTr("Choosing"),
           text: qsTr("Tick the files you want and press Save. Salvor asks where to put them each time, unless you tell it to remember a folder.") },
         { title: qsTr("Why another drive?"),
           text: qsTr("Saving onto the drive you're recovering from could overwrite the very files you want back, so Salvor won't.") },
         { title: qsTr("Keep them safe"),
           text: qsTr("Copy the files you want to keep somewhere safe, such as another drive or a cloud backup, before using the old drive again.") },
         { title: qsTr("Other copies"),
           text: qsTr("Missing something? Look for other copies too: cloud backups, email attachments, phones and old computers.") }]
    ]

    // ---- layout ----------------------------------------------------------------------------
    readonly property real margin: width >= 1000 ? 56 : 32
    readonly property real frameWidth: Math.min(1120, width - 2 * margin)
    readonly property bool wide: frameWidth >= 980

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // ---- title and steps ----
        ColumnLayout {
            Layout.fillWidth: false
            Layout.preferredWidth: page.frameWidth
            Layout.leftMargin: page.margin
            Layout.topMargin: 22
            Layout.bottomMargin: 16
            spacing: 14

            RowLayout {
                Layout.fillWidth: true
                spacing: 16
                SectionLabel {
                    Layout.fillWidth: true
                    text: qsTr("Guided recovery · step %1 of %2").arg(wizard.step + 1).arg(wizard.stepTitles.length)
                }
                SButton {
                    kind: "link"
                    text: wizard.step === 0 && wizard.situation.length === 0 ? qsTr("Skip the guide, show my drives")
                        : qsTr("Skip the guide, show all the tools")
                    font.pixelSize: 13
                    onClicked: page.skip()
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 6
                Accessible.role: Accessible.List
                Accessible.name: qsTr("Steps")
                Repeater {
                    model: wizard.stepTitles
                    delegate: AbstractButton {
                        id: stepButton
                        HandCursor {}
                        required property string modelData
                        required property int index
                        readonly property bool current: wizard.step === index
                        readonly property bool passed: index < wizard.step
                        Layout.fillWidth: true
                        Layout.preferredWidth: 1
                        enabled: wizard.canGoTo(index)
                        hoverEnabled: true
                        padding: 0
                        topPadding: 0
                        bottomPadding: 4
                        Accessible.role: Accessible.ListItem
                        Accessible.name: qsTr("Step %1: %2").arg(index + 1).arg(modelData)
                            + (current ? ", " + qsTr("current step") : (passed ? ", " + qsTr("done") : ""))
                        onClicked: wizard.goTo(index)
                        contentItem: ColumnLayout {
                            spacing: 7
                            Rectangle {
                                Layout.fillWidth: true
                                implicitHeight: 2
                                color: stepButton.current ? Theme.accent
                                    : (stepButton.passed ? (stepButton.hovered && stepButton.enabled ? Theme.text : Theme.text2) : Theme.line)
                            }
                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 6
                                Item {
                                    implicitWidth: 16
                                    implicitHeight: 14
                                    Glyph {
                                        anchors.verticalCenter: parent.verticalCenter
                                        visible: stepButton.passed
                                        name: "check"
                                        size: 12
                                        color: Theme.text2
                                    }
                                    Text {
                                        anchors.verticalCenter: parent.verticalCenter
                                        visible: !stepButton.passed
                                        text: String(stepButton.index + 1).padStart(2, "0")
                                        font.family: Theme.mono
                                        font.pixelSize: 11
                                        color: stepButton.current ? Theme.text : Theme.text3
                                    }
                                }
                                Text {
                                    Layout.fillWidth: true
                                    text: stepButton.modelData
                                    font.family: Theme.sans
                                    font.pixelSize: 13
                                    font.weight: stepButton.current ? Font.DemiBold : Font.Normal
                                    font.underline: stepButton.enabled && stepButton.hovered
                                    color: stepButton.current || stepButton.passed ? Theme.text : Theme.text3
                                    elide: Text.ElideRight
                                }
                            }
                        }
                        background: Rectangle {
                            anchors.fill: parent
                            anchors.margins: -3
                            radius: 4
                            color: "transparent"
                            border.width: stepButton.visualFocus ? 2 : 0
                            border.color: Theme.focus
                        }
                    }
                }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            implicitHeight: 1
            color: Theme.line
        }

        // ---- the step ----
        ScrollView {
            id: scroll
            Layout.fillWidth: true
            Layout.fillHeight: true
            contentWidth: availableWidth
            clip: true
            // shown whenever there's more below, so nothing looks like the last option
            // when it isn't
            ScrollBar.vertical.policy: scroll.contentHeight > scroll.availableHeight ? ScrollBar.AlwaysOn : ScrollBar.AsNeeded

            GridLayout {
                x: page.margin
                width: page.frameWidth
                columns: page.wide ? 2 : 1
                columnSpacing: 56
                rowSpacing: 28

                ColumnLayout {
                    Layout.alignment: Qt.AlignTop
                    Layout.fillWidth: true
                    Layout.maximumWidth: 740
                    Layout.topMargin: 24
                    Layout.bottomMargin: page.wide ? 24 : 0
                    spacing: 0

                    GuideSituationStep {
                        guide: wizard
                        visible: wizard.step === 0
                    }
                    GuideDriveStep {
                        guide: wizard
                        visible: wizard.step === 1
                    }
                    GuideKindsStep {
                        guide: wizard
                        visible: wizard.step === 2
                    }
                    GuideSearchStep {
                        guide: wizard
                        visible: wizard.step === 3
                    }
                    GuideResultsStep {
                        guide: wizard
                        visible: wizard.step === 4
                    }
                }

                ColumnLayout {
                    Layout.alignment: Qt.AlignTop
                    Layout.preferredWidth: page.wide ? 280 : -1
                    Layout.maximumWidth: page.wide ? 280 : 740
                    Layout.fillWidth: !page.wide
                    Layout.topMargin: page.wide ? 96 : 0
                    Layout.bottomMargin: 40
                    spacing: 18
                    Repeater {
                        model: page.notes[wizard.step]
                        delegate: GuideNote {
                            required property var modelData
                            title: modelData.title
                            text: modelData.text
                        }
                    }
                    // A setting rather than an answer, so it sits with the notes, where
                    // it isn't taken for one of the answers or cut off below them.
                    ColumnLayout {
                        Layout.fillWidth: true
                        visible: wizard.step === 0
                        spacing: 12
                        Rectangle {
                            Layout.fillWidth: true
                            implicitHeight: 1
                            color: Theme.line
                        }
                        SCheck {
                            id: skipGuide
                            Layout.fillWidth: true
                            textWidth: skipGuide.width - skipGuide.indicator.width - skipGuide.spacing
                            checked: AppSettings.startScreen === "drives"
                            onToggled: AppSettings.startScreen = checked ? "drives" : "guided"
                            text: qsTr("Next time, open straight to the drive list")
                            description: qsTr("For people who know their way around. The guide stays under Help.")
                            ink: Theme.text2
                        }
                    }
                }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            implicitHeight: 1
            color: Theme.line
        }

        // ---- the way on ----
        RowLayout {
            Layout.fillWidth: false
            Layout.preferredWidth: page.frameWidth
            Layout.leftMargin: page.margin
            Layout.topMargin: 14
            Layout.bottomMargin: 14
            spacing: 12

            Text {
                Layout.fillWidth: true
                text: {
                    if (wizard.step === 3 && wizard.searchState === "running")
                        return qsTr("You can use your computer while Salvor searches. Don't save anything onto %1.").arg(wizard.driveName)
                    if (wizard.step === 4)
                        return qsTr("Save as many of the files as you like, as often as you like. For Salvor's other tools, choose Skip the guide at the top.")
                    if (wizard.blocker.length === 0 && wizard.leavesForRoute)
                        return page.routeWhere(wizard.route)
                    return wizard.blocker
                }
                font.family: Theme.sans
                font.pixelSize: 13
                color: Theme.text2
                wrapMode: Text.Wrap
            }
            SButton {
                visible: wizard.step > 0 && !wizard.locked
                text: qsTr("Back")
                font.pixelSize: 14
                onClicked: wizard.back()
            }
            SButton {
                visible: wizard.step < 3
                // On the drive step it follows the way chosen there: a tab, or the search.
                kind: "primary"
                text: wizard.leavesForRoute ? page.routeButton(wizard.routeTab) : qsTr("Next")
                font.pixelSize: 14
                font.weight: Font.Medium
                enabled: wizard.blocker.length === 0
                Accessible.description: wizard.leavesForRoute ? page.routeWhere(wizard.route) : ""
                onClicked: {
                    if (wizard.leavesForRoute)
                        wizard.leaveWanted(wizard.routeTab)
                    else
                        wizard.next()
                }
            }
            SButton {
                visible: wizard.step === 3 && wizard.searchState === "ready"
                kind: "primary"
                text: qsTr("Start the search")
                font.pixelSize: 14
                font.weight: Font.Medium
                enabled: wizard.blocker.length === 0
                onClicked: wizard.startSearch()
            }
            SButton {
                visible: wizard.step === 4
                text: qsTr("Recover something else")
                font.pixelSize: 14
                onClicked: wizard.startOver()
            }
        }
    }
}
