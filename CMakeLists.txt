cmake_minimum_required(VERSION 3.28)

project(OmaCalendar
  VERSION 2.2.0
  DESCRIPTION "A local-first calendar for Omarchy Linux"
  LANGUAGES CXX
)

include(GNUInstallDirs)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(OMACALENDAR_BUILD_APP "Build the Qt Quick desktop application" ON)
option(OMACALENDAR_BUILD_TESTS "Build automated tests" ON)
option(OMACALENDAR_ENABLE_WERROR "Treat compiler warnings as errors" OFF)
option(OMACALENDAR_ENABLE_SANITIZERS
       "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
set(OMACALENDAR_VERSION_SUFFIX "" CACHE STRING
    "Suffix appended to the numeric project version (empty for a release)")
set(OMACALENDAR_FULL_VERSION "${PROJECT_VERSION}${OMACALENDAR_VERSION_SUFFIX}")
option(OMACALENDAR_REQUIRE_GOOGLE_OAUTH_CONFIG
       "Fail configuration unless release Google OAuth values are injected" OFF)

# Desktop OAuth clients are public clients, so their shared client value cannot
# be treated as a confidential runtime secret. Release automation injects the
# values from its protected configuration into a generated, non-installed
# header. Source builds remain credential-free and can use runtime environment
# overrides or the credentials picker instead.
set(OMACALENDAR_GOOGLE_OAUTH_CLIENT_ID
    "$ENV{OMACALENDAR_BUILD_GOOGLE_CLIENT_ID}")
set(OMACALENDAR_GOOGLE_OAUTH_CLIENT_SECRET
    "$ENV{OMACALENDAR_BUILD_GOOGLE_CLIENT_SECRET}")
foreach(oauth_value IN ITEMS
        OMACALENDAR_GOOGLE_OAUTH_CLIENT_ID
        OMACALENDAR_GOOGLE_OAUTH_CLIENT_SECRET)
  if(NOT "${${oauth_value}}" MATCHES "^[A-Za-z0-9._-]*$")
    message(FATAL_ERROR "${oauth_value} contains unsupported characters")
  endif()
endforeach()
if((OMACALENDAR_GOOGLE_OAUTH_CLIENT_ID STREQUAL "") AND
   (NOT OMACALENDAR_GOOGLE_OAUTH_CLIENT_SECRET STREQUAL ""))
  message(FATAL_ERROR "Google OAuth client secret was injected without a client ID")
endif()
if((NOT OMACALENDAR_GOOGLE_OAUTH_CLIENT_ID STREQUAL "") AND
   (OMACALENDAR_GOOGLE_OAUTH_CLIENT_SECRET STREQUAL ""))
  message(FATAL_ERROR "Google OAuth client ID was injected without its client secret")
endif()
if(OMACALENDAR_REQUIRE_GOOGLE_OAUTH_CONFIG AND
   OMACALENDAR_GOOGLE_OAUTH_CLIENT_ID STREQUAL "")
  message(FATAL_ERROR
          "Release build requires injected Google OAuth deployment configuration")
endif()

set(OMACALENDAR_GENERATED_INCLUDE_DIR
    "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(MAKE_DIRECTORY
     "${OMACALENDAR_GENERATED_INCLUDE_DIR}/providers/google")
configure_file(
  src/providers/google/googleoauthdeployment.h.in
  "${OMACALENDAR_GENERATED_INCLUDE_DIR}/providers/google/googleoauthdeployment.h"
  @ONLY
)
file(CHMOD
  "${OMACALENDAR_GENERATED_INCLUDE_DIR}/providers/google/googleoauthdeployment.h"
  PERMISSIONS OWNER_READ OWNER_WRITE
)

option(OMACALENDAR_BUILD_FUZZERS
       "Build libFuzzer targets under tests/fuzz (Clang; enables sanitizers)" OFF)
if(OMACALENDAR_BUILD_FUZZERS)
  if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR "OMACALENDAR_BUILD_FUZZERS requires Clang")
  endif()
  set(OMACALENDAR_ENABLE_SANITIZERS ON)
  add_compile_options(-fsanitize=fuzzer-no-link)
endif()

