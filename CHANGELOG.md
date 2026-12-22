# Changelog

All notable changes to OmaCalendar are recorded here. The project follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/) and will use Semantic
Versioning once public releases begin.

## [2.2.1] - 2026-12-22

A patch release preserving task due times across Google Tasks sync, Quick Add,
and the CLI, and improving task editor usability. IPC remains 2.4 and the
calendar database stays on schema 5.

### Changed

- Update the built-in companion widget installer pin to `omacalendar-widget`
  `v1.2.0` at commit `e69843c79b9875cf021b888197877d023beda13c`.

### Fixed

- Preserve local task `dueUtc` (when `dueDate` matches), `priority`, and
  `recurrenceRule` across Google Tasks uploads (`GoogleTaskSync::recordWrite` /
  `Database::completeTaskWrite`) and remote pulls (`Database::applyRemoteTasks`),
  clear stale `dueUtc` when Google changes `dueDate`, and rebuild task reminder
  jobs on `completeTaskWrite`.
- Save parsed time (`draft.startMinute`) as `dueUtc` in Quick Add `task:` mode
  (defaulting `dueDate` to today when a time is entered without a date) and
  resolve `#ListName` against writable task lists.
- Default `dueDate` to today in the display timezone when
  `omacalendarctl task-add --time` is invoked without `--due`.
- Submit `TaskEditor` when pressing Enter in the due-date or due-time field, and
  display a plain-text hint for Google Tasks lists explaining that time,
  priority, and repeat stay on this device.

## [2.2.0] - 2026-12-22

A feature release adding task parity and recurring tasks, meeting link
detection, in-app reminders and Quiet Hours, popover/context menu/command
palette UX, time-blocking, quick-add upgrades, an expanded `omacalendarctl`,
richer deep links, and an optional local MCP server. It moves the local IPC to
2.4 (additive) and the calendar database to schema 5.

### Upgrade notes

- The calendar database migrates from schema 4 to 5 the first time the 2.2.0
  daemon opens it, adding `tasks.recurrence_rule` and `task_reminder_jobs`. The
  migration is one-way: back up first if you may need to return to 2.1.x
  (`omacalendarctl backup`, or see docs/BACKUP_AND_RECOVERY.md).
- IPC 2.4 is additive. The companion widget and other 2.x clients keep working.

### Added

- Task parity and recurring tasks: due times, priorities, list visibility,
  subtasks with cycle checks, cross-list moves, local task list CRUD, task
  reminders, search filtering, undo/redo, and `RRULE` recurring tasks (spawning
  `nextTask` on completion).
- Meeting link detection for CalDAV (`CONFERENCE` and text/URL fallbacks) and
  ICS feeds, reminder join-link fallback, and configurable custom/Jitsi
  conference URL templates in the event editor and preferences.
- In-app Reminders tab in the activity panel (lazy-loaded), custom relative
  reminder offsets up to 366 days, editable/addable absolute reminders, task
  reminders with configurable hour, and Quiet Hours deferral.
- Consistent `AppDateField` date pickers across PDF export, ICS export, and
  recurrence end dates; renaming local calendars; editing ICS subscription
  display names, URLs, and refresh intervals.
- Event popover and right-click context menu with inline metadata glyphs
  (recurring, video call, guests) across timeline, chip, and agenda rows.
- Time-blocking: toggleable checkable due tasks in Day, Week, and Month views,
  dragging tasks from the Tasks panel onto Day/Week timelines, and "Schedule on
  calendar…" from the task editor.
- Navigation and power-user dialogs: Go to date (`G`, `Ctrl+G`), Command palette
  (`Ctrl+K`), timeline zoom (`Ctrl+=`/`Ctrl++`, `Ctrl+-`, `Ctrl+0`, and
  `Ctrl+Wheel`), and reusable event templates.
- Quick-add upgrades: `#calendar`/`/calendar` hints, `!reminder` overrides,
  `task:`/`todo:` mode toggle, extra relative phrases (`in N days/weeks/months`,
  `+Nd`/`+Nw`, `end of month`, `day after tomorrow`, `next week/month`), and
  Save now (`Ctrl+Enter`).
