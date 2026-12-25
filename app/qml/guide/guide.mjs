// SPDX-License-Identifier: GPL-3.0-or-later
// Guided recovery: the choices the step-by-step guide makes for someone who has never
// recovered a file, kept apart from its pages so tests can check them
// (tests/app/tst_guide.cpp). The words people read stay in the pages, for translation.

import { suggestion, heldFix } from "../pages/repair.mjs"

// What happened, in the order the first step lists it.
export const situations = ["deleted", "formatted", "lost-partition", "format-prompt", "failing", "not-sure"]

// The kinds of file someone can ask for, and what finds them: Salvor's categories of
// PhotoRec formats (docs/format-categories.yaml) and single formats by extension.
// PhotoRec's mov finds every file built like a QuickTime movie, iPhone photos (HEIC)
// and M4A audio included, so photos and music search with it too. "everything" is
// PhotoRec's own usual set.
export const kinds = ["photos", "video", "audio", "documents", "everything"]
const finders = {
    photos: { categories: ["photos"], extensions: ["mov"] },
    video: { categories: ["video"], extensions: [] },
    audio: { categories: ["audio"], extensions: ["mov"] },
    documents: { categories: ["documents"], extensions: [] }
}
const kindOrder = ["photos", "video", "audio", "documents"]

// Filesystems whose free space PhotoRec can search on its own.
export const freeFilesystems = ["fat12", "fat16", "fat32", "exfat", "ntfs", "ext2", "ext3", "ext4"]

// The kinds a situation starts with: nobody who isn't sure what happened knows what
// to look for either.
export function startingKinds(situation) {
    return situation === "not-sure" ? ["everything"] : []
}

// Choosing a kind: everything stands alone, and any other kind replaces it.
export function toggleKind(chosen, kind) {
    if (kind === "everything")
        return chosen.indexOf("everything") >= 0 ? [] : ["everything"]
    const rest = chosen.filter(k => k !== "everything")
    return rest.indexOf(kind) >= 0 ? rest.filter(k => k !== kind) : kindOrder.filter(k => k === kind || rest.indexOf(k) >= 0)
}

// The formats to search for, by PhotoRec index: the ones PhotoRec searches for unless
// told otherwise (the others mostly find things that aren't files), in the kinds
// chosen. formats: the engine's list_formats, with each format's categories.
export function formatsFor(formats, chosen) {
    const all = chosen.indexOf("everything") >= 0
    return formats.filter(f => f.default && (all || chosen.some(k => finds(k, f)))).map(f => f.index)
}

function finds(kind, format) {
    const finder = finders[kind]
    if (finder === undefined)
        return false
    const categories = format.categories || []
    return finder.categories.some(c => categories.indexOf(c) >= 0) || finder.extensions.indexOf(format.extension) >= 0
}

// Which kind a found file counts as, from its categories: one that was asked for
// first, then whichever of photos, video, audio and documents it is, else "other".
export function kindOf(categories, chosen) {
    const order = chosen.filter(k => finders[k] !== undefined).concat(kindOrder)
    for (const k of order) {
        if (finders[k].categories.some(c => (categories || []).indexOf(c) >= 0))
            return k
    }
    return "other"
}

// Files found, by kind: { photos, video, audio, documents, other, total }. types: a
// count per type ({ jpg: 12, riff: 3 }); categoriesOf(type) gives a type's categories.
export function countByKind(types, categoriesOf, chosen) {
    const counts = { photos: 0, video: 0, audio: 0, documents: 0, other: 0, total: 0 }
    for (const type of Object.keys(types || {})) {
        const n = Number(types[type]) || 0
        counts[kindOf(categoriesOf(type), chosen)] += n
        counts.total += n
    }
    return counts
}

// The parts of a drive someone can choose: the partitions in its table, without
// extended partitions (they only hold others) and entries marked deleted.
export function usableParts(partitions) {
    return (partitions || []).filter(p => p.status !== "extended" && p.status !== "extended_in_extended"
                                          && p.status !== "deleted")
}

// Whether the guide asks which part of the drive to search. After a lost partition the
// table can't be trusted, so the whole drive is searched; one part leaves no choice.
export function asksForPart(situation, parts) {
    return situation !== "lost-partition" && parts.length > 1
}

// The part chosen until the person chooses another: the whole drive (null) when the
// table can't be trusted or nobody knows what happened, else the only part or the
// biggest, where people's files usually are.
export function suggestedPart(situation, parts) {
    if (situation === "lost-partition" || situation === "not-sure" || parts.length === 0)
        return null
    return parts.reduce((a, b) => (b.size > a.size ? b : a))
}

