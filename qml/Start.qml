// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick

// Before there is a document.
Item {
    id: start
    required property var app
    readonly property var recent: app.reader.recent
    signal openAsked
    Column {
        anchors.centerIn: parent
        width: Math.min(420, parent.width - 48)
        spacing: 14
        Image { anchors.horizontalCenter: parent.horizontalCenter; source: "qrc:/icon.svg"; sourceSize: Qt.size(72, 72) }
        Text { width: parent.width; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.Wrap; text: qsTr("Open a document, or drop one here"); color: Theme.text; font { pixelSize: 17; weight: Font.DemiBold } }
        PillButton { anchors.horizontalCenter: parent.horizontalCenter; primary: true; text: qsTr("Open…"); onClicked: start.openAsked() }
        Item { width: 1; height: 4; visible: list.count > 0 }
        Repeater {
            id: list
            model: start.recent.slice(0, Math.max(0, Math.min(6, Math.floor((start.height - 250) / 50))))
            Rectangle {
                id: one
                required property string modelData
                width: parent.width
                height: 40
                radius: 10
                color: area.containsMouse ? Theme.hover : Theme.row
                border { width: activeFocus ? 2 : 0; color: Theme.accent }
                activeFocusOnTab: true
                Accessible.role: Accessible.Button
                Accessible.name: file.text
                Accessible.onPressAction: start.app.open(modelData)
                Keys.onReturnPressed: start.app.open(modelData)
                Keys.onSpacePressed: start.app.open(modelData)
                Behavior on color { ColorAnimation { duration: Theme.quick } }
                Glyph { x: 12; anchors.verticalCenter: parent.verticalCenter; size: 17; name: "description"; color: Theme.dim }
                Text { id: file; x: 38; width: Math.min(implicitWidth, parent.width - 50); anchors.verticalCenter: parent.verticalCenter; elide: Text.ElideMiddle; text: one.modelData.split("/").pop(); textFormat: Text.PlainText; color: Theme.text; font.pixelSize: 13 }
                Text { anchors { left: file.right; leftMargin: 10; right: parent.right; rightMargin: 12; verticalCenter: parent.verticalCenter } horizontalAlignment: Text.AlignRight; elide: Text.ElideLeft; text: one.modelData.split("/").slice(-2, -1)[0]; textFormat: Text.PlainText; color: Theme.faint; font.pixelSize: 12 }
                MouseArea { id: area; anchors.fill: parent; hoverEnabled: true; onClicked: start.app.open(one.modelData) }
            }
        }
    }
}
