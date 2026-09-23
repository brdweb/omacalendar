# Compatibility

| App version | IPC | Schema | Distribution |
|---|---:|---:|---|
| `2.2.1` | 2.4 | 5 | Current Omapak Flatpak and x86-64 Arch/Omarchy native release |
| `2.2.0` | 2.4 | 5 | Previous x86-64 Arch/Omarchy release |
| `2.1.0` | 2.3 | 4 | Previous Omapak Flatpak and x86-64 Arch/Omarchy release |
| `2.0.2` | 2.2 | 3 | Earlier Omapak Flatpak and x86-64 Arch/Omarchy release |
| `2.0.1` | 2.2 | 3 | Earlier Omapak Flatpak and x86-64 Arch/Omarchy release |
| `2.0.0` | 2.2 | 3 | Earlier x86-64 Arch/Omarchy release |
| `1.1.1` | 2.1 | 2 | Earlier Omapak Flatpak and x86-64 Arch/Omarchy release |
| `1.1.0` | 2.1 | 2 | Earlier x86-64 Arch/Omarchy release |
| `1.0.0` | 2.0 | 2 | Earlier x86-64 Arch/Omarchy release |

2.2.0 migrates the calendar database from schema 4 to 5 the first time its
daemon opens it, adding recurring task rules (`tasks.recurrence_rule`) and
durable task reminder jobs (`task_reminder_jobs` and indexes). The migration is
one-way: a 2.1.x daemon refuses a schema-5 database, so back up first if you
may need to go back (`omacalendarctl backup` makes a copy while the service
runs).

2.1.0 migrates the calendar database from schema 3 to 4 the first time its
daemon opens it, adding per-event colours and a reminder index. The migration
is one-way: a 2.0.x daemon refuses a schema-4 database, so back up first if you
may need to go back (`omacalendarctl backup` makes a copy while the service
runs).

2.0.0 and later migrate the calendar database from schema 2 to 3 the first
time their daemon opens it, including an existing Omapak profile. The migration
is one-way: an earlier daemon refuses a schema-3 database, so back up before
upgrading if you may need to go back (see
[backup and recovery](BACKUP_AND_RECOVERY.md)). Connected Google accounts are
asked to sign in again once, because 2.0.0 and later also request the
`calendar.freebusy` and `tasks` permissions.

Omapak Flatpak is the recommended official route on systems with Flatpak. It
has an isolated profile and Secret Service namespace
(`application=org.omacalendar.OmaCalendar`), so it neither reads nor migrates
the native profile or `application=omacalendar` credentials. Its sandbox daemon
is owned by a launcher invocation; synchronization and reminders run only while
that launcher remains running.

The native source tree's installer pins companion widget 1.2.0, qualified
with OmaCalendar 2.2.0/2.2.1 over IPC 2.4 (and compatible with 2.1.0 over IPC 2.3).
The widget supports IPC 2.0 and later 2.x daemons and shows the Tasks view when
the daemon offers IPC 2.2 or newer. It requires Omarchy 4.0.0 or newer and
Quickshell 0.3.1 or newer, and connects to the native socket-activated service.
The widget does not integrate with the Omapak sandbox daemon. See
[manual widget updates](INSTALL.md#native-only-optional-widget) for an existing
install. Previous releases retain their compatibility information in their
signed source tags.

Google Calendar uses the desktop browser for OAuth. Omapak intentionally omits
protected Google OAuth deployment values; Flatpak users must import their own
Google Desktop OAuth credentials JSON in **Accounts & settings** before
authorizing. Connected accounts need a functioning Secret Service keyring.
CalDAV recurrence and invitation capabilities depend on the server;
this-and-future RSVP is disabled. ICS subscriptions are read only. Personal is
a built-in local writable calendar.
