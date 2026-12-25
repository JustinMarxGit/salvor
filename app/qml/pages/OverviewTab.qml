pragma ComponentBehavior: Bound
// Overview: warnings first, then the drive's facts and its partition table, and
// the drive report (what `testdisk /list` prints) for copying into a ticket.
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Salvor

ColumnLayout {
    id: overview
    property var result: null
    property int selectedIndex: -1
    // A feature chosen in search.
    property string highlight: ""
    signal select(int index)
    signal copied()
    // Overview → Partition table → Change…
    signal changeTable()
    signal openTab(string tab)
    spacing: 18

    readonly property var source: result ? result.source : null

    function statusLabel(status) {
        switch (status) {
        case "primary": return qsTr("Primary")
        case "bootable": return qsTr("Primary, bootable")
        case "logical": return qsTr("Logical")
        case "extended": return qsTr("Extended")
        case "extended_in_extended": return qsTr("Extended (nested)")
        case "deleted": return qsTr("Deleted")
        default: return status
        }
    }

    function tristate(value) {
        return value === true ? qsTr("Yes") : (value === false ? qsTr("No") : qsTr("Unknown"))
    }

    // Where the table type came from: found by TestDisk, its guess, or the person's choice.
    function tableHow(table) {
        if (table.chosen)
            return table.detected_type
                ? qsTr("your choice (TestDisk found %1)").arg(Theme.tableText({ type: table.detected_type }))
                : qsTr("your choice (TestDisk found no table)")
        return table.detected ? qsTr("detected") : qsTr("guessed")
    }

    // Label and value for each line of the drive's facts.
    readonly property var facts: {
        const s = source
        const r = result
        if (!s)
            return []
        const hidden = [r.hidden_sectors.hpa ? "HPA" : "", r.hidden_sectors.dco ? "DCO" : ""].filter(x => x.length > 0)
        const rows = [
            ["model", qsTr("Model"), s.model || s.description || "–"],
            ["serial", qsTr("Serial number"), s.serial || "–"],
            ["firmware", qsTr("Firmware"), s.firmware || "–"],
            ["size", qsTr("Size"), Theme.bytes(s.size) + " · " + Theme.grouped(s.size) + " " + qsTr("bytes")],
            ["sectors", qsTr("Sectors"), Theme.grouped(s.size / s.sector_size) + " × " + s.sector_size + " " + qsTr("bytes")],
            ["bus", qsTr("Connection"), (Theme.busLabel(s.bus) || qsTr("Unknown")) + (s.removable === true ? ", " + qsTr("removable") : "")],
            ["geometry", qsTr("Geometry"), "C " + Theme.grouped(r.geometry.cylinders) + " · H " + r.geometry.heads + " · S " + r.geometry.sectors
                + (Theme.isEwf(s) ? " " + qsTr("(assumed: an E01 doesn't record one)") : "")],
            ["table", qsTr("Partition table"), Theme.tableText(r.table) + " · " + overview.tableHow(r.table)],
            ["hidden", qsTr("Hidden sectors"), hidden.length > 0 ? hidden.join(" + ") : qsTr("None found")],
            ["trim", qsTr("TRIM"), tristate(s.trim)],
            ["path", qsTr("Path"), s.path]
        ]
        // An image file has no hardware to describe.
        const driveOnly = ["model", "serial", "firmware", "bus", "hidden", "trim"]
        return s.image ? rows.filter(row => driveOnly.indexOf(row[0]) < 0) : rows
    }

    // ---- warnings ------------------------------------------------------------------
    Repeater {
        model: overview.result ? overview.result.warnings : []
        delegate: Callout {
            required property var modelData
            Layout.fillWidth: true
            // An E01 being read-only is how it should be, not a problem with the drive.
            tone: modelData.code === "ewf" ? "info" : "warn"
            title: modelData.title
            text: modelData.text
            SButton {
                visible: modelData.code === "ewf"
                text: qsTr("Make a plain copy…")
                Accessible.description: qsTr("Opens Create image, to copy this E01 to a plain image file that can be written")
                onClicked: overview.openTab("create-image")
            }
        }
    }
    Callout {
        Layout.fillWidth: true
        // The E01 note is information, not a problem: the reassurance still holds.
        visible: overview.result !== null && overview.result.warnings.filter(w => w.code !== "ewf").length === 0
        tone: "ok"
        title: qsTr("Nothing unusual about this drive.")
        text: qsTr("No hidden areas, size limits or encryption that would get in the way of recovery.")
    }

    // ---- facts and partitions ------------------------------------------------------
    GridLayout {
        Layout.fillWidth: true
        columns: overview.width > 980 ? 2 : 1
        columnSpacing: 32
        rowSpacing: 24

        ColumnLayout {
            Layout.alignment: Qt.AlignTop
            Layout.preferredWidth: 360
            Layout.fillWidth: parent.columns === 1
            spacing: 10

            RowLayout {
                spacing: 10
                Text {
                    text: qsTr("Drive")
                    font.family: Theme.sans
                    font.pixelSize: 18
                    font.weight: Font.DemiBold
                    color: Theme.text
                    Accessible.role: Accessible.Heading
                }
                Tag { text: "TestDisk · /list" }
            }

            Repeater {
                model: overview.facts
                delegate: RowLayout {
                    id: fact
                    required property var modelData
                    Layout.fillWidth: true
                    spacing: 16
                    readonly property bool isTable: modelData[0] === "table"
                    Text {
                        Layout.preferredWidth: 120
                        Layout.alignment: Qt.AlignTop
                        text: fact.modelData[1]
                        font.family: Theme.sans
                        font.pixelSize: 13
                        color: Theme.text2
                        Rectangle {
                            visible: fact.isTable && overview.highlight === "overview.change-table-type"
                            x: -10
                            width: 3
                            height: parent.height
                            color: Theme.accent
                        }
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 4
                        Text {
                            Layout.fillWidth: true
                            text: fact.modelData[2]
                            font.family: Theme.mono
                            font.pixelSize: 13
                            color: Theme.text
                            wrapMode: fact.isTable ? Text.Wrap : Text.WrapAnywhere
                        }
                        SButton {
                            visible: fact.isTable
                            kind: "link"
                            text: qsTr("Change…")
                            Accessible.name: qsTr("Change the partition table type")
                            onClicked: overview.changeTable()
                        }
                    }
                }
            }
        }

        ColumnLayout {
            Layout.alignment: Qt.AlignTop
            Layout.fillWidth: true
            spacing: 10

            Text {
                text: qsTr("Partitions in the table")
                font.family: Theme.sans
                font.pixelSize: 18
                font.weight: Font.DemiBold
                color: Theme.text
                Accessible.role: Accessible.Heading
            }

            Rectangle {
                id: table
                Layout.fillWidth: true
                implicitHeight: rows.implicitHeight + 2
                radius: 4
                color: Theme.field
                border.width: 1
                border.color: Theme.line
                clip: true
                readonly property var columns: [0.06, 0.18, 0.2, 0.17, 0.17, 0.12, 0.1]

                component Cell: Text {
                    property int column: 0
                    Layout.preferredWidth: (table.width - 28) * table.columns[column]
                    font.family: Theme.mono
                    font.pixelSize: 13
                    color: Theme.text
                    elide: Text.ElideRight
                }

                ColumnLayout {
                    id: rows
                    x: 1
                    y: 1
                    width: table.width - 2
                    spacing: 0

                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: 34
                        color: Theme.tableHead
                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 14
                            anchors.rightMargin: 14
                            spacing: 0
                            Repeater {
                                model: [qsTr("#"), qsTr("Filesystem"), qsTr("Label"), qsTr("Start sector"),
                                        qsTr("End sector"), qsTr("Size"), qsTr("Status")]
                                delegate: Cell {
                                    required property string modelData
                                    required property int index
                                    column: index
                                    text: modelData
                                    font.pixelSize: 11
                                    font.weight: Font.Medium
                                    font.letterSpacing: 0.6
                                    font.capitalization: Font.AllUppercase
                                    color: Theme.text3
                                    horizontalAlignment: index >= 3 && index <= 5 ? Text.AlignRight : Text.AlignLeft
                                    rightPadding: index >= 3 && index <= 5 ? 12 : 0
                                }
                            }
                        }
                        Rectangle {
                            anchors.bottom: parent.bottom
                            width: parent.width
                            height: 1
                            color: Theme.line
                        }
                    }

                    Repeater {
                        model: overview.result ? overview.result.partitions : []
                        delegate: Rectangle {
                            id: partRow
                            required property var modelData
                            required property int index
                            readonly property bool dim: modelData.status === "extended" || modelData.status === "deleted"
                            Layout.fillWidth: true
                            implicitHeight: 36
                            color: modelData.index === overview.selectedIndex ? Theme.selected
                                 : (rowArea.containsMouse ? Theme.hover : "transparent")
                            Accessible.role: Accessible.Row
                            Accessible.name: (modelData.fs_name || qsTr("Unknown")) + ", " + (modelData.label || "") + ", " + Theme.bytes(modelData.size)

                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 14
                                anchors.rightMargin: 14
                                spacing: 0
                                Cell {
                                    column: 0
                                    text: partRow.modelData.index > 0 ? partRow.modelData.index : "–"
                                    color: Theme.text2
                                }
                                Item {
                                    Layout.preferredWidth: (table.width - 28) * table.columns[1]
                                    implicitHeight: 20
                                    Row {
                                        anchors.verticalCenter: parent.verticalCenter
                                        spacing: 7
                                        Rectangle {
                                            anchors.verticalCenter: parent.verticalCenter
                                            width: 10
                                            height: 10
                                            color: Theme.fsColor(partRow.modelData.fs)
                                        }
                                        Text {
                                            text: partRow.modelData.fs_name || partRow.modelData.type || qsTr("Unknown")
                                            font.family: Theme.sans
                                            font.pixelSize: 13
                                            color: partRow.dim ? Theme.text2 : Theme.text
                                        }
                                    }
                                }
                                Cell {
                                    column: 2
                                    text: partRow.modelData.label || partRow.modelData.name || ""
                                    font.family: Theme.sans
                                    font.weight: Font.Medium
                                    color: partRow.dim ? Theme.text2 : Theme.text
                                }
                                Cell {
                                    column: 3
                                    text: Theme.grouped(partRow.modelData.start)
                                    horizontalAlignment: Text.AlignRight
                                    rightPadding: 12
                                }
                                Cell {
                                    column: 4
                                    text: Theme.grouped(partRow.modelData.end)
                                    horizontalAlignment: Text.AlignRight
                                    rightPadding: 12
                                }
                                Cell {
                                    column: 5
                                    text: Theme.bytes(partRow.modelData.size)
                                    horizontalAlignment: Text.AlignRight
                                    rightPadding: 12
                                }
                                Cell {
                                    column: 6
                                    text: overview.statusLabel(partRow.modelData.status)
                                    font.family: Theme.sans
                                    color: Theme.text2
                                }
                            }
                            Rectangle {
                                anchors.bottom: parent.bottom
                                width: parent.width
                                height: 1
                                color: Theme.lineSoft
                                visible: partRow.index < overview.result.partitions.length - 1
                            }
                            MouseArea {
                                id: rowArea
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: overview.select(partRow.modelData.index)
                                ToolTip.visible: containsMouse && (partRow.modelData.info || "").length > 0
                                ToolTip.delay: 600
                                ToolTip.text: partRow.modelData.info || ""
                            }
                        }
                    }

                    Text {
                        Layout.fillWidth: true
                        Layout.margins: 14
                        visible: overview.result !== null && overview.result.partitions.length === 0
                        text: qsTr("The partition table lists no partitions. If there should be some, the Partitions tab will search for them.")
                        font.family: Theme.sans
                        font.pixelSize: 13
                        color: Theme.text2
                        wrapMode: Text.Wrap
                    }
                }
            }
        }
    }

    RowLayout {
        Layout.fillWidth: true
        Layout.topMargin: 4
        spacing: 10
        SButton {
            text: qsTr("Copy drive report")
            enabled: overview.result !== null
            onClicked: {
                Desktop.copyText(overview.result.report)
                overview.copied()
            }
        }
        Text {
            Layout.fillWidth: true
            text: qsTr("The same facts and partition list as testdisk /list, for a ticket or a forum post.")
            font.family: Theme.sans
            font.pixelSize: 13
            color: Theme.text2
            wrapMode: Text.Wrap
        }
    }
}
