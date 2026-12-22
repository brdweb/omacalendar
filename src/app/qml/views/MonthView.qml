pragma ComponentBehavior: Bound
// DragEvent.source is typed as QObject; EventChip supplies eventData dynamically.
// qmllint disable missing-property
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import OmaCalendar
import "../components"
import "../EventIndex.js" as EventIndex
import "../DateRange.js" as DateRange
import "../TaskGroups.js" as TaskGroups

Item {
    id: root

    property date currentDate: new Date()
    property var events: []
    // Built once per events change; day cells look their events up here.
    readonly property var eventIndex: EventIndex.build(events)
    property string selectedEventReference: ""
    property int firstDayOfWeek: 1
    property bool showWeekNumbers: false
    // Saturday and Sunday columns are left out.
    property bool hideWeekends: false
    property string timeFormat: "system"
    property var activeOverflowPopup: null
    property var tasks: []
    property var taskLists: []
    property bool showTasksInCalendar: true
    signal eventActivated(var eventData)
    signal eventContextMenuRequested(var eventData)
    signal taskActivated(var taskData)
    signal taskCompletionRequested(string taskId, bool completed)
    signal dateSelected(date dateValue)
    signal createRequested(date dateValue)
    signal eventDateChanged(var eventData, date dateValue)

    readonly property date monthStart: new Date(currentDate.getFullYear(),
                                                currentDate.getMonth(), 1)
    readonly property date gridStart: firstGridDate(monthStart)
    // Day offsets, within each grid row, of the columns shown.
    readonly property var columnOffsets: DateRange.rowColumnOffsets(gridStart, hideWeekends)

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: 30
            spacing: 0

            Item {
                visible: root.showWeekNumbers
                Layout.preferredWidth: 28
            }
            Repeater {
                model: root.columnOffsets.length
                delegate: Text {
                    textFormat: Text.PlainText
                    required property int index
                    objectName: "monthWeekdayHeader-" + index
                    Layout.fillWidth: true
                    text: Qt.formatDate(root.addDays(root.gridStart, root.columnOffsets[index]),
                                        "ddd").toUpperCase()
                    color: Theme.mutedText
                    horizontalAlignment: Text.AlignHCenter
                    font.pixelSize: Theme.microFontSize
                    font.weight: Font.DemiBold
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            ColumnLayout {
                visible: root.showWeekNumbers
                Layout.fillWidth: false
                Layout.preferredWidth: 28
                Layout.maximumWidth: 28
                Layout.fillHeight: true
                spacing: 0
                Repeater {
                    model: 6
                    delegate: Text {
                        required property int index
                        objectName: "monthWeekNumber-" + index
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        Layout.minimumHeight: 72
                        topPadding: Theme.spacingXS + 2
                        textFormat: Text.PlainText
                        text: DateRange.rowWeekNumber(root.addDays(root.gridStart, index * 7))
                        color: Theme.mutedText
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignTop
                        font.pixelSize: Theme.microFontSize
                        Accessible.name: qsTr("Week %1").arg(text)
                    }
                }
            }

            GridLayout {
                id: monthLayout
                Layout.fillWidth: true
                Layout.fillHeight: true
                columns: root.columnOffsets.length
                rows: 6
                columnSpacing: 0
                rowSpacing: 0

                Repeater {
                    model: 6 * root.columnOffsets.length
                    delegate: Rectangle {
                        id: dayCell
                        required property int index
                        // The cell's position in the full seven-column grid,
                        // so names and dates do not shift when weekends hide.
                        readonly property int dayIndex:
                            Math.floor(index / root.columnOffsets.length) * 7
                            + root.columnOffsets[index % root.columnOffsets.length]
                        readonly property date dateValue: root.addDays(root.gridStart, dayIndex)
                        readonly property var dayEvents: root.eventsForDate(dateValue)
                        readonly property var dayTasks: root.showTasksInCalendar
                                                        ? TaskGroups.dueOn(root.tasks,
                                                                           root.taskLists,
                                                                           TaskGroups.dayKey(dateValue))
                                                        : []
                        readonly property bool inMonth: dateValue.getMonth()
                                                        === root.monthStart.getMonth()
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        Layout.minimumWidth: 64
                        Layout.minimumHeight: 72
                        color: dayCellMouse.containsMouse || dayCell.activeFocus
                               ? Theme.alpha(Theme.text, 0.035)
                               : root.sameDate(dateValue, root.currentDate)
                                 ? Theme.alpha(Theme.accent, 0.028)
                                 : "transparent"
                        border.width: dayCell.activeFocus ? 2 : 1
                        border.color: dayCell.activeFocus ? Theme.focus : Theme.divider
                        activeFocusOnTab: true
                        Accessible.name: Theme.longDate(dayCell.dateValue)
                        Accessible.role: Accessible.Button
                        Keys.onReturnPressed: event => {
                            root.createRequested(dayCell.dateValue)
                            event.accepted = true
                        }
                        Keys.onEnterPressed: event => {
                            root.createRequested(dayCell.dateValue)
                            event.accepted = true
                        }

                        MouseArea {
                            id: dayCellMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            acceptedButtons: Qt.LeftButton
                            onClicked: root.dateSelected(dayCell.dateValue)
                            onDoubleClicked: root.createRequested(dayCell.dateValue)
                        }

                        DropArea {
                            id: monthDrop
                            objectName: "monthDropArea-" + dayCell.dayIndex
                            anchors.fill: parent
                            keys: ["omacalendar-event"]
                            onDropped: drop => {
                                const draggedEvent = drop.source
                                        ? drop.source["eventData"] : null
                                if (draggedEvent
                                        && root.requestDateChange(draggedEvent,
                                                                  dayCell.dateValue)) {
                                    drop.acceptProposedAction()
                                }
                            }
                        }

                        // Drop preview: the day the dragged event will land on.
                        Rectangle {
                            anchors.fill: parent
                            anchors.margins: 1
                            visible: monthDrop.containsDrag
                            color: Theme.alpha(Theme.accent, 0.14)
                            border.color: Theme.accent
                            border.width: 2
                            z: 5
                        }

                        ColumnLayout {
                            anchors.fill: parent
                            anchors.margins: Theme.spacingXS
                            spacing: 3

                            RowLayout {
                                Layout.fillWidth: true
                                Layout.preferredHeight: 23
                                Rectangle {
                                    Layout.preferredWidth: 28
                                    Layout.preferredHeight: 28
                                    radius: Theme.radiusLG
                                    color: root.sameDate(dayCell.dateValue, new Date())
                                           ? Theme.accent : "transparent"
                                    Text {
                                        textFormat: Text.PlainText
                                        anchors.fill: parent
                                        text: dayCell.dateValue.getDate()
                                        color: root.sameDate(dayCell.dateValue, new Date())
                                               ? Theme.accentText
                                               : dayCell.inMonth ? Theme.text
                                                                 : Theme.alpha(Theme.mutedText, 0.5)
                                        horizontalAlignment: Text.AlignHCenter
                                        verticalAlignment: Text.AlignVCenter
                                        font.pixelSize: Theme.smallFontSize
                                        font.weight: root.sameDate(dayCell.dateValue, new Date())
                                                     ? Font.Bold : Font.Normal
                                    }
                                }
                                Item { Layout.fillWidth: true }
                                Text {
                                    textFormat: Text.PlainText
                                    visible: dayCell.dayEvents.length > 3
                                    text: dayCell.dayEvents.length
                                    color: Theme.mutedText
                                    font.pixelSize: Theme.microFontSize
                                }
                            }

                            Repeater {
                                model: dayCell.dayEvents.slice(0, 3)
                                delegate: EventChip {
                                    required property var modelData
                                    objectName: "monthEvent-" + dayCell.dayIndex + "-"
                                                + String(modelData.id || "")
                                    Layout.fillWidth: true
                                    eventData: modelData
                                    selected: root.eventReference(modelData)
                                              === root.selectedEventReference
                                    compact: true
                                    draggable: root.eventEditable(modelData)
                                    showTime: !modelData.allDay
                                    timeText: root.timeText(modelData, dayCell.dateValue)
                                    onActivated: value => root.eventActivated(value)
                                    onContextMenuRequested: value => root.eventContextMenuRequested(value)
                                }
                            }

                            Repeater {
                                model: dayCell.dayTasks.slice(0, 1)
                                delegate: RowLayout {
                                    id: monthTaskRow
                                    required property var modelData
                                    objectName: "monthTask-" + dayCell.dayIndex + "-"
                                                + String(modelData.id || "")
                                    Layout.fillWidth: true
                                    spacing: 2
                                    AppCheckBox {
                                        checked: false
                                        enabled: !TaskGroups.isReadOnly(root.taskLists,
                                                                        monthTaskRow.modelData.listId)
                                        Accessible.name: qsTr("Mark %1 done").arg(
                                            String(monthTaskRow.modelData.title || ""))
                                        onToggled: root.taskCompletionRequested(
                                            String(monthTaskRow.modelData.id || ""), checked)
                                    }
                                    ItemDelegate {
                                        Layout.fillWidth: true
                                        implicitHeight: 18
                                        padding: 0
                                        onClicked: root.taskActivated(monthTaskRow.modelData)
                                        contentItem: Text {
                                            textFormat: Text.PlainText
                                            text: String(monthTaskRow.modelData.title || "")
                                            color: Theme.mutedText
                                            font.pixelSize: Theme.microFontSize
                                            verticalAlignment: Text.AlignVCenter
                                            elide: Text.ElideRight
                                        }
                                    }
                                }
                            }

                            Button {
                                id: overflowButton
                                objectName: "monthMore-" + dayCell.dayIndex
                                visible: dayCell.dayEvents.length > 3
                                Layout.fillWidth: true
                                text: qsTr("+%1 more").arg(dayCell.dayEvents.length - 3)
                                flat: true
                                padding: 0
                                Accessible.name: qsTr("%1 on %2").arg(text)
                                                 .arg(Theme.monthDay(dayCell.dateValue))
                                font.pixelSize: Theme.microFontSize
                                Keys.onReturnPressed: event => {
                                    overflowButton.clicked()
                                    event.accepted = true
                                }
                                Keys.onEnterPressed: event => {
                                    overflowButton.clicked()
                                    event.accepted = true
                                }
                                onClicked: {
                                    root.activeOverflowPopup = overflowPopup
                                    overflowPopup.open()
                                    overflowColumn.focusFirstEvent()
                                }
                                contentItem: Text {
                                    textFormat: Text.PlainText
                                    text: overflowButton.text
                                    color: overflowButton.hovered ? Theme.text
                                                                  : Theme.mutedText
                                    horizontalAlignment: Text.AlignHCenter
                                    verticalAlignment: Text.AlignVCenter
                                    font: overflowButton.font
                                }
                                background: Rectangle {
                                    radius: Theme.radiusSM
                                    color: overflowButton.hovered
                                           || overflowButton.activeFocus
                                           ? Theme.alpha(Theme.text, 0.07)
                                           : "transparent"
                                    border.width: overflowButton.activeFocus ? 1 : 0
                                    border.color: Theme.focus
                                }
                            }
                            Item { Layout.fillHeight: true }
                        }

                        Popup {
                            id: overflowPopup
                            objectName: "monthOverflow-" + dayCell.dayIndex
                            property bool closedByActivation: false
                            parent: Overlay.overlay
                            readonly property point cellOrigin: dayCell.mapToItem(
                                                                    Overlay.overlay,
                                                                    0,
                                                                    dayCell.height)
                            x: Math.max(8, Math.min(cellOrigin.x,
                                                   Overlay.overlay.width - width - 8))
                            y: Math.max(8, Math.min(cellOrigin.y,
                                                   Overlay.overlay.height - height - 8))
                            width: Math.min(300, Overlay.overlay.width - 16)
                            height: Math.min(320, overflowColumn.implicitHeight + 16)
                            padding: Theme.spacingSM
                            modal: false
                            dim: false
                            closePolicy: Popup.CloseOnEscape
                                         | Popup.CloseOnPressOutside
                            onClosed: {
                                if (root.activeOverflowPopup === overflowPopup) {
                                    root.activeOverflowPopup = null
                                    if (!closedByActivation)
                                        overflowButton.forceActiveFocus()
                                }
                                closedByActivation = false
                            }
                            background: Rectangle {
                                radius: Theme.radiusLG
                                color: Theme.surfaceAlt
                                border.color: Theme.divider
                            }

                            contentItem: Flickable {
                                clip: true
                                contentWidth: width
                                contentHeight: overflowColumn.implicitHeight
                                boundsBehavior: Flickable.StopAtBounds
                                ScrollBar.vertical: ScrollBar {}

                                Column {
                                    id: overflowColumn
                                    width: parent.width
                                    spacing: Theme.spacingXS

                                    function focusFirstEvent() {
                                        for (let i = 0; i < children.length; ++i) {
                                            const row = children[i]
                                            if (!row || !row.children)
                                                continue
                                            for (let j = 0; j < row.children.length; ++j) {
                                                if (String(row.children[j].objectName)
                                                    .startsWith("monthOverflowEvent-")) {
                                                    row.children[j].forceActiveFocus()
                                                    return
                                                }
                                            }
                                        }
                                    }

                                    Repeater {
                                        model: dayCell.dayEvents
                                        delegate: RowLayout {
                                            id: overflowEventRow
                                            required property var modelData
                                            width: overflowColumn.width
                                            spacing: Theme.spacingXS

                                            AppButton {
                                                objectName: "monthOverflowPrevious-"
                                                            + dayCell.dayIndex + "-"
                                                            + String(
                                                                overflowEventRow.modelData.id
                                                                || "")
                                                Layout.preferredWidth: 28
                                                Layout.preferredHeight: 30
                                                iconText: "‹"
                                                compact: true
                                                quiet: true
                                                enabled: root.eventEditable(
                                                             overflowEventRow.modelData)
                                                Accessible.name: qsTr("Move %1 to previous day")
                                                    .arg(overflowEventRow.modelData.summary
                                                         || qsTr("event"))
                                                onClicked: root.requestDateChange(
                                                               overflowEventRow.modelData,
                                                               root.addDays(
                                                                   root.eventStart(
                                                                       overflowEventRow.modelData),
                                                                   -1))
                                            }

                                            EventChip {
                                                objectName: "monthOverflowEvent-"
                                                            + dayCell.dayIndex + "-"
                                                            + String(
                                                                overflowEventRow.modelData.id
                                                                || "")
                                                Layout.fillWidth: true
                                                eventData: overflowEventRow.modelData
                                                selected: root.eventReference(
                                                              overflowEventRow.modelData)
                                                          === root.selectedEventReference
                                                compact: false
                                                draggable: root.eventEditable(
                                                               overflowEventRow.modelData)
                                                showTime: !overflowEventRow.modelData.allDay
                                                timeText: root.timeText(
                                                              overflowEventRow.modelData,
                                                              dayCell.dateValue)
                                                onActivated: value => {
                                                    overflowPopup.closedByActivation = true
                                                    overflowPopup.close()
                                                    root.eventActivated(value)
                                                }
                                                onContextMenuRequested: value => {
                                                    overflowPopup.closedByActivation = true
                                                    overflowPopup.close()
                                                    root.eventContextMenuRequested(value)
                                                }
                                            }

                                            AppButton {
                                                objectName: "monthOverflowNext-"
                                                            + dayCell.dayIndex + "-"
                                                            + String(
                                                                overflowEventRow.modelData.id
                                                                || "")
                                                Layout.preferredWidth: 28
                                                Layout.preferredHeight: 30
                                                iconText: "›"
                                                compact: true
                                                quiet: true
                                                enabled: root.eventEditable(
                                                             overflowEventRow.modelData)
                                                Accessible.name: qsTr("Move %1 to next day")
                                                    .arg(overflowEventRow.modelData.summary
                                                         || qsTr("event"))
                                                onClicked: root.requestDateChange(
                                                               overflowEventRow.modelData,
                                                               root.addDays(
                                                                   root.eventStart(
                                                                       overflowEventRow.modelData),
                                                                   1))
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    function firstGridDate(dateValue) {
        const start = new Date(dateValue.getFullYear(), dateValue.getMonth(), 1)
        const jsFirstDay = firstDayOfWeek === 7 ? 0 : firstDayOfWeek
        const distance = (start.getDay() - jsFirstDay + 7) % 7
        return addDays(start, -distance)
    }

    function addDays(dateValue, days) {
        return new Date(dateValue.getFullYear(), dateValue.getMonth(),
                        dateValue.getDate() + days)
    }

    function eventStart(value) {
        return EventIndex.eventStart(value)
    }

    function eventEnd(value) {
        return EventIndex.eventEnd(value)
    }

    function eventsForDate(dateValue) {
        return EventIndex.eventsForDate(eventIndex, dateValue)
    }

    function timeText(value, dateValue) {
        if (value.allDay)
            return ""
        const start = eventStart(value)
        if (!sameDate(start, dateValue))
            return "↳"
        return Qt.formatTime(start, timePattern())
    }

    function timePattern() {
        return Theme.timePattern(timeFormat)
    }

    function sameDate(first, second) {
        return first && second
                && first.getFullYear() === second.getFullYear()
                && first.getMonth() === second.getMonth()
                && first.getDate() === second.getDate()
    }

    function eventReference(value) {
        return String(value.id || "") + "\n" + String(value.recurrenceId || "")
    }

    function eventEditable(value) {
        const operationState = String(value.operationState || value.syncState || "")
        return value.readOnly !== true && value.conflict !== true
                && value.dirty !== true
                && operationState !== "pending" && operationState !== "sending"
                && operationState !== "blocked" && operationState !== "retry_wait"
                && operationState !== "failed" && operationState !== "error"
    }

    function requestDateChange(value, dateValue) {
        if (!eventEditable(value) || sameDate(eventStart(value), dateValue))
            return false
        eventDateChanged(value, dateValue)
        return true
    }

    Text {
        textFormat: Text.PlainText
        anchors.centerIn: parent
        visible: root.events.length === 0
        horizontalAlignment: Text.AlignHCenter
        text: qsTr("No events this month")
              + "\n" + qsTr("Select a day and press Ctrl+N to create one")
        color: Theme.mutedText
        font.pixelSize: Theme.smallFontSize
        z: 10
    }
}
