pragma ComponentBehavior: Bound
// Repair → Rebuild, in Expert mode: the settings TestDisk worked out for a new boot sector
// (stage_repair's numbers), each in a box to change, where it saw a FAT start, and its
// offer of a new root folder when it couldn't find the old one. "Rebuild with these
// settings" asks for the rebuild again; nothing is written until Review and Write.
import QtQuick
import QtQuick.Layouts
import Salvor
import "repair.mjs" as R

ColumnLayout {
    id: settings
    // stage_repair's job_finished for a rebuild in Expert mode: numbers, fat_locations,
    // asked.
    property var finished: null
    // The drive's sector size, for cluster sizes in bytes.
    property int sectorSize: 512
    // Another repair is being prepared: nothing can start.
    property bool busy: false
    // TestDisk built a boot sector from them (false: the rebuild made nothing).
    property bool built: true
    // Rebuilding replaces a repair prepared now (the prepared card's settings).
    property bool replaces: true
    signal rebuild(var numbers, var answers)
    spacing: 10

    readonly property var numbers: finished && finished.numbers ? finished.numbers : []
    readonly property var locations: finished && finished.fat_locations ? finished.fat_locations : []
    readonly property var offer: R.newRootOffer(finished ? finished.asked : [])
    // The boxes' texts by site, as typed, and the new root folder ticked or not (null:
    // as TestDisk was last answered).
    property var texts: ({})
    property var rootChosen: null
    readonly property bool makeRoot: rootChosen === null ? offer !== null && offer.answer : rootChosen
    onFinishedChanged: {
        texts = ({})
        rootChosen = null
    }
    readonly property bool changed: R.settingsChanged(numbers, texts) || (offer !== null && makeRoot !== offer.answer)
    readonly property var problem: R.settingsProblem(numbers, texts)
    // This rebuild used something other than TestDisk's own settings.
    readonly property bool ownUsed: numbers.some(n => n.used !== n.found) || (offer !== null && offer.answer)
    // Something TestDisk couldn't work out, or chose to leave: worth opening for.
    readonly property bool wanted: ownUsed || offer !== null || numbers.some(n => n.found === 0)

    function label(site) {
        switch (site) {
        case "fat.fat1": return qsTr("Where the first FAT starts")
        case "fat.fat2": return qsTr("Where the second FAT starts")
        case "fat.fats": return qsTr("Number of FATs")
        case "fat.cluster_size": return qsTr("Cluster size")
        case "fat.root_cluster": return qsTr("Where the root folder starts")
        case "ntfs_adv.sectors_per_cluster": return qsTr("Cluster size")
        case "ntfs_adv.mft_lcn": return qsTr("Where the MFT starts")
        case "ntfs_adv.mftmirr_lcn": return qsTr("Where the MFT's mirror starts")
        case "ntfs_adv.mft_record_size": return qsTr("Size of an MFT record")
        default: return site
        }
    }
    function clusterSize(site) {
        return site === "fat.cluster_size" || site === "ntfs_adv.sectors_per_cluster"
    }
    function unit(n, text) {
        const v = R.settingValue(n, text).value
        switch (n.site) {
        case "fat.fat1": case "fat.fat2":
            return qsTr("sector number, counted from the partition's start")
        case "fat.cluster_size": case "ntfs_adv.sectors_per_cluster":
            return v !== undefined ? qsTr("sectors (%1 bytes)").arg(Theme.grouped(v * settings.sectorSize)) : qsTr("sectors")
        case "fat.root_cluster": case "ntfs_adv.mft_lcn": case "ntfs_adv.mftmirr_lcn":
            return qsTr("cluster number")
        case "ntfs_adv.mft_record_size":
            return qsTr("bytes")
        default:
            return ""
        }
    }
    function found(n) {
        if (n.found === 0)
            return qsTr("TestDisk couldn't work this out")
        if (n.used !== n.found)
            return clusterSize(n.site) ? qsTr("TestDisk found %1 (%2 bytes)").arg(n.found).arg(Theme.grouped(n.found * settings.sectorSize))
                : qsTr("TestDisk found %1").arg(Theme.grouped(n.found))
        return ""
    }
    function problemText(p) {
        if (p === null)
            return ""
        const name = label(p.site)
        switch (p.problem) {
        case "number": return qsTr("%1: type a whole number.").arg(name)
        case "range": return qsTr("%1: type a number from %2 to %3, as TestDisk takes.").arg(name).arg(Theme.grouped(p.low)).arg(Theme.grouped(p.high))
        case "cluster": return qsTr("%1: type 1, 2, 4, 8, 16, 32, 64 or 128 sectors.").arg(name)
        default: return ""
        }
    }
    function apply() {
        if (!changed || problem !== null || busy)
            return
        rebuild(R.chosenSettings(numbers, texts), R.newRootAnswers(makeRoot))
    }

    Text {
        Layout.fillWidth: true
        // Without a boot sector built, the outcome above says what to do.
        text: settings.built
            ? qsTr("These are the settings TestDisk worked out for the new boot sector. Change one only if you know it's wrong, then rebuild.")
              + " " + qsTr("A change can bring up settings TestDisk didn't ask for before, and the ones still at TestDisk's value are worked out again.")
            : qsTr("These are the settings TestDisk tried. A change can bring up settings it didn't ask for before, and the ones still at TestDisk's value are worked out again.")
        font.family: Theme.sans
        font.pixelSize: 13
        color: Theme.text2
        wrapMode: Text.Wrap
    }
    Repeater {
        model: settings.numbers
        delegate: RowLayout {
            id: row
            required property var modelData
            readonly property string text: R.settingText(modelData, settings.texts)
            Layout.fillWidth: true
            spacing: 12
            ColumnLayout {
                Layout.preferredWidth: 230
                Layout.minimumWidth: 230
                Layout.maximumWidth: 230
                spacing: 1
                Text {
                    Layout.fillWidth: true
                    text: settings.label(row.modelData.site)
                    font.family: Theme.sans
                    font.pixelSize: 13
                    color: Theme.text
                    wrapMode: Text.Wrap
                }
                // TestDisk's own words for it, for those who know them.
                Text {
                    Layout.fillWidth: true
                    text: row.modelData.question
                    font.family: Theme.mono
                    font.pixelSize: 11
                    color: Theme.text3
                    wrapMode: Text.Wrap
                }
            }
            SField {
                Layout.preferredWidth: 120
                mono: true
                text: row.text
                placeholderText: R.usedText(row.modelData) === "" ? qsTr("not found") : ""
                wrong: settings.problem !== null && settings.problem.site === row.modelData.site
                Accessible.name: settings.label(row.modelData.site)
                Accessible.description: wrong ? settings.problemText(settings.problem)
                    : [row.modelData.question, settings.unit(row.modelData, row.text), settings.found(row.modelData)].filter(s => s.length > 0).join(". ")
                onTextEdited: settings.texts = Object.assign({}, settings.texts, { [row.modelData.site]: text })
                onAccepted: settings.apply()
            }
            Text {
                Layout.fillWidth: true
                text: [settings.unit(row.modelData, row.text), settings.found(row.modelData)].filter(s => s.length > 0).join(" · ")
                font.family: Theme.sans
                font.pixelSize: 12
                color: Theme.text3
                wrapMode: Text.Wrap
            }
        }
    }
    Text {
        Layout.fillWidth: true
        visible: text.length > 0
        text: settings.problemText(settings.problem)
        font.family: Theme.sans
        font.pixelSize: 13
        color: Theme.dangerText
        wrapMode: Text.Wrap
        Accessible.role: Accessible.AlertMessage
        Accessible.name: text
        // After the outcome's own announcement, and once the section shows.
        onTextChanged: Qt.callLater(() => { if (text.length > 0 && settings.visible) Accessible.announce(text) })
    }
    SCheck {
        Layout.fillWidth: true
        visible: settings.offer !== null
        text: settings.offer && settings.offer.folders === 1 ? qsTr("Make a new root folder from the folder TestDisk found")
            : qsTr("Make a new root folder from the %1 folders TestDisk found").arg(settings.offer ? settings.offer.folders : 0)
        description: settings.offer && settings.offer.answer
            ? qsTr("TestDisk couldn't find the root folder, so it made a new one in free space, holding the folders it found. Their names were in the old root folder, so they show as DIR00001, DIR00002 and so on. Untick it and rebuild to do without.")
            : qsTr("TestDisk couldn't find the root folder. It can make a new one holding the folders it found; their names were in the old root folder, so they come back as DIR00001, DIR00002 and so on. The new folder goes into free space, where it can overwrite deleted files: recover those first.")
        textWidth: settings.width - 30
        checked: settings.makeRoot
        onToggled: {
            settings.rootChosen = checked
            // Ticking breaks the binding: keep the box following the choice after a rebuild.
            checked = Qt.binding(() => settings.makeRoot)
        }
    }
    Disclosure {
        Layout.fillWidth: true
        visible: settings.locations.length > 0
        title: qsTr("Where TestDisk saw a FAT start")
        note: settings.locations.length === 1 ? qsTr("1 place") : qsTr("%1 places").arg(settings.locations.length)
        Text {
            Layout.fillWidth: true
            text: qsTr("In sectors from the partition's start, with how many of TestDisk's checks pointed there. The first FAT usually comes first and the second right after it.")
            font.family: Theme.sans
            font.pixelSize: 12
            color: Theme.text3
            wrapMode: Text.Wrap
        }
        Repeater {
            model: settings.locations
            delegate: Text {
                id: place
                required property var modelData
                Layout.fillWidth: true
                text: (place.modelData.score === 1 ? qsTr("FAT%1 at sector %2 · 1 check") : qsTr("FAT%1 at sector %2 · %3 checks"))
                    .arg(place.modelData.fat).arg(Theme.grouped(place.modelData.sector)).arg(place.modelData.score)
                font.family: Theme.mono
                font.pixelSize: 12
                color: Theme.text
            }
        }
    }
    // Changed but not rebuilt yet: what's prepared still uses the old ones.
    Text {
        Layout.fillWidth: true
        visible: settings.changed
        text: settings.replaces ? qsTr("Your changes aren't used yet. Rebuild with them to see what TestDisk reads; that replaces the repair prepared now, and Review and write waits until then.")
            : qsTr("Your changes aren't used yet: rebuild with them, or put them back.")
        font.family: Theme.sans
        font.pixelSize: 13
        font.weight: Font.Medium
        color: Theme.text
        wrapMode: Text.Wrap
    }
    RowLayout {
        spacing: 10
        SButton {
            kind: settings.changed && settings.problem === null ? "primary" : "default"
            text: qsTr("Rebuild with these settings")
            enabled: settings.changed && settings.problem === null && !settings.busy && Engine.state === Engine.Ready
            Accessible.description: !settings.changed ? qsTr("Change a setting first")
                : settings.problem !== null ? settings.problemText(settings.problem)
                : settings.replaces ? qsTr("TestDisk rebuilds the boot sector with them, in place of the repair prepared now; nothing is written until you review it and press Write")
                : qsTr("TestDisk rebuilds the boot sector with them; nothing is written until you review it and press Write")
            onClicked: settings.apply()
        }
        SButton {
            visible: settings.changed
            kind: "quiet"
            text: qsTr("Put them back")
            Accessible.description: qsTr("Puts back the settings TestDisk used")
            onClicked: {
                settings.texts = ({})
                settings.rootChosen = null
            }
        }
        SButton {
            visible: settings.ownUsed && !settings.changed
            kind: "quiet"
            text: qsTr("Use TestDisk's own settings")
            enabled: !settings.busy && Engine.state === Engine.Ready
            Accessible.description: settings.replaces ? qsTr("Rebuilds the boot sector with what TestDisk works out, in place of the repair prepared now")
                : qsTr("Rebuilds the boot sector with what TestDisk works out")
            onClicked: settings.rebuild({}, {})
        }
    }
}
