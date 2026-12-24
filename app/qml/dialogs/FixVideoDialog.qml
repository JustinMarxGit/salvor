pragma ComponentBehavior: Bound
// Fix a video file (fix_video): a copy of an MKV, WebM, MP4 or MOV video that won't play,
// doesn't show how long it is, or can't be skipped through, made so that it can. For a
// recording a crash, a flat battery or a full card cut short, a browser's recording, or
// a video Salvor recovered. It needs no drive open: the engine reads the file, and
// writes the copy, as the person. An MKV whose start is gone, or an MP4 or MOV without
// its index, borrows from a working video from the same phone, camera or app; one
// recorded another way is told apart, and another asked for.
import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import Salvor
import "fixvideo.mjs" as F

Popup {
    id: dialog
    property string video: ""
    // The folder chosen for the copy; empty for the video's own.
    property string folder: ""
    property string reference: ""
    property bool referenceOpen: false
    property int jobId: 0
    // Why the engine wouldn't start it.
    property string refused: ""
    // The drive open in Salvor, if any: the copy may not go on it (safety rule 3).
    property string source: ""
    // Bumped to look at the folder again (its free space) when the dialog opens and when
    // a copy has been made.
    property int look: 0
    // When Fix was pressed: a double click doesn't stop what it started.
    property double startedAt: 0
    // What gets focus back when it closes, and whether it was opened from the keyboard
    // (then the first control shows its focus ring at once).
    property Item opener: null
    property bool keys: false
    // Opens it; with a path, set to fix that video. source: the drive open in Salvor;
    // from: what to give focus back to (default: what has it now).
    function show(path, source, from, keyboard) {
        dialog.source = source || ""
        opener = from || (parent ? parent.Window.activeFocusItem : null)
        keys = keyboard === true
        if (path && path.length > 0 && running === null)
            chooseVideo(path)
        open()
    }
    // The file dialogs' lists of the videos it fixes (Linux's dialogs tell case apart); a
    // working video is offered in the video's own format.
    readonly property string mp4Patterns: "*.mp4 *.mov *.m4v *.m4a *.3gp *.3g2 *.MP4 *.MOV *.M4V *.M4A *.3GP *.3G2"
    readonly property string mkvPatterns: "*.mkv *.webm *.mka *.mk3d *.MKV *.WEBM *.MKA *.MK3D"
    readonly property string videoFilter: qsTr("Videos: MKV, WebM, MP4, MOV") + " (" + mkvPatterns + " " + mp4Patterns + ")"
    readonly property string referenceFilter: video.length === 0 ? videoFilter
        : F.looksLikeMp4(video) ? qsTr("Phone and camera videos: MP4, MOV") + " (" + mp4Patterns + ")"
        : qsTr("MKV and WebM videos") + " (" + mkvPatterns + ")"
    // Why the working video chosen can't be: it's the video itself.
    property string referenceProblem: ""
    // Whether the result's callout is the short one, for the place to choose a working
    // video open above it: as it was when Fix was pressed, so opening or closing that
    // place later doesn't change the callout (and have it read out again).
    property bool shortCallout: false
    // Whether the working video's place was opened for an MP4 (it closes again for an MKV).
    property bool openedForMp4: false
    function chooseVideo(path) {
        video = path
        jobId = 0
        kept = null
        refused = ""
        referenceProblem = ""
        // An MP4 or MOV cut short needs a working video: the place to choose one is shown.
        if (F.looksLikeMp4(path)) {
            if (!referenceOpen && visible)
                statusText.tell(qsTr("A working video may be needed: the place to choose one is open below."))
            referenceOpen = true
            openedForMp4 = true
        } else if (openedForMp4 && reference.length === 0) {
            referenceOpen = false
            openedForMp4 = false
        }
    }
    function run() {
        refused = ""
        kept = null
        shortCallout = referenceOpen
        startedAt = Date.now()
        jobId = Engine.fixVideo(F.params(video, destination, reference))
    }
    // Runs once the engine is ready (Main's screenshot aid starts it before then).
    property bool runOnReady: false
    function runSoon() {
        if (Engine.state === Engine.Ready)
            run()
        else
            runOnReady = true
    }
    Connections {
        target: Engine
        enabled: dialog.runOnReady
        function onStateChanged() {
            if (Engine.state !== Engine.Ready)
                return
            dialog.runOnReady = false
            dialog.run()
        }
    }

    readonly property string destination: F.destinationFor(video, folder)
    readonly property var job: {
        if (jobId === 0)
            return null
        for (let i = Engine.jobs.length - 1; i >= 0; i--) {
            if (Engine.jobs[i].id === jobId)
                return Engine.jobs[i]
        }
        return null
    }
    readonly property var running: job !== null && job.state !== "finished" ? job : null
    // The job's answer, kept once it has finished: the jobs list changes with every other
    // job's progress, and the list of changes needn't be made again each time.
    property var kept: null
    onJobChanged: if (kept === null && job !== null && job.state === "finished")
        kept = job.finished || {}
    readonly property var done: kept
    readonly property string outcome: F.outcome(done)
    readonly property var progress: running !== null ? (running.progress || {}) : ({})
    readonly property real videoSize: video.length > 0 ? Desktop.fileSize(video) : -1
    readonly property var folderInfo: look >= 0 && destination.length > 0 ? Desktop.folderInfo(destination, source) : ({})
    readonly property string folderProblem: folderInfo.problem || ""
    // The copy is about as large as the video.
    readonly property bool shortOfRoom: folderInfo.exists === true && folderInfo.free !== undefined
        && videoSize > 0 && folderInfo.free < videoSize
    // Its start or index is gone and no working video is chosen (or the one that couldn't
    // be used was removed): fixing it again gives the same.
    readonly property bool wantsReference: (outcome === "needs_reference" || outcome === "other_reference")
        && reference.length === 0
    // Why the working video couldn't be used: "" when it was recorded another way, or
    // "not_whole", "unreadable", "other_format"; "kind" when the frames are of a kind
    // Salvor can't read (then another wouldn't help).
    readonly property string why: (done && done.why) || ""
    // The working video couldn't be used and is still the one chosen: another is needed.
    // One that couldn't be opened may work once its drive is back, so Fix stays.
    readonly property bool wantsOther: outcome === "other_reference" && job !== null && reference.length > 0
        && reference === (job.params.reference || "")
    readonly property bool fixBlocked: wantsOther && why !== "unreadable"
    readonly property bool ready: video.length > 0 && destination.length > 0 && folderProblem.length === 0
        && !wantsReference && !fixBlocked
    readonly property var losses: F.losses(done)
    // Where the running phase began, in the job's seconds, for the time it still needs.
    property string phaseSeen: ""
    property real phaseFrom: 0
    onProgressChanged: {
        if (progress.phase !== undefined && progress.phase !== phaseSeen) {
            phaseSeen = progress.phase
            phaseFrom = progress.elapsed || 0
        }
    }
    readonly property real secondsLeft: running !== null
        ? F.secondsLeft(progress.done, progress.total, (progress.elapsed || 0) - phaseFrom) : -1

    onOutcomeChanged: {
        look++
        if (outcome.length === 0)
            return
        // The result, and the button that goes on from it, brought into view.
        if (outcome === "other_reference")
            referenceOpen = true
        const next = outcome === "fixed" || outcome === "fine" ? resultButton
                   : outcome === "needs_reference" ? (referenceOpen ? referenceButton : chooseReferenceButton)
                   : outcome === "other_reference" ? referenceButton : null
        revealLater(result, next)
    }
    onRefusedChanged: if (refused.length > 0) statusText.say()
    onOpened: {
        look++
        const first = video.length > 0 && goButton.enabled ? goButton : chooseVideoButton
        first.forceActiveFocus(keys ? Qt.TabFocusReason : Qt.OtherFocusReason)
    }
    onClosed: {
        if (opener && opener.visible)
            opener.forceActiveFocus(keys ? Qt.TabFocusReason : Qt.OtherFocusReason)
        opener = null
    }

    // Brings an item inside the body into view: its bottom, then its top if it's taller.
    function reveal(item) {
        if (!item || !item.visible || flick.contentHeight <= flick.height)
            return
        const top = item.mapToItem(body, 0, 0).y
        const bottom = top + item.height
        if (bottom > flick.contentY + flick.height)
            flick.contentY = Math.min(bottom - flick.height, flick.contentHeight - flick.height)
        if (top < flick.contentY)
            flick.contentY = Math.max(0, top)
    }
    // After the layout has placed what just appeared; then focus moves on, if given.
    property var revealItem: null
    property var focusItem: null
    function revealLater(item, next) {
        revealItem = item
        focusItem = next
        revealTimer.restart()
    }
    Timer {
        id: revealTimer
        interval: 30
        onTriggered: {
            dialog.reveal(dialog.revealItem)
            if (dialog.focusItem !== null && dialog.focusItem.visible)
                dialog.focusItem.forceActiveFocus(Qt.TabFocusReason)
        }
    }
    // Whatever gets keyboard focus is scrolled into view (WCAG 2.4.11).
    Connections {
        target: body.Window.window
        function onActiveFocusItemChanged() {
            const item = body.Window.activeFocusItem
            for (let p = item; p !== null; p = p.parent) {
                if (p === body) {
                    dialog.reveal(item)
                    return
                }
            }
        }
    }

    // Whether the answer is about an MP4 or MOV video (its index is at the end).
    readonly property bool mp4: F.isMp4(done)
    function changeText(c) {
        switch (c.what) {
        case "header": return mp4 ? qsTr("Borrowed the description of its tracks from %1.").arg(Desktop.fileName(dialog.job.params.reference || ""))
                                  : qsTr("Borrowed the part that describes the video from %1.").arg(Desktop.fileName(dialog.job.params.reference || ""))
        case "duration": return c.from > 0 ? qsTr("Corrected its length from %1 to %2.").arg(F.playTime(c.from)).arg(F.playTime(c.to))
                                           : qsTr("Added its length, %1.").arg(F.playTime(c.to))
        case "index": return mp4 ? qsTr("Rebuilt its index of where each frame is, so it plays and can be skipped through.")
                                 : qsTr("Added an index, so players can skip through it.")
        case "sizes": return qsTr("Marked where each part of the video ends.")
        case "start": return qsTr("Its opening seconds were missing or damaged: the copy begins at %1.").arg(F.playTime(c.at))
        case "skip": return c.moment ? qsTr("Damaged at %1: the copy jumps over a moment there.").arg(F.playTime(c.from))
                                     : qsTr("Damaged between %1 and %2: the copy jumps over that part.").arg(F.playTime(c.from)).arg(F.playTime(c.to))
        case "more": return c.count === 1 ? qsTr("One more damaged part was passed over in the same way.")
                                          : qsTr("%1 more damaged parts were passed over in the same way.").arg(c.count)
        case "damaged": {
            const times = c.times.map(F.playTime).join(", ") + (c.more ? "…" : "")
            return c.times.length === 1
                ? qsTr("A few frames at %1 are damaged and may show as a glitch. They're kept, as most of that part plays.").arg(times)
                : qsTr("A few frames at %1 are damaged and may show as glitches. They're kept, as most of those parts play.").arg(times)
        }
        case "cut": return qsTr("The recording stops part-way through: the copy ends at %1, with the last whole frames.").arg(F.playTime(c.at))
        case "left_out": {
            const said = []
            if (c.audio.length > 0)
                said.push(c.aac ? qsTr("Left out the sound: this copy of Salvor can't read AAC sound, the kind most phones record. Salvor from its own download page can.")
                                : qsTr("Left out the sound (%1): Salvor can't read that kind of sound.").arg(c.audio.join(", ")))
            if (c.video.length > 0)
                said.push(qsTr("Left out the picture (%1): Salvor can't read that kind of video.").arg(c.video.join(", ")))
            if (c.subtitles.length > 0)
                said.push(qsTr("Left out the subtitles (%1): Salvor can't read that kind.").arg(c.subtitles.join(", ")))
            if (c.other.length > 0)
                said.push(c.other.length === 1 ? qsTr("Left out a track of extra data that players don't show (%1).").arg(c.other[0])
                                               : qsTr("Left out %1 tracks of extra data that players don't show (%2).").arg(c.other.length).arg(c.other.join(", ")))
            // What is still all there.
            const kinds = F.trackKinds(done)
            const v = kinds.indexOf("video") >= 0, a = kinds.indexOf("audio") >= 0
            const lostV = c.video.length > 0, lostA = c.audio.length > 0
            const rest = v && a && !lostV && !lostA ? qsTr("The picture and sound are all there.")
                       : v && !lostV && (lostA || !a) ? qsTr("The picture is all there.")
                       : a && !lostA && (lostV || !v) ? qsTr("The sound is all there.") : ""
            return said.join(" ") + (rest.length > 0 ? " " + rest : "")
        }
        }
        return ""
    }
    function headline() {
        switch (outcome) {
        case "fixed": return losses.without.indexOf("audio") >= 0 ? qsTr("Fixed copy saved, without its sound")
                           : losses.without.indexOf("video") >= 0 ? qsTr("Fixed copy saved, without its picture")
                           : losses.parts > 0 ? qsTr("Fixed copy saved, with damaged parts left out")
                           : losses.damaged > 0 ? qsTr("Fixed copy saved, with a few damaged frames")
                           : qsTr("Fixed copy saved")
        case "fine": return qsTr("This video is fine as it is")
        case "stopped": return qsTr("Stopped")
        case "needs_reference": return mp4 ? qsTr("This recording was cut off before it finished") : qsTr("The start of this video is missing")
        case "other_reference": return why.length === 0 ? qsTr("The working video doesn't match") : qsTr("The working video can't be used")
        case "failed": return why === "kind" ? qsTr("Salvor can't rebuild this kind of video") : qsTr("Couldn't fix this video")
        }
        return ""
    }
    function summary() {
        const d = done || {}
        switch (outcome) {
        case "fixed": {
            const plays = qsTr("It plays for %1 and can be skipped through.").arg(F.playTime(d.duration))
                + (losses.without.indexOf("audio") >= 0 ? " " + qsTr("Its sound is left out: see below.")
                   : losses.without.indexOf("video") >= 0 ? " " + qsTr("Its picture is left out: see below.") : "")
            const lost = losses.parts > 0 ? " " + qsTr("Damaged parts, %1 in all, are left out: they're listed below.").arg(spanWords(losses.seconds))
                       : losses.damaged > 0 ? " " + qsTr("A few frames are damaged and may show as glitches: they're listed below.")
                       : ""
            return plays + lost + " " + qsTr("The video you chose wasn't changed.")
        }
        case "fine": return qsTr("It plays for %1, says how long it is and has an index for skipping through: there's nothing to fix. If it still won't play, try another video player.").arg(F.playTime(d.duration))
        case "stopped": return qsTr("The fixed copy wasn't kept.")
        // The place to choose a working video is above when it's open: then the callout
        // doesn't say again what that place says.
        case "needs_reference": return mp4
            ? (shortCallout
               ? qsTr("Phones and cameras write a list of where each frame is when recording stops, so a recording cut short has none. Choose a working video above, then fix this one again. One recorded the same day is the best bet.")
               : qsTr("Phones and cameras write a list of where each frame is when recording stops, so a recording cut short has none. A working video made by the same phone, camera or app, with the same settings, lets Salvor rebuild it: choose one, then fix this one again. One recorded the same day is the best bet."))
            : (shortCallout
               ? qsTr("That part says which tracks the video has and how they're stored. Choose a working video above, then fix this one again. One recorded the same day is the best bet.")
               : qsTr("That part says which tracks the video has and how they're stored. A working video made by the same app or camera, with the same settings, can lend its start: choose one, then fix this one again. One recorded the same day is the best bet."))
        case "other_reference": {
            const name = Desktop.fileName(dialog.job !== null ? dialog.job.params.reference || "" : "")
            if (why === "not_whole")
                return mp4 ? qsTr("“%1” is damaged or cut short itself, so it has no list of frames to lend. Choose a video from the same phone or camera that plays all the way through.").arg(name)
                           : qsTr("“%1” is missing its start too, so it has none to lend. Choose a video from the same app or camera that plays from the beginning.").arg(name)
            if (why === "unreadable")
                return qsTr("Salvor couldn't open “%1”. The drive it's on may have been unplugged. Choose another, or plug the drive back in and fix this one again.").arg(name)
            if (why === "other_format")
                return mp4 ? qsTr("“%1” isn't an MP4 or MOV video. Choose a video from the same phone or camera.").arg(name)
                           : qsTr("“%1” isn't an MKV or WebM video. Choose one from the same app or camera.").arg(name)
            return mp4
                ? qsTr("“%1” wasn't recorded the same way, so Salvor can't borrow from it. Choose another video from the same phone or camera with the same settings: the same camera (front or back), quality and frame rate. One recorded the same day is the best bet.").arg(name)
                : qsTr("“%1” wasn't recorded the same way, so Salvor can't borrow from it. Choose another video from the same app or camera, recorded with the same settings. One recorded the same day is the best bet.").arg(name)
        }
        case "failed": {
            if (why === "kind") {
                const whose = Desktop.fileName(dialog.job === null ? "" : d.of === "reference" ? dialog.job.params.reference || "" : dialog.job.params.file || "")
                const what = qsTr("“%1” holds video or sound Salvor can't read (%2). Salvor reads what most phones and cameras record: H.264 or HEVC video, with AAC or PCM sound.").arg(whose).arg(d.kinds || "")
                return d.of === "reference"
                    ? what + " " + qsTr("A working video from the same phone or camera with the same settings would be the same kind, so choosing another won't help.")
                    : what
            }
            return d.message || qsTr("Salvor's log (Log, in the status bar) has the details.")
        }
        }
        return ""
    }
    // Seconds as words: "about 2 seconds", "about 3 minutes".
    function spanWords(seconds) {
        const s = Math.round(seconds)
        if (s < 1)
            return qsTr("under a second")
        if (s === 1)
            return qsTr("about a second")
        if (s < 90)
            return qsTr("about %1 seconds").arg(s)
        return qsTr("about %1 minutes").arg(Math.round(s / 60))
    }
    function kindWord(kind) {
        return kind === "video" ? qsTr("video") : kind === "audio" ? qsTr("sound") : kind === "subtitles" ? qsTr("subtitles") : qsTr("other")
    }
    // For people who know the format: each track's codec (with its frames, in an MP4),
    // the Clusters and index points (in an MKV) or key frames, and what was cut off the end.
    function expertText() {
        const d = done || {}
        const bits = (d.tracks || []).map(t => kindWord(t.type) + " " + t.codec
                                         + (mp4 && t.blocks !== undefined ? " " + qsTr("(%1 frames)").arg(Number(t.blocks).toLocaleString(Qt.locale(), "f", 0)) : ""))
        const count = n => Number(n || 0).toLocaleString(Qt.locale(), "f", 0)
        if (d.clusters !== undefined)
            bits.push(qsTr("%1 clusters").arg(count(d.clusters)))
        if (mp4) {
            if (d.index > 0)
                bits.push(qsTr("%1 key frames").arg(count(d.index)))
        } else {
            bits.push(qsTr("%1 index points").arg(count(d.index)))
        }
        if (d.cut && d.cut.bytes > 0)
            bits.push(qsTr("%1 cut off the end").arg(Theme.bytes(d.cut.bytes)))
        return bits.join(" · ")
    }
    // Why Fix can't be pressed yet.
    function notReady() {
        if (video.length === 0)
            return qsTr("Choose a video first.")
        if (wantsReference)
            return qsTr("Choose a working video first.")
        if (fixBlocked)
            return qsTr("Choose another working video first.")
        if (folderProblem.length > 0)
            return qsTr("Choose another folder to save the copy in.")
        return ""
    }
    // Ignores a press a moment after Fix (a double click), and one while it's stopping.
    function stop() {
        if (running === null || running.state === "stopping" || Date.now() - startedAt < 500)
            return
        Engine.stopJob(running.id)
    }

    modal: true
    focus: true
    anchors.centerIn: Overlay.overlay
    width: Math.min(760, (parent ? parent.width : 800) - 80)
    height: Math.min(implicitHeight, (parent ? parent.height : 760) - 60)
    padding: 0
    closePolicy: Popup.CloseOnEscape
    Overlay.modal: Rectangle { color: Theme.scrim }
    background: Rectangle {
        radius: 6
        color: Theme.surface
        border.width: 1
        border.color: Theme.frameLine
    }
    implicitHeight: header.implicitHeight + 36 + body.implicitHeight + 22

    Connections {
        target: Engine
        function onJobRefused(path, message, kind) {
            if (kind === "fix-video")
                dialog.refused = message
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0
        // The title and Close stay put while the rest scrolls.
        RowLayout {
            id: header
            Layout.fillWidth: true
            Layout.topMargin: 22
            Layout.leftMargin: 22
            Layout.rightMargin: 22
            Layout.bottomMargin: 14
            spacing: 10
            Text {
                text: qsTr("Fix a video file")
                font.family: Theme.sans
                font.pixelSize: 18
                font.weight: Font.DemiBold
                color: Theme.text
                Accessible.role: Accessible.Heading
            }
            Tag { text: qsTr("MKV · WebM · MP4 · MOV") }
            Item { Layout.fillWidth: true }
            SButton {
                id: closeButton
                kind: "quiet"
                text: qsTr("Close")
                onClicked: dialog.close()
            }
        }
        Flickable {
            id: flick
            Layout.fillWidth: true
            Layout.fillHeight: true
            contentHeight: body.implicitHeight + 22
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            // Always shown when there's more than fits, so it's plain there's more below.
            ScrollBar.vertical: ScrollBar {
                policy: flick.contentHeight > flick.height ? ScrollBar.AlwaysOn : ScrollBar.AlwaysOff
                topPadding: 2
                bottomPadding: 6
                rightPadding: 2
            }
            // Keys no control takes scroll the dialog: arrows a line, Page Up/Down a screen.
            function scrollBy(dy) {
                contentY = Math.max(0, Math.min(contentHeight - height, contentY + dy))
            }
            Keys.onPressed: event => {
                if (contentHeight <= height)
                    return
                const step = event.key === Qt.Key_Down ? 40 : event.key === Qt.Key_Up ? -40
                           : event.key === Qt.Key_PageDown ? height - 40 : event.key === Qt.Key_PageUp ? -(height - 40) : 0
                if (step !== 0) {
                    scrollBy(step)
                    event.accepted = true
                }
            }

            ColumnLayout {
                id: body
                x: 22
                width: flick.width - 44
                spacing: 14

                Text {
                    Layout.fillWidth: true
                    text: qsTr("For a video that won't play, doesn't show how long it is, or can't be skipped through: a recording cut short by a crash, a flat battery or a full card, one made in a browser, or one Salvor recovered. Salvor saves a fixed copy and leaves the video as it is.")
                    font.family: Theme.sans
                    font.pixelSize: 13
                    color: Theme.text2
                    wrapMode: Text.Wrap
                }

                Text {
                    Layout.fillWidth: true
                    Layout.topMargin: -8
                    text: qsTr("A phone or camera video (MP4 or MOV) that was cut short also needs a working video from the same phone or camera. Videos from OBS or a web browser (MKV or WebM) don't.")
                    font.family: Theme.sans
                    font.pixelSize: 13
                    color: Theme.text2
                    wrapMode: Text.Wrap
                }

                // ---- the video ------------------------------------------------------------------
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 6
                    SectionLabel { text: qsTr("Video") }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 10
                        SButton {
                            id: chooseVideoButton
                            text: dialog.video.length > 0 ? qsTr("Choose another…") : qsTr("Choose a video…")
                            Accessible.name: dialog.video.length > 0 ? qsTr("Choose another video…") : text
                            enabled: dialog.running === null
                            onClicked: videoDialog.open()
                        }
                        Text {
                            Layout.fillWidth: true
                            text: dialog.video.length > 0 ? dialog.video : qsTr("Nothing chosen yet")
                            font.family: dialog.video.length > 0 ? Theme.mono : Theme.sans
                            font.pixelSize: 13
                            color: dialog.video.length > 0 ? Theme.text : Theme.text3
                            elide: Text.ElideMiddle
                        }
                        Text {
                            visible: dialog.videoSize >= 0
                            text: Theme.bytes(dialog.videoSize)
                            font.family: Theme.mono
                            font.pixelSize: 12
                            color: Theme.text2
                        }
                    }
                }

                // ---- where the copy goes ---------------------------------------------------------
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 6
                    SectionLabel { text: qsTr("Save the copy in") }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 10
                        Text {
                            Layout.fillWidth: true
                            text: dialog.destination.length > 0 ? dialog.destination : qsTr("The video's folder, once you choose one")
                            font.family: dialog.destination.length > 0 ? Theme.mono : Theme.sans
                            font.pixelSize: 13
                            color: dialog.destination.length > 0 ? Theme.text : Theme.text3
                            elide: Text.ElideMiddle
                        }
                        SButton {
                            kind: "quiet"
                            visible: dialog.folder.length > 0
                            text: qsTr("Use the video's folder")
                            enabled: dialog.running === null
                            onClicked: dialog.folder = ""
                        }
                        SButton {
                            text: qsTr("Change…")
                            Accessible.name: qsTr("Change where the copy is saved…")
                            enabled: dialog.running === null
                            onClicked: folderDialog.open()
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        visible: dialog.destination.length > 0 && dialog.folderInfo.exists !== undefined
                        spacing: 8
                        Led {
                            Layout.alignment: Qt.AlignTop
                            Layout.topMargin: 5
                            color: dialog.folderInfo.problem || dialog.shortOfRoom ? Theme.warn : Theme.ok
                            glow: false
                        }
                        Text {
                            Layout.fillWidth: true
                            text: {
                                const info = dialog.folderInfo
                                if (info.problem)
                                    return info.problem
                                const bits = []
                                if (info.volume)
                                    bits.push(info.volume)
                                if (info.free !== undefined)
                                    bits.push(qsTr("%1 free").arg(Theme.bytes(info.free)))
                                if (dialog.videoSize > 0)
                                    bits.push(qsTr("the copy needs about %1").arg(Theme.bytes(dialog.videoSize)))
                                return bits.join(" · ")
                            }
                            font.family: Theme.sans
                            font.pixelSize: 13
                            color: dialog.folderInfo.problem || dialog.shortOfRoom ? Theme.text : Theme.text2
                            wrapMode: Text.Wrap
                        }
                    }
                    Text {
                        Layout.fillWidth: true
                        // A card or drive that isn't the computer's own, with no drive open in
                        // Salvor to guard: it may still hold deleted files someone wants back.
                        visible: dialog.folder.length === 0 && dialog.source.length === 0 && dialog.folderInfo.ownDrive === false
                                 && dialog.folderProblem.length === 0
                        font.family: Theme.sans
                        font.pixelSize: 13
                        color: Theme.text2
                        wrapMode: Text.Wrap
                        text: qsTr("The copy goes on the drive the video is on. If you also want deleted files back from that drive, save the copy on another one.")
                    }
                    Text {
                        Layout.fillWidth: true
                        visible: dialog.shortOfRoom && dialog.folderProblem.length === 0
                        font.family: Theme.sans
                        font.pixelSize: 13
                        color: Theme.text2
                        wrapMode: Text.Wrap
                        text: qsTr("There may not be room there: the copy can be as large as the video, about %1. If the drive fills up, the copy isn't kept. A folder on a drive with more room is safer.").arg(Theme.bytes(dialog.videoSize))
                    }
                }

                // ---- a working video, for a video without its start -----------------------------
                Disclosure {
                    Layout.fillWidth: true
                    title: qsTr("A working video to borrow from")
                    note: dialog.reference.length > 0 ? Desktop.fileName(dialog.reference)
                        : !dialog.referenceOpen ? qsTr("for a phone or camera video cut short, or one missing its start") : ""
                    open: dialog.referenceOpen
                    onOpenChanged: dialog.referenceOpen = open
                    Text {
                        Layout.fillWidth: true
                        text: dialog.video.length === 0
                              ? qsTr("Some damaged videos need another recording to borrow from: a phone or camera video cut short, or a video missing its start. Choose your video first: Salvor will say if it needs one.")
                              : F.looksLikeMp4(dialog.video)
                              ? qsTr("A working video is another recording from the same phone or camera, made with the same settings: the same camera (front or back), quality and frame rate. Salvor uses it to rebuild this one's list of where each frame is.")
                                + (dialog.outcome.length === 0 ? " " + qsTr("Not sure you need one? Fix the video first: Salvor will say.") : "")
                              : qsTr("A video recovered in pieces, or damaged at its start, has lost the part that says what it holds. A working video made by the same app or camera, with the same settings, can lend its own.")
                        font.family: Theme.sans
                        font.pixelSize: 13
                        color: Theme.text2
                        wrapMode: Text.Wrap
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 10
                        SButton {
                            id: referenceButton
                            // What to do next once it's plain one is needed.
                            kind: dialog.wantsReference || dialog.wantsOther ? "primary" : "default"
                            text: dialog.reference.length > 0 ? qsTr("Choose another…") : qsTr("Choose a working video…")
                            Accessible.name: dialog.reference.length > 0 ? qsTr("Choose another working video…") : text
                            enabled: dialog.running === null
                            onClicked: referenceDialog.open()
                        }
                        Text {
                            Layout.fillWidth: true
                            text: dialog.reference.length > 0 ? dialog.reference : qsTr("None chosen")
                            font.family: dialog.reference.length > 0 ? Theme.mono : Theme.sans
                            font.pixelSize: 13
                            color: dialog.reference.length > 0 ? Theme.text : Theme.text3
                            elide: Text.ElideMiddle
                        }
                        SButton {
                            kind: "quiet"
                            visible: dialog.reference.length > 0
                            text: qsTr("Remove")
                            Accessible.name: qsTr("Remove the working video")
                            enabled: dialog.running === null
                            onClicked: dialog.reference = ""
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        visible: dialog.referenceProblem.length > 0
                        spacing: 8
                        Led {
                            Layout.alignment: Qt.AlignTop
                            Layout.topMargin: 5
                            color: Theme.warn
                            glow: false
                        }
                        Text {
                            Layout.fillWidth: true
                            text: dialog.referenceProblem
                            font.family: Theme.sans
                            font.pixelSize: 13
                            color: Theme.text
                            wrapMode: Text.Wrap
                        }
                    }
                }

                // ---- go ---------------------------------------------------------------------
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 14
                    SButton {
                        id: goButton
                        // Not the next step when another working video is, or none would help.
                        kind: dialog.running === null && dialog.ready && !dialog.wantsOther
                              && !(dialog.outcome === "failed" && dialog.why === "kind")
                              && dialog.outcome !== "fixed" && dialog.outcome !== "fine" ? "primary" : "default"
                        text: dialog.running !== null
                              ? (dialog.running.state === "stopping" ? qsTr("Stopping…") : qsTr("Stop"))
                              : (dialog.outcome === "needs_reference" || dialog.outcome === "other_reference")
                                && dialog.reference.length > 0 ? qsTr("Fix with the working video")
                              : dialog.outcome === "fixed" || dialog.outcome === "fine" ? qsTr("Fix it again")
                              : qsTr("Fix the video")
                        // Stop stays enabled while stopping, so keyboard focus stays on it.
                        enabled: dialog.running !== null || dialog.ready
                        Accessible.description: dialog.running !== null
                            ? (dialog.running.state === "stopping" ? qsTr("Stopping") : qsTr("Stops, and keeps no copy. The video stays as it is."))
                            : enabled ? "" : dialog.notReady()
                        onClicked: dialog.running !== null ? dialog.stop() : dialog.run()
                    }
                    Text {
                        id: statusText
                        Layout.fillWidth: true
                        function say() {
                            Accessible.announce(text)
                        }
                        function tell(words) {
                            Accessible.announce(words)
                        }
                        text: {
                            if (dialog.refused.length > 0)
                                return qsTr("It didn't start: %1").arg(dialog.refused)
                            if (dialog.running === null)
                                return dialog.ready ? "" : dialog.notReady()
                            const p = dialog.progress
                            const percent = p.total > 0 ? Math.floor(p.done / p.total * 100) + "%" : ""
                            const left = dialog.secondsLeft >= 60 ? " · " + qsTr("about %1 min left").arg(Math.ceil(dialog.secondsLeft / 60)) : ""
                            if (p.phase === "writing")
                                return qsTr("Saving the fixed copy… %1").arg(percent) + left
                            return p.phase === "checking" ? qsTr("Checking the video… %1").arg(percent) + left : qsTr("Starting…")
                        }
                        font.family: Theme.sans
                        font.pixelSize: 13
                        color: dialog.refused.length > 0 ? Theme.dangerText : Theme.text2
                        wrapMode: Text.Wrap
                    }
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    visible: dialog.running !== null
                    spacing: 6
                    ProgressBar {
                        id: bar
                        Layout.fillWidth: true
                        from: 0
                        to: 1
                        value: dialog.progress.total > 0 ? dialog.progress.done / dialog.progress.total : 0
                        Accessible.name: dialog.progress.phase === "writing" ? qsTr("Saving the fixed copy") : qsTr("Checking the video")
                        background: Rectangle {
                            implicitHeight: 8
                            radius: 2
                            color: Theme.hover
                            border.width: 1
                            border.color: Theme.line
                        }
                        contentItem: Item {
                            implicitHeight: 8
                            Rectangle {
                                width: bar.visualPosition * parent.width
                                height: parent.height
                                radius: 2
                                color: Theme.accent
                            }
                        }
                    }
                    Text {
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                        font.family: Theme.sans
                        text: qsTr("You can close this window: fixing goes on, and Salvor says when it's done.")
                        font.pixelSize: 12
                        color: Theme.text3
                    }
                }

                // ---- what came of it --------------------------------------------------------
                Callout {
                    id: result
                    Layout.fillWidth: true
                    visible: dialog.outcome.length > 0
                    announced: true
                    tone: F.tone(dialog.done)
                    title: dialog.headline()
                    text: dialog.summary()
                    detail: dialog.outcome === "fixed" ? dialog.done.name || "" : ""
                    SButton {
                        id: resultButton
                        visible: dialog.outcome === "fixed" || dialog.outcome === "fine"
                        text: qsTr("Play")
                        Accessible.name: dialog.outcome === "fixed" ? qsTr("Play the fixed copy") : qsTr("Play the video")
                        onClicked: Desktop.openFile(dialog.outcome === "fixed" ? dialog.done.path : dialog.job.params.file)
                    }
                    SButton {
                        visible: dialog.outcome === "fixed"
                        text: qsTr("Open its folder")
                        onClicked: Desktop.openFolder(Desktop.parentFolder(dialog.done.path))
                    }
                    SButton {
                        id: chooseReferenceButton
                        // The working video's own place above has the button when it's open.
                        visible: dialog.wantsReference && !dialog.referenceOpen
                        kind: "primary"
                        text: qsTr("Choose a working video…")
                        onClicked: referenceDialog.open()
                    }
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    visible: changeList.count > 0
                    spacing: 6
                    Text {
                        text: qsTr("What Salvor did:")
                        font.family: Theme.sans
                        font.pixelSize: 13
                        font.weight: Font.Medium
                        color: Theme.text
                    }
                    Repeater {
                        id: changeList
                        model: F.changes(dialog.done)
                        delegate: RowLayout {
                            id: change
                            required property var modelData
                            Layout.fillWidth: true
                            spacing: 8
                            Rectangle {
                                Layout.alignment: Qt.AlignTop
                                Layout.topMargin: 8
                                implicitWidth: 4
                                implicitHeight: 4
                                radius: 2
                                color: change.modelData.what === "skip" || change.modelData.what === "start"
                                       || change.modelData.what === "damaged" || change.modelData.what === "cut" || change.modelData.what === "more"
                                       || (change.modelData.what === "left_out" && change.modelData.lost)
                                       ? Theme.warn : Theme.text3
                            }
                            Text {
                                Layout.fillWidth: true
                                text: dialog.changeText(change.modelData)
                                font.family: Theme.sans
                                font.pixelSize: 13
                                color: Theme.text2
                                wrapMode: Text.Wrap
                            }
                        }
                    }
                    Text {
                        Layout.fillWidth: true
                        Layout.topMargin: 4
                        text: dialog.expertText()
                        font.family: Theme.mono
                        font.pixelSize: 12
                        color: Theme.text3
                        wrapMode: Text.Wrap
                    }
                }
            }
        }
    }

    FileDialog {
        id: videoDialog
        title: qsTr("Choose a video to fix")
        nameFilters: [dialog.videoFilter, qsTr("All files (*)")]
        onAccepted: dialog.chooseVideo(Desktop.localPath(selectedFile))
    }
    FileDialog {
        id: referenceDialog
        title: qsTr("Choose a working video from the same phone, camera or app")
        nameFilters: [dialog.referenceFilter, qsTr("All files (*)")]
        onAccepted: {
            const path = Desktop.localPath(selectedFile)
            if (path === dialog.video) {
                dialog.referenceProblem = F.looksLikeMp4(dialog.video)
                    ? qsTr("That's the video you're fixing. Choose another recording from the same phone or camera.")
                    : qsTr("That's the video you're fixing. Choose another recording from the same app or camera.")
                statusText.tell(dialog.referenceProblem)
                return
            }
            dialog.referenceProblem = ""
            dialog.reference = path
            dialog.referenceOpen = true
            // The button that opened this goes once one is chosen: Fix takes focus.
            dialog.revealLater(goButton, goButton)
        }
    }
    FolderDialog {
        id: folderDialog
        title: qsTr("Choose where to save the fixed copy")
        onAccepted: dialog.folder = Desktop.localPath(selectedFolder)
    }
}
