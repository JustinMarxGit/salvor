pragma ComponentBehavior: Bound
// Deep scan → File types → Your own signatures: PhotoRec's photorec.sig, for file types
// PhotoRec doesn't know. Each line is an extension, where the signature starts in the
// file (bytes) and the bytes it starts with. The text is kept in Salvor's settings and
// given to every deep scan; lines are checked here the way PhotoRec reads them
// (file_sig.c, in photorec.mjs), so the engine is only ever sent lines PhotoRec will
// take as meant.
import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import Salvor
import "photorec.mjs" as Sig

ColumnLayout {
    id: sigs
    // Shown open (the editor) or as one summary line.
    property bool open: false
    // The checked text: { count, problems: [{line, text}], clean } where clean holds
    // only the good lines, as sent to the engine.
    readonly property var checked: Sig.checkSignatures(AppSettings.signatures)
    readonly property int count: checked.count
    readonly property bool hasProblems: checked.problems.length > 0
    // For deep_scan's "signatures": "" when there are none or any line is wrong.
    readonly property string forScan: hasProblems ? "" : checked.clean
    property string note: ""
    property bool noteBad: false
    spacing: 8

    // A problem's code (photorec.mjs) in words.
    function problemText(p) {
        switch (p.code) {
        case "leading-space": return qsTr("starts with a space; start with the extension")
        case "incomplete": return qsTr("needs an extension, an offset and the signature")
        case "bad-extension": return qsTr("“%1” won't do as an extension: use letters and numbers").arg(p.arg)
        case "bad-offset": return qsTr("the offset (where the signature starts, in bytes) must be a number")
        case "offset-too-big": return qsTr("the offset can be at most %1").arg(Sig.maxOffset)
        case "bad-quote-char": return qsTr("a character in single quotes, like 'A', is one plain letter or sign")
        case "unclosed-text": return qsTr("the text in quotes has no closing \"")
        case "odd-hex": return qsTr("hex needs two digits for each byte")
        case "bad-token": return qsTr("“%1” isn't text in quotes or hex (0x…)").arg(p.arg)
        case "empty": return qsTr("has no signature bytes after the offset")
        case "too-long": return qsTr("the signature can be at most %1 bytes", "", Sig.maxSize).arg(Sig.maxSize)
        case "too-far": return qsTr("offset and signature together must end within the first %1 bytes", "", Sig.maxOffset).arg(Sig.maxOffset)
        case "too-much": return qsTr("That's more than Salvor can give PhotoRec (64 KiB); keep fewer signatures.")
        default: return p.code
        }
    }

    function importSig(path) {
        const text = Desktop.readText(path)
        if (text.trim().length === 0) {
            noteBad = true
            note = qsTr("%1 is empty or couldn't be read.").arg(Desktop.fileName(path))
            return
        }
        AppSettings.signatures = text
        editor.text = text
        open = true
        noteBad = false
        note = qsTr("Read %1.").arg(Desktop.fileName(path))
    }
    function exportSig(path) {
        if (Desktop.writeText(path, AppSettings.signatures)) {
            noteBad = false
            note = qsTr("Saved %1.").arg(path)
        } else {
            noteBad = true
            note = qsTr("Couldn't write %1. Try another folder.").arg(path)
        }
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: 8
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 2
            Text {
                Layout.fillWidth: true
                text: qsTr("Your own signatures")
                font.family: Theme.sans
                font.pixelSize: 14
                color: Theme.text
            }
            Text {
                Layout.fillWidth: true
                text: sigs.hasProblems ? qsTr("Some lines need fixing before a search can use them.")
                    : sigs.count === 0 ? qsTr("For a file type PhotoRec doesn't know: give the bytes it starts with.")
                    : qsTr("%n signatures, looked for in every deep scan as well as the types above.", "", sigs.count)
                font.family: Theme.sans
                font.pixelSize: 12
                color: sigs.hasProblems ? Theme.danger : Theme.text2
                wrapMode: Text.Wrap
            }
        }
        SButton {
            kind: "quiet"
            text: sigs.open ? qsTr("Hide") : sigs.count > 0 || sigs.hasProblems ? qsTr("Edit") : qsTr("Add…")
            onClicked: sigs.open = !sigs.open
        }
    }

    ColumnLayout {
        Layout.fillWidth: true
        visible: sigs.open
        spacing: 8

        Text {
            Layout.fillWidth: true
            text: qsTr("One per line, as in PhotoRec's photorec.sig: the extension to give found files, where the signature starts in the file (in bytes, usually 0), then the bytes, as text in quotes or hex. Lines starting with # are notes.")
            font.family: Theme.sans
            font.pixelSize: 12
            color: Theme.text2
            wrapMode: Text.Wrap
        }

        TextArea {
            id: editor
            Layout.fillWidth: true
            Layout.minimumHeight: 110
            text: AppSettings.signatures
            placeholderText: "# extension  offset  signature\nfit 8 \".FIT\"\nsav 0 \"SAVEGAME\" 0x0001"
            placeholderTextColor: Theme.text3
            font.family: Theme.mono
            font.pixelSize: 12
            color: Theme.text
            selectionColor: Theme.accent
            selectedTextColor: "#FFFFFF"
            wrapMode: TextArea.Wrap
            padding: 10
            Accessible.name: qsTr("Your own signatures, one per line")
            // Kept as typed; checkSignatures decides what's used.
            onTextChanged: if (text !== AppSettings.signatures) AppSettings.signatures = text
            background: Rectangle {
                radius: 4
                color: Theme.field
                border.width: editor.activeFocus || sigs.hasProblems ? 2 : 1
                border.color: sigs.hasProblems ? Theme.danger : editor.activeFocus ? Theme.focus : Theme.inputLine
            }
        }

        Repeater {
            model: sigs.checked.problems.slice(0, 6)
            delegate: Text {
                required property var modelData
                Layout.fillWidth: true
                text: modelData.line > 0 ? qsTr("Line %1: %2").arg(modelData.line).arg(sigs.problemText(modelData))
                                         : sigs.problemText(modelData)
                font.family: Theme.sans
                font.pixelSize: 12
                color: Theme.danger
                wrapMode: Text.Wrap
            }
        }
        Text {
            visible: sigs.checked.problems.length > 6
            text: qsTr("…and %1 more.").arg(sigs.checked.problems.length - 6)
            font.family: Theme.sans
            font.pixelSize: 12
            color: Theme.danger
        }

        Flow {
            Layout.fillWidth: true
            spacing: 6
            SButton {
                kind: "quiet"
                text: qsTr("Read photorec.sig…")
                onClicked: sigOpen.open()
            }
            SButton {
                kind: "quiet"
                text: qsTr("Save as photorec.sig…")
                enabled: AppSettings.signatures.trim().length > 0
                onClicked: sigSave.open()
            }
            SButton {
                kind: "quiet"
                text: qsTr("Clear")
                enabled: AppSettings.signatures.length > 0
                onClicked: {
                    AppSettings.signatures = ""
                    editor.text = ""
                    sigs.note = ""
                }
            }
        }
    }

    Text {
        Layout.fillWidth: true
        visible: sigs.note.length > 0
        text: sigs.note
        font.family: Theme.sans
        font.pixelSize: 12
        color: sigs.noteBad ? Theme.danger : Theme.text2
        wrapMode: Text.Wrap
    }

    FileDialog {
        id: sigOpen
        title: qsTr("Read signatures from photorec.sig")
        nameFilters: [qsTr("PhotoRec signatures (photorec.sig .photorec.sig *.sig)"), qsTr("All files (*)")]
        currentFolder: Desktop.fileUrl(Desktop.homeFolder())
        onAccepted: sigs.importSig(Desktop.localPath(selectedFile))
    }
    FileDialog {
        id: sigSave
        title: qsTr("Save your signatures as photorec.sig")
        fileMode: FileDialog.SaveFile
        defaultSuffix: "sig"
        selectedFile: Desktop.fileUrl(Desktop.joinPath(Desktop.homeFolder(), "photorec.sig"))
        nameFilters: [qsTr("PhotoRec signatures (*.sig)"), qsTr("All files (*)")]
        onAccepted: sigs.exportSig(Desktop.localPath(selectedFile))
    }
}
