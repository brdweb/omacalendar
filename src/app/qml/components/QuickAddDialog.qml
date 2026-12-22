pragma ComponentBehavior: Bound
// App is intentionally supplied as a context property.
// qmllint disable unqualified
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import OmaCalendar

// One line such as "Lunch with Sam fri 12:30 #Work !15m" becomes a pre-filled
// draft in the editor or saves directly as an event or task (Ctrl+Enter).
Dialog {
    id: root

    property var draft: ({})
    property bool taskMode: false
    signal draftAccepted(var draft)
    signal saveNowRequested(var draft, bool asTask)

    anchors.centerIn: Overlay.overlay
    width: Math.min(580, Overlay.overlay ? Overlay.overlay.width - 48 : 580)
    modal: true
    title: qsTr("Quick add")
    standardButtons: Dialog.Cancel
    closePolicy: Popup.CloseOnEscape

    function openEmpty() {
        input.text = ""
        draft = ({})
        taskMode = false
        open()
        input.forceActiveFocus()
    }

    function parse(text) {
        if (typeof App.parseQuickAdd !== "function" || text.trim().length === 0)
            return ({})
        return App.parseQuickAdd(text)
    }

    function minuteText(minutes) {
        return String(Math.floor(minutes / 60)).padStart(2, "0") + ":"
                + String(minutes % 60).padStart(2, "0")
    }

    function summary(value) {
        if (!value.title && !value.date && !(value.startMinute >= 0))
            return ""
        const asTask = taskMode || value.isTask === true
        const parts = [(asTask ? qsTr("Task: ") : "")
                       + (value.title || (asTask ? qsTr("Untitled task")
                                                 : qsTr("Untitled event")))]
        if (value.date) {
            const first = new Date(value.date + "T00:00:00")
            let dateText = Theme.shortDate(first)
            if (!asTask && value.allDay && value.endDate) {
                const last = new Date(value.endDate + "T00:00:00")
                last.setDate(last.getDate() - 1)
                if (last > first)
                    dateText += " – " + Theme.shortDate(last)
            }
            parts.push(dateText)
        }
        if (value.startMinute >= 0) {
            let timeText = minuteText(value.startMinute)
            if (!asTask && value.durationMinutes > 0)
                timeText += " – " + minuteText((value.startMinute + value.durationMinutes)
                                               % (24 * 60))
            parts.push(timeText)
        } else if (!asTask && value.allDay) {
            parts.push(qsTr("all day"))
        }
        if (value.recurrenceRule)
            parts.push(qsTr("repeats"))
        if (value.reminderMinutes >= 0)
            parts.push("!" + value.reminderMinutes + "m")
        if (value.calendarHint)
            parts.push("#" + value.calendarHint)
        if (value.location)
            parts.push("@ " + value.location)
        return parts.join("  ·  ")
    }

    function accept() {
        const value = parse(input.text)
        if (!value.title && !value.date && !(value.startMinute >= 0))
            return
        const asTask = taskMode || value.isTask === true
        close()
        if (asTask)
            saveNowRequested(value, true)
        else
            draftAccepted(value)
    }

    function saveNow() {
        const value = parse(input.text)
        if (!value.title && !value.date && !(value.startMinute >= 0))
            return
        const asTask = taskMode || value.isTask === true
        close()
        saveNowRequested(value, asTask)
    }

    contentItem: ColumnLayout {
        spacing: Theme.spacingSM

        Shortcut {
            sequences: ["Ctrl+Return", "Ctrl+Enter"]
            enabled: root.opened && input.text.trim().length > 0
            context: Qt.ApplicationShortcut
            onActivated: root.saveNow()
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingXS
            AppButton {
                objectName: "quickAddEventMode"
                text: qsTr("Event")
                compact: true
                primary: !root.taskMode
                quiet: root.taskMode
                onClicked: root.taskMode = false
            }
            AppButton {
                objectName: "quickAddTaskMode"
                text: qsTr("Task")
                compact: true
                primary: root.taskMode
                quiet: !root.taskMode
                onClicked: root.taskMode = true
            }
            Item { Layout.fillWidth: true }
        }

        AppTextField {
            id: input
            objectName: "quickAddInput"
            Layout.fillWidth: true
            placeholderText: root.taskMode
                             ? qsTr("task: Renew passport in 2 weeks")
                             : qsTr("Lunch with Sam fri 12:30 #Work !15m @ Café")
            accessibleName: qsTr("Describe the event or task")
            onTextEdited: {
                root.draft = root.parse(text)
                if (root.draft.isTask === true)
                    root.taskMode = true
            }
            onAccepted: root.accept()
        }
        Text {
            objectName: "quickAddPreview"
            Layout.fillWidth: true
            textFormat: Text.PlainText
            text: root.summary(root.draft)
                  || qsTr("Try \"Standup every weekday 9am 15m #Work !10m\" or \"task: File taxes Apr 15\".")
            color: root.summary(root.draft) ? Theme.text : Theme.mutedText
            wrapMode: Text.Wrap
            font.pixelSize: Theme.smallFontSize
        }
        RowLayout {
            Layout.fillWidth: true
            Item { Layout.fillWidth: true }
            AppButton {
                objectName: "quickAddSaveNowButton"
                text: root.taskMode ? qsTr("Add task") : qsTr("Save now")
                primary: root.taskMode
                quiet: !root.taskMode
                enabled: input.text.trim().length > 0
                toolTipText: qsTr("Save immediately (Ctrl+Enter)")
                onClicked: root.saveNow()
            }
            AppButton {
                visible: !root.taskMode
                text: qsTr("Continue in editor")
                primary: true
                enabled: input.text.trim().length > 0
                onClicked: root.accept()
            }
        }
    }
}
