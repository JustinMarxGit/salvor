// SPDX-License-Identifier: GPL-3.0-or-later
// The Partitions tab's rules: what writing its list would change on the drive, where
// each partition came from, which ones overlap, TestDisk's status keys, and the bytes a
// write changes. Kept apart from the page so tests can check them
// (tests/app/tst_partitionlist.cpp); the words people read stay in the page, for
// translation.

// A partition's place: its first and last sector.
export function placeKey(p) {
    return p.start + ":" + p.end
}

// The type it'll be written with: one chosen by hand, else its own.
export function typeOf(p) {
    return p.set_type !== undefined && p.set_type !== null ? p.set_type : p.type_code
}

function sameType(a, b) {
    if (typeof a === "string" && typeof b === "string")
        return a.toUpperCase() === b.toUpperCase()
    return a === b
}

// What's written: every partition but the deleted ones.
export function written(list) {
    return list.filter(p => p.status !== "deleted")
}

// What writing the list would change, against the table on the drive (check_partitions
// of the drive, which leaves out the extended partitions TestDisk makes again):
// { added, removed, changed }, partitions from the list (added, changed) or the table
// (removed). Changed: the same place, another status or type.
export function differences(list, table) {
    const inTable = {}
    for (const t of table)
        inTable[placeKey(t)] = t
    const inList = {}
    for (const p of written(list))
        inList[placeKey(p)] = p
    const added = []
    const changed = []
    for (const p of written(list)) {
        const t = inTable[placeKey(p)]
        if (t === undefined)
            added.push(p)
        else if (t.status !== p.status || !sameType(typeOf(t), typeOf(p)))
            changed.push(p)
    }
    const removed = table.filter(t => inList[placeKey(t)] === undefined)
    return { added: added, removed: removed, changed: changed }
}

export function changeCount(list, table) {
    const d = differences(list, table)
    return d.added.length + d.removed.length + d.changed.length
}

// Each partition of the list as the map and the Files tab number them: the table's own
// number when the table has it, else -2, -3, … (-1 is "none chosen"); found is true
// for one the table doesn't have.
export function numbered(list, table) {
    const inTable = {}
    for (const t of table)
        inTable[placeKey(t)] = t
    return list.map((p, i) => {
        const t = inTable[placeKey(p)]
        return Object.assign({}, p, { index: t !== undefined && t.index > 0 ? t.index : -(i + 2), found: t === undefined })
    })
}

// Where a partition came from, for the Found by column: "table" (the table on the drive
// lists it), "backup_boot_sector" (a search found it through its backup boot sector),
// or its origin as the tab noted it: "quick", "deeper", "file" (a backup file) or
// "hand" (added by hand). origins: { placeKey: origin }.
export function foundBy(p, table, origins) {
    if (table.some(t => placeKey(t) === placeKey(p)))
        return "table"
    if (p.backup_boot_sector === true)
        return "backup_boot_sector"
    return origins[placeKey(p)] || "quick"
}

// Origins for a new list: the old ones kept, and origin for every partition that had
// none.
export function noteOrigins(origins, list, origin) {
    const next = Object.assign({}, origins)
    for (const p of list) {
        if (next[placeKey(p)] === undefined)
            next[placeKey(p)] = origin
    }
    return next
}

// The partitions (by position in the list) that partition i overlaps and that will be
// written: why it should stay deleted, or why the list isn't valid.
export function overlaps(list, i) {
    const p = list[i]
    const out = []
    for (let j = 0; j < list.length; j++) {
        const q = list[j]
        if (j !== i && q.status !== "deleted" && p.start <= q.end && q.start <= p.end)
            out.push(j)
    }
    return out
}

// TestDisk's keys on its list of partitions: P primary, * bootable, L logical,
// D deleted; the status, or null when the partition can't have it.
export function keyStatus(p, key) {
    const wanted = { p: "primary", "*": "bootable", l: "logical", d: "deleted" }[String(key).toLowerCase()]
    return wanted !== undefined && (p.statuses || []).indexOf(wanted) >= 0 ? wanted : null
}

