pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import OmaCalendar
import "../StatusLabels.js" as StatusLabels

Drawer {
    id: root

    property string mode: "search"
    property var searchResults: []
    property var tasks: []
    property var taskLists: []
    property var reminders: []
    property var invitations: []
    property var conflicts: []
    property var operations: []
    property var calendars: []
    property var accounts: []
    property var searchResultsModel: null
    property var remindersModel: null
    property var invitationsModel: null
    property var conflictsModel: null
    property var operationsModel: null
    readonly property var effectiveSearchResultsModel: searchResultsModel
                                                        || searchResults
    readonly property var effectiveRemindersModel: remindersModel || reminders
    readonly property var matchingTasks: {
        const needle = searchField.text.trim().toLowerCase()
        if (!needle)
            return []
        return (tasks || []).filter(function(task) {
            return String(task.title || "").toLowerCase().indexOf(needle) >= 0
                    || String(task.notes || "").toLowerCase().indexOf(needle) >= 0
        }).slice(0, 20)
    }
    readonly property var effectiveInvitationsModel: invitationsModel
                                                      || invitations
    readonly property var effectiveConflictsModel: conflictsModel || conflicts
    readonly property var effectiveOperationsModel: operationsModel || operations
    property bool connected: false
    property bool syncing: false
    property string statusText: ""
    property string searchText: searchField.text
    property string timeFormat: "system"
    // Qt's numbering: Monday is 1, Sunday is 7.
    property int firstDayOfWeek: Qt.locale().firstDayOfWeek
    property var pendingInvitation: ({})
    property string pendingInvitationResponse: ""

    signal searchRequested(string query, var filters)
    signal eventActivated(var eventData)
    signal taskActivated(var taskData)
    // A search result was chosen: show it in the calendar.
    signal resultJumpRequested(var eventData)
    signal remindersRequested()
    signal reminderSnoozeRequested(var reminderId, int minutes, string kind)
    signal reminderDismissRequested(var reminderId, string kind)
    signal joinRequested(string url)
    signal invitationResponseRequested(string invitationId, string recurrenceId,
                                        var expectedLocalRevision, string response,
                                        string recurrenceScope)
    signal invitationSeenRequested(string invitationId)
    signal conflictResolutionRequested(string conflictId, string strategy, var mergedDraft)
    signal conflictMergeRequested(var conflictData)
    signal operationRetryRequested(var operationId)
    signal operationDiscardRequested(var operationId)
    signal syncRequested()

    edge: Qt.RightEdge
    width: Math.min(Theme.panelWidth, Overlay.overlay
                    ? Overlay.overlay.width * 0.42 : Theme.panelWidth)
    height: Overlay.overlay ? Overlay.overlay.height : 720
    modal: false
    dim: false

    onModeChanged: {
        const modes = ["search", "invitations", "reminders", "conflicts", "sync"]
        const nextIndex = modes.indexOf(mode)
        if (nextIndex >= 0)
            tabs.currentIndex = nextIndex
        else
            mode = "search"
        if (mode === "reminders" && opened)
            remindersRequested()
    }
    onOpened: {
        if (mode === "search")
            searchField.forceActiveFocus()
        else if (mode === "reminders")
            remindersRequested()
    }

    background: Rectangle {
        color: Theme.surface
        border.color: Theme.border
    }

    contentItem: ColumnLayout {
        spacing: 0

        RowLayout {
            Layout.fillWidth: true
            Layout.margins: Theme.spacingLG
            Layout.bottomMargin: Theme.spacingSM

            AppCloseButton {
                toolTipText: qsTr("Close activity center")
                onClicked: root.close()
            }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 2
                Text {
                    textFormat: Text.PlainText
                    text: qsTr("Activity center")
                    color: Theme.text
                    font.pixelSize: Theme.fontSize + 4
                    font.weight: Font.Bold
                }
                Text {
                    textFormat: Text.PlainText
                    text: root.connected ? root.statusText : qsTr("Calendar service offline")
                    color: Theme.mutedText
                    font.pixelSize: Theme.microFontSize
                    elide: Text.ElideRight
                }
            }
        }

        TabBar {
            id: tabs
            Layout.fillWidth: true
            currentIndex: 0
            background: Rectangle { color: Theme.darkBackground }
            onCurrentIndexChanged: {
                const modes = ["search", "invitations", "reminders", "conflicts", "sync"]
                root.mode = modes[currentIndex]
                if (currentIndex === 0 && root.opened)
                    searchField.forceActiveFocus()
                else if (currentIndex === 2 && root.opened)
                    root.remindersRequested()
            }

            AppTabButton { text: qsTr("Search") }
            AppTabButton { text: qsTr("Invites") + (root.modelCount(
                                                root.effectiveInvitationsModel) > 0
                                            ? "  " + root.modelCount(
                                                root.effectiveInvitationsModel) : "") }
            AppTabButton {
                objectName: "remindersTab"
                text: qsTr("Reminders") + (root.modelCount(root.effectiveRemindersModel) > 0
                                           ? "  " + root.modelCount(
                                                 root.effectiveRemindersModel) : "")
            }
            AppTabButton {
                objectName: "conflictsTab"
                text: qsTr("Conflicts") + (root.modelCount(root.effectiveConflictsModel) > 0
                                           ? "  " + root.modelCount(
                                                 root.effectiveConflictsModel) : "")
            }
            AppTabButton { objectName: "syncTab"; text: qsTr("Sync") }
        }

        StackLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            currentIndex: tabs.currentIndex

            Item {
                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: Theme.spacingLG
                    spacing: Theme.spacingMD

                    AppTextField {
                        id: searchField
                        objectName: "searchField"
                        Layout.fillWidth: true
                        placeholderText: qsTr("Search events, people, notes, locations…")
                        accessibleName: qsTr("Search all events")
                        inputMethodHints: Qt.ImhNoPredictiveText
                        onTextEdited: searchDelay.restart()
                        onAccepted: root.submitSearch()

                        Timer {
                            id: searchDelay
                            interval: 180
                            repeat: false
                            onTriggered: root.submitSearch()
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        AppComboBox {
                            id: searchCalendarFilter
                            Layout.fillWidth: true
                            model: root.calendarFilterModel()
                            textRole: "name"
                            valueRole: "id"
                            Accessible.name: qsTr("Search calendar filter")
                            onActivated: root.submitSearch()
                        }
                        AppComboBox {
                            id: searchAccountFilter
                            Layout.fillWidth: true
                            model: root.accountFilterModel()
                            textRole: "name"
                            valueRole: "id"
                            Accessible.name: qsTr("Search account filter")
                            onActivated: root.submitSearch()
                        }
                        AppComboBox {
                            id: searchInvitationFilter
                            Layout.fillWidth: true
                            model: [
                                {"text": qsTr("Any response"), "value": ""},
                                {"text": qsTr("Needs response"), "value": "needsAction"},
                                {"text": qsTr("Accepted"), "value": "accepted"},
                                {"text": qsTr("Maybe"), "value": "tentative"},
                                {"text": qsTr("Declined"), "value": "declined"}
                            ]
                            textRole: "text"
                            valueRole: "value"
                            Accessible.name: qsTr("Search invitation response filter")
                            onActivated: root.submitSearch()
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        AppComboBox {
                            id: searchWhenFilter
                            objectName: "searchWhenFilter"
                            Layout.fillWidth: true
                            model: [
                                {"text": qsTr("Any time"), "value": ""},
                                {"text": qsTr("Upcoming"), "value": "upcoming"},
                                {"text": qsTr("Past"), "value": "past"},
                                {"text": qsTr("Date range"), "value": "range"}
                            ]
                            textRole: "text"
                            valueRole: "value"
                            Accessible.name: qsTr("Search time filter")
                            onActivated: root.submitSearch()
                        }
                        AppTextField {
                            id: searchGuestFilter
                            objectName: "searchGuestFilter"
                            Layout.fillWidth: true
                            placeholderText: qsTr("Guest or organizer")
                            accessibleName: qsTr("Search by guest or organizer")
                            onTextEdited: searchDelay.restart()
                            onAccepted: root.submitSearch()
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        visible: searchWhenFilter.currentValue === "range"
                        AppDateField {
                            id: searchStartDate
                            objectName: "searchStartDate"
                            Layout.fillWidth: true
                            firstDayOfWeek: root.firstDayOfWeek
                            placeholderText: qsTr("From YYYY-MM-DD")
                            accessibleName: qsTr("Search start date")
                            onAccepted: root.submitSearch()
                            onPicked: root.submitSearch()
                        }
                        AppDateField {
                            id: searchEndDate
                            objectName: "searchEndDate"
                            Layout.fillWidth: true
                            firstDayOfWeek: root.firstDayOfWeek
                            placeholderText: qsTr("Through YYYY-MM-DD")
                            accessibleName: qsTr("Search end date")
                            onAccepted: root.submitSearch()
                            onPicked: root.submitSearch()
                        }
                    }
                    Text {
                        objectName: "offlineSearchNote"
                        visible: !root.connected
                        Layout.fillWidth: true
                        textFormat: Text.PlainText
                        text: qsTr("Offline: searching only the events already loaded.")
                        color: Theme.warning
                        font.pixelSize: Theme.microFontSize
                        wrapMode: Text.Wrap
                    }

                    ListView {
                        id: searchList
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        model: root.effectiveSearchResultsModel
                        spacing: Theme.spacingSM
                        clip: true
                        boundsBehavior: Flickable.StopAtBounds
                        ScrollBar.vertical: ScrollBar {}
                        delegate: EventRow {
                            required property var modelData
                            width: ListView.view.width
                            eventData: modelData
                            showDate: true
                            timeFormat: root.timeFormat
                            highlight: searchField.text
                            jumpOnClick: true
                            ToolTip.visible: hovered && !generatedInstance
                            ToolTip.delay: 600
                            ToolTip.text: qsTr("Click to show in the calendar, double-click to edit")
                            onJumpRequested: value => root.resultJumpRequested(value)
                            onEditRequested: value => root.eventActivated(value)
                        }
                        EmptyState {
                            visible: searchList.count === 0 && root.matchingTasks.length === 0
                            anchors.centerIn: parent
                            width: Math.min(300, parent.width - 24)
                            iconText: "⌕"
                            title: searchField.text.trim().length === 0
                                   && searchGuestFilter.text.trim().length === 0
                                   ? qsTr("Search every calendar")
                                   : qsTr("No matching events")
                            description: searchField.text.trim().length === 0
                                         && searchGuestFilter.text.trim().length === 0
                                         ? qsTr("Results include titles, people, notes, and locations.")
                                         : qsTr("Try fewer words or a different spelling.")
                        }
                    }

                    SectionLabel {
                        visible: root.matchingTasks.length > 0
                        text: qsTr("TASKS")
                    }
                    ListView {
                        objectName: "searchTaskList"
                        visible: root.matchingTasks.length > 0
                        Layout.fillWidth: true
                        Layout.preferredHeight: Math.min(180, contentHeight)
                        clip: true
                        spacing: Theme.spacingXS
                        model: root.matchingTasks
                        delegate: ItemDelegate {
                            id: matchTaskRow
                            required property var modelData
                            width: ListView.view.width
                            implicitHeight: 36
                            onClicked: root.taskActivated(matchTaskRow.modelData)
                            background: Rectangle {
                                radius: Theme.radiusMD
                                color: matchTaskRow.hovered ? Theme.surfaceAlt
                                                            : Theme.background
                                border.color: Theme.border
                            }
                            contentItem: RowLayout {
                                spacing: Theme.spacingSM
                                Text {
                                    textFormat: Text.PlainText
                                    Layout.fillWidth: true
                                    text: String(matchTaskRow.modelData.title || "")
                                    color: matchTaskRow.modelData.completed
                                           ? Theme.mutedText : Theme.text
                                    font.strikeout: matchTaskRow.modelData.completed === true
                                    font.pixelSize: Theme.smallFontSize
                                    elide: Text.ElideRight
                                }
                                Text {
                                    textFormat: Text.PlainText
                                    text: String(matchTaskRow.modelData.dueDate || "")
                                    color: Theme.mutedText
                                    font.pixelSize: Theme.microFontSize
                                }
                            }
                        }
                    }
                }
            }

            Item {
                ListView {
                    id: invitationList
                    anchors.fill: parent
                    anchors.margins: Theme.spacingLG
                    model: root.effectiveInvitationsModel
                    spacing: Theme.spacingSM
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds
                    ScrollBar.vertical: ScrollBar {}

                    delegate: Rectangle {
                        id: invitationCard
                        required property var modelData
                        width: ListView.view.width
                        implicitHeight: invitationContent.implicitHeight + 24
                        radius: Theme.radiusLG
                        color: Theme.background
                        border.color: Theme.border

                        ColumnLayout {
                            id: invitationContent
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.margins: Theme.spacingMD
                            spacing: Theme.spacingSM

                            RowLayout {
                                Layout.fillWidth: true
                                Text {
                                    textFormat: Text.PlainText
                                    Layout.fillWidth: true
                                    text: invitationCard.modelData.summary
                                          || qsTr("Untitled invitation")
                                    color: Theme.text
                                    font.pixelSize: Theme.fontSize
                                    font.weight: Font.DemiBold
                                    wrapMode: Text.Wrap
                                }
                                StatusBadge {
                                    visible: invitationCard.modelData.seen !== true
                                    text: qsTr("New")
                                    tone: "info"
                                }
                            }
                            Text {
                                textFormat: Text.PlainText
                                Layout.fillWidth: true
                                text: root.invitationDescription(invitationCard.modelData)
                                color: Theme.mutedText
                                font.pixelSize: Theme.smallFontSize
                                wrapMode: Text.Wrap
                            }
                            RowLayout {
                                Layout.fillWidth: true
                                AppButton {
                                    text: qsTr("Decline")
                                    compact: true
                                    quiet: true
                                    enabled: root.invitationResponseSupported(
                                                 invitationCard.modelData)
                                    onClicked: root.requestInvitationResponse(
                                                   invitationCard.modelData, "declined")
                                }
                                AppButton {
                                    text: qsTr("Maybe")
                                    compact: true
                                    enabled: root.invitationResponseSupported(
                                                 invitationCard.modelData)
                                    onClicked: root.requestInvitationResponse(
                                                   invitationCard.modelData, "tentative")
                                }
                                AppButton {
                                    text: qsTr("Accept")
                                    compact: true
                                    primary: true
                                    enabled: root.invitationResponseSupported(
                                                 invitationCard.modelData)
                                    onClicked: root.requestInvitationResponse(
                                                   invitationCard.modelData, "accepted")
                                }
                                Item { Layout.fillWidth: true }
                                AppButton {
                                    visible: invitationCard.modelData.seen !== true
                                    text: qsTr("Mark seen")
                                    compact: true
                                    quiet: true
                                    onClicked: root.invitationSeenRequested(
                                                   invitationCard.modelData.id)
                                }
                                AppButton {
                                    text: qsTr("Open")
                                    compact: true
                                    quiet: true
                                    onClicked: root.openInvitation(
                                                   invitationCard.modelData)
                                }
                            }
                            Text {
                                textFormat: Text.PlainText
                                visible: !root.invitationResponseSupported(
                                             invitationCard.modelData)
                                Layout.fillWidth: true
                                text: qsTr("RSVP is unavailable because this calendar is read-only or its server did not advertise scheduling support.")
                                color: Theme.mutedText
                                font.pixelSize: Theme.microFontSize
                                wrapMode: Text.Wrap
                            }
                        }
                    }

                    EmptyState {
                        visible: invitationList.count === 0
                        anchors.centerIn: parent
                        width: Math.min(300, parent.width - 24)
                        iconText: "◇"
                        title: qsTr("No invitations waiting")
                        description: qsTr("New invitations and changed meeting requests appear here.")
                    }
                }
            }

            Item {
                ListView {
                    id: reminderList
                    objectName: "reminderList"
                    anchors.fill: parent
                    anchors.margins: Theme.spacingLG
                    model: root.effectiveRemindersModel
                    spacing: Theme.spacingSM
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds
                    ScrollBar.vertical: ScrollBar {}

                    delegate: Rectangle {
                        id: reminderCard
                        required property var modelData
                        readonly property bool isTask: String(modelData.kind || "event") === "task"
                        readonly property var eventInfo: modelData.event || ({})
                        readonly property var taskInfo: modelData.task || ({})
                        readonly property string joinUrl: isTask ? "" : String(
                            eventInfo.conferenceUrl || eventInfo.url || "")
                        width: ListView.view.width
                        implicitHeight: remContent.implicitHeight + 24
                        radius: Theme.radiusLG
                        color: Theme.background
                        border.color: Theme.border

                        ColumnLayout {
                            id: remContent
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.margins: Theme.spacingMD
                            spacing: Theme.spacingSM

                            RowLayout {
                                Layout.fillWidth: true
                                Text {
                                    textFormat: Text.PlainText
                                    Layout.fillWidth: true
                                    text: reminderCard.isTask
                                          ? String(reminderCard.taskInfo.title || qsTr("Task"))
                                          : String(reminderCard.eventInfo.summary
                                                   || qsTr("Untitled event"))
                                    color: Theme.text
                                    font.pixelSize: Theme.fontSize
                                    font.weight: Font.DemiBold
                                    wrapMode: Text.Wrap
                                }
                                StatusBadge {
                                    text: reminderCard.modelData.state === "snoozed"
                                          ? qsTr("Snoozed")
                                          : reminderCard.isTask ? qsTr("Task") : qsTr("Event")
                                    tone: reminderCard.modelData.state === "snoozed"
                                          ? "warning" : "info"
                                }
                            }
                            Text {
                                textFormat: Text.PlainText
                                Layout.fillWidth: true
                                text: {
                                    const raw = String(reminderCard.modelData.snoozedUntil
                                                       || reminderCard.modelData.fireAt || "")
                                    const parsed = new Date(raw)
                                    return isNaN(parsed.getTime())
                                            ? raw
                                            : Theme.dateTimeLabel(parsed, root.timeFormat)
                                }
                                color: Theme.mutedText
                                font.pixelSize: Theme.smallFontSize
                            }
                            RowLayout {
                                Layout.fillWidth: true
                                spacing: Theme.spacingXS
                                AppButton {
                                    text: qsTr("Open")
                                    compact: true
                                    quiet: true
                                    onClicked: {
                                        if (reminderCard.isTask)
                                            root.taskActivated(reminderCard.taskInfo)
                                        else
                                            root.eventActivated(reminderCard.eventInfo)
                                    }
                                }
                                AppButton {
                                    visible: reminderCard.joinUrl.length > 0
                                    text: qsTr("Join")
                                    compact: true
                                    primary: true
                                    onClicked: root.joinRequested(reminderCard.joinUrl)
                                }
                                AppButton {
                                    text: qsTr("5m")
                                    compact: true
                                    quiet: true
                                    toolTipText: qsTr("Snooze 5 minutes")
                                    onClicked: root.reminderSnoozeRequested(
                                        reminderCard.modelData.id, 5,
                                        String(reminderCard.modelData.kind || "event"))
                                }
                                AppButton {
                                    text: qsTr("15m")
                                    compact: true
                                    quiet: true
                                    toolTipText: qsTr("Snooze 15 minutes")
                                    onClicked: root.reminderSnoozeRequested(
                                        reminderCard.modelData.id, 15,
                                        String(reminderCard.modelData.kind || "event"))
                                }
                                AppButton {
                                    text: qsTr("1h")
                                    compact: true
                                    quiet: true
                                    toolTipText: qsTr("Snooze 1 hour")
                                    onClicked: root.reminderSnoozeRequested(
                                        reminderCard.modelData.id, 60,
                                        String(reminderCard.modelData.kind || "event"))
                                }
                                Item { Layout.fillWidth: true }
                                AppButton {
                                    text: qsTr("Dismiss")
                                    compact: true
                                    quiet: true
                                    destructive: true
                                    onClicked: root.reminderDismissRequested(
                                        reminderCard.modelData.id,
                                        String(reminderCard.modelData.kind || "event"))
                                }
                            }
                        }
                    }

                    EmptyState {
                        visible: reminderList.count === 0
                        anchors.centerIn: parent
                        width: Math.min(300, parent.width - 24)
                        iconText: "○"
                        title: qsTr("No active reminders")
                        description: qsTr("Upcoming and snoozed event and task reminders appear here.")
                    }
                }
            }

            Item {
                ListView {
                    id: conflictList
                    anchors.fill: parent
                    anchors.margins: Theme.spacingLG
                    model: root.effectiveConflictsModel
                    spacing: Theme.spacingSM
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds
                    ScrollBar.vertical: ScrollBar {}

                    delegate: Rectangle {
                        id: conflictCard
                        required property var modelData
                        width: ListView.view.width
                        implicitHeight: conflictContent.implicitHeight + 24
                        radius: Theme.radiusLG
                        color: Theme.alpha(Theme.danger, 0.075)
                        border.color: Theme.alpha(Theme.danger, 0.28)

                        ColumnLayout {
                            id: conflictContent
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.margins: Theme.spacingMD
                            spacing: Theme.spacingSM

                            RowLayout {
                                Layout.fillWidth: true
                                Text {
                                    textFormat: Text.PlainText
                                    Layout.fillWidth: true
                                    text: conflictCard.modelData.summary
                                          || conflictCard.modelData.eventSummary
                                          || qsTr("Calendar conflict")
                                    color: Theme.text
                                    font.pixelSize: Theme.fontSize
                                    font.weight: Font.DemiBold
                                    wrapMode: Text.Wrap
                                }
                                StatusBadge { text: qsTr("Needs review"); tone: "danger" }
                            }
                            Text {
                                textFormat: Text.PlainText
                                Layout.fillWidth: true
                                text: conflictCard.modelData.message
                                      || qsTr("This event changed both locally and remotely. Choose which version to keep.")
                                color: Theme.mutedText
                                font.pixelSize: Theme.smallFontSize
                                wrapMode: Text.Wrap
                            }
                            RowLayout {
                                Layout.fillWidth: true
                                AppButton {
                                    text: qsTr("Keep remote")
                                    compact: true
                                    onClicked: root.conflictResolutionRequested(
                                                   conflictCard.modelData.id,
                                                   "keep_remote", {})
                                }
                                AppButton {
                                    text: qsTr("Keep mine")
                                    compact: true
                                    onClicked: root.conflictResolutionRequested(
                                                   conflictCard.modelData.id,
                                                   "keep_local", {})
                                }
                                AppButton {
                                    text: qsTr("Review merge")
                                    compact: true
                                    primary: true
                                    onClicked: root.conflictMergeRequested(
                                                   conflictCard.modelData)
                                }
                            }
                        }
                    }

                    EmptyState {
                        visible: conflictList.count === 0
                        anchors.centerIn: parent
                        width: Math.min(300, parent.width - 24)
                        iconText: "✓"
                        title: qsTr("No conflicts")
                        description: qsTr("When local and remote edits collide, both versions stay safe here.")
                    }
                }
            }

            Item {
                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: Theme.spacingLG
                    spacing: Theme.spacingMD

                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: syncSummary.implicitHeight + 24
                        radius: Theme.radiusLG
                        color: Theme.background
                        border.color: Theme.border
                        RowLayout {
                            id: syncSummary
                            anchors.fill: parent
                            anchors.margins: Theme.spacingMD
                            StatusBadge {
                                dotOnly: true
                                text: root.connected ? qsTr("Connected") : qsTr("Offline")
                                tone: root.connected ? (root.syncing ? "info" : "success")
                                                     : "danger"
                            }
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 1
                                Text {
                                    textFormat: Text.PlainText
                                    text: root.syncing ? qsTr("Synchronizing")
                                                       : root.connected ? qsTr("Calendar service connected")
                                                                        : qsTr("Working offline")
                                    color: Theme.text
                                    font.pixelSize: Theme.fontSize
                                    font.weight: Font.DemiBold
                                }
                                Text {
                                    textFormat: Text.PlainText
                                    Layout.fillWidth: true
                                    text: root.statusText
                                    color: Theme.mutedText
                                    font.pixelSize: Theme.smallFontSize
                                    elide: Text.ElideRight
                                }
                            }
                            AppButton {
                                text: qsTr("Sync now")
                                compact: true
                                enabled: root.connected && !root.syncing
                                onClicked: root.syncRequested()
                            }
                        }
                    }

                    SectionLabel { text: qsTr("PENDING & FAILED OPERATIONS") }
                    ListView {
                        id: operationList
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        model: root.effectiveOperationsModel
                        spacing: Theme.spacingSM
                        clip: true
                        boundsBehavior: Flickable.StopAtBounds
                        ScrollBar.vertical: ScrollBar {}

                        delegate: Rectangle {
                            id: operationCard
                            required property var modelData
                            width: ListView.view.width
                            implicitHeight: operationRow.implicitHeight + 20
                            radius: Theme.radiusMD
                            color: Theme.background
                            border.color: Theme.border

                            RowLayout {
                                id: operationRow
                                anchors.fill: parent
                                anchors.margins: Theme.spacingSM
                                spacing: Theme.spacingSM
                                StatusBadge {
                                    dotOnly: true
                                    text: StatusLabels.operationStateLabel(
                                              operationCard.modelData.state)
                                    tone: operationCard.modelData.state === "blocked"
                                          ? "danger"
                                          : operationCard.modelData.state === "retry_wait"
                                            ? "warning" : "info"
                                }
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 1
                                    Text {
                                        textFormat: Text.PlainText
                                        Layout.fillWidth: true
                                        text: root.operationTitle(operationCard.modelData)
                                        color: Theme.text
                                        font.pixelSize: Theme.smallFontSize
                                        font.weight: Font.DemiBold
                                        elide: Text.ElideRight
                                    }
                                    Text {
                                        textFormat: Text.PlainText
                                        Layout.fillWidth: true
                                        objectName: "operationStateText-" + String(operationCard.modelData.id)
                                        text: operationCard.modelData.errorMessage
                                              || StatusLabels.operationStateLabel(
                                                  operationCard.modelData.state)
                                        color: Theme.mutedText
                                        font.pixelSize: Theme.microFontSize
                                        elide: Text.ElideRight
                                    }
                                }
                                AppButton {
                                    visible: operationCard.modelData.state === "blocked"
                                             || operationCard.modelData.state === "retry_wait"
                                    text: qsTr("Retry")
                                    compact: true
                                    onClicked: root.operationRetryRequested(
                                                   operationCard.modelData.id)
                                }
                                AppButton {
                                    text: qsTr("Discard")
                                    compact: true
                                    quiet: true
                                    destructive: true
                                    onClicked: root.operationDiscardRequested(
                                                   operationCard.modelData.id)
                                }
                            }
                        }

                        EmptyState {
                            visible: operationList.count === 0
                            anchors.centerIn: parent
                            width: Math.min(300, parent.width - 24)
                            iconText: "✓"
                            title: qsTr("Everything is sent")
                            description: qsTr("Pending writes, retries, and blocked changes appear here.")
                        }
                    }
                }
            }
        }
    }

    Dialog {
        id: recurringInvitationDialog
        anchors.centerIn: Overlay.overlay
        width: Math.min(450, Overlay.overlay ? Overlay.overlay.width - 48 : 450)
        modal: true
        title: qsTr("Respond to recurring invitation?")
        standardButtons: Dialog.Cancel
        closePolicy: Popup.CloseOnEscape
        onOpened: invitationScopeBox.currentIndex = 0

        contentItem: ColumnLayout {
            spacing: Theme.spacingMD
            Text {
                textFormat: Text.PlainText
                Layout.fillWidth: true
                text: qsTr("Choose which part of the recurring invitation receives this response.")
                color: Theme.text
                font.pixelSize: Theme.smallFontSize
                wrapMode: Text.Wrap
            }
            AppComboBox {
                id: invitationScopeBox
                objectName: "invitationRecurrenceScope"
                Layout.fillWidth: true
                model: root.invitationScopeChoices()
                textRole: "text"
                valueRole: "value"
                Accessible.name: qsTr("Invitation recurrence scope")
            }
            Text {
                objectName: "invitationFutureScopeMessage"
                textFormat: Text.PlainText
                Layout.fillWidth: true
                visible: root.futureInvitationResponseUnavailable()
                text: qsTr("Reply to this occurrence or the entire series. This server has not proven support for replies to this and future occurrences.")
                color: Theme.mutedText
                font.pixelSize: Theme.smallFontSize
                wrapMode: Text.Wrap
            }
            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                AppButton {
                    objectName: "confirmInvitationResponse"
                    text: qsTr("Send response")
                    primary: true
                    enabled: Boolean(invitationScopeBox.currentValue)
                    onClicked: root.completeInvitationResponse(
                                   invitationScopeBox.currentValue)
                }
            }
        }
    }

    function invitationDescription(value) {
        const start = new Date(value.displayStartLocal || value.startUtc)
        const when = value.allDay ? value.startDate
                                  : Theme.shortDate(start) + " · "
                                    + Theme.formatTime(start, timeFormat)
        const organizer = value.organizer && (value.organizer.displayName
                                              || value.organizer.email)
        return when + (organizer ? "\n" + qsTr("From %1").arg(organizer) : "")
    }

    function calendarForId(calendarId) {
        for (let index = 0; index < calendars.length; ++index) {
            if (String(calendars[index].id) === String(calendarId))
                return calendars[index]
        }
        return ({})
    }

    function providerForCalendar(calendarId) {
        const calendar = calendarForId(calendarId)
        for (let index = 0; index < accounts.length; ++index) {
            if (String(accounts[index].id) === String(calendar.accountId || ""))
                return String(accounts[index].provider || "")
        }
        return ""
    }

    function invitationResponseSupported(value) {
        const calendar = calendarForId(value.calendarId)
        if (!calendar.id || calendar.readOnly === true)
            return false
        const capabilities = calendar.capabilities || ({})
        const provider = String(capabilities.provider
                                || providerForCalendar(value.calendarId))
        if (provider === "caldav")
            return capabilities.serverScheduling === true
                   && capabilities.attendeeWrites === true
        return provider === "google" || capabilities.attendeeWrites === true
    }

    function futureInvitationResponseUnavailable() {
        const calendar = calendarForId(pendingInvitation.calendarId)
        const capabilities = calendar.capabilities || ({})
        const provider = String(capabilities.provider
                                || providerForCalendar(pendingInvitation.calendarId))
        return provider === "caldav" && capabilities.rsvpThisAndFuture !== true
    }

    function invitationScopeChoices() {
        const choices = [{"text": qsTr("Choose recurrence scope…"), "value": ""}]
        if (String(pendingInvitation.recurrenceId || "").length > 0)
            choices.push({"text": qsTr("This occurrence"), "value": "occurrence"})
        choices.push({"text": qsTr("Entire series"), "value": "series"})
        return choices
    }

    function requestInvitationResponse(value, response) {
        if (!invitationResponseSupported(value))
            return
        if (value.seen !== true)
            invitationSeenRequested(String(value.id || ""))
        if (value.recurrenceRule || value.recurrenceId) {
            pendingInvitation = value
            pendingInvitationResponse = response
            recurringInvitationDialog.open()
            return
        }
        invitationResponseRequested(String(value.id || ""),
                                    String(value.recurrenceId || ""),
                                    Number(value.localRevision), response, "series")
    }

    function completeInvitationResponse(scope) {
        if (!scope || !invitationScopeChoices().some(function(choice) {
            return choice.value === scope
        }))
            return
        const value = pendingInvitation
        const response = pendingInvitationResponse
        pendingInvitation = ({})
        pendingInvitationResponse = ""
        recurringInvitationDialog.close()
        invitationResponseRequested(String(value.id || ""),
                                    String(value.recurrenceId || ""),
                                    Number(value.localRevision), response,
                                    String(scope))
    }

    function openInvitation(value) {
        if (value.seen !== true)
            invitationSeenRequested(String(value.id || ""))
        eventActivated(value)
    }

    function calendarFilterModel() {
        const values = [{"id": "", "name": qsTr("All calendars")}]
        for (let index = 0; index < calendars.length; ++index)
            values.push(calendars[index])
        return values
    }

    function accountFilterModel() {
        const values = [{"id": "", "name": qsTr("All accounts")}]
        for (let index = 0; index < accounts.length; ++index) {
            values.push({"id": accounts[index].id,
                         "name": accounts[index].displayName
                                 || accounts[index].principal
                                 || accounts[index].provider || qsTr("Account")})
        }
        return values
    }

    function modelCount(value) {
        if (!value)
            return 0
        if (typeof value.count === "number")
            return value.count
        return typeof value.length === "number" ? value.length : 0
    }

    function searchFilters() {
        const result = {}
        if (searchCalendarFilter.currentValue)
            result.calendarIds = [String(searchCalendarFilter.currentValue)]
        if (searchAccountFilter.currentValue)
            result.accountId = String(searchAccountFilter.currentValue)
        if (searchInvitationFilter.currentValue)
            result.invitationState = String(searchInvitationFilter.currentValue)
        if (searchGuestFilter.text.trim().length > 0)
            result.attendee = searchGuestFilter.text.trim()
        const when = searchWhenFilter.currentValue
        if (when === "upcoming") {
            result.start = new Date().toISOString()
        } else if (when === "past") {
            result.end = new Date().toISOString()
        } else if (when === "range") {
            const start = new Date(searchStartDate.text.trim() + "T00:00:00")
            if (searchStartDate.text.trim() && !isNaN(start.getTime()))
                result.start = start.toISOString()
            const end = new Date(searchEndDate.text.trim() + "T00:00:00")
            if (searchEndDate.text.trim() && !isNaN(end.getTime())) {
                end.setDate(end.getDate() + 1)
                result.end = end.toISOString()
            }
        }
        return result
    }

    function submitSearch() {
        searchRequested(searchField.text.trim(), searchFilters())
    }

    function operationTitle(value) {
        const operation = String(value.operation || "change")
        return operation.charAt(0).toUpperCase() + operation.slice(1)
                + (value.eventSummary ? " · " + value.eventSummary : "")
    }
}
