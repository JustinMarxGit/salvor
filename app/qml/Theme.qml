pragma Singleton
// Salvor's look: the approved "bench instrument" design (docs: plan, Design direction).
// Light values are the mockup's; dark keeps the same warm neutrals, darker.
import QtQuick
import Salvor

QtObject {
    // SALVOR_DEV_THEME=light|dark overrides the setting, for screenshots.
    readonly property string devTheme: Desktop.devOption("theme")
    // qmllint disable missing-property
    readonly property bool dark: devTheme.length > 0 ? devTheme === "dark"
        : AppSettings.theme === "dark" || (AppSettings.theme === "system" && Qt.styleHints.colorScheme === Qt.ColorScheme.Dark)
    // qmllint enable missing-property

    // Surfaces
    readonly property color canvas: dark ? "#1B1A18" : "#F3F1EC"
    readonly property color surface: dark ? "#22211E" : "#FAF9F6"
    readonly property color panel: dark ? "#181715" : "#EAE7E0"
    readonly property color field: dark ? "#2A2926" : "#FFFFFF"
    readonly property color hover: dark ? "#2C2B27" : "#ECE9E1"
    readonly property color panelHover: dark ? "#24231F" : "#E0DCD2"
    readonly property color selected: dark ? "#302E29" : "#DDD9CF"
    readonly property color tableHead: dark ? "#25241F" : "#F3F1EC"

    // Ink
    readonly property color text: dark ? "#ECE9E2" : "#1F1E1B"
    readonly property color text2: dark ? "#B8B3A8" : "#57534B"
    // The faintest ink: at least 4.5:1 on field, hover and selected too (WCAG 1.4.3).
    readonly property color text3: dark ? "#9C978C" : "#625D54"

    // Lines
    readonly property color line: dark ? "#37352F" : "#D8D4CA"
    readonly property color lineSoft: dark ? "#2C2A26" : "#ECE9E1"
    // Edges of what you click or type into (fields, buttons, tick boxes, radio circles):
    // at least 3:1 against every background they sit on (WCAG 1.4.11).
    readonly property color inputLine: dark ? "#7C7971" : "#7C7870"
    readonly property color buttonLine: inputLine
    // Edges of boxes that are only drawn, not used: tags, key caps, popup and dialog
    // frames, the map's legend. Hairlines, softer.
    readonly property color boxLine: dark ? "#45423B" : "#CFCAC0"
    readonly property color frameLine: dark ? "#57534B" : "#BDB8AD"
    readonly property color mapLine: dark ? "#0E0D0C" : "#2A2925"
    readonly property color rulerTick: dark ? "#6F6A60" : "#8A857A"

    // Signals: one accent; red only for what writes to a disk.
    readonly property color accent: dark ? "#E2702A" : "#D35A12"
    readonly property color focus: dark ? "#F0874A" : "#A9430B"
    readonly property color ok: dark ? "#45A86A" : "#2F8A4F"
    readonly property color warn: dark ? "#E3A72B" : "#D18F0A"
    readonly property color danger: dark ? "#D2453B" : "#B3261E"
    readonly property color dangerLine: dark ? "#A5322A" : "#8F1E18"
    // Red as text (what's wrong with a field), readable on surface and field in both.
    readonly property color dangerText: dark ? "#EB6B60" : "#B3261E"
    // Green and amber as text: the LED colours are too light for that in light, so these
    // are at least 4.5:1 on a selected row; dark keeps the LEDs'.
    readonly property color okText: dark ? "#45A86A" : "#226B3C"
    readonly property color warnText: dark ? "#E3A72B" : "#7F5600"
    // The accent as text or a thin mark (bytes that change): the accent is too light for
    // that in light and too dark in dark, so these are the focus ring's.
    readonly property color accentText: focus
    // Behind a dialog.
    readonly property color scrim: dark ? "#A0000000" : "#591F1E1B"
    readonly property color idle: "#9A958A"
    readonly property color okWash: dark ? "#1E2B22" : "#EEF5F0"
    readonly property color okWashLine: dark ? "#2F4A37" : "#BFD9C7"
    readonly property color warnWash: dark ? "#2E2614" : "#FBF4E4"
    readonly property color warnWashLine: dark ? "#5A4720" : "#E6CF9C"
    readonly property color infoWash: dark ? "#25241F" : "#F3F1EC"
    readonly property color hatchA: dark ? "#2E2C27" : "#DEDAD0"
    readonly property color hatchB: dark ? "#201F1C" : "#F4F2ED"

    // Type
    readonly property string sans: "IBM Plex Sans"
    readonly property string mono: "IBM Plex Mono"

    // A drive drawn to scale (the partition map, and the guide's strip): its partitions in
    // order, with the free space between them where it's worth drawing.
    function mapSegments(result) {
        if (!result)
            return []
        const size = result.source.size
        const sector = result.source.sector_size
        const parts = result.partitions
            .filter(p => p.status !== "extended" && p.status !== "extended_in_extended" && p.status !== "deleted")
            .slice().sort((a, b) => a.start - b.start)
        // Alignment gaps (usually 1 MiB) aren't worth drawing.
        const minGap = Math.max(16 * 1024 * 1024, size * 0.002)
        const segs = []
        let pos = 0
        for (const p of parts) {
            const start = p.start * sector
            if (start - pos > minGap)
                segs.push({ kind: "free", size: start - pos })
            segs.push({ kind: "part", part: p, size: p.size })
            pos = Math.max(pos, start + p.size)
        }
        if (size - pos > minGap)
            segs.push({ kind: "free", size: size - pos })
        if (segs.length === 0)
            segs.push({ kind: "free", size: size })
        return segs
    }
    // Their widths in total pixels: each at least minimum, so small ones can still be
    // seen, the rest sharing what's left in proportion.
    function mapWidths(segments, total, minimum) {
        const sum = segments.reduce((a, s) => a + s.size, 0) || 1
        let w = segments.map(s => Math.max(minimum, s.size / sum * total))
        const excess = w.reduce((a, x) => a + x, 0) - total
        if (excess > 0) {
            const slack = w.map(x => x > minimum ? x - minimum : 0)
            const slackSum = slack.reduce((a, x) => a + x, 0)
            if (slackSum > 0)
                w = w.map((x, i) => x - excess * slack[i] / slackSum)
        }
        return w
    }

    // One fixed colour per filesystem, the same everywhere.
    function fsColor(fs) {
        switch (fs) {
        case "ntfs": return "#3C6EAE"
        case "fat12": case "fat16": case "fat32": return "#2B8577"
        case "exfat": return "#5B8F3A"
        case "ext2": case "ext3": case "ext4": return "#B9852F"
        case "btrfs": return "#A35D8E"
        case "xfs": return "#7A6BB0"
        case "hfs": case "hfsplus": case "hfsx": case "apfs": return "#6E7781"
        case "refs": return "#2F6F8F"
        case "linuxswap": case "linuxswap2": return "#8C7B6A"
        case "lvm": case "lvm2": case "linuxraid": case "luks": return "#9A6B4F"
        default: return "#8A857A"
        }
    }

    // The sector map (Deep scan): three kinds of file in colour, every other kind grey.
    // Squares of any two kinds can touch, so the colours were checked as a set, every
    // pair, against both surfaces (data-viz palette check: colour-blind separation,
    // normal-vision separation, lightness, chroma). A fourth colour doesn't pass that.
    function kindColor(kind) {
        switch (kind) {
        case "photos": return accent
        case "video": return dark ? "#338CED" : "#257DE0"
        case "documents": return dark ? "#00A888" : "#00B894"
        default: return dark ? "#8F8A80" : "#8A857A"
        }
    }
    // A part of the map that was read and held nothing of the chosen types.
    readonly property color mapEmpty: dark ? "#37352F" : "#DEDAD0"

    // Recovered files by the extension they were saved with. PhotoRec renames some once
    // it knows more (riff becomes wav or avi; a zip may be a docx): what those are, and
    // the category they count in. Every other extension is PhotoRec's own format's.
    readonly property var savedTypes: ({
        wav: [qsTr("WAV audio"), "audio"], avi: [qsTr("AVI video"), "video"], cdr: [qsTr("CorelDRAW drawing"), "design"],
        docx: [qsTr("Word document"), "documents"], xlsx: [qsTr("Excel workbook"), "documents"],
        pptx: [qsTr("PowerPoint presentation"), "documents"], odt: [qsTr("OpenDocument text"), "documents"],
        ods: [qsTr("OpenDocument spreadsheet"), "documents"], odp: [qsTr("OpenDocument presentation"), "documents"],
        odg: [qsTr("OpenDocument drawing"), "design"], epub: [qsTr("EPUB e-book"), "documents"],
        jar: [qsTr("Java archive"), "code"], apk: [qsTr("Android app"), "system"], xpi: [qsTr("Firefox add-on"), "system"],
        kmz: [qsTr("Google Earth file"), "science"], tif: [qsTr("TIFF image"), "photos"],
        heic: [qsTr("HEIC photo"), "photos"], nef: [qsTr("Nikon RAW photo"), "photos"], cr2: [qsTr("Canon RAW photo"), "photos"], arw: [qsTr("Sony RAW photo"), "photos"],
        dng: [qsTr("DNG RAW photo"), "photos"], pef: [qsTr("Pentax RAW photo"), "photos"],
        mp4: [qsTr("MP4 video"), "video"], m4a: [qsTr("MPEG-4 audio"), "audio"], "3gp": [qsTr("3GP video"), "video"],
        "3g2": [qsTr("3G2 video"), "video"],
        // PhotoRec's own name for mov lists every brand it covers ("mov/mp4/3gp/3g2/jp2").
        mov: [qsTr("QuickTime video"), "video"],
        mkv: [qsTr("Matroska video"), "video"], webm: [qsTr("WebM video"), "video"], html: [qsTr("Web page"), "code"],
        xml: [qsTr("XML file"), "code"], json: [qsTr("JSON file"), "code"],
        // PhotoRec's own names for these are long ("Portable/JPEG/Multiple-Image Network Graphics").
        png: [qsTr("PNG picture"), "photos"], mp3: [qsTr("MP3 audio"), "audio"],
        // Ogg files rebuilt from pieces are named by what's in them.
        opus: [qsTr("Opus audio"), "audio"], ogv: [qsTr("Ogg video"), "video"], ogg: [qsTr("Ogg audio"), "audio"],
        // Recordings: PhotoRec's own name for m2ts says Blu-ray only, and HDV and JVC
        // camcorders' have no format of their own (they're found as ts and m2ts).
        m2ts: [qsTr("M2TS video (AVCHD, Blu-ray)"), "video"], m2t: [qsTr("HDV camcorder video"), "video"],
        tod: [qsTr("JVC camcorder video"), "video"],
        // gzip files: PhotoRec names many by what's packed inside them, with no format of
        // their own (file_gz.c), and Salvor names gzip files it rebuilds the same way.
        "tar.gz": [qsTr("Compressed tar archive"), "archives"], tgz: [qsTr("Compressed tar archive"), "archives"],
        "xml.gz": [qsTr("Compressed XML file"), "archives"], "html.gz": [qsTr("Compressed web page"), "code"],
        "sla.gz": [qsTr("Scribus document"), "design"], gnucash: [qsTr("GnuCash accounts"), "databases"],
        kmy: [qsTr("KMyMoney accounts"), "databases"], xoj: [qsTr("Xournal notes"), "documents"],
        als: [qsTr("Ableton Live set"), "audio"], prproj: [qsTr("Premiere Pro project"), "video"],
        rdata: [qsTr("R data file"), "science"], schematic: [qsTr("Minecraft schematic"), "games"],
        bam: [qsTr("BAM sequence alignment"), "science"], bai: [qsTr("BAM index"), "science"],
        csi: [qsTr("CSI index"), "science"], bgz: [qsTr("BGZF compressed file"), "science"],
        // PhotoRec's own name says only "SQLite"
        sqlite: [qsTr("SQLite database"), "databases"],
        // and "Rar archive" for RAR, whose name is written in capitals
        rar: [qsTr("RAR archive"), "archives"]
    })
    function typeFormat(extension) {
        for (const f of Engine.formats) {
            if (f.extension === extension)
                return f
        }
        return null
    }
    // What a recovered file is, by its extension: "WAV audio", "JPG picture". Saved types
    // are keyed in lower case, as the found-files list looks them up.
    function typeName(extension) {
        const saved = savedTypes[String(extension).toLowerCase()]
        if (saved !== undefined)
            return saved[0]
        const format = typeFormat(extension)
        return format !== null ? format.description : ""
    }
    // Its kind on the sector map: photos, video, documents or other.
    function typeKind(extension) {
        const saved = savedTypes[String(extension).toLowerCase()]
        const format = saved === undefined ? typeFormat(extension) : null
        const category = saved !== undefined ? saved[1] : (format !== null && format.categories ? format.categories[0] : "")
        return category === "photos" || category === "video" || category === "documents" ? category : "other"
    }

    // A moment in a recording, as players show it: 0:07, 59:57, 1:02:03.
    function playTime(seconds) {
        const s = Math.max(0, Math.floor(seconds))
        const h = Math.floor(s / 3600)
        const m = Math.floor(s / 60) % 60
        const rest = String(s % 60).padStart(2, "0")
        return h > 0 ? h + ":" + String(m).padStart(2, "0") + ":" + rest : m + ":" + rest
    }

    // How a video, photo, document, picture, sound file, recording, gzip file, database,
    // 7z or RAR archive rebuilt from pieces (deep_scan's rebuild) came together, in a line.
    function rebuiltText(how) {
        if (!how || how.pieces === undefined)
            return ""
        if (how.unchecked !== undefined) {
            // RAR archives: to its end or cut short after the files that check out. A file
            // split over volumes, or locked with a password, can't be checked.
            const none = how.unchecked > 0 && how.unchecked >= how.entries
            // Nothing is said when every file in it checks out (the details say how);
            // only what is in doubt.
            const some = how.to_end
                ? (none ? qsTr("nothing in it could be checked")
                   : how.unchecked > 0 ? qsTr("%n files not checked", "", how.unchecked) : "")
                : none ? qsTr("cut short after %n files, none checked", "", how.entries)
                : how.unchecked > 0
                ? qsTr("%1, %2").arg(qsTr("cut short after %n files", "", how.entries))
                    .arg(qsTr("%n of them not checked", "", how.unchecked))
                : qsTr("cut short after %n files", "", how.entries)
            if (how.pieces <= 1)
                return !how.to_end ? qsTr("Its first piece only, %1").arg(some)
                    : some ? qsTr("Whole, missing from PhotoRec's list, %1").arg(some) : qsTr("Whole, missing from PhotoRec's list")
            return some ? qsTr("Rebuilt from %n pieces, %1", "", how.pieces).arg(some) : qsTr("Rebuilt from %n pieces", "", how.pieces)
        }
        if (how.to_end !== undefined && how.entries_total !== undefined) {
            // 7z archives: every file in one checked against its checksum, or only some
            // (parts that couldn't be found are left blank)
            const some = how.to_end ? ""
                : how.blank > 0 ? qsTr("%1 of %2 files in it check out, the parts not found left blank", "", how.entries_total).arg(how.entries).arg(how.entries_total)
                : qsTr("%1 of %2 files in it check out", "", how.entries_total).arg(how.entries).arg(how.entries_total)
            if (how.pieces <= 1)
                return !how.to_end ? qsTr("Its first piece only, %1").arg(some) : qsTr("Whole, missing from PhotoRec's list")
            return some ? qsTr("Rebuilt from %n pieces, %1", "", how.pieces).arg(some) : qsTr("Rebuilt from %n pieces", "", how.pieces)
        }
        if (how.to_end !== undefined && how.start === undefined) {
            // gzip files: whole ones end with their checksum right; the others are kept up
            // to where the next piece couldn't be found
            if (how.pieces <= 1)
                return how.to_end ? qsTr("Whole, checked against its checksum") : qsTr("Its first piece only, up to where it breaks off")
            return how.to_end ? qsTr("Rebuilt from %n pieces", "", how.pieces)
                : qsTr("Rebuilt from %n pieces, up to where it breaks off", "", how.pieces)
        }
        if (how.to_end !== undefined) {
            // Ogg, FLAC and MP3: past a piece that couldn't be found, Ogg and FLAC play on
            // after a gap; an MP3 stops there, and so does a recording (TS, M2TS)
            const some = how.gaps > 0 ? qsTr("plays to the end with %n gaps", "", how.gaps)
                : how.to_end ? ""
                : how.duration > 0 ? qsTr("plays to %1 of %2").arg(playTime(how.end)).arg(playTime(how.duration))
                : qsTr("plays to %1").arg(playTime(how.end))
            if (how.pieces <= 1)
                return some ? qsTr("Its first piece only, %1").arg(some) : qsTr("Whole, missing from PhotoRec's list")
            return some ? qsTr("Rebuilt from %n pieces, %1", "", how.pieces).arg(some) : qsTr("Rebuilt from %n pieces", "", how.pieces)
        }
        if (how.pages !== undefined) {
            // SQLite databases: pages that couldn't be found are left blank; one whose
            // pages don't all agree may have some from another copy of itself
            const some = how.pages < how.pages_total
                ? qsTr("%1 of %2 pages, the rest left blank", "", how.pages_total).arg(how.pages).arg(how.pages_total)
                : !how.consistent ? qsTr("some pages may be from another copy") : ""
            if (how.pieces <= 1)
                return some ? qsTr("Its first piece, %1").arg(some) : qsTr("Whole, missing from PhotoRec's list")
            return some ? qsTr("Rebuilt from %n pieces, %1", "", how.pieces).arg(some) : qsTr("Rebuilt from %n pieces", "", how.pieces)
        }
        if (how.frames !== undefined) {
            // MP4, MOV and AVI: frames that couldn't be found are left blank
            const some = how.frames < how.frames_total
                ? qsTr("%1 of %2 frames, the rest left blank", "", how.frames_total).arg(how.frames).arg(how.frames_total) : ""
            if (how.pieces <= 1)
                return some ? qsTr("Its first piece, %1").arg(some) : qsTr("Whole, missing from PhotoRec's list")
            return some ? qsTr("Rebuilt from %n pieces, %1", "", how.pieces).arg(some) : qsTr("Rebuilt from %n pieces", "", how.pieces)
        }
        if (how.objects !== undefined) {
            // PDFs: parts that couldn't be found are left blank
            const some = how.objects < how.objects_total
                ? qsTr("%1 of %2 parts, the rest left blank", "", how.objects_total).arg(how.objects).arg(how.objects_total) : ""
            if (how.pieces <= 1)
                return some ? qsTr("Its first piece, %1").arg(some) : qsTr("Whole, missing from PhotoRec's list")
            return some ? qsTr("Rebuilt from %n pieces, %1", "", how.pieces).arg(some) : qsTr("Rebuilt from %n pieces", "", how.pieces)
        }
        if (how.entries !== undefined) {
            const some = how.entries_total === undefined
                ? qsTr("its first %n parts", "", how.entries)
                : how.entries < how.entries_total ? qsTr("%1 of %2 parts", "", how.entries_total).arg(how.entries).arg(how.entries_total) : ""
            if (how.pieces <= 1)
                return some ? qsTr("Its first piece only, %1").arg(some) : qsTr("Whole, missing from PhotoRec's list")
            return some ? qsTr("Rebuilt from %n pieces, %1", "", how.pieces).arg(some) : qsTr("Rebuilt from %n pieces", "", how.pieces)
        }
        if (how.picture !== undefined) {
            const percent = Math.max(1, Math.floor(how.picture * 100))
            if (how.pieces <= 1)
                return qsTr("Its first piece only, %1% of the picture").arg(percent)
            if (how.picture < 1)
                return qsTr("Rebuilt from %n pieces, %1% of the picture", "", how.pieces).arg(percent)
            return qsTr("Rebuilt from %n pieces", "", how.pieces)
        }
        if (how.proven + how.likely === 0)
            return qsTr("A piece on its own, %1 to %2").arg(playTime(how.start)).arg(playTime(how.end))
        return qsTr("Rebuilt from %n pieces", "", how.pieces)
    }

    // A file rebuilt from pieces that may not be right, or isn't all there.
    function rebuiltDoubtful(how) {
        return !!how && (how.likely > 0 || how.unchecked > 0 || (how.picture !== undefined && how.picture < 1)
                         || (how.to_end !== undefined && (!how.to_end || how.gaps > 0))
                         || (how.entries !== undefined && !(how.entries >= how.entries_total))
                         || (how.objects !== undefined && how.objects < how.objects_total)
                         || (how.frames !== undefined && how.frames < how.frames_total))
    }

    // Sizes the way drives are sold: 1.0 TB, 512.0 GB.
    function bytes(n) {
        if (n === undefined || n === null || isNaN(n))
            return "–"
        const units = ["B", "KB", "MB", "GB", "TB", "PB"]
        let i = 0
        let v = Number(n)
        while (v >= 1000 && i < units.length - 1) {
            v /= 1000
            i++
        }
        // A no-break space, so "21.0 MB" never splits across lines.
        return i === 0 ? Math.round(v) + "\u00a0B" : v.toFixed(1) + "\u00a0" + units[i]
    }

    // Ruler labels: 250 GB rather than 250.0 GB.
    function roundBytes(n) {
        return bytes(n).replace(".0\u00a0", "\u00a0")
    }

    // Sector numbers in thousands groups: 1 000 002 047.
    function grouped(n) {
        return String(Math.round(Number(n))).replace(/\B(?=(\d{3})+(?!\d))/g, "\u00a0")
    }

    function busLabel(bus) {
        switch (bus) {
        case "sata": return "SATA"
        case "nvme": return "NVMe"
        case "usb": return "USB"
        case "sd": return qsTr("SD card")
        case "scsi": return "SCSI"
        case "sas": return "SAS"
        case "virtio": case "virtual": return qsTr("Virtual")
        case "raid": return "RAID"
        case "loop": return qsTr("Loop device")
        case "nbd": return qsTr("Network block device")
        case "image": return qsTr("Image file")
        default: return ""
        }
    }

    function tableLabel(type) {
        switch (type) {
        case "intel": return "MBR"
        case "gpt": return "GPT"
        case "none": return qsTr("No table")
        case "mac": return "Mac"
        case "sun": return "Sun"
        case "xbox": return "Xbox"
        case "humax": return "Humax"
        default: return ""
        }
    }

    // The table type as people know it, with TestDisk's name where that differs:
    // "MBR (Intel)", "GPT", "None (no partition table)".
    function tableText(table) {
        if (!table)
            return "–"
        switch (table.type) {
        case "intel": return qsTr("MBR (Intel)")
        case "gpt": return "GPT"
        case "none": return qsTr("None (no partition table)")
        default: return table.name || tableLabel(table.type) || table.type
        }
    }

    // An EnCase (E01) image: Salvor reads it but never writes to it.
    function isEwf(source) {
        return source !== null && source !== undefined && source.ewf === true
    }

    // What to call a drive: its model, else TestDisk's description, else its path.
    function sourceName(source) {
        if (!source)
            return ""
        if (source.image)
            return source.path.split(/[\\/]/).pop()
        if (source.model)
            return source.model
        return source.path
    }

    function sourceFacts(source) {
        if (!source)
            return ""
        const parts = [bytes(source.size)]
        const bus = busLabel(source.bus)
        if (bus.length > 0 && !source.image)
            parts.push(bus)
        const table = source.table ? tableLabel(source.table.type) : ""
        if (table.length > 0)
            parts.push(table)
        return parts.join(" · ")
    }

    // sdb1, nvme0n1p2, mmcblk0p1 on Linux; #1 for images and Windows.
    function partitionName(path, index) {
        if (!path || index === undefined || index <= 0)
            return ""
        if (path.startsWith("/dev/")) {
            const base = path.substring(5)
            return /\d$/.test(base) ? base + "p" + index : base + index
        }
        return "#" + index
    }

    // ---- the Files tab's jobs: copy, ntfs-deleted and file-list -----------------------------
    function isFilesJob(job) {
        return job !== null && job !== undefined && (job.kind === "copy" || job.kind === "ntfs-deleted" || job.kind === "file-list")
    }
    function filesJobTitle(job) {
        const name = Desktop.fileName(job.path) || job.path
        switch (job.kind) {
        case "copy": return qsTr("Copying files · %1").arg(name)
        case "ntfs-deleted": return qsTr("Finding deleted files · %1").arg(name)
        default: return qsTr("Listing every file · %1").arg(name)
        }
    }
    function filesJobProgress(job) {
        const p = job.progress || {}
        if (job.state === "stopping")
            return qsTr("Stopping…")
        switch (job.kind) {
        case "copy":
            if (p.phase !== "copying")
                return qsTr("Counting what to copy…")
            return (p.bytes > 0 ? Math.floor(p.bytes_done / p.bytes * 100) + "%" : "…") + " · "
                + qsTr("%1 of %2 files", "", p.files || 0).arg(grouped(p.files_done || 0)).arg(grouped(p.files || 0))
        case "ntfs-deleted":
            return p.total > 0 ? qsTr("%1% of the file records").arg(Math.floor(p.done / p.total * 100)) : qsTr("Starting…")
        default:
            return qsTr("%1 in %2").arg(qsTr("%1 files", "", p.files || 0).arg(grouped(p.files || 0)))
                                   .arg(qsTr("%1 folders", "", p.folders || 0).arg(grouped(p.folders || 0)))
        }
    }
    // What happened, for Activity and the note at the bottom of the window.
    function filesJobEnded(job) {
        const f = job.finished || {}
        const name = Desktop.fileName(job.path) || job.path
        const why = f.message || f.result || ""
        switch (job.kind) {
        case "copy":
            if (f.result === "completed")
                return qsTr("Copied %1 files from %2 to %3", "", f.copied || 0).arg(grouped(f.copied || 0)).arg(name).arg(f.destination)
            if (f.result === "stopped")
                return qsTr("Copying from %1 stopped: %2 of %3 files copied", "", f.files || 0).arg(name).arg(grouped(f.copied || 0)).arg(grouped(f.files || 0))
            return qsTr("Copying from %1 ended: %2 of %3 files copied, %4", "", f.files || 0).arg(name).arg(grouped(f.copied || 0)).arg(grouped(f.files || 0)).arg(why)
        case "ntfs-deleted":
            if (f.result === "completed")
                return qsTr("Found %1 deleted files on %2", "", f.count || 0).arg(grouped(f.count || 0)).arg(name)
            if (f.result === "stopped")
                return qsTr("Finding deleted files on %1 stopped: %2 found", "", f.count || 0).arg(name).arg(grouped(f.count || 0))
            return qsTr("Couldn't look for deleted files on %1: %2").arg(name).arg(why)
        default:
            if (f.result === "completed" || f.result === "stopped")
                return qsTr("Listed %1 files from %2 in %3", "", f.files || 0).arg(grouped(f.files || 0)).arg(name).arg(f.file)
            return qsTr("The list of files on %1 wasn't saved: %2").arg(name).arg(why)
        }
    }

    // ---- the Partitions tab's search -----------------------------------------------------
    function searchJobTitle(job) {
        const name = Desktop.fileName(job.path) || job.path
        return (job.params.depth > 0 ? qsTr("Deeper Search · %1") : qsTr("Quick Search · %1")).arg(name)
    }
    function searchJobProgress(job) {
        const p = job.progress || {}
        if (job.state === "stopping")
            return qsTr("Stopping…")
        if (!(p.total > 0))
            return qsTr("Starting…")
        // Partitions the table doesn't list, each once however often it was found.
        const found = (job.places || []).filter(place => !place.in_table).length
        return Math.floor(p.done / p.total * 100) + "% · "
            + (found === 0 ? qsTr("nothing new found yet") : qsTr("%n new partitions found", "", found))
    }
    function searchJobEnded(job) {
        const f = job.finished || {}
        const name = Desktop.fileName(job.path) || job.path
        const what = job.params.depth > 0 ? qsTr("Deeper Search") : qsTr("Quick Search")
        // As the tab counts them: new ones, and ones the table lists already.
        const places = job.places || []
        const fresh = places.filter(place => !place.in_table).length
        const listed = places.length - fresh
        const found = (fresh === 0 ? qsTr("nothing new") : qsTr("%n new partitions", "", fresh))
            + (listed > 0 ? ", " + qsTr("%n already in the table", "", listed) : "")
        if (f.result === "completed")
            return qsTr("%1 of %2 finished: %3").arg(what).arg(name).arg(found)
        if (f.result === "stopped")
            return qsTr("%1 of %2 stopped: %3").arg(what).arg(name).arg(found)
        return qsTr("%1 of %2 ended: %3").arg(what).arg(name).arg(f.message || f.result || "")
    }
    // ---- the Repair tab's repairs (stage_repair) ------------------------------------------------
    // A repair by its engine name, in plain words, and TestDisk's own name for it.
    function repairName(action) {
        switch (action) {
        case "copy_from_backup": return qsTr("Restore the boot sector from its backup")
        case "copy_to_backup": return qsTr("Copy the boot sector over its backup")
        case "rebuild": return qsTr("Rebuild the boot sector")
        case "repair_fat": return qsTr("Repair the FAT")
        case "repair_mft": return qsTr("Repair the MFT")
        case "init_root": return qsTr("Clear the root folder")
        case "mbr_code": return qsTr("Replace the start-up code")
        case "delete_table": return qsTr("Delete the partition table")
        default: return action
        }
    }
    function repairTool(action) {
        switch (action) {
        case "copy_from_backup": return "Backup BS"
        case "copy_to_backup": return "Org. BS"
        case "rebuild": return "Rebuild BS"
        case "repair_fat": return "Repair FAT"
        case "repair_mft": return "Repair MFT"
        case "init_root": return "Init Root"
        case "mbr_code": return "MBR Code"
        case "delete_table": return "Delete"
        default: return ""
        }
    }
    // What a repair is busy doing, for Activity and the status bar.
    function repairDoing(action) {
        switch (action) {
        case "copy_from_backup": return qsTr("Restoring the boot sector")
        case "copy_to_backup": return qsTr("Copying the boot sector to its backup")
        case "rebuild": return qsTr("Rebuilding the boot sector")
        case "repair_fat": return qsTr("Repairing the FAT")
        case "repair_mft": return qsTr("Repairing the MFT")
        case "init_root": return qsTr("Clearing the root folder")
        case "mbr_code": return qsTr("Making standard start-up code")
        case "delete_table": return qsTr("Emptying the partition table")
        default: return qsTr("Preparing a repair")
        }
    }
    function repairJobTitle(job) {
        const part = job.params.partition ? partitionName(job.path, job.params.partition.index) : ""
        return repairDoing(job.params.action) + " · " + (part.length > 0 ? part : (Desktop.fileName(job.path) || job.path))
    }
    function repairJobProgress(job) {
        const p = job.progress || {}
        if (job.state === "stopping")
            return qsTr("Stopping…")
        if (!(p.total > 0))
            return qsTr("TestDisk is working on it…")
        return qsTr("%1% through the partition").arg(Math.floor(p.done / p.total * 100))
    }
    function repairJobEnded(job) {
        const f = job.finished || {}
        const part = job.params.partition ? partitionName(job.path, job.params.partition.index) : ""
        const name = part.length > 0 ? part : (Desktop.fileName(job.path) || job.path)
        if (f.result === "completed")
            return f.changed ? qsTr("%1 of %2 is ready to review. Nothing is written until you press Write.").arg(repairName(job.params.action)).arg(name)
                : (f.messages || []).length > 0 ? qsTr("%1 of %2: TestDisk made no change.").arg(repairName(job.params.action)).arg(name)
                : qsTr("%1 of %2: nothing needed changing.").arg(repairName(job.params.action)).arg(name)
        if (f.result === "stopped")
            return qsTr("%1 of %2 stopped. Nothing was changed.").arg(repairName(job.params.action)).arg(name)
        return qsTr("%1 of %2 didn't work: %3").arg(repairName(job.params.action)).arg(name).arg(f.message || f.result || "")
    }

    // Create image's job, for Activity, the status bar and the window.
    function imageJobTitle(job) {
        const name = Desktop.fileName(job.path) || job.path
        const part = job.params.partition ? qsTr("partition starting at %1").arg(bytes(job.params.partition.start)) : ""
        return qsTr("Image of %1").arg(part.length > 0 ? name + " · " + part : name)
    }
    function imageJobProgress(job) {
        const p = job.progress || {}
        if (job.state === "stopping")
            return qsTr("Stopping…")
        if (!(p.total > 0))
            return qsTr("Starting…")
        const bits = [Math.floor(p.done / p.total * 100) + "%", qsTr("%1 of %2").arg(bytes(p.done)).arg(bytes(p.total))]
        if (p.read_errors > 0)
            bits.push(qsTr("%1 read errors", "", p.read_errors).arg(grouped(p.read_errors)))
        return bits.join(" · ")
    }
    function imageJobEnded(job) {
        const f = job.finished || {}
        const file = Desktop.fileName(job.params.destination) || job.params.destination
        const name = Desktop.fileName(job.path) || job.path
        if (f.result === "completed")
            return f.read_errors > 0
                ? qsTr("Image of %1 saved as %2, with %3 reads that failed", "", f.read_errors).arg(name).arg(file).arg(grouped(f.read_errors))
                : qsTr("Image of %1 saved as %2").arg(name).arg(file)
        if (f.result === "stopped")
            return qsTr("Image of %1 stopped at %2 of %3; Carry on in Create image to finish it").arg(name).arg(bytes(f.bytes || 0)).arg(bytes(f.total || 0))
        return qsTr("The image of %1 wasn't made: %2").arg(name).arg(imageFailure(f, qsTr("this drive")))
    }
    // Why an image wasn't made, in a sentence; of is what it was of ("the whole drive").
    // The tab and the note in Activity say the same.
    function imageFailure(f, of) {
        switch (f.code) {
        case "not_this_image": return qsTr("That file isn't an image of %1: its start doesn't match. Choose another file for a new image.").arg(of)
        case "same_file": return qsTr("That's the file being copied: the image can't be written over it.")
        case "exists": return qsTr("A file with that name is already there, and Salvor doesn't write over files. Choose another name.")
        case "cannot_write": return qsTr("Salvor couldn't write the image file there. The folder may not take new files, or its drive may have been removed.")
        case "no_space": return qsTr("The drive you're saving to is full. What's copied is kept: free some space, then carry on.")
        }
        return f.message || qsTr("Salvor couldn't make it. Salvor's log (Log, in the status bar) has the details.")
    }

    // ---- Fix a video file (no drive: the video is a file) ----------------------------------
    function fixJobTitle(job) {
        return qsTr("Fixing a video · %1").arg(Desktop.fileName(job.params.file) || job.params.file)
    }
    function fixJobProgress(job) {
        const p = job.progress || {}
        if (job.state === "stopping")
            return qsTr("Stopping…")
        if (!(p.total > 0))
            return qsTr("Starting…")
        const percent = Math.floor(p.done / p.total * 100) + "%"
        return p.phase === "writing" ? qsTr("%1 · saving the fixed copy").arg(percent) : qsTr("%1 · checking").arg(percent)
    }
    function fixJobEnded(job) {
        const f = job.finished || {}
        const name = Desktop.fileName(job.params.file) || job.params.file
        if (f.result === "completed")
            return f.fine ? qsTr("%1 plays as it is: nothing to fix").arg(name)
                          : qsTr("Fixed %1: the copy is %2").arg(name).arg(f.name || "")
        if (f.result === "stopped")
            return qsTr("Fixing %1 stopped: the copy wasn't kept").arg(name)
        return qsTr("Couldn't fix %1: %2").arg(name).arg(f.message || f.result || "")
    }

    // The tab a running job belongs on ("" for saving found files, which has a folder).
    function jobTab(job) {
        if (job.kind === "deep-scan")
            return "deep-scan"
        if (isFilesJob(job))
            return "files"
        if (job.kind === "partition-search")
            return "partitions"
        if (job.kind === "repair")
            return "repair"
        if (job.kind === "image")
            return "create-image"
        return ""
    }

    // The tabs on a drive's page, in order. "place" is how docs/feature-map.yaml
    // names the tab; "tool" is the TestDisk or PhotoRec name shown beside it.
    readonly property var tabs: [
        { id: "overview", title: qsTr("Overview"), place: "Overview", tool: "TestDisk · /list", text: "" },
        { id: "partitions", title: qsTr("Partitions"), place: "Partitions", tool: "TestDisk · Analyse",
          text: qsTr("Find lost or deleted partitions, check the table's structure and write it back.") },
        { id: "files", title: qsTr("Files"), place: "Files", tool: "TestDisk · List",
          text: qsTr("Browse FAT, exFAT, NTFS and ext partitions, deleted files included, and copy what you need to another drive.") },
        { id: "deep-scan", title: qsTr("Deep scan"), place: "Deep scan", tool: "PhotoRec",
          text: qsTr("Read every sector and recover files by their contents, even after a format. Fragmented videos, photos and documents are rebuilt wherever their contents prove which pieces belong together.") },
        { id: "repair", title: qsTr("Repair"), place: "Repair", tool: "TestDisk · Advanced",
          text: qsTr("Compare and rebuild boot sectors, repair the FAT or the MFT, find ext backup superblocks and replace a drive's start-up code.") },
        { id: "create-image", title: qsTr("Create image"), place: "Create image", tool: "TestDisk · Image Creation",
          text: qsTr("Copy a failing drive or one partition to an image file while it still reads, then recover from the copy.") },
        { id: "disk-tools", title: qsTr("Disk tools"), place: "Disk tools", tool: "TestDisk · Geometry · Editor",
          text: qsTr("Geometry, the partition table type, a sector viewer, I/O options and Identify files (fidentify).") }
    ]

    function tab(id) {
        for (const t of tabs) {
            if (t.id === id)
                return t
        }
        return tabs[0]
    }

    // Which tab a feature-map place belongs to, e.g. "Partitions → Write…" → partitions.
    function tabForPlace(place) {
        for (const t of tabs) {
            if (place.startsWith(t.place))
                return t.id
        }
        return ""
    }
}
