qt_add_executable(omacalendar
  main.cpp
  applicationinstance.cpp
  applicationinstance.h
  appcontroller.cpp
  appcontroller.h
  calendarpdf.cpp
  calendarpdf.h
  presentationlistmodel.cpp
  presentationlistmodel.h
  startuprequest.cpp
  startuprequest.h
  themebridge.cpp
  themebridge.h
)

set_source_files_properties(qml/Theme.qml PROPERTIES
  QT_QML_SINGLETON_TYPE TRUE
)

qt_add_qml_module(omacalendar
  URI OmaCalendar
  VERSION 1.0
  QML_FILES
    qml/CalendarVisibility.js
    qml/DateEntry.js
    qml/DateRange.js
    qml/EventClipboard.js
    qml/EventIndex.js
    qml/RecurrenceRule.js
    qml/ReminderDefaults.js
    qml/StatusLabels.js
    qml/TaskGroups.js
    qml/Main.qml
    qml/Theme.qml
    qml/components/AppShortcuts.qml
    qml/components/ShortcutHelpDialog.qml
    qml/components/AppButton.qml
    qml/components/AppAccordionSection.qml
    qml/components/AppCheckBox.qml
    qml/components/AppCloseButton.qml
    qml/components/AppColorPicker.qml
    qml/components/AppComboBox.qml
    qml/components/AppDateField.qml
    qml/components/AppSpinBox.qml
    qml/components/AppTabButton.qml
    qml/components/AppTextField.qml
    qml/components/AppTimeField.qml
    qml/components/AccountSettingsDrawer.qml
    qml/components/ActivityPanel.qml
    qml/components/AttendeeEditor.qml
    qml/components/AvailabilityStrip.qml
    qml/components/CalendarSidebar.qml
    qml/components/CommandPaletteDialog.qml
    qml/components/ConflictMergeDialog.qml
    qml/components/EmptyState.qml
    qml/components/ErrorBanner.qml
    qml/components/EventChip.qml
    qml/components/EventContextMenu.qml
    qml/components/EventEditor.qml
    qml/components/EventPopover.qml
    qml/components/EventRow.qml
    qml/components/EventTemplateDialog.qml
    qml/components/GoToDateDialog.qml
    qml/components/IcsExportDialog.qml
    qml/components/IcsFileDropArea.qml
    qml/components/IcsImportDialog.qml
    qml/components/MonthCell.qml
    qml/components/MutationConfirmationDialog.qml
    qml/components/PdfExportDialog.qml
    qml/components/QuickAddDialog.qml
    qml/components/RecurrenceEditor.qml
    qml/components/SectionLabel.qml
    qml/components/SettingsAccountsTab.qml
    qml/components/SettingsCalendarsTab.qml
    qml/components/SettingsPreferencesTab.qml
    qml/components/StatusBadge.qml
    qml/components/TaskEditor.qml
    qml/components/TasksPanel.qml
    qml/components/TimelineCanvas.qml
    qml/components/TimelineEvent.qml
    qml/components/UndoToast.qml
    qml/components/WelcomeState.qml
    qml/views/AgendaView.qml
    qml/views/DayView.qml
    qml/views/MonthView.qml
    qml/views/WeekView.qml
    qml/views/YearView.qml
)

target_link_libraries(omacalendar
  PRIVATE
    omacalendar_core
    omacalendar_ipc
    Qt6::Core
    Qt6::Gui
    Qt6::Network
    Qt6::Qml
    Qt6::Quick
    Qt6::QuickControls2
)

install(TARGETS omacalendar
  RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
