// SPDX-License-Identifier: GPL-3.0-or-later
// The Disk tools tab's rules: the numbers people type, how Salvor reads a drive
// (EngineClient::chooseDisk keeps it), and sectors as rows of hex. tests/app/
// tst_disktools.cpp runs them in Qt's JavaScript engine, as the app does.

// The sector sizes TestDisk takes (geometry.c, change_sector_size), smallest first.
export const sectorSizes = [256, 512, 1024, 1536, 2048, 4096, 8192]

// A whole number typed in a field: digits, with spaces, commas or dots between groups
// as people write big numbers ("2 048", "2,048"). NaN for anything else, "" included.
export function whole(text) {
    const t = String(text === undefined || text === null ? "" : text).trim()
    if (!/^\d{1,3}([ ,.\u00a0\u202f]\d{3})+$|^\d+$/.test(t))
        return NaN
    const n = Number(t.replace(/[ ,.\u00a0\u202f]/g, ""))
    return Number.isSafeInteger(n) ? n : NaN
}

// The form's choices as the protocol's "disk" param, only what was chosen: fields left
// empty keep what TestDisk works out. form: {cylinders, heads, sectors (text),
// sectorSize (0 for TestDisk's), safe, direct}.
export function options(form) {
    const out = {}
    const geometry = {}
    for (const name of ["cylinders", "heads", "sectors"]) {
        const n = whole(form[name])
        if (n > 0)
            geometry[name] = n
    }
    if (Object.keys(geometry).length > 0)
        out.geometry = geometry
    if (form.sectorSize > 0)
        out.sector_size = form.sectorSize
    if (form.safe)
        out.safe = true
    if (form.direct)
        out.direct = true
    return out
}

// What's wrong with the form, in a sentence; "" when it will do.
export function problem(form) {
    const bad = name => String(form[name] || "").trim().length > 0 && !(whole(form[name]) > 0)
    if (bad("cylinders"))
        return "Cylinders must be a whole number above 0."
    if (bad("heads") || whole(form.heads) > 255)
        return "Heads must be a whole number from 1 to 255."
    if (bad("sectors"))
        return "Sectors must be a whole number above 0."
    if (form.sectorSize > 0 && sectorSizes.indexOf(form.sectorSize) < 0)
        return "TestDisk takes sector sizes of 256, 512, 1024, 1536, 2048, 4096 or 8192 bytes."
    return ""
}

// Two sets of options the same (as chooseDisk keeps them).
export function same(a, b) {
    const norm = o => JSON.stringify(options({
        cylinders: o && o.geometry ? o.geometry.cylinders : "",
        heads: o && o.geometry ? o.geometry.heads : "",
        sectors: o && o.geometry ? o.geometry.sectors : "",
        sectorSize: o && o.sector_size ? o.sector_size : 0,
        safe: !!(o && o.safe),
        direct: !!(o && o.direct)
    }))
    return norm(a) === norm(b)
}

// The form for options already chosen (chosenDisk), fields empty where none.
export function form(chosen) {
    const g = chosen && chosen.geometry ? chosen.geometry : {}
    return {
        cylinders: g.cylinders ? String(g.cylinders) : "",
        heads: g.heads ? String(g.heads) : "",
        sectors: g.sectors ? String(g.sectors) : "",
        sectorSize: chosen && chosen.sector_size ? chosen.sector_size : 0,
        safe: !!(chosen && chosen.safe),
        direct: !!(chosen && chosen.direct)
    }
}

// Bytes from read_sectors' data (base64), decoded here so the rules need no Qt.
const alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"
export function bytes(base64) {
    const text = String(base64 || "").replace(/[^A-Za-z0-9+/]/g, "")
    const out = []
    let bits = 0
    let count = 0
    for (let i = 0; i < text.length; i++) {
        bits = (bits << 6) | alphabet.indexOf(text[i])
        count += 6
        if (count >= 8) {
            count -= 8
            out.push((bits >> count) & 0xff)
        }
    }
    return out
}

// Sectors as TestDisk's Editor shows them: 16 bytes a row, the offset in the sector
// first, then the bytes in hex, then the same as text (dots for what doesn't print).
export function hexRows(data) {
    const rows = []
    const hex = n => (n < 16 ? "0" : "") + n.toString(16)
    for (let at = 0; at < data.length; at += 16) {
        const chunk = data.slice(at, at + 16)
        let pairs = ""
        let text = ""
        for (let i = 0; i < 16; i++) {
            if (i === 8)
                pairs += " "
            pairs += i < chunk.length ? hex(chunk[i]) + " " : "   "
            if (i < chunk.length)
                text += chunk[i] >= 0x20 && chunk[i] < 0x7f ? String.fromCharCode(chunk[i]) : "."
        }
        rows.push(("000" + at.toString(16)).slice(-4) + "  " + pairs + " " + text)
    }
    return rows
}

// A sector number to go to from the viewer's buttons, kept on the drive.
export function step(lba, by, sectors) {
    const next = lba + by
    if (next < 0)
        return 0
    return sectors > 0 && next > sectors - 1 ? sectors - 1 : next
}
