pragma ComponentBehavior: Bound
// Deep scan → File types: PhotoRec's formats in Salvor's categories, with All, None
// and PhotoRec's own defaults, and a filter that finds a format by its extension or
// description. A format can sit in several categories (riff is AVI, WAV and CDR);
// choosing it in one chooses it everywhere. The choice can be kept as the user's own
// usual one, and read from or written to PhotoRec's photorec.cfg.
import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import Salvor
import "photorec.mjs" as Cfg

ColumnLayout {
    id: picker
    // Engine.formats and Engine.formatCategories.
    property var formats: []
    property var categories: []
    // Chosen formats by index: { 12: true, ... }.
    property var chosen: ({})
    // Categories shown open, by id.
    property var open: ({})
    property string filter: ""
    spacing: 10

    readonly property int count: Object.keys(chosen).length
    readonly property bool defaults: {
        const c = chosen
        return formats.length > 0 && formats.every(f => (c[f.index] === true) === f.default)
    }
    // The user's own usual choice, as photorec.cfg lines; "" when they haven't kept one.
    readonly property string savedDefault: AppSettings.scanFormats
    readonly property bool mine: savedDefault.length > 0 && formats.length > 0 && cfgText() === savedDefault
    // A line under the buttons after an import or export, and whether it's a problem.
    property string note: ""
    property bool noteBad: false
    // The formats of each category, by id.
    readonly property var byCategory: {
        const map = {}
        for (const cat of categories)
            map[cat.id] = []
        for (const f of formats) {
            for (const id of f.categories) {
                if (map[id] === undefined)
                    map[id] = []
                map[id].push(f)
            }
        }
        return map
    }
    readonly property var matches: {
        const words = filter.trim().toLowerCase().split(/\s+/).filter(w => w.length > 0)
        if (words.length === 0)
            return []
        return formats.filter(f => {
            const text = (f.extension + " " + f.description).toLowerCase()
            return words.every(w => text.indexOf(w) >= 0)
        })
    }

    // Chosen indexes, in PhotoRec's order, for deep_scan.
    function chosenIndexes() {
        return formats.filter(f => chosen[f.index] === true).map(f => f.index)
    }
    function useDefaults() {
        const c = {}
        for (const f of formats) {
            if (f.default)
                c[f.index] = true
        }
        chosen = c
    }
    function setAll(on) {
        const c = {}
        if (on) {
            for (const f of formats)
                c[f.index] = true
        }
        chosen = c
    }
    function setSome(list, on) {
        const c = Object.assign({}, chosen)
        for (const f of list) {
            if (on)
                c[f.index] = true
            else
                delete c[f.index]
        }
        chosen = c
    }
    function chosenIn(list) {
        const c = chosen
        return list.reduce((n, f) => n + (c[f.index] === true ? 1 : 0), 0)
    }
    function toggleOpen(id) {
        const o = Object.assign({}, open)
        o[id] = !o[id]
        open = o
    }

    // The choice as photorec.cfg (photorec.mjs).
    function cfgText() {
        return Cfg.cfgText(formats, chosen)
    }
    // Chooses formats from photorec.cfg text; returns how many lines named a format.
    function applyCfg(text) {
        const r = Cfg.applyCfg(formats, text)
        chosen = r.chosen
        return r.named
    }
    function useMine() {
        applyCfg(savedDefault)
    }
    function keepAsMine() {
        AppSettings.scanFormats = cfgText()
        note = ""
    }
    function forgetMine() {
        AppSettings.scanFormats = ""
        note = ""
    }
    function importCfg(path) {
        const text = Desktop.readText(path)
        const named = text.length > 0 ? applyCfg(text) : 0
        if (named === 0) {
            noteBad = true
            note = qsTr("%1 doesn't name any of PhotoRec's file types, so nothing changed.").arg(Desktop.fileName(path))
            return
        }
        noteBad = false
        note = qsTr("Read %1: %2 of %3 types chosen.", "", formats.length).arg(Desktop.fileName(path)).arg(count).arg(formats.length)
    }
    function exportCfg(path) {
        if (Desktop.writeText(path, cfgText())) {
            noteBad = false
            note = qsTr("Saved %1.").arg(path)
        } else {
            noteBad = true
            note = qsTr("Couldn't write %1. Try another folder.").arg(path)
        }
    }

    onFormatsChanged: {
        if (formats.length > 0 && count === 0) {
            if (savedDefault.length > 0)
                useMine()
            else
                useDefaults()
        }
    }

    // One format: its checkbox, extension and description.
    component FormatBox: AbstractButton {
        id: box
        HandCursor {}
        property var format: ({})
        readonly property bool on: picker.chosen[format.index] === true
        Layout.fillWidth: true
        hoverEnabled: true
        padding: 4
        leftPadding: 6
        rightPadding: 6
        Accessible.role: Accessible.CheckBox
        Accessible.name: format.extension + ", " + format.description
        Accessible.checked: on
        onClicked: picker.setSome([format], !on)
        background: Rectangle {
            radius: 3
            color: box.hovered ? Theme.hover : "transparent"
            border.width: box.visualFocus ? 2 : 0
            border.color: Theme.focus
        }
        contentItem: RowLayout {
            spacing: 8
            Rectangle {
                implicitWidth: 14
                implicitHeight: 14
                radius: 3
                color: box.on ? Theme.text : Theme.field
                border.width: 1
                border.color: Theme.buttonLine
                Glyph {
                    anchors.centerIn: parent
                    visible: box.on
                    name: "check"
                    size: 10
                    color: Theme.surface
                }
            }
            Text {
                Layout.preferredWidth: 52
                text: box.format.extension
                font.family: Theme.mono
                font.pixelSize: 12
                color: Theme.text
                elide: Text.ElideRight
            }
            Text {
                Layout.fillWidth: true
                text: box.format.description || qsTr("(no description)")
                font.family: Theme.sans
                font.pixelSize: 12
                color: Theme.text2
                elide: Text.ElideRight
            }
        }
    }

    // ---- summary and the quick choices ------------------------------------------------
    Text {
        Layout.fillWidth: true
        text: picker.formats.length === 0 ? qsTr("Asking PhotoRec for its file types…")
            : picker.mine ? qsTr("Your usual choice: %1 of %2 types", "", picker.formats.length).arg(picker.count).arg(picker.formats.length)
            : picker.defaults ? qsTr("PhotoRec's usual choice: %1 of %2 types", "", picker.formats.length).arg(picker.count).arg(picker.formats.length)
            : qsTr("%1 of %2 types chosen", "", picker.formats.length).arg(picker.count).arg(picker.formats.length)
        font.family: Theme.sans
        font.pixelSize: 13
        color: picker.count === 0 && picker.formats.length > 0 ? Theme.danger : Theme.text2
        wrapMode: Text.Wrap
    }
    Flow {
        Layout.fillWidth: true
        spacing: 6
        SButton {
            kind: "quiet"
            text: qsTr("All")
            enabled: picker.formats.length > 0
            onClicked: picker.setAll(true)
        }
        SButton {
            kind: "quiet"
            text: qsTr("None")
            enabled: picker.formats.length > 0
            onClicked: picker.setAll(false)
        }
        SButton {
            kind: "quiet"
            text: qsTr("PhotoRec's usual")
            enabled: picker.formats.length > 0 && !picker.defaults
            onClicked: picker.useDefaults()
        }
        SButton {
            kind: "quiet"
            visible: picker.savedDefault.length > 0
            text: qsTr("Your usual")
            enabled: picker.formats.length > 0 && !picker.mine
            onClicked: picker.useMine()
        }
        SButton {
            kind: "quiet"
            text: picker.savedDefault.length > 0 ? qsTr("Make this your usual") : qsTr("Keep this as your usual")
            enabled: picker.formats.length > 0 && !picker.mine && !picker.defaults
            onClicked: picker.keepAsMine()
        }
        SButton {
            kind: "quiet"
            visible: picker.savedDefault.length > 0
            text: qsTr("Forget your usual")
            onClicked: picker.forgetMine()
        }
        SButton {
            kind: "quiet"
            text: qsTr("Read photorec.cfg…")
            enabled: picker.formats.length > 0
            onClicked: cfgOpen.open()
        }
        SButton {
            kind: "quiet"
            text: qsTr("Save as photorec.cfg…")
            enabled: picker.formats.length > 0
            onClicked: cfgSave.open()
        }
    }
    Text {
        Layout.fillWidth: true
        visible: picker.note.length > 0
        text: picker.note
        font.family: Theme.sans
        font.pixelSize: 12
        color: picker.noteBad ? Theme.danger : Theme.text2
        wrapMode: Text.Wrap
    }

    FileDialog {
        id: cfgOpen
        title: qsTr("Read file types from photorec.cfg")
        nameFilters: [qsTr("PhotoRec settings (photorec.cfg .photorec.cfg *.cfg)"), qsTr("All files (*)")]
        currentFolder: Desktop.fileUrl(Desktop.homeFolder())
        onAccepted: picker.importCfg(Desktop.localPath(selectedFile))
    }
    FileDialog {
        id: cfgSave
        title: qsTr("Save the file types as photorec.cfg")
        fileMode: FileDialog.SaveFile
        defaultSuffix: "cfg"
        selectedFile: Desktop.fileUrl(Desktop.joinPath(Desktop.homeFolder(), "photorec.cfg"))
        nameFilters: [qsTr("PhotoRec settings (*.cfg)"), qsTr("All files (*)")]
        onAccepted: picker.exportCfg(Desktop.localPath(selectedFile))
    }

    TextField {
        id: filterField
        Layout.fillWidth: true
        Layout.maximumWidth: 420
        placeholderText: qsTr("Find a type, e.g. “mkv” or “canon”")
        font.family: Theme.sans
        font.pixelSize: 13
        color: Theme.text
        selectionColor: Theme.accent
        selectedTextColor: "#FFFFFF"
        leftPadding: 10
        onTextChanged: picker.filter = text
        Accessible.name: qsTr("Find a file type")
        background: Rectangle {
            radius: 4
            color: Theme.field
            border.width: filterField.activeFocus ? 2 : 1
            border.color: filterField.activeFocus ? Theme.focus : Theme.inputLine
        }
    }

    // ---- found by the filter ---------------------------------------------------------------
    Rectangle {
        Layout.fillWidth: true
        visible: picker.filter.trim().length > 0
        implicitHeight: found.implicitHeight + 16
        radius: 4
        color: Theme.field
        border.width: 1
        border.color: Theme.line

        GridLayout {
            id: found
            x: 8
            y: 8
            width: parent.width - 16
            columns: Math.max(1, Math.floor(width / 300))
            columnSpacing: 8
            rowSpacing: 0
            Text {
                visible: picker.matches.length === 0
                text: qsTr("No file type matches “%1”.").arg(picker.filter.trim())
                font.family: Theme.sans
                font.pixelSize: 13
                color: Theme.text2
            }
            Repeater {
                model: picker.matches
                delegate: FormatBox {
                    required property var modelData
                    format: modelData
                }
            }
        }
    }

    // ---- by category ---------------------------------------------------------------------
    Rectangle {
        Layout.fillWidth: true
        visible: picker.filter.trim().length === 0 && picker.formats.length > 0
        implicitHeight: rows.implicitHeight + 2
        radius: 4
        color: Theme.field
        border.width: 1
        border.color: Theme.line
        clip: true

        ColumnLayout {
            id: rows
            x: 1
            y: 1
            width: parent.width - 2
            spacing: 0

            Repeater {
                model: picker.categories.filter(c => (picker.byCategory[c.id] || []).length > 0)
                delegate: ColumnLayout {
                    id: category
                    required property var modelData
                    required property int index
                    readonly property var list: picker.byCategory[modelData.id] || []
                    readonly property int on: picker.chosenIn(list)
                    readonly property bool isOpen: picker.open[modelData.id] === true
                    Layout.fillWidth: true
                    spacing: 0

                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: 1
                        visible: category.index > 0
                        color: Theme.lineSoft
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        Layout.leftMargin: 12
                        Layout.rightMargin: 6
                        Layout.topMargin: 4
                        Layout.bottomMargin: 4
                        spacing: 8

                        CheckBox {
                            id: whole
                            HandCursor {}
                            padding: 0
                            tristate: true
                            checkState: category.on === 0 ? Qt.Unchecked
                                : category.on === category.list.length ? Qt.Checked : Qt.PartiallyChecked
                            nextCheckState: function() {
                                return checkState === Qt.Checked ? Qt.Unchecked : Qt.Checked
                            }
                            onClicked: picker.setSome(category.list, checkState === Qt.Checked)
                            Accessible.name: category.modelData.title
                            indicator: Rectangle {
                                implicitWidth: 16
                                implicitHeight: 16
                                y: (whole.height - height) / 2
                                radius: 3
                                color: whole.checkState !== Qt.Unchecked ? Theme.text : Theme.field
                                border.width: whole.visualFocus ? 2 : 1
                                border.color: whole.visualFocus ? Theme.focus : Theme.buttonLine
                                Glyph {
                                    anchors.centerIn: parent
                                    visible: whole.checkState === Qt.Checked
                                    name: "check"
                                    size: 12
                                    color: Theme.surface
                                }
                                Rectangle {
                                    anchors.centerIn: parent
                                    visible: whole.checkState === Qt.PartiallyChecked
                                    width: 8
                                    height: 2
                                    color: Theme.surface
                                }
                            }
                            contentItem: Text {
                                leftPadding: whole.indicator.width + 10
                                text: category.modelData.title
                                font.family: Theme.sans
                                font.pixelSize: 14
                                color: Theme.text
                                verticalAlignment: Text.AlignVCenter
                            }
                        }
                        Item { Layout.fillWidth: true }
                        Text {
                            text: qsTr("%1 of %2").arg(category.on).arg(category.list.length)
                            font.family: Theme.mono
                            font.pixelSize: 12
                            color: Theme.text3
                        }
                        AbstractButton {
                            id: expand
                            HandCursor {}
                            implicitWidth: 30
                            implicitHeight: 28
                            hoverEnabled: true
                            Accessible.role: Accessible.Button
                            Accessible.name: category.isOpen ? qsTr("Hide the %1 types").arg(category.modelData.title)
                                                             : qsTr("Show the %1 types").arg(category.modelData.title)
                            onClicked: picker.toggleOpen(category.modelData.id)
                            background: Rectangle {
                                radius: 3
                                color: expand.hovered ? Theme.hover : "transparent"
                                border.width: expand.visualFocus ? 2 : 0
                                border.color: Theme.focus
                            }
                            contentItem: Item {
                                Glyph {
                                    anchors.centerIn: parent
                                    name: "chevron"
                                    size: 14
                                    color: Theme.text2
                                    rotation: category.isOpen ? 90 : 0
                                }
                            }
                        }
                    }

                    Loader {
                        Layout.fillWidth: true
                        Layout.leftMargin: 34
                        Layout.rightMargin: 10
                        Layout.bottomMargin: 8
                        active: category.isOpen
                        visible: active
                        sourceComponent: GridLayout {
                            columns: Math.max(1, Math.floor(width / 300))
                            columnSpacing: 8
                            rowSpacing: 0
                            Repeater {
                                model: category.list
                                delegate: FormatBox {
                                    required property var modelData
                                    format: modelData
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}
