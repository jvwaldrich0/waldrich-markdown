// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick

// What the person should know about the document.
Item {
    id: bar
    required property var app
    readonly property string what: app.reader.gone ? "gone" : app.reader.blocked > 0 && app.reader.blocked !== hidden ? "images" : ""
    property int hidden: 0 // how many were waiting when it was closed
    readonly property var all: ({
        gone: { text: qsTr("The file isn't there any more. This is how it was."), glyph: "warning", serious: true },
        images: { text: app.reader.blocked === 1 ? qsTr("An image from outside wasn't loaded. Loading it tells its server that you read this.") : qsTr("%1 images from outside weren't loaded. Loading them tells their servers that you read this.").arg(app.reader.blocked), glyph: "public", yes: qsTr("Show"), run: () => app.reader.allowImages() }
    })
    Connections { target: bar.app.reader; function onPathChanged() { bar.hidden = 0; } }
    property var now: ({})
    onWhatChanged: if (what) now = all[what] ?? {}
    onAllChanged: if (what) now = all[what] ?? {}
    property real shown: what ? 1 : 0
    Behavior on shown { NumberAnimation { duration: Theme.calm; easing.type: Easing.OutCubic } }
    height: shown * (card.height + 6)
    visible: shown > 0
    opacity: shown
    clip: true
    Rectangle {
        id: card
        x: 12
        width: parent.width - 24
        height: flow.height + 14
        radius: 12
        readonly property color tint: bar.now.serious ? Theme.danger : Theme.accent
        color: Qt.alpha(tint, Theme.dark ? 0.16 : 0.12)
        border.color: Qt.alpha(tint, 0.35)
        Accessible.role: Accessible.AlertMessage
        Accessible.name: bar.now.text ?? ""
        Glyph { id: sign; x: 12; y: 7 + (Theme.px(28) - height) / 2; size: Theme.px(16); name: bar.now.glyph ?? ""; color: card.tint }
        Flow {
            id: flow
            x: 20 + Theme.px(16)
            y: 7
            width: parent.width - x - 8
            spacing: 6
            Text {
                // beside the buttons when there is room, else above them
                readonly property real rest: flow.width - buttons.width - 6
                width: rest > Theme.px(220) ? rest : flow.width
                height: Math.max(Theme.px(28), implicitHeight)
                verticalAlignment: Text.AlignVCenter
                wrapMode: Text.Wrap
                text: bar.now.text ?? ""
                textFormat: Text.PlainText
                color: Theme.text
                font.pixelSize: Theme.px(13)
            }
            Row {
                id: buttons
                spacing: 6
                PillButton { visible: !!bar.now.yes; implicitHeight: Theme.px(28); text: bar.now.yes ?? ""; onClicked: bar.now.run() }
                GlyphButton { visible: bar.what === "images"; glyph: "close"; label: qsTr("Close"); onClicked: bar.hidden = bar.app.reader.blocked }
            }
        }
    }
}
