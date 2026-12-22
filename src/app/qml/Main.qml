pragma ComponentBehavior: Bound
// App and OmarchyTheme are intentionally supplied as context properties.
// qmllint disable unqualified
import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import OmaCalendar
import "components"
import "views"
import "CalendarVisibility.js" as CalendarVisibility
import "DateRange.js" as DateRange
import "EventIndex.js" as EventIndex
import "EventClipboard.js" as EventClipboard
import "ReminderDefaults.js" as ReminderDefaults
import "TaskGroups.js" as TaskGroups

ApplicationWindow {
    id: window

    width: 1440
    height: 900
    minimumWidth: 980
    minimumHeight: 560
    visible: true
    title: "OmaCalendar"
    color: Theme.background
    font.pixelSize: Theme.fontSize

    // Basic-style dialogs and standard buttons inherit this palette. Keep
    // their surfaces and labels in the same theme as custom content.
    palette.window: Theme.surface
    palette.windowText: Theme.text
    palette.base: Theme.background
    palette.alternateBase: Theme.surfaceAlt
    palette.text: Theme.text
    palette.button: Theme.surfaceAlt
    palette.buttonText: Theme.text
    palette.highlight: Theme.accent
    palette.highlightedText: Theme.accentText
    palette.placeholderText: Theme.mutedText
    palette.dark: Theme.border
    palette.mid: Theme.border
    palette.light: Theme.surfaceAlt
    palette.shadow: Theme.darkBackground

    property string currentView: "month"
    property date visibleMonth: new Date(App.selectedDate.getFullYear(),
                                         App.selectedDate.getMonth(), 1)
    property var calendarVisibilityOverrides: ({})
    readonly property string activeCalendarSetId: String(
                                                     appValue("activeCalendarSetId",
                                                              "all-calendars"))
    property var localSearchResults: []
    property var activeSearchFilters: ({})
    property var selectedEvent: ({})
    readonly property string selectedEventReference: eventReference(selectedEvent)
    property bool sidebarVisible: true
    // Set when the sidebar was hidden because the window became narrow, so the
    // manual toggle keeps working and the sidebar returns when there is room.
    property bool sidebarAutoHidden: false
    property bool firstLoadComplete: false
    // Bumped every minute so relative sync labels stay current.
    property int clockTick: 0
    property var pendingMoveEvent: ({})
    property var pendingMoveOptions: ({})
    property var pendingExportScope: ({})
    // The copied event, already stripped by EventClipboard.copy, or null.
    property var eventClipboard: null
    property var pendingPdfOptions: ({})
    readonly property bool tasksAvailable: App.connected && App.tasksSupported === true
    readonly property var taskItems: appList("tasks")
    readonly property var taskLists: appList("taskLists")
    // Refreshed every minute so the date rolls over at midnight.
    property date todayDate: new Date()
    readonly property string todayKey: TaskGroups.dayKey(todayDate)
    property string pendingGoogleDisplayName: ""
    // Timeline scroll positions survive switching away from a view; negative
    // lets the view choose (the current time today, else the work day).
    property real dayScrollY: -1
    property real weekScrollY: -1
    // Days the agenda lists; it grows as the user scrolls past the end.
    property int agendaDayCount: 31

    readonly property var decoratedEvents: decorateEvents(App.events)
    readonly property var visibleEvents: EventIndex.withoutDeclined(
                                             filterVisibleEvents(decoratedEvents), hideDeclined)
    readonly property var calendarSets: appList("calendarSets")
    readonly property var sidebarCalendars: CalendarVisibility.calendarsForSidebar(
                                                appList("calendars"), calendarSets,
                                                activeCalendarSetId,
                                                calendarVisibilityOverrides)
    readonly property var writableCalendars: appList("calendars").filter(
                                                 function(calendar) {
                                                     return calendar.enabled !== false
                                                             && !calendar.readOnly
                                                 })
    readonly property var localWritableCalendars: writableCalendars.filter(
                                                      function(calendar) {
                                                          return window.accountProvider(
                                                                      calendar.accountId)
                                                                  === "local"
                                                      })
    readonly property var invitations: appList("invitations")
    readonly property var conflicts: appList("conflicts")
    readonly property var operations: appList("operations")
    readonly property var searchResults: App.connected
                                         ? appList("searchResults")
                                         : localSearchResults
    readonly property var preferences: appObject("preferences")
    readonly property int configuredFirstDayOfWeek:
        preferences.firstDayOfWeek === undefined
        ? 0 : Number(preferences.firstDayOfWeek)
    readonly property int firstDayOfWeek:
        configuredFirstDayOfWeek === 0
        ? Number(Qt.locale().firstDayOfWeek) : configuredFirstDayOfWeek
    // Stored settings round-trip as JSON, so accept a boolean or its text.
    readonly property bool showWeekNumbers: preferences.showWeekNumbers === true
                                            || preferences.showWeekNumbers === "true"
    readonly property bool hideWeekends: preferences.hideWeekends === true
                                         || preferences.hideWeekends === "true"
    readonly property bool hideDeclined: preferences.hideDeclined === true
                                         || preferences.hideDeclined === "true"
    readonly property bool showTasksInCalendar: !(preferences.showTasksInCalendar === false
                                                  || preferences.showTasksInCalendar === "false")
    readonly property int timelineZoom: Math.max(36, Math.min(120,
        Number(preferences.timelineZoom || 60)))
    readonly property var eventTemplates: Array.isArray(preferences.eventTemplates)
                                          ? preferences.eventTemplates : []
    readonly property int weekViewDays: DateRange.weekViewDayCount(preferences.weekViewDays)
    // "Week", "Work week" or "3 days": what the week view shows.
    readonly property string weekViewLabel: weekViewDays < 7
                                            ? qsTr("%n days", "", weekViewDays)
                                            : hideWeekends ? qsTr("Work week") : qsTr("Week")
    readonly property string weekViewName: weekViewDays < 7
                                           ? qsTr("%n-day view", "", weekViewDays)
                                           : hideWeekends ? qsTr("Work week view")
                                                          : qsTr("Week view")
    // Recomputed per selected date and on any preference change (including
    // the display zone), so offsets follow DST in both zones.
    readonly property var secondaryTime: {
        const zone = String(preferences.secondaryTimeZone || "")
        if (zone.length === 0 || typeof App.secondaryTimeLabels !== "function")
            return ({})
        return App.secondaryTimeLabels(Qt.formatDate(App.selectedDate, "yyyy-MM-dd"), zone)
    }
    readonly property int currentViewIndex: viewIndex(currentView)
    readonly property var latestSyncDate: latestCalendarSync()

    onWidthChanged: updateSidebarForWidth()
    // A different run of days may need events outside the loaded range.
    onWeekViewDaysChanged: reloadWeekRange()
    onHideWeekendsChanged: reloadWeekRange()
    // Tells the daemon to poll providers more often while this window is in
    // use.
    onActiveChanged: window.callApp("setInteractive", [window.active])

    Timer {
        interval: 60000
        running: true
        repeat: true
        onTriggered: {
            window.todayDate = new Date()
            window.clockTick = window.clockTick + 1
        }
    }

    header: Rectangle {
        implicitHeight: 68
        color: Theme.darkBackground
        border.color: Theme.divider

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: Theme.spacingLG
            anchors.rightMargin: Theme.spacingLG
            spacing: Theme.spacingSM

            AppButton {
                iconText: window.sidebarVisible ? Theme.glyphSidebarShown
                                                : Theme.glyphSidebarHidden
                quiet: true
                compact: true
                toolTipText: window.sidebarVisible ? qsTr("Hide sidebar") : qsTr("Show sidebar")
                onClicked: window.toggleSidebar()
            }

            Row {
                spacing: Theme.spacingXS
                Text {
                    textFormat: Text.PlainText
                    text: "oma"
                    color: Theme.mutedText
                    font.pixelSize: Theme.fontSize + 4
                    font.weight: Font.Light
                }
                Text {
                    textFormat: Text.PlainText
                    text: "calendar"
                    color: Theme.text
                    font.pixelSize: Theme.fontSize + 4
                    font.weight: Font.Bold
                }
            }

            Rectangle {
                Layout.leftMargin: Theme.spacingXS
                Layout.preferredWidth: 1
                Layout.preferredHeight: 28
                color: Theme.divider
            }

            AppButton {
                iconText: Theme.glyphPrevious
                quiet: true
                compact: true
                toolTipText: qsTr("Previous period  [")
                onClicked: window.navigatePeriod(-1)
            }
            AppButton {
                text: qsTr("Today")
                quiet: true
                compact: true
                onClicked: window.goToday()
            }
            AppButton {
                iconText: Theme.glyphNext
                quiet: true
                compact: true
                toolTipText: qsTr("Next period  ]")
                onClicked: window.navigatePeriod(1)
            }

            ColumnLayout {
                Layout.preferredWidth: 240
                spacing: 0
                Text {
                    textFormat: Text.PlainText
                    Layout.fillWidth: true
                    text: window.periodTitle()
                    color: Theme.text
                    font.pixelSize: Theme.fontSize + 2
                    font.weight: Font.Bold
                    elide: Text.ElideRight
                }
                Text {
                    textFormat: Text.PlainText
                    Layout.fillWidth: true
                    text: window.periodSubtitle()
                    color: Theme.mutedText
                    font.pixelSize: Theme.microFontSize
                    elide: Text.ElideRight
                }
            }

            Item { Layout.fillWidth: true }

            Rectangle {
                Layout.preferredWidth: viewSwitch.implicitWidth + Theme.spacingSM
                Layout.preferredHeight: 40
                radius: Theme.radiusMD
                color: Theme.background
                border.color: Theme.border
                RowLayout {
                    id: viewSwitch
                    anchors.centerIn: parent
                    spacing: 2
                    Repeater {
                        model: [
                            {"id": "agenda", "label": qsTr("Agenda"), "key": "1"},
                            {"id": "day", "label": qsTr("Day"), "key": "2"},
                            {"id": "week", "label": window.weekViewLabel, "key": "3"},
                            {"id": "month", "label": qsTr("Month"), "key": "4"},
                            {"id": "year", "label": qsTr("Year"), "key": "5"}
                        ]
                        delegate: AppButton {
                            required property var modelData
                            text: modelData.label
                            compact: true
                            quiet: window.currentView !== modelData.id
                            primary: window.currentView === modelData.id
                            toolTipText: qsTr("%1 view  Alt+%2").arg(modelData.label)
                                         .arg(modelData.key)
                            onClicked: window.setView(modelData.id)
                        }
                    }
                }
            }

            AppButton {
                iconText: Theme.glyphSearch
                quiet: true
                compact: true
                toolTipText: qsTr("Search  Ctrl+F")
                onClicked: window.openActivity("search")
            }

            Rectangle {
                id: cacheChip
                objectName: "cacheFreshnessChip"
                // The offline banner already explains a disconnected daemon, so
                // the freshness chip only speaks for a live but stale cache.
                visible: App.connected && window.width >= 1080
                Layout.preferredWidth: visible ? cacheChipText.implicitWidth
                                                 + Theme.spacingMD * 2 : 0
                Layout.preferredHeight: 26
                radius: Theme.radiusSM
                color: Theme.alpha(Theme.text, 0.05)
                border.color: Theme.divider
                Accessible.role: Accessible.StaticText
                Accessible.name: cacheChipText.text
                Text {
                    id: cacheChipText
                    textFormat: Text.PlainText
                    anchors.centerIn: parent
                    text: window.cacheFreshnessText()
                    color: Theme.mutedText
                    font.pixelSize: Theme.microFontSize
                }
                ToolTip.visible: chipHover.hovered
                ToolTip.delay: 500
                ToolTip.text: qsTr("Events are served from the local cache. Provider sync runs in the background.")
                HoverHandler { id: chipHover }
            }

            StatusBadge {
                text: App.connected ? (App.busy ? qsTr("Syncing") : qsTr("Connected")) : qsTr("Offline")
                tone: App.connected ? (App.busy ? "info" : "success") : "danger"
            }

            AppButton {
                objectName: "printButton"
                text: qsTr("Print")
                quiet: true
                toolTipText: qsTr("Save this period as a PDF  Ctrl+P")
                onClicked: window.openPrint()
            }

            AppButton {
                text: qsTr("Quick add")
                quiet: true
                toolTipText: qsTr("Describe an event in one line  Q")
                onClicked: quickAdd.openEmpty()
            }

            AppButton {
                text: qsTr("New event")
                iconText: "+"
                primary: true
                onClicked: editor.openNew(App.selectedDate, 540)
            }
        }
    }

    RowLayout {
        anchors.fill: parent
        spacing: 0

        CalendarSidebar {
            id: calendarSidebar
            // Driven by the animated width so the collapse reads as motion
            // instead of a jump; the item leaves the layout once it is closed.
            visible: Layout.preferredWidth > 1
            clip: true
            Layout.preferredWidth: window.sidebarVisible ? Theme.sidebarWidth : 0
            Layout.fillHeight: true
            Behavior on Layout.preferredWidth {
                NumberAnimation { duration: 150; easing.type: Easing.OutCubic }
            }
            currentDate: App.selectedDate
            monthDate: window.visibleMonth
            calendars: window.sidebarCalendars
            calendarSets: window.calendarSets
            showWeekNumbers: window.showWeekNumbers
            calendarsModel: null
            calendarSetsModel: window.appValue("calendarSetsModel", null)
            activeSetId: window.activeCalendarSetId
            connected: App.connected
            invitationCount: window.invitations.length
            tasksAvailable: window.tasksAvailable
            dueTaskCount: TaskGroups.dueCount(window.taskItems, window.taskLists,
                                              window.todayKey)
            conflictCount: window.conflicts.length
            failedOperationCount: window.failedOperationCount()
            eventCountForDate: function(dateValue) {
                return window.eventsForDate(dateValue, window.visibleEvents).length
            }
            calendarIsVisible: function(calendarId) {
                return window.calendarIsVisible(calendarId)
            }
            onDateSelected: dateValue => {
                window.selectDate(dateValue)
                if (window.currentView === "year")
                    window.setView("day")
            }
            onMonthChanged: dateValue => {
                window.visibleMonth = dateValue
                window.loadRangeFor(App.selectedDate, window.currentView)
            }
            onSetActivated: setId => window.activateCalendarSet(setId)
            onCalendarVisibilityRequested: (calendarId, visible) =>
                                               window.setCalendarVisible(calendarId, visible)
            onPanelRequested: panelName => panelName === "tasks"
                                           ? window.openTasks()
                                           : window.openActivity(panelName)
            onSettingsRequested: settingsDrawer.open()
            accounts: window.appList("accounts")
            accountSyncStates: window.appValue("accountSyncStates", ({}))
            onAccountReauthorizeRequested: accountId => window.callApp("reauthorizeAccount",
                                                                       [accountId])
            onAccountSyncRequested: accountId => window.callApp("syncAccount", [accountId])
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            color: Theme.background

            ColumnLayout {
                anchors.fill: parent
                spacing: 0

                ErrorBanner {
                    objectName: "errorBanner"
                    Layout.fillWidth: true
                    message: App.lastError
                    details: String(window.appValue("lastErrorDetails", ""))
                    action: String(window.appValue("lastErrorAction", ""))
                    connected: App.connected
                    onActionRequested: action => window.handleErrorAction(action)
                    onDismissRequested: window.callApp("dismissError", [])
                    onActivityRequested: window.openActivity("sync")
                }

                Item {
                    Layout.fillWidth: true
                    Layout.fillHeight: true

                    // Settle fade on view change. A true crossfade would need
                    // two views alive at once, which the StackLayout does not
                    // support without risking model lifetime.
                    NumberAnimation {
                        id: viewSwitchFade
                        target: viewStack
                        property: "opacity"
                        from: 0.4
                        to: 1.0
                        duration: 130
                        easing.type: Easing.OutCubic
                    }

                    StackLayout {
                        id: viewStack
                        anchors.fill: parent
                        anchors.leftMargin: window.currentView === "month"
                                            || window.currentView === "week"
                                            ? 0 : Theme.spacingXL
                        anchors.rightMargin: anchors.leftMargin
                        anchors.topMargin: window.currentView === "month"
                                           || window.currentView === "week"
                                           ? 0 : Theme.spacingLG
                        anchors.bottomMargin: anchors.topMargin
                        currentIndex: Math.max(0, window.currentViewIndex)
                        onCurrentIndexChanged: viewSwitchFade.restart()

                        Loader {
                            // Only the visible view exists, so an events change reaches one
                            // view instead of all five.
                            active: viewStack.currentIndex === 0
                            sourceComponent: Component {
                                AgendaView {
                                    currentDate: App.selectedDate
                                    dayCount: window.agendaDayCount
                                    onMoreDaysRequested: window.extendAgenda()
                                    events: window.visibleEvents
                                    selectedEventReference: window.selectedEventReference
                                    timeFormat: String(window.preferences.timeFormat || "system")
                                    onEventActivated: value => window.openEventPopover(value)
                                    onEventContextMenuRequested: value => eventContextMenu.openFor(value)
                                    onCreateRequested: dateValue => editor.openNew(dateValue, 540)
                                    onDateSelected: dateValue => window.selectDate(dateValue)
                                    tasks: window.tasksAvailable ? window.taskItems : []
                                    taskLists: window.taskLists
                                    onTaskActivated: task => taskEditor.openExisting(task)
                                    onTaskCompletionRequested: (taskId, completed) =>
                                        window.callApp("setTaskCompleted", [taskId, completed])
                                }
                            }
                        }

                        Loader {
                            id: dayLoader
                            active: viewStack.currentIndex === 1
                            sourceComponent: Component {
                                DayView {
                                    currentDate: App.selectedDate
                                    savedScrollY: window.dayScrollY
                                    onScrollPositionChanged: contentY => window.dayScrollY = contentY
                                    events: window.visibleEvents
                                    selectedEventReference: window.selectedEventReference
                                    workDayStart: Number(window.preferences.workDayStart || 8)
                                    secondaryTime: window.secondaryTime
                                    workDayEnd: Number(window.preferences.workDayEnd || 18)
                                    pixelsPerHour: window.timelineZoom
                                    defaultDurationMinutes:
                                        Number(window.preferences.defaultDuration || 60)
                                    timeFormat: String(window.preferences.timeFormat || "system")
                                    tasks: window.tasksAvailable ? window.taskItems : []
                                    taskLists: window.taskLists
                                    showTasksInCalendar: window.showTasksInCalendar
                                    onEventActivated: value => window.openEventPopover(value)
                                    onEventContextMenuRequested: value => eventContextMenu.openFor(value)
                                    onTaskActivated: task => taskEditor.openExisting(task)
                                    onTaskCompletionRequested: (taskId, completed) =>
                                        window.callApp("setTaskCompleted", [taskId, completed])
                                    onTaskDroppedOnTime: (taskData, dateValue, startMinute) =>
                                        window.scheduleTaskAt(taskData, dateValue, startMinute)
                                    onZoomRequested: delta => window.zoomTimeline(delta)
                                    onCreateRequested: (dateValue, startMinute,
                                                        durationMinutes) =>
                                                           editor.openNew(dateValue, startMinute,
                                                                          durationMinutes)
                                    onEventTimeChanged: (value, dateValue, startMinute, durationMinutes) =>
                                                            window.rescheduleEvent(value, dateValue,
                                                                                   startMinute,
                                                                                   durationMinutes)
                                    onEventDateChanged: (value, dateValue) =>
                                                            window.moveEventToDate(value,
                                                                                   dateValue)
                                }
                            }
                        }

                        Loader {
                            id: weekLoader
                            active: viewStack.currentIndex === 2
                            sourceComponent: Component {
                                WeekView {
                                    currentDate: App.selectedDate
                                    savedScrollY: window.weekScrollY
                                    onScrollPositionChanged: contentY => window.weekScrollY = contentY
                                    events: window.visibleEvents
                                    selectedEventReference: window.selectedEventReference
                                    firstDayOfWeek: window.firstDayOfWeek
                                    showWeekNumbers: window.showWeekNumbers
                                    dayCount: window.weekViewDays
                                    hideWeekends: window.hideWeekends
                                    workDayStart: Number(window.preferences.workDayStart || 8)
                                    secondaryTime: window.secondaryTime
                                    workDayEnd: Number(window.preferences.workDayEnd || 18)
                                    pixelsPerHour: window.timelineZoom
                                    defaultDurationMinutes:
                                        Number(window.preferences.defaultDuration || 60)
                                    timeFormat: String(window.preferences.timeFormat || "system")
                                    tasks: window.tasksAvailable ? window.taskItems : []
                                    taskLists: window.taskLists
                                    showTasksInCalendar: window.showTasksInCalendar
                                    onEventActivated: value => window.openEventPopover(value)
                                    onEventContextMenuRequested: value => eventContextMenu.openFor(value)
                                    onTaskActivated: task => taskEditor.openExisting(task)
                                    onTaskCompletionRequested: (taskId, completed) =>
                                        window.callApp("setTaskCompleted", [taskId, completed])
                                    onTaskDroppedOnTime: (taskData, dateValue, startMinute) =>
                                        window.scheduleTaskAt(taskData, dateValue, startMinute)
                                    onZoomRequested: delta => window.zoomTimeline(delta)
                                    onDateSelected: dateValue => {
                                        window.selectDate(dateValue)
                                        window.setView("day")
                                    }
                                    onCreateRequested: (dateValue, startMinute,
                                                        durationMinutes) =>
                                                           editor.openNew(dateValue, startMinute,
                                                                          durationMinutes)
                                    onEventTimeChanged: (value, dateValue, startMinute, durationMinutes) =>
                                                            window.rescheduleEvent(value, dateValue,
                                                                                   startMinute,
                                                                                   durationMinutes)
                                    onEventDateChanged: (value, dateValue) =>
                                                            window.moveEventToDate(value,
                                                                                   dateValue)
                                    onEventAllDayRequested: (value, dateValue) =>
                                                                window.moveEventToAllDay(value,
                                                                                         dateValue)
                                }
                            }
                        }

                        Loader {
                            active: viewStack.currentIndex === 3
                            sourceComponent: Component {
                                MonthView {
                                    currentDate: App.selectedDate
                                    events: window.visibleEvents
                                    selectedEventReference: window.selectedEventReference
                                    firstDayOfWeek: window.firstDayOfWeek
                                    showWeekNumbers: window.showWeekNumbers
                                    hideWeekends: window.hideWeekends
                                    timeFormat: String(window.preferences.timeFormat || "system")
                                    tasks: window.tasksAvailable ? window.taskItems : []
                                    taskLists: window.taskLists
                                    showTasksInCalendar: window.showTasksInCalendar
                                    onEventActivated: value => window.openEventPopover(value)
                                    onEventContextMenuRequested: value => eventContextMenu.openFor(value)
                                    onTaskActivated: task => taskEditor.openExisting(task)
                                    onTaskCompletionRequested: (taskId, completed) =>
                                        window.callApp("setTaskCompleted", [taskId, completed])
                                    onDateSelected: dateValue => window.selectDate(dateValue)
                                    onCreateRequested: dateValue => editor.openNew(dateValue, 540)
                                    onEventDateChanged: (value, dateValue) =>
                                                            window.moveEventToDate(value, dateValue)
                                }
                            }
                        }

                        Loader {
                            active: viewStack.currentIndex === 4
                            sourceComponent: Component {
                                YearView {
                                    currentDate: App.selectedDate
                                    events: window.visibleEvents
                                    onDateSelected: dateValue => {
                                        window.selectDate(dateValue)
                                        window.setView("day")
                                    }
                                    onMonthSelected: dateValue => {
                                        window.selectDate(dateValue)
                                        window.setView("month")
                                    }
                                }
                            }
                        }
                    }

                    WelcomeState {
                        objectName: "welcomeStateCard"
                        anchors.centerIn: parent
                        width: Math.min(460, parent.width - 60)
                        height: implicitHeight
                        z: 40
                        connected: App.connected
                        busy: App.busy
                        ready: window.firstLoadComplete
                               && Boolean(window.appValue("preferencesLoaded", true))
                        accounts: window.appList("accounts")
                        onboardingDismissed: window.preferences.onboardingDismissed === true
                                             || window.preferences.onboardingDismissed === "true"
                        onAddCalendarRequested: settingsDrawer.openAccounts()
                        onDismissRequested: window.callApp("setPreference",
                                                           ["onboardingDismissed", true])
                        onReconnectRequested: window.handleErrorAction("reconnect")
                    }

                    Rectangle {
                        visible: App.busy && !window.firstLoadComplete
                        anchors.fill: parent
                        color: Theme.alpha(Theme.background, 0.78)
                        BusyIndicator {
                            anchors.centerIn: parent
                            running: true
                        }
                    }

                    UndoToast {
                        id: undoToast
                        anchors.horizontalCenter: parent.horizontalCenter
                        anchors.bottom: parent.bottom
                        anchors.bottomMargin: Theme.spacingLG
                        z: 50
                        onUndoRequested: window.callApp("undo", [])
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 30
                    color: Theme.darkBackground
                    border.color: Theme.divider
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: Theme.spacingMD
                        anchors.rightMargin: Theme.spacingMD
                        spacing: Theme.spacingSM
                        Text {
                            textFormat: Text.PlainText
                            Layout.fillWidth: true
                            text: App.busy ? qsTr("Working…") : App.statusText
                            color: Theme.mutedText
                            font.pixelSize: Theme.microFontSize
                            elide: Text.ElideRight
                        }
                        Text {
                            textFormat: Text.PlainText
                            text: qsTr("%n event(s) loaded", "", window.visibleEvents.length)
                            color: Theme.mutedText
                            font.pixelSize: Theme.microFontSize
                        }
                        Rectangle {
                            Layout.preferredWidth: 1
                            Layout.preferredHeight: 12
                            color: Theme.divider
                        }
                        Text {
                            textFormat: Text.PlainText
                            text: OmarchyTheme.sourceName
                            color: Theme.mutedText
                            font.pixelSize: Theme.microFontSize
                        }
                    }
                }
            }
        }
    }

    EventEditor {
        id: editor
        defaultDurationMinutes: Number(window.preferences.defaultDuration || 60)
        defaultCalendarId: String(window.preferences.defaultCalendarId || "")
        reminderPreferences: window.preferences
        workDayStart: Number(window.preferences.workDayStart || 8)
        workDayEnd: Number(window.preferences.workDayEnd || 18)
        timeFormat: String(window.preferences.timeFormat || "system")
        firstDayOfWeek: window.firstDayOfWeek
        customConferenceUrlTemplate: String(
            window.preferences.customConferenceUrlTemplate || "")
        eventTemplates: Array.isArray(window.preferences.eventTemplates)
                        ? window.preferences.eventTemplates : []
        onSaveRequested: (value, options) => window.saveEvent(value, options)
        onRemoveRequested: (eventId, options) => window.removeEvent(eventId, options)
        onDuplicateRequested: value => window.duplicateEvent(value)
        onExportRequested: eventId => window.beginEventExport(eventId)
        onJoinRequested: url => App.openExternalEventUrl(url)
        onSaveTemplateRequested: tpl => eventTemplateDialog.openFor(tpl)
    }

    EventPopover {
        id: eventPopover
        timeFormat: String(window.preferences.timeFormat || "system")
        canRsvp: {
            const cal = window.calendarFor(eventData.calendarId || "")
            const caps = cal.capabilities || ({})
            return caps.attendeeWrites === true || caps.provider === "google"
        }
        attachments: {
            const value = window.appObject("eventAttachments")
            return value.eventId === eventData.id
                    && String(value.recurrenceId || "") === String(eventData.recurrenceId || "")
                    ? (value.attachments || []) : []
        }
        onEditRequested: value => window.openEvent(value)
        onJoinRequested: url => App.openExternalEventUrl(url)
        onDuplicateRequested: value => window.duplicateEvent(value)
        onCopyRequested: value => {
            window.selectedEvent = value
            window.copySelectedEvent()
        }
        onDeleteRequested: value => {
            window.selectedEvent = value
            window.requestKeyboardDelete()
        }
        onRsvpRequested: (value, response) => window.callApp("respondToInvitation", [
            String(value.id || ""), response,
            value.recurrenceId ? "occurrence" : "series",
            String(value.recurrenceId || ""), Number(value.localRevision || 0)
        ])
    }

    EventContextMenu {
        id: eventContextMenu
        writableCalendars: window.writableCalendars
        onEditRequested: value => window.openEvent(value)
        onJoinRequested: url => App.openExternalEventUrl(url)
        onCopyRequested: value => {
            window.selectedEvent = value
            window.copySelectedEvent()
        }
        onCutRequested: value => {
            window.selectedEvent = value
            window.cutSelectedEvent()
        }
        onDuplicateRequested: value => window.duplicateEvent(value)
        onExportRequested: eventId => window.beginEventExport(eventId)
        onColorRequested: (value, color) => {
            if (!window.eventEditable(value))
                return
            const updated = Object.assign({}, value, {"color": color})
            window.submitInteractionMutation(updated, value)
        }
        onMoveRequested: (value, calendarId) => {
            if (!window.eventEditable(value))
                return
            const updated = Object.assign({}, value, {"calendarId": calendarId})
            window.saveEvent(updated, {
                "expectedLocalRevision": Number(value.localRevision || 0),
                "recurrenceScope": value.recurrenceId ? "occurrence" : "series",
                "guestNotificationPolicy": "none",
                "sourceCalendarId": String(value.calendarId || ""),
                "recurrenceId": String(value.recurrenceId || "")
            })
        }
        onDeleteRequested: value => {
            window.selectedEvent = value
            window.requestKeyboardDelete()
        }
    }

    GoToDateDialog {
        id: goToDateDialog
        firstDayOfWeek: window.firstDayOfWeek
        parseDateText: text => App.parseQuickAdd(text)
        onDateChosen: dateValue => window.selectDate(dateValue)
    }

    CommandPaletteDialog {
        id: commandPalette
        commands: window.buildPaletteCommands()
        onCommandTriggered: command => {
            if (command && typeof command.action === "function")
                command.action()
        }
    }

    EventTemplateDialog {
        id: eventTemplateDialog
        onTemplateSaved: tpl => {
            const next = window.eventTemplates.slice()
            next.push(tpl)
            window.callApp("setPreference", ["eventTemplates", next])
            window.announce(qsTr("Saved template %1").arg(tpl.name || ""))
        }
    }

    QuickAddDialog {
        id: quickAdd
        onDraftAccepted: draft => editor.openDraft(draft, App.selectedDate)
        onSaveNowRequested: (draft, asTask) => window.saveQuickAdd(draft, asTask)
    }

    MutationConfirmationDialog {
        id: mutationConfirmation
        onConfirmed: (context, options) => {
            if (context.kind === "delete") {
                window.removeEvent(String(context.eventId || ""), options)
                return
            }
            if (context.kind === "save")
                window.performInteractionMutation(context.draft || ({}), options)
        }
    }

    Dialog {
        id: crossAccountMoveDialog
        anchors.centerIn: Overlay.overlay
        width: Math.min(470, Overlay.overlay ? Overlay.overlay.width - 48 : 470)
        height: 190
        modal: true
        title: qsTr("Move event to another account?")
        standardButtons: Dialog.Cancel | Dialog.Ok
        closePolicy: Popup.CloseOnEscape

        contentItem: Text {
            textFormat: Text.PlainText
            width: crossAccountMoveDialog.availableWidth
            text: qsTr("OmaCalendar will create the destination event first. It will delete the original only after the destination provider acknowledges it.")
            color: Theme.text
            wrapMode: Text.Wrap
            font.pixelSize: Theme.smallFontSize
        }

        onAccepted: {
            const confirmedOptions = Object.assign({}, window.pendingMoveOptions,
                                                   {"confirmedCrossProvider": true})
            const value = window.pendingMoveEvent
            window.pendingMoveEvent = ({})
            window.pendingMoveOptions = ({})
            window.saveEvent(value, confirmedOptions)
        }
        onRejected: {
            window.pendingMoveEvent = ({})
            window.pendingMoveOptions = ({})
        }
    }

    ConflictMergeDialog {
        id: conflictMergeDialog
    }

    TasksPanel {
        id: tasksPanel
        tasks: window.taskItems
        taskLists: window.taskLists
        today: window.todayDate
        timeFormat: String(window.preferences.timeFormat || "system")
        onCreateRequested: task => window.callApp("createTask", [task])
        onCompletionRequested: (taskId, completed) =>
                                   window.callApp("setTaskCompleted", [taskId, completed])
        onEditRequested: task => taskEditor.openExisting(task)
        onAddSubtaskRequested: parentTask => taskEditor.openNew(
            String(parentTask.listId || ""), String(parentTask.dueDate || ""),
            String(parentTask.id || ""))
    }

    TaskEditor {
        id: taskEditor
        taskLists: window.taskLists
        allTasks: window.taskItems
        firstDayOfWeek: window.firstDayOfWeek
        timeFormat: String(window.preferences.timeFormat || "system")
        onSaveRequested: task => window.callApp(task.id ? "updateTask" : "createTask",
                                                [task])
        onRemoveRequested: taskId => window.callApp("removeTask", [taskId])
        onScheduleOnCalendarRequested: taskData => {
            const targetDate = taskData.dueDate
                    ? new Date(String(taskData.dueDate) + "T00:00:00")
                    : App.selectedDate
            editor.openDraft({
                "title": String(taskData.title || ""),
                "date": Qt.formatDate(targetDate, "yyyy-MM-dd"),
                "startMinute": 540,
                "durationMinutes": Number(window.preferences.defaultDuration || 60)
            }, App.selectedDate)
        }
    }

    ActivityPanel {
        id: activityPanel
        mode: "search"
        searchResults: window.searchResults
        tasks: window.taskItems
        taskLists: window.taskLists
        reminders: window.appList("reminders")
        invitations: window.invitations
        conflicts: window.conflicts
        operations: window.operations
        searchResultsModel: App.connected
                            ? window.appValue("searchResultsModel", null) : null
        remindersModel: window.appValue("remindersModel", null)
        invitationsModel: window.appValue("invitationsModel", null)
        conflictsModel: window.appValue("conflictsModel", null)
        operationsModel: window.appValue("operationsModel", null)
        calendars: App.calendars
        accounts: App.accounts
        connected: App.connected
        syncing: App.busy
        statusText: App.statusText
        timeFormat: String(window.preferences.timeFormat || "system")
        firstDayOfWeek: window.firstDayOfWeek
        onSearchRequested: (query, filters) => window.search(query, filters)
        onEventActivated: value => window.openEvent(value)
        onTaskActivated: task => taskEditor.openExisting(task)
        onResultJumpRequested: value => window.jumpToEvent(value)
        onRemindersRequested: window.callApp("loadReminders", [])
        onReminderSnoozeRequested: (reminderId, minutes, kind) =>
            window.callApp("snoozeReminder", [reminderId, minutes, kind])
        onReminderDismissRequested: (reminderId, kind) =>
            window.callApp("dismissReminder", [reminderId, kind])
        onJoinRequested: url => App.openExternalEventUrl(url)
        onInvitationResponseRequested: (invitationId, recurrenceId,
                                        expectedLocalRevision, response,
                                        recurrenceScope) =>
                                                   window.callApp("respondToInvitation",
                                                                  [invitationId,
                                                                   response,
                                                                   recurrenceScope,
                                                                   recurrenceId,
                                                                   expectedLocalRevision])
        onInvitationSeenRequested: invitationId =>
                                            window.callApp("markInvitationSeen",
                                                           [invitationId])
        onConflictResolutionRequested: (conflictId, strategy, mergedDraft) =>
                                                   window.callApp("resolveConflict",
                                                                  [conflictId,
                                                                   strategy,
                                                                   mergedDraft])
        onConflictMergeRequested: conflictData =>
                                              conflictMergeDialog.openFor(
                                                  conflictData)
        onOperationRetryRequested: operationId =>
                                               window.callApp("retryOperation",
                                                              [operationId])
        onOperationDiscardRequested: operationId =>
                                                 window.callApp("discardOperation",
                                                                [operationId])
        onSyncRequested: App.syncAll()
    }

    AccountSettingsDrawer {
        id: settingsDrawer
        accounts: App.accounts
        calendars: App.calendars
        calendarSets: window.calendarSets
        taskLists: window.taskLists
        icsSubscriptions: window.appObject("icsSubscriptions")
        accountsModel: window.appValue("accountsModel", null)
        calendarsModel: window.appValue("calendarsModel", null)
        calendarSetsModel: window.appValue("calendarSetsModel", null)
        connected: App.connected
        busy: App.busy
        statusText: App.statusText
        lastError: App.lastError
        googleSignInState: String(window.appValue("googleSignInState", ""))
        onCancelGoogleSignInRequested: window.callApp("cancelGoogleSignIn", [])
        onDismissErrorRequested: window.callApp("dismissError", [])
        lastBackupPath: window.appValue("lastBackupPath", "")
        preferences: window.preferences
        systemTimeZoneId: String(window.appValue("systemTimeZoneId", "UTC"))
        availableTimeZoneIds: window.appValue("availableTimeZoneIds", ["UTC"])
        bundledGoogleOAuthAvailable: Boolean(
                                           window.appValue(
                                               "bundledGoogleOAuthAvailable",
                                               false))
        googleOAuthConfigured: Boolean(
                                   window.appValue("googleOAuthConfigured", false))
        onConnectGoogleRequested: displayName => {
            if (settingsDrawer.bundledGoogleOAuthAvailable)
                App.connectGoogle(displayName)
            else
                App.connectGoogleConfigured(displayName)
        }
        onConnectGoogleClientRequested: (clientId, displayName) =>
                                            App.connectGoogleWithClientId(
                                                clientId, displayName)
        onConnectGoogleCredentialsRequested: displayName => {
            window.pendingGoogleDisplayName = displayName
            googleCredentialsFileDialog.open()
        }
        onAddCalDavRequested: (endpoint, username, password, displayName) =>
                                      App.addCalDavAccount(endpoint, username,
                                                          password, displayName)
        onAddLocalCalendarRequested: (name, color, muteAlerts) =>
                                             window.callApp("addLocalCalendar",
                                                            [name, color,
                                                             muteAlerts])
        onRenameLocalCalendarRequested: (calendarId, name) =>
            window.callApp("renameLocalCalendar", [calendarId, name])
        onRemoveCalendarRequested: calendarId => App.removeCalendar(calendarId)
        onAddIcsSubscriptionRequested: (url, username, password, displayName, refreshSeconds) =>
                                               window.callApp("addIcsSubscription",
                                                              [{"url": url,
                                                                "username": username,
                                                                "password": password,
                                                                "displayName": displayName,
                                                                "refreshSeconds": refreshSeconds}])
        onUpdateIcsSubscriptionRequested: config =>
            window.callApp("updateIcsSubscription", [config])
        onLoadIcsSubscriptionsRequested: window.callApp("loadIcsSubscriptions", [])
        onUpsertLocalTaskListRequested: list =>
            window.callApp("upsertLocalTaskList", [list])
        onRemoveLocalTaskListRequested: listId =>
            window.callApp("removeLocalTaskList", [listId])
        onSetTaskListEnabledRequested: (listId, enabled) =>
            window.callApp("setTaskListEnabled", [listId, enabled])
        onRemoveAccountRequested: (accountId, removeCachedData) => {
            if (!window.callApp("removeAccountWithOptions",
                                [accountId, removeCachedData]))
                App.removeAccount(accountId)
        }
        onReauthorizeAccountRequested: accountId => App.reauthorizeAccount(accountId)
        onUpdateAccountCredentialsRequested: (accountId, username, password) =>
                                                 App.updateAccountCredentials(
                                                     accountId, username, password)
        onSyncAccountRequested: accountId => App.syncAccount(accountId)
        onCalendarPreferenceChanged: (calendarId, key, value) =>
                                                 window.callApp("setCalendarPreference",
                                                                [calendarId, key, value])
        onPreferenceChanged: (key, value) =>
                                     window.callApp("setPreference", [key, value])
        onDiagnosticsRequested: window.callApp("previewDiagnostics", [])
        onBackupRequested: window.callApp("backupDatabase", [])
        onImportIcsRequested: importIcsFileDialog.open()
        onExportIcsRequested: icsExportDialog.openForSelection()
        onUpsertCalendarSetRequested: value => App.upsertCalendarSet(value)
        onRemoveCalendarSetRequested: setId => App.removeCalendarSet(setId)
    }

    FileDialog {
        id: googleCredentialsFileDialog
        title: qsTr("Choose Google desktop OAuth credentials")
        fileMode: FileDialog.OpenFile
        nameFilters: [qsTr("JSON files (*.json)"), qsTr("All files (*)")]
        onAccepted: App.connectGoogleWithCredentials(
                        selectedFile, window.pendingGoogleDisplayName)
    }

    FileDialog {
        id: importIcsFileDialog
        title: qsTr("Choose an iCalendar file")
        fileMode: FileDialog.OpenFile
        nameFilters: [qsTr("iCalendar files (*.ics)"), qsTr("All files (*)")]
        onAccepted: window.openIcsImport(selectedFile)
    }

    IcsImportDialog {
        id: icsImportDialog
        writableCalendars: window.writableCalendars
    }

    IcsExportDialog {
        id: icsExportDialog
        firstDayOfWeek: window.firstDayOfWeek
        calendarSets: window.calendarSets
        localWritableCalendars: window.localWritableCalendars
        activeCalendarSetIndex: window.calendarSetIndex(window.activeCalendarSetId)
        onScopeChosen: (scopeIndex, calendarSetId, calendarId, rangeStart, rangeEnd) => {
            const scope = window.exportScope(scopeIndex, calendarSetId, calendarId,
                                             rangeStart, rangeEnd)
            if (Object.keys(scope).length > 0) {
                window.pendingExportScope = scope
                icsExportDialog.close()
                exportIcsFileDialog.open()
            }
        }
    }

    PdfExportDialog {
        id: pdfExportDialog
        firstDayOfWeek: window.firstDayOfWeek
        onOptionsChosen: options => {
            const title = window.printTitle()
            window.pendingPdfOptions = Object.assign({}, options, {
                "title": title,
                "timePattern": Theme.timePattern(String(window.preferences.timeFormat
                                                        || "system")),
                "firstDayOfWeek": window.firstDayOfWeek === 0 ? 7 : window.firstDayOfWeek
            })
            pdfExportDialog.close()
            exportPdfFileDialog.open()
        }
    }

    FileDialog {
        id: exportPdfFileDialog
        title: qsTr("Save PDF")
        fileMode: FileDialog.SaveFile
        defaultSuffix: "pdf"
        nameFilters: [qsTr("PDF files (*.pdf)")]
        onAccepted: {
            if (!window.callApp("exportPdf", [window.pendingPdfOptions, selectedFile]))
                window.announce(qsTr("Saving as PDF needs a newer OmaCalendar"))
        }
    }

    FileDialog {
        id: exportIcsFileDialog
        title: qsTr("Save iCalendar export")
        fileMode: FileDialog.SaveFile
        defaultSuffix: "ics"
        nameFilters: [qsTr("iCalendar files (*.ics)")]
        onAccepted: App.exportIcs(window.pendingExportScope, selectedFile)
    }

    Connections {
        target: App
        function onIcsImportPreviewReady(preview) {
            icsImportDialog.preview = preview
        }
        function onIcsImportCompleted(result) {
            icsImportDialog.close()
        }
        function onOpenIcsImportRequested(file) {
            window.openIcsImport(file)
        }
        function onOpenIcsSubscriptionRequested(url) {
            settingsDrawer.openIcsSubscription(String(url))
        }
    }

    // .ics files dropped anywhere on the window. The controller validates the
    // file and answers with openIcsImportRequested, like a command-line import.
    IcsFileDropArea {
        objectName: "icsFileDropArea"
        anchors.fill: parent
        z: 1000
        onImportRequested: fileUrl => window.callApp("handleIcsImportFile", [fileUrl])
    }

    AppShortcuts {
        id: appShortcuts
        navigationEnabled: window.navigationShortcutsEnabled()
        nudgeEnabled: window.canNudgeSelection()
        hasSelectedEvent: Boolean(window.selectedEvent.id)
        canCutSelection: Boolean(window.selectedEvent.id)
                         && window.eventEditable(window.selectedEvent)
        hasClipboardEvent: window.eventClipboard !== null
        tasksAvailable: window.tasksAvailable
        editorOpen: editor.opened
        settingsOpen: settingsDrawer.opened
        onToggleTasksRequested: tasksPanel.opened ? tasksPanel.close() : window.openTasks()
        onPrintRequested: window.openPrint()
        onNewEventRequested: editor.openNew(App.selectedDate, 540)
        onQuickAddRequested: quickAdd.openEmpty()
        onSearchRequested: window.openActivity("search")
        onViewRequested: view => window.setView(view)
        onTodayRequested: window.goToday()
        onPeriodRequested: direction => window.navigatePeriod(direction)
        onSelectionDateMoveRequested: days => window.moveSelectionDate(days)
        onAdjacentEventRequested: direction => window.selectAdjacentEvent(direction)
        onOpenSelectionRequested: window.openKeyboardSelection()
        onNudgeRequested: (startMinutes, endMinutes, days) =>
                          window.nudgeSelectedEvent(startMinutes, endMinutes, days)
        onDeleteSelectionRequested: window.requestKeyboardDelete()
        onCopyRequested: window.copySelectedEvent()
        onCutRequested: window.cutSelectedEvent()
        onPasteRequested: window.pasteEvent()
        onUndoRequested: {
            undoToast.dismiss()
            window.callApp("undo", [])
        }
        onRedoRequested: {
            undoToast.dismiss()
            window.callApp("redo", [])
        }
        onSettingsRequested: settingsDrawer.open()
        onSyncRequested: App.syncAll()
        onImportRequested: importIcsFileDialog.open()
        onQuitRequested: Qt.quit()
        onHelpRequested: shortcutHelp.open()
        onGoToDateRequested: goToDateDialog.openEmpty()
        onCommandPaletteRequested: commandPalette.openEmpty()
        onZoomTimelineRequested: delta => window.zoomTimeline(delta)
    }

    ShortcutHelpDialog {
        id: shortcutHelp
        catalog: appShortcuts.catalog
    }

    // Screen readers hear the view and period after navigation settles, once
    // the period's events have loaded.
    Item {
        id: announcer
        objectName: "announcer"
        property string lastAnnouncement: ""
        property bool pending: false
        Accessible.role: Accessible.StaticText
        Accessible.name: lastAnnouncement
    }
    Timer {
        id: announceTimer
        interval: 350
        onTriggered: {
            announcer.pending = false
            window.announce(window.viewAnnouncement())
        }
    }
    onCurrentViewChanged: window.queueViewAnnouncement()
    onVisibleEventsChanged: {
        if (announcer.pending)
            announceTimer.restart()
    }
    Connections {
        target: App
        ignoreUnknownSignals: true
        function onSelectedDateChanged() { window.queueViewAnnouncement() }
    }

    Connections {
        target: App
        ignoreUnknownSignals: true
        function onMutationCompleted(message, undoable) {
            undoToast.show(message, undoable)
            window.announce(undoable ? qsTr("%1. Press Control Z to undo.").arg(message)
                                     : message)
        }
    }

    Connections {
        target: App
        function onEventsChanged() {
            window.firstLoadComplete = true
            window.reconcileSelectedEvent()
            if (activityPanel.searchText.length > 0)
                window.search(activityPanel.searchText,
                              window.activeSearchFilters)
        }
        function onCalendarsChanged() {
            window.calendarVisibilityOverrides = ({})
        }
        function onSelectedDateChanged() {
            window.visibleMonth = new Date(App.selectedDate.getFullYear(),
                                           App.selectedDate.getMonth(), 1)
        }
        function onPreferencesChanged() {
            window.applyInitialPreferences()
        }
        function onOpenEventRequested(eventData) {
            window.openEvent(eventData)
        }
        function onCreateEventRequested(draft) {
            editor.openExisting(draft)
        }
        function onOpenSectionRequested(section) {
            if (section === "tasks")
                window.openTasks()
            else if (section === "invitations" || section === "conflicts"
                     || section === "reminders" || section === "sync"
                     || section === "search")
                window.openActivity(section)
            else if (section === "accounts")
                settingsDrawer.openAccounts()
            else
                settingsDrawer.open()
        }
        function onOpenQuickAddRequested() {
            quickAdd.openEmpty()
        }
        function onOpenSearchRequested(query) {
            window.openActivity("search")
            if (query && query.length > 0)
                window.search(query, {})
        }
        function onOpenDateRequested(dateValue) {
            window.selectDate(dateValue)
        }
        function onOpenViewRequested(viewName) {
            window.setView(viewName)
        }
        function onWindowActivationRequested() {
            window.showNormal()
            window.raise()
            window.requestActivate()
        }
    }

    Component.onCompleted: {
        applyInitialPreferences()
        loadRangeFor(App.selectedDate, currentView)
    }

    function toggleSidebar() {
        sidebarVisible = !sidebarVisible
        // An explicit toggle wins over the width rule until the next crossing.
        sidebarAutoHidden = false
    }

    function updateSidebarForWidth() {
        if (width < Theme.sidebarCollapseWidth) {
            if (sidebarVisible) {
                sidebarVisible = false
                sidebarAutoHidden = true
            }
        } else if (sidebarAutoHidden) {
            sidebarVisible = true
            sidebarAutoHidden = false
        }
    }

    function latestCalendarSync() {
        const values = appList("calendars")
        let latest = null
        for (let index = 0; index < values.length; ++index) {
            const raw = String(values[index].lastSyncAt || "")
            if (raw.length === 0)
                continue
            const parsed = new Date(raw)
            if (isNaN(parsed.getTime()))
                continue
            if (latest === null || parsed.getTime() > latest.getTime())
                latest = parsed
        }
        return latest
    }

    function cacheFreshnessText() {
        // clockTick keeps the relative label refreshing once a minute.
        const tick = clockTick
        const latest = latestSyncDate
        if (latest === null)
            return qsTr("Cached · never synced")
        return qsTr("Cached · synced %1").arg(Theme.relativeSince(latest, new Date()))
    }

    function appValue(name, fallbackValue) {
        try {
            const value = App[name]
            return value === undefined || value === null ? fallbackValue : value
        } catch (error) {
            return fallbackValue
        }
    }

    function viewIndex(viewName) {
        if (viewName === "agenda")
            return 0
        if (viewName === "day")
            return 1
        if (viewName === "week")
            return 2
        if (viewName === "month")
            return 3
        if (viewName === "year")
            return 4
        return 3
    }

    function appList(name) {
        const value = appValue(name, [])
        return value && typeof value.length === "number" ? value : []
    }

    function appObject(name) {
        const value = appValue(name, {})
        return value && typeof value === "object" ? value : {}
    }

    // The error banner's action: the same paths the sidebar and the
    // settings use for the account the error is about.
    function handleErrorAction(action) {
        const accountId = String(window.appValue("lastErrorAccountId", ""))
        if (action === "reconnect") {
            App.reconnect()
        } else if (action === "sign_in" && accountId.length > 0) {
            window.callApp("reauthorizeAccount", [accountId])
        } else if (action === "sign_in" || action === "account_settings") {
            settingsDrawer.openAccounts()
        } else if (action === "retry") {
            if (accountId.length > 0)
                window.callApp("syncAccount", [accountId])
            else
                window.callApp("syncAll", [])
        }
    }

    function callApp(methodName, argumentsList) {
        try {
            const method = App[methodName]
            if (typeof method === "function") {
                method.apply(App, argumentsList || [])
                return true
            }
        } catch (error) {
            console.warn("App method unavailable:", methodName, error)
        }
        return false
    }

    function calendarFor(calendarId) {
        for (let index = 0; index < App.calendars.length; ++index) {
            if (App.calendars[index].id === calendarId)
                return App.calendars[index]
        }
        return {}
    }

    function decorateEvents(values) {
        const result = []
        for (let index = 0; index < values.length; ++index) {
            const value = Object.assign({}, values[index])
            const calendar = calendarFor(value.calendarId)
            value.calendarName = calendar.name || qsTr("Calendar")
            value.calendarColor = calendar.colorOverride || calendar.color || Theme.accent
            value.readOnly = value.readOnly === true || calendar.readOnly === true
            result.push(value)
        }
        return result
    }

    function filterVisibleEvents(values) {
        return CalendarVisibility.filterEvents(
                    values, appList("calendars"), calendarSets,
                    activeCalendarSetId, calendarVisibilityOverrides)
    }

    function activeSetCalendarIds() {
        return CalendarVisibility.activeSetCalendarIds(calendarSets,
                                                        activeCalendarSetId)
    }

    function calendarIsVisible(calendarId) {
        return CalendarVisibility.calendarIsVisible(
                    appList("calendars"), calendarVisibilityOverrides,
                    calendarId)
    }

    function setCalendarVisible(calendarId, visibleValue) {
        const next = Object.assign({}, calendarVisibilityOverrides)
        next[String(calendarId)] = visibleValue === true
        calendarVisibilityOverrides = next
        callApp("setCalendarVisibility", [calendarId, visibleValue])
    }

    function activateCalendarSet(setId) {
        callApp("activateCalendarSet", [String(setId || "")])
    }

    function applyInitialPreferences() {
        const savedView = String(preferences.currentView || "month")
        if (["agenda", "day", "week", "month", "year"].indexOf(savedView) >= 0
                && currentView !== savedView) {
            currentView = savedView
            loadRangeFor(App.selectedDate, savedView)
        }
    }

    function eventStart(value) {
        return EventIndex.eventStart(value)
    }

    function eventEnd(value) {
        return EventIndex.eventEnd(value)
    }

    function eventsForDate(dateValue, values) {
        const start = new Date(dateValue.getFullYear(), dateValue.getMonth(),
                               dateValue.getDate())
        const end = new Date(start.getFullYear(), start.getMonth(), start.getDate() + 1)
        const result = []
        for (let index = 0; index < values.length; ++index) {
            if (eventStart(values[index]) < end && eventEnd(values[index]) > start)
                result.push(values[index])
        }
        result.sort(function(first, second) {
            if (first.allDay !== second.allDay)
                return first.allDay ? -1 : 1
            return eventStart(first) - eventStart(second)
        })
        return result
    }

    function eventReference(value) {
        if (!value || !value.id)
            return ""
        return String(value.id) + "\n" + String(value.recurrenceId || "")
    }

    function selectedDateEvents() {
        return eventsForDate(App.selectedDate, visibleEvents)
    }

    function reconcileSelectedEvent() {
        const reference = selectedEventReference
        if (!reference)
            return
        for (let index = 0; index < visibleEvents.length; ++index) {
            if (eventReference(visibleEvents[index]) === reference) {
                selectedEvent = visibleEvents[index]
                return
            }
        }
        selectedEvent = ({})
    }

    function selectAdjacentEvent(direction) {
        if (currentView === "year") {
            moveSelectionDate(direction * 7)
            return
        }
        const candidates = selectedDateEvents()
        if (candidates.length === 0) {
            selectedEvent = ({})
            return
        }
        const reference = selectedEventReference
        let selectedIndex = -1
        for (let index = 0; index < candidates.length; ++index) {
            if (eventReference(candidates[index]) === reference) {
                selectedIndex = index
                break
            }
        }
        if (selectedIndex < 0)
            selectedIndex = direction > 0 ? 0 : candidates.length - 1
        else
            selectedIndex = Math.max(0, Math.min(candidates.length - 1,
                                                 selectedIndex + direction))
        selectedEvent = candidates[selectedIndex]
    }

    function moveSelectionDate(days) {
        const next = new Date(App.selectedDate.getFullYear(),
                              App.selectedDate.getMonth(),
                              App.selectedDate.getDate() + days)
        selectedEvent = ({})
        selectDate(next)
    }

    function openKeyboardSelection() {
        if (selectedEventReference) {
            openEvent(selectedEvent)
            return
        }
        const candidates = selectedDateEvents()
        if (candidates.length > 0) {
            selectedEvent = candidates[0]
            openEvent(selectedEvent)
        }
    }

    function selectDate(dateValue) {
        App.setSelectedDate(dateValue)
        visibleMonth = new Date(dateValue.getFullYear(), dateValue.getMonth(), 1)
        loadRangeFor(dateValue, currentView)
    }

    function extendAgenda() {
        // Bounded so a runaway scroll cannot request an unbounded range.
        if (agendaDayCount >= 366)
            return
        agendaDayCount += 31
        loadRangeFor(App.selectedDate, "agenda")
    }

    function setView(viewName) {
        currentView = viewName
        let anchorDate = App.selectedDate
        if (viewName === "agenda") {
            anchorDate = new Date()
            agendaDayCount = 31
            App.setSelectedDate(anchorDate)
            visibleMonth = new Date(anchorDate.getFullYear(),
                                    anchorDate.getMonth(), 1)
        }
        callApp("setCurrentView", [viewName])
        loadRangeFor(anchorDate, viewName)
    }

    function loadRangeFor(anchorDate, viewName) {
        let start
        let end
        if (viewName === "day") {
            start = new Date(anchorDate.getFullYear(), anchorDate.getMonth(),
                             anchorDate.getDate() - 1)
            end = new Date(anchorDate.getFullYear(), anchorDate.getMonth(),
                           anchorDate.getDate() + 2)
        } else if (viewName === "week") {
            const days = weekViewDates(anchorDate)
            start = DateRange.addDays(days[0], -1)
            end = DateRange.addDays(days[days.length - 1], 3)
        } else if (viewName === "agenda") {
            start = new Date(anchorDate.getFullYear(), anchorDate.getMonth(),
                             anchorDate.getDate() - 7)
            end = new Date(anchorDate.getFullYear(), anchorDate.getMonth(),
                           anchorDate.getDate() + agendaDayCount + 14)
        } else if (viewName === "year") {
            start = new Date(anchorDate.getFullYear(), 0, 1)
            end = new Date(anchorDate.getFullYear(), 11, 31)
        } else {
            start = new Date(anchorDate.getFullYear(), anchorDate.getMonth(), -7)
            end = new Date(anchorDate.getFullYear(), anchorDate.getMonth() + 1, 14)
        }
        const requestedRange = DateRange.includeMonthGrid(
                                 start, end, visibleMonth, firstDayOfWeek)
        App.loadRange(requestedRange.start, requestedRange.end)
    }

    // The days the current view shows, and the layout that prints it best.
    function printRange() {
        const anchor = App.selectedDate
        if (currentView === "day")
            return {"first": anchor, "last": anchor, "layout": "list"}
        if (currentView === "week") {
            const days = weekViewDates(anchor)
            return {"first": days[0], "last": days[days.length - 1], "layout": "list"}
        }
        if (currentView === "agenda")
            return {"first": anchor,
                    "last": new Date(anchor.getFullYear(), anchor.getMonth(),
                                     anchor.getDate() + Math.min(agendaDayCount, 366) - 1),
                    "layout": "list"}
        if (currentView === "year")
            return {"first": new Date(anchor.getFullYear(), 0, 1),
                    "last": new Date(anchor.getFullYear(), 11, 31), "layout": "month"}
        return {"first": new Date(visibleMonth.getFullYear(), visibleMonth.getMonth(), 1),
                "last": new Date(visibleMonth.getFullYear(), visibleMonth.getMonth() + 1, 0),
                "layout": "month"}
    }

    function openPrint() {
        const range = printRange()
        pdfExportDialog.openFor(range, range.layout)
    }

    function printTitle() {
        const setIndex = calendarSetIndex(activeCalendarSetId)
        const calendarSet = setIndex >= 0 ? calendarSets[setIndex] : null
        return calendarSet && calendarSet.name ? String(calendarSet.name) : "OmaCalendar"
    }

    function startOfWeek(dateValue) {
        return DateRange.startOfWeek(dateValue, firstDayOfWeek)
    }

    function reloadWeekRange() {
        if (currentView === "week")
            loadRangeFor(App.selectedDate, currentView)
    }

    // The days the week view shows when dateValue is selected.
    function weekViewDates(dateValue) {
        return DateRange.visibleDays(dateValue, firstDayOfWeek, weekViewDays, hideWeekends)
    }

    function navigatePeriod(direction) {
        const dateValue = new Date(App.selectedDate.getFullYear(),
                                   App.selectedDate.getMonth(),
                                   App.selectedDate.getDate())
        if (currentView === "week") {
            selectDate(DateRange.shiftAnchor(dateValue, firstDayOfWeek, weekViewDays,
                                             hideWeekends, direction))
            return
        }
        if (currentView === "day")
            dateValue.setDate(dateValue.getDate() + direction)
        else if (currentView === "agenda")
            dateValue.setDate(dateValue.getDate() + 7 * direction)
        else if (currentView === "year")
            dateValue.setFullYear(dateValue.getFullYear() + direction)
        else
            dateValue.setMonth(dateValue.getMonth() + direction)
        selectDate(dateValue)
    }

    function goToday() {
        selectDate(new Date())
    }

    function periodTitle() {
        if (currentView === "day")
            return Theme.longDate(App.selectedDate)
        if (currentView === "week") {
            const days = weekViewDates(App.selectedDate)
            const start = days[0]
            const end = days[days.length - 1]
            // "September 7–13" only where the month comes first; other
            // locales get both dates in their own month-day order.
            if (start.getMonth() === end.getMonth() && Theme.monthDayPattern === "MMMM d")
                return Theme.monthDay(start) + "–" + end.getDate()
            return qsTr("%1 – %2", "date range").arg(Theme.shortMonthDay(start))
                    .arg(Theme.shortMonthDay(end))
        }
        if (currentView === "year")
            return String(App.selectedDate.getFullYear())
        return Qt.formatDate(App.selectedDate, "MMMM yyyy")
    }

    function periodSubtitle() {
        if (currentView === "agenda")
            return qsTr("Upcoming agenda")
        if (currentView === "month")
            return Theme.longDate(App.selectedDate)
        if (currentView === "year")
            return qsTr("Year overview")
        if (currentView === "week")
            return weekViewName
        return qsTr("Day view")
    }

    function openEvent(value) {
        selectedEvent = value
        editor.openExisting(value)
    }

    function openEventPopover(value) {
        selectedEvent = value
        if (value && value.id)
            window.callApp("loadEventAttachments",
                           [String(value.id), String(value.recurrenceId || "")])
        eventPopover.openFor(value)
    }

    function scheduleTaskAt(taskData, dateValue, startMinute) {
        editor.openDraft({
            "title": String(taskData.title || ""),
            "date": Qt.formatDate(dateValue, "yyyy-MM-dd"),
            "startMinute": startMinute,
            "durationMinutes": Number(window.preferences.defaultDuration || 60)
        }, dateValue)
    }

    function zoomTimeline(delta) {
        const next = delta === 0 ? 60 : Math.max(36, Math.min(120, timelineZoom + delta))
        window.callApp("setPreference", ["timelineZoom", next])
    }

    function saveQuickAdd(draft, asTask) {
        if (asTask) {
            const task = {"title": String(draft.title || qsTr("Untitled task"))}
            let dueDate = String(draft.date || "")
            if (!dueDate && draft.startMinute >= 0)
                dueDate = Qt.formatDate(window.todayDate, "yyyy-MM-dd")
            if (dueDate)
                task.dueDate = dueDate
            if (dueDate && draft.startMinute >= 0) {
                const hh = String(Math.floor(draft.startMinute / 60)).padStart(2, "0")
                const mm = String(draft.startMinute % 60).padStart(2, "0")
                const timeText = hh + ":" + mm
                let dueUtc = typeof App.wallTimeToUtc === "function"
                        ? App.wallTimeToUtc(dueDate, timeText, "") : ""
                if (!dueUtc) {
                    const parsed = new Date(dueDate + "T" + timeText + ":00")
                    if (!isNaN(parsed.getTime()))
                        dueUtc = parsed.toISOString()
                }
                if (dueUtc)
                    task.dueUtc = dueUtc
            }
            if (draft.recurrenceRule)
                task.recurrenceRule = String(draft.recurrenceRule)
            if (draft.calendarHint) {
                const hint = String(draft.calendarHint).toLowerCase()
                for (let i = 0; i < window.taskLists.length; ++i) {
                    const candidate = window.taskLists[i]
                    if (candidate.readOnly !== true
                            && String(candidate.name || "").toLowerCase() === hint) {
                        task.listId = String(candidate.id)
                        break
                    }
                }
            }
            window.callApp("createTask", [task])
            return
        }
        let targetCalId = String(window.preferences.defaultCalendarId || "")
        if (draft.calendarHint) {
            const hint = String(draft.calendarHint).toLowerCase()
            for (let i = 0; i < writableCalendars.length; ++i) {
                if (String(writableCalendars[i].name || "").toLowerCase() === hint) {
                    targetCalId = String(writableCalendars[i].id)
                    break
                }
            }
        }
        if (!targetCalId && writableCalendars.length > 0)
            targetCalId = String(writableCalendars[0].id)
        if (!targetCalId) {
            editor.openDraft(draft, App.selectedDate)
            return
        }
        const date = draft.date ? new Date(String(draft.date) + "T00:00:00") : App.selectedDate
        const isAllDay = draft.allDay === true && !(draft.startMinute >= 0)
        const payload = {
            "calendarId": targetCalId,
            "summary": String(draft.title || qsTr("Untitled event")),
            "location": String(draft.location || ""),
            "allDay": isAllDay,
            "timeKind": isAllDay ? "all_day" : "zoned",
            "recurrenceRule": String(draft.recurrenceRule || "")
        }
        const reminderMin = typeof draft.reminderMinutes === "number" && draft.reminderMinutes >= 0
                ? draft.reminderMinutes
                : ReminderDefaults.resolve(window.preferences, targetCalId, isAllDay)
        if (reminderMin !== ReminderDefaults.kNone && reminderMin >= 0)
            payload.reminders = [{"method": "popup", "minutes": reminderMin}]
        if (isAllDay) {
            payload.startDate = Qt.formatDate(date, "yyyy-MM-dd")
            const endDate = draft.endDate ? new Date(String(draft.endDate) + "T00:00:00")
                                          : new Date(date.getFullYear(), date.getMonth(), date.getDate() + 1)
            payload.endDate = Qt.formatDate(endDate, "yyyy-MM-dd")
        } else {
            const startMin = draft.startMinute >= 0 ? draft.startMinute : 540
            const duration = draft.durationMinutes > 0 ? draft.durationMinutes
                                                       : Number(window.preferences.defaultDuration || 60)
            const startWall = new Date(date.getFullYear(), date.getMonth(), date.getDate(),
                                       Math.floor(startMin / 60), startMin % 60)
            const zone = String(window.preferences.displayTimeZone || App.systemTimeZoneId || "UTC")
            const startUtc = App.wallTimeToUtc(Qt.formatDate(startWall, "yyyy-MM-dd"),
                                               Qt.formatTime(startWall, "HH:mm"), zone)
            if (!startUtc) {
                editor.openDraft(draft, App.selectedDate)
                return
            }
            payload.startUtc = startUtc
            payload.endUtc = new Date(Date.parse(startUtc) + duration * 60000).toISOString()
            payload.startTimeZone = zone
            payload.endTimeZone = zone
        }
        window.saveEvent(payload, {"recurrenceScope": "series", "guestNotificationPolicy": "none"})
    }

    function buildPaletteCommands() {
        const list = [
            {"group": qsTr("Actions"), "title": qsTr("New event"), "subtitle": "Ctrl+N",
             "action": function() { editor.openNew(App.selectedDate, 540) }},
            {"group": qsTr("Actions"), "title": qsTr("Quick add"), "subtitle": "Q",
             "action": function() { quickAdd.openEmpty() }},
            {"group": qsTr("Actions"), "title": qsTr("Go to date…"), "subtitle": "G",
             "action": function() { goToDateDialog.openEmpty() }},
            {"group": qsTr("Actions"), "title": qsTr("Go to today"), "subtitle": "T",
             "action": function() { window.goToday() }},
            {"group": qsTr("Actions"), "title": qsTr("Search events and tasks"), "subtitle": "Ctrl+F",
             "action": function() { window.openActivity("search") }},
            {"group": qsTr("Actions"), "title": qsTr("Open reminders"), "subtitle": "",
             "action": function() { window.openActivity("reminders") }},
            {"group": qsTr("Actions"), "title": qsTr("Open invitations"), "subtitle": "",
             "action": function() { window.openActivity("invitations") }},
            {"group": qsTr("Actions"), "title": qsTr("Open tasks"), "subtitle": "Ctrl+Shift+T",
             "action": function() { window.openTasks() }},
            {"group": qsTr("Actions"), "title": qsTr("Sync all calendars"), "subtitle": "Ctrl+R",
             "action": function() { App.syncAll() }},
            {"group": qsTr("Actions"), "title": qsTr("Print / Save as PDF"), "subtitle": "Ctrl+P",
             "action": function() { window.openPrint() }},
            {"group": qsTr("Actions"), "title": qsTr("Settings"), "subtitle": "Ctrl+,",
             "action": function() { settingsDrawer.open() }},
            {"group": qsTr("Views"), "title": qsTr("Agenda view"), "subtitle": "Alt+1",
             "action": function() { window.setView("agenda") }},
            {"group": qsTr("Views"), "title": qsTr("Day view"), "subtitle": "Alt+2",
             "action": function() { window.setView("day") }},
            {"group": qsTr("Views"), "title": qsTr("Week view"), "subtitle": "Alt+3",
             "action": function() { window.setView("week") }},
            {"group": qsTr("Views"), "title": qsTr("Month view"), "subtitle": "Alt+4",
             "action": function() { window.setView("month") }},
            {"group": qsTr("Views"), "title": qsTr("Year view"), "subtitle": "Alt+5",
             "action": function() { window.setView("year") }},
            {"group": qsTr("Display"), "title": qsTr("Toggle week numbers"), "subtitle": "",
             "action": function() { window.callApp("setPreference", ["showWeekNumbers", !window.showWeekNumbers]) }},
            {"group": qsTr("Display"), "title": qsTr("Toggle weekends"), "subtitle": "",
             "action": function() { window.callApp("setPreference", ["hideWeekends", !window.hideWeekends]) }},
            {"group": qsTr("Display"), "title": qsTr("Toggle due tasks in calendar"), "subtitle": "",
             "action": function() { window.callApp("setPreference", ["showTasksInCalendar", !window.showTasksInCalendar]) }},
            {"group": qsTr("Display"), "title": qsTr("Timeline density: Compact"), "subtitle": "",
             "action": function() { window.callApp("setPreference", ["timelineZoom", 48]) }},
            {"group": qsTr("Display"), "title": qsTr("Timeline density: Comfortable"), "subtitle": "",
             "action": function() { window.callApp("setPreference", ["timelineZoom", 60]) }},
            {"group": qsTr("Display"), "title": qsTr("Timeline density: Spacious"), "subtitle": "",
             "action": function() { window.callApp("setPreference", ["timelineZoom", 80]) }}
        ]
        for (let i = 0; i < window.calendarSets.length; ++i) {
            const set = window.calendarSets[i]
            const setId = String(set.id || "")
            list.push({"group": qsTr("Sets"), "title": String(set.name || qsTr("Calendar set")),
                       "subtitle": "", "action": function() { window.activateCalendarSet(setId) }})
        }
        for (let i = 0; i < window.eventTemplates.length; ++i) {
            const tpl = window.eventTemplates[i]
            list.push({"group": qsTr("Templates"),
                       "title": String(tpl.name || tpl.title || qsTr("Template")),
                       "subtitle": "", "action": function() {
                           editor.openNew(App.selectedDate, 540)
                           editor.applyTemplate(tpl)
                       }})
        }
        return list
    }

    function saveEvent(value, options) {
        const mutationOptions = Object.assign({}, options || {})
        const sourceCalendarId = String(mutationOptions.sourceCalendarId || "")
        const targetCalendarId = String(value.calendarId || "")
        if (value.id && sourceCalendarId && targetCalendarId
                && sourceCalendarId !== targetCalendarId
                && calendarAccountId(sourceCalendarId)
                   !== calendarAccountId(targetCalendarId)
                && mutationOptions.confirmedCrossProvider !== true) {
            pendingMoveEvent = value
            pendingMoveOptions = mutationOptions
            crossAccountMoveDialog.open()
            return
        }
        if (callApp("saveEvent", [value, mutationOptions]))
            return
        if (value.id)
            App.updateEvent(value)
        else
            App.createEvent(value)
    }

    function calendarAccountId(calendarId) {
        const values = appList("calendars")
        for (let index = 0; index < values.length; ++index) {
            if (String(values[index].id) === String(calendarId))
                return String(values[index].accountId || "")
        }
        return ""
    }

    function accountProvider(accountId) {
        const values = appList("accounts")
        for (let index = 0; index < values.length; ++index) {
            if (String(values[index].id) === String(accountId))
                return String(values[index].provider || "")
        }
        return ""
    }

    function calendarSetIndex(setId) {
        for (let index = 0; index < calendarSets.length; ++index) {
            if (String(calendarSets[index].id) === String(setId))
                return index
        }
        return 0
    }

    function openIcsImport(fileUrl) {
        icsImportDialog.fileUrl = fileUrl
        icsImportDialog.preview = ({})
        icsImportDialog.open()
    }

    function exportScope(scopeIndex, calendarSetId, calendarId,
                         startText, endText) {
        if (scopeIndex === 1)
            return {"calendarSetId": String(calendarSetId
                                             || activeCalendarSetId)}
        if (scopeIndex === 2)
            return calendarId ? {"calendarId": String(calendarId)} : ({})
        const start = new Date(String(startText) + "T00:00:00")
        const inclusiveEnd = new Date(String(endText) + "T00:00:00")
        if (isNaN(start.getTime()) || isNaN(inclusiveEnd.getTime())
                || inclusiveEnd < start)
            return ({})
        inclusiveEnd.setDate(inclusiveEnd.getDate() + 1)
        return {"start": start.toISOString(), "end": inclusiveEnd.toISOString()}
    }

    function beginEventExport(eventId) {
        pendingExportScope = {"eventId": String(eventId)}
        editor.close()
        exportIcsFileDialog.open()
    }

    function removeEvent(eventId, options) {
        if (!callApp("requestDeleteEvent", [eventId, options]))
            App.removeEvent(eventId)
        selectedEvent = ({})
    }

    function duplicateEvent(value) {
        const copy = Object.assign({}, value)
        delete copy.id
        delete copy.remoteId
        delete copy.uid
        delete copy.etag
        delete copy.recurrenceId
        copy.summary = qsTr("%1 copy").arg(copy.summary || qsTr("Untitled event"))
        copy.dirty = false
        copy.conflict = false
        editor.openExisting(copy)
    }

    function rescheduleEvent(value, dateValue, startMinute, durationMinutes) {
        if (!eventEditable(value))
            return
        const revision = Number(value.localRevision)
        if (!isFinite(revision) || revision < 0) {
            console.warn("Cannot reschedule event without a local revision")
            return
        }
        const updated = Object.assign({}, value)
        const start = new Date(dateValue.getFullYear(), dateValue.getMonth(),
                               dateValue.getDate(), Math.floor(startMinute / 60),
                               startMinute % 60)
        updated.allDay = false
        if (value.allDay) {
            // Leaving the all-day lane: the event takes the display zone.
            updated.timeKind = "zoned"
            updated.startTimeZone = String(preferences.displayTimeZone
                                           || App.systemTimeZoneId || "UTC")
            updated.endTimeZone = updated.startTimeZone
        }
        updated.startUtc = utcForDisplayedWall(start, updated.timeKind)
        if (!updated.startUtc)
            return
        updated.endUtc = new Date(new Date(updated.startUtc).getTime()
                                  + durationMinutes * 60000).toISOString()
        updated.startDate = ""
        updated.endDate = ""
        updated.localRevision = revision
        submitInteractionMutation(updated, value)
    }

    // A timed event dropped on the all-day lane becomes a one-day all-day
    // event on that date.
    function moveEventToAllDay(value, dateValue) {
        if (!eventEditable(value) || value.allDay)
            return
        const revision = Number(value.localRevision)
        if (!isFinite(revision) || revision < 0) {
            console.warn("Cannot move event without a local revision")
            return
        }
        const updated = Object.assign({}, value)
        updated.allDay = true
        updated.timeKind = "all_day"
        updated.startDate = Qt.formatDate(dateValue, "yyyy-MM-dd")
        updated.endDate = Qt.formatDate(new Date(dateValue.getFullYear(), dateValue.getMonth(),
                                                 dateValue.getDate() + 1), "yyyy-MM-dd")
        updated.startUtc = ""
        updated.endUtc = ""
        updated.localRevision = revision
        submitInteractionMutation(updated, value)
    }

    function moveEventToDate(value, dateValue) {
        if (!eventEditable(value))
            return
        const revision = Number(value.localRevision)
        if (!isFinite(revision) || revision < 0) {
            console.warn("Cannot move event without a local revision")
            return
        }
        const start = eventStart(value)
        const end = eventEnd(value)
        if (Theme.sameDate(start, dateValue))
            return
        const duration = end - start
        const updated = Object.assign({}, value)
        if (value.allDay) {
            updated.startDate = Qt.formatDate(dateValue, "yyyy-MM-dd")
            const days = Math.max(1, Math.round(duration / 86400000))
            const newEnd = new Date(dateValue.getFullYear(), dateValue.getMonth(),
                                    dateValue.getDate() + days)
            updated.endDate = Qt.formatDate(newEnd, "yyyy-MM-dd")
        } else {
            const newStart = new Date(dateValue.getFullYear(), dateValue.getMonth(),
                                      dateValue.getDate(), start.getHours(),
                                      start.getMinutes())
            updated.startUtc = utcForDisplayedWall(newStart, value.timeKind)
            if (!updated.startUtc)
                return
            updated.endUtc = new Date(new Date(updated.startUtc).getTime()
                                      + duration).toISOString()
        }
        updated.localRevision = revision
        submitInteractionMutation(updated, value)
    }

    function submitInteractionMutation(updated, source) {
        const options = {
            "expectedLocalRevision": Number(source.localRevision),
            "recurrenceScope": source.recurrenceId ? "occurrence" : "series",
            "guestNotificationPolicy": "none",
            "sourceCalendarId": String(source.calendarId || ""),
            "recurrenceId": String(source.recurrenceId || "")
        }
        if (mutationConfirmation.needsChoiceFor(source)) {
            mutationConfirmation.openFor(
                        source, qsTr("Apply change"),
                        {"kind": "save", "draft": updated}, options,
                        futureScopeSupportedForEvent(source))
            return
        }
        performInteractionMutation(updated, options)
    }

    function performInteractionMutation(updated, options) {
        if (!callApp("saveEvent", [updated, options]))
            console.warn("AppController.saveEvent is unavailable")
    }

    function requestKeyboardDelete() {
        const value = selectedEvent
        if (!value || !value.id || !eventEditable(value))
            return
        const options = {
            "expectedLocalRevision": Number(value.localRevision),
            "recurrenceScope": value.recurrenceId ? "occurrence" : "series",
            "guestNotificationPolicy": "none",
            "recurrenceId": String(value.recurrenceId || "")
        }
        if (mutationConfirmation.needsChoiceFor(value)) {
            mutationConfirmation.openFor(
                        value, qsTr("Delete event"),
                        {"kind": "delete", "eventId": String(value.id)}, options,
                        futureScopeSupportedForEvent(value))
            return
        }
        removeEvent(String(value.id), options)
    }

    function copySelectedEvent() {
        const clip = EventClipboard.copy(selectedEvent && selectedEvent.id ? selectedEvent : null)
        if (!clip)
            return false
        eventClipboard = clip
        announce(qsTr("Copied %1").arg(clip.summary || qsTr("Untitled event")))
        return true
    }

    // Copy, then delete through the same path as the Delete key, with its
    // recurrence prompt and undo.
    function cutSelectedEvent() {
        if (!selectedEvent || !selectedEvent.id || !eventEditable(selectedEvent))
            return
        if (copySelectedEvent())
            requestKeyboardDelete()
    }

    // The calendar a pasted event goes to: the original's when it can be
    // written, otherwise the default calendar, otherwise the first writable.
    function pasteCalendarId(clip) {
        const candidates = [String(clip.sourceCalendarId || ""),
                            String(preferences.defaultCalendarId || "")]
        for (const candidate of candidates) {
            for (let index = 0; index < writableCalendars.length; ++index) {
                if (candidate && String(writableCalendars[index].id) === candidate)
                    return candidate
            }
        }
        return writableCalendars.length > 0 ? String(writableCalendars[0].id) : ""
    }

    // Creates a new event from the clipboard on the selected day at the
    // copied time, through the normal create path, so undo removes it.
    function pasteEvent() {
        if (!eventClipboard)
            return
        const calendarId = pasteCalendarId(eventClipboard)
        const draft = EventClipboard.paste(eventClipboard, App.selectedDate, calendarId,
                                           (dateValue, timeKind) =>
                                               utcForDisplayedWall(dateValue, timeKind))
        if (!draft) {
            announce(qsTr("The event cannot be pasted on this day."))
            return
        }
        const capabilities = calendarFor(calendarId).capabilities || ({})
        if (capabilities.recurringEvents === false || capabilities.recurrence === false)
            draft.recurrenceRule = ""
        saveEvent(draft, {"recurrenceScope": "series", "guestNotificationPolicy": "none"})
        announce(qsTr("Pasted %1 on %2").arg(draft.summary || qsTr("Untitled event"))
                 .arg(Theme.longDate(App.selectedDate)))
    }

    function futureScopeSupportedForEvent(value) {
        const calendar = calendarFor(value.calendarId)
        const capabilities = calendar.capabilities || ({})
        return capabilities.thisAndFuture === true
    }

    function eventEditable(value) {
        if (!value || value.readOnly === true || value.conflict === true
                || value.dirty === true)
            return false
        const calendar = calendarFor(value.calendarId)
        if (calendar.readOnly === true)
            return false
        const operationState = String(value.operationState || value.syncState || "")
        return operationState !== "pending" && operationState !== "sending"
                && operationState !== "blocked" && operationState !== "retry_wait"
                && operationState !== "failed" && operationState !== "error"
    }

    function utcForDisplayedWall(dateValue, timeKind) {
        if (timeKind === "floating") {
            return new Date(Date.UTC(dateValue.getFullYear(), dateValue.getMonth(),
                                     dateValue.getDate(), dateValue.getHours(),
                                     dateValue.getMinutes(), 0)).toISOString()
        }
        return App.wallTimeToUtc(Qt.formatDate(dateValue, "yyyy-MM-dd"),
                                 Qt.formatTime(dateValue, "HH:mm"),
                                 String(preferences.displayTimeZone || ""))
    }

    // Shows a search result in the calendar: its day, selected, and on a
    // timeline scrolled to it. The year view has no events, so it opens the day.
    function jumpToEvent(value) {
        const start = eventStart(value)
        if (isNaN(start.getTime())) {
            openEvent(value)
            return
        }
        if (currentView === "year")
            setView("day")
        selectDate(start)
        selectedEvent = value
        activityPanel.close()
        if (!value.allDay) {
            const minute = start.getHours() * 60 + start.getMinutes()
            const dayView = currentView === "day" ? dayLoader.item as DayView : null
            const weekView = currentView === "week" ? weekLoader.item as WeekView : null
            if (dayView)
                dayView.revealMinute(minute)
            else if (weekView)
                weekView.revealMinute(minute)
        }
        announce(qsTr("Showing %1, %2").arg(value.summary || qsTr("Untitled event"))
                 .arg(Theme.longDate(start)))
    }

    // The daemon searches every cached event; without it, only the events
    // loaded for the current views can be searched here.
    function search(query, filters) {
        const normalized = String(query || "").trim().toLowerCase()
        const requestedFilters = filters || ({})
        const attendee = String(requestedFilters.attendee || "").trim().toLowerCase()
        if (normalized.length === 0 && attendee.length === 0) {
            localSearchResults = []
            activeSearchFilters = ({})
            return
        }
        activeSearchFilters = requestedFilters
        if (App.connected) {
            localSearchResults = []
            callApp("searchEvents", [query, requestedFilters])
            return
        }
        const result = []
        const calendarIds = requestedFilters.calendarIds || []
        const rangeStart = requestedFilters.start
                ? new Date(requestedFilters.start) : null
        const rangeEnd = requestedFilters.end
                ? new Date(requestedFilters.end) : null
        for (let index = 0; index < decoratedEvents.length; ++index) {
            const value = decoratedEvents[index]
            if (calendarIds.length > 0
                    && calendarIds.indexOf(String(value.calendarId)) < 0)
                continue
            if (requestedFilters.accountId
                    && calendarAccountId(value.calendarId)
                       !== String(requestedFilters.accountId))
                continue
            const start = eventStart(value)
            const end = eventEnd(value)
            if (rangeStart && end <= rangeStart)
                continue
            if (rangeEnd && start >= rangeEnd)
                continue
            const attendees = value.attendees || []
            if (requestedFilters.invitationState) {
                let matchingResponse = false
                for (let attendeeIndex = 0; attendeeIndex < attendees.length;
                     ++attendeeIndex) {
                    const response = String(attendees[attendeeIndex].responseStatus
                                            || attendees[attendeeIndex].partstat
                                            || "").toLowerCase()
                    if (response === String(requestedFilters.invitationState)
                                      .toLowerCase()) {
                        matchingResponse = true
                        break
                    }
                }
                if (!matchingResponse)
                    continue
            }
            let haystack = String(value.summary || "") + "\n"
                    + String(value.description || "") + "\n"
                    + String(value.location || "")
            let people = ""
            for (let attendeeIndex = 0; attendeeIndex < attendees.length; ++attendeeIndex) {
                people += "\n" + String(attendees[attendeeIndex].email || "")
                        + "\n" + String(attendees[attendeeIndex].displayName || "")
            }
            if (value.organizer)
                people += "\n" + String(value.organizer.email || "")
                        + "\n" + String(value.organizer.displayName || "")
            haystack += people
            if (normalized.length > 0 && haystack.toLowerCase().indexOf(normalized) < 0)
                continue
            if (attendee.length > 0 && people.toLowerCase().indexOf(attendee) < 0)
                continue
            result.push(value)
        }
        localSearchResults = result
    }

    function openTasks() {
        activityPanel.close()
        tasksPanel.open()
    }

    function openActivity(modeName) {
        activityPanel.mode = modeName
        activityPanel.open()
    }

    function failedOperationCount() {
        let count = 0
        for (let index = 0; index < operations.length; ++index) {
            if (operations[index].state === "blocked"
                    || operations[index].state === "retry_wait")
                ++count
        }
        return count
    }

    function queueViewAnnouncement() {
        announcer.pending = true
        announceTimer.restart()
    }

    function announce(message) {
        if (!message)
            return
        announcer.lastAnnouncement = message
        // Accessible.announce is available from Qt 6.8.
        if (typeof announcer.Accessible.announce === "function")
            announcer.Accessible.announce(message)
    }

    // [start, end) of the period the current view shows.
    function periodBounds() {
        const day = new Date(App.selectedDate.getFullYear(), App.selectedDate.getMonth(),
                             App.selectedDate.getDate())
        if (currentView === "day")
            return {"start": day, "end": new Date(day.getFullYear(), day.getMonth(),
                                                  day.getDate() + 1)}
        if (currentView === "week") {
            const days = weekViewDates(day)
            return {"start": days[0], "end": DateRange.addDays(days[days.length - 1], 1)}
        }
        if (currentView === "agenda")
            return {"start": day, "end": new Date(day.getFullYear(), day.getMonth(),
                                                  day.getDate() + agendaDayCount)}
        if (currentView === "year")
            return {"start": new Date(day.getFullYear(), 0, 1),
                    "end": new Date(day.getFullYear() + 1, 0, 1)}
        return {"start": new Date(day.getFullYear(), day.getMonth(), 1),
                "end": new Date(day.getFullYear(), day.getMonth() + 1, 1)}
    }

    // For example "Week view, September 28–October 4, 12 events".
    function viewAnnouncement() {
        const bounds = periodBounds()
        let count = 0
        for (let index = 0; index < visibleEvents.length; ++index) {
            const value = visibleEvents[index]
            if (eventStart(value) < bounds.end && eventEnd(value) > bounds.start)
                ++count
        }
        const labels = {"agenda": qsTr("Agenda"), "day": qsTr("Day view"),
                        "week": weekViewName, "month": qsTr("Month view"),
                        "year": qsTr("Year view")}
        const period = currentView === "agenda"
                ? qsTr("from %1").arg(Theme.longDate(bounds.start))
                : currentView === "day"
                  ? Theme.longDate(bounds.start) : periodTitle()
        return qsTr("%1, %2, %n event(s)", "", count).arg(labels[currentView] || "")
                .arg(period)
    }

    function canNudgeSelection() {
        return currentView !== "year" && Boolean(selectedEvent && selectedEvent.id)
                && eventEditable(selectedEvent)
    }

    // Moves the selected event by minutes and days, or changes its length by
    // resizeMinutes, through the same path as dragging it.
    function nudgeSelectedEvent(minutes, resizeMinutes, days) {
        const value = selectedEvent
        if (!canNudgeSelection())
            return
        const start = eventStart(value)
        const end = eventEnd(value)
        const title = value.summary || qsTr("Untitled event")
        const multiDay = value.allDay || !Theme.sameDate(start, new Date(end.getTime() - 1))
        if (multiDay) {
            if (days === 0)
                return
            const target = new Date(start.getFullYear(), start.getMonth(),
                                    start.getDate() + days)
            moveEventToDate(value, target)
            announce(qsTr("%1 moved to %2").arg(title)
                     .arg(Theme.longDate(target)))
            return
        }
        const duration = Math.round((end - start) / 60000)
        const nextDuration = Math.max(15, duration + resizeMinutes)
        if (resizeMinutes !== 0 && nextDuration === duration)
            return
        const moved = new Date(start.getFullYear(), start.getMonth(), start.getDate() + days,
                               start.getHours(), start.getMinutes() + minutes)
        rescheduleEvent(value, new Date(moved.getFullYear(), moved.getMonth(), moved.getDate()),
                        moved.getHours() * 60 + moved.getMinutes(), nextDuration)
        if (resizeMinutes !== 0) {
            const movedEnd = new Date(moved.getTime() + nextDuration * 60000)
            announce(qsTr("%1 now ends at %2").arg(title)
                     .arg(Theme.formatTime(movedEnd, String(preferences.timeFormat
                                                            || "system"))))
        } else {
            announce(qsTr("%1 moved to %2").arg(title)
                     .arg(Theme.shortDate(moved) + " "
                          + Theme.formatTime(moved, String(preferences.timeFormat
                                                           || "system"))))
        }
    }

    function navigationShortcutsEnabled() {
        return !editor.opened && !settingsDrawer.opened && !activityPanel.opened
               && !quickAdd.opened && !tasksPanel.opened && !taskEditor.opened
               && !eventPopover.opened && !goToDateDialog.opened
               && !commandPalette.opened && !eventTemplateDialog.opened
    }
}