// The arrow keys: the next (step 1) or previous (-1) of the statuses it can have.
export function stepStatus(p, step) {
    const statuses = p.statuses || []
    if (statuses.length === 0)
        return p.status
    const at = statuses.indexOf(p.status)
    return statuses[((at < 0 ? 0 : at + step) % statuses.length + statuses.length) % statuses.length]
}

// The list with partition i given a status.
export function withStatus(list, i, status) {
    return list.map((p, j) => j === i ? Object.assign({}, p, { status: status }) : p)
}

// The list with partition i given a type (set_type, as partition_types lists them).
export function withType(list, i, code) {
    return list.map((p, j) => j === i ? Object.assign({}, p, { set_type: code }) : p)
}

// What the engine takes back for each partition: TestDisk's record, its status, and a
// type or filesystem chosen here.
export function sendable(list) {
    return list.map(p => {
        const out = { td: p.td, status: p.status }
        if (p.set_type !== undefined && p.set_type !== null)
            out.set_type = p.set_type
        if (p.set_fs !== undefined && p.set_fs !== null)
            out.set_fs = p.set_fs
        return out
    })
}

// A typed type code as partition_types takes it: a byte (hex, as TestDisk shows them:
// "0c", "0x83") for most tables, a GUID for GPT; null when it isn't one.
export function parseTypeCode(text, gpt) {
    const t = String(text).trim()
    if (gpt) {
        const m = /^\{?([0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12})\}?$/i.exec(t)
        if (m === null || /^[0-]+$/.test(m[1]))
            return null
        return m[1].toUpperCase()
    }
    const m = /^(?:0x)?([0-9a-f]{1,2})$/i.exec(t)
    if (m === null)
        return null
    const code = parseInt(m[1], 16)
    return code > 0 ? code : null
}

// A type code as TestDisk shows it: two hex digits, or the GUID.
export function typeText(code) {
    if (typeof code === "number")
        return (code < 16 ? "0" : "") + code.toString(16).toUpperCase()
    return code === null || code === undefined ? "" : String(code)
}

// ---- the bytes a write changes ------------------------------------------------------------

const alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"

// Base64 (as the engine sends changes) to bytes.
export function decode(text) {
    const clean = String(text).replace(/[^A-Za-z0-9+/]/g, "")
    const out = []
    let bits = 0
    let value = 0
    for (const c of clean) {
        value = (value << 6) | alphabet.indexOf(c)
        bits += 6
        if (bits >= 8) {
            bits -= 8
            out.push((value >> bits) & 0xff)
        }
    }
    return out
}

function hex(b) {
    return (b < 16 ? "0" : "") + b.toString(16).toUpperCase()
}

// The rows of 16 bytes a change alters, as a hex view shows them: { offset (on the
// drive), old, new (16 hex pairs each, "  " past the end), differs (one flag a byte) }.
// At most limit rows; more is true when there were others.
export function changedRows(changes, limit) {
    const rows = []
    let more = false
    for (const c of changes) {
        const before = decode(c.old)
        const after = decode(c.new)
        for (let at = 0; at < after.length; at += 16) {
            const differs = []
            let any = false
            for (let k = at; k < at + 16; k++) {
                const d = k < after.length && before[k] !== after[k]
                differs.push(d)
                any = any || d
            }
            if (!any)
                continue
            if (rows.length >= limit) {
                more = true
                break
            }
            const show = bytes => Array.from({ length: 16 }, (_, k) => at + k < bytes.length ? hex(bytes[at + k]) : "  ")
            rows.push({ offset: c.offset + at, old: show(before), new: show(after), differs: differs })
        }
    }
    return { rows: rows, more: more }
}

// How many sectors the changes cover.
export function sectorCount(changes, sectorSize) {
    const seen = {}
    for (const c of changes) {
        const length = decode(c.new).length
        for (let s = Math.floor(c.offset / sectorSize); s * sectorSize < c.offset + length; s++)
            seen[s] = true
    }
    return Object.keys(seen).length
}
