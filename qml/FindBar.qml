// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick

Item {
    id: bar
    required property var page
    property bool open: false
    property bool cased: false
    height: shown * (14 + Theme.px(34))
    property real shown: open ? 1 : 0
    visible: shown > 0
    enabled: open
    clip: true
    opacity: shown
    Behavior on shown { NumberAnimation { duration: Theme.calm; easing.type: Easing.OutCubic } }

    function show() {
        const picked = page.selectedText(200);
        open = true;
        if (picked)
            what.text = picked;
        what.input.forceActiveFocus();
        what.input.selectAll();
        page.look(what.text, cased, false);
    }
    function hide() {
        open = false;
        page.stopLooking();
        page.forceActiveFocus();
    }
    function step(by) { open ? page.step(by) : show(); }
    onCasedChanged: page.look(what.text, cased, true)

    Keys.onEscapePressed: hide()
    Row {
        x: 12
        y: 4
        width: parent.width - 24
        spacing: 4
        TextBox {
            id: what
            width: parent.width - options.width - 4
            implicitHeight: Theme.px(34)
            radius: 10
            hint: qsTr("Find")
            atRight: false
            room: count.visible ? count.width + 8 : 0
            onEdited: bar.page.look(text, bar.cased, true)
            input.Keys.onReturnPressed: event => bar.step(event.modifiers & Qt.ShiftModifier ? -1 : 1)
            input.Keys.onEnterPressed: bar.step(1)
            input.Keys.onDownPressed: bar.step(1)
            input.Keys.onUpPressed: bar.step(-1)
            Text {
                id: count
                visible: what.text !== ""
                anchors { right: parent.right; rightMargin: 10; verticalCenter: parent.verticalCenter }
                color: !bar.page.searching && !bar.page.matches ? Theme.danger : Theme.dim
                font { pixelSize: Theme.px(11); features: ({ "tnum": 1 }) }
                function number(n) { return n.toLocaleString(Qt.locale(), "f", 0); }
                text: bar.page.searching ? "…" : !bar.page.matches ? qsTr("not found") : qsTr("%1 of %2").arg(number(bar.page.match)).arg(number(bar.page.matches))
                Accessible.role: Accessible.StaticText
                Accessible.name: text
            }
        }
        Row {
            id: options
            spacing: 1
            anchors.verticalCenter: parent.verticalCenter
            GlyphButton { glyph: "match-case"; label: qsTr("Capital letters matter"); active: bar.cased; onClicked: bar.cased = !bar.cased }
            GlyphButton { glyph: "arrow-upward"; label: qsTr("The one before"); onClicked: bar.step(-1) }
            GlyphButton { glyph: "arrow-downward"; label: qsTr("The next one"); onClicked: bar.step(1) }
            GlyphButton { glyph: "close"; label: qsTr("Close"); onClicked: bar.hide() }
        }
    }
}