if(OMACALENDAR_ENABLE_SANITIZERS)
  if(NOT CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    message(FATAL_ERROR "OMACALENDAR_ENABLE_SANITIZERS requires GCC or Clang")
  endif()
  add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
endif()

# Provider data is processed in long-lived desktop and daemon executables.
# Make the ELF relocation table read-only after startup in every Linux build,
# including the prebuilt release payload that does not inherit makepkg flags.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND
   CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  add_link_options("LINKER:-z,relro" "LINKER:-z,now")
endif()

find_package(Qt6 6.9 REQUIRED COMPONENTS
  Concurrent
  Core
  DBus
  Gui
  Network
  NetworkAuth
  Qml
  Quick
  QuickControls2
  Sql
)
# Optional: compiles the translations (including the English plural forms)
# into the executables and provides the lupdate_ts extraction target. Without
# it the build still succeeds, but plural strings fall back to their "(s)"
# source text.
find_package(Qt6 6.9 QUIET COMPONENTS LinguistTools)
find_package(PkgConfig REQUIRED)
pkg_check_modules(LibIcal REQUIRED IMPORTED_TARGET libical>=4.0)

qt_standard_project_setup(REQUIRES 6.9)

add_library(omacalendar_core STATIC
  src/core/database.cpp
  src/core/database_backup.cpp
  src/core/database_ics_settings.cpp
  src/core/database_migrations.cpp
  src/core/database_outbox.cpp
  src/core/database_reminders.cpp
  src/core/database_sets_conflicts.cpp
  src/core/databasetasks.cpp
  src/core/database.h
  src/core/database_p.h
  src/core/domain.cpp
  src/core/freebusy.cpp
  src/core/freebusy.h
  src/core/domain.h
  src/core/paths.cpp
  src/core/paths.h
  src/core/quickadd.cpp
  src/core/quickadd.h
  src/core/recurrenceexpander.cpp
  src/core/recurrenceexpander.h
  src/core/secretstore.cpp
  src/core/secretstore.h
  src/core/tasks.cpp
  src/core/tasks.h
  src/core/translations.cpp
  src/core/translations.h
  src/core/widgeteventquery.cpp
  src/core/widgeteventquery.h
)

target_include_directories(omacalendar_core PUBLIC
  src
  "${OMACALENDAR_GENERATED_INCLUDE_DIR}"
)
target_link_libraries(omacalendar_core
  PUBLIC
    Qt6::Core
    Qt6::Sql
  PRIVATE
    Qt6::DBus
    PkgConfig::LibIcal
)
target_compile_definitions(omacalendar_core
  PUBLIC OMACALENDAR_VERSION="${OMACALENDAR_FULL_VERSION}"
)

add_library(omacalendar_ipc STATIC
  src/ipc/ipcclient.cpp
  src/ipc/ipcclient.h
  src/ipc/ipcprotocol.cpp
  src/ipc/ipcprotocol.h
  src/ipc/ipcserver.cpp
  src/ipc/ipcserver.h
  src/ipc/requestrouter.cpp
  src/ipc/requestrouter.h
)

target_include_directories(omacalendar_ipc PUBLIC src)
target_link_libraries(omacalendar_ipc PUBLIC Qt6::Core Qt6::Network)

add_library(omacalendar_sync STATIC
  src/sync/chunkedsyncapply.cpp
  src/sync/chunkedsyncapply.h
  src/sync/provider.h
  src/sync/localprovider.cpp
  src/sync/localprovider.h
  src/sync/networkerrorcode.h
  src/sync/retrypolicy.cpp
  src/sync/retrypolicy.h
  src/sync/syncactivity.cpp
  src/sync/syncactivity.h
  src/sync/synccoordinator.cpp
  src/sync/synccoordinator.h
  src/providers/caldav/caldavclient.cpp
  src/providers/caldav/caldavclient.h
  src/providers/caldav/caldavsync.cpp
  src/providers/caldav/caldavsync.h
  src/providers/caldav/caldavtimekinds.cpp
  src/providers/caldav/caldavtimekinds.h
  src/providers/caldav/caldavtasksync.cpp
  src/providers/caldav/caldavtasksync.h
  src/providers/caldav/caldavxml.cpp
  src/providers/caldav/caldavxml.h
  src/providers/caldav/icalcodec.cpp
  src/providers/caldav/icalcodec.h
  src/providers/caldav/vtodocodec.cpp
  src/providers/caldav/vtodocodec.h
  src/providers/google/googleauth.cpp
  src/providers/google/googleauth.h
  src/providers/google/googleclient.cpp
  src/providers/google/googleclient.h
  src/providers/google/googlemapper.cpp
  src/providers/google/googlemapper.h
  src/providers/google/googleoauthconfig.h
  src/providers/google/googlesync.cpp
  src/providers/google/googlesync.h
  src/providers/google/googletasksync.cpp
  src/providers/google/googletasksync.h
  src/providers/ics/icsservice.cpp
  src/providers/ics/icsservice.h
)
target_include_directories(omacalendar_sync PUBLIC src)
target_link_libraries(omacalendar_sync
  PUBLIC
    omacalendar_core
    Qt6::Core
    Qt6::DBus
    Qt6::Network
    Qt6::NetworkAuth
  PRIVATE
    Qt6::Concurrent
    PkgConfig::LibIcal
)

add_executable(omacalendard
  src/daemon/daemon.cpp
  src/daemon/daemon.h
  src/daemon/daemon_accounts.cpp
  src/daemon/daemon_events.cpp
  src/daemon/daemon_misc.cpp
  src/daemon/daemon_p.h
  src/daemon/daemontasks.cpp
  src/daemon/invitationclassification.cpp
  src/daemon/invitationclassification.h
  src/daemon/main.cpp
  src/reminders/reminderscheduler.cpp
  src/reminders/reminderscheduler.h
)
target_link_libraries(omacalendard
  PRIVATE omacalendar_core omacalendar_ipc omacalendar_sync Qt6::DBus
)

add_executable(omacalendarctl src/cli/main.cpp)
target_link_libraries(omacalendarctl
  PRIVATE omacalendar_core omacalendar_ipc Qt6::Core
)

if(OMACALENDAR_BUILD_APP)
  add_subdirectory(src/app)
endif()

if(Qt6LinguistTools_FOUND)
  # The .qm files are embedded under :/i18n, so the install manifest does not
  # change. `ninja lupdate_ts` (or the aggregate `update_translations` target)
  # regenerates src/app/translations/omacalendar_en.ts from qsTr()/tr() call
  # sites in the app and the daemon; re-run it whenever a string changes.
  set(OMACALENDAR_TRANSLATION_TARGETS omacalendard)
  if(TARGET omacalendar)
    list(PREPEND OMACALENDAR_TRANSLATION_TARGETS omacalendar)
  endif()
  qt_add_translations(
    TARGETS ${OMACALENDAR_TRANSLATION_TARGETS}
    SOURCE_TARGETS ${OMACALENDAR_TRANSLATION_TARGETS}
    TS_FILES "${CMAKE_CURRENT_SOURCE_DIR}/src/app/translations/omacalendar_en.ts"
    RESOURCE_PREFIX /i18n
    LUPDATE_TARGET lupdate_ts
    LUPDATE_OPTIONS -no-obsolete
    LRELEASE_TARGET omacalendar_lrelease
  )
  set(OMACALENDAR_QM_DIR "${CMAKE_CURRENT_BINARY_DIR}")
  foreach(target IN LISTS OMACALENDAR_TRANSLATION_TARGETS)
    target_compile_definitions(${target} PRIVATE OMACALENDAR_HAVE_TRANSLATIONS)
  endforeach()
else()
  message(WARNING
    "Qt6 LinguistTools not found; building without translations. Plural "
    "strings show their \"(s)\" source text and the lupdate_ts target is "
    "unavailable. Install qt6-tools to enable translations.")
endif()

install(TARGETS omacalendard omacalendarctl
  RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
install(PROGRAMS scripts/omacalendar-widgetctl scripts/omacalendar-mcp
  DESTINATION ${CMAKE_INSTALL_BINDIR}
)
install(FILES packaging/man/omacalendarctl.1
  DESTINATION ${CMAKE_INSTALL_MANDIR}/man1
)
install(FILES packaging/completions/omacalendarctl.bash
  DESTINATION ${CMAKE_INSTALL_DATADIR}/bash-completion/completions
  RENAME omacalendarctl
)
install(FILES packaging/completions/_omacalendarctl
  DESTINATION ${CMAKE_INSTALL_DATADIR}/zsh/site-functions
)
install(FILES packaging/completions/omacalendarctl.fish
  DESTINATION ${CMAKE_INSTALL_DATADIR}/fish/vendor_completions.d
)

configure_file(
  packaging/systemd/omacalendard.service.in
  ${CMAKE_CURRENT_BINARY_DIR}/packaging/omacalendard.service
  @ONLY
)
configure_file(
  packaging/systemd/omacalendard.socket.in
  ${CMAKE_CURRENT_BINARY_DIR}/packaging/omacalendard.socket
  @ONLY
)

install(FILES
  ${CMAKE_CURRENT_BINARY_DIR}/packaging/omacalendard.service
  ${CMAKE_CURRENT_BINARY_DIR}/packaging/omacalendard.socket
  DESTINATION ${CMAKE_INSTALL_LIBDIR}/systemd/user
)
install(FILES packaging/org.omacalendar.OmaCalendar.desktop
  DESTINATION ${CMAKE_INSTALL_DATADIR}/applications
)
install(FILES packaging/org.omacalendar.OmaCalendar.metainfo.xml
  DESTINATION ${CMAKE_INSTALL_DATADIR}/metainfo
)
install(FILES packaging/icons/org.omacalendar.OmaCalendar.svg
  DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps
)
install(FILES LICENSE README.md CHANGELOG.md
  DESTINATION ${CMAKE_INSTALL_DOCDIR}
)
install(FILES LICENSE
  DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/omacalendar
)
install(FILES SECURITY.md SUPPORT.md
  DESTINATION ${CMAKE_INSTALL_DOCDIR}
)
install(DIRECTORY docs/
  DESTINATION ${CMAKE_INSTALL_DOCDIR}/docs
  FILES_MATCHING
    PATTERN "*.md"
    PATTERN "*.png"
)

if(OMACALENDAR_BUILD_TESTS)
  enable_testing()
  find_package(Qt6 6.9 REQUIRED COMPONENTS Test)
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  add_subdirectory(tests)
  add_test(NAME widget_activation_test
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/scripts/tests/test_widgetctl.py
  )
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  set(OMACALENDAR_WARNING_FLAGS
    -Wall -Wextra -Wpedantic -Wconversion -Wshadow
  )
  if(OMACALENDAR_ENABLE_WERROR)
    list(APPEND OMACALENDAR_WARNING_FLAGS -Werror)
  endif()
  set(OMACALENDAR_WARNING_TARGETS
    omacalendar_core
    omacalendar_ipc
    omacalendar_sync
    omacalendard
    omacalendarctl
  )
  if(OMACALENDAR_BUILD_TESTS)
    get_property(OMACALENDAR_TEST_TARGETS DIRECTORY tests
                 PROPERTY BUILDSYSTEM_TARGETS)
    list(APPEND OMACALENDAR_WARNING_TARGETS ${OMACALENDAR_TEST_TARGETS})
  endif()
  foreach(target IN LISTS OMACALENDAR_WARNING_TARGETS)
    target_compile_options(${target} PRIVATE ${OMACALENDAR_WARNING_FLAGS})
  endforeach()
  if(TARGET omacalendar)
    target_compile_options(omacalendar PRIVATE ${OMACALENDAR_WARNING_FLAGS})
    if(OMACALENDAR_ENABLE_WERROR)
      # qmlcachegen can emit narrowing conversions in generated Qt code. Keep
      # project warnings fatal without treating this generated-code warning as
      # a release blocker.
      target_compile_options(omacalendar PRIVATE -Wno-error=conversion)
    endif()
  endif()
endif()

set(CPACK_PACKAGE_NAME "OmaCalendar")
set(CPACK_PACKAGE_VENDOR "OmaCalendar contributors")
set(CPACK_PACKAGE_CONTACT "https://github.com/brdweb/omacalendar/issues")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Local-first calendar for Omarchy Linux")
set(CPACK_PACKAGE_HOMEPAGE_URL "https://github.com/brdweb/omacalendar")
set(CPACK_PACKAGE_VERSION "${OMACALENDAR_FULL_VERSION}")
set(CPACK_PACKAGE_FILE_NAME
    "omacalendar-${OMACALENDAR_FULL_VERSION}-${CMAKE_SYSTEM_NAME}-${CMAKE_SYSTEM_PROCESSOR}")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE")
set(CPACK_GENERATOR "TGZ")
set(CPACK_SOURCE_GENERATOR "TGZ")
set(CPACK_SOURCE_IGNORE_FILES
  "/\\.git/"
  "/build[^/]*/"
  "/\\.cache/"
  "\\.user$"
  "~$"
)
include(CPack)
