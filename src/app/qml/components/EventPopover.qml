pragma ComponentBehavior: Bound
// App is intentionally supplied as a context property.
// qmllint disable unqualified
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import OmaCalendar

// Lightweight quick-view popover shown when clicking an event. Offers inline
// join, RSVP, edit, duplicate, copy, and delete without opening the full editor.
Popup {
    id: root

    property var eventData: ({})
    property var attachments: []
    property bool canRsvp: false
    property string timeFormat: "system"

    signal editRequested(var eventData)
    signal joinRequested(string url)
    signal duplicateRequested(var eventData)
    signal copyRequested(var eventData)
    signal deleteRequested(var eventData)
    signal rsvpRequested(var eventData, string response)

    readonly property bool readOnly: eventData.readOnly === true
    readonly property string joinUrl: String(eventData.conferenceUrl || eventData.url || "")
    readonly property color eventColor: eventData.color || eventData.calendarColor
                                        || Theme.accent
    readonly property bool isInvitation: Boolean(eventData.organizer
                                                 && (eventData.organizer.email
                                                     || eventData.organizer.displayName)
                                                 && (eventData.attendees || []).length > 0)

    anchors.centerIn: Overlay.overlay
    width: Math.min(440, Overlay.overlay ? Overlay.overlay.width - 48 : 440)
    padding: Theme.spacingLG
    modal: true
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    function openFor(value) {
        eventData = value || ({})
        open()
    }

    function timeLabel() {
        if (!eventData || !eventData.id)
            return ""
        if (eventData.allDay) {
            const first = new Date(String(eventData.startDate) + "T00:00:00")
            const end = new Date(String(eventData.endDate) + "T00:00:00")
            end.setDate(end.getDate() - 1)
            const firstText = Theme.longDate(first)
            return end > first ? firstText + " – " + Theme.shortDate(end)
                               : firstText + " · " + qsTr("All day")
        }
        const start = new Date(eventData.eventStartLocal || eventData.displayStartLocal
                               || eventData.startUtc)
        const end = new Date(eventData.eventEndLocal || eventData.displayEndLocal
                             || eventData.endUtc)
        if (isNaN(start.getTime()))
            return ""
        const datePart = Theme.longDate(start)
        const pattern = Theme.timePattern(timeFormat)
        const zone = String(eventData.startTimeZone || "")
        return datePart + " · " + Qt.formatTime(start, pattern)
                + (isNaN(end.getTime()) ? "" : " – " + Qt.formatTime(end, pattern))
                + (zone.length > 0 ? " (" + zone + ")" : "")
    }

    background: Rectangle {
        radius: Theme.radiusLG
        color: Theme.surface
        border.color: Theme.border
    }

    contentItem: ColumnLayout {
        spacing: Theme.spacingSM

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingSM
            Rectangle {
                Layout.preferredWidth: 6
                Layout.fillHeight: true
                Layout.minimumHeight: 24
                radius: 3
                color: root.eventColor
            }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 2
                Text {
                    textFormat: Text.PlainText
                    Layout.fillWidth: true
                    text: String(root.eventData.summary || qsTr("Untitled event"))
                    color: Theme.text
                    font.pixelSize: Theme.fontSize + 3
                    font.weight: Font.Bold
                    wrapMode: Text.Wrap
                }
                Text {
                    textFormat: Text.PlainText
                    Layout.fillWidth: true
                    visible: text.length > 0
                    text: root.timeLabel()
                    color: Theme.mutedText
                    font.pixelSize: Theme.smallFontSize
                    wrapMode: Text.Wrap
                }
            }
            AppCloseButton {
                toolTipText: qsTr("Close")
                onClicked: root.close()
            }
        }

        Text {
            textFormat: Text.PlainText
            Layout.fillWidth: true
            visible: text.length > 0
            text: [
                root.eventData.calendarName || "",
                root.eventData.recurrenceRule || root.eventData.recurrenceId
                    ? qsTr("Recurring") : ""
            ].filter(Boolean).join(" · ")
            color: Theme.mutedText
            font.pixelSize: Theme.microFontSize
        }

        Text {
            textFormat: Text.PlainText
            Layout.fillWidth: true
            visible: text.length > 0
            text: String(root.eventData.location || "")
            color: Theme.text
            font.pixelSize: Theme.smallFontSize
            wrapMode: Text.Wrap
        }

        Text {
            textFormat: Text.PlainText
            Layout.fillWidth: true
            visible: text.length > 0
            text: {
                const org = root.eventData.organizer || ({})
                const name = String(org.displayName || org.email || "")
                const count = (root.eventData.attendees || []).length
                const parts = []
                if (name.length > 0)
                    parts.push(qsTr("Organized by %1").arg(name))
                if (count > 0)
                    parts.push(qsTr("%n guest(s)", "", count))
                return parts.join(" · ")
            }
            color: Theme.mutedText
            font.pixelSize: Theme.smallFontSize
            wrapMode: Text.Wrap
        }

        Text {
            textFormat: Text.PlainText
            Layout.fillWidth: true
            visible: text.length > 0
            text: String(root.eventData.description || "")
            color: Theme.text
            font.pixelSize: Theme.smallFontSize
            wrapMode: Text.Wrap
            maximumLineCount: 4
            elide: Text.ElideRight
        }

        ColumnLayout {
            Layout.fillWidth: true
            visible: root.attachments.length > 0
            spacing: 2
            Repeater {
                model: root.attachments.slice(0, 3)
                delegate: RowLayout {
                    id: attachRow
                    required property var modelData
                    Layout.fillWidth: true
                    Text {
                        textFormat: Text.PlainText
                        Layout.fillWidth: true
                        text: String(attachRow.modelData.title || attachRow.modelData.url || "")
                        color: Theme.mutedText
                        font.pixelSize: Theme.smallFontSize
                        elide: Text.ElideMiddle
                    }
                    AppButton {
                        text: qsTr("Open")
                        compact: true
                        quiet: true
                        onClicked: root.joinRequested(String(attachRow.modelData.url || ""))
                    }
                }
            }
        }

        RowLayout {
            visible: root.isInvitation && root.canRsvp && !root.readOnly
            Layout.fillWidth: true
            spacing: Theme.spacingXS
            AppButton {
                text: qsTr("Accept")
                compact: true
                primary: true
                onClicked: {
                    root.rsvpRequested(root.eventData, "accepted")
                    root.close()
                }
            }
            AppButton {
                text: qsTr("Maybe")
                compact: true
                onClicked: {
                    root.rsvpRequested(root.eventData, "tentative")
                    root.close()
                }
            }
            AppButton {
                text: qsTr("Decline")
                compact: true
                quiet: true
                onClicked: {
                    root.rsvpRequested(root.eventData, "declined")
                    root.close()
                }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 1
            color: Theme.divider
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingXS
            AppButton {
                visible: root.joinUrl.length > 0 && App.canOpenExternalEventUrl(root.joinUrl)
                objectName: "popoverJoinButton"
                text: qsTr("Join")
                compact: true
                primary: true
                onClicked: root.joinRequested(root.joinUrl)
            }
            AppButton {
                objectName: "popoverEditButton"
                text: root.readOnly ? qsTr("Details") : qsTr("Edit")
                compact: true
                primary: root.joinUrl.length === 0
                onClicked: {
                    const value = root.eventData
                    root.close()
                    root.editRequested(value)
                }
            }
            AppButton {
                text: qsTr("Duplicate")
                compact: true
                quiet: true
                onClicked: {
                    const value = root.eventData
                    root.close()
                    root.duplicateRequested(value)
                }
            }
            AppButton {
                text: qsTr("Copy")
                compact: true
                quiet: true
                onClicked: {
                    root.copyRequested(root.eventData)
                    root.close()
                }
            }
            Item { Layout.fillWidth: true }
            AppButton {
                visible: !root.readOnly
                text: qsTr("Delete")
                compact: true
                quiet: true
                destructive: true
                onClicked: {
                    const value = root.eventData
                    root.close()
                    root.deleteRequested(value)
                }
            }
        }
    }
}
