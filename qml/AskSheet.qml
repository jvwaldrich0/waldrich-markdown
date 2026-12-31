// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick

// A question with up to three answers.
Sheet {
    id: sheet
    property string text
    property string warning
    property string yes
    property string other
    property bool harmful: false // yes loses something
    property bool otherHarmful: false
    property var done: null
    property var otherwise: null
    cardWidth: Theme.px(500)
    light: true
    tint: glyph === "warning" ? Theme.warning : Theme.accent
    first: harmful ? no : end
    // answers: { yes, done, harmful, other, otherwise, otherHarmful }
    function show(title, text, warning, answers, glyph) {
        sheet.glyph = glyph;
        sheet.title = title;
        sheet.text = text;
        sheet.warning = warning;
        sheet.yes = answers.yes;
        sheet.done = answers.done;
        sheet.harmful = answers.harmful ?? false;
        sheet.other = answers.other ?? "";
        sheet.otherHarmful = answers.otherHarmful ?? false;
        sheet.otherwise = answers.otherwise ?? null;
        open = true;
    }
    component Words: Text {
        visible: text !== ""
        width: parent.width
        wrapMode: Text.WrapAtWordBoundaryOrAnywhere
        lineHeight: 1.12
        textFormat: Text.PlainText
        color: Theme.text
        font.pixelSize: Theme.px(13)
    }
    Rectangle { // an address, in whole
        width: parent.width
        height: address.height + 20
        radius: 10
        color: Theme.action
        Words { id: address; x: 12; y: 10; width: parent.width - 24; text: sheet.text; maximumLineCount: 9; elide: Text.ElideRight }
    }
    Words { text: sheet.warning; color: Theme.warning }
    buttons: [
        PillButton { id: end; text: sheet.yes; primary: true; danger: sheet.harmful; onClicked: { sheet.open = false; sheet.done(); } KeyNavigation.left: third.visible ? third : no },
        PillButton { id: third; visible: sheet.other !== ""; danger: sheet.otherHarmful; text: sheet.other; onClicked: { sheet.open = false; sheet.otherwise(); } KeyNavigation.left: no; KeyNavigation.right: end },
        PillButton { id: no; text: qsTr("Cancel"); onClicked: sheet.dismiss(); KeyNavigation.right: third.visible ? third : end }
    ]
}
