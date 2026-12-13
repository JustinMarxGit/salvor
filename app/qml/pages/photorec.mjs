// SPDX-License-Identifier: GPL-3.0-or-later
// PhotoRec's own files, as the Deep scan tab reads and writes them: photorec.cfg (the
// file types) and photorec.sig (your own signatures). Kept apart from the pages so tests
// can check them (tests/app/tst_photorecfiles.cpp); the words people read stay in the
// pages, for translation, so problems come back as codes.

// ---- photorec.cfg ----------------------------------------------------------------------
// One "ext,enable" or "ext,disable" line per format, in PhotoRec's order, as PhotoRec
// itself saves it (phcfg.c). chosen: { index: true }.
export function cfgText(formats, chosen) {
    return formats.map(f => f.extension + "," + (chosen[f.index] === true ? "enable" : "disable")).join("\n") + "\n"
}

// Formats chosen by photorec.cfg text, starting from PhotoRec's usual ones as PhotoRec
// does. A line names formats by extension. Where several formats share one (fat, sit,
// dump, drw) and the file has a line for each, they're matched in order, so Salvor's own
// files come back as they went out; otherwise a line sets them all, as in PhotoRec,
// the last line winning. Returns { chosen, named }: named is how many lines named a
// format.
export function applyCfg(formats, text) {
    const byExt = {}
    for (const f of formats) {
        if (byExt[f.extension] === undefined)
            byExt[f.extension] = []
        byExt[f.extension].push(f)
    }
    const lines = []
    const seen = {}
    for (const raw of String(text).split(/\r?\n/)) {
        const comma = raw.indexOf(",")
        if (comma <= 0)
            continue
        const ext = raw.slice(0, comma)
        if (byExt[ext] === undefined)
            continue
        seen[ext] = (seen[ext] || 0) + 1
        lines.push({ ext: ext, on: raw.slice(comma + 1).startsWith("enable"), nth: seen[ext] - 1 })
    }
    const chosen = {}
    for (const f of formats) {
        if (f.default)
            chosen[f.index] = true
    }
    for (const line of lines) {
        const list = byExt[line.ext]
        const targets = seen[line.ext] === list.length ? [list[line.nth]] : list
        for (const f of targets) {
            if (line.on)
                chosen[f.index] = true
            else
                delete chosen[f.index]
        }
    }
    return { chosen: chosen, named: lines.length }
}

// ---- photorec.sig ----------------------------------------------------------------------
// Each line: an extension, where the signature starts in the file (bytes, decimal or
// 0x hex), then the bytes: "text" with \n \t \r \b \0 \\ \" escapes, 'c' for one
// character, or 0x and two hex digits a byte; spaces, tabs and commas between them.
// Lines starting with # are notes. This is how PhotoRec reads them (file_sig.c), made
// strict: PhotoRec carries on after a bad token as if a new line began there, so a
// line it would half-read is refused here instead.
export const maxOffset = 65535   // PHOTOREC_MAX_SIG_OFFSET
export const maxSize = 4095      // PHOTOREC_MAX_SIG_SIZE
export const maxText = 65536     // the engine's limit on deep_scan's "signatures"

export function utf8Length(text) {
    let n = 0
    for (const ch of String(text)) {
        const c = ch.codePointAt(0)
        n += c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4
    }
    return n
}

function isHex(c) {
    return c !== undefined && /^[0-9A-Fa-f]$/.test(c)
}

// null when the line is good, otherwise { code, arg }:
//   leading-space, incomplete, bad-extension (arg: it), bad-offset, offset-too-big,
//   bad-quote-char, unclosed-text, odd-hex, bad-token (arg: it), empty, too-long,
//   too-far.
export function checkLine(line) {
    if (/^[ \t]/.test(line))
        return { code: "leading-space" }
    const m = /^([^ \t]+)[ \t]+(.*)$/.exec(line)
    if (m === null)
        return { code: "incomplete" }
    if (!/^[A-Za-z0-9_-]{1,20}$/.test(m[1]))
        return { code: "bad-extension", arg: m[1] }
    const o = /^(0[xX][0-9A-Fa-f]+|[0-9]+)/.exec(m[2])
    if (o === null)
        return { code: "bad-offset" }
    const offset = /^0[xX]/.test(o[1]) ? parseInt(o[1].slice(2), 16) : parseInt(o[1], 10)
    if (offset > maxOffset)
        return { code: "offset-too-big" }
    const rest = m[2].slice(o[1].length)
    let size = 0
    let i = 0
    while (i < rest.length) {
        const c = rest[i]
        if (c === " " || c === "\t" || c === ",") {
            i++
        } else if (c === "'") {
            let j = i + 1
            if (rest[j] === "\\")
                j++
            if (j >= rest.length || rest.charCodeAt(j) >= 0x80 || rest[j + 1] !== "'")
                return { code: "bad-quote-char" }
            size++
            i = j + 2
        } else if (c === "\"") {
            let end = -1
            for (let j = i + 1; j < rest.length; j++) {
                if (rest[j] === "\\") {
                    j++
                } else if (rest[j] === "\"") {
                    end = j
                    break
                }
            }
            if (end < 0)
                return { code: "unclosed-text" }
            size += utf8Length(rest.slice(i + 1, end).replace(/\\(.)/g, "$1"))
            i = end + 1
        } else if (c === "0" && (rest[i + 1] === "x" || rest[i + 1] === "X")) {
            i += 2
            while (isHex(rest[i]) && isHex(rest[i + 1])) {
                size++
                i += 2
            }
            if (isHex(rest[i]))
                return { code: "odd-hex" }
        } else {
            return { code: "bad-token", arg: rest.slice(i).split(/[ \t,]/)[0] }
        }
    }
    if (size === 0)
        return { code: "empty" }
    if (size > maxSize)
        return { code: "too-long" }
    if (offset + size > maxOffset)
        return { code: "too-far" }
    return null
}

// The whole text: { count, problems: [{ line, code, arg }], clean }. clean holds only
// the good lines, without notes, blank lines or trailing spaces: what the engine is
// sent. A problem with line 0 is the text's own (too-much: over maxText).
export function checkSignatures(text) {
    const problems = []
    const good = []
    const lines = String(text).split("\n")
    for (let i = 0; i < lines.length; i++) {
        const line = lines[i].replace(/[\r \t]+$/, "")
        if (line.length === 0 || line.startsWith("#"))
            continue
        const problem = checkLine(line)
        if (problem !== null)
            problems.push({ line: i + 1, code: problem.code, arg: problem.arg || "" })
        else
            good.push(line)
    }
    const clean = good.length > 0 ? good.join("\n") + "\n" : ""
    if (utf8Length(clean) > maxText)
        problems.push({ line: 0, code: "too-much", arg: "" })
    return { count: good.length, problems: problems, clean: clean }
}
