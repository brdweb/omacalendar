pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import OmaCalendar

ItemDelegate {
    id: root

    required property var eventData
    property bool compact: false
    property bool showTime: true
    property bool selected: false
    property bool draggable: false
    property bool dragging: false
    property string timeText: ""
    property real dragOriginX: 0
    property real dragOriginY: 0
    signal activated(var eventData)
    signal contextMenuRequested(var eventData)
    signal dragStarted(var eventData)
    signal dragFinished(var eventData)

    // The event's own colour wins over its calendar's.
    readonly property color eventColor: eventData.color
                                        || eventData.calendarColor || Theme.accent
    readonly property real fillOpacity: selected ? 0.28
                                                 : hovered || activeFocus ? 0.22 : 0.13
    // Text colours are picked against the tinted fill so a very light or
    // very dark calendar colour stays readable.
    readonly property color fillColor: Theme.blend(eventColor, fillOpacity, Theme.background)
    readonly property color summaryColor: Theme.readableText(fillColor, Theme.text)
    readonly property color detailColor: Theme.readableText(fillColor, Theme.mutedText)
    readonly property string stateText: {
        if (eventData.conflict === true || eventData.operationState === "blocked")
            return "Conflict"
        if (eventData.operationState === "retry_wait")
            return "Retrying"
        if (eventData.operationState === "failed"
                || eventData.operationState === "error")
            return "Failed"
        if (eventData.dirty === true || eventData.operationState === "pending")
            return "Pending"
        if (eventData.readOnly === true)
            return "Read only"
        return ""
    }
    readonly property string stateLabel: {
        if (stateText === "Conflict")
            return qsTr("Conflict")
        if (stateText === "Retrying")
            return qsTr("Retrying")
        if (stateText === "Failed")
            return qsTr("Failed")
        if (stateText === "Pending")
            return qsTr("Pending")
        if (stateText === "Read only")
            return qsTr("Read only")
        return ""
    }

    implicitHeight: compact ? 24 : 36
    padding: 0
    hoverEnabled: true
    opacity: dragging ? 0.82 : 1
    z: dragging ? 100 : 0
    Accessible.name: (eventData.summary || qsTr("Untitled event"))
                     + (timeText.length > 0 ? ", " + timeText : "")
    Accessible.description: stateLabel
    Accessible.role: Accessible.Button
    onClicked: activated(eventData)

    TapHandler {
        acceptedButtons: Qt.RightButton
        onTapped: root.contextMenuRequested(root.eventData)
    }

    Drag.active: dragHandler.active
    Drag.source: root
    Drag.keys: ["omacalendar-event"]
    Drag.hotSpot.x: width / 2
    Drag.hotSpot.y: height / 2

    DragHandler {
        id: dragHandler
        enabled: root.draggable
        target: root
        xAxis.enabled: true
        yAxis.enabled: true
        onActiveChanged: {
            if (active) {
                root.dragOriginX = root.x
                root.dragOriginY = root.y
                root.dragging = true
                root.dragStarted(root.eventData)
            } else if (root.dragging) {
                root.Drag.drop()
                root.x = root.dragOriginX
                root.y = root.dragOriginY
                root.dragging = false
                root.dragFinished(root.eventData)
            }
        }
    }

    background: Rectangle {
        radius: root.compact ? Theme.radiusSM : Theme.radiusMD
        color: Theme.alpha(root.eventColor, root.fillOpacity)
        border.width: root.activeFocus || root.selected ? 1 : 0
        border.color: root.activeFocus ? Theme.focus
                                       : Theme.alpha(root.eventColor, 0.48)
    }

    contentItem: RowLayout {
        spacing: root.compact ? 5 : 8

        Rectangle {
            Layout.preferredWidth: root.compact ? 3 : 4
            Layout.fillHeight: true
            Layout.topMargin: root.compact ? 4 : 6
            Layout.bottomMargin: root.compact ? 4 : 6
            radius: 2
            color: root.eventColor
        }
        Text {
            textFormat: Text.PlainText
            visible: root.showTime && root.timeText.length > 0
            text: root.timeText
            color: root.detailColor
            font.pixelSize: root.compact ? Theme.microFontSize : Theme.smallFontSize
        }
        Text {
            textFormat: Text.PlainText
            objectName: "eventChipSummary"
            Layout.fillWidth: true
            text: root.eventData.summary || qsTr("Untitled event")
            color: root.summaryColor
            font.pixelSize: root.compact ? Theme.microFontSize : Theme.smallFontSize
            font.weight: Font.DemiBold
            elide: Text.ElideRight
        }
        Text {
            textFormat: Text.PlainText
            visible: Boolean(root.eventData.recurrenceRule
                             || root.eventData.recurrenceId)
            text: Theme.glyphRecurring
            color: root.detailColor
            font.pixelSize: Theme.microFontSize
        }
        Text {
            textFormat: Text.PlainText
            visible: Boolean(root.eventData.conferenceUrl
                             || root.eventData.url)
            text: Theme.glyphVideo
            color: root.detailColor
            font.pixelSize: Theme.microFontSize
        }
        Text {
            textFormat: Text.PlainText
            visible: !root.compact
                     && Array.isArray(root.eventData.attendees)
                     && root.eventData.attendees.length > 0
            text: Theme.glyphGuests
            color: root.detailColor
            font.pixelSize: Theme.microFontSize
        }
        Rectangle {
            visible: root.stateText.length > 0 && root.compact
            Layout.preferredWidth: 7
            Layout.preferredHeight: 7
            radius: width / 2
            color: root.stateText === "Conflict" || root.stateText === "Failed"
                  ? Theme.danger
                  : root.stateText === "Retrying" ? Theme.warning
                  : root.stateText === "Pending" ? Theme.info
                                                 : Theme.mutedText
        }
        Text {
            textFormat: Text.PlainText
            visible: root.stateText.length > 0 && !root.compact
            text: root.stateLabel
            color: root.stateText === "Conflict" ? Theme.danger : root.detailColor
            font.pixelSize: Theme.microFontSize
        }
    }
}
