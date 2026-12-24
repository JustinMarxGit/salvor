// Create image: the rules the tab follows, apart from its look so they can be tested
// (tests/app/tst_imagerules.cpp).

// The file name offered for an image: what it's of, and the day, e.g.
// "SanDisk 64 GB 2026-12-24.img" or "sdb1 2026-12-24.img". An image file's own
// extension is dropped, and characters Windows refuses in a name become "-".
export function fileName(name, date) {
    const two = n => String(n).padStart(2, "0")
    const day = date.getFullYear() + "-" + two(date.getMonth() + 1) + "-" + two(date.getDate())
    const clean = String(name || "").replace(/\.(img|dd|raw|bin|iso|e01|vhd|vhdx)$/i, "")
        .replace(/[\\/:*?"<>|\u0000-\u001f]+/g, "-").replace(/\s+/g, " ").trim().slice(0, 60).replace(/[ .]+$/, "")
    return (clean.length > 0 ? clean + " " : "drive ") + day + ".img"
}

// The nth name to try, when the first is taken by a finished image: "card 2026-12-24.img",
// then "card 2026-12-24 (2).img" and on.
export function numbered(name, n) {
    return n > 1 ? String(name).replace(/(\.[^.\/\\]*)?$/, ext => " (" + n + ")" + ext) : name
}

// What a file already at the chosen place means for an image of total bytes: "new"
// (none there), "empty" (written from the start), "carry" (shorter: a stopped image to
// carry on, which the engine checks really is this one), "done" (as large already:
// nothing left to copy).
export function fileState(size, total) {
    if (size === undefined || size === null || size < 0)
        return "new"
    if (size === 0)
        return "empty"
    if (size >= total)
        return "done"
    return "carry"
}

// Bytes a second, from the first progress seen and the latest ({done, elapsed}); 0
// until there are a few seconds to go on. Measured from the first sample, so bytes a
// carried-on image already had don't count as copied.
export function speed(first, now) {
    if (!first || !now)
        return 0
    const seconds = now.elapsed - first.elapsed
    if (seconds < 3)
        return 0
    return Math.max(0, (now.done - first.done) / seconds)
}

// Seconds left at that speed, or -1 when it can't be said yet.
export function secondsLeft(bytesPerSecond, done, total) {
    if (!(bytesPerSecond > 0) || !(total > 0))
        return -1
    return Math.ceil(Math.max(0, total - done) / bytesPerSecond)
}

// ---- images begun, remembered between sessions (AppSettings.imagesBegun) ----------------
// A part-made image is carried on only into a file Salvor recorded for that drive and that
// part of it, or one the user picks: a file that merely has a likely name may be another
// card's, read through the same reader on the same day.

// Which drive, as the records know it: an image file by its path, a drive by its serial
// number and size (its path changes from one plug-in to the next).
export function driveKey(source) {
    if (!source)
        return ""
    if (source.image)
        return "image:" + source.path
    if (source.serial)
        return "drive:" + source.serial + ":" + source.size
    return "path:" + source.path + ":" + source.size
}

// What's copied, as the records know it: "drive", or the partition's "start:size".
export function scopeOf(partition) {
    return partition ? partition.start + ":" + partition.size : "drive"
}

// The record for that drive and part, or null. Records are {drive, scope, file, total}.
export function begunFor(list, drive, scope) {
    for (const r of list || []) {
        if (r && r.drive === drive && r.scope === scope)
            return r
    }
    return null
}

// The list with that record in it, replacing one for the same drive and part, newest
// first and at most 20.
export function remember(list, record) {
    return [record].concat(forget(list, record.drive, record.scope)).slice(0, 20)
}

export function forget(list, drive, scope) {
    return (list || []).filter(r => r && !(r.drive === drive && r.scope === scope))
}

// Whether a FAT drive (largest file 4 GiB less a byte) can't hold an image of total bytes.
export function overFatLimit(fs, total) {
    return /^(vfat|msdos|fat|fat12|fat16|fat32)$/i.test(String(fs || "")) && total > 4294967295
}
