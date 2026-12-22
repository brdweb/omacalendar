pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import OmaCalendar

// Right-click menu for calendar events in any view.
Menu {
    id: root

    property var eventData: ({})
    property var writableCalendars: []
    readonly property bool readOnly: eventData.readOnly === true
    readonly property string joinUrl: String(eventData.conferenceUrl || eventData.url || "")

    signal editRequested(var eventData)
    signal joinRequested(string url)
    signal copyRequested(var eventData)
    signal cutRequested(var eventData)
    signal duplicateRequested(var eventData)
    signal exportRequested(string eventId)
    signal colorRequested(var eventData, string color)
    signal moveRequested(var eventData, string calendarId)
    signal deleteRequested(var eventData)

    function openFor(value) {
        eventData = value || ({})
        popup()
    }

    MenuItem {
        text: root.readOnly ? qsTr("View details") : qsTr("Edit")
        onTriggered: root.editRequested(root.eventData)
    }
    MenuItem {
        visible: root.joinUrl.length > 0
        height: visible ? implicitHeight : 0
        text: qsTr("Join meeting")
        onTriggered: root.joinRequested(root.joinUrl)
    }
    MenuSeparator {}
    MenuItem {
        text: qsTr("Copy")
        onTriggered: root.copyRequested(root.eventData)
    }
    MenuItem {
        enabled: !root.readOnly
        text: qsTr("Cut")
        onTriggered: root.cutRequested(root.eventData)
    }
    MenuItem {
        text: qsTr("Duplicate")
        onTriggered: root.duplicateRequested(root.eventData)
    }
    Menu {
        id: colorMenu
        title: qsTr("Event color")
        enabled: !root.readOnly
        MenuItem {
            text: qsTr("Calendar color")
            onTriggered: root.colorRequested(root.eventData, "")
        }
        Instantiator {
            model: Theme.calendarPalette.slice(0, 8)
            delegate: MenuItem {
                id: colorItem
                required property string modelData
                required property int index
                text: Theme.colorName(colorItem.modelData)
                onTriggered: root.colorRequested(root.eventData, colorItem.modelData)
            }
            onObjectAdded: (index, object) => colorMenu.insertItem(index + 1, object)
            onObjectRemoved: (index, object) => colorMenu.removeItem(object)
        }
    }
    Menu {
        id: moveMenu
        title: qsTr("Move to calendar")
        enabled: !root.readOnly && root.writableCalendars.length > 1
        Instantiator {
            model: root.writableCalendars
            delegate: MenuItem {
                id: calItem
                required property var modelData
                text: String(modelData.name || qsTr("Calendar"))
                enabled: String(modelData.id || "") !== String(root.eventData.calendarId || "")
                onTriggered: root.moveRequested(root.eventData, String(calItem.modelData.id || ""))
            }
            onObjectAdded: (index, object) => moveMenu.insertItem(index, object)
            onObjectRemoved: (index, object) => moveMenu.removeItem(object)
        }
    }
    MenuItem {
        text: qsTr("Export .ics")
        onTriggered: root.exportRequested(String(root.eventData.id || ""))
    }
    MenuSeparator {}
    MenuItem {
        enabled: !root.readOnly
        text: qsTr("Delete")
        onTriggered: root.deleteRequested(root.eventData)
    }
}