// A tab that usually does better than the guide's search, once the drive is read:
// {tab, feature (marked there, as search marks it), partIndex (-1 for the whole drive),
// fix (Repair's)}, or null. A lost partition is often found whole (Partitions); "format
// this disk" is Repair's only when the partition's boot sector is damaged and there's a
// fix (boot: its check_boot state, undefined while it's checked); a failing drive is
// best copied once to an image first (Create image), which an image file needn't be.
export function route(situation, source, parts, part, boot) {
    if (!source)
        return null
    if (situation === "lost-partition" || (situation === "format-prompt" && parts.length === 0))
        return { tab: "partitions", feature: "partitions.quick-search", partIndex: -1 }
    if (situation === "format-prompt") {
        const fix = repairFix(boot)
        // An EnCase image (E01) is only read, so a repair can't be written: the guide's
        // own search instead, which writes nothing.
        if (fix === "" || source.ewf === true)
            return null
        const target = part || suggestedPart(situation, parts)
        // the fix TestDisk holds back until it's told the filesystem: Repair asks for it first
        const typeFirst = suggestion(boot) === "" && heldFix(boot) !== "" ? boot.kind : ""
        return { tab: "repair", feature: "repair.boot-sectors", partIndex: target.index, fix: fix, typeFirst: typeFirst }
    }
    if (situation === "failing" && !source.image)
        return { tab: "create-image", feature: "image.create", partIndex: -1 }
    return null
}

// The fix Repair leads with for a damaged boot sector (repair.mjs): "copy_from_backup"
// from a good backup (also when TestDisk first needs the filesystem's type), or
// "rebuild" with none; "" when the boot sector isn't damaged or nothing is offered.
export function repairFix(boot) {
    if (!boot || !boot.kind || boot.boot !== "bad")
        return ""
    const s = suggestion(boot)
    if (s === "copy_from_backup" || s === "rebuild")
        return s
    return heldFix(boot) === "copy_from_backup" ? "copy_from_backup" : ""
}

// How to search the part chosen (null: the whole drive). Deleted files are in the free
// space, so after a delete only that is read where the filesystem says what's free;
// everywhere else all of it is read. wholeAnyway: the person asked for all of it.
export function scope(situation, part, wholeAnyway) {
    const free = situation === "deleted" && !wholeAnyway && part !== null && freeFilesystems.indexOf(part.fs) >= 0
    return {
        partition: part !== null ? { start: part.start, size: part.size } : null,
        space: free ? "free" : "whole",
        filesystem: part !== null && /^ext[234]$/.test(part.fs) ? "ext" : "other"
    }
}

// Whether a search for these kinds also puts videos, photos and documents in pieces back
// together (deep_scan's rebuild): when any of them is wanted. It reads the space a second
// time.
export function rebuilds(chosen) {
    return ["video", "photos", "documents", "everything"].some(k => chosen.indexOf(k) >= 0)
}

// The deep_scan request (docs/protocol.md) for a guided search: PhotoRec's usual
// checks, and nothing kept that fails them. The search lists what it finds in its
// search folder (destination); the person chooses what to save at the end.
export function scanParams(path, situation, part, wholeAnyway, formatIndexes, destination, mapCells, rebuild) {
    const s = scope(situation, part, wholeAnyway)
    const params = {
        path: path,
        partition: s.partition,
        destination: destination,
        save: "list",
        space: s.space,
        filesystem: s.filesystem,
        paranoid: 1,
        keep_corrupted: false,
        lowmem: false,
        formats: formatIndexes,
        map_cells: mapCells
    }
    if (rebuild === true)
        params.rebuild = true
    return params
}

// What a search that didn't find enough can try next, narrowest first: all of the
// partition rather than its free space, then the whole drive, then every kind of file.
export function widerSearches(params, chosen) {
    const tries = []
    if (params.partition !== null && params.space === "free")
        tries.push("whole-part")
    if (params.partition !== null)
        tries.push("whole-drive")
    if (chosen.indexOf("everything") < 0)
        tries.push("everything")
    return tries
}

// The folder each search gets for its list of what it found, so two searches never
// mix: "SanDisk Ultra 2026-12-12 14.05". Plain letters,
// digits and a few marks only: TestDisk opens paths with Windows' older functions, and
// a name mustn't start with a dot (hidden on Linux) or end with one (Windows drops it).
export function runFolderName(driveName, date) {
    const name = String(driveName || "").replace(/[^A-Za-z0-9 ._()-]+/g, " ").replace(/\s+/g, " ")
        .replace(/^[ .]+/, "").slice(0, 40).replace(/[ .]+$/, "")
    const two = n => String(n).padStart(2, "0")
    const stamp = date.getFullYear() + "-" + two(date.getMonth() + 1) + "-" + two(date.getDate())
        + " " + two(date.getHours()) + "." + two(date.getMinutes())
    return name.length > 0 ? name + " " + stamp : stamp
}
