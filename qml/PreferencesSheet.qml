// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick

Sheet {
    id: sheet
    required property var app
    glyph: "settings"
    light: true
    title: qsTr("Preferences")
    subtitle: "Markdown " + Qt.application.version
    component Choice: Item {
        property string text
        default property alias content: end.data
        width: parent.width
        height: Theme.px(34)
        Text { anchors { left: parent.left; right: end.left; rightMargin: 12; verticalCenter: parent.verticalCenter } elide: Text.ElideRight; text: parent.text; color: Theme.text; font.pixelSize: Theme.px(13) }
        Row { id: end; spacing: 6; anchors { right: parent.right; verticalCenter: parent.verticalCenter } }
    }
    Choice { text: qsTr("Text as wide as the window"); Toggle { label: parent.parent.text; on: sheet.app.full; onToggled: on => sheet.app.full = on } }
    Choice { text: qsTr("Ask before a web page opens"); Toggle { label: parent.parent.text; on: sheet.app.asks; onToggled: on => sheet.app.asks = on } }
    Choice { text: qsTr("Remember recent documents"); Toggle { label: parent.parent.text; on: sheet.app.reader.remembers; onToggled: on => sheet.app.reader.remembers = on } }
    Choice {
        text: qsTr("Size of the letters")
        GlyphButton { glyph: "remove"; label: qsTr("Smaller"); onClicked: sheet.app.zoom(-1) }
        Text { width: Theme.px(24); height: Theme.px(28); horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter; text: sheet.app.fontSize; color: Theme.text; font.pixelSize: Theme.px(13) }
        GlyphButton { glyph: "add"; label: qsTr("Larger"); onClicked: sheet.app.zoom(1) }
    }
    buttons: PillButton { primary: true; text: qsTr("Done"); onClicked: sheet.open = false }
}
