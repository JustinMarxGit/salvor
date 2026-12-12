pragma ComponentBehavior: Bound
// Guided recovery, step 6: what the search found, where it is, what to expect when the
// folder opens, and what to try when it isn't there.
import QtQuick
import QtQuick.Layouts
import Salvor
import "guide.mjs" as Plan

ColumnLayout {
    id: page
    required property GuideState guide
    Layout.fillWidth: true
    spacing: 12

    readonly property var done: guide.job && guide.job.finished ? guide.job.finished : ({})
    readonly property string outcome: done.result || ""
    readonly property int files: done.files || 0
    readonly property string folder: done.destination || (guide.params ? guide.params.destination : "")
    readonly property var counts: guide.countByKind(done.types)
    readonly property var wider: guide.params ? Plan.widerSearches(guide.params, guide.kinds) : []
    readonly property bool trim: guide.driveResult !== null && guide.driveResult.warnings.some(w => w.code === "trim")

    GuideHeading {
        title: {
            switch (page.outcome) {
            case "completed":
                return page.files === 0 ? qsTr("Salvor didn't find any %1").arg(page.guide.kindsText(page.guide.kinds))
                    : page.files === 1 ? qsTr("Salvor found 1 file") : qsTr("Salvor found %1 files").arg(Theme.grouped(page.files))
            case "stopped":
                return page.files === 1 ? qsTr("Search stopped: 1 file found") : qsTr("Search stopped: %1 files found").arg(Theme.grouped(page.files))
            case "no_space":
                return qsTr("The folder filled up")
            case "cannot_write":
                return qsTr("Salvor couldn't save files there")
            default:
                return qsTr("The search didn't finish")
            }
        }
        text: {
            switch (page.outcome) {
            case "completed":
                return page.files === 0 ? qsTr("It read everything it was asked to. There are other ways to look below.")
                    : qsTr("They're in the folder below. Here's what to expect when you open it.")
            case "stopped":
                return qsTr("The files found before you stopped are in the folder below.")
            case "no_space":
                return qsTr("The drive you were saving to is full. The %1 files saved before then are in the folder below. Free up room there, or choose a folder on a bigger drive, and search again.").arg(Theme.grouped(page.files))
            default:
                return page.done.message || ""
            }
        }
    }

    GuideCounts {
        Layout.fillWidth: true
        visible: page.files > 0
        counts: page.counts
        kinds: page.guide.kinds
    }

    // ---- the folder ----
    RowLayout {
        Layout.fillWidth: true
        Layout.topMargin: 10
        visible: page.folder.length > 0
        spacing: 12
        SButton {
            kind: "primary"
            text: qsTr("Open the folder")
            font.pixelSize: 14
            font.weight: Font.Medium
            onClicked: Desktop.openFolder(page.folder)
        }
        Text {
            Layout.fillWidth: true
            text: page.folder
            font.family: Theme.mono
            font.pixelSize: 13
            color: Theme.text2
            elide: Text.ElideMiddle
        }
    }

    // ---- what's in it ----
    ColumnLayout {
        Layout.fillWidth: true
        Layout.topMargin: 18
        visible: page.files > 0
        spacing: 0
        Text {
            Layout.bottomMargin: 10
            text: qsTr("What you'll find")
            font.family: Theme.sans
            font.pixelSize: 18
            font.weight: Font.DemiBold
            color: Theme.text
            Accessible.role: Accessible.Heading
        }
        Repeater {
            model: [
                page.done.first_folder && page.done.last_folder && page.done.first_folder !== page.done.last_folder
                    ? qsTr("Folders named recup_dir.%1 to recup_dir.%2, with up to 500 files in each.").arg(page.done.first_folder).arg(page.done.last_folder)
                    : qsTr("A folder named recup_dir.%1 with the files in it.").arg(page.done.first_folder || 1),
                qsTr("New names, like f0123456.jpg: the number is where the file was on the drive. The original names and folders were in the drive's list of files, which is what was lost."),
                qsTr("Photos usually still know when they were taken. Sort them by date taken, or add the folder to your photo app, which sorts them for you."),
                qsTr("Some files may not open, or open only partly, because parts of them were already overwritten."),
                page.guide.params !== null && page.guide.params.space === "whole"
                    ? qsTr("Files that were never lost can turn up too, as copies with new names.") : ""
            ].filter(t => t.length > 0)
            delegate: RowLayout {
                id: item
                required property string modelData
                required property int index
                Layout.fillWidth: true
                Layout.bottomMargin: 10
                spacing: 14
                Text {
                    Layout.alignment: Qt.AlignTop
                    Layout.preferredWidth: 22
                    text: String(item.index + 1).padStart(2, "0")
                    font.family: Theme.mono
                    font.pixelSize: 12
                    color: Theme.text3
                    topPadding: 2
                }
                Text {
                    Layout.fillWidth: true
                    text: item.modelData
                    font.family: Theme.sans
                    font.pixelSize: 15
                    color: Theme.text
                    wrapMode: Text.Wrap
                    lineHeight: 1.1
                }
            }
        }
    }

    // ---- not there? ----
    ColumnLayout {
        Layout.fillWidth: true
        Layout.topMargin: 18
        visible: page.outcome === "completed" || page.outcome === "stopped"
        spacing: 8
        Text {
            text: page.files === 0 ? qsTr("Try a wider search") : qsTr("Not everything you wanted?")
            font.family: Theme.sans
            font.pixelSize: 18
            font.weight: Font.DemiBold
            color: Theme.text
            Accessible.role: Accessible.Heading
        }
        Text {
            Layout.fillWidth: true
            visible: page.trim
            text: qsTr("%1 erases deleted files by itself (TRIM), so they may be gone for good. Other copies are the best hope: cloud backups, email attachments, phones and old computers.").arg(page.guide.driveName)
            font.family: Theme.sans
            font.pixelSize: 14
            color: Theme.text2
            wrapMode: Text.Wrap
        }
        Repeater {
            model: page.wider
            delegate: Rectangle {
                id: offer
                required property string modelData
                readonly property var words: {
                    const part = page.guide.part !== null ? page.guide.partTitle(page.guide.part) : ""
                    switch (modelData) {
                    case "whole-part":
                        return { title: qsTr("Search all of %1, not just its free space").arg(part),
                                 text: qsTr("Reads the parts in use too, in case the drive's record of its free space is wrong. Brings back files that weren't lost as well.") }
                    case "whole-drive":
                        return { title: qsTr("Search the whole drive"),
                                 text: qsTr("All of %1, not just %2, in case the files were somewhere else on it.").arg(page.guide.driveName).arg(part) }
                    default:
                        return { title: qsTr("Look for every kind of file"),
                                 text: qsTr("Files are sometimes saved in kinds you wouldn't expect, such as recordings as videos.") }
                    }
                }
                Layout.fillWidth: true
                implicitHeight: offerRow.implicitHeight + 24
                radius: 4
                color: Theme.field
                border.width: 1
                border.color: Theme.line
                RowLayout {
                    id: offerRow
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.leftMargin: 16
                    anchors.rightMargin: 16
                    spacing: 16
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2
                        Text {
                            Layout.fillWidth: true
                            text: offer.words.title
                            font.family: Theme.sans
                            font.pixelSize: 15
                            font.weight: Font.Medium
                            color: Theme.text
                            wrapMode: Text.Wrap
                        }
                        Text {
                            Layout.fillWidth: true
                            text: offer.words.text
                            font.family: Theme.sans
                            font.pixelSize: 13
                            color: Theme.text2
                            wrapMode: Text.Wrap
                        }
                    }
                    SButton {
                        text: qsTr("Search again")
                        onClicked: page.guide.searchWider(offer.modelData)
                    }
                }
            }
        }
        Text {
            Layout.fillWidth: true
            visible: page.wider.length === 0 && !page.trim
            text: qsTr("Salvor searched the whole drive for every kind of file it knows. What it didn't find was most likely overwritten. Other copies are the best hope now: cloud backups, email attachments, phones and old computers.")
            font.family: Theme.sans
            font.pixelSize: 14
            color: Theme.text2
            wrapMode: Text.Wrap
        }
    }
}
