pragma ComponentBehavior: Bound
// Identify files (PhotoRec's fidentify): what each file really is, by what's inside it,
// whatever its name says. Optionally checks each file is whole, reads the date inside
// it, and keeps to some formats. It runs as the person, on any files they can read, so
// it needs no drive open and no admin access. Your own signatures count too.
import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import Salvor
import "../pages/photorec.mjs" as Sig

Popup {
    id: dialog
    // The files and folders to look at.
    property var paths: []
    property bool check: true
    property bool time: true
    property string only: ""
    property string note: ""
    // Opens it; with paths (e.g. a scan's folder), set to look at those.
    function show(chosen) {
        if (chosen && chosen.length > 0 && !ident.running) {
            paths = chosen
            ident.clear()
        }
        open()
    }
    function run() {
        note = ""
        const sigs = Sig.checkSignatures(AppSettings.signatures)
        ident.start(paths, check, time, only.split(/[\s,]+/).filter(w => w.length > 0),
                    sigs.problems.length === 0 ? sigs.clean : "")
    }
    function pathsText() {
        if (paths.length === 0)
            return qsTr("Nothing chosen yet")
        if (paths.length === 1)
            return paths[0]
        return qsTr("%1 files in %2", "", paths.length).arg(paths.length).arg(Desktop.parentFolder(paths[0]))
    }
    function stateText(state, size, fileSize) {
        switch (state) {
        case "whole": return qsTr("Whole")
        case "extra": return qsTr("Whole, with %1 after its end").arg(Theme.bytes(fileSize - size))
        case "broken": return qsTr("Broken: its end is missing")
        case "unknown": return qsTr("Not recognised")
        case "empty": return qsTr("Empty")
        case "unreadable": return qsTr("Couldn't be read")
        default: return ""
        }
    }
    function stateColor(state) {
        switch (state) {
        case "whole": return Theme.ok
        case "extra": return Theme.ok
        case "broken": case "unreadable": return Theme.danger
        default: return Theme.idle
        }
    }

    modal: true
    focus: true
    anchors.centerIn: Overlay.overlay
    width: Math.min(980, (parent ? parent.width : 1000) - 80)
    height: Math.min(720, (parent ? parent.height : 760) - 60)
    padding: 0
    closePolicy: Popup.CloseOnEscape
    Overlay.modal: Rectangle { color: Theme.scrim }
    background: Rectangle {
        radius: 6
        color: Theme.surface
        border.width: 1
        border.color: Theme.frameLine
    }

    Identifier { id: ident }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 22
        spacing: 12

        RowLayout {
            Layout.fillWidth: true
            spacing: 10
            Text {
                text: qsTr("Identify files")
                font.family: Theme.sans
                font.pixelSize: 18
                font.weight: Font.DemiBold
                color: Theme.text
                Accessible.role: Accessible.Heading
            }
            Tag { text: "fidentify" }
            Item { Layout.fillWidth: true }
            SButton {
                kind: "quiet"
                text: qsTr("Close")
                onClicked: dialog.close()
            }
        }
        Text {
            Layout.fillWidth: true
            Layout.maximumWidth: 760
            text: qsTr("Tells what each file really is from what's inside it, the way PhotoRec recognises files: for files with the wrong extension or none, and to see whether recovered files are whole. It only reads them, and works on any files on this computer.")
            font.family: Theme.sans
            font.pixelSize: 13
            color: Theme.text2
            wrapMode: Text.Wrap
        }

        // ---- what to look at, and how ------------------------------------------------
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            SButton {
                text: qsTr("Choose files…")
                enabled: !ident.running
                onClicked: filesDialog.open()
            }
            SButton {
                text: qsTr("Choose a folder…")
                enabled: !ident.running
                onClicked: folderDialog.open()
            }
            Text {
                Layout.fillWidth: true
                Layout.leftMargin: 6
                text: dialog.pathsText()
                font.family: dialog.paths.length > 0 ? Theme.mono : Theme.sans
                font.pixelSize: 13
                color: dialog.paths.length > 0 ? Theme.text : Theme.text3
                elide: Text.ElideMiddle
            }
        }
        Flow {
            Layout.fillWidth: true
            spacing: 18
            SCheck {
                text: qsTr("Check each file is whole")
                description: qsTr("Reads each one to its end, as PhotoRec does. Slower.")
                checked: dialog.check
                enabled: !ident.running
                onToggled: dialog.check = checked
            }
            SCheck {
                text: qsTr("Show the date inside each file")
                description: qsTr("When taken, made or last saved, as the file itself says.")
                checked: dialog.time
                enabled: !ident.running
                onToggled: dialog.time = checked
            }
            ColumnLayout {
                spacing: 4
                Text {
                    text: qsTr("Only these types")
                    font.family: Theme.sans
                    font.pixelSize: 14
                    color: Theme.text
                }
                SField {
                    mono: true
                    implicitWidth: 220
                    placeholderText: qsTr("all, or e.g. jpg mov pdf")
                    text: dialog.only
                    enabled: !ident.running
                    onTextEdited: dialog.only = text
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 14
            SButton {
                text: ident.running ? qsTr("Stop") : qsTr("Identify")
                font.pixelSize: 14
                font.weight: Font.Medium
                enabled: ident.running || dialog.paths.length > 0
                onClicked: ident.running ? ident.stop() : dialog.run()
            }
            Text {
                Layout.fillWidth: true
                text: {
                    if (ident.outcome === "failed")
                        return qsTr("It didn't finish: %1").arg(ident.error)
                    if (!ident.running && ident.outcome === "")
                        return dialog.paths.length > 0 ? "" : qsTr("Choose files or a folder first.")
                    const bits = [qsTr("%1 files", "", ident.total).arg(Theme.grouped(ident.total))]
                    if (ident.unknown > 0)
                        bits.push(qsTr("%1 not recognised", "", ident.unknown).arg(Theme.grouped(ident.unknown)))
                    if (ident.broken > 0)
                        bits.push(qsTr("%1 broken", "", ident.broken).arg(Theme.grouped(ident.broken)))
                    if (ident.unreadable > 0)
                        bits.push(qsTr("%1 couldn't be read", "", ident.unreadable).arg(Theme.grouped(ident.unreadable)))
                    const tail = ident.running ? qsTr("so far…") : ident.outcome === "stopped" ? qsTr("(stopped)") : ""
                    return bits.join(" · ") + (tail.length > 0 ? " " + tail : "")
                }
                font.family: Theme.sans
                font.pixelSize: 13
                color: ident.outcome === "failed" ? Theme.danger : Theme.text2
                wrapMode: Text.Wrap
            }
        }

        // ---- results ---------------------------------------------------------------------
        RowLayout {
            Layout.fillWidth: true
            visible: ident.total > 0
            spacing: 10
            SChoice {
                options: [{ value: "all", label: qsTr("All") },
                          { value: "unknown", label: qsTr("Not recognised") },
                          { value: "problems", label: qsTr("Problems") }]
                value: ident.filter
                onPicked: value => ident.filter = value
            }
            Item { Layout.fillWidth: true }
            Text {
                visible: dialog.note.length > 0
                text: dialog.note
                font.family: Theme.sans
                font.pixelSize: 12
                color: Theme.text2
            }
            SButton {
                kind: "quiet"
                text: qsTr("Copy as text")
                enabled: !ident.running
                onClicked: {
                    Desktop.copyText(ident.report())
                    dialog.note = qsTr("Copied")
                }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: ident.total > 0
            radius: 4
            color: Theme.field
            border.width: 1
            border.color: Theme.line
            clip: true

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 1
                spacing: 0
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 30
                    color: Theme.tableHead
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 12
                        anchors.rightMargin: 12
                        spacing: 12
                        SectionLabel { Layout.fillWidth: true; Layout.preferredWidth: 3; text: qsTr("File"); font.letterSpacing: 0.6 }
                        SectionLabel { Layout.fillWidth: true; Layout.preferredWidth: 3; text: qsTr("What it is"); font.letterSpacing: 0.6 }
                        SectionLabel { Layout.fillWidth: true; Layout.preferredWidth: 2; visible: ident.checked; text: qsTr("Whole?"); font.letterSpacing: 0.6 }
                        SectionLabel { Layout.preferredWidth: 130; visible: ident.timed; text: qsTr("Date inside"); font.letterSpacing: 0.6 }
                    }
                }
                ListView {
                    id: list
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    model: ident
                    boundsBehavior: Flickable.StopAtBounds
                    ScrollBar.vertical: ScrollBar {}
                    Text {
                        anchors.centerIn: parent
                        visible: list.count === 0
                        text: qsTr("Nothing here with this filter.")
                        font.family: Theme.sans
                        font.pixelSize: 13
                        color: Theme.text2
                    }
                    delegate: Rectangle {
                        id: row
                        required property int index
                        required property string path
                        required property string name
                        required property string extension
                        required property string description
                        required property string verdict
                        required property real size
                        required property real fileSize
                        required property var time
                        width: ListView.view.width
                        implicitHeight: 30
                        color: rowMouse.containsMouse ? Theme.hover : "transparent"
                        Accessible.role: Accessible.Row
                        Accessible.name: name + ", " + (extension || qsTr("not recognised"))
                        Rectangle {
                            anchors.top: parent.top
                            width: parent.width
                            height: 1
                            visible: row.index > 0
                            color: Theme.lineSoft
                        }
                        MouseArea {
                            id: rowMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            // Its folder, not the file: a recovered file may be anything.
                            onDoubleClicked: Desktop.openFolder(Desktop.parentFolder(row.path))
                        }
                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 12
                            anchors.rightMargin: 12
                            spacing: 12
                            Text {
                                Layout.fillWidth: true
                                Layout.preferredWidth: 3
                                text: row.name
                                font.family: Theme.mono
                                font.pixelSize: 12
                                color: Theme.text
                                elide: Text.ElideMiddle
                            }
                            RowLayout {
                                Layout.fillWidth: true
                                Layout.preferredWidth: 3
                                spacing: 8
                                Text {
                                    text: row.extension.length > 0 ? row.extension : "–"
                                    font.family: Theme.mono
                                    font.pixelSize: 12
                                    font.weight: Font.Medium
                                    color: row.extension.length > 0 ? Theme.text : Theme.text3
                                }
                                Text {
                                    Layout.fillWidth: true
                                    text: row.extension.length > 0 ? (row.description || Theme.typeName(row.extension))
                                        : dialog.stateText(row.verdict, 0, 0)
                                    font.family: Theme.sans
                                    font.pixelSize: 12
                                    color: Theme.text2
                                    elide: Text.ElideRight
                                }
                            }
                            RowLayout {
                                Layout.fillWidth: true
                                Layout.preferredWidth: 2
                                visible: ident.checked
                                spacing: 6
                                Led {
                                    visible: row.verdict.length > 0 && row.extension.length > 0
                                    color: dialog.stateColor(row.verdict)
                                    glow: false
                                    implicitWidth: 7
                                    implicitHeight: 7
                                }
                                Text {
                                    Layout.fillWidth: true
                                    text: row.extension.length > 0 ? dialog.stateText(row.verdict, row.size, row.fileSize) : ""
                                    font.family: Theme.sans
                                    font.pixelSize: 12
                                    color: row.verdict === "broken" ? Theme.text : Theme.text2
                                    elide: Text.ElideRight
                                }
                            }
                            Text {
                                Layout.preferredWidth: 130
                                visible: ident.timed
                                text: row.time && !isNaN(row.time.getTime()) ? row.time.toLocaleString(Qt.locale(), "d MMM yyyy HH:mm") : ""
                                font.family: Theme.mono
                                font.pixelSize: 12
                                color: Theme.text2
                                elide: Text.ElideRight
                            }
                        }
                    }
                }
            }
        }
        Item {
            Layout.fillHeight: true
            visible: ident.total === 0
        }
        Text {
            Layout.fillWidth: true
            visible: ident.total > 0
            text: qsTr("Double-click a file to open its folder.")
            font.family: Theme.sans
            font.pixelSize: 12
            color: Theme.text3
        }
    }

    FileDialog {
        id: filesDialog
        title: qsTr("Choose files to identify")
        fileMode: FileDialog.OpenFiles
        onAccepted: {
            dialog.paths = selectedFiles.map(url => Desktop.localPath(url))
            ident.clear()
        }
    }
    FolderDialog {
        id: folderDialog
        title: qsTr("Choose a folder to identify everything in it")
        onAccepted: {
            dialog.paths = [Desktop.localPath(selectedFolder)]
            ident.clear()
        }
    }
}