- Expanded `omacalendarctl` (`next`, `search`, `tasks`, `task-add`, `task-done`,
  `invitations`, `rsvp`, `status`, `import`, `export`, plus default reminder
  parity and `--no-reminder` on `add`) with updated man page, completions, and
  [CLI.md](docs/CLI.md).
- Richer `omacalendar://` deep links (`quick-add`, `tasks`, `reminders`,
  `date/YYYY-MM-DD`, `date/today`, `search?q=...`, `view/<name>`) and desktop
  entry actions for Quick Add, Tasks, and Go to Today.
- Optional, read-only-by-default zero-dependency Python stdio MCP server
  (`omacalendar-mcp`, `--allow-writes` opt-in) documented in
  [MCP.md](docs/MCP.md).

### Changed

- Pin the desktop installer and `omacalendar-widgetctl` to companion widget
  v1.0.0 at commit `631312a96da2a81b3e147b368f1b0b981a939629`. Existing managed
  installs can be updated by following the
  [manual restore and reinstall steps](docs/INSTALL.md#optional-widget).

## [2.1.0] - 2026-11-13

A feature and hardening release. It moves the local IPC to 2.3 (additive) and
the calendar database to schema 4.

### Upgrade notes

- The calendar database migrates from schema 3 to 4 the first time the 2.1.0
  daemon opens it. The migration is one-way: back up first if you may need to
  return to 2.0.x (`omacalendarctl backup`, or see
  docs/BACKUP_AND_RECOVERY.md).
- New ICS subscriptions start with alerts muted; existing subscriptions keep
  their setting.
- IPC 2.3 is additive. The widget and other 2.x clients keep working.

### Added

- Per-event colours: choose one in the event editor next to the calendar, or
  keep the calendar's. Google calendars offer Google's 11 event colours, CalDAV
  stores the RFC 7986 `COLOR` property, and subscriptions show a feed's colours.
- Plain-language errors with the next step: the error banner says what went
  wrong (sign in again, check the password, unlock the keyring, check the
  connection), offers the matching button, keeps the technical text under
  Details and can be dismissed. Connection failures tell a missing server, a
  TLS problem, a timeout and being offline apart.
- A clearer account setup: setup errors stay until dismissed; Google sign-in
  shows that it is waiting for the browser, can be cancelled and reports a
  timeout; the CalDAV form has labels, a show-password toggle and server
  addresses for Fastmail, iCloud, Nextcloud and Radicale.
- A date picker for event, task and search dates that starts on your first day
  of the week and works from the keyboard (Alt+Down), and time entry that
  follows your 12/24-hour preference and accepts `9`, `9:30`, `9am`, `9:30 pm`.
- Configurable default reminders for timed and all-day events, with a
  per-calendar override.
- Copy, cut and paste events with Ctrl+C, Ctrl+X and Ctrl+V.
- View preferences: Saturday as the first day of the week, hide weekends, hide
  events you declined, and a week view of 2 to 6 days.
- A first-run welcome card, and a separate card with Reconnect when the
  calendar service is not running.
- `webcal://` and `webcals://` links open the subscription form pre-filled
  (nothing is subscribed until you confirm), and `.ics` files can be dropped
  onto the window to import them.
- Back up while running: Settings → Preferences → Back up now, or
  `omacalendarctl backup [--copy-to PATH]`. Backups are owner-only and the
  newest 5 are kept; keyring credentials are not included.
- Keyboard shortcuts for settings (Ctrl+,), sync (Ctrl+R, F5), import (Ctrl+O)
  and quit (Ctrl+Q), Ctrl+Enter or Ctrl+S to save in the editors, and a
  shortcut sheet (?). Closing an editor with unsaved changes asks first.
- `omacalendarctl today`, `agenda`, `add`, `sync`, `backup` and `methods`, with
  `--json`, `--timeout`, `--watch` and `--version`, a man page, and bash, zsh
  and fish completions.
- Translations are compiled in and loaded for the system locale; counts use
  real plural forms and dates follow the locale's order and names.
- The calendar colour palette follows the active Omarchy theme.
- User guides for troubleshooting (keyring and service), Google sign-in,
  CalDAV setup, keyboard shortcuts and per-provider features.
- IPC 2.3: `system.backup`; event `color`; `privateNetwork` in
  `accounts.addIcs` and `ics.status`; error codes `authorization_timeout`,
  `private_network_redirect_blocked`, `host_not_found`, `tls_error`,
  `timeout`, `network_unavailable` and `connection_refused`.

### Fixed

- Recurring events from Outlook and Exchange that name a Windows time zone
  (such as `Pacific Standard Time`) or a zone defined only by the calendar's
  own VTIMEZONE keep deleted occurrences deleted and place extra dates at the
  right time; edited series keep their wall-clock time across daylight-saving
  changes.
- Editing a Google recurring event no longer brings back occurrences excluded
  with a time zone or as all-day dates, and turning a Google series into a
  single event now removes the repeat rule on Google too.
- Meetings you organize no longer appear in your invitations.
- All-day reminders move to the new local midnight when the system time zone
  changes, without repeating reminders already shown, and recurring events
  without an end keep reminding instead of stopping about two years after
  their last edit.
- An event schedules at most 10 distinct alarms, offsets are limited to a year
  (fixing an integer overflow) and each calendar to 20,000 pending reminders,
  so a hostile feed cannot flood the database.
- Notification titles show event names literally ("Tom & Jerry", not
  "Tom &amp; Jerry"), and notification actions open the browser outside the
  service's sandbox.
- Quick add no longer misreads absurdly long durations.
- Screen readers announce URL fields, colour swatches, Year view month headers
  and check, spin and combo boxes by name.

### Security

- The background service runs with a system-call filter, W^X memory
  protection and a read-only `/usr` and `/etc`.
- CalDAV requests have an overall time limit; Google API requests no longer
  follow redirects to other hosts; an unfinished Google sign-in closes its
  local callback port after 10 minutes; a client that stops reading the
  daemon socket is disconnected once 8 MiB is queued for it.
- ICS feeds on local-network addresses are flagged, and a feed that redirects
  from another host onto such an address is refused.
- The app opens a Google sign-in link only when it is an HTTPS page on
  `accounts.google.com`, and notes fields are always plain text.
- `omacalendarctl` reads parameters from stdin (`-` or `--params-stdin`), so
  passwords no longer have to appear in the process list or shell history.
- Every pull request now runs the AddressSanitizer/UndefinedBehaviorSanitizer
  suite and libFuzzer targets for the iCalendar, CalDAV XML, Google, IPC and
  quick-add parsers.

## [2.0.2] - 2026-10-12

A security hardening update. No IPC, schema, packaging, or feature change.

### Fixed

- Reject iCalendar resources with excessive component nesting or component
  counts before parsing, and traverse event components without recursion.
- Create private fallback runtime directories and reject unsafe existing
  directories or symlinks before desktop instance locking and activation.

## [2.0.1] - 2026-09-30

A companion-widget update. No IPC, schema, or feature change in the app.

### Changed

- The in-app widget installer and `omacalendar-widgetctl` install the
  companion widget 0.2.0 instead of 0.1.0, pinned to the commit of the signed
  `v0.2.0` widget tag. Widget 0.2.0 adds a Tasks view for this app's IPC 2.2
  and connects once the calendar service starts after the Omarchy shell. An
  existing widget keeps working; to move it to 0.2.0, restore the Omarchy
  clock, install the widget again, and restart the shell
  (`omarchy restart shell`).

## [2.0.0] - 2026-09-29

A feature release: tasks, guests' availability, undo, printing and a reworked
desktop UI, on a faster daemon. It moves the local IPC to 2.2 (additive) and
the calendar database to schema 3.

### Upgrade notes

- The calendar database migrates from schema 2 to 3 the first time the 2.0.0
  daemon opens it. The migration is one-way; back up first if you may need to
  return to 1.1.1 (see docs/BACKUP_AND_RECOVERY.md).
- Connected Google accounts are asked to sign in again once: the app now also
  requests the `calendar.freebusy` and `tasks` permissions (OAuth scope
  version 4).
- IPC 2.2 is additive. Clients written for 2.0 or 2.1, including the widget,
  keep working and can discover the new methods through `system.info`.

### Added

- Tasks. A Tasks panel (Ctrl+Shift+T) groups to-dos into Overdue, Today,
  Upcoming, No date and Completed, with quick add, a task editor, a due count
  in the sidebar and open tasks listed in the agenda on their due day. Every
  installation has a device-only Tasks list; CalDAV to-do collections (VTODO)
  and Google Tasks lists sync both ways (#59, #70, #71, #72). CalDAV writes are
  conditional and merge with concurrent server changes; Google Tasks keeps the
  last write.
- Guests' availability in the event editor: a busy bar per guest across
  working hours, and "Find next free time" to move the event to the next slot
  everyone checked is free. Your own busy time is computed locally; other
  guests are looked up through a connected Google account (#54, #68).
- Undo and redo for event edits, with an Undo toast (#53).
- A second time zone column beside the day and week timelines (#55).
- Search by time range and guest, with highlighted matches and a jump to the
  result's date (#58).
- Reminder notifications offer Join for events with a video call and
  "Remind at start" (#56).
- Print (Ctrl+P) saves a date range as a PDF, as a day-by-day list or as month
  grids (#60).
- Event attachments are listed in the editor, and Google events can get a
  Google Meet link (#61).
- A structured recurrence editor that keeps rules it cannot show (#47).
- Guest chips with address suggestions from cached events, and RSVP status
  (#48).
- Natural-language quick add, such as "Dentist tomorrow 3pm @ Main St Clinic"
  (#49).
- A year heat-map, ISO week numbers, and dragging between the all-day lane
  and the timeline (#50).
- Per-account sync status in the sidebar, with reachable Conflicts and Sync
  tabs (#51).
- Keyboard move and resize of events, view-change announcements for screen
  readers, and contrast-safe event text (#52).
- IPC 2.2 methods: `settings.getMany`, `stats.dailyCounts`,
  `contacts.suggest`, `freebusy.query`, `sync.setInteractive`,
  `taskLists.list`/`setEnabled` and `tasks.list`/`create`/`update`/`remove`,
  plus the `events.search` `attendee` parameter, `events.get` `attachments`,
  `addConference` on `events.create`/`events.update`, and the
  `events.freeBusy` and `tasks.changed` notifications (see docs/IPC.md).
- A report-only desktop view benchmark (see docs/PERFORMANCE.md).

### Changed

- The desktop app keeps only the visible calendar view alive and finds each
  day's events through a per-day index built once per change, instead of
  every day cell in every view scanning all loaded events. With 5,000 loaded
  events, applying one changed event drops from about 1.7 s to under 60 ms.
- Change notifications reload only the lists they affect, and preferences
  load in one request. A delivered reminder no longer reloads anything.
- The desktop app requests event pages only for calendars visible in the active
  calendar set; hiding all calendars clears the view without an IPC query (#42).
- The activity panel, settings and search lists update the rows that changed
  instead of rebuilding, so they keep their scroll position and focus.
- Timelines remember their scroll position, view switches are smoother and
  the agenda is virtualized (#46).
- Google and CalDAV poll every 2 minutes while the app is in use, 5 minutes
  otherwise and 10 on battery, and sync after resume or reconnect (#57).
- The calendar database keeps temporary data in memory, uses a larger page
  cache and memory-mapped reads, and refreshes its query statistics on close.
- Bound historical recurring-series reads by their last occurrence, with a
  schema-3 backfill, indexed exception identities, and a revision-aware
  per-series expansion cache (#41).
- Remote sync responses commit in bounded chunks so widget IPC stays
  responsive during large Google, CalDAV, and ICS imports; sync cursors and
  coverage advance only after the last chunk, and notifications are coalesced.
- CalDAV collections that accept only to-dos are no longer listed as event
  calendars.

### Fixed

- The desktop app reads every page of a date range from the calendar
  service. Previously it showed only the first 500 events, so a busy year
  view or a month with several shared calendars silently lost the rest. A
  page that arrives for a range the user has already navigated away from is
  now discarded instead of overwriting the current view (#33).
- The year view counts an event on every day it covers, matching the month
  and agenda views, instead of only on its start date, so multi-day events
  and overnight events no longer leave their later days looking empty (#34).
- Yearly `stats.dailyCounts` accommodates realistic recurrence volumes
  without silently truncating counts or rejecting valid 366-day ranges (#43).
- The activity panel loads queued operations and conflicts on connection, then
  refreshes each list when its daemon notification arrives (#64).
- Dragging an event in the month view no longer throws a ReferenceError.

## [1.1.1] - 2026-09-22

### Fixed

- All-day events that arrive with an inclusive end date (`DTEND`/`end.date`
  equal to the start date, as some subscribed Google calendars publish) are
  normalized to the exclusive next-day end the rest of the app assumes. The
  Google and iCalendar read paths both repair the span, storage rejects an
  inclusive span from any caller, and an existing cache is repaired when the
  daemon next opens it, so affected events reappear without a resync. An
  iCalendar payload with a backwards all-day span no longer fails to parse as
  a whole.

## [1.1.0] - 2026-09-19

### Changed

- Make the native x86-64 Arch package the sole supported binary distribution.
  Stop producing the generic binary archive, Debian package, Flatpak bundle,
  and AUR recipes; retain source/documentation archives, checksums, the exact
  Arch payload SBOM, and attestations.
- Reminders whose trigger time is more than two hours past and whose occurrence
  already started are dismissed silently instead of delivered. Adding a
  calendar whose history carries old reminders, or restarting the daemon after
  downtime, no longer floods the notification center. Reminders for still
  upcoming occurrences are delivered as catch-up once the daemon returns.
- Per-calendar "Mute alerts" now also silences reminder notifications for that
  calendar; previously it muted invitation notifications only.
- Invitation notifications cover recent invitations only: updates and
  cancellations to invitations whose occurrence ended more than 48 hours ago
  are imported silently, including history pulled in by the yearly backfill
  after a new calendar is added.
- Invitation baselines are persisted durably, so invitation changes that
  arrive while the daemon is offline still notify after a restart instead of
  being swallowed by the startup baseline.
- More than five simultaneous invitation notifications collapse into a single
  digest notification instead of arriving as separate toasts.

### Added

- `invitations.list` reports `upcomingTotal` and `pastTotal` bucket counts so
  clients can summarize the invitation backlog (see docs/IPC.md).
- "Mute alerts (reminders & invitations)" can be set while creating a local
  calendar.
- Dedicated `localprovider_test` target covering the device-only provider's
  capabilities, status, durable remove acknowledgement and account filtering.

### Fixed

- Desktop UI: inline connection feedback on the Google, CalDAV and ICS forms,
  a cached-data sync indicator, actionable empty states in the day, week and
  month views, keyboard support for month-grid and agenda date cells, a
  keyboard alternative for calendar reordering, initial focus handling for the
  month overflow popup, theme tokens for spacing and corner radii, unified
  date/time formatting, responsive window minimums, and consistent icon
  glyphs with subtle transitions.
- Correct the documented calendar-move contract: event series and individual
  occurrences can move between writable calendars, and cross-account or
  cross-provider moves require confirmation. This-and-future moves remain
  unsupported.

## [1.0.0] - 2026-09-09

- First stable release for current x86-64 Arch/Omarchy.
- Full-month mini-calendar event indicators and calendar set ordering.
- Persisted calendar visibility and sidebar filtering by selected calendar set.
- Silent initial invitation import with notifications for later arrivals.
- Clear identification of the built-in local Personal calendar.
- Companion widget supports read-only event details and direct app activation.
- Simplified public documentation and Arch-only installation.

## [1.0.0-rc.5] - 2026-09-09

### Fixed

- Install Flatpak build tools using Ubuntu's signed distribution sources so an
  inconsistent unrelated Chrome repository on hosted runners cannot block the
  release. Package signature and checksum verification remain enabled.

### Changed

- Create a fresh candidate after RC4's signed package build stopped at an
  upstream APT index checksum mismatch. Preserve its signed tag and evidence.
  Application behavior, IPC and schema are unchanged; candidate versions and
  final artifacts receive fresh qualification. Widget RC4 remains independent.

## [1.0.0-rc.4] - 2026-09-09

### Fixed

- Keep standard dialogs and buttons on the application theme so import, export
  and confirmation text remains readable in dark desktop themes.

- Preserve selected occurrence dates and existing overrides when recurring
  events receive partial edits; prevent duplicate floating instances.
- Preserve all-day and floating CalDAV time kinds, recurrence wire identities,
  acknowledgments, and client references across repeated edits and restart.
- Continue restoring healthy CalDAV accounts when another account's legacy
  cache cannot be refreshed; report the failure on the affected account.
- Wait for asynchronous Omarchy plugin discovery during widget installation
  and restoration, retaining rollback if the shell does not become ready.
- Resolve competing edits using real modification times; retain ambiguous
  conflicts and prevent sync bookkeeping from changing edit chronology.
- Preserve the selected local date west of UTC and expose accessible event
  names and descriptions in Agenda and search results.

### Added

- Isolated installed-desktop, Secret Service, notification, socket, Radicale,
  Nextcloud, floating-recurrence, and expanded upgrade/recovery acceptance tests.
- Evidence distinguishing failed RC3 artifacts from verified source fixes and
  the remaining exact-candidate/provider/desktop release gates.

## [1.0.0-rc.3] - 2026-09-08

### Fixed

- Align the Flatpak SPDX inventory with the actual distributed bundle. RC2
  described 61 locale files from its build stage that separate-locale export
  omitted from the bundle; RC3 requires exact downloaded file-set/hash checks.
- Use GitHub-safe Debian asset filenames such as
  `omacalendar_1.0.0-rc.3-1_amd64.deb`, retaining internal Debian version
  `1.0.0~rc.3-1` and its correct prerelease ordering. No local rename is needed.

### Changed

- Prepare a fresh app/widget RC3 pair with new builds, documentation, checksums,
  and attestations. Preserve RC1/RC2 tags and records; no old artifact is renamed
  or promoted to RC3. Runtime logic, IPC, schema, and owner gates are unchanged.

## [1.0.0-rc.2] - 2026-09-08

### Changed

- Replace the paired RC1 preparation with app `1.0.0-rc.2` and widget
  `0.1.0-rc.2` before owner artifact delivery. GitHub could not verify the
  widget RC1 tagger email; the existing signed RC1 tags remain unchanged.
- Update candidate versions, package filenames, and documentation only;
  runtime implementation and pending stable acceptance gates are unchanged.
  RC2 artifacts must be rebuilt and independently verified under their new tags.

## [1.0.0-rc.1] - 2026-09-08

### Added

- Native Ubuntu 26.04 amd64 `.deb` and an installable Flatpak bundle alongside
  the native Arch package, with independent build and installation checks.
- A stable-release preparation plan, exact-candidate acceptance record, and
  owner test checklist; candidate drafts keep pending stable gates visible.
- Installation, update, backup, removal, and sandbox documentation for each
  package format, delivered with the candidate artifacts.

### Changed

- Flatpak uses isolated data, application-instance and daemon sockets, and
  keyring identities. The native Omarchy widget continues to use the native
  daemon; sandbox and native profiles are separate.
- Release automation assembles all package formats before making a draft
  available. Stable tagging still requires completed acceptance evidence.
- Correct the minimum Qt requirement to 6.9: the OAuth implementation already
  used APIs introduced in that version. The `.deb` targets Ubuntu 26.04;
  Debian 13 and Ubuntu 24.04 users should use Flatpak.

## [1.0.0-beta.1] - 2026-09-06

### Added

- IPC 2 stability and deprecation policy in `docs/IPC.md`, documenting
  compatibility guarantees, deprecation notice, and removal criteria for the
  cross-repository protocol.
- Translatable user-facing strings: every QML view/component and the desktop
  app's C++ status/error surface now route through `qsTr()`/`tr()`, and an
  optional `lupdate_ts` CMake target (requires `qt6-tools`) regenerates
  `src/app/translations/omacalendar_en.ts`. English-only UI, no behavior
  change; no catalogue is shipped or loaded yet.
- `docs/DESIGN_TASKS_SCHEMA.md`: a design record answering whether tasks
  (`VTODO`) fit schema 2. Recommends a sibling `tasks` table, added the same
  way existing additive schema-2 repairs are, so a first tasks release would
  not need a migration. No implementation.
- A checksummed native Arch package for current Omarchy, deterministic source
  and binary archives, an SPDX SBOM, and GitHub provenance/SBOM attestations.
- Privacy-safe release screenshots, focused beta issue forms, and a public
  Google OAuth verification package under the canonical OmaCalendar identity.

### Changed

- Release builds inject the public Google Desktop OAuth client configuration
  from protected CI inputs without committing or logging it; source builds
  remain credential-free.
- Installed documentation now preserves the repository's `docs/` layout and
  includes the beta install, Google testing, recovery, release, and uninstall
  guides referenced by the packaged README.

### Fixed

- ICS subscription refreshes and imports retain the complete recurrence set
  (RRULE, RDATE, EXDATE, and EXRULE), including folded properties and RDATE-only
  events, across export and restart without duplicating complete feed bodies.
- Dense-calendar widget snapshots first query a one-day Up Next window, with
  the same 45-day fallback for sparse calendars, avoiding unnecessary event
  hydration while preserving ongoing-event and lookahead boundary behavior.
- Google authorization now completes code exchange with PKCE-S256, persists
  refresh tokens in Secret Service, discovers calendars, and reconnects after
  daemon restart with the packaged Desktop client configuration.
- Release install/uninstall validation now covers the packaged
  `omacalendar-widgetctl` integration helper as well as the app, daemon, CLI,
  desktop metadata, and user units.

### Security

- Sensitive account, provider, and event fields are excluded from generic IPC
  errors, diagnostics, and presentation-only widget snapshots.
- Bound recurrence enumeration and index exception lookup; reject incomplete
  expansions before replacing cached occurrences.
- Store CalDAV resource payloads once per resource, and enforce cumulative
  response, request, and unique-resource limits across synchronization.
- Stream ICS responses within the size limit and reject cross-origin redirects.
- Render provider text literally, restrict external event links to HTTP(S),
  and default new notification preferences to generic text.
- Pin the app's widget installer to the reviewed beta tag and exact commit.
- Enable full ELF RELRO and make package verification instructions abort on
  checksum or provenance failure.

## [1.0.0-alpha] - 2026-08-30

### Added

- A concise installation, first-run, everyday-use, data, and troubleshooting
  guide for alpha testers.
- A systemd user socket keeps the local IPC endpoint available and starts the
  daemon on demand, allowing the independently released widget to read cached
  calendar data without the desktop application running.
- Calendar settings can permanently delete custom local calendars and owned,
  non-primary Google calendars after confirmation.
- Writable calendars can be assigned as the shared default for new events in
  both the desktop application and widget.
- Initial local daemon, SQLite cache, IPC client/server, Qt Quick application,
  CalDAV adapter, Google Calendar adapter, recurrence support, and test suite.
- Development-version suffix so unreleased builds cannot be confused with a
  published package.
- GCC/Clang, sanitizer, formatting, QML lint, dependency, and secret-scanning
  workflow definitions.
- Prefix-aware systemd unit generation, desktop/MIME/URI registration, branded
  icon, AppStream metadata, CPack configuration, and source/binary AUR templates.
- Release archive, SHA-256, SPDX SBOM, and signed-attestation scaffolding.
- Public security, support, contribution, privacy, recovery, compatibility,
  release, and uninstall documentation.
- An app-only `1.0.0-alpha` prerelease track and explicit non-production
  acceptance record; the optional widget retains an independent release path.

### Fixed

- Google OAuth now requests narrow calendar-management access, migrates existing
  accounts to a one-time reauthorization prompt, and replaces raw insufficient-
  scope deletion failures with actionable guidance.
- Calendar detail cards are compact, expose colors only from an on-demand
  palette, and use drag-and-drop ordering with a floating preview and labeled
  before/after insertion target instead of numeric position fields.
- The ambiguous "Ignore provider alerts" option is now labeled "Mute invitation
  alerts" and explains that event reminders remain enabled.
- Calendar settings now use one clearly labeled default-calendar selector and
  consistently spaced preference groups instead of per-calendar default buttons.
- Desktop launches now route into the existing OmaCalendar process, restore its
  window, and request focus instead of opening duplicate application windows.
- Invalid or deleted default-calendar preferences now resolve to an available
  writable calendar, preferring the Google primary calendar.
- Google deletion tombstones are no longer presented as blank calendars.

### Changed

- Rebaselined the app roadmap around a feature-complete 1.0 desktop application
  while moving the Quickshell companion to its own project release plan.
- IPC notifications now honor per-connection topic subscriptions and reset
  subscription state on reconnect.
- Release candidates now preserve semantic prerelease suffixes in binaries,
  archives, AppStream metadata, changelogs, and draft GitHub releases.

- Route desktop-launched local `.ics` files into the validated import-preview
  workflow instead of silently ignoring the registered MIME handler.
- Force the widget to refresh ephemeral sync/auth/offline status when the
  daemon revision is otherwise unchanged.
- Avoid retaining mutable IPC receive-buffer iterators across re-entrant request
  routing, with focused disconnect and framing regressions.
- Discard truncated client frames across reconnects and cancel obsolete retry
  timers once a replacement IPC connection succeeds.

### Security

- Release automation scans committed and candidate content for secret patterns
  and emits verifiable build provenance for tagged release candidates. The
  separately documented historical OAuth incident remains a pre-tag gate.

[Unreleased]: https://github.com/brdweb/omacalendar/compare/v2.0.2...HEAD
[2.0.2]: https://github.com/brdweb/omacalendar/compare/v2.0.1...v2.0.2
[2.0.1]: https://github.com/brdweb/omacalendar/compare/v2.0.0...v2.0.1
[2.0.0]: https://github.com/brdweb/omacalendar/compare/v1.1.1...v2.0.0
[1.1.1]: https://github.com/brdweb/omacalendar/compare/v1.1.0...v1.1.1
[1.1.0]: https://github.com/brdweb/omacalendar/compare/v1.0.0...v1.1.0
[1.0.0]: https://github.com/brdweb/omacalendar/compare/v1.0.0-rc.5...v1.0.0
[1.0.0-rc.5]: https://github.com/brdweb/omacalendar/compare/v1.0.0-rc.4...v1.0.0-rc.5
[1.0.0-rc.4]: https://github.com/brdweb/omacalendar/compare/v1.0.0-rc.3...v1.0.0-rc.4
[1.0.0-rc.3]: https://github.com/brdweb/omacalendar/compare/v1.0.0-rc.2...v1.0.0-rc.3
[1.0.0-rc.2]: https://github.com/brdweb/omacalendar/compare/v1.0.0-rc.1...v1.0.0-rc.2
[1.0.0-rc.1]: https://github.com/brdweb/omacalendar/compare/v1.0.0-beta.1...v1.0.0-rc.1
[1.0.0-beta.1]: https://github.com/brdweb/omacalendar/compare/v1.0.0-alpha...v1.0.0-beta.1
[1.0.0-alpha]: https://github.com/brdweb/omacalendar/releases/tag/v1.0.0-alpha
