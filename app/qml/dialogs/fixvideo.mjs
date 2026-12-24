// SPDX-License-Identifier: GPL-3.0-or-later
// Fix a video file's rules (FixVideoDialog.qml): what fix_video's answer comes to. The
// words are the dialog's; this says which ones. Tested in tests/app/tst_fixvideo.cpp.

// A moment in a recording, as players show it: 0:07, 59:57, 1:02:03 (as Theme.playTime).
export function playTime(seconds) {
    const s = Math.max(0, Math.floor(seconds))
    const h = Math.floor(s / 3600)
    const m = Math.floor(s / 60) % 60
    const rest = String(s % 60).padStart(2, "0")
    return h > 0 ? h + ":" + String(m).padStart(2, "0") + ":" + rest : m + ":" + rest
}

// Whether a file's name says it's an MP4 or MOV video (or M4A sound): one cut short needs a
// working video.
export function looksLikeMp4(path) {
    return /\.(mp4|m4v|m4a|mov|3gp|3g2)$/i.test(path || "")
}

// Whether fix_video's answer is about an MP4 or MOV video (by the format it found).
export function isMp4(f) {
    return ["mp4", "mov", "m4v", "m4a", "3gp", "3g2"].indexOf((f && f.format) || "") >= 0
}

// What came of it, f being fix_video's job_finished: "fixed", "fine" (nothing needed
// fixing), "stopped", "needs_reference" (an MKV's start or an MP4's index is gone: a
// working video can lend it), "other_reference" (the working video was recorded another
// way: another is needed), "failed", or "" before it has run.
export function outcome(f) {
    if (!f || !f.result)
        return ""
    if (f.result === "completed")
        return f.fine ? "fine" : "fixed"
    if (f.result === "stopped")
        return "stopped"
    return f.needs === "reference" ? "needs_reference" : f.needs === "other_reference" ? "other_reference" : "failed"
}

// "ok" when the copy plays as the video should; "warn" when parts, its picture or its
// sound are lost or damaged, or it didn't work; "info" when it was stopped.
export function tone(f) {
    const o = outcome(f)
    if (o === "fine")
        return "ok"
    if (o === "fixed") {
        const changes = f.changes || []
        return changes.indexOf("skipped") >= 0 || changes.indexOf("damaged") >= 0
               || losses(f).without.length > 0 ? "warn" : "ok"
    }
    return o === "stopped" ? "info" : "warn"
}

// What was done, in the order the dialog says it, one item each:
//   {what: "header"}                     its start borrowed from the working video
//   {what: "duration", from, to}         its length added (from 0) or corrected
//   {what: "index"} / {what: "sizes"}
//   {what: "start", at}                  its start was missing or damaged: it begins at
//   {what: "skip", from, to, moment}     a damaged part passed over (at most five);
//                                        moment when it's under a second on the clock
//   {what: "more", count}                and this many more
//   {what: "damaged", times, more}       frames kept that don't match their checksum
//   {what: "cut", at}                    it ends part-way: the copy ends at
//   {what: "left_out", video, audio,     tracks it couldn't read, by kind, each a list of
//    subtitles, other, aac, lost}        codecs (an MP4's timecode is other); aac: AAC
//                                        sound, as the build can't read it; lost: video
//                                        or sound among them
export function changes(f) {
    if (outcome(f) !== "fixed")
        return []
    const out = []
    const said = f.changes || []
    if (said.indexOf("header") >= 0)
        out.push({ what: "header" })
    if (said.indexOf("duration") >= 0)
        out.push({ what: "duration", from: f.duration_before > 0 ? f.duration_before : 0, to: f.duration })
    if (said.indexOf("index") >= 0)
        out.push({ what: "index" })
    if (said.indexOf("sizes") >= 0)
        out.push({ what: "sizes" })
    const skipped = f.skipped || []
    for (let i = 0; i < skipped.length && i < 5; i++) {
        const s = skipped[i]
        out.push(s.from === null || s.from === undefined ? { what: "start", at: s.to }
                                                         : { what: "skip", from: s.from, to: s.to,
                                                             moment: Math.floor(s.from) === Math.floor(s.to) })
    }
    if (skipped.length > 5)
        out.push({ what: "more", count: skipped.length - 5 })
    const damaged = f.damaged || []
    if (damaged.length > 0)
        out.push({ what: "damaged", times: damaged.slice(0, 6), more: damaged.length > 6 })
    if (said.indexOf("cut") >= 0)
        out.push({ what: "cut", at: f.cut ? f.cut.after : f.duration })
    const left = f.left_out || []
    if (left.length > 0) {
        const codecs = kind => left.filter(t => t.type === kind).map(t => t.codec)
        out.push({ what: "left_out", video: codecs("video"), audio: codecs("audio"), subtitles: codecs("subtitles"),
                   other: left.filter(t => ["video", "audio", "subtitles"].indexOf(t.type) < 0).map(t => t.codec),
                   aac: left.some(t => t.why === "aac"),
                   lost: left.some(t => t.type === "video" || t.type === "audio") })
    }
    return out
}

// What the copy lacks or may show: parts left out (gaps jumped over, a missing start
// counted as one), the seconds they came to, Clusters kept with damage, and what it's
// without: "video" or "audio" when no track of that kind is left in it (an MP4's sound
// it can't read, say).
export function losses(f) {
    const out = { parts: 0, seconds: 0, damaged: 0, without: [] }
    if (outcome(f) !== "fixed")
        return out
    const kept = f.tracks || []
    for (const kind of ["video", "audio"]) {
        if ((f.left_out || []).some(t => t.type === kind) && !kept.some(t => t.type === kind))
            out.without.push(kind)
    }
    for (const s of f.skipped || []) {
        out.parts++
        out.seconds += Math.max(0, s.to - (s.from === null || s.from === undefined ? 0 : s.from))
    }
    out.damaged = (f.damaged || []).length
    return out
}

// Seconds a phase still needs, from how far it has come in the time it has run; -1 until
// it has run long enough (5 s) to tell.
export function secondsLeft(done, total, seconds) {
    if (!(total > 0) || !(done > 0) || !(seconds >= 5) || done >= total)
        return -1
    return seconds * (total - done) / done
}

// The kinds of track it has, each once, in its order: ["video", "audio"].
export function trackKinds(f) {
    const kinds = []
    for (const t of (f && f.tracks) || []) {
        if ((t.type === "video" || t.type === "audio" || t.type === "subtitles") && kinds.indexOf(t.type) < 0)
            kinds.push(t.type)
    }
    return kinds
}

// The folder the copy goes in: the one chosen, or the video's own.
export function destinationFor(video, chosen) {
    if (chosen && chosen.length > 0)
        return chosen
    const cut = Math.max((video || "").lastIndexOf("/"), (video || "").lastIndexOf("\\"))
    return cut > 0 ? video.slice(0, cut) : cut === 0 ? video.slice(0, 1) : ""
}

// The params for fix_video: a working video chosen is always sent (it's shown, and
// Remove takes it away).
export function params(video, destination, reference) {
    const p = { file: video, destination: destination }
    if (reference && reference.length > 0)
        p.reference = reference
    return p
}
