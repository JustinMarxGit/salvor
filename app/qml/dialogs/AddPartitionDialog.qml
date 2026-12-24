pragma ComponentBehavior: Bound
// Partitions → Add partition… (TestDisk's A on its list): a partition you know is there,
// by its first and last sector, or by cylinder, head and sector in the tables that count
// that way (MBR and Sun), as TestDisk asks. TestDisk looks at what's there and names it.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Salvor

Popup {
    id: dialog
    // open_source's geometry: { cylinders, heads, sectors }.
    property var geometry: null
    property real sectorSize: 512
    property real driveSectors: 0
    property bool gpt: false
    property bool canCount: false   // cylinders, heads and sectors make sense here
    property bool byCylinder: false
    property var picked: null
    property string problem: ""
    property bool working: false
    signal add(real start, real end, var type)

    function ask(types, isGpt, cylinders, geom, size, sector, suggestedStart) {
        typeList.reply = types
        typeList.gpt = isGpt
        typeList.reset()
        gpt = isGpt
        canCount = cylinders && geom !== null && geom.heads > 0 && geom.sectors > 0
        byCylinder = false
        geometry = geom
        sectorSize = sector
        driveSectors = Math.floor(size / sector)
        picked = null
        problem = ""
        working = false
        startField.text = suggestedStart > 0 ? String(suggestedStart) : ""
        endField.text = ""
        for (const f of [startC, startH, startS, endC, endH, endS])
            f.text = ""
        open()
        startField.forceActiveFocus()
    }
    function setTypes(types) {
        typeList.reply = types
    }
    function failed(message) {
        working = false
        problem = message
    }
    function submit() {
        if (!ready)
            return
        working = true
        problem = ""
        add(start, end, needsType ? picked : null)
    }
    function succeeded() {
        working = false
        close()
    }

    function number(text) {
        const t = String(text).replace(/[\s_]/g, "")
        return /^\d+$/.test(t) ? Number(t) : NaN
    }
    // Cylinder, head and sector (from 1) to a sector number, as TestDisk counts them.
    function fromChs(c, h, s) {
        const C = number(c), H = number(h), S = number(s)
        if (isNaN(C) || isNaN(H) || isNaN(S) || H >= geometry.heads || S < 1 || S > geometry.sectors)
            return NaN
        return (C * geometry.heads + H) * geometry.sectors + S - 1
    }
    readonly property real start: byCylinder ? fromChs(startC.text, startH.text, startS.text) : number(startField.text)
    readonly property real end: byCylinder ? fromChs(endC.text, endH.text, endS.text) : number(endField.text)
    readonly property bool needsType: typeList.reply === null || typeList.reply.codes.length > 0
    // What's wrong with the place given, in words (empty while a field is still empty).
    readonly property string placeProblem: {
        if (byCylinder) {
            const fields = [startC, startH, startS, endC, endH, endS]
            if (fields.some(f => f.text.trim().length > 0 && isNaN(number(f.text))))
                return qsTr("Cylinder, head and sector are whole numbers.")
            if ([startH, endH].some(f => f.text.trim().length > 0 && number(f.text) >= geometry.heads))
                return qsTr("Head is 0 to %1 on this drive.").arg(geometry.heads - 1)
            if ([startS, endS].some(f => f.text.trim().length > 0 && (number(f.text) < 1 || number(f.text) > geometry.sectors)))
                return qsTr("Sector is 1 to %1 on this drive.").arg(geometry.sectors)
        } else if ([startField, endField].some(f => f.text.trim().length > 0 && isNaN(number(f.text)))) {
            return qsTr("Sectors are whole numbers.")
        }
        if (isNaN(start) || isNaN(end))
            return ""
        if (start < 1)
            return qsTr("The first sector holds the partition table: a partition starts after it.")
        if (end < start)
            return qsTr("The last sector comes before the first.")
        if (end >= driveSectors)
            return qsTr("The drive ends at sector %1.").arg(Theme.grouped(driveSectors - 1))
        return ""
    }
    readonly property bool ready: !isNaN(start) && !isNaN(end) && placeProblem.length === 0
                                  && (!needsType || (picked !== null && picked !== undefined)) && !working
    // Why Add isn't ready yet, beside it.
    readonly property string missing: working || ready ? ""
        : placeProblem.length > 0 ? qsTr("Correct the place above.")
        : isNaN(start) || isNaN(end) ? (byCylinder ? qsTr("Give where it starts and ends.") : qsTr("Give its first and last sector."))
        : qsTr("Choose its type.")

    modal: true
    focus: true
    margins: 16
    // Sized and placed in the window, not the tab that opens it; what doesn't fit scrolls.
    parent: Overlay.overlay
    anchors.centerIn: Overlay.overlay
    width: Math.min(640, (parent ? parent.width : 700) - 80)
    height: Math.min(implicitHeight, (parent ? parent.height : 800) - 40)
    padding: 22
    closePolicy: Popup.CloseOnEscape
    Overlay.modal: Rectangle { color: Theme.scrim }
    background: Rectangle {
        radius: 6
        color: Theme.surface
        border.width: 1
        border.color: Theme.frameLine
    }

    component FieldLabel: Text {
        font.family: Theme.sans
        font.pixelSize: 13
        color: Theme.text2
    }

    contentItem: ColumnLayout {
        Accessible.role: Accessible.Dialog
        Accessible.name: qsTr("Add a partition")
        spacing: 12

        RowLayout {
            Layout.fillWidth: true
            spacing: 10
            Text {
                text: qsTr("Add a partition")
                font.family: Theme.sans
                font.pixelSize: 18
                font.weight: Font.DemiBold
                color: Theme.text
                Accessible.role: Accessible.Heading
            }
            Tag { text: "TestDisk · Add partition" }
        }
        ScrollView {
            id: scroll
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.preferredHeight: form.implicitHeight
            contentWidth: availableWidth
            clip: true
            ColumnLayout {
                id: form
                width: scroll.availableWidth
                spacing: 12
                Text {
                    Layout.fillWidth: true
                    text: qsTr("When you know where a partition was (from notes, or a tool that printed the table) but no search finds it, give its first and last sector. TestDisk looks at what's there and names it. Nothing reaches the drive until you write the table.")
                    font.family: Theme.sans
                    font.pixelSize: 13
                    color: Theme.text2
                    wrapMode: Text.Wrap
                }

                SChoice {
                    visible: dialog.canCount
                    options: [{ value: "sector", label: qsTr("Sectors") }, { value: "chs", label: qsTr("Cylinder, head, sector") }]
                    value: dialog.byCylinder ? "chs" : "sector"
                    onPicked: v => dialog.byCylinder = v === "chs"
                }

                GridLayout {
                    Layout.fillWidth: true
                    columns: 2
                    columnSpacing: 14
                    rowSpacing: 8
                    visible: !dialog.byCylinder
                    FieldLabel { text: qsTr("First sector") }
                    SField {
                        id: startField
                        mono: true
                        placeholderText: qsTr("e.g. %1").arg("2048")
                        Accessible.name: qsTr("First sector")
                        wrong: text.length > 0 && isNaN(dialog.number(text))
                    }
                    FieldLabel { text: qsTr("Last sector") }
                    SField {
                        id: endField
                        mono: true
                        placeholderText: qsTr("at most %1").arg(Theme.grouped(Math.max(0, dialog.driveSectors - 1)))
                        Accessible.name: qsTr("Last sector")
                        wrong: text.length > 0 && isNaN(dialog.number(text))
                    }
                }

                GridLayout {
                    Layout.fillWidth: true
                    columns: 4
                    columnSpacing: 10
                    rowSpacing: 8
                    visible: dialog.byCylinder
                    Item { implicitWidth: 1 }
                    FieldLabel { text: qsTr("Cylinder") }
                    FieldLabel { text: qsTr("Head (0–%1)").arg(dialog.geometry ? dialog.geometry.heads - 1 : 0) }
                    FieldLabel { text: qsTr("Sector (1–%1)").arg(dialog.geometry ? dialog.geometry.sectors : 0) }
                    FieldLabel { text: qsTr("Start") }
                    SField { id: startC; mono: true; implicitWidth: 110; Accessible.name: qsTr("Start cylinder") }
                    SField { id: startH; mono: true; implicitWidth: 80; Accessible.name: qsTr("Start head") }
                    SField { id: startS; mono: true; implicitWidth: 80; Accessible.name: qsTr("Start sector") }
                    FieldLabel { text: qsTr("End") }
                    SField { id: endC; mono: true; implicitWidth: 110; Accessible.name: qsTr("End cylinder") }
                    SField { id: endH; mono: true; implicitWidth: 80; Accessible.name: qsTr("End head") }
                    SField { id: endS; mono: true; implicitWidth: 80; Accessible.name: qsTr("End sector") }
                }

                Text {
                    Layout.fillWidth: true
                    visible: text.length > 0
                    text: dialog.placeProblem.length > 0 ? dialog.placeProblem
                        : !isNaN(dialog.start) && !isNaN(dialog.end)
                        ? qsTr("Sectors %1 to %2: %3").arg(Theme.grouped(dialog.start)).arg(Theme.grouped(dialog.end))
                              .arg(Theme.bytes((dialog.end - dialog.start + 1) * dialog.sectorSize))
                        : ""
                    font.family: Theme.mono
                    font.pixelSize: 12
                    color: dialog.placeProblem.length > 0 ? Theme.dangerText : Theme.text2
                    wrapMode: Text.Wrap
                }

                SectionLabel {
                    visible: dialog.needsType
                    text: qsTr("Type")
                }
                PartitionTypeList {
                    id: typeList
                    Layout.fillWidth: true
                    visible: dialog.needsType
                    picked: dialog.picked
                    onChosen: code => dialog.picked = code
                    onAccepted: dialog.submit()
                }

                Callout {
                    Layout.fillWidth: true
                    visible: dialog.problem.length > 0
                    announced: true
                    tone: "warn"
                    title: qsTr("TestDisk didn't add it")
                    text: dialog.problem
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: 6
            spacing: 10
            Text {
                Layout.fillWidth: true
                text: dialog.missing
                font.family: Theme.sans
                font.pixelSize: 13
                color: Theme.text2
                wrapMode: Text.Wrap
                horizontalAlignment: Text.AlignRight
            }
            SButton {
                text: qsTr("Cancel")
                onClicked: dialog.close()
            }
            SButton {
                kind: "primary"
                text: qsTr("Add partition")
                busy: dialog.working
                enabled: dialog.ready
                onClicked: dialog.submit()
            }
        }
    }
}
