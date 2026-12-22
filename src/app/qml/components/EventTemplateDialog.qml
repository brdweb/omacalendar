pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import OmaCalendar

// Prompts for a template name when saving an event draft as a reusable template.
Dialog {
    id: root

    property var draftTemplate: ({})
    signal templateSaved(var template)

    anchors.centerIn: Overlay.overlay
    width: Math.min(400, Overlay.overlay ? Overlay.overlay.width - 48 : 400)
    modal: true
    title: qsTr("Save as template")
    standardButtons: Dialog.Cancel
    closePolicy: Popup.CloseOnEscape

    function openFor(templateData) {
        draftTemplate = templateData || ({})
        nameField.text = String(draftTemplate.name || draftTemplate.title || "")
        open()
        nameField.forceActiveFocus()
    }

    function submit() {
        const name = nameField.text.trim()
        if (name.length === 0)
            return
        const saved = Object.assign({}, draftTemplate, {"name": name})
        close()
        templateSaved(saved)
    }

    contentItem: ColumnLayout {
        spacing: Theme.spacingSM
        AppTextField {
            id: nameField
            objectName: "templateNameField"
            Layout.fillWidth: true
            placeholderText: qsTr("Template name (e.g. 1:1, Focus block)")
            accessibleName: qsTr("Template name")
            onAccepted: root.submit()
        }
        RowLayout {
            Layout.fillWidth: true
            Item { Layout.fillWidth: true }
            AppButton {
                text: qsTr("Save template")
                primary: true
                enabled: nameField.text.trim().length > 0
                onClicked: root.submit()
            }
        }
    }
}
