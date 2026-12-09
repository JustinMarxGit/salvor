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
    readonly property color text3: dark ? "#8F8A80" : "#6B665C"

    // Lines
    readonly property color line: dark ? "#37352F" : "#D8D4CA"
    readonly property color lineSoft: dark ? "#2C2A26" : "#ECE9E1"
    readonly property color inputLine: dark ? "#45423B" : "#CFCAC0"
    readonly property color buttonLine: dark ? "#57534B" : "#BDB8AD"
    readonly property color mapLine: dark ? "#0E0D0C" : "#2A2925"
    readonly property color rulerTick: dark ? "#6F6A60" : "#8A857A"

    // Signals: one accent; red only for what writes to a disk.
    readonly property color accent: dark ? "#E2702A" : "#D35A12"
    readonly property color focus: dark ? "#F0874A" : "#A9430B"
    readonly property color ok: dark ? "#45A86A" : "#2F8A4F"
    readonly property color warn: dark ? "#E3A72B" : "#D18F0A"
    readonly property color danger: dark ? "#D2453B" : "#B3261E"
    readonly property color dangerLine: dark ? "#A5322A" : "#8F1E18"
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
        return i === 0 ? v + " B" : v.toFixed(1) + " " + units[i]
    }

    // Ruler labels: 250 GB rather than 250.0 GB.
    function roundBytes(n) {
        return bytes(n).replace(".0 ", " ")
    }

    // Sector numbers in thousands groups: 1 000 002 047.
    function grouped(n) {
        return String(Math.round(Number(n))).replace(/\B(?=(\d{3})+(?!\d))/g, " ")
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
          text: qsTr("Compare and rebuild boot sectors, repair the FAT or the MFT, find ext backup superblocks and write standard MBR boot code.") },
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
