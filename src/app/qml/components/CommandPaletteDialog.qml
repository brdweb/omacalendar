pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import OmaCalendar

// Keyboard command palette (Ctrl+K) for switching views, calendar sets,
// visibility toggles, density, actions, and event templates.
Dialog {
    id: root

    // Array of {id, group, title, subtitle, action} objects supplied by Main.qml.
    property var commands: []
    property string query: ""
    readonly property var filteredCommands: {
        const needle = query.trim().toLowerCase()
        if (needle.length === 0)
            return commands
        return (commands || []).filter(function(item) {
            return String(item.title || "").toLowerCase().indexOf(needle) >= 0
                    || String(item.group || "").toLowerCase().indexOf(needle) >= 0
                    || String(item.subtitle || "").toLowerCase().indexOf(needle) >= 0
        })
    }

    signal commandTriggered(var command)

    anchors.centerIn: Overlay.overlay
    width: Math.min(540, Overlay.overlay ? Overlay.overlay.width - 48 : 540)
    height: Math.min(460, Overlay.overlay ? Overlay.overlay.height - 64 : 460)
    padding: Theme.spacingMD
    modal: true
    title: qsTr("Command palette")
    closePolicy: Popup.CloseOnEscape

    function openEmpty() {
        query = ""
        filterField.text = ""
        commandList.currentIndex = 0
        open()
        filterField.forceActiveFocus()
    }

    function runCurrent() {
        if (commandList.currentIndex < 0
                || commandList.currentIndex >= filteredCommands.length)
            return
        const chosen = filteredCommands[commandList.currentIndex]
        close()
        commandTriggered(chosen)
    }

    background: Rectangle {
        radius: Theme.radiusLG
        color: Theme.surface
        border.color: Theme.border
    }

    contentItem: ColumnLayout {
        spacing: Theme.spacingSM
        AppTextField {
            id: filterField
            objectName: "commandPaletteInput"
            Layout.fillWidth: true
            placeholderText: qsTr("Type a command, view, calendar or template…")
            accessibleName: qsTr("Filter commands")
            onTextEdited: {
                root.query = text
                commandList.currentIndex = 0
            }
            onAccepted: root.runCurrent()
            Keys.onDownPressed: {
                if (commandList.count > 0)
                    commandList.currentIndex = Math.min(commandList.count - 1,
                                                        commandList.currentIndex + 1)
            }
            Keys.onUpPressed: {
                if (commandList.count > 0)
                    commandList.currentIndex = Math.max(0, commandList.currentIndex - 1)
            }
        }
        ListView {
            id: commandList
            objectName: "commandPaletteList"
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            model: root.filteredCommands
            spacing: 2
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar {}
            delegate: ItemDelegate {
                id: row
                required property var modelData
                required property int index
                width: commandList.width
                implicitHeight: 40
                highlighted: commandList.currentIndex === index
                onHoveredChanged: {
                    if (hovered)
                        commandList.currentIndex = index
                }
                onClicked: {
                    root.close()
                    root.commandTriggered(row.modelData)
                }
                background: Rectangle {
                    radius: Theme.radiusMD
                    color: row.highlighted ? Theme.alpha(Theme.accent, 0.16)
                                           : "transparent"
                }
                contentItem: RowLayout {
                    spacing: Theme.spacingSM
                    Text {
                        textFormat: Text.PlainText
                        text: String(row.modelData.group || "")
                        color: Theme.mutedText
                        font.pixelSize: Theme.microFontSize
                        Layout.preferredWidth: 84
                        elide: Text.ElideRight
                    }
                    Text {
                        textFormat: Text.PlainText
                        Layout.fillWidth: true
                        text: String(row.modelData.title || "")
                        color: Theme.text
                        font.pixelSize: Theme.smallFontSize
                        font.weight: Font.DemiBold
                        elide: Text.ElideRight
                    }
                    Text {
                        textFormat: Text.PlainText
                        visible: text.length > 0
                        text: String(row.modelData.subtitle || "")
                        color: Theme.mutedText
                        font.pixelSize: Theme.microFontSize
                    }
                }
            }
            EmptyState {
                anchors.centerIn: parent
                visible: commandList.count === 0
                title: qsTr("No matching commands")
                description: qsTr("Try a different search term.")
            }
        }
    }
}
