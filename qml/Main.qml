// SPDX-License-Identifier: GPL-3.0-or-later
import QtCore
import QtQuick
import QtQuick.Dialogs
import QtQuick.Window

Window {
    id: window
    required property Reader reader
    readonly property alias page: page
    property bool full: false // the text is as wide as the window
    property bool asks: true // before a web page opens
    property int fontSize: 16
    property bool contents: true // the panel, where there is room
    readonly property bool some: reader.path !== ""
    readonly property bool wide: width >= Theme.px(860)
    readonly property bool filled: visibility === Window.Maximized || visibility === Window.FullScreen
    readonly property bool whole: visibility === Window.FullScreen
    readonly property bool sheetOpen: [ask, preferences, picker].some(s => s.open)
    property int was: Window.Windowed // before it was the full screen

    flags: Qt.Window | Qt.FramelessWindowHint
    color: "transparent"
    title: (some ? reader.title + " — " : "") + "Markdown"
    visible: true
    width: 1000
    height: 760
    minimumWidth: Math.max(360, Theme.px(360))
    minimumHeight: Math.max(320, Math.min(Theme.px(320), Screen.desktopAvailableHeight * 0.9))

    Settings {
        property alias full: window.full
        property alias asks: window.asks
        property alias fontSize: window.fontSize
        property alias contents: window.contents
    }

    function zoom(by) { fontSize = by ? Math.max(9, Math.min(48, fontSize + by)) : 16; }
    function toFull(on) {
        if (on === whole)
            return;
        if (on) {
            was = visibility;
            showFullScreen();
        } else {
            was === Window.Maximized ? showMaximized() : showNormal();
        }
    }
    function toggleContents() {
        if (wide)
            contents = !contents;
        else
            drawer.over = !drawer.over;
    }
    function why(what, name) {
        const all = {
            missing: qsTr("There is no such file."), denied: qsTr("You aren't allowed to read this file."), notfile: qsTr("This isn't a file that holds text."), big: qsTr("The file is bigger than 256 MB."),
            memory: qsTr("The file needs more memory than there is."), remote: qsTr("Only files on this computer can be opened."), editor: qsTr("No text editor was found.")
        };
        return (name ? name + ": " : "") + (all[what] ?? qsTr("It didn't work."));
    }
    function shorter(text) { return text.length > 420 ? text.slice(0, 300) + " … " + text.slice(-110) : text; }
    function askOutside(kind, address, name) {
        const copy = { other: qsTr("Copy the address"), otherwise: () => { reader.copyText(address); note.show(qsTr("Copied")); } }, inside = { other: qsTr("Show in the folder"), otherwise: () => reader.showFolder(address) };
        const go = () => reader.openOutside(address);
        if (kind === "web" && !asks && !address.startsWith("mailto:"))
            go();
        else if (kind === "web" && address.startsWith("mailto:"))
            ask.show(qsTr("Write an e-mail?"), shorter(address.slice(7)), "", Object.assign({ yes: qsTr("Write"), done: go }, copy), "link");
        else if (kind === "web")
            ask.show(qsTr("Open a page of %1?").arg(name), shorter(address), "", Object.assign({ yes: qsTr("Open in the browser"), done: go }, copy), "public");
        else if (kind === "folder")
            ask.show(qsTr("Open this folder?"), shorter(address), "", Object.assign({ yes: qsTr("Open"), done: go }, copy), "folder");
        else if (kind === "file")
            ask.show(qsTr("Open %1 in another program?").arg(name), shorter(address), "", Object.assign({ yes: qsTr("Open"), done: go }, inside), "open-in-new");
        else if (kind === "disk")
            ask.show(qsTr("Leave this disk?"), shorter(address), qsTr("It is on another disk, that may be on another computer. Nothing there was touched yet."), Object.assign({ yes: qsTr("Open"), done: go }, copy), "warning");
        else
            ask.show(qsTr("%1 can run").arg(name), shorter(address), qsTr("It is a program, or a file that starts one, so it isn't opened from here."), { yes: qsTr("Show in the folder"), done: inside.otherwise, other: copy.other, otherwise: copy.otherwise }, "warning");
    }
    function recentMenu(at) {
        const all = reader.recent;
        picker.show(all.map(p => ({ name: p.split("/").pop(), symbol: p.split("/").slice(-2, -1)[0] })).concat([{ name: qsTr("Forget these"), glyph: "delete", line: true }]), -1, i => i < all.length ? open(all[i]) : reader.forgetRecent(), at, qsTr("Recent documents"));
    }
    function open(path) { reader.open("file://" + path.split("/").map(encodeURIComponent).join("/")); }
    function pageMenu(at, link, image, code) {
        const where = link >= 0 ? reader.address(link) : "", all = [
            { name: qsTr("Copy"), symbol: "Ctrl+C", glyph: "content-copy", off: !page.selected, act: () => page.copy() },
            { name: qsTr("Select everything"), symbol: "Ctrl+A", glyph: "check", act: () => page.selectAll() }
        ];
        if (code >= 0)
            all.unshift({ name: qsTr("Copy the code"), glyph: "content-copy", act: () => page.copyCode(code) });
        if (where)
            all.unshift({ name: qsTr("Open the link"), glyph: "link", act: () => Qt.callLater(() => reader.follow(link)) }, { name: qsTr("Copy the address"), glyph: "content-copy", act: () => { reader.copyText(where); note.show(qsTr("Copied")); } });
        all.push({ name: qsTr("Back"), symbol: "Alt+←", glyph: "arrow-back", line: true, off: !reader.canBack, act: () => reader.back() }, { name: qsTr("Forward"), symbol: "Alt+→", glyph: "arrow-forward", off: !reader.canForward, act: () => reader.forward() });
        picker.show(all, -1, i => all[i].act(), at);
    }
    function menu(at) {
        const all = [
            { name: qsTr("Open…"), symbol: "Ctrl+O", glyph: "folder-open", act: () => dialog.show() },
            { name: qsTr("Recent…"), symbol: "Ctrl+R", glyph: "history", off: !reader.recent.length, act: () => Qt.callLater(recentMenu, at) },
            { name: qsTr("Edit"), symbol: "Ctrl+E", glyph: "edit", off: !some, act: () => reader.openEditor() },
            { name: qsTr("Load again"), symbol: "F5", glyph: "refresh", off: !some, act: () => reader.reload() },
            { name: qsTr("Show in the folder"), glyph: "folder", off: !some, act: () => reader.showFolder(reader.path) },
            { name: qsTr("Contents"), symbol: "F9", glyph: "toc", line: true, off: !reader.outline.count, act: () => toggleContents() },
            { name: qsTr("Find"), symbol: "Ctrl+F", glyph: "search", off: !some, act: () => find.show() },
            { name: qsTr("Larger"), symbol: "Ctrl++", glyph: "zoom-in", line: true, act: () => zoom(1) },
            { name: qsTr("Smaller"), symbol: "Ctrl+-", glyph: "zoom-out", act: () => zoom(-1) },
            { name: qsTr("Full screen"), symbol: "F11", glyph: "fullscreen", act: () => toFull(!whole) },
            { name: qsTr("Preferences"), symbol: "Ctrl+,", glyph: "settings", line: true, act: () => preferences.open = true }
        ];
        picker.show(all, -1, i => all[i].act(), at);
    }

    onSheetOpenChanged: if (!sheetOpen) Qt.callLater(() => { if (!sheetOpen) page.forceActiveFocus(); })
    onWideChanged: drawer.over = false
    Component.onCompleted: page.forceActiveFocus()

    Connections {
        target: window.reader
        function onUnopened(name, what) { note.show(window.why(what, name), "error"); }
        function onAsked(kind, address, name) { window.askOutside(kind, address, name); }
        function onRefused(address) { note.show(qsTr("This kind of link isn't opened: %1").arg(address.length > 90 ? address.slice(0, 90) + "…" : address), "error"); }
        function onLost(name) { note.show(qsTr("The link leads nowhere: %1").arg(name), "error"); }
    }
    Frame { id: frame; window: window; radius: 12 }
    Loader {
        id: dialog
        active: false
        function show() { active = true; item.currentFolder = window.reader.folder(); item.open(); }
        sourceComponent: FileDialog { title: qsTr("Open a document"); nameFilters: [qsTr("Markdown") + " (*.md *.markdown *.mdown *.mkd *.mkdn *.mdwn *.mdx)", qsTr("All files") + " (*)"]; onAccepted: window.reader.open(selectedFile) }
    }

    component Key: Shortcut { enabled: !window.sheetOpen }
    Shortcut { sequences: ["Ctrl+Q", "Ctrl+W"]; onActivated: window.close() }
    Key { sequence: "Ctrl+O"; onActivated: dialog.show() }
    Key { sequence: "Ctrl+R"; onActivated: if (window.reader.recent.length) window.recentMenu() }
    Key { sequence: "Ctrl+E"; onActivated: window.reader.openEditor() }
    Key { sequence: "F5"; onActivated: window.reader.reload() }
    Key { sequences: ["Alt+Left", "Back"]; onActivated: window.reader.back() }
    Key { sequences: ["Alt+Right", "Forward"]; onActivated: window.reader.forward() }
    Key { sequence: "F9"; onActivated: window.toggleContents() }
    Key { sequence: "Ctrl+F"; onActivated: find.show() }
    Key { sequences: ["F3", "Ctrl+G"]; onActivated: find.step(1) }
    Key { sequences: ["Shift+F3", "Ctrl+Shift+G"]; onActivated: find.step(-1) }
    Key { sequences: ["Ctrl++", "Ctrl+="]; onActivated: window.zoom(1) }
    Key { sequence: "Ctrl+-"; onActivated: window.zoom(-1) }
    Key { sequence: "Ctrl+0"; onActivated: window.zoom(0) }
    Key { sequence: "Alt+Z"; onActivated: window.full = !window.full }
    Key { sequence: "Ctrl+,"; onActivated: preferences.open = true }
    Key { sequence: "F11"; onActivated: window.toFull(!window.whole) }
    Key { sequence: "F10"; onActivated: window.menu(Qt.point(window.width, 16 + Theme.px(28))) }
    Key { sequence: "Escape"; enabled: !window.sheetOpen && (find.open || drawer.over || (window.whole && !page.activeFocus)); onActivated: drawer.over ? drawer.over = false : find.open ? find.hide() : window.toFull(false) }

    Rectangle {
        anchors.fill: parent
        radius: window.filled ? 0 : 12
        color: Theme.glass(frame.blur)
        border.width: window.filled ? 0 : 1
        border.color: Theme.dark ? Qt.rgba(1, 1, 1, 0.13) : Qt.rgba(0, 0, 0, 0.1)
    }
    MouseArea { // any empty spot moves the window
        anchors.fill: parent
        property point from
        onPressed: mouse => { from = Qt.point(mouse.x, mouse.y); }
        onPositionChanged: mouse => {
            if (pressed && Math.hypot(mouse.x - from.x, mouse.y - from.y) > 5)
                window.startSystemMove();
        }
        onDoubleClicked: mouse => {
            if (mouse.y < 20 + Theme.px(28) && !window.whole)
                window.filled ? window.showNormal() : window.showMaximized();
        }
    }

    WindowButtons { x: 18; y: 3.5 + Theme.px(14); window: window; visible: !window.whole }
    Row {
        id: travel
        x: window.whole ? 12 : 86
        y: 10
        spacing: 2
        GlyphButton { glyph: "arrow-back"; label: qsTr("Back"); enabled: window.reader.canBack; onClicked: window.reader.back() }
        GlyphButton { glyph: "arrow-forward"; label: qsTr("Forward"); enabled: window.reader.canForward; onClicked: window.reader.forward() }
    }
    Text {
        id: name
        readonly property real from: travel.x + travel.width + 10
        readonly property real room: tools.x - 10 - from
        // in the middle of the window, or of the room that is left
        x: Math.max(from, Math.min((window.width - width) / 2, from + room - width))
        y: 10
        height: Theme.px(28)
        width: Math.min(implicitWidth, room)
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideMiddle
        text: window.some ? window.reader.title : "Markdown"
        textFormat: Text.PlainText
        color: Theme.text
        font { pixelSize: Theme.px(13); weight: Font.DemiBold }
    }
    Row {
        id: tools
        anchors { right: parent.right; rightMargin: 12 }
        y: 10
        spacing: 2
        GlyphButton { glyph: "toc"; label: qsTr("Contents"); visible: window.reader.outline.count > 0; active: drawer.open; onClicked: window.toggleContents() }
        GlyphButton { glyph: "search"; label: qsTr("Find"); visible: window.some; active: find.open; onClicked: find.open ? find.hide() : find.show() }
        GlyphButton { glyph: "edit"; label: qsTr("Edit"); visible: window.some; onClicked: window.reader.openEditor() }
        GlyphButton { glyph: "more-horiz"; label: qsTr("More"); onClicked: window.menu(mapToItem(null, width - Theme.px(240), height + 4)) }
    }

    FindBar { id: find; page: page; y: 18 + Theme.px(28); width: window.width }
    NoticeBar { id: notice; app: window; y: find.y + find.height; width: window.width }

    Rectangle {
        id: paper
        x: 8 + drawer.taken
        y: notice.y + notice.height + 1
        width: window.width - 8 - x
        height: window.height - y - 8
        radius: 10
        color: Theme.paper
        border.color: Theme.line
        Page {
            id: page
            anchors { fill: parent; margins: 1 }
            clip: true
            visible: window.some
            reader: window.reader
            fontSize: window.fontSize
            full: window.full
            dark: Theme.dark
            ink: Theme.text
            accent: Theme.accent
            still: Theme.pace === 0
            opacity: window.reader.busy && slow.on ? 0.4 : 1
            Behavior on opacity { NumberAnimation { duration: Theme.calm } }
            onZoomed: by => window.zoom(by)
            onCopied: code => note.show(code ? qsTr("Code copied") : qsTr("Copied"), "content-copy")
            onImagesAsked: window.reader.allowImages()
            onMenuAsked: (at, link, image, code) => window.pageMenu(page.mapToItem(null, at.x, at.y), link, image, code)
        }
        Start { anchors.fill: parent; app: window; visible: !window.some && !window.reader.busy; onOpenAsked: dialog.show() }
        Text {
            anchors.centerIn: parent
            visible: window.reader.busy
            opacity: slow.on ? 1 : 0
            Behavior on opacity { NumberAnimation { duration: Theme.calm } }
            text: qsTr("One moment…")
            color: Theme.dim
            font.pixelSize: Theme.px(14)
            Timer { id: slow; property bool on: false; interval: 250; running: window.reader.busy; onTriggered: on = true; onRunningChanged: if (running) on = false }
        }
        Bar { anchors { right: parent.right; top: parent.top; bottom: parent.bottom; margins: 2 } visible: page.visible && part < 1; position: page.position; part: page.part; onAsked: at => page.scrollTo(at) }
        Rectangle { // where the link goes
            anchors { left: parent.left; bottom: parent.bottom; margins: 8 }
            width: Math.min(where.implicitWidth + 20, parent.width - 30)
            height: Theme.px(26)
            radius: 9
            color: Theme.dark ? "#0b0b0d" : "#2c2c30"
            border.color: Qt.rgba(1, 1, 1, 0.12)
            opacity: page.pointed !== "" ? 1 : 0
            visible: opacity > 0
            Behavior on opacity { NumberAnimation { duration: Theme.quick } }
            Text {
                id: where
                property string last
                Connections { target: page; function onPointedChanged() { if (page.pointed !== "") where.last = page.pointed; } }
                anchors { fill: parent; leftMargin: 10; rightMargin: 10 }
                verticalAlignment: Text.AlignVCenter
                elide: Text.ElideMiddle
                maximumLineCount: 1
                text: last
                textFormat: Text.PlainText
                color: "#f5f5f7"
                font.pixelSize: Theme.px(12)
            }
        }
    }
    Contents { id: drawer; app: window; y: paper.y; height: paper.height }

    DropArea {
        id: drop
        anchors.fill: parent
        keys: ["text/uri-list"]
        onEntered: drag => { drag.accepted = drag.hasUrls && !window.sheetOpen; }
        onDropped: drop => window.reader.open(drop.urls[0])
        Rectangle { anchors { fill: parent; margins: 8 } visible: drop.containsDrag; radius: 10; color: Qt.alpha(Theme.accent, 0.16); border { width: 2; color: Theme.accent } }
    }

    Toast { id: note; z: 30; lift: 24 }
    PreferencesSheet { id: preferences; app: window }
    AskSheet { id: ask }
    Picker { id: picker }

    Repeater { // the edges resize the window
        model: window.filled ? [] : [Qt.TopEdge, Qt.BottomEdge, Qt.LeftEdge, Qt.RightEdge, Qt.TopEdge | Qt.LeftEdge, Qt.TopEdge | Qt.RightEdge, Qt.BottomEdge | Qt.LeftEdge, Qt.BottomEdge | Qt.RightEdge]
        MouseArea {
            required property int modelData
            readonly property bool atLeft: modelData & Qt.LeftEdge
            readonly property bool atRight: modelData & Qt.RightEdge
            readonly property bool atTop: modelData & Qt.TopEdge
            readonly property bool atBottom: modelData & Qt.BottomEdge
            readonly property bool corner: (atLeft || atRight) && (atTop || atBottom)
            readonly property int thick: corner ? 10 : 5
            x: atRight ? window.width - thick : atLeft ? 0 : 10
            y: atBottom ? window.height - thick : atTop ? 0 : 10
            width: atLeft || atRight ? thick : window.width - 20
            height: atTop || atBottom ? thick : window.height - 20
            cursorShape: !corner ? (atLeft || atRight ? Qt.SizeHorCursor : Qt.SizeVerCursor) : atLeft === atTop ? Qt.SizeFDiagCursor : Qt.SizeBDiagCursor
            onPressed: window.startSystemResize(modelData)
        }
    }
}
