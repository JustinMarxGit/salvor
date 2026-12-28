// SPDX-License-Identifier: GPL-3.0-or-later
// The Repair tab's rules: what to suggest for a boot sector and its backup, the fsck
// command for an ext backup superblock, and a sector as a hex view. Kept apart from the
// page so tests can check them (tests/app/tst_repairrules.cpp); the words people read
// stay in the page, for translation.
import { decode } from "./partitions.mjs"

// The repairs a boot sector screen can offer, in the order the tab lists them.
export const order = ["copy_from_backup", "copy_to_backup", "rebuild", "repair_fat", "repair_mft", "init_root"]

// The repairs offered for a check_boot state, in the tab's order ("dump" and "list" are
// views, not repairs).
export function repairs(state) {
    if (!state || !state.actions)
        return []
    return order.filter(a => state.actions.indexOf(a) >= 0)
}

// The repair to suggest first for a check_boot state, or "" when nothing needs one:
// a damaged copy is put back from the good one; with neither good, the boot sector is
// rebuilt from what the partition holds. Two good copies that differ get no suggestion:
// either can be the right one, and the page says how to tell.
export function suggestion(state) {
    if (!state || !state.kind)
        return ""
    const offered = a => state.actions.indexOf(a) >= 0
    if (state.boot === "bad" && state.backup === "ok" && offered("copy_from_backup"))
        return "copy_from_backup"
    if (state.boot === "ok" && state.backup === "bad" && offered("copy_to_backup"))
        return "copy_to_backup"
    if (state.boot === "bad" && state.backup !== "ok" && offered("rebuild"))
        return "rebuild"
    return ""
}

// The usual fix TestDisk holds back until it knows the filesystem (its Type): a copy
// between a good and a damaged boot sector, not offered while fs_known is false. "" when
// there is none; the page then asks for the Type first.
export function heldFix(state) {
    if (!state || !state.kind || state.fs_known !== false)
        return ""
    const offered = a => state.actions.indexOf(a) >= 0
    if (state.boot === "bad" && state.backup === "ok" && !offered("copy_from_backup"))
        return "copy_from_backup"
    if (state.boot === "ok" && state.backup === "bad" && !offered("copy_to_backup"))
        return "copy_to_backup"
    return ""
}

// How the boot sector stands, in one word for the page: "ok" (every copy good and, with
// two, the same), "differ" (both good, not the same), "backup" (only the backup is bad),
// "bad" (the boot sector itself is bad), "" when TestDisk has no boot sector screen.
export function health(state) {
    if (!state || !state.kind || state.boot === undefined)
        return ""
    if (state.boot === "bad")
        return "bad"
    if (state.backup === "bad")
        return "backup"
    if (state.identical === false && state.backup === "ok")
        return "differ"
    return "ok"
}

// The first backup superblock (not the one at the start), for the fsck command; null
// when there is none.
export function firstBackup(superblocks) {
    for (const sb of superblocks || []) {
        if (sb.superblock > 0)
            return sb
    }
    return null
}

// TestDisk's advice made concrete: fsck.ext4 -p -b 32768 -B 4096 /dev/sdb1. device is
// the partition's device name, or a placeholder for one on an image. flag is -p (repair
// what's safe) or -n (only read, answer no).
export function fsckCommand(fsck, superblock, device, flag = "-p") {
    if (!fsck || !superblock)
        return ""
    return fsck + " " + flag + " -b " + superblock.superblock + " -B " + superblock.blocksize + " " + device
}

function hex(b) {
    return (b < 16 ? "0" : "") + b.toString(16).toUpperCase()
}

// A sector (base64) as rows of 16 bytes: { offset (on the drive), hex (16 pairs), text
// (printable ASCII, "." for the rest) }. At most limit rows; more is true when there
// were others. Rows that are all zeros after the first are folded into one
// { offset, zeros: n } row, as a hex viewer does.
export function dumpRows(bytes64, offset, limit) {
    const bytes = decode(bytes64 || "")
    const rows = []
    let more = false
    let zeros = null
    for (let at = 0; at < bytes.length; at += 16) {
        const chunk = bytes.slice(at, at + 16)
        if (at > 0 && chunk.every(b => b === 0)) {
            if (zeros === null) {
                zeros = { offset: offset + at, zeros: 0 }
                rows.push(zeros)
            }
            zeros.zeros += 1
            continue
        }
        zeros = null
        if (rows.length >= limit) {
            more = true
            break
        }
        rows.push({ offset: offset + at, hex: chunk.map(hex).join(" "),
                    text: chunk.map(b => b >= 32 && b < 127 ? String.fromCharCode(b) : ".").join("") })
    }
    return { rows: rows, more: more }
}

// A sector's two copies: the offsets within the copy (0, 16, 32…) where they differ,
// for marking the rows. Both base64; [] when either is missing.
export function differingRows(a64, b64) {
    if (!a64 || !b64)
        return []
    const a = decode(a64)
    const b = decode(b64)
    const out = []
    for (let at = 0; at < Math.max(a.length, b.length); at += 16) {
        for (let k = at; k < at + 16; k++) {
            if (a[k] !== b[k]) {
                out.push(at)
                break
            }
        }
    }
    return out
}

