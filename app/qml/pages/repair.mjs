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
