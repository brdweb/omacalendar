# Command line

`omacalendarctl` talks to the OmaCalendar background service (`omacalendard`).
It ships with a man page (`man omacalendarctl`) and completions for bash, zsh
and fish.

## Everyday commands

```sh
omacalendarctl today                     # today's events
omacalendarctl next                      # next upcoming timed event
omacalendarctl agenda --days 14          # the next two weeks
omacalendarctl add "Lunch with Sam fri 12:30 #Work !15m @ Cafe"
omacalendarctl add "Trip to Denver Oct 3-6"   # no time: an all-day event
omacalendarctl search "dentist" --limit 10
omacalendarctl tasks                     # open tasks (--all includes completed)
omacalendarctl task-add "Buy milk" --due 2026-11-10 --time 18:00 --priority 2
omacalendarctl task-done <task-id>       # add --reopen to mark open again
omacalendarctl invitations               # pending invitations
omacalendarctl rsvp <event-id> accept    # accept | tentative | decline
omacalendarctl status                    # health, sync state, conflicts, ops
omacalendarctl import events.ics --duplicates skip
omacalendarctl export backup.ics --from 2026-01-01 --to 2026-12-31
omacalendarctl sync                      # sync every account and wait
omacalendarctl backup                    # save a copy of the database
omacalendarctl backup --copy-to ~/Backups/
```

`add` understands the same text as Quick add in the app (dates, times,
durations such as `for 45 min`, repeats such as `every weekday`, `@ location`,
`#Calendar` hints, and `!15m`/`!1h`/`!1d` reminder overrides). It saves to your
default calendar unless `#Calendar` or `--calendar ID` chooses another
(`omacalendarctl calendars.list` shows the IDs), and applies your default
reminder unless `!reminder` or `--no-reminder` is given.

`backup` writes a consistent copy of the calendar database to
`~/.local/share/omacalendar/backups/calendar-<UTC time>.sqlite3` (owner-only
permissions) and keeps the newest 5 there. `--copy-to PATH` also copies it to a
file or into a directory you choose; an existing file is never overwritten. The
backup does not contain passwords or sign-in tokens, which stay in your keyring;
see [BACKUP_AND_RECOVERY.md](BACKUP_AND_RECOVERY.md).

Add `--json` to any of these to get machine-readable output.

## Raw IPC calls

Any method from [IPC.md](IPC.md) can be called directly. The response is one
line of JSON on stdout; an error is printed as JSON on stderr with exit status 1.

```sh
omacalendarctl methods                   # what this service supports
omacalendarctl system.info
omacalendarctl events.search '{"query":"dentist"}'
omacalendarctl --watch system.subscribe '{"topics":["events","reminders"]}'
```

### Passwords and secrets

Never put a password or client secret on the command line: other local users
can read it from the process list, and your shell saves it in its history.
Give the parameters on stdin instead, with `-` (or `--params-stdin`):

```sh
read -rs password
printf '{"serverUrl":"https://dav.example.com/","username":"me","password":"%s"}' \
  "$password" | omacalendarctl accounts.addCalDav -
```

## Options

| Option | Meaning |
|---|---|
| `--timeout SECONDS` | How long to wait for a response (default 5, or 120 for `sync` and `backup`) |
| `--watch` | After the response, print notifications on stdout until interrupted |
| `--json` | JSON output for human commands |
| `--days N` | Days for `agenda` (default 7) or `next` (default 30) |
| `--calendar ID` | Calendar for `add`, `import`, or `export` |
| `--no-reminder` | Do not add the default reminder on `add` |
| `--attendee EMAIL` | Filter `search` by attendee email |
| `--from ISO` | Start date or timestamp bound for `search` or `export` |
| `--to ISO` | End date or timestamp bound for `search` or `export` |
| `--limit N` | Maximum results for `search` (default 50, capped at 200) |
| `--all` | Include completed tasks in `tasks` |
| `--list ID` | Task list ID for `tasks` or `task-add` |
| `--query TEXT` | Filter `tasks` by text |
| `--due YYYY-MM-DD` | Due date for `task-add` |
| `--time HH:MM` | Due time for `task-add` (requires `--due`) |
| `--priority 0-9` | Priority for `task-add` |
| `--repeat RRULE` | Recurrence rule string for `task-add` |
| `--notes TEXT` | Notes text for `task-add` |
| `--reopen` | Mark task open instead of completed in `task-done` |
| `--scope SCOPE` | Recurrence scope for `rsvp` (`series` or `occurrence`) |
| `--recurrence-id ID` | Occurrence ID for `rsvp` |
| `--duplicates POLICY` | Duplicate policy for `import` (`skip`, `copy`, or `replace`) |
| `--copy-to PATH` | For `backup`: also copy the backup to this file or directory |
| `-`, `--params-stdin` | Read JSON parameters from stdin |
| `--version` | Print the version |

If the service is not running, start it with
`systemctl --user start omacalendard`.