// ---- Rebuild's Expert settings (stage_repair's numbers) ----------------------------------

// The FAT cluster sizes TestDisk takes, in sectors.
const clusterSizes = [1, 2, 4, 8, 16, 32, 64, 128]

// What a box's text comes to for one of stage_repair's numbers ({ site, found, used, min,
// max }): { value } when it can be used, else { problem }: "number" (not a whole number),
// "range" (outside TestDisk's limits, given as low and high; 0 never works for these
// settings), "cluster" (a FAT cluster size is 1, 2, 4… 128 sectors).
export function settingValue(n, text) {
    const t = String(text).trim()
    if (!/^[0-9]{1,16}$/.test(t))
        return { problem: "number" }
    const value = Number(t)
    const low = Math.max(1, n.min === undefined ? 1 : n.min)
    const high = n.max === undefined ? Number.MAX_SAFE_INTEGER : n.max
    if (value < low || value > high)
        return { problem: "range", low: low, high: high }
    if (n.site === "fat.cluster_size" && clusterSizes.indexOf(value) < 0)
        return { problem: "cluster" }
    return { value: value }
}

// A box's text before it's changed: the value TestDisk used, or "" for one it couldn't
// work out (0), so the box shows it wasn't found rather than a number it won't take.
export function usedText(n) {
    return n.found === 0 && n.used === 0 ? "" : String(n.used)
}

// A box's text: as typed (texts, by site), else usedText.
export function settingText(n, texts) {
    const t = texts ? texts[n.site] : undefined
    return t === undefined ? usedText(n) : t
}

// Whether any box says something other than what TestDisk used.
export function settingsChanged(numbers, texts) {
    return (numbers || []).some(n => settingText(n, texts).trim() !== usedText(n))
}

// The first box whose text can't be used, changed or not (a value used last time can
// be one TestDisk then rejected): { site, problem, low, high }, or null. A box left
// empty for a value TestDisk couldn't work out is no problem: it works it out again.
export function settingsProblem(numbers, texts) {
    for (const n of numbers || []) {
        const text = settingText(n, texts).trim()
        if (text === "" && usedText(n) === "")
            continue
        const v = settingValue(n, text)
        if (v.problem)
            return Object.assign({ site: n.site }, v)
    }
    return null
}

// The numbers to ask for when rebuilding again: each box whose value isn't what TestDisk
// found. A box left alone keeps the value used last, so an earlier choice stays; the
// others are TestDisk's to work out again, as a change can move them (FAT2 follows
// FAT1). Boxes that are empty or can't be used are left out.
export function chosenSettings(numbers, texts) {
    const out = {}
    for (const n of numbers || []) {
        const v = settingValue(n, settingText(n, texts))
        if (v.value !== undefined && v.value !== n.found)
            out[n.site] = v.value
    }
    return out
}

// TestDisk's offer of a new FAT32 root folder, from what it asked (stage_repair's
// asked): { folders (how many it found), answer }, or null when it didn't offer one.
export function newRootOffer(asked) {
    const a = (asked || []).find(q => q.site === "fat.new_root_cluster")
    if (!a)
        return null
    const m = /([0-9]+) first-level/.exec(a.question || "")
    return { folders: m ? Number(m[1]) : 0, answer: a.answer === true }
}

// The answers that make TestDisk build that root folder (both its questions), or none.
export function newRootAnswers(make) {
    return make ? { "fat.new_root_cluster": true, "fat.new_root_cluster.write": true } : {}
}

// ---- Repair the MFT, when TestDisk can't tell which copy is right --------------------------

// Whether a repair_mft left the choice open (stage_repair's job_finished): "both" when it
// could read the files with either copy, "neither" with neither one, null when it took a
// side or there was nothing to do. asks: TestDisk asked which to keep (Expert mode).
export function mftChoice(finished) {
    if (!finished || finished.result !== "completed" || finished.changed)
        return null
    const said = (finished.messages || []).join(" ")
    const copies = said.includes("Both MFT seems ok") ? "both" : said.includes("MFT and MFT mirror are bad") ? "neither" : ""
    if (copies.length === 0)
        return null
    return { copies: copies, asks: (finished.asked || []).some(q => q.site === "ntfs_fix.choose_mirror") }
}

// The answers that keep a copy: "mirror" goes over the MFT, "mft" over the mirror.
export function mftAnswers(keep) {
    return { [keep === "mirror" ? "ntfs_fix.choose_mirror" : "ntfs_fix.choose_mft"]: true }
}

// The copy a prepared repair_mft keeps, "mirror" or "mft", and whether it was chosen
// rather than found by TestDisk.
export function mftKept(asked) {
    const yes = (asked || []).find(q => q.answer && q.site.startsWith("ntfs_fix."))
    if (!yes)
        return null
    return { keep: yes.site === "ntfs_fix.choose_mirror" || yes.site === "ntfs_fix.mft_from_mirror" ? "mirror" : "mft",
             chosen: yes.site.startsWith("ntfs_fix.choose_") }
}
