pragma ComponentBehavior: Bound
// Settings holds defaults only; a drive's own values live on that drive's tabs.
// One category per tab-like area, in the order of the plan.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Salvor

Popup {
    id: dialog
    property string category: "general"
    function show(name) {
        if (name)
            category = name
        open()
    }

    modal: true
    focus: true
    anchors.centerIn: Overlay.overlay
    width: Math.min(860, (parent ? parent.width : 900) - 80)
    height: Math.min(600, (parent ? parent.height : 640) - 60)
    padding: 0
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    Overlay.modal: Rectangle { color: Theme.dark ? "#A0000000" : "#591F1E1B" }
    background: Rectangle {
        radius: 6
        color: Theme.surface
        border.width: 1
        border.color: Theme.buttonLine
    }

    readonly property var categories: [
        { id: "general", title: qsTr("General") },
        { id: "safety", title: qsTr("Safety") },
        { id: "partition-search", title: qsTr("Partition search") },
        { id: "deep-scan", title: qsTr("Deep scan") },
        { id: "logging", title: qsTr("Logging") },
        { id: "updates", title: qsTr("Updates") },
        { id: "about", title: qsTr("About") }
    ]
    readonly property int index: Math.max(0, categories.findIndex(c => c.id === category))

    // ---- building blocks --------------------------------------------------------------
    component Heading: Text {
        Layout.fillWidth: true
        font.family: Theme.sans
        font.pixelSize: 15
        font.weight: Font.DemiBold
        color: Theme.text
        wrapMode: Text.Wrap
        Accessible.role: Accessible.Heading
    }
    component Body: Text {
        Layout.fillWidth: true
        Layout.maximumWidth: 560
        font.family: Theme.sans
        font.pixelSize: 13
        color: Theme.text2
        wrapMode: Text.Wrap
    }
    component Mono: TextEdit {
        Layout.fillWidth: true
        readOnly: true
        selectByMouse: true
        font.family: Theme.mono
        font.pixelSize: 12
        color: Theme.text
        selectionColor: Theme.accent
        wrapMode: TextEdit.WrapAnywhere
    }
    // What's planned for this category but not built yet.
    component Planned: ColumnLayout {
        id: planned
        property string place: ""
        property string milestone: ""
        property string summary: ""
        readonly property var features: place.length > 0 ? SearchIndex.inPlace(place).filter(f => !f.available) : []
        Layout.fillWidth: true
        spacing: 8
        Callout {
            Layout.fillWidth: true
            tone: "info"
            title: planned.milestone.length > 0 ? qsTr("Coming with milestone %1").arg(planned.milestone) : qsTr("Coming later")
            text: planned.summary
        }
        Repeater {
            model: planned.features
            delegate: RowLayout {
                id: plannedRow
                required property var modelData
                Layout.fillWidth: true
                spacing: 10
                Text {
                    Layout.fillWidth: true
                    text: plannedRow.modelData.title
                    font.family: Theme.sans
                    font.pixelSize: 13
                    color: Theme.text2
                    elide: Text.ElideRight
                }
                Tag {
                    visible: plannedRow.modelData.writes
                    text: qsTr("Writes")
                    ink: Theme.danger
                }
                Tag { text: plannedRow.modelData.milestone }
            }
        }
    }

    contentItem: RowLayout {
        spacing: 0

        // ---- categories -----------------------------------------------------------------
        Rectangle {
            Layout.fillHeight: true
            Layout.preferredWidth: 200
            color: Theme.panel
            topLeftRadius: 6
            bottomLeftRadius: 6

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 12
                anchors.topMargin: 18
                spacing: 2

                SectionLabel {
                    Layout.leftMargin: 8
                    Layout.bottomMargin: 6
                    text: qsTr("Settings")
                }
                Repeater {
                    model: dialog.categories
                    delegate: AbstractButton {
                        id: categoryButton
                        required property var modelData
                        required property int index
                        readonly property bool current: dialog.index === index
                        Layout.fillWidth: true
                        hoverEnabled: true
                        padding: 8
                        leftPadding: 12
                        Accessible.role: Accessible.PageTab
                        Accessible.name: modelData.title
                        Accessible.selected: current
                        onClicked: dialog.category = modelData.id
                        contentItem: Text {
                            text: categoryButton.modelData.title
                            font.family: Theme.sans
                            font.pixelSize: 14
                            font.weight: categoryButton.current ? Font.DemiBold : Font.Normal
                            color: Theme.text
                        }
                        background: Rectangle {
                            radius: 4
                            color: categoryButton.current ? Theme.selected : (categoryButton.hovered ? Theme.panelHover : "transparent")
                            border.width: categoryButton.visualFocus ? 2 : 0
                            border.color: Theme.focus
                            Rectangle {
                                visible: categoryButton.current
                                width: 3
                                height: parent.height
                                radius: 1
                                color: Theme.accent
                            }
                        }
                    }
                }
                Item { Layout.fillHeight: true }
                Text {
                    Layout.fillWidth: true
                    Layout.leftMargin: 8
                    text: qsTr("Settings are defaults. A drive's own values are set on that drive's tabs.")
                    font.family: Theme.sans
                    font.pixelSize: 12
                    color: Theme.text3
                    wrapMode: Text.Wrap
                }
            }
        }
        Rectangle {
            Layout.fillHeight: true
            implicitWidth: 1
            color: Theme.line
        }

        // ---- the chosen category ------------------------------------------------------------
        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            RowLayout {
                Layout.fillWidth: true
                Layout.leftMargin: 28
                Layout.rightMargin: 12
                Layout.topMargin: 12
                Text {
                    Layout.fillWidth: true
                    text: dialog.categories[dialog.index].title
                    font.family: Theme.sans
                    font.pixelSize: 20
                    font.weight: Font.DemiBold
                    color: Theme.text
                    Accessible.role: Accessible.Heading
                }
                AbstractButton {
                    id: closeButton
                    implicitWidth: 34
                    implicitHeight: 34
                    hoverEnabled: true
                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("Close settings")
                    onClicked: dialog.close()
                    contentItem: Item {
                        Glyph {
                            anchors.centerIn: parent
                            name: "close"
                            size: 14
                        }
                    }
                    background: Rectangle {
                        radius: 4
                        color: closeButton.hovered ? Theme.hover : "transparent"
                        border.width: closeButton.visualFocus ? 2 : 0
                        border.color: Theme.focus
                    }
                }
            }

            ScrollView {
                id: scroll
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.topMargin: 14
                contentWidth: availableWidth
                clip: true

                StackLayout {
                    x: 28
                    width: scroll.availableWidth - 56
                    currentIndex: dialog.index

                    // General
                    ColumnLayout {
                        spacing: 8
                        Heading { text: qsTr("Theme") }
                        SChoice {
                            options: [
                                { value: "system", label: qsTr("Follow the system") },
                                { value: "light", label: qsTr("Light") },
                                { value: "dark", label: qsTr("Dark") }
                            ]
                            value: AppSettings.theme
                            onPicked: value => AppSettings.theme = value
                        }
                        Heading {
                            Layout.topMargin: 18
                            text: qsTr("When Salvor opens")
                        }
                        SChoice {
                            options: [
                                { value: "guided", label: qsTr("Ask what happened") },
                                { value: "drives", label: qsTr("Show the drive list") }
                            ]
                            value: AppSettings.startScreen
                            onPicked: value => AppSettings.startScreen = value
                        }
                        Body { text: qsTr("The guided start asks what happened and opens the right tool. Salvor's logo in the title bar always takes you back to it.") }
                        Heading {
                            Layout.topMargin: 18
                            text: qsTr("Expert mode")
                        }
                        SCheck {
                            checked: AppSettings.expertMode
                            onToggled: AppSettings.expertMode = checked
                            text: qsTr("Show expert controls")
                            description: qsTr("TestDisk's Expert mode. Expert-only controls appear in place, tagged Expert. The same switch is in the status bar.")
                        }
                        Item { implicitHeight: 24 }
                    }

                    // Safety
                    ColumnLayout {
                        spacing: 8
                        Body {
                            text: qsTr("Salvor opens every drive read-only. Nothing is written to a drive until you review the change and press a red Write button, and the sectors it replaces are saved first so the write can be undone.")
                        }
                        Body {
                            text: qsTr("Recovered files can't be saved to the drive they come from, and Salvor keeps its own log and settings off the drives you're recovering.")
                        }
                        Planned {
                            Layout.topMargin: 10
                            place: "Settings → Safety"
                            milestone: "M4"
                            summary: qsTr("A read-only switch that blocks every write, and where backups of replaced sectors are kept. These arrive with the first tools that can write.")
                        }
                    }

                    // Partition search
                    ColumnLayout {
                        spacing: 8
                        Body { text: qsTr("Defaults for TestDisk's search options: Expert, Align to cylinder boundary and Dump. TestDisk resets them for each drive; Salvor will remember them, and each drive can still change its own on the Disk tools tab.") }
                        Planned {
                            Layout.topMargin: 10
                            milestone: "M4"
                            summary: qsTr("These arrive with the Partitions tab.")
                        }
                    }

                    // Deep scan
                    ColumnLayout {
                        spacing: 8
                        Body { text: qsTr("Defaults for PhotoRec: the file types to look for, Paranoid, keeping partly recovered files, ext2/ext3 mode and low memory. Saved as a photorec.cfg that PhotoRec itself can read.") }
                        Planned {
                            Layout.topMargin: 10
                            milestone: "M2"
                            summary: qsTr("These arrive with the Deep scan tab.")
                        }
                    }

                    // Logging
                    ColumnLayout {
                        spacing: 8
                        Heading { text: qsTr("Salvor's log") }
                        Mono { text: AppSettings.logFile }
                        Body {
                            text: AppSettings.portable
                                ? qsTr("This is a portable copy, so the log and settings are kept beside Salvor.")
                                : qsTr("Kept in Salvor's own folder, never on a drive you're recovering.")
                        }
                        Row {
                            spacing: 8
                            SButton {
                                text: qsTr("Open the log")
                                onClicked: Desktop.openLog()
                            }
                            SButton {
                                text: qsTr("Open its folder")
                                onClicked: Desktop.openLogFolder()
                            }
                            SButton {
                                kind: "quiet"
                                text: qsTr("Copy the path")
                                onClicked: Desktop.copyText(AppSettings.logFile)
                            }
                        }
                        Heading {
                            Layout.topMargin: 18
                            text: qsTr("Detail")
                        }
                        SCheck {
                            checked: AppSettings.debugLog
                            onToggled: AppSettings.debugLog = checked
                            text: qsTr("Log every request to the engine and its reply")
                            description: qsTr("TestDisk's /debug. Useful when reporting a problem; the log grows quickly.")
                        }
                        Planned {
                            Layout.topMargin: 18
                            milestone: "M2"
                            summary: qsTr("TestDisk's and PhotoRec's own logs (testdisk.log, photorec.log), written beside what they recover, with Create, Append or No log as a setting.")
                        }
                    }

                    // Updates
                    ColumnLayout {
                        spacing: 8
                        Heading { text: qsTr("This copy") }
                        Mono { text: qsTr("Salvor %1 · build %2").arg(Desktop.version).arg(Desktop.buildId) }
                        Body {
                            Layout.topMargin: 6
                            text: qsTr("Salvor will check once a day for a new signed release and ask before installing it. Test builds are offered only if you choose them. Copies installed through a package manager are updated by it.")
                        }
                        Planned {
                            Layout.topMargin: 10
                            place: "Settings → Updates"
                            milestone: "M1"
                            summary: qsTr("Self-updating starts with the first public test build. Until then, download each new build from GitHub.")
                        }
                    }

                    // About
                    ColumnLayout {
                        spacing: 8
                        RowLayout {
                            spacing: 14
                            Logo {
                                size: 40
                            }
                            ColumnLayout {
                                spacing: 0
                                Text {
                                    text: "Salvor"
                                    font.family: Theme.sans
                                    font.pixelSize: 22
                                    font.weight: Font.DemiBold
                                    color: Theme.text
                                }
                                Text {
                                    text: qsTr("Data recovery built on TestDisk and PhotoRec")
                                    font.family: Theme.sans
                                    font.pixelSize: 13
                                    color: Theme.text2
                                }
                            }
                        }

                        Mono {
                            id: versions
                            Layout.topMargin: 12
                            text: {
                                const info = Engine.info
                                const libs = info.libraries || {}
                                const lines = [
                                    qsTr("Salvor        %1").arg(Desktop.version),
                                    qsTr("Build         %1").arg(Desktop.buildId),
                                    qsTr("TestDisk core %1").arg(info.core ? info.core.version + " (" + info.core.date + ")" : qsTr("engine not running")),
                                    qsTr("Libraries     ext2fs %1 · ntfs %2 · jpeg %3 · zlib %4")
                                        .arg(libs.ext2fs || "–").arg(libs.ntfs || "–").arg(libs.jpeg || "–").arg(libs.zlib || "–"),
                                    qsTr("Qt            %1").arg(Desktop.qtVersion),
                                    qsTr("System        %1").arg(info.os || Desktop.platform)
                                ]
                                return lines.join("\n")
                            }
                        }
                        SButton {
                            text: qsTr("Copy version details")
                            onClicked: Desktop.copyText(versions.text)
                        }

                        Heading {
                            Layout.topMargin: 18
                            text: qsTr("Licence")
                        }
                        Body { text: qsTr("Salvor is free software: you can share and change it under the GNU General Public License, version 3 or later. Its engine, which contains TestDisk and PhotoRec, is under the GPL version 2 or later. It comes with no warranty.") }

                        Heading {
                            Layout.topMargin: 18
                            text: qsTr("Credits")
                        }
                        Body { text: qsTr("TestDisk, PhotoRec and fidentify are by Christophe Grenier (CGSecurity) and their contributors. Salvor is an independent project, not affiliated with or endorsed by CGSecurity.") }
                        Body { text: qsTr("IBM Plex Sans and IBM Plex Mono (SIL Open Font License 1.1) · cJSON (MIT) · Qt (LGPL 3).") }
                        SButton {
                            Layout.topMargin: 6
                            kind: "link"
                            text: "github.com/JustinMarxGit/salvor"
                            onClicked: Qt.openUrlExternally("https://github.com/JustinMarxGit/salvor")
                        }
                        Item { implicitHeight: 24 }
                    }
                }
            }
        }
    }
}
