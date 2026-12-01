import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: win
    width: 860
    height: 760
    minimumWidth: 480
    minimumHeight: 420
    visible: true
    title: qsTr("Mail Deck")
    // The theme background, as see-through as the theme makes its terminals.
    color: Qt.alpha(theme.background, theme.opacity)

    // Omarchy's font setting defines "monospace", which the bar, the menus
    // and the other decks use.
    font.family: "monospace"

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    // What the window is doing: the list, choosing a reminder, writing a
    // reply, or showing the shortcuts. Single-key shortcuts work only in the list.
    property string mode: "list"
    readonly property bool ready: backend.account === "ready"
    readonly property bool listing: mode === "list" && ready
    readonly property int current: list.currentIndex
    readonly property bool hasCurrent: current >= 0 && current < backend.count
    readonly property ThreadRow selected: list.currentItem as ThreadRow
    // The selected thread's messages shown in place of the list, to read
    // before deciding. Acting on the thread puts the list back.
    property bool reading: false
    property bool wasActive: false
    property double now: Date.now()

    function closeDeck() {
        backend.flush()
        win.close()
    }
    function move(step) {
        if (backend.count > 0)
            list.currentIndex = Math.max(0, Math.min(backend.count - 1, list.currentIndex + step))
    }
    function startReading() {
        if (!hasCurrent)
            return
        backend.preview(current)
        reader.contentY = 0
        reading = true
    }
    // An action on the selected thread, from the list or while reading it.
    function archive() { if (hasCurrent) { reading = false; backend.archive(current) } }
    function markRead() { if (hasCurrent) { reading = false; backend.markRead(current) } }
    function todo() { if (hasCurrent) { reading = false; backend.todo(current) } }
    function scrollReader(step) {
        reader.contentY = Math.max(0, Math.min(reader.contentHeight - reader.height, reader.contentY + step))
    }
    function startReply() {
        if (!hasCurrent)
            return
        replyField.text = ""
        mode = "reply"
        replyField.forceActiveFocus()
    }
    function sendReply() {
        if (replyField.text.trim() === "")
            return
        reading = false
        backend.reply(current, replyField.text)
        replyField.text = ""
        mode = "list"
    }
    function startRemind() {
        if (!hasCurrent)
            return
        backend.updateRemindOptions()
        mode = "remind"
    }
    function chooseRemind(n) {
        if (n < backend.remindOptions.length) {
            reading = false
            backend.remind(current, backend.remindOptions[n].key)
            mode = "list"
        }
    }

    // When a reminder comes back: "13:00" today, "Tomorrow 09:00", "Mon 09:00".
    function whenText(when) {
        void translator.language
        if (!when || isNaN(when.getTime()))
            return ""
        const time = Qt.formatTime(when, "HH:mm")
        const today = new Date(win.now)
        const tomorrow = new Date(win.now + 86400000)
        if (when.toDateString() === today.toDateString())
            return time
        if (when.toDateString() === tomorrow.toDateString())
            return qsTr("tomorrow %1").arg(time)
        return qsTr("%1 %2").arg(Qt.locale().dayName(when.getDay(), Locale.ShortFormat)).arg(time)
    }
    // How long ago a thread arrived.
    function age(when) {
        void translator.language
        const minutes = Math.floor((win.now - when.getTime()) / 60000)
        if (minutes < 1)
            return qsTr("now")
        if (minutes < 60)
            return qsTr("%n min", "", minutes)
        const today = new Date(win.now)
        if (when.toDateString() === today.toDateString())
            return qsTr("%n h", "", Math.floor(minutes / 60))
        const yesterday = new Date(win.now - 86400000)
        if (when.toDateString() === yesterday.toDateString())
            return qsTr("yesterday")
        return when.toLocaleDateString(Qt.locale(), "d MMM")
    }
    function remindName(option) {
        switch (option.key) {
        case "later": return qsTr("Later today")
        case "evening": return qsTr("This evening")
        case "tomorrow":
            return option.when.toDateString() === new Date(win.now + 86400000).toDateString()
                    ? qsTr("Tomorrow") : qsTr("Next working day")
        case "nextweek": return qsTr("Next week")
        default: return qsTr("Someday")
        }
    }

    // The deck is an overlay: tapping or switching away from it puts it away,
    // unless a reply is half written.
    onActiveChanged: {
        if (active)
            wasActive = true
        // Signing in sends you to the browser, and the deck has to be here
        // to hear Google's answer.
        else if (wasActive && !stay && backend.account !== "signingIn"
                 && !(mode === "reply" && replyField.text.trim() !== ""))
            closeDeck()
    }
    onClosing: backend.flush()
    // A hidden reply field would keep the keyboard and swallow every
    // single-key shortcut, so the list takes it back.
    onModeChanged: if (mode !== "reply") list.forceActiveFocus()
    // J and K while reading move on to the next thread's messages.
    onCurrentChanged: if (reading && hasCurrent) startReading()
    onHasCurrentChanged: if (!hasCurrent) reading = false

    // Relative times move on while the deck is in front, and only then.
    Timer { interval: 30000; repeat: true; running: win.active; onTriggered: win.now = Date.now() }

    Connections {
        target: backend
        function onOpened() { if (!stay) win.closeDeck() }
        function onLastActionChanged() {
            if (backend.canUndo)
                toastTimer.restart()
        }
    }

    Shortcut { sequence: "Down"; enabled: win.listing; onActivated: win.reading ? win.scrollReader(80) : win.move(1) }
    Shortcut { sequence: "J"; enabled: win.listing; onActivated: win.move(1) }
    Shortcut { sequence: "Up"; enabled: win.listing; onActivated: win.reading ? win.scrollReader(-80) : win.move(-1) }
    Shortcut { sequence: "K"; enabled: win.listing; onActivated: win.move(-1) }
    Shortcut { sequence: "PgDown"; enabled: win.listing && win.reading; onActivated: win.scrollReader(reader.height * 0.9) }
    Shortcut { sequence: "PgUp"; enabled: win.listing && win.reading; onActivated: win.scrollReader(-reader.height * 0.9) }
    Shortcut { sequence: "Space"; enabled: win.listing && win.hasCurrent; onActivated: win.reading ? win.reading = false : win.startReading() }
    Shortcut { sequence: "A"; enabled: win.listing && win.hasCurrent; onActivated: win.archive() }
    Shortcut { sequence: "R"; enabled: win.listing && win.hasCurrent; onActivated: win.markRead() }
    Shortcut { sequence: "T"; enabled: win.listing && win.hasCurrent; onActivated: win.todo() }
    Shortcut { sequence: "S"; enabled: win.listing && win.hasCurrent; onActivated: win.startRemind() }
    Shortcut { sequence: "Return"; enabled: win.listing && win.hasCurrent; onActivated: win.startReply() }
    Shortcut { sequence: "Enter"; enabled: win.listing && win.hasCurrent; onActivated: win.startReply() }
    Shortcut { sequence: "O"; enabled: win.listing && win.hasCurrent; onActivated: backend.open(win.current) }
    Shortcut { sequences: ["Ctrl+R", "F5"]; enabled: win.listing; onActivated: backend.refresh() }
    Shortcut { sequence: "Z"; enabled: win.listing && backend.canUndo; onActivated: backend.undo() }
    Shortcut { sequences: [StandardKey.Undo]; enabled: win.listing && backend.canUndo; onActivated: backend.undo() }
    Shortcut { sequence: "?"; enabled: win.listing || win.mode === "help"; onActivated: win.mode = win.listing ? "help" : "list" }
    Shortcut { sequence: "Q"; enabled: win.listing || !win.ready; onActivated: win.closeDeck() }
    Shortcut {
        sequence: "Return"
        enabled: backend.account === "signedOut" && backend.setupProblem === ""
        onActivated: backend.signIn()
    }
    Shortcut {
        sequence: "Escape"
        onActivated: win.listing ? (win.reading ? win.reading = false : win.closeDeck()) : win.mode = "list"
    }
    // The Remind choices, by number.
    Shortcut { sequence: "1"; enabled: win.mode === "remind"; onActivated: win.chooseRemind(0) }
    Shortcut { sequence: "2"; enabled: win.mode === "remind"; onActivated: win.chooseRemind(1) }
    Shortcut { sequence: "3"; enabled: win.mode === "remind"; onActivated: win.chooseRemind(2) }
    Shortcut { sequence: "4"; enabled: win.mode === "remind"; onActivated: win.chooseRemind(3) }
    Shortcut { sequence: "5"; enabled: win.mode === "remind"; onActivated: win.chooseRemind(4) }

    // Right-to-left languages mirror the window; the Translator sets the
    // application's layout direction.
    Item {
        anchors.fill: parent
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: 16
            spacing: 8

            RowLayout {
                Layout.fillWidth: true
                Layout.leftMargin: 10
                spacing: 14

                GmailMark {
                    Layout.alignment: Qt.AlignVCenter
                }
                Label {
                    text: qsTr("Mail Deck")
                    color: theme.foreground
                    font.pixelSize: 26
                    font.bold: true
                }
                Label {
                    visible: backend.demo
                    text: qsTr("Demo")
                    color: theme.accent
                    font.pixelSize: 13
                    font.bold: true
                    leftPadding: 8
                    rightPadding: 8
                    topPadding: 3
                    bottomPadding: 3
                    background: Rectangle {
                        color: "transparent"
                        border.color: theme.accent
                        radius: Math.min(4, theme.radius)
                    }
                }
                Label {
                    objectName: "status"
                    opacity: win.ready ? 1 : 0
                    text: qsTr("%n unread", "", backend.count)
                    color: Qt.alpha(theme.foreground, 0.6)
                    font.pixelSize: 15
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }
                // Finger-sized, for when there is no keyboard to hand.
                ToolButton {
                    objectName: "refreshButton"
                    implicitWidth: 56
                    implicitHeight: 56
                    enabled: win.ready && !backend.loading
                    Material.roundedScale: theme.radius
                    onClicked: backend.refresh()
                    contentItem: Item {
                        RefreshIcon {
                            anchors.centerIn: parent
                            spinning: backend.loading
                            color: theme.foreground
                            opacity: backend.loading || win.ready ? 1 : 0.4
                        }
                    }
                }
                ToolButton {
                    text: "?"
                    font.pixelSize: 22
                    implicitWidth: 56
                    implicitHeight: 56
                    Material.roundedScale: theme.radius
                    onClicked: win.mode = win.mode === "help" ? "list" : "help"
                }
                ToolButton {
                    text: "✕"
                    font.pixelSize: 22
                    implicitWidth: 56
                    implicitHeight: 56
                    Material.roundedScale: theme.radius
                    onClicked: win.closeDeck()
                }
            }

            // Says what's wrong rather than quietly doing less.
            Label {
                visible: backend.problem !== ""
                text: backend.problem
                color: theme.colors.red
                font.pixelSize: 15
                wrapMode: Text.Wrap
                Layout.fillWidth: true
                Layout.leftMargin: 10
            }

            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true

                ListView {
                    id: list
                    objectName: "list"
                    anchors.fill: parent
                    visible: !win.reading
                    clip: true
                    model: backend
                    currentIndex: 0
                    boundsBehavior: Flickable.DragAndOvershootBounds
                    highlightMoveDuration: 120

                    delegate: ThreadRow {
                        width: ListView.view.width
                        current: ListView.isCurrentItem
                        age: win.age(received)
                        onTapped: list.currentIndex = index
                        onSwipedRight: backend.archive(index)
                        onSwipedLeft: backend.todo(index)
                    }

                    ScrollBar.vertical: ScrollBar {}
                }

                // The selected thread's messages as plain text, newest first.
                Flickable {
                    id: reader
                    objectName: "reader"
                    anchors.fill: parent
                    visible: win.reading
                    clip: true
                    contentWidth: width
                    contentHeight: readerColumn.implicitHeight + 24
                    boundsBehavior: Flickable.StopAtBounds
                    ScrollBar.vertical: ScrollBar {}

                    ColumnLayout {
                        id: readerColumn
                        x: 26
                        y: 12
                        width: reader.width - 52
                        spacing: 10

                        Label {
                            text: win.selected ? win.selected.subject : ""
                            color: theme.foreground
                            font.pixelSize: 20
                            font.bold: true
                            wrapMode: Text.Wrap
                            textFormat: Text.PlainText
                            Layout.fillWidth: true
                        }
                        Label {
                            visible: backend.previewLoading || backend.previewProblem !== ""
                            text: backend.previewLoading ? qsTr("Fetching the message…")
                                                         : qsTr("Couldn't fetch the message: %1").arg(backend.previewProblem)
                            color: backend.previewLoading ? Qt.alpha(theme.foreground, 0.6) : theme.colors.red
                            font.pixelSize: 15
                            wrapMode: Text.Wrap
                            Layout.fillWidth: true
                        }
                        Repeater {
                            model: backend.previewLoading ? [] : backend.previewMessages
                            ColumnLayout {
                                required property var modelData
                                required property int index
                                Layout.fillWidth: true
                                Layout.topMargin: 10
                                spacing: 8

                                Rectangle {
                                    visible: index > 0
                                    color: Qt.alpha(theme.foreground, 0.15)
                                    implicitHeight: 1
                                    Layout.fillWidth: true
                                    Layout.bottomMargin: 10
                                }
                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 10
                                    Label {
                                        text: modelData.sender
                                        color: theme.foreground
                                        font.pixelSize: 16
                                        font.bold: true
                                        elide: Text.ElideRight
                                        textFormat: Text.PlainText
                                        Layout.fillWidth: true
                                    }
                                    Label {
                                        text: win.age(modelData.received)
                                        color: Qt.alpha(theme.foreground, 0.6)
                                        font.pixelSize: 14
                                    }
                                }
                                // Plain text only: nothing in a message is
                                // read as markup, and nothing is fetched.
                                Label {
                                    text: modelData.body
                                    color: theme.foreground
                                    font.pixelSize: 15
                                    lineHeight: 1.2
                                    wrapMode: Text.Wrap
                                    textFormat: Text.PlainText
                                    Layout.fillWidth: true
                                }
                            }
                        }
                    }
                }

                // An empty inbox says so.
                ColumnLayout {
                    anchors.centerIn: parent
                    width: Math.min(parent.width - 48, 460)
                    visible: backend.count === 0
                    spacing: 12

                    Label {
                        text: backend.loading ? qsTr("Checking Gmail…") : qsTr("Nothing unread")
                        color: theme.foreground
                        font.pixelSize: 26
                        font.bold: true
                        horizontalAlignment: Text.AlignHCenter
                        Layout.fillWidth: true
                    }
                }
            }

            // What to do with the selected thread: one tap each.
            RowLayout {
                objectName: "actions"
                visible: win.mode !== "reply" && backend.count > 0
                Layout.fillWidth: true
                spacing: 8

                Repeater {
                    model: [
                        { name: qsTr("Archive"), key: "A", act: () => win.archive() },
                        { name: qsTr("Mark read"), key: "R", act: () => win.markRead() },
                        { name: qsTr("To do"), key: "T", act: () => win.todo() },
                        { name: qsTr("Remind"), key: "S", act: () => win.startRemind() },
                        { name: qsTr("Reply"), key: "↵", act: () => win.startReply() },
                        { name: qsTr("Open"), key: "O", act: () => backend.open(win.current) }
                    ]
                    delegate: Button {
                        id: actionButton
                        required property var modelData
                        flat: true
                        focusPolicy: Qt.NoFocus
                        enabled: win.hasCurrent
                        // Equal shares of the row, whatever the label's length.
                        Layout.fillWidth: true
                        Layout.preferredWidth: 1
                        implicitHeight: 72
                        Material.roundedScale: theme.radius
                        onClicked: modelData.act()
                        background: Rectangle {
                            radius: Math.min(8, theme.radius)
                            color: actionButton.pressed ? Qt.alpha(theme.accent, 0.25) : Qt.alpha(theme.foreground, 0.06)
                        }
                        contentItem: ColumnLayout {
                            spacing: 2
                            Label {
                                text: actionButton.modelData.name
                                color: theme.foreground
                                font.pixelSize: 16
                                font.bold: true
                                elide: Text.ElideRight
                                horizontalAlignment: Text.AlignHCenter
                                Layout.fillWidth: true
                            }
                            Label {
                                text: actionButton.modelData.key
                                color: theme.accent
                                font.pixelSize: 13
                                horizontalAlignment: Text.AlignHCenter
                                Layout.fillWidth: true
                            }
                        }
                    }
                }
            }

            // A short reply to the selected thread, sent to everyone on it.
            ColumnLayout {
                objectName: "replyBar"
                visible: win.mode === "reply"
                Layout.fillWidth: true
                spacing: 8

                Label {
                    text: win.selected ? qsTr("Reply to %1").arg(win.selected.sender) : ""
                    color: Qt.alpha(theme.foreground, 0.6)
                    font.pixelSize: 14
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8

                    ScrollView {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 96
                        TextArea {
                            id: replyField
                            objectName: "replyField"
                            placeholderText: qsTr("Enter sends, Shift+Enter starts a new line")
                            wrapMode: TextEdit.Wrap
                            font.pixelSize: 16
                            Keys.onPressed: (event) => {
                                if ((event.key === Qt.Key_Return || event.key === Qt.Key_Enter)
                                        && !(event.modifiers & Qt.ShiftModifier)) {
                                    win.sendReply()
                                    event.accepted = true
                                }
                            }
                        }
                    }
                    ColumnLayout {
                        spacing: 8
                        Button {
                            id: sendButton
                            text: qsTr("Send")
                            highlighted: true
                            focusPolicy: Qt.NoFocus
                            enabled: replyField.text.trim() !== ""
                            implicitHeight: 52
                            Layout.fillWidth: true
                            Material.roundedScale: theme.radius
                            onClicked: win.sendReply()
                            contentItem: Label {
                                text: sendButton.text
                                font: sendButton.font
                                color: theme.accentForeground
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                        }
                        Button {
                            text: qsTr("Cancel")
                            flat: true
                            focusPolicy: Qt.NoFocus
                            implicitHeight: 44
                            Layout.fillWidth: true
                            Material.roundedScale: theme.radius
                            onClicked: win.mode = "list"
                        }
                    }
                }
            }
        }

        // Before Gmail is connected: what the deck needs, and the way to give it.
        Rectangle {
            objectName: "connectPanel"
            anchors.fill: parent
            anchors.topMargin: 88
            visible: !win.ready
            color: Qt.alpha(theme.background, theme.opacity)

            ColumnLayout {
                anchors.centerIn: parent
                width: Math.min(parent.width - 48, 520)
                spacing: 14

                Label {
                    text: backend.account === "loading" ? qsTr("Checking your sign-in…")
                          : backend.account === "signingIn" ? qsTr("Finish in your browser")
                          : qsTr("Connect Gmail")
                    color: theme.foreground
                    font.pixelSize: 26
                    font.bold: true
                    horizontalAlignment: Text.AlignHCenter
                    Layout.fillWidth: true
                }
                Label {
                    visible: backend.account !== "loading"
                    text: backend.setupProblem !== "" ? backend.setupProblem
                          : backend.account === "signingIn"
                            ? qsTr("Google is asking in your browser. Once you allow it, come back here and your mail appears.")
                            : qsTr("Mail Deck reads your unread mail and files it with labels. Google asks you to allow that in your browser, once.")
                    color: backend.setupProblem !== "" ? theme.colors.red : Qt.alpha(theme.foreground, 0.7)
                    font.pixelSize: 16
                    wrapMode: Text.Wrap
                    horizontalAlignment: Text.AlignHCenter
                    Layout.fillWidth: true
                }
                Button {
                    id: connectButton
                    objectName: "connectButton"
                    visible: backend.setupProblem === "" && (backend.account === "signedOut" || backend.account === "signingIn")
                    text: backend.account === "signingIn" ? qsTr("Open the browser again") : qsTr("Connect Gmail")
                    highlighted: backend.account === "signedOut"
                    flat: backend.account === "signingIn"
                    focusPolicy: Qt.NoFocus
                    implicitHeight: 56
                    Layout.alignment: Qt.AlignHCenter
                    Layout.topMargin: 8
                    Material.roundedScale: theme.radius
                    onClicked: backend.signIn()
                    contentItem: Label {
                        text: connectButton.text
                        font: connectButton.font
                        color: connectButton.highlighted ? theme.accentForeground : theme.foreground
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }
            }
        }

        // What just happened, with a way back.
        Rectangle {
            objectName: "toast"
            visible: backend.canUndo && toastTimer.running && win.mode !== "reply"
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 110
            radius: Math.min(8, theme.radius)
            color: theme.background
            border.color: Qt.alpha(theme.foreground, 0.2)
            width: toastRow.implicitWidth + 32
            height: 56

            Timer { id: toastTimer; interval: 5000 }

            RowLayout {
                id: toastRow
                anchors.centerIn: parent
                spacing: 16
                Label {
                    text: {
                        switch (backend.lastAction) {
                        case "archive": return qsTr("Archived")
                        case "read": return qsTr("Marked as read")
                        case "todo": return qsTr("Moved to To do")
                        case "remind":
                            return isNaN(backend.lastWhen.getTime()) ? qsTr("Moved to Someday")
                                                                     : qsTr("Back %1").arg(win.whenText(backend.lastWhen))
                        case "reply": return qsTr("Sending reply…")
                        default: return ""
                        }
                    }
                    color: theme.foreground
                    font.pixelSize: 16
                }
                Button {
                    text: qsTr("Undo")
                    flat: true
                    focusPolicy: Qt.NoFocus
                    implicitHeight: 48
                    Material.roundedScale: theme.radius
                    onClicked: backend.undo()
                }
            }
        }

        // When the selected thread should come back.
        Rectangle {
            objectName: "remindPanel"
            anchors.fill: parent
            visible: win.mode === "remind"
            color: Qt.alpha(theme.background, 0.8)

            // A MouseArea, not a TapHandler, so the tap stops here.
            MouseArea { anchors.fill: parent; onClicked: win.mode = "list" }

            Rectangle {
                anchors.centerIn: parent
                width: Math.min(parent.width - 48, 520)
                height: remindColumn.implicitHeight + 48
                radius: theme.radius
                color: theme.background
                border.color: Qt.alpha(theme.foreground, 0.2)

                MouseArea { anchors.fill: parent }

                ColumnLayout {
                    id: remindColumn
                    anchors.fill: parent
                    anchors.margins: 24
                    spacing: 6

                    Label {
                        text: qsTr("Bring it back")
                        color: theme.foreground
                        font.pixelSize: 20
                        font.bold: true
                    }
                    Label {
                        text: win.selected ? win.selected.subject : ""
                        color: Qt.alpha(theme.foreground, 0.6)
                        font.pixelSize: 14
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                        Layout.bottomMargin: 8
                    }
                    Repeater {
                        model: backend.remindOptions
                        delegate: ItemDelegate {
                            id: option
                            required property var modelData
                            required property int index
                            Layout.fillWidth: true
                            implicitHeight: 60
                            Material.roundedScale: theme.radius
                            onClicked: win.chooseRemind(index)
                            contentItem: RowLayout {
                                spacing: 16
                                Label {
                                    text: option.index + 1
                                    color: theme.accent
                                    font.pixelSize: 16
                                    font.bold: true
                                    Layout.preferredWidth: 20
                                }
                                Label {
                                    text: win.remindName(option.modelData)
                                    color: theme.foreground
                                    font.pixelSize: 17
                                    elide: Text.ElideRight
                                    Layout.fillWidth: true
                                }
                                Label {
                                    text: option.modelData.key === "someday" ? qsTr("no date")
                                          : win.remindName(option.modelData) === qsTr("Tomorrow") ? Qt.formatTime(option.modelData.when, "HH:mm")
                                          : win.whenText(option.modelData.when)
                                    color: Qt.alpha(theme.foreground, 0.6)
                                    font.pixelSize: 15
                                }
                            }
                        }
                    }
                }
            }
        }

        // Every shortcut, on ? or the button; a tap anywhere puts it away.
        Rectangle {
            objectName: "help"
            anchors.fill: parent
            visible: win.mode === "help"
            color: Qt.alpha(theme.background, 0.8)

            MouseArea { anchors.fill: parent; onClicked: win.mode = "list" }

            Rectangle {
                anchors.centerIn: parent
                width: Math.min(parent.width - 48, 560)
                height: helpColumn.implicitHeight + 56
                radius: theme.radius
                color: theme.background
                border.color: Qt.alpha(theme.foreground, 0.2)

                ColumnLayout {
                    id: helpColumn
                    anchors.fill: parent
                    anchors.margins: 28
                    spacing: 12

                    Label {
                        text: qsTr("Keyboard shortcuts")
                        color: theme.foreground
                        font.pixelSize: 20
                        font.bold: true
                    }
                    Repeater {
                        model: [
                            { keys: "↑ ↓  J K", what: qsTr("Move between threads") },
                            { keys: "Space", what: qsTr("Read it here, or back to the list") },
                            { keys: "A", what: qsTr("Archive") },
                            { keys: "R", what: qsTr("Mark as read: keep it in the inbox") },
                            { keys: "T", what: qsTr("To do") },
                            { keys: "S", what: qsTr("Remind: bring it back later") },
                            { keys: "Enter", what: qsTr("Reply") },
                            { keys: "O", what: qsTr("Open in Gmail") },
                            { keys: "Z", what: qsTr("Undo") },
                            { keys: "Ctrl+R", what: qsTr("Check for mail") },
                            { keys: "?", what: qsTr("Show or hide the shortcuts") },
                            { keys: "Q / Esc", what: qsTr("Close the deck") }
                        ]
                        RowLayout {
                            required property var modelData
                            Layout.fillWidth: true
                            spacing: 16
                            Label {
                                text: modelData.keys
                                color: theme.accent
                                font.pixelSize: 16
                                font.bold: true
                                Layout.preferredWidth: 130
                            }
                            Label {
                                text: modelData.what
                                color: theme.foreground
                                font.pixelSize: 16
                                wrapMode: Text.Wrap
                                Layout.fillWidth: true
                            }
                        }
                    }
                    Label {
                        text: qsTr("Swipe a thread right to archive it, left for To do.")
                        color: Qt.alpha(theme.foreground, 0.6)
                        font.pixelSize: 14
                        wrapMode: Text.Wrap
                        Layout.fillWidth: true
                        Layout.topMargin: 6
                    }
                }
            }
        }
    }
}
