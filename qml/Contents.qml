// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick

// The headings: beside the text where there is room, over it where there isn't.
Item {
    id: panel
    required property var app
    property bool over: false
    readonly property var outline: app.reader.outline
    readonly property bool open: outline.count > 0 && app.some && (app.wide ? app.contents : over)
    readonly property int room: Theme.px(236)
    readonly property real taken: app.wide || beside ? shown * (room + 4) : 0 // from the text
    property bool beside: app.wide // as it was when it began to close
    property real shown: open ? 1 : 0
    Behavior on shown { NumberAnimation { duration: Theme.calm; easing.type: Easing.OutCubic } }
    onShownChanged: if (shown === 0 || shown === 1) beside = app.wide
    x: 0
    width: app.width
    visible: shown > 0
    clip: true

    MouseArea { anchors.fill: parent; enabled: panel.over && !panel.app.wide; visible: enabled; onPressed: panel.over = false; onWheel: {} }
    Rectangle {
        x: 8 - (1 - panel.shown) * (panel.room + 12)
        width: panel.room
        height: parent.height
        radius: 10
        color: panel.app.wide ? "transparent" : Theme.popup
        border.width: panel.app.wide ? 0 : 1
        border.color: Theme.line
        ListView {
            id: list
            anchors { fill: parent; margins: 4 }
            clip: true
            model: panel.outline
            boundsBehavior: Flickable.StopAtBounds
            currentIndex: panel.app.reader.section
            highlightMoveDuration: Theme.calm
            highlightResizeDuration: 0
            highlight: Rectangle { radius: 8; color: Qt.alpha(Theme.accent, 0.18) }
            onCurrentIndexChanged: if (currentIndex >= 0) positionViewAtIndex(currentIndex, ListView.Contain)
            Accessible.role: Accessible.List
            Accessible.name: qsTr("Contents")
            delegate: Item {
                id: head
                required property int index
                required property string name
                required property int level
                width: ListView.view.width
                height: Theme.px(30)
                Accessible.role: Accessible.ListItem
                Accessible.name: name
                Accessible.onPressAction: go()
                function go() { panel.app.reader.toHead(index); panel.over = false; panel.app.page.forceActiveFocus(); }
                Rectangle { anchors.fill: parent; radius: 8; color: area.containsMouse ? Theme.hover : "transparent"; Behavior on color { ColorAnimation { duration: Theme.quick } } }
                Text {
                    anchors { fill: parent; leftMargin: 10 + (head.level - 1) * 12; rightMargin: 8 }
                    verticalAlignment: Text.AlignVCenter
                    elide: Text.ElideRight
                    text: head.name
                    textFormat: Text.PlainText
                    color: head.ListView.isCurrentItem || head.level === 1 ? Theme.text : Theme.dim
                    font { pixelSize: Theme.px(13); weight: head.level === 1 ? Font.DemiBold : Font.Normal }
                }
                MouseArea { id: area; anchors.fill: parent; hoverEnabled: true; onClicked: head.go() }
            }
        }
    }
}
