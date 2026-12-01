import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// One unread thread. Tap to select it; swipe right to archive, left for To do.
Item {
    id: row

    required property int index
    required property string sender
    required property string subject
    required property string snippet
    required property var received
    required property int messages

    property bool current: false
    property string age: ""

    signal tapped()
    signal swipedRight()
    signal swipedLeft()

    implicitHeight: 104

    readonly property real threshold: width * 0.28

    // What a swipe will do, revealed under the row as it moves.
    Rectangle {
        anchors.fill: parent
        anchors.margins: 4
        radius: Math.min(8, theme.radius)
        visible: content.x !== 0
        color: content.x > 0 ? Qt.alpha(theme.colors.green, content.x > row.threshold ? 0.55 : 0.25)
                             : Qt.alpha(theme.accent, -content.x > row.threshold ? 0.55 : 0.25)

        Label {
            anchors.verticalCenter: parent.verticalCenter
            anchors.left: parent.left
            anchors.leftMargin: 24
            visible: content.x > 0
            text: qsTr("Archive")
            color: theme.foreground
            font.pixelSize: 18
            font.bold: true
        }
        Label {
            anchors.verticalCenter: parent.verticalCenter
            anchors.right: parent.right
            anchors.rightMargin: 24
            visible: content.x < 0
            text: qsTr("To do")
            color: theme.foreground
            font.pixelSize: 18
            font.bold: true
        }
    }

    Rectangle {
        id: content
        width: row.width
        height: row.height
        radius: Math.min(8, theme.radius)
        color: row.current ? Qt.alpha(theme.accent, 0.13) : "transparent"

        Behavior on x {
            enabled: !drag.active
            NumberAnimation { duration: 160; easing.type: Easing.OutCubic }
        }

        // The selected row's edge, in the accent.
        Rectangle {
            visible: row.current
            width: 4
            radius: 2
            anchors.left: parent.left
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            anchors.margins: 10
            color: theme.accent
        }

        ColumnLayout {
            anchors.fill: parent
            anchors.leftMargin: 26
            anchors.rightMargin: 22
            anchors.topMargin: 14
            anchors.bottomMargin: 14
            spacing: 4

            RowLayout {
                Layout.fillWidth: true
                spacing: 10
                Label {
                    text: row.sender
                    color: theme.foreground
                    font.pixelSize: 17
                    font.bold: true
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }
                Label {
                    visible: row.messages > 1
                    text: row.messages
                    color: theme.accentForeground
                    font.pixelSize: 12
                    font.bold: true
                    horizontalAlignment: Text.AlignHCenter
                    leftPadding: 7
                    rightPadding: 7
                    topPadding: 2
                    bottomPadding: 2
                    background: Rectangle { color: theme.accent; radius: Math.min(4, theme.radius) }
                }
                Label {
                    text: row.age
                    color: Qt.alpha(theme.foreground, 0.6)
                    font.pixelSize: 14
                }
            }
            Label {
                text: row.subject
                color: theme.foreground
                font.pixelSize: 16
                elide: Text.ElideRight
                Layout.fillWidth: true
            }
            Label {
                text: row.snippet
                color: Qt.alpha(theme.foreground, 0.6)
                font.pixelSize: 14
                elide: Text.ElideRight
                Layout.fillWidth: true
            }
        }

        TapHandler { onTapped: row.tapped() }

        // Sideways only, so a vertical drag still scrolls the list.
        DragHandler {
            id: drag
            yAxis.enabled: false
            xAxis.minimum: -row.width
            xAxis.maximum: row.width
            grabPermissions: PointerHandler.CanTakeOverFromItems | PointerHandler.CanTakeOverFromHandlersOfDifferentType
            onActiveChanged: {
                if (active)
                    return
                if (content.x > row.threshold)
                    row.swipedRight()
                else if (-content.x > row.threshold)
                    row.swipedLeft()
                content.x = 0
            }
        }
    }
}
