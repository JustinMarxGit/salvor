pragma ComponentBehavior: Bound
// Guided recovery, step 5: what the search found. The person chooses the files they
// want, renames them if they like, and saves them where they say, as often as they
// like. Below, what to try when something isn't there.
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
    readonly property int files: browser.files.total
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
                return qsTr("Salvor ran out of room while searching")
            default:
                return qsTr("The search didn't finish")
            }
        }
        text: {
            if (page.outcome === "completed" && page.files === 0)
                return qsTr("It read everything it was asked to. There are other ways to look below.")
            const before = page.outcome === "completed" ? "" : (page.done.message ? page.done.message + " " : "")
            if (page.files === 0)
                return before
            return before + qsTr("Tick the ones you want to keep, then save them onto a different drive from %1.").arg(page.guide.driveName)
        }
    }

    GuideCounts {
        Layout.fillWidth: true
        visible: page.files > 0
        counts: browser.files.kindCounts
        kinds: page.guide.kinds
    }

    FoundFilesView {
        id: browser
        Layout.fillWidth: true
        Layout.topMargin: 10
        visible: page.files > 0
        catalogue: page.guide.searchState === "done" ? page.guide.catalogue : ""
        sourcePath: page.guide.drivePath
        sourceName: page.guide.driveName
        kindOrder: page.guide.kinds.filter(k => k !== "everything")
    }

    // ---- good to know ----
    ColumnLayout {
        Layout.fillWidth: true
        Layout.topMargin: 18
        visible: page.files > 0
        spacing: 0
        Text {
            Layout.bottomMargin: 10
            text: qsTr("Good to know")
            font.family: Theme.sans
            font.pixelSize: 18
            font.weight: Font.DemiBold
            color: Theme.text
            Accessible.role: Accessible.Heading
        }
        Repeater {
            model: [
                qsTr("The files have new names, like f0123456.jpg: the number is where the file was on the drive. The original names were in the drive's list of files, which is what was lost. Double-click a name to change it."),
                qsTr("Photos usually still know when they were taken: sort by Date to find the ones you're after."),
                qsTr("Some files may not open, or open only partly, because parts of them were already overwritten. Show it and Open a copy let you check one before you save it."),
                page.guide.params !== null && page.guide.params.space === "whole"
                    ? qsTr("Files that were never lost can turn up too.") : ""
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
        Text {
            Layout.fillWidth: true
            visible: page.wider.length > 0 && page.files > 0
            text: qsTr("Save the files you want first: a new search replaces this list.")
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
