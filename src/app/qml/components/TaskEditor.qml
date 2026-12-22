pragma ComponentBehavior: Bound
// App is intentionally supplied as a context property.
// qmllint disable unqualified
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import OmaCalendar
import "../TaskGroups.js" as TaskGroups

// Creates or edits one task.
Dialog {
    id: taskEditor

    modal: true
    anchors.centerIn: Overlay.overlay
    width: Math.min(480, Overlay.overlay ? Overlay.overlay.width - 48 : 480)
    padding: Theme.spacingLG
    // Escape is handled by dismissShortcut so unsaved edits are not lost.
    closePolicy: Popup.NoAutoClose
    title: editing ? qsTr("Edit task") : qsTr("New task")

    property var taskLists: []
    property var allTasks: []
    property var taskData: ({})
    property string timeFormat: "system"
    readonly property bool editing: Boolean(taskData && taskData.id)
    readonly property var writableLists: taskLists.filter(function(list) {
        return list.readOnly !== true
    })
    readonly property var sourceList: {
        for (let index = 0; index < taskLists.length; ++index)
            if (String(taskLists[index].id) === String(taskData.listId || ""))
                return taskLists[index]
        return ({})
    }
    readonly property bool readOnly: editing && sourceList.readOnly === true
    readonly property string selectedListId: listBox.currentIndex >= 0
                                             && listBox.currentIndex < writableLists.length
                                             ? String(writableLists[listBox.currentIndex].id)
                                             : String(taskData.listId || "")
    readonly property string selectedListProvider: {
        const list = !readOnly && listBox.currentIndex >= 0
                     && listBox.currentIndex < writableLists.length
                     ? writableLists[listBox.currentIndex]
                     : sourceList
        return String((list && list.capabilities && list.capabilities.provider) || "")
    }
    readonly property var repeatPresets: [
        {"text": qsTr("Does not repeat"), "value": ""},
        {"text": qsTr("Daily"), "value": "FREQ=DAILY"},
        {"text": qsTr("Weekdays"), "value": "FREQ=WEEKLY;BYDAY=MO,TU,WE,TH,FR"},
        {"text": qsTr("Weekly"), "value": "FREQ=WEEKLY"},
        {"text": qsTr("Monthly"), "value": "FREQ=MONTHLY"},
        {"text": qsTr("Yearly"), "value": "FREQ=YEARLY"}
    ]
    property string customRecurrenceRule: ""
    readonly property var repeatOptions: customRecurrenceRule.length > 0
                                         ? repeatPresets.concat([{"text": qsTr("Custom: %1").arg(customRecurrenceRule),
                                                                  "value": customRecurrenceRule}])
                                         : repeatPresets
    readonly property var parentOptions: {
        const listId = selectedListId
        const currentId = String(taskData.id || "")
        const excluded = {}
        if (currentId) {
            excluded[currentId] = true
            let added = true
            while (added) {
                added = false
                for (let i = 0; i < (allTasks || []).length; ++i) {
                    const candidate = allTasks[i]
                    const pid = String(candidate.parentId || "")
                    const cid = String(candidate.id || "")
                    if (pid && excluded[pid] && cid && !excluded[cid]) {
                        excluded[cid] = true
                        added = true
                    }
                }
            }
        }
        const options = [{"text": qsTr("None (top-level task)"), "value": ""}]
        for (let i = 0; i < (allTasks || []).length; ++i) {
            const candidate = allTasks[i]
            if (candidate.completed === true)
                continue
            if (String(candidate.listId || "") !== listId)
                continue
            if (excluded[String(candidate.id || "")])
                continue
            options.push({"text": String(candidate.title || qsTr("Untitled task")),
                          "value": String(candidate.id || "")})
        }
        return options
    }
    property bool deleteArmed: false
    property string validationError: ""
    property string cleanSnapshot: ""
    property bool discardArmed: false
    // Qt's numbering: Monday is 1, Sunday is 7.
    property int firstDayOfWeek: Qt.locale().firstDayOfWeek

    signal saveRequested(var task)
    signal removeRequested(string taskId)
    signal scheduleOnCalendarRequested(var task)

    function formSnapshot() {
        return JSON.stringify([titleField.text, notesField.text, dueField.text,
                               dueTimeField.text, doneBox.checked,
                               listBox.currentIndex, priorityBox.currentIndex,
                               repeatBox.currentIndex, parentBox.currentIndex])
    }

    function markClean() {
        cleanSnapshot = formSnapshot()
        discardArmed = false
    }

    function hasUnsavedChanges() {
        return opened && !readOnly && cleanSnapshot.length > 0
                && formSnapshot() !== cleanSnapshot
    }

    function requestDismiss() {
        if (discardArmed || !hasUnsavedChanges()) {
            discardChanges()
            return
        }
        discardArmed = true
    }

    function discardChanges() {
        discardArmed = false
        cleanSnapshot = ""
        close()
    }

    function priorityIndex(value) {
        const num = Number(value || 0)
        if (num >= 1 && num <= 4)
            return 1
        if (num === 5)
            return 2
        if (num >= 6 && num <= 9)
            return 3
        return 0
    }

    function priorityValue(index) {
        return [0, 1, 5, 9][index] || 0
    }

    function loadRepeatRule(rule) {
        const clean = String(rule || "").replace(/^RRULE:/i, "").trim()
        customRecurrenceRule = ""
        for (let i = 0; i < repeatPresets.length; ++i) {
            if (repeatPresets[i].value.toUpperCase() === clean.toUpperCase()) {
                repeatBox.currentIndex = i
                return
            }
        }
        customRecurrenceRule = clean
        repeatBox.currentIndex = repeatPresets.length
    }

    function parentIndex(parentId) {
        const target = String(parentId || "")
        for (let i = 0; i < parentOptions.length; ++i) {
            if (String(parentOptions[i].value) === target)
                return i
        }
        return 0
    }

    function localTimeFromUtc(utcIso) {
        const text = String(utcIso || "")
        if (!text)
            return ""
        if (typeof App.utcToWallTime === "function") {
            const wall = App.utcToWallTime(text, "")
            if (wall && wall.length >= 16)
                return wall.slice(11, 16)
        }
        const parsed = new Date(text)
        return isNaN(parsed.getTime()) ? "" : Qt.formatTime(parsed, "HH:mm")
    }

    function openNew(listId, dueDate, parentId) {
        taskData = ({"listId": listId || "", "parentId": parentId || ""})
        titleField.text = ""
        notesField.text = ""
        dueField.text = dueDate || ""
        dueTimeField.text = ""
        doneBox.checked = false
        listBox.currentIndex = Math.max(0, listIndex(listId))
        priorityBox.currentIndex = 0
        loadRepeatRule("")
        parentBox.currentIndex = parentIndex(parentId || "")
        deleteArmed = false
        validationError = ""
        markClean()
        open()
        titleField.forceActiveFocus()
    }

    function openExisting(task) {
        taskData = task || ({})
        titleField.text = String(taskData.title || "")
        notesField.text = String(taskData.notes || "")
        dueField.text = String(taskData.dueDate || "")
        dueTimeField.text = localTimeFromUtc(taskData.dueUtc)
        doneBox.checked = taskData.completed === true
        listBox.currentIndex = Math.max(0, listIndex(taskData.listId))
        priorityBox.currentIndex = priorityIndex(taskData.priority)
        loadRepeatRule(taskData.recurrenceRule)
        parentBox.currentIndex = parentIndex(taskData.parentId)
        deleteArmed = false
        validationError = ""
        markClean()
        open()
        titleField.forceActiveFocus()
    }

    function listIndex(listId) {
        for (let index = 0; index < writableLists.length; ++index)
            if (String(writableLists[index].id) === String(listId || ""))
                return index
        return -1
    }

    function shiftedDay(days) {
        const now = new Date()
        return TaskGroups.dayKey(new Date(now.getFullYear(), now.getMonth(),
                                          now.getDate() + days))
    }

    function validate() {
        if (titleField.text.trim().length === 0)
            return qsTr("Give the task a title.")
        const due = dueField.text.trim()
        const time = dueTimeField.text.trim()
        if (due.length > 0) {
            const parsed = new Date(due + "T00:00:00")
            if (!/^\d{4}-\d{2}-\d{2}$/.test(due) || isNaN(parsed.getTime())
                    || TaskGroups.dayKey(parsed) !== due)
                return qsTr("Enter the due date as YYYY-MM-DD, or leave it empty.")
        } else if (time.length > 0) {
            return qsTr("Set a due date before adding a due time.")
        }
        if (time.length > 0 && !dueTimeField.acceptableInput)
            return qsTr("Enter a valid due time, or leave it empty.")
        if (!editing && writableLists.length === 0)
            return qsTr("No task list can be written to.")
        return ""
    }

    function buildPayload(includeListId) {
        const due = dueField.text.trim()
        const time = dueTimeField.text.trim()
        let dueUtc = ""
        if (due.length > 0 && time.length > 0) {
            if (typeof App.wallTimeToUtc === "function")
                dueUtc = App.wallTimeToUtc(due, time, "")
            if (!dueUtc) {
                const parsed = new Date(due + "T" + time + ":00")
                if (!isNaN(parsed.getTime()))
                    dueUtc = parsed.toISOString()
            }
        }
        const task = {
            "title": titleField.text.trim(),
            "notes": notesField.text,
            "dueDate": due,
            "dueUtc": dueUtc,
            "completed": doneBox.checked,
            "priority": priorityValue(priorityBox.currentIndex),
            "recurrenceRule": String(repeatBox.currentValue || ""),
            "parentId": String(parentBox.currentValue || "")
        }
        if (includeListId && listBox.currentIndex >= 0
                && listBox.currentIndex < writableLists.length)
            task.listId = String(writableLists[listBox.currentIndex].id)
        return task
    }

    function submit() {
        validationError = validate()
        if (validationError.length > 0)
            return
        const changedList = editing
                && writableLists.length > 0
                && listBox.currentIndex >= 0
                && String(writableLists[listBox.currentIndex].id)
                   !== String(taskData.listId || "")
        const task = buildPayload(!editing || changedList)
        if (editing) {
            task.id = String(taskData.id)
            task.localRevision = taskData.localRevision
        }
        taskEditor.saveRequested(task)
        cleanSnapshot = ""
        discardArmed = false
        taskEditor.close()
    }

    function requestDelete() {
        if (!deleteArmed) {
            deleteArmed = true
            return
        }
        taskEditor.removeRequested(String(taskData.id))
        taskEditor.close()
    }

    background: Rectangle {
        radius: Theme.radiusLG
        color: Theme.surface
        border.color: Theme.border
    }

    contentItem: ColumnLayout {
        spacing: Theme.spacingSM
        Shortcut {
            objectName: "taskEditorDismissShortcut"
            sequence: "Escape"
            enabled: taskEditor.opened
            context: Qt.ApplicationShortcut
            onActivated: taskEditor.requestDismiss()
        }
        Shortcut {
            sequences: ["Ctrl+Return", "Ctrl+Enter", "Ctrl+S"]
            enabled: taskEditor.opened && !taskEditor.readOnly
            context: Qt.ApplicationShortcut
            onActivated: taskEditor.submit()
        }

        AppTextField {
            id: titleField
            objectName: "taskTitle"
            Layout.fillWidth: true
            placeholderText: qsTr("Title")
            accessibleName: qsTr("Task title")
            enabled: !taskEditor.readOnly
            onAccepted: taskEditor.submit()
        }
        TextArea {
            id: notesField
            objectName: "taskNotes"
            Layout.fillWidth: true
            Layout.preferredHeight: 72
            placeholderText: qsTr("Notes")
            color: Theme.text
            placeholderTextColor: Theme.mutedText
            enabled: !taskEditor.readOnly
            wrapMode: TextEdit.Wrap
            selectByMouse: true
            textFormat: TextEdit.PlainText
            Accessible.name: qsTr("Task notes")
            background: Rectangle {
                radius: Theme.radiusMD
                color: Theme.background
                border.color: notesField.activeFocus ? Theme.focus : Theme.border
            }
        }
        RowLayout {
            Layout.fillWidth: true
            AppDateField {
                id: dueField
                objectName: "taskDue"
                Layout.fillWidth: true
                firstDayOfWeek: taskEditor.firstDayOfWeek
                placeholderText: qsTr("Due YYYY-MM-DD")
                accessibleName: qsTr("Due date")
                enabled: !taskEditor.readOnly
                onAccepted: taskEditor.submit()
            }
            AppButton {
                text: qsTr("Today")
                compact: true
                quiet: true
                enabled: !taskEditor.readOnly
                onClicked: dueField.text = taskEditor.shiftedDay(0)
            }
            AppButton {
                text: qsTr("Tomorrow")
                compact: true
                quiet: true
                enabled: !taskEditor.readOnly
                onClicked: dueField.text = taskEditor.shiftedDay(1)
            }
            AppButton {
                text: qsTr("Clear")
                compact: true
                quiet: true
                enabled: !taskEditor.readOnly
                         && (dueField.text.length > 0 || dueTimeField.text.length > 0)
                onClicked: {
                    dueField.text = ""
                    dueTimeField.text = ""
                }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            AppTimeField {
                id: dueTimeField
                objectName: "taskDueTime"
                Layout.fillWidth: true
                timeFormat: taskEditor.timeFormat
                placeholderTime: qsTr("HH:MM")
                accessibleName: qsTr("Due time (optional)")
                enabled: !taskEditor.readOnly && dueField.text.trim().length > 0
                onAccepted: taskEditor.submit()
            }
            AppButton {
                text: qsTr("Clear time")
                compact: true
                quiet: true
                enabled: !taskEditor.readOnly && dueTimeField.text.length > 0
                onClicked: dueTimeField.text = ""
            }
        }
        Text {
            objectName: "taskGoogleLocalHint"
            textFormat: Text.PlainText
            Layout.fillWidth: true
            visible: !taskEditor.readOnly && taskEditor.selectedListProvider === "google"
            text: qsTr("Google Tasks syncs only the due date; time, priority, and repeat stay on this device.")
            color: Theme.mutedText
            wrapMode: Text.Wrap
            font.pixelSize: Theme.microFontSize
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingSM
            AppComboBox {
                id: priorityBox
                objectName: "taskPriorityBox"
                Layout.fillWidth: true
                model: [qsTr("No priority"), qsTr("High priority"),
                        qsTr("Medium priority"), qsTr("Low priority")]
                Accessible.name: qsTr("Priority")
                enabled: !taskEditor.readOnly
            }
            AppComboBox {
                id: repeatBox
                objectName: "taskRepeatBox"
                Layout.fillWidth: true
                model: taskEditor.repeatOptions
                textRole: "text"
                valueRole: "value"
                Accessible.name: qsTr("Repeat")
                enabled: !taskEditor.readOnly
            }
        }
        AppComboBox {
            id: parentBox
            objectName: "taskParentBox"
            Layout.fillWidth: true
            visible: taskEditor.parentOptions.length > 1
            model: taskEditor.parentOptions
            textRole: "text"
            valueRole: "value"
            Accessible.name: qsTr("Parent task")
            enabled: !taskEditor.readOnly
        }
        AppComboBox {
            id: listBox
            objectName: "taskListBox"
            Layout.fillWidth: true
            visible: !taskEditor.readOnly && taskEditor.writableLists.length > 1
            model: taskEditor.writableLists.map(function(list) {
                return String(list.name || "")
            })
            Accessible.name: qsTr("Task list")
        }
        Text {
            textFormat: Text.PlainText
            Layout.fillWidth: true
            visible: taskEditor.readOnly
            text: qsTr("In %1 (read-only)").arg(String(taskEditor.sourceList.name || ""))
            color: Theme.mutedText
            font.pixelSize: Theme.smallFontSize
        }
        RowLayout {
            Layout.fillWidth: true
            AppCheckBox {
                id: doneBox
                objectName: "taskDone"
                text: qsTr("Done")
                enabled: !taskEditor.readOnly
            }
            Item { Layout.fillWidth: true }
            AppButton {
                objectName: "taskScheduleButton"
                visible: titleField.text.trim().length > 0
                text: qsTr("Schedule on calendar…")
                compact: true
                quiet: true
                onClicked: {
                    const draft = taskEditor.buildPayload(false)
                    taskEditor.close()
                    taskEditor.scheduleOnCalendarRequested(draft)
                }
            }
        }
        Text {
            textFormat: Text.PlainText
            objectName: "taskValidation"
            Layout.fillWidth: true
            visible: text.length > 0
            text: taskEditor.validationError
            color: Theme.warning
            wrapMode: Text.Wrap
            font.pixelSize: Theme.smallFontSize
        }
        RowLayout {
            objectName: "taskDiscardPrompt"
            visible: taskEditor.discardArmed
            Layout.fillWidth: true
            spacing: Theme.spacingSM
            Text {
                textFormat: Text.PlainText
                Layout.fillWidth: true
                text: qsTr("Discard your unsaved changes?")
                color: Theme.warning
                wrapMode: Text.Wrap
                Accessible.role: Accessible.AlertMessage
                Accessible.name: text
            }
            AppButton {
                text: qsTr("Keep editing")
                quiet: true
                onClicked: taskEditor.discardArmed = false
            }
            AppButton {
                objectName: "taskDiscard"
                text: qsTr("Discard")
                destructive: true
                onClicked: taskEditor.discardChanges()
            }
        }
        RowLayout {
            Layout.fillWidth: true
            AppButton {
                objectName: "taskDelete"
                visible: taskEditor.editing && !taskEditor.readOnly
                text: taskEditor.deleteArmed ? qsTr("Confirm delete") : qsTr("Delete")
                quiet: !taskEditor.deleteArmed
                onClicked: taskEditor.requestDelete()
            }
            Item { Layout.fillWidth: true }
            AppButton {
                text: qsTr("Cancel")
                quiet: true
                onClicked: taskEditor.requestDismiss()
            }
            AppButton {
                objectName: "taskSave"
                text: qsTr("Save")
                primary: true
                enabled: !taskEditor.readOnly
                onClicked: taskEditor.submit()
            }
        }
    }

}
