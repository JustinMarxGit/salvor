pragma ComponentBehavior: Bound
// Guided recovery, step 3: what to look for, as kinds of file people know rather than
// PhotoRec's 350-odd formats (guide.mjs turns them into formats).
import QtQuick
import QtQuick.Layouts
import Salvor

ColumnLayout {
    id: page
    required property GuideState guide
    Layout.fillWidth: true
    spacing: 8

    readonly property var choices: [
        { id: "photos", title: qsTr("Photos and pictures"), detail: qsTr("JPG, PNG, HEIC (iPhone), camera RAW and more") },
        { id: "video", title: qsTr("Videos"), detail: qsTr("MP4, MOV, AVI, MKV and more") },
        { id: "audio", title: qsTr("Music and recordings"), detail: qsTr("MP3, WAV, M4A, FLAC and more") },
        { id: "documents", title: qsTr("Documents"), detail: qsTr("Word, Excel, PowerPoint, PDF, text and more") },
        { id: "everything", title: qsTr("Everything Salvor can find"),
          detail: qsTr("Every kind of file it knows, from emails to programs. More to go through afterwards.") }
    ]

    GuideHeading {
        title: qsTr("What are you looking for?")
        text: qsTr("Tick everything you want back.")
    }

    Repeater {
        model: page.choices
        delegate: GuideChoice {
            required property var modelData
            multiple: true
            text: modelData.title
            detail: modelData.detail
            chosen: page.guide.kinds.indexOf(modelData.id) >= 0
            onClicked: page.guide.toggleKind(modelData.id)
        }
    }

    Text {
        Layout.fillWidth: true
        Layout.topMargin: 10
        visible: page.guide.kinds.length > 0 && page.guide.formatIndexes.length > 0
        text: qsTr("Salvor will look for %1 file formats.").arg(page.guide.formatIndexes.length)
        font.family: Theme.sans
        font.pixelSize: 13
        color: Theme.text3
    }
}
