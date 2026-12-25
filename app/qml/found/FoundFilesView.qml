pragma ComponentBehavior: Bound
// The files a search found (save: "list"): choose them by kind or name, rename them,
// look at them, and save them where the person says. Salvor asks where each time,
// unless they ticked "Save here every time" (AppSettings.saveAlways). Nothing is
// copied off the drive until then: the engine reads each chosen file from the drive
// again (recover_found). Used by the guide's last step and the Deep scan tab.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Salvor

ColumnLayout {
    id: view
    // found.jsonl, and the drive the files are on.
    property string catalogue: ""
    property string sourcePath: ""
    property string sourceName: ""
    // The kinds someone asked for, which a file counts as first.
    property var kindOrder: []
    // The search is still going: read the list as it grows.
    property bool live: false
    spacing: 12

    readonly property alias files: found
    readonly property string searchFolder: catalogue.length > 0 ? Desktop.parentFolder(catalogue) : ""
    property alias currentRow: list.currentIndex
    // The file whose name is being changed, and what's typed so far: kept by the file,
    // so the field stays with it as the search adds files or the list is sorted again.
    property int editId: 0
    property var editDraft: null
    property string renameProblem: ""
    readonly property bool wideRows: listFrame.width >= 640
    readonly property bool wide: width >= 960

    FoundFilesModel {
        id: found
        catalogue: view.catalogue
        formats: Engine.formats
        savedTypes: Theme.savedTypes
        kindOrder: view.kindOrder
        // The same file stays chosen in the list when it's made again.
        onModelAboutToBeReset: view.keepId = view.current ? view.current.fileId : 0
        onModelReset: {
            view.currentRow = view.keepId > 0 ? found.rowOfId(view.keepId) : -1
            if (view.editId > 0 && found.rowOfId(view.editId) < 0) {
                view.editId = 0
                view.editDraft = null
            }
            view.changes = view.changes + 1
        }
        onDataChanged: view.changes = view.changes + 1
        onRowsInserted: view.changes = view.changes + 1
    }
    // Bumped when the model changes, so the details of the file shown are read again.
    property int changes: 0
    property int keepId: 0
    readonly property var current: changes >= 0 && currentRow >= 0 && currentRow < found.count ? found.file(currentRow) : null

    Timer {
        interval: 1500
        repeat: true
        running: view.live && view.visible
        onTriggered: found.refresh()
    }
    // The last lines, once the search has ended.
    onLiveChanged: found.refresh()
    // Another search's list: what was shown for this one goes.
    onCatalogueChanged: {
        lastSave = null
        saveRefusal = ""
        pictureShown = ""
        pictureShownId = 0
        previewProblem = ""
        previewJobId = 0
        previewFor = null
        editId = 0
        editDraft = null
        renameProblem = ""
    }

    // How a PNG picture, sound file, recording or gzip file rebuilt from pieces was joined:
    // proven where the file's own checksum covers the join, otherwise only by how its
    // parts follow on.
    // "All 5 files", but "Its one file" and "Both files".
    function allFiles(n) {
        return n === 1 ? qsTr("Its one file") : n === 2 ? qsTr("Both files") : qsTr("All %n files", "", n)
    }

    // one: the file keeps a single checksum for all of it (gzip), not one per part.
    function chainJoins(how, one) {
        return how.likely === 0 && how.pieces === 2
            ? (one ? qsTr("From %n pieces scattered over the drive. The join between them is proven by the checksum at the file's end.", "", how.pieces)
                   : qsTr("From %n pieces scattered over the drive. The join between them is proven by the file's own checksums.", "", how.pieces))
            : how.likely === 0
            ? (one ? qsTr("From %n pieces scattered over the drive. Every join is proven by the checksum at the file's end.", "", how.pieces)
                   : qsTr("From %n pieces scattered over the drive. Every join is proven by the file's own checksums.", "", how.pieces))
            : how.proven === 0
            ? qsTr("From %n pieces scattered over the drive. Each join is where its parts follow on as they should, with no checksum there to prove it, so check it before relying on it.", "", how.pieces)
            : qsTr("From %1 pieces scattered over the drive: %2 joins proven by the file's own checksums, %3 where its parts follow on as they should, with no checksum to prove them.")
                .arg(how.pieces).arg(how.proven).arg(how.likely)
    }

    function select(row) {
        if (editId > 0 && found.rowOfId(editId) !== row)
            leaveRename()
        currentRow = row
        list.forceActiveFocus()
    }
    function startRename(row) {
        if (row < 0)
            return
        if (editId > 0 && found.rowOfId(editId) !== row)
            leaveRename()
        renameProblem = ""
        currentRow = row
        editDraft = null
        editId = found.file(row).fileId
    }
    // Enter, or the field losing focus (takeFocus false: it went somewhere on purpose).
    function finishRename(id, text, takeFocus) {
        if (editId !== id)
            return
        const problem = found.rename(found.rowOfId(id), text)
        renameProblem = problem
        if (problem.length > 0)
            return
        editId = 0
        editDraft = null
        if (takeFocus)
            list.forceActiveFocus()
    }
    function cancelRename() {
        renameProblem = ""
        editId = 0
        editDraft = null
        list.forceActiveFocus()
    }
    // Moving on to another file keeps a new name that's allowed and drops one that isn't.
    function leaveRename() {
        if (editDraft !== null)
            found.rename(found.rowOfId(editId), editDraft)
        renameProblem = ""
        editId = 0
        editDraft = null
    }

    // ---- saving ----------------------------------------------------------------------------
    // Saves are known by the list they save from, so one still going when another
    // search's list is shown stays with its own.
    property string saveRefusal: ""
    // The last save, once it has ended (its job).
    property var lastSave: null
    readonly property var saveJob: {
        for (const j of Engine.jobs) {
            if (j.kind === "save" && j.state !== "finished" && j.params.catalogue === catalogue)
                return j
        }
        return null
    }
    readonly property bool saving: saveJob !== null

    function folderTakes(folder) {
        const info = Desktop.folderInfo(folder, sourcePath)
        return !info.problem && !(info.free < found.chosenBytes)
    }
    // Saves straight away to the folder Salvor was told to remember; otherwise asks.
    function save() {
        const remembered = AppSettings.saveFolder
        if (AppSettings.saveAlways && remembered.length > 0 && folderTakes(remembered))
            startSave(remembered, true)
        else
            saveDialog.ask(remembered)
    }
    function startSave(folder, always) {
        AppSettings.saveFolder = folder
        AppSettings.saveAlways = always
        const chosen = found.chosenFiles()
        if (chosen.length === 0)
            return
        lastSave = null
        saveRefusal = ""
        Engine.saveFound({ path: sourcePath, catalogue: catalogue, destination: folder, files: chosen })
    }

    // ---- a copy to look at -------------------------------------------------------------------
    // A copy goes into the search folder and opens in the app the system uses for it;
    // pictures Salvor can show itself appear beside the list.
    readonly property var pictures: ["jpg", "jpeg", "png", "gif", "bmp", "webp", "tif", "tiff"]
    property int previewJobId: 0
    property var previewFor: null
    property string pictureShown: ""
    property int pictureShownId: 0
    property string previewProblem: ""
    readonly property bool previewing: {
        for (const j of Engine.jobs) {
            if (j.id === previewJobId)
                return j.state !== "finished"
        }
        return false
    }

    function copyName(file) {
        return String(file.fileId) + "-" + file.foundName
    }
    function showCopy(file, path, inPane) {
        if (inPane && pictures.indexOf(String(file.ext).toLowerCase()) >= 0) {
            pictureShown = Desktop.fileUrl(path)
            pictureShownId = file.fileId
        } else {
            Desktop.openFile(path)
        }
    }
    function openCopy(file, inPane) {
        previewProblem = ""
        const folder = Desktop.joinPath(searchFolder, "copies")
        const path = Desktop.joinPath(folder, copyName(file))
        if (Desktop.fileExists(path)) {
            showCopy(file, path, inPane)
            return
        }
        if (!Desktop.makeFolder(folder)) {
            previewProblem = qsTr("Salvor couldn't make a folder for the copy in %1.").arg(searchFolder)
            return
        }
        previewFor = { file: file, folder: folder, inPane: inPane }
        // A copy to look at isn't noted as saved (copy: true).
        previewJobId = Engine.saveFound({ path: sourcePath, catalogue: catalogue, destination: folder, copy: true,
                                          files: [{ id: file.fileId, name: copyName(file) }] }, true)
    }

    Connections {
        target: Engine
        function onJobRefused(path, message, kind, id, params) {
            if (!params || params.catalogue !== view.catalogue)
                return
            if (kind === "save") {
                view.saveRefusal = message
            } else if (kind === "preview") {
                view.previewProblem = message
                view.previewFor = null
            }
        }
        function onJobEnded(job) {
            const f = job.finished || {}
            if (!job.params || job.params.catalogue !== view.catalogue)
                return
            if (job.kind === "save") {
                view.lastSave = job
                found.markSaved(f.saved || [], f.destination || job.params.destination)
            } else if (job.kind === "preview" && job.id === view.previewJobId && view.previewFor !== null) {
                const saved = f.saved || []
                if (saved.length > 0)
                    view.showCopy(view.previewFor.file, Desktop.joinPath(view.previewFor.folder, saved[0].name), view.previewFor.inPane)
                else
                    view.previewProblem = f.message || ((f.failed || [])[0] || {}).message || qsTr("Salvor couldn't read the file from the drive.")
                view.previewFor = null
            }
        }
    }

    // Screenshot aid: SALVOR_DEV_FOUND=<steps>, run once the list has files, separated by
    // ";": select:<row>, choose:<row>, rename:<row>:<name>, ask (Save…), pick (its folder
    // picker), save:<folder>, show:<row> (Show it).
    property bool devDone: false
    function devRun() {
        const spec = Desktop.devOption("found")
        if (devDone || spec.length === 0 || found.total === 0)
            return
        devDone = true
        for (const step of spec.split(";")) {
            const bits = step.split(":")
            const row = Number(bits[1])
            if (bits[0] === "select")
                select(row)
            else if (bits[0] === "choose")
                found.setChosen(row, true)
            else if (bits[0] === "rename")
                found.rename(row, bits.slice(2).join(":"))
            else if (bits[0] === "ask")
                save()
            else if (bits[0] === "pick")
                saveDialog.pickFolder()
            else if (bits[0] === "save")
                startSave(bits.slice(1).join(":"), false)
            else if (bits[0] === "show")
                openCopy(found.file(row), true)
        }
    }
    Connections {
        target: found
        function onCountsChanged() {
            Qt.callLater(view.devRun)
        }
    }

    readonly property var kindTitles: ({
        photos: qsTr("Photos"), video: qsTr("Videos"), audio: qsTr("Music and recordings"),
        documents: qsTr("Documents"), other: qsTr("Other files")
    })

    // ---- what to show ----------------------------------------------------------------------
    SChoice {
        Layout.fillWidth: true
        visible: found.total > 0
        options: {
            const counts = found.kindCounts
            const list = [{ value: "", label: qsTr("All %1").arg(Theme.grouped(found.total)) }]
            for (const k of ["photos", "video", "audio", "documents", "other"]) {
                if ((counts[k] || 0) > 0)
                    list.push({ value: k, label: view.kindTitles[k] + " " + Theme.grouped(counts[k]) })
            }
            return list
        }
        value: found.kind
        onPicked: value => found.kind = value
    }

    RowLayout {
        Layout.fillWidth: true
        visible: found.total > 0
        spacing: 12
        TextField {
            id: findField
            Layout.fillWidth: true
            Layout.maximumWidth: 360
            placeholderText: qsTr("Find by name")
            placeholderTextColor: Theme.text3
            font.family: Theme.sans
            font.pixelSize: 13
            color: Theme.text
            selectionColor: Theme.accent
            selectedTextColor: "#FFFFFF"
            leftPadding: 10
            onTextChanged: found.search = text.trim()
            Accessible.name: qsTr("Find a found file by name")
            background: Rectangle {
                radius: 4
                color: Theme.field
                border.width: findField.activeFocus ? 2 : 1
                border.color: findField.activeFocus ? Theme.focus : Theme.inputLine
            }
        }
        Item { Layout.fillWidth: true }
        SectionLabel { text: qsTr("Sort") }
        SChoice {
            options: [{ value: "found", label: qsTr("As found") }, { value: "name", label: qsTr("Name") },
                      { value: "size", label: qsTr("Size") }, { value: "date", label: qsTr("Date") }]
            value: found.sort
            onPicked: value => found.sort = value
        }
    }

    // ---- the list and the file chosen ------------------------------------------------------------
    GridLayout {
        Layout.fillWidth: true
        columns: view.wide ? 2 : 1
        columnSpacing: 20
        rowSpacing: 12

        Rectangle {
            id: listFrame
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignTop
            implicitHeight: listColumn.implicitHeight + 2
            radius: 4
            color: Theme.field
            border.width: 1
            border.color: Theme.line
            clip: true

            ColumnLayout {
                id: listColumn
                x: 1
                y: 1
                width: parent.width - 2
                spacing: 0

                // The headings, and one box for every file shown.
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 32
                    color: Theme.tableHead
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 10
                        anchors.rightMargin: 12
                        spacing: 10
                        AbstractButton {
                            id: allBox
                            HandCursor {}
                            implicitWidth: 22
                            implicitHeight: 22
                            enabled: found.count > 0
                            Accessible.role: Accessible.CheckBox
                            Accessible.name: qsTr("Choose every file shown")
                            Accessible.checked: found.allShownChosen
                            onClicked: found.chooseShown(!found.allShownChosen)
                            background: Item {}
                            contentItem: Item {
                                Rectangle {
                                    anchors.centerIn: parent
                                    width: 16
                                    height: 16
                                    radius: 3
                                    color: found.allShownChosen ? Theme.text : Theme.field
                                    border.width: allBox.visualFocus ? 2 : 1
                                    border.color: allBox.visualFocus ? Theme.focus : Theme.buttonLine
                                    Glyph {
                                        anchors.centerIn: parent
                                        visible: found.allShownChosen
                                        name: "check"
                                        size: 12
                                        color: Theme.surface
                                    }
                                }
                            }
                        }
                        Item { implicitWidth: 26 }
                        SectionLabel {
                            Layout.fillWidth: true
                            text: qsTr("Name")
                            font.letterSpacing: 0.6
                        }
                        SectionLabel {
                            Layout.preferredWidth: 150
                            visible: view.wideRows
                            text: qsTr("What it is")
                            font.letterSpacing: 0.6
                        }
                        SectionLabel {
                            Layout.preferredWidth: 72
                            horizontalAlignment: Text.AlignRight
                            text: qsTr("Size")
                            font.letterSpacing: 0.6
                        }
                        SectionLabel {
                            Layout.preferredWidth: 96
                            visible: view.wideRows
                            horizontalAlignment: Text.AlignRight
                            text: qsTr("Date inside")
                            font.letterSpacing: 0.6
                        }
                    }
                }

                ListView {
                    id: list
                    Layout.fillWidth: true
                    implicitHeight: Math.min(Math.max(found.count, 1) * 34, 34 * 13)
                    clip: true
                    model: found
                    boundsBehavior: Flickable.StopAtBounds
                    keyNavigationEnabled: true
                    highlightFollowsCurrentItem: false
                    Accessible.role: Accessible.List
                    Accessible.name: qsTr("Files found")
                    ScrollBar.vertical: ScrollBar { policy: list.contentHeight > list.height ? ScrollBar.AlwaysOn : ScrollBar.AsNeeded }
                    delegate: FoundFileRow {
                        width: list.width - (list.contentHeight > list.height ? 10 : 0)
                        browser: view
                    }
                    Keys.onSpacePressed: {
                        if (view.currentRow >= 0)
                            found.setChosen(view.currentRow, !view.current.chosen)
                    }
                    Keys.onPressed: event => {
                        if (event.key === Qt.Key_F2 && view.currentRow >= 0) {
                            view.startRename(view.currentRow)
                            event.accepted = true
                        }
                    }

                    Text {
                        anchors.centerIn: parent
                        visible: found.count === 0
                        text: found.total === 0 ? (view.live ? qsTr("Nothing found yet.") : qsTr("No files were found."))
                                                : qsTr("No files match.")
                        font.family: Theme.sans
                        font.pixelSize: 13
                        color: Theme.text2
                    }
                }
            }
        }

        // The file chosen in the list.
        ColumnLayout {
            Layout.alignment: Qt.AlignTop
            Layout.preferredWidth: view.wide ? 280 : -1
            Layout.maximumWidth: view.wide ? 280 : 560
            Layout.fillWidth: !view.wide
            visible: view.current !== null
            spacing: 10

            // The picture: only for a file that has one, or can be shown (Show it).
            Rectangle {
                Layout.fillWidth: true
                visible: copyShown || (view.current !== null && String(view.current.preview).length > 0) || showIt.visible
                implicitHeight: view.wide ? 210 : 180
                radius: 4
                color: Theme.panel
                clip: true
                readonly property bool copyShown: view.current !== null && view.pictureShownId === view.current.fileId && view.pictureShown.length > 0
                Image {
                    id: bigPicture
                    anchors.fill: parent
                    anchors.margins: 6
                    source: parent.copyShown ? view.pictureShown : (view.current ? view.current.preview : "")
                    sourceSize.width: 560
                    sourceSize.height: 420
                    fillMode: Image.PreserveAspectFit
                    asynchronous: true
                    cache: false
                }
                Text {
                    anchors.centerIn: parent
                    width: parent.width - 32
                    visible: bigPicture.status !== Image.Ready
                    text: bigPicture.status === Image.Loading ? qsTr("Loading…")
                        : bigPicture.status === Image.Error ? qsTr("Salvor can't show this one. Open it in another app instead.")
                        : showIt.visible ? qsTr("Press Show it to see the picture here.")
                        : view.current ? (Theme.typeName(view.current.ext) || String(view.current.ext).toUpperCase()) : ""
                    horizontalAlignment: Text.AlignHCenter
                    font.family: Theme.sans
                    font.pixelSize: 13
                    color: Theme.text2
                    wrapMode: Text.Wrap
                }
            }

            Text {
                Layout.fillWidth: true
                text: view.current ? view.current.name : ""
                font.family: Theme.mono
                font.pixelSize: 14
                font.weight: Font.Medium
                color: Theme.text
                wrapMode: Text.WrapAnywhere
            }
            GridLayout {
                Layout.fillWidth: true
                columns: 2
                columnSpacing: 12
                rowSpacing: 4
                Repeater {
                    model: {
                        const f = view.current
                        if (!f)
                            return []
                        const rows = [[qsTr("What it is"), Theme.typeName(f.ext) || String(f.ext).toUpperCase()],
                                      [qsTr("Size"), Theme.bytes(f.size)],
                                      [qsTr("Date inside"), f.date ? f.date.toLocaleString(Qt.locale(), "d MMM yyyy, HH:mm") : qsTr("not recorded")]]
                        if (f.renamed)
                            rows.push([qsTr("Found as"), f.foundName])
                        if (f.savedAs.length > 0)
                            rows.push([qsTr("Saved as"), f.savedAs + (f.damaged ? " " + qsTr("(with gaps)") : "")])
                        if (f.broken)
                            rows.push([qsTr("Note"), qsTr("Only partly recovered")])
                        const how = f.rebuilt
                        if (how && how.pieces !== undefined && how.frames !== undefined) {
                            // an MP4, MOV or AVI, followed with its own index of where each frame is
                            const whole = how.pieces <= 1 && how.frames >= how.frames_total
                            const joins = (how.proven || 0) + (how.likely || 0)
                            rows.push([whole ? qsTr("Found") : qsTr("Rebuilt"), whole
                                ? qsTr("In one piece, but missing from PhotoRec's own list. Salvor checked that its frames sit where the video's own index says they do.")
                                : joins === 0
                                ? qsTr("The start of a video, as far as it runs on unbroken; the pieces after it couldn't be found on the drive.")
                                : qsTr("From %n pieces scattered over the drive. Each piece was placed where the video's own index says its frames are, and checked frame by frame. These videos keep no checksums, so the frame that crosses a join may glitch for a moment.", "", how.pieces)])
                            rows.push([qsTr("Covers"), how.frames < how.frames_total
                                ? qsTr("%1 of its %2 frames. The rest were overwritten, or are in pieces that couldn't be placed, and are left blank: the picture may freeze or break up there, and the sound may drop out.", "", how.frames_total).arg(how.frames).arg(how.frames_total)
                                : qsTr("All %1 frames", "", how.frames).arg(how.frames)])
                        } else if (how && how.pieces !== undefined && how.objects !== undefined) {
                            // a PDF, followed with its own table of where each part starts
                            const whole = how.pieces <= 1 && how.objects >= how.objects_total
                            const joins = (how.proven || 0) + (how.likely || 0)
                            rows.push([whole ? qsTr("Found") : qsTr("Rebuilt"), whole
                                ? qsTr("In one piece, but missing from PhotoRec's own list. Salvor checked that its parts sit where the PDF's own table says they do.")
                                : joins === 0
                                ? qsTr("The start of a PDF, as far as it runs on unbroken; the parts after it couldn't be found on the drive.")
                                : how.likely === 0
                                ? qsTr("From %n pieces scattered over the drive. Every join is inside a packed part that unpacked right through to its checksum.", "", how.pieces)
                                : how.proven === 0
                                ? qsTr("From %n pieces scattered over the drive. Each join is where the part that crosses it reads as a PDF should; PDFs keep no checksum there, so open it to check.", "", how.pieces)
                                : qsTr("From %1 pieces scattered over the drive: %2 joins inside packed parts that unpacked to their checksum, %3 where the part that crosses the join reads as a PDF should.")
                                    .arg(how.pieces).arg(how.proven).arg(how.likely)])
                            rows.push([qsTr("Covers"), how.objects < how.objects_total
                                ? qsTr("%1 of its %2 parts. The rest were overwritten, or broke more than once, and are left blank so everything else still opens: a picture, a font or a page may be missing.", "", how.objects_total).arg(how.objects).arg(how.objects_total)
                                : qsTr("All %1 parts", "", how.objects).arg(how.objects)])
                        } else if (how && how.pieces !== undefined && how.unchecked !== undefined) {
                            // a RAR archive: every join proven by the file it falls in; files that
                            // can't be checked (begun in an earlier part, locked) are kept as they lie
                            const whole = how.pieces <= 1 && how.to_end
                            const checked = how.entries - how.unchecked
                            rows.push([whole ? qsTr("Found") : qsTr("Rebuilt"), whole
                                ? qsTr("In one piece, but missing from PhotoRec's own list: PhotoRec passes over every part but the last of an archive split into several files.")
                                : how.pieces <= 1
                                ? qsTr("Only its start was found. Salvor gave it an ending so it opens.")
                                : how.pieces === 2
                                ? qsTr("From %n pieces scattered over the drive. The join between them is proven by a file in it matching its checksum.", "", how.pieces)
                                : qsTr("From %n pieces scattered over the drive. Every join is proven by a file in it matching its checksum.", "", how.pieces)])
                            rows.push([qsTr("Covers"), how.to_end ? view.allFiles(how.entries)
                                : qsTr("Its first %n files. The file after them is missing or doesn't check out, so it stops there and opens with those.", "", how.entries),
                                !how.to_end])
                            // only the fact in the warning tone; why, in plain text below it
                            rows.push([qsTr("Checked"), how.unchecked === 0
                                ? (how.entries === 1 ? (how.to_end ? qsTr("Its one file, against its checksum") : qsTr("That one file, against its checksum"))
                                   : how.entries === 2 ? qsTr("Both files, against their checksums")
                                   : qsTr("Every file, against its checksum"))
                                : checked <= 0 ? qsTr("No file in it")
                                : qsTr("%n of its %1 files, against their checksums", "", checked).arg(how.entries),
                                how.unchecked > 0])
                            if (how.unchecked > 0) {
                                rows.push([qsTr("Why"), qsTr("A file that began in an earlier part of a set, or one locked with a password, has nothing to check it against, so it's kept as it was found.")])
                                rows.push([qsTr("Next"), qsTr("Open a copy. If the files inside open, it's fine. If your archive app asks for another part, this archive is one part of a set: the others may be in this list, but Salvor can't yet tell which. If it asks for a password, you'll need the one it was locked with: Salvor can't open it without it.")])
                            } else if (!how.to_end) {
                                rows.push([qsTr("Next"), qsTr("Open a copy to see the %n files it holds. The rest of the archive was overwritten, or is in pieces that couldn't be proven to follow.", "", how.entries)])
                            }
                        } else if (how && how.pieces !== undefined && how.entries !== undefined && how.to_end !== undefined) {
                            // a 7z archive: every file in it unpacked to its checksum, or only some
                            const whole = how.pieces <= 1 && how.to_end
                            rows.push([whole ? qsTr("Found") : qsTr("Rebuilt"), whole
                                ? qsTr("In one piece, but missing from PhotoRec's own list. Every file in it unpacks and matches its checksum.")
                                : how.pieces <= 1
                                ? qsTr("Its start on its own: the pieces after it couldn't be found on the drive.")
                                : how.to_end
                                ? qsTr("From %n pieces scattered over the drive. Every file in it unpacks and matches its checksum, which proves every join.", "", how.pieces)
                                : qsTr("From %n pieces scattered over the drive. Not every file in it checks out, so its joins rest on the packed data unpacking without error.", "", how.pieces)])
                            rows.push([qsTr("Covers"), how.to_end ? view.allFiles(how.entries)
                                : qsTr("%1 of its %2 files check out. The parts that couldn't be found are left blank, so the files there won't open; 7-Zip can still take out the rest.", "", how.entries_total)
                                    .arg(how.entries).arg(how.entries_total)])
                        } else if (how && how.pieces !== undefined && how.entries !== undefined) {
                            const whole = how.pieces <= 1 && how.entries >= how.entries_total
                            rows.push([whole ? qsTr("Found") : qsTr("Rebuilt"), whole
                                ? qsTr("In one piece, but missing from PhotoRec's own list: its check turns down a document that follows a broken one. Salvor checked every part against the checksum the document keeps for it.")
                                : how.pieces <= 1
                                ? qsTr("The start of a document on its own: the rest of it couldn't be found on the drive.")
                                : qsTr("From %1 pieces scattered over the drive. Every part was checked against the checksum the document keeps for it.", "", how.pieces).arg(how.pieces)])
                            rows.push([qsTr("Covers"), how.entries_total === undefined
                                ? qsTr("Its first %1 parts. The rest, and the document's own list of its parts, were overwritten or are in pieces that couldn't be placed. It opens with what's there.", "", how.entries).arg(how.entries)
                                : how.entries < how.entries_total
                                ? qsTr("%1 of its %2 parts. The rest were overwritten, or are in pieces that couldn't be placed. It opens without them: a picture or a page may be missing.", "", how.entries_total).arg(how.entries).arg(how.entries_total)
                                : qsTr("All %1 parts", "", how.entries).arg(how.entries)])
                        } else if (how && how.pieces !== undefined && how.pages !== undefined) {
                            // an SQLite database, followed page by page: no checksums
                            const whole = how.pieces <= 1 && how.pages >= how.pages_total
                            rows.push([whole ? qsTr("Found") : qsTr("Rebuilt"), whole
                                ? qsTr("In one piece, but missing from PhotoRec's own list.")
                                : how.pieces <= 1
                                ? qsTr("Its start on its own: the pieces after it couldn't be found on the drive.")
                                : qsTr("From %n pieces scattered over the drive. Each piece holds the pages the database points to there; databases keep no checksums, so open it to check.", "", how.pieces)])
                            rows.push([qsTr("Covers"), how.pages < how.pages_total
                                ? qsTr("%1 of its %2 pages. The rest were overwritten, or are in pieces that couldn't be placed, and are left blank: some rows may be missing.", "", how.pages_total).arg(how.pages).arg(how.pages_total)
                                : qsTr("All %n pages", "", how.pages)])
                            if (how.consistent === false)
                                rows.push([qsTr("Note"), qsTr("Its pages don't all agree, so some may come from another copy of the same database.")])
                        } else if (how && how.pieces !== undefined && how.picture !== undefined && String(f.ext).toLowerCase() === "png") {
                            // a PNG picture: each part carries a checksum
                            const whole = how.pieces <= 1 && how.picture >= 1
                            rows.push([whole ? qsTr("Found") : qsTr("Rebuilt"), whole
                                ? qsTr("In one piece, but missing from PhotoRec's own list. Salvor followed it to its end.")
                                : how.pieces <= 1
                                ? qsTr("Its start on its own: the pieces after it couldn't be found on the drive.")
                                : view.chainJoins(how)])
                            rows.push([qsTr("Covers"), how.picture >= 1 ? qsTr("The whole picture")
                                : qsTr("%1% of the picture, from the top. The rest was overwritten, or is in pieces that couldn't be placed.")
                                    .arg(Math.max(1, Math.floor(how.picture * 100)))])
                        } else if (how && how.pieces !== undefined && how.picture !== undefined) {
                            rows.push([qsTr("Rebuilt"), how.pieces <= 1
                                ? qsTr("The start of a photo on its own: no piece on the drive could be found to follow it.")
                                : qsTr("From %1 pieces scattered over the drive. Photos have no checksums: each piece is the one whose first rows meet the picture above most smoothly. Look at it before relying on it.", "", how.pieces).arg(how.pieces)])
                            rows.push([qsTr("Covers"), how.picture >= 1 ? qsTr("The whole picture")
                                : qsTr("%1% of the picture, from the top. The rest was overwritten, or is in pieces that couldn't be placed.")
                                    .arg(Math.max(1, Math.floor(how.picture * 100)))])
                        } else if (how && how.pieces !== undefined && how.to_end !== undefined && how.start !== undefined) {
                            // Ogg, FLAC, MP3, TS or M2TS, followed frame by frame or packet by packet
                            const whole = how.pieces <= 1 && how.to_end && !(how.gaps > 0)
                            rows.push([whole ? qsTr("Found") : qsTr("Rebuilt"), whole
                                ? qsTr("In one piece, but missing from PhotoRec's own list. Salvor followed it to its end.")
                                : how.pieces <= 1
                                ? qsTr("Its start on its own: the pieces after it couldn't be found on the drive.")
                                : view.chainJoins(how)])
                            const span = how.duration > 0
                                ? qsTr("%1 to %2 of %3").arg(Theme.playTime(how.start)).arg(Theme.playTime(how.end)).arg(Theme.playTime(how.duration))
                                : qsTr("%1 to %2").arg(Theme.playTime(how.start)).arg(Theme.playTime(how.end))
                            rows.push([qsTr("Covers"), how.gaps > 0 && !how.to_end
                                ? qsTr("%1. It plays on past %n gaps where pieces couldn't be found, then stops: the rest was overwritten, or is in pieces that couldn't be placed.", "", how.gaps).arg(span)
                                : how.gaps > 0 ? qsTr("%1. It plays on past %n gaps where pieces couldn't be found.", "", how.gaps).arg(span)
                                : !how.to_end ? qsTr("%1. The rest was overwritten, or is in pieces that couldn't be placed.").arg(span)
                                : span,
                                how.gaps > 0 || !how.to_end])
                        } else if (how && how.pieces !== undefined && how.to_end !== undefined) {
                            // a gzip file: whole ones end with their checksum right
                            const whole = how.pieces <= 1 && how.to_end
                            rows.push([whole ? qsTr("Found") : qsTr("Rebuilt"), whole
                                ? qsTr("In one piece, but missing from PhotoRec's own list. It unpacks right through and matches its checksum.")
                                : how.pieces <= 1
                                ? qsTr("Its start on its own: the pieces after it couldn't be found on the drive.")
                                : view.chainJoins(how, true)])
                            rows.push([qsTr("Covers"), how.to_end ? qsTr("All of it")
                                : qsTr("Its start, up to where it breaks off. It unpacks that far.")])
                        } else if (how && how.pieces !== undefined && ["mkv", "webm"].indexOf(String(f.ext).toLowerCase()) >= 0) {
                            // a Matroska video (MKV or WebM), followed Cluster by Cluster
                            const joins = how.proven + how.likely
                            rows.push([qsTr("Rebuilt"), joins === 0
                                ? qsTr("A piece of a video on its own: nothing on the drive could be proven to come before or after it.")
                                : how.likely === 0
                                ? qsTr("From %n pieces scattered over the drive. Every join is proven by the video's own checksums.", "", how.pieces)
                                : how.proven === 0
                                ? qsTr("From %n pieces scattered over the drive. This video has no checksums, so its joins rest on its structure and timing: a frame may glitch where two pieces meet.", "", how.pieces)
                                : qsTr("From %1 pieces scattered over the drive: %2 joins proven by the video's own checksums, %3 resting on its structure and timing, where a frame may glitch.")
                                    .arg(how.pieces).arg(how.proven).arg(how.likely)])
                            rows.push([qsTr("Covers"), how.duration > 0
                                ? qsTr("%1 to %2 of %3").arg(Theme.playTime(how.start)).arg(Theme.playTime(how.end)).arg(Theme.playTime(how.duration))
                                : qsTr("%1 to %2").arg(Theme.playTime(how.start)).arg(Theme.playTime(how.end))])
                            if (how.header === "borrowed")
                                rows.push([qsTr("Header"), qsTr("Its own was gone, so it has one from another recording with the same settings.")])
                        } else if (how && how.pieces !== undefined) {
                            // a kind this panel doesn't know yet: only what every one has
                            rows.push([qsTr("Rebuilt"), how.pieces <= 1
                                ? qsTr("Its start on its own: the pieces after it couldn't be found on the drive.")
                                : view.chainJoins(how)])
                        }
                        return rows
                    }
                    delegate: RowLayout {
                        id: fact
                        required property var modelData
                        Layout.columnSpan: 2
                        Layout.fillWidth: true
                        spacing: 12
                        Text {
                            Layout.preferredWidth: 80
                            Layout.alignment: Qt.AlignTop
                            text: fact.modelData[0]
                            font.family: Theme.sans
                            font.pixelSize: 12
                            color: Theme.text3
                        }
                        Text {
                            Layout.fillWidth: true
                            text: fact.modelData[1]
                            font.family: Theme.sans
                            font.pixelSize: 13
                            color: fact.modelData[2] === true ? Theme.warnText : Theme.text
                            wrapMode: Text.Wrap
                        }
                    }
                }
            }
            Flow {
                Layout.fillWidth: true
                spacing: 8
                SButton {
                    text: view.current && view.current.chosen ? qsTr("Don't save") : qsTr("Choose")
                    onClicked: found.setChosen(view.currentRow, !view.current.chosen)
                }
                SButton {
                    text: qsTr("Rename")
                    onClicked: view.startRename(view.currentRow)
                }
                SButton {
                    id: showIt
                    visible: view.current !== null && view.pictures.indexOf(String(view.current.ext).toLowerCase()) >= 0
                             && view.pictureShownId !== view.current.fileId
                    text: qsTr("Show it")
                    enabled: !view.previewing
                    onClicked: view.openCopy(view.current, true)
                }
                SButton {
                    kind: "quiet"
                    text: view.previewing ? qsTr("Reading…") : qsTr("Open a copy")
                    enabled: !view.previewing
                    onClicked: view.openCopy(view.current, false)
                }
            }
            Text {
                Layout.fillWidth: true
                text: view.previewProblem.length > 0 ? view.previewProblem
                    : showIt.visible ? qsTr("Show it and Open a copy read it into Salvor's search folder, so you can check it before saving.")
                    : qsTr("Open a copy reads it from the drive into Salvor's search folder, so you can check it before saving.")
                font.family: Theme.sans
                font.pixelSize: 12
                color: view.previewProblem.length > 0 ? Theme.text : Theme.text3
                wrapMode: Text.Wrap
            }
        }
    }

    Text {
        Layout.fillWidth: true
        visible: view.renameProblem.length > 0
        text: view.renameProblem
        font.family: Theme.sans
        font.pixelSize: 13
        color: Theme.danger
        wrapMode: Text.Wrap
    }

    // ---- choosing and saving ----------------------------------------------------------------------
    RowLayout {
        Layout.fillWidth: true
        visible: found.total > 0
        spacing: 10
        Text {
            Layout.fillWidth: true
            text: found.chosenCount === 0
                ? qsTr("Tick the files you want, then save them. Double-click a name to change it.")
                : qsTr("%1 files chosen", "", found.chosenCount).arg(Theme.grouped(found.chosenCount))
                  + " · " + Theme.bytes(found.chosenBytes)
            font.family: Theme.sans
            font.pixelSize: 13
            color: Theme.text2
            wrapMode: Text.Wrap
        }
        SButton {
            kind: "quiet"
            visible: found.chosenCount > 0
            text: qsTr("Clear")
            onClicked: found.chooseNone()
        }
        SButton {
            kind: "primary"
            text: found.chosenCount === 0 ? qsTr("Save files…")
                : qsTr("Save %1 files…", "", found.chosenCount).arg(Theme.grouped(found.chosenCount))
            font.pixelSize: 14
            font.weight: Font.Medium
            enabled: found.chosenCount > 0 && !view.saving && Engine.state === Engine.Ready
            onClicked: view.save()
        }
    }
    RowLayout {
        Layout.fillWidth: true
        visible: found.total > 0 && AppSettings.saveAlways && AppSettings.saveFolder.length > 0 && !view.saving
        spacing: 8
        Text {
            Layout.fillWidth: true
            text: qsTr("Files are saved to %1 without asking.").arg(AppSettings.saveFolder)
            font.family: Theme.sans
            font.pixelSize: 12
            color: Theme.text3
            elide: Text.ElideMiddle
        }
        SButton {
            kind: "link"
            text: qsTr("Change")
            font.pixelSize: 12
            onClicked: saveDialog.ask(AppSettings.saveFolder)
        }
    }

    // Saving.
    ColumnLayout {
        id: savingBox
        Layout.fillWidth: true
        visible: view.saving
        spacing: 6
        readonly property var progress: view.saveJob && view.saveJob.progress ? view.saveJob.progress : ({})
        RowLayout {
            Layout.fillWidth: true
            spacing: 12
            Text {
                Layout.fillWidth: true
                text: {
                    const p = savingBox.progress
                    if (view.saveJob && view.saveJob.state === "stopping")
                        return qsTr("Stopping…")
                    if (!(p.count > 0))
                        return qsTr("Starting…")
                    const bits = [qsTr("Saving %1 of %2").arg(Math.min(p.files + 1, p.count)).arg(p.count)]
                    if (p.total > 0)
                        bits.push(Math.floor(p.done / p.total * 100) + "%")
                    if (p.eta !== undefined && p.eta >= 60)
                        bits.push(qsTr("about %1 min left").arg(Math.ceil(p.eta / 60)))
                    return bits.join(" · ")
                }
                font.family: Theme.mono
                font.pixelSize: 13
                color: Theme.text
                elide: Text.ElideRight
            }
            SButton {
                text: qsTr("Stop")
                enabled: view.saveJob !== null && (view.saveJob.state === "running" || view.saveJob.state === "starting")
                onClicked: Engine.stopJob(view.saveJob.id)
            }
        }
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: 6
            radius: 2
            color: Theme.hover
            Accessible.role: Accessible.ProgressBar
            Accessible.name: qsTr("Saving progress")
            Rectangle {
                readonly property var p: savingBox.progress
                width: p.total > 0 ? parent.width * Math.min(1, p.done / p.total) : 0
                height: parent.height
                radius: 2
                color: Theme.accent
            }
        }
    }

    Callout {
        Layout.fillWidth: true
        visible: view.saveRefusal.length > 0
        tone: "warn"
        title: qsTr("The files weren't saved")
        text: view.saveRefusal
    }

    // How the last save went.
    Callout {
        id: saved
        Layout.fillWidth: true
        visible: view.lastSave !== null && !view.saving
        readonly property var f: view.lastSave && view.lastSave.finished ? view.lastSave.finished : ({})
        readonly property int count: f.files || 0
        readonly property int asked: view.lastSave && view.lastSave.params.files ? view.lastSave.params.files.length : 0
        readonly property int damaged: (f.saved || []).filter(s => s.damaged).length
        readonly property var failed: f.failed || []
        tone: f.result === "completed" && failed.length === 0 ? "ok" : (f.result === "stopped" ? "info" : "warn")
        title: {
            switch (f.result) {
            case "completed":
                return qsTr("Saved %1 files", "", count).arg(Theme.grouped(count))
            case "stopped":
                return qsTr("Saving stopped: %1 of %2 saved").arg(count).arg(asked)
            case "no_space":
                return qsTr("The folder's drive is full: %1 of %2 saved").arg(count).arg(asked)
            default:
                return count > 0 ? qsTr("%1 of %n files saved", "", asked).arg(count) : qsTr("The files weren't saved")
            }
        }
        text: {
            const bits = []
            if (f.message)
                bits.push(f.message)
            if (count > 0)
                bits.push(qsTr("They're in %1.").arg(f.destination || ""))
            if (damaged > 0)
                bits.push(qsTr("The drive couldn't read all of %n of them: the parts it couldn't read are blank.", "", damaged))
            if (failed.length > 0)
                bits.push(qsTr("%n weren't saved, the first because: %1", "", failed.length).arg(failed[0].message))
            if (f.result !== "completed" && found.chosenCount > 0)
                bits.push(qsTr("The rest are still ticked."))
            return bits.join(" ")
        }
        SButton {
            visible: saved.count > 0
            text: qsTr("Open the folder")
            onClicked: Desktop.openFolder(saved.f.destination)
        }
        SButton {
            visible: saved.f.result === "no_space" && found.chosenCount > 0
            text: qsTr("Choose another folder…")
            onClicked: saveDialog.ask("")
        }
    }

    SaveFoundDialog {
        id: saveDialog
        sourcePath: view.sourcePath
        sourceName: view.sourceName
        count: found.chosenCount
        bytes: found.chosenBytes
        onSave: (folder, always) => view.startSave(folder, always)
    }
}
