pragma ComponentBehavior: Bound
// Guided recovery, step 1: what happened. Each answer says what Salvor will do about
// it, plainly, and where a tab does better (offered on the drive step, GuideState.route). (The choice to skip the guide next time
// is in the margin, GuidePage.)
import QtQuick
import QtQuick.Layouts
import Salvor

ColumnLayout {
    id: page
    required property GuideState guide
    Layout.fillWidth: true
    spacing: 8

    readonly property var answers: [
        { id: "deleted", title: qsTr("I deleted files by mistake"),
          detail: qsTr("Deleted them, emptied the Recycle Bin or Trash, or they vanished from a folder."),
          more: qsTr("Deleted files usually stay on the drive until something new is saved over them, so stop saving anything to it now. Salvor searches the part of the drive marked as free, where deleted files are, and copies what it finds to another drive.") },
        { id: "formatted", title: qsTr("I formatted a drive or memory card"),
          detail: qsTr("A camera, phone or computer formatted it, or it was done by mistake."),
          more: qsTr("Formatting usually only wipes the drive's list of files; the files stay until new ones are saved over them. Don't put anything new on it. Salvor reads all of it and recognises files by what's inside them.") },
        { id: "lost-partition", title: qsTr("A drive letter or partition disappeared"),
          detail: qsTr("The drive looks empty, shows as unallocated, or is missing from File Explorer or Files."),
          more: qsTr("Usually only the drive's map of its parts is damaged and the files are still there. Salvor can often find the lost part, and copy the files off it with their names; the next step offers this after you choose the drive. Otherwise the guide reads the whole drive and copies your files out, without their names.") },
        { id: "format-prompt", title: qsTr("Windows says “You need to format the disk”"),
          detail: qsTr("Or the drive shows as RAW, or asks to be formatted when you plug it in."),
          more: qsTr("Don't format it. The part of the drive that says where the files are is damaged; the files are usually fine. Salvor checks that part when you choose the drive, and if it can be repaired, the next step offers the tool for it. Otherwise the guide reads the drive and copies your files out, without their names.") },
        { id: "failing", title: qsTr("The drive is failing"),
          detail: qsTr("It clicks or grinds, is very slow, freezes the computer, or copies fail part-way."),
          more: qsTr("A failing drive can get worse each time it runs. If it clicks or grinds, turn it off: a data recovery lab has the best chance. If it still opens, first copy your most important files off it the usual way, which is quickest and keeps their names. Then the safest way on is to copy the whole drive to an image file and recover from the copy, so the drive is read only one time; the next step offers this after you choose the drive. Otherwise the guide reads the drive one time, for just the kinds of files you choose.") },
        { id: "not-sure", title: qsTr("Something else, or I'm not sure"),
          detail: qsTr("Salvor searches the whole drive for every kind of file it knows."),
          more: qsTr("Stop saving anything to that drive until you're done. Salvor reads all of it and recovers every file it recognises by what's inside it.") }
    ]

    GuideHeading {
        title: qsTr("What happened to your files?")
        text: qsTr("Choose the closest match and Salvor takes you through getting them back, a step at a time.")
    }

    Repeater {
        model: page.answers
        delegate: GuideChoice {
            required property var modelData
            text: modelData.title
            detail: modelData.detail
            more: modelData.more
            chosen: page.guide.situation === modelData.id
            onClicked: page.guide.chooseSituation(modelData.id)
        }
    }

}
