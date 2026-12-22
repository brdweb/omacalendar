pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import OmaCalendar

// Quick "Go to date" dialog (G / Ctrl+G) accepting ISO dates or natural phrases.
Dialog {
    id: root

    property int firstDayOfWeek: Qt.locale().firstDayOfWeek
    property var parseDateText: function(text) { return ({}) }
    property string errorText: ""

    signal dateChosen(date dateValue)

    anchors.centerIn: Overlay.overlay
    width: Math.min(420, Overlay.overlay ? Overlay.overlay.width - 48 : 420)
    modal: true
    title: qsTr("Go to date")
    standardButtons: Dialog.Cancel
    closePolicy: Popup.CloseOnEscape

    function openEmpty() {
        dateField.text = ""
        errorText = ""
        open()
        dateField.forceActiveFocus()
    }

    function submit() {
        const raw = dateField.text.trim()
        if (raw.length === 0)
            return
        if (/^\d{4}-\d{2}-\d{2}$/.test(raw)) {
            const direct = new Date(raw + "T00:00:00")
            if (!isNaN(direct.getTime())) {
                close()
                dateChosen(direct)
                return
            }
        }
        const draft = parseDateText(raw)
        if (draft && draft.date) {
            const parsed = new Date(String(draft.date) + "T00:00:00")
            if (!isNaN(parsed.getTime())) {
                close()
                dateChosen(parsed)
                return
            }
        }
        const fallback = new Date(raw)
        if (!isNaN(fallback.getTime())) {
            close()
            dateChosen(fallback)
            return
        }
        errorText = qsTr("Try YYYY-MM-DD, +2w, \"in 3 days\", or \"Oct 2027\".")
    }

    contentItem: ColumnLayout {
        spacing: Theme.spacingSM
        AppDateField {
            id: dateField
            objectName: "goToDateField"
            Layout.fillWidth: true
            firstDayOfWeek: root.firstDayOfWeek
            placeholderText: qsTr("YYYY-MM-DD, +6w, or Oct 2027")
            accessibleName: qsTr("Date to jump to")
            onAccepted: root.submit()
            onPicked: root.submit()
        }
        Text {
            textFormat: Text.PlainText
            visible: text.length > 0
            Layout.fillWidth: true
            text: root.errorText
            color: Theme.warning
            font.pixelSize: Theme.smallFontSize
            wrapMode: Text.Wrap
        }
        RowLayout {
            Layout.fillWidth: true
            Item { Layout.fillWidth: true }
            AppButton {
                text: qsTr("Go")
                primary: true
                enabled: dateField.text.trim().length > 0
                onClicked: root.submit()
            }
        }
    }
}
