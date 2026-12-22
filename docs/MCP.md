# Local MCP server (`omacalendar-mcp`)

`omacalendar-mcp` is an optional, zero-dependency Python 3 stdio server that
lets local AI assistants talk to `omacalendard` through the same owner-only
IPC 2.x Unix socket as the desktop app, widget, and `omacalendarctl`.

## Security model

- **No direct database or credential access:** `omacalendar-mcp` never opens
  `calendar.sqlite3` or Secret Service. Only presentation DTOs cross IPC.
- **Read-only by default:** Without `--allow-writes`, mutating tools are not
  advertised and direct calls to them fail with an explicit read-only error.
- **Stdlib only:** Requires only Python 3 from the base system.

## Modes and options

```sh
omacalendar-mcp                 # read-only (default)
omacalendar-mcp --allow-writes  # enable event, task, reminder & sync writes
omacalendar-mcp --socket PATH   # custom daemon.sock path
omacalendar-mcp --timeout SEC   # IPC timeout (default 10)
```

## Tools

### Read-only (always enabled)

- `get_today`, `get_agenda`, `search_events`, `get_event`
- `list_calendars`, `list_invitations`
- `list_task_lists`, `list_tasks`
- `list_reminders`
- `query_freebusy`, `get_sync_status`

### Mutating (`--allow-writes` only)

- `create_event`, `update_event`, `delete_event`, `respond_invitation`
- `create_task`, `update_task`, `complete_task`, `delete_task`
- `snooze_reminder`, `dismiss_reminder`, `sync_all`

## Resources

- `omacalendar://today`
- `omacalendar://tasks/open`
- `omacalendar://status`

## Client configuration example

```json
{
  "mcpServers": {
    "omacalendar": {
      "command": "omacalendar-mcp",
      "args": []
    }
  }
}
```

Pass `["--allow-writes"]` in `args` only if you want the assistant to create,
edit, complete, or delete calendar events and tasks.
