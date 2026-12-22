pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import OmaCalendar
import "../ReminderDefaults.js" as ReminderDefaults

Drawer {
    id: root

    property var accounts: []
    property var calendars: []
    property var calendarSets: []
    property var taskLists: []
    property var icsSubscriptions: ({})
    property var accountsModel: null
    property var calendarsModel: null
    property var calendarSetsModel: null
    readonly property var effectiveAccountsModel: accountsModel || accounts
    readonly property var effectiveCalendarsModel: calendarsModel || calendars
    readonly property var effectiveCalendarSetsModel: calendarSetsModel
                                                       || calendarSets
    property bool connected: false
    property bool busy: false
    property string statusText: ""
    property string lastError: ""
    property var preferences: ({})
    property string systemTimeZoneId: "UTC"
    property var availableTimeZoneIds: ["UTC"]
    property bool bundledGoogleOAuthAvailable: false
    property bool googleOAuthConfigured: false
    // App.googleSignInState: "", "waiting", "connected", "cancelled",
    // "timed_out" or "failed".
    property string googleSignInState: ""
    readonly property var timeZoneOptions: buildTimeZoneOptions()
    readonly property var defaultCalendarOptions: buildDefaultCalendarOptions()

    // Inline add-account feedback. The global banner is easy to miss while the
    // drawer covers it, so each form reports its own outcome.
    property string submissionForm: ""
    property string submissionMessage: ""
    property string submissionTone: "info"
    property bool submissionPending: false
    property int submissionAccountCount: 0
    // Set between confirming a calendar deletion and the model catching up.
    property string deletingCalendarId: ""
    // Where the last "Back up now" saved the database.
    property string lastBackupPath: ""

    // Dialogs the tab components open.
    readonly property var credentialDialogRef: credentialDialog
    readonly property var removeConfirmRef: removeConfirm
    readonly property var calendarSetDialogRef: calendarSetDialog
    readonly property var localCalendarDialogRef: localCalendarDialog
    readonly property var localCalendarRemoveConfirmRef: localCalendarRemoveConfirm
    readonly property var renameCalendarDialogRef: renameCalendarDialog
    readonly property var taskListDialogRef: taskListDialog
    readonly property var taskListRemoveConfirmRef: taskListRemoveConfirm
    readonly property var icsEditDialogRef: icsEditDialog

    signal connectGoogleRequested(string displayName)
    signal connectGoogleClientRequested(string clientId, string displayName)
    signal connectGoogleCredentialsRequested(string displayName)
    signal addCalDavRequested(string endpoint, string username,
                              string password, string displayName)
    signal addLocalCalendarRequested(string name, string color, bool muteAlerts)
    signal renameLocalCalendarRequested(string calendarId, string name)
    signal removeCalendarRequested(string calendarId)
    signal addIcsSubscriptionRequested(string url, string username,
                                       string password, string displayName,
                                       int refreshSeconds)
    signal updateIcsSubscriptionRequested(var config)
    signal loadIcsSubscriptionsRequested()
    signal upsertLocalTaskListRequested(var list)
    signal removeLocalTaskListRequested(string listId)
    signal setTaskListEnabledRequested(string listId, bool enabled)
    signal removeAccountRequested(string accountId, bool removeCachedData)
    signal reauthorizeAccountRequested(string accountId)
    signal updateAccountCredentialsRequested(string accountId, string username,
                                             string password)
    signal syncAccountRequested(string accountId)
    signal cancelGoogleSignInRequested()
    signal dismissErrorRequested()
    signal calendarPreferenceChanged(string calendarId, string key, var value)
    signal preferenceChanged(string key, var value)
    signal diagnosticsRequested()
    signal backupRequested()
    signal importIcsRequested()
    signal exportIcsRequested()
    // Asks the accounts tab to show the ICS form with this URL filled in.
    signal icsSubscriptionPrefillRequested(string url)
    signal upsertCalendarSetRequested(var calendarSet)
    signal removeCalendarSetRequested(string calendarSetId)

    function openAccounts() {
        settingsTabs.currentIndex = 0
        open()
    }

    onOpened: loadIcsSubscriptionsRequested()

    // Opens the ICS subscription form prefilled with a link from outside the
    // app. Nothing is subscribed until the person presses the form's button.
    function openIcsSubscription(url) {
        openAccounts()
        icsSubscriptionPrefillRequested(String(url || ""))
    }

    function beginSubmission(formId) {
        submissionForm = String(formId)
        submissionMessage = ""
        submissionTone = "info"
        submissionPending = true
        submissionAccountCount = accounts.length
        // Google waits for the browser for as long as the person needs; it
        // ends with sign-in, Cancel or the service's own timeout.
        if (submissionForm === "google")
            submissionTimer.stop()
        else
            submissionTimer.restart()
    }

    // Errors and notes stay until dismissed or the form is sent again;
    // success clears itself.
    function finishSubmission(succeeded, message, tone) {
        if (submissionForm.length === 0)
            return
        submissionPending = false
        submissionTone = tone !== undefined ? String(tone)
                                             : succeeded ? "success" : "danger"
        submissionMessage = String(message || "")
        if (succeeded)
            submissionTimer.restart()
        else
            submissionTimer.stop()
    }

    function clearSubmission() {
        submissionTimer.stop()
        submissionForm = ""
        submissionMessage = ""
        submissionPending = false
        submissionTone = "info"
    }

    function dismissSubmission() {
        if (submissionTone === "danger")
            dismissErrorRequested()
        clearSubmission()
    }

    function submissionStatusText() {
        if (!submissionPending)
            return submissionMessage
        if (submissionForm === "google" && googleSignInState === "waiting")
            return qsTr("Waiting for browser… Finish signing in to Google in the browser window that opened.")
        return busy && statusText.length > 0 ? statusText : qsTr("Connecting…")
    }

    function submissionToneColor() {
        if (submissionTone === "danger")
            return Theme.danger
        if (submissionTone === "success")
            return Theme.success
        return Theme.mutedText
    }

    onAccountsChanged: {
        // A Google account appears as soon as sign-in starts; it is done
        // when googleSignInState says so.
        if (submissionPending && submissionForm !== "google"
                && accounts.length > submissionAccountCount) {
            finishSubmission(true,
                             qsTr("Connected. Calendars are syncing in the background."))
        }
    }

    onLastErrorChanged: {
        if (submissionPending && lastError.length > 0)
            finishSubmission(false, lastError)
    }

    onGoogleSignInStateChanged: {
        if (submissionForm !== "google" || !submissionPending)
            return
        if (googleSignInState === "connected")
            finishSubmission(true, qsTr("Signed in. Calendars are syncing in the background."))
        else if (googleSignInState === "timed_out")
            finishSubmission(false, qsTr("Google sign-in timed out before it was finished in the browser. Try again."))
        else if (googleSignInState === "cancelled")
            finishSubmission(false, qsTr("Google sign-in cancelled."), "info")
    }

    onCalendarsChanged: deletingCalendarId = ""

    Timer {
        id: submissionTimer
        objectName: "submissionTimer"
        // Long window while the provider round-trip is in flight, short window
        // once the form has reported success.
        interval: root.submissionPending ? 45000 : 6000
        onTriggered: {
            if (root.submissionPending)
                root.finishSubmission(false, qsTr("This is taking longer than usual. The account keeps connecting in the background; see Activity for progress."),
                                      "info")
            else
                root.clearSubmission()
        }
    }

    Timer {
        id: deletingGuard
        interval: 8000
        running: root.deletingCalendarId.length > 0
        onTriggered: root.deletingCalendarId = ""
    }

    function buildTimeZoneOptions() {
        const result = [{"text": qsTr("System default — %1").arg(systemTimeZoneId),
                         "value": ""}]
        for (let index = 0; index < availableTimeZoneIds.length; ++index) {
            const id = String(availableTimeZoneIds[index])
            if (id.length > 0)
                result.push({"text": id, "value": id})
        }
        return result
    }

    readonly property var secondaryTimeZoneOptions:
        [{"text": qsTr("No second time zone"), "value": ""}].concat(timeZoneOptions.slice(1))

    function secondaryTimeZoneIndex() {
        const selected = String(preferences.secondaryTimeZone || "")
        for (let index = 0; index < secondaryTimeZoneOptions.length; ++index) {
            if (String(secondaryTimeZoneOptions[index].value) === selected)
                return index
        }
        return 0
    }

    // Makes the second zone the display zone and the display zone (or the
    // system zone it follows) the second one.
    function swapTimeZones() {
        const secondary = String(preferences.secondaryTimeZone || "")
        if (secondary.length === 0)
            return
        const display = String(preferences.displayTimeZone || systemTimeZoneId)
        preferenceChanged("displayTimeZone", secondary)
        preferenceChanged("secondaryTimeZone", display)
    }

    function displayTimeZoneIndex() {
        const selected = String(preferences.displayTimeZone || "")
        for (let index = 0; index < timeZoneOptions.length; ++index) {
            if (String(timeZoneOptions[index].value) === selected)
                return index
        }
        return 0
    }

    function buildDefaultCalendarOptions() {
        const result = []
        for (let index = 0; index < calendars.length; ++index) {
            const calendar = calendars[index]
            if (calendar && calendar.enabled !== false
                    && calendar.readOnly !== true) {
                result.push({"text": String(calendar.name || qsTr("Calendar")),
                             "value": String(calendar.id || "")})
            }
        }
        return result
    }

    function reminderChoiceText(minutes) {
        if (minutes === ReminderDefaults.kNone)
            return qsTr("no reminder")
        if (minutes === 0)
            return qsTr("at start time")
        if (minutes % 1440 === 0)
            return qsTr("%n day(s) before", "", minutes / 1440)
        if (minutes % 60 === 0)
            return qsTr("%n hour(s) before", "", minutes / 60)
        return qsTr("%n minute(s) before", "", minutes)
    }

    // "Prefix: choice", or "Choice" capitalized when there is no prefix.
    function optionText(prefix, choice) {
        return prefix ? prefix + choice : choice.charAt(0).toUpperCase() + choice.slice(1)
    }

    // Combo box options for a default reminder: "None", the editor's
    // offsets, and the stored value when it is none of those. A non-empty
    // inheritText adds a first "use the app default" option, value "default".
    function reminderOptions(prefix, storedValue, inheritText) {
        const result = []
        if (inheritText)
            result.push({"text": prefix + inheritText, "value": "default"})
        result.push({"text": optionText(prefix, reminderChoiceText(ReminderDefaults.kNone)),
                     "value": "none"})
        const choices = ReminderDefaults.kChoices.slice()
        const stored = ReminderDefaults.normalize(storedValue, ReminderDefaults.kNone)
        if (stored !== ReminderDefaults.kNone && choices.indexOf(stored) < 0) {
            choices.push(stored)
            choices.sort(function(left, right) { return left - right })
        }
        for (const minutes of choices)
            result.push({"text": optionText(prefix, reminderChoiceText(minutes)), "value": minutes})
        return result
    }

    function reminderOptionIndex(options, storedValue, fallback) {
        const wanted = storedValue === undefined || storedValue === null
                ? fallback : storedValue === "none" || storedValue === "default"
                  ? storedValue : ReminderDefaults.normalize(storedValue, fallback)
        for (let index = 0; index < options.length; ++index) {
            const value = options[index].value
            if (value === wanted || (wanted === ReminderDefaults.kNone && value === "none"))
                return index
        }
        return 0
    }

    // Sets or, with "default", clears a calendar's own default reminder.
    function setCalendarDefaultReminder(calendarId, value) {
        preferenceChanged("calendarDefaultReminders",
                          ReminderDefaults.withOverride(
                              preferences.calendarDefaultReminders, String(calendarId),
                              value === "default" ? null : value))
    }

    function defaultCalendarIndex() {
        const selected = String(preferences.defaultCalendarId || "")
        for (let index = 0; index < defaultCalendarOptions.length; ++index) {
            if (String(defaultCalendarOptions[index].value) === selected)
                return index
        }
        return defaultCalendarOptions.length > 0 ? 0 : -1
    }

    function reorderCalendar(sourceId, targetId, placeAfter) {
        sourceId = String(sourceId || "")
        targetId = String(targetId || "")
        if (!sourceId || !targetId || sourceId === targetId)
            return

        const ordered = calendars.slice().sort(function(left, right) {
            return Number(left.position || 0) - Number(right.position || 0)
        })
        let sourceIndex = -1
        for (let index = 0; index < ordered.length; ++index) {
            if (String(ordered[index].id) === sourceId) {
                sourceIndex = index
                break
            }
        }
        if (sourceIndex < 0)
            return

        const moved = ordered.splice(sourceIndex, 1)[0]
        let targetIndex = -1
        for (let index = 0; index < ordered.length; ++index) {
            if (String(ordered[index].id) === targetId) {
                targetIndex = index
                break
            }
        }
        if (targetIndex < 0)
            return
        ordered.splice(targetIndex + (placeAfter ? 1 : 0), 0, moved)
        commitCalendarOrder(ordered)
    }

    function orderedCalendarList() {
        return calendars.slice().sort(function(left, right) {
            return Number(left.position || 0) - Number(right.position || 0)
        })
    }

    function commitCalendarOrder(ordered) {
        for (let index = 0; index < ordered.length; ++index) {
            if (Number(ordered[index].position || 0) !== index)
                calendarPreferenceChanged(String(ordered[index].id),
                                          "position", index)
        }
    }

    // Keyboard equivalent of the drag handle; commits through the same
    // position-update path the drop handler uses.
    function moveCalendarByOffset(calendarId, direction) {
        const id = String(calendarId || "")
        if (id.length === 0)
            return
        const ordered = orderedCalendarList()
        let sourceIndex = -1
        for (let index = 0; index < ordered.length; ++index) {
            if (String(ordered[index].id) === id) {
                sourceIndex = index
                break
            }
        }
        const targetIndex = sourceIndex + direction
        if (sourceIndex < 0 || targetIndex < 0 || targetIndex >= ordered.length)
            return
        const moved = ordered[sourceIndex]
        ordered[sourceIndex] = ordered[targetIndex]
        ordered[targetIndex] = moved
        commitCalendarOrder(ordered)
    }

    function calendarOrderIndex(calendarId) {
        const ordered = orderedCalendarList()
        for (let index = 0; index < ordered.length; ++index) {
            if (String(ordered[index].id) === String(calendarId))
                return index
        }
        return -1
    }

    edge: Qt.RightEdge
    // Keep the 560px cap on wide windows, but on a narrow window take the room
    // the forms need while leaving a strip of the calendar visible behind.
    width: Overlay.overlay
           ? Math.min(560, Math.max(Overlay.overlay.width * 0.52,
                                    Overlay.overlay.width - 220))
           : 560
    height: Overlay.overlay ? Overlay.overlay.height : 760
    modal: true

    enter: Transition {
        NumberAnimation {
            property: "position"
            to: 1.0
            duration: 180
            easing.type: Easing.OutCubic
        }
        NumberAnimation { property: "opacity"; from: 0.0; to: 1.0; duration: 180 }
    }
    exit: Transition {
        NumberAnimation {
            property: "position"
            to: 0.0
            duration: 150
            easing.type: Easing.InCubic
        }
        NumberAnimation { property: "opacity"; from: 1.0; to: 0.0; duration: 150 }
    }

    background: Rectangle {
        color: Theme.surface
        border.color: Theme.border
    }

    contentItem: ColumnLayout {
        spacing: 0

        RowLayout {
            Layout.fillWidth: true
            Layout.margins: 20
            spacing: Theme.spacingSM
            AppCloseButton {
                toolTipText: qsTr("Close settings")
                onClicked: root.close()
            }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 1
                Text {
                    textFormat: Text.PlainText
                    text: qsTr("Accounts & settings")
                    color: Theme.text
                    font.pixelSize: Theme.titleFontSize
                    font.weight: Font.Bold
                }
                Text {
                    textFormat: Text.PlainText
                    text: qsTr("Credentials stay in your desktop keyring.")
                    color: Theme.mutedText
                    font.pixelSize: Theme.smallFontSize
                }
            }
        }

        TabBar {
            id: settingsTabs
            Layout.fillWidth: true
            background: Rectangle { color: Theme.darkBackground }
            AppTabButton { text: qsTr("Accounts") }
            AppTabButton { text: qsTr("Calendars") }
            AppTabButton { text: qsTr("Preferences") }
        }

        StackLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            currentIndex: settingsTabs.currentIndex

            SettingsAccountsTab {
                drawer: root
            }

            SettingsCalendarsTab {
                drawer: root
            }

            SettingsPreferencesTab {
                drawer: root
            }
        }
    }

    Dialog {
        id: localCalendarRemoveConfirm
        objectName: "deleteLocalCalendarConfirm"
        property var calendarData: ({})
        anchors.centerIn: Overlay.overlay
        width: Math.min(430, Overlay.overlay ? Overlay.overlay.width - 48 : 430)
        modal: true
        title: qsTr("Delete calendar?")
        standardButtons: Dialog.Cancel | Dialog.Ok
        function openFor(value) {
            calendarData = value || ({})
            open()
        }
        onAccepted: root.removeCalendarRequested(
                        String(calendarData.id || ""))
        contentItem: Text {
            textFormat: Text.PlainText
            width: 380
            text: {
                const value = localCalendarRemoveConfirm.calendarData
                const provider = String((value.capabilities || {}).provider
                                        || root.accountProvider(value.accountId))
                const name = value.name || qsTr("this calendar")
                return provider === "google"
                        ? qsTr("Permanently delete %1 from Google Calendar and all of its events? This cannot be undone.").arg(name)
                        : qsTr("Permanently delete %1 from this device and all of its events? This cannot be undone.").arg(name)
            }
            color: Theme.text
            wrapMode: Text.Wrap
        }
    }

    Dialog {
        id: calendarSetDialog
        objectName: "calendarSetDialog"
        property var setData: ({})
        property var selectedIds: []
        property string defaultCalendarId: ""
        anchors.centerIn: Overlay.overlay
        width: Math.min(460, Overlay.overlay ? Overlay.overlay.width - 48 : 460)
        modal: true
        title: setData.id ? qsTr("Edit calendar set") : qsTr("New calendar set")
        standardButtons: Dialog.Cancel

        function openNew() {
            setData = ({})
            setName.text = ""
            selectedIds = []
            defaultCalendarId = ""
            open()
        }

        function openExisting(value) {
            setData = value || ({})
            setName.text = setData.name || ""
            selectedIds = (setData.calendarIds || []).slice()
            defaultCalendarId = String(setData.defaultCalendarId || "")
            open()
        }

        function selectionIndex(calendarId) {
            return selectedIds.indexOf(String(calendarId))
        }

        function selectedCalendars() {
            const values = []
            for (let selectedIndex = 0; selectedIndex < selectedIds.length;
                 ++selectedIndex) {
                for (let calendarIndex = 0; calendarIndex < root.calendars.length;
                     ++calendarIndex) {
                    if (String(root.calendars[calendarIndex].id)
                            === String(selectedIds[selectedIndex])) {
                        values.push(root.calendars[calendarIndex])
                        break
                    }
                }
            }
            return values
        }

        function orderedCalendars() {
            const values = selectedCalendars()
            for (let calendarIndex = 0; calendarIndex < root.calendars.length;
                 ++calendarIndex) {
                const calendar = root.calendars[calendarIndex]
                if (selectedIds.indexOf(String(calendar.id)) < 0)
                    values.push(calendar)
            }
            return values
        }

        function toggleCalendar(calendarId, checked) {
            const id = String(calendarId)
            const values = selectedIds.slice()
            const index = values.indexOf(id)
            if (checked && index < 0) {
                values.push(id)
            } else if (!checked && index >= 0) {
                values.splice(index, 1)
            } else {
                return
            }
            selectedIds = values
            if (values.indexOf(defaultCalendarId) < 0)
                defaultCalendarId = values.length > 0 ? values[0] : ""
        }

        function moveCalendar(calendarId, direction) {
            const values = selectedIds.slice()
            const index = values.indexOf(String(calendarId))
            const target = index + direction
            if (index < 0 || target < 0 || target >= values.length)
                return
            const moved = values[index]
            values[index] = values[target]
            values[target] = moved
            selectedIds = values
        }

        contentItem: ColumnLayout {
            spacing: Theme.spacingSM
            AppTextField {
                id: setName
                Layout.fillWidth: true
                placeholderText: qsTr("Set name")
                accessibleName: qsTr("Calendar set name")
            }
            Text {
                textFormat: Text.PlainText
                Layout.fillWidth: true
                text: qsTr("Select calendars. Use the arrows to control their order.")
                color: Theme.mutedText
                font.pixelSize: Theme.smallFontSize
                wrapMode: Text.Wrap
            }
            ColumnLayout {
                Layout.fillWidth: true
                Repeater {
                    model: calendarSetDialog.orderedCalendars()
                    delegate: RowLayout {
                        id: membershipRow
                        objectName: "calendarSetMembership-" + String(modelData.id)
                        required property var modelData
                        Layout.fillWidth: true
                        readonly property int selectedIndex:
                            calendarSetDialog.selectionIndex(modelData.id)
                        AppCheckBox {
                            Layout.fillWidth: true
                            text: membershipRow.modelData.name || qsTr("Calendar")
                            checked: membershipRow.selectedIndex >= 0
                            onToggled: calendarSetDialog.toggleCalendar(
                                           membershipRow.modelData.id, checked)
                        }
                        AppButton {
                            objectName: "calendarSetMoveEarlier-" + String(
                                            membershipRow.modelData.id)
                            visible: membershipRow.selectedIndex >= 0
                            iconText: "↑"
                            compact: true
                            quiet: true
                            enabled: membershipRow.selectedIndex > 0
                            toolTipText: qsTr("Move earlier")
                            onClicked: calendarSetDialog.moveCalendar(
                                           membershipRow.modelData.id, -1)
                        }
                        AppButton {
                            objectName: "calendarSetMoveLater-" + String(
                                            membershipRow.modelData.id)
                            visible: membershipRow.selectedIndex >= 0
                            iconText: "↓"
                            compact: true
                            quiet: true
                            enabled: membershipRow.selectedIndex
                                     < calendarSetDialog.selectedIds.length - 1
                            toolTipText: qsTr("Move later")
                            onClicked: calendarSetDialog.moveCalendar(
                                           membershipRow.modelData.id, 1)
                        }
                    }
                }
            }
            AppComboBox {
                id: setDefaultCalendar
                Layout.fillWidth: true
                model: calendarSetDialog.selectedCalendars()
                textRole: "name"
                valueRole: "id"
                currentIndex: Math.max(0, calendarSetDialog.selectionIndex(
                                             calendarSetDialog.defaultCalendarId))
                enabled: model.length > 0
                Accessible.name: qsTr("Default writable calendar for this set")
                onActivated: calendarSetDialog.defaultCalendarId = currentValue
            }
            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                AppButton {
                    text: qsTr("Save set")
                    primary: true
                    enabled: setName.text.trim().length > 0
                             && calendarSetDialog.selectedIds.length > 0
                    onClicked: {
                        root.upsertCalendarSetRequested({
                            "id": String(calendarSetDialog.setData.id || ""),
                            "name": setName.text.trim(),
                            "calendarIds": calendarSetDialog.selectedIds,
                            "defaultCalendarId": calendarSetDialog.defaultCalendarId
                        })
                        calendarSetDialog.close()
                    }
                }
            }
        }
    }

    Dialog {
        id: credentialDialog
        property var accountData: ({})
        readonly property bool isIcs: accountData.provider === "ics"
        anchors.centerIn: Overlay.overlay
        width: Math.min(430, Overlay.overlay ? Overlay.overlay.width - 48 : 430)
        modal: true
        title: isIcs ? qsTr("Subscription credentials") : qsTr("CalDAV credentials")
        standardButtons: Dialog.Cancel

        function openFor(value) {
            accountData = value || ({})
            credentialUsername.text = String(accountData.principal || "")
            credentialPassword.text = ""
            open()
            credentialUsername.forceActiveFocus()
        }

        contentItem: ColumnLayout {
            spacing: Theme.spacingSM
            Text {
                textFormat: Text.PlainText
                Layout.fillWidth: true
                text: credentialDialog.isIcs
                      ? qsTr("Enter both fields to authenticate this feed, or leave both empty to use it without credentials.")
                      : qsTr("The saved server address is retained by the calendar service. Enter the replacement username and app password.")
                color: Theme.mutedText
                font.pixelSize: Theme.smallFontSize
                wrapMode: Text.Wrap
            }
            AppTextField {
                id: credentialUsername
                Layout.fillWidth: true
                placeholderText: credentialDialog.isIcs
                                 ? qsTr("Username (optional)") : qsTr("Username")
                accessibleName: qsTr("Account username")
            }
            AppTextField {
                id: credentialPassword
                Layout.fillWidth: true
                placeholderText: credentialDialog.isIcs
                                 ? qsTr("Password (optional)") : qsTr("Password or app password")
                accessibleName: qsTr("Account password")
                echoMode: TextInput.Password
            }
            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                AppButton {
                    text: qsTr("Save credentials")
                    primary: true
                    enabled: credentialDialog.isIcs
                             ? (credentialUsername.text.length === 0
                                && credentialPassword.text.length === 0)
                               || (credentialUsername.text.trim().length > 0
                                   && credentialPassword.text.length > 0)
                             : credentialUsername.text.trim().length > 0
                               && credentialPassword.text.length > 0
                    onClicked: {
                        root.updateAccountCredentialsRequested(
                                    String(credentialDialog.accountData.id || ""),
                                    credentialUsername.text.trim(),
                                    credentialPassword.text)
                        credentialPassword.text = ""
                        credentialDialog.close()
                    }
                }
            }
        }
    }

    Dialog {
        id: removeConfirm
        property var accountData: ({})
        anchors.centerIn: Overlay.overlay
        width: Math.min(430, Overlay.overlay ? Overlay.overlay.width - 48 : 430)
        modal: true
        title: qsTr("Remove account?")
        standardButtons: Dialog.Cancel | Dialog.Ok
        function openFor(value) {
            accountData = value
            keepCache.checked = true
            open()
        }
        onAccepted: root.removeAccountRequested(accountData.id, !keepCache.checked)
        contentItem: ColumnLayout {
            spacing: Theme.spacingSM
            Text {
                textFormat: Text.PlainText
                Layout.fillWidth: true
                text: qsTr("Disconnect %1?").arg(removeConfirm.accountData.displayName
                                                 || removeConfirm.accountData.principal
                                                 || qsTr("this account"))
                color: Theme.text
                wrapMode: Text.Wrap
            }
            AppCheckBox {
                id: keepCache
                text: qsTr("Keep downloaded calendar data")
                checked: true
            }
        }
    }

    Dialog {
        id: localCalendarDialog
        anchors.centerIn: Overlay.overlay
        width: Math.min(430, Overlay.overlay ? Overlay.overlay.width - 48 : 430)
        modal: true
        title: qsTr("New local calendar")
        standardButtons: Dialog.Cancel | Dialog.Save
        onAccepted: root.addLocalCalendarRequested(
                        localCalendarName.text.trim(),
                        String(localCalendarColor.selectedColor),
                        localCalendarMuteAlerts.checked)
        contentItem: ColumnLayout {
            spacing: Theme.spacingSM
            AppTextField {
                id: localCalendarName
                Layout.fillWidth: true
                placeholderText: qsTr("Calendar name")
            }
            AppColorPicker {
                id: localCalendarColor
                Layout.fillWidth: true
                selectedColor: Theme.calendarPalette[0]
            }
            AppCheckBox {
                id: localCalendarMuteAlerts
                text: qsTr("Mute alerts (reminders & invitations)")
                checked: false
            }
        }
    }

    Dialog {
        id: renameCalendarDialog
        objectName: "renameLocalCalendarDialog"
        property var calendarData: ({})
        anchors.centerIn: Overlay.overlay
        width: Math.min(420, Overlay.overlay ? Overlay.overlay.width - 48 : 420)
        modal: true
        title: qsTr("Rename local calendar")
        standardButtons: Dialog.Cancel
        function openFor(value) {
            calendarData = value || ({})
            renameCalendarField.text = String(calendarData.name || "")
            open()
            renameCalendarField.forceActiveFocus()
        }
        contentItem: ColumnLayout {
            spacing: Theme.spacingSM
            AppTextField {
                id: renameCalendarField
                objectName: "renameLocalCalendarField"
                Layout.fillWidth: true
                placeholderText: qsTr("Calendar name")
                accessibleName: qsTr("Calendar name")
                onAccepted: {
                    if (renameCalendarField.text.trim().length > 0) {
                        root.renameLocalCalendarRequested(
                            String(renameCalendarDialog.calendarData.id || ""),
                            renameCalendarField.text.trim())
                        renameCalendarDialog.close()
                    }
                }
            }
            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                AppButton {
                    text: qsTr("Save")
                    primary: true
                    enabled: renameCalendarField.text.trim().length > 0
                    onClicked: {
                        root.renameLocalCalendarRequested(
                            String(renameCalendarDialog.calendarData.id || ""),
                            renameCalendarField.text.trim())
                        renameCalendarDialog.close()
                    }
                }
            }
        }
    }

    Dialog {
        id: taskListDialog
        objectName: "localTaskListDialog"
        property var listData: ({})
        anchors.centerIn: Overlay.overlay
        width: Math.min(420, Overlay.overlay ? Overlay.overlay.width - 48 : 420)
        modal: true
        title: listData.id ? qsTr("Edit task list") : qsTr("New local task list")
        standardButtons: Dialog.Cancel
        function openNew() {
            listData = ({})
            taskListNameField.text = ""
            taskListColorPicker.selectedColor = Theme.calendarPalette[5]
            open()
            taskListNameField.forceActiveFocus()
        }
        function openExisting(value) {
            listData = value || ({})
            taskListNameField.text = String(listData.name || "")
            taskListColorPicker.selectedColor = listData.color || Theme.calendarPalette[5]
            open()
            taskListNameField.forceActiveFocus()
        }
        contentItem: ColumnLayout {
            spacing: Theme.spacingSM
            AppTextField {
                id: taskListNameField
                objectName: "localTaskListNameField"
                Layout.fillWidth: true
                placeholderText: qsTr("Task list name")
                accessibleName: qsTr("Task list name")
            }
            AppColorPicker {
                id: taskListColorPicker
                Layout.fillWidth: true
                selectedColor: Theme.calendarPalette[5]
            }
            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                AppButton {
                    text: qsTr("Save")
                    primary: true
                    enabled: taskListNameField.text.trim().length > 0
                    onClicked: {
                        const payload = {
                            "name": taskListNameField.text.trim(),
                            "color": Theme.hexColor(taskListColorPicker.selectedColor)
                        }
                        if (taskListDialog.listData.id)
                            payload.id = String(taskListDialog.listData.id)
                        root.upsertLocalTaskListRequested(payload)
                        taskListDialog.close()
                    }
                }
            }
        }
    }

    Dialog {
        id: taskListRemoveConfirm
        objectName: "deleteLocalTaskListConfirm"
        property var listData: ({})
        anchors.centerIn: Overlay.overlay
        width: Math.min(420, Overlay.overlay ? Overlay.overlay.width - 48 : 420)
        modal: true
        title: qsTr("Delete task list?")
        standardButtons: Dialog.Cancel | Dialog.Ok
        function openFor(value) {
            listData = value || ({})
            open()
        }
        onAccepted: root.removeLocalTaskListRequested(String(listData.id || ""))
        contentItem: Text {
            textFormat: Text.PlainText
            width: 370
            text: qsTr("Delete %1 and all of its tasks from this device?").arg(
                String(taskListRemoveConfirm.listData.name || qsTr("this task list")))
            color: Theme.text
            wrapMode: Text.Wrap
        }
    }

    Dialog {
        id: icsEditDialog
        objectName: "icsEditDialog"
        property var accountData: ({})
        anchors.centerIn: Overlay.overlay
        width: Math.min(450, Overlay.overlay ? Overlay.overlay.width - 48 : 450)
        modal: true
        title: qsTr("Edit ICS subscription")
        standardButtons: Dialog.Cancel
        function openFor(account) {
            accountData = account || ({})
            const status = (root.icsSubscriptions || ({}))[String(accountData.id || "")] || ({})
            icsEditName.text = String(status.displayName || accountData.displayName || "")
            icsEditUrl.text = String(status.url || "")
            const refresh = Number(status.refreshSeconds || 3600)
            const values = [900, 1800, 3600, 21600, 86400]
            let best = 2
            for (let i = 0; i < values.length; ++i) {
                if (values[i] === refresh)
                    best = i
            }
            icsEditRefresh.currentIndex = best
            open()
            icsEditName.forceActiveFocus()
        }
        contentItem: ColumnLayout {
            spacing: Theme.spacingSM
            AppTextField {
                id: icsEditName
                objectName: "icsEditNameField"
                Layout.fillWidth: true
                placeholderText: qsTr("Subscription name")
                accessibleName: qsTr("Subscription name")
            }
            AppTextField {
                id: icsEditUrl
                objectName: "icsEditUrlField"
                Layout.fillWidth: true
                placeholderText: qsTr("https://example.com/calendar.ics")
                accessibleName: qsTr("Subscription URL")
                inputMethodHints: Qt.ImhUrlCharactersOnly | Qt.ImhNoAutoUppercase
            }
            AppComboBox {
                id: icsEditRefresh
                objectName: "icsEditRefreshBox"
                Layout.fillWidth: true
                model: [
                    {"text": qsTr("Refresh every 15 minutes"), "value": 900},
                    {"text": qsTr("Refresh every 30 minutes"), "value": 1800},
                    {"text": qsTr("Refresh every hour"), "value": 3600},
                    {"text": qsTr("Refresh every 6 hours"), "value": 21600},
                    {"text": qsTr("Refresh daily"), "value": 86400}
                ]
                textRole: "text"
                valueRole: "value"
                Accessible.name: qsTr("Refresh interval")
            }
            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                AppButton {
                    text: qsTr("Save subscription")
                    primary: true
                    enabled: icsEditUrl.text.trim().length > 0
                    onClicked: {
                        root.updateIcsSubscriptionRequested({
                            "accountId": String(icsEditDialog.accountData.id || ""),
                            "displayName": icsEditName.text.trim(),
                            "url": icsEditUrl.text.trim(),
                            "refreshSeconds": Number(icsEditRefresh.currentValue || 3600)
                        })
                        icsEditDialog.close()
                    }
                }
            }
        }
    }

    function calendarIsLocal(calendar) {
        if (!calendar || !calendar.id)
            return false
        const provider = String((calendar.capabilities || {}).provider
                                || accountProvider(calendar.accountId))
        return provider === "local"
    }

    function accountProvider(accountId) {
        for (let index = 0; index < accounts.length; ++index) {
            if (String(accounts[index].id) === String(accountId))
                return String(accounts[index].provider || "")
        }
        return ""
    }

    function calendarCanBeDeleted(calendar) {
        if (!calendar || !calendar.id || calendar.id === "local-default")
            return false
        const provider = String((calendar.capabilities || {}).provider
                                || accountProvider(calendar.accountId))
        if (provider === "local")
            return true
        return provider === "google"
                && calendar.capabilities.canDeleteCalendar === true
    }
}
