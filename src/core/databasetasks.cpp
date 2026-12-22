// Task lists and tasks. Kept apart from the event storage in database.cpp:
// tasks have no recurrence, reminders or outbox, so writes owed to a
// provider are tracked on the task row itself (pending_operation).

#include <QJsonDocument>
#include <QSet>
#include <QSqlError>
#include <QSqlQuery>
#include <QVariant>
#include <algorithm>

#include "core/database.h"
#include "core/database_p.h"

namespace omacalendar {

using namespace detail;

namespace {

constexpr int kMaximumTaskQueryLimit = 5000;

void setError(QString* errorMessage, const QString& message) {
  if (errorMessage != nullptr) {
    *errorMessage = message;
  }
}

const QString kTaskListColumns = QStringLiteral(
    "l.id, l.account_id, l.remote_id, l.name, l.color, l.read_only, l.enabled, "
    "l.position, l.sync_token, l.capabilities_json, l.last_sync_at, a.provider");

const QString kTaskColumns = QStringLiteral(
    "id, list_id, remote_id, uid, etag, title, notes, due_date, due_utc, completed, "
    "completed_at, priority, recurrence_rule, parent_id, position, raw_payload, "
    "raw_format, dirty, deleted, pending_operation, local_revision, created_at, "
    "updated_at");

QString escapeLike(const QString& input) {
  QString out;
  out.reserve(input.size());
  for (const QChar ch : input) {
    if (ch == QLatin1Char('\\') || ch == QLatin1Char('%') || ch == QLatin1Char('_')) {
      out.append(QLatin1Char('\\'));
    }
    out.append(ch);
  }
  return out;
}

void mergeGoogleLocalFields(const Task& existing, Task* incoming) {
  if (incoming == nullptr ||
      incoming->rawFormat != QStringLiteral("google-tasks-json")) {
    return;
  }
  if (!incoming->dueUtc.isValid() && incoming->dueDate.isValid() &&
      existing.dueUtc.isValid() && incoming->dueDate == existing.dueDate) {
    incoming->dueUtc = existing.dueUtc;
  }
  if (incoming->priority == 0 && existing.priority > 0) {
    incoming->priority = existing.priority;
  }
  if (incoming->recurrenceRule.isEmpty() && !existing.recurrenceRule.isEmpty()) {
    incoming->recurrenceRule = existing.recurrenceRule;
  }
}

TaskReminderJob taskReminderFromQuery(const QSqlQuery& query) {
  TaskReminderJob reminder;
  reminder.id = query.value(QStringLiteral("id")).toLongLong();
  reminder.taskId = query.value(QStringLiteral("task_id")).toString();
  reminder.fingerprint = query.value(QStringLiteral("fingerprint")).toString();
  reminder.fireAt = dateTimeFromIso(query.value(QStringLiteral("fire_at")).toString());
  reminder.snoozedUntil =
      dateTimeFromIso(query.value(QStringLiteral("snoozed_until")).toString());
  reminder.state = query.value(QStringLiteral("state")).toString();
  reminder.taskRevision = query.value(QStringLiteral("task_revision")).toLongLong();
  reminder.claimedAt =
      dateTimeFromIso(query.value(QStringLiteral("claimed_at")).toString());
  reminder.leaseExpiresAt =
      dateTimeFromIso(query.value(QStringLiteral("lease_expires_at")).toString());
  reminder.deliveredAt =
      dateTimeFromIso(query.value(QStringLiteral("delivered_at")).toString());
  return reminder;
}

TaskList taskListFromQuery(const QSqlQuery& query) {
  TaskList list;
  list.id = query.value(0).toString();
  list.accountId = query.value(1).toString();
  list.remoteId = query.value(2).toString();
  list.name = query.value(3).toString();
  list.color = query.value(4).toString();
  list.readOnly = query.value(5).toBool();
  list.enabled = query.value(6).toBool();
  list.position = query.value(7).toInt();
  list.syncToken = query.value(8).toString();
  list.capabilities = parseObject(query.value(9).toString());
  list.lastSyncAt = dateTimeFromIso(query.value(10).toString());
  list.capabilities.insert(QStringLiteral("provider"), query.value(11).toString());
  return list;
}

Task taskFromQuery(const QSqlQuery& query) {
  Task task;
  task.id = query.value(0).toString();
  task.listId = query.value(1).toString();
  task.remoteId = query.value(2).toString();
  task.uid = query.value(3).toString();
  task.etag = query.value(4).toString();
  task.title = query.value(5).toString();
  task.notes = query.value(6).toString();
  task.dueDate = QDate::fromString(query.value(7).toString(), Qt::ISODate);
  task.dueUtc = dateTimeFromIso(query.value(8).toString());
  task.completed = query.value(9).toBool();
  task.completedAt = dateTimeFromIso(query.value(10).toString());
  task.priority = query.value(11).toInt();
  task.recurrenceRule = query.value(12).toString();
  task.parentId = query.value(13).toString();
  task.position = query.value(14).toString();
  task.rawPayload = query.value(15).toString();
  task.rawFormat = query.value(16).toString();
  task.dirty = query.value(17).toBool();
  task.deleted = query.value(18).toBool();
  task.pendingOperation = query.value(19).toString();
  task.localRevision = query.value(20).toLongLong();
  task.createdAt = dateTimeFromIso(query.value(21).toString());
  task.updatedAt = dateTimeFromIso(query.value(22).toString());
  return task;
}

}  // namespace

bool Database::ensureTaskSchema(QString* errorMessage) {
  const QStringList statements = {
      QStringLiteral(R"SQL(
        CREATE TABLE IF NOT EXISTS task_lists (
          id TEXT PRIMARY KEY,
          account_id TEXT NOT NULL REFERENCES accounts(id) ON DELETE CASCADE,
          remote_id TEXT NOT NULL DEFAULT '',
          name TEXT NOT NULL,
          color TEXT NOT NULL DEFAULT '#9ece6a',
          read_only INTEGER NOT NULL DEFAULT 0,
          enabled INTEGER NOT NULL DEFAULT 1,
          position INTEGER NOT NULL DEFAULT 0,
          sync_token TEXT NOT NULL DEFAULT '',
          capabilities_json TEXT NOT NULL DEFAULT '{}',
          last_sync_at TEXT NOT NULL DEFAULT ''
        )
      )SQL"),
      QStringLiteral(R"SQL(
        CREATE UNIQUE INDEX IF NOT EXISTS task_lists_remote_id_unique
        ON task_lists(account_id, remote_id) WHERE remote_id <> ''
      )SQL"),
      QStringLiteral(R"SQL(
        CREATE TABLE IF NOT EXISTS tasks (
          id TEXT PRIMARY KEY,
          list_id TEXT NOT NULL REFERENCES task_lists(id) ON DELETE CASCADE,
          remote_id TEXT NOT NULL DEFAULT '',
          uid TEXT NOT NULL DEFAULT '',
          etag TEXT NOT NULL DEFAULT '',
          title TEXT NOT NULL DEFAULT '',
          notes TEXT NOT NULL DEFAULT '',
          due_date TEXT NOT NULL DEFAULT '',
          due_utc TEXT NOT NULL DEFAULT '',
          completed INTEGER NOT NULL DEFAULT 0,
          completed_at TEXT NOT NULL DEFAULT '',
          priority INTEGER NOT NULL DEFAULT 0,
          recurrence_rule TEXT NOT NULL DEFAULT '',
          parent_id TEXT NOT NULL DEFAULT '',
          position TEXT NOT NULL DEFAULT '',
          raw_payload TEXT NOT NULL DEFAULT '',
          raw_format TEXT NOT NULL DEFAULT '',
          dirty INTEGER NOT NULL DEFAULT 0,
          deleted INTEGER NOT NULL DEFAULT 0,
          pending_operation TEXT NOT NULL DEFAULT ''
            CHECK(pending_operation IN ('','create','update','remove')),
          local_revision INTEGER NOT NULL DEFAULT 0,
          created_at TEXT NOT NULL,
          updated_at TEXT NOT NULL
        )
      )SQL"),
      QStringLiteral(R"SQL(
        CREATE UNIQUE INDEX IF NOT EXISTS tasks_remote_id_unique
        ON tasks(list_id, remote_id) WHERE remote_id <> ''
      )SQL"),
      QStringLiteral(R"SQL(
        CREATE INDEX IF NOT EXISTS tasks_open_due_index
        ON tasks(list_id, completed, due_date) WHERE deleted=0
      )SQL"),
      QStringLiteral(R"SQL(
        CREATE INDEX IF NOT EXISTS tasks_pending_index
        ON tasks(list_id) WHERE pending_operation <> ''
      )SQL"),
      QStringLiteral(R"SQL(
        CREATE TABLE IF NOT EXISTS task_reminder_jobs (
          id INTEGER PRIMARY KEY AUTOINCREMENT,
          task_id TEXT NOT NULL REFERENCES tasks(id) ON DELETE CASCADE,
          fingerprint TEXT NOT NULL UNIQUE,
          fire_at TEXT NOT NULL,
          snoozed_until TEXT NOT NULL DEFAULT '',
          state TEXT NOT NULL DEFAULT 'pending',
          task_revision INTEGER NOT NULL DEFAULT 0,
          claimed_at TEXT NOT NULL DEFAULT '',
          claim_token TEXT NOT NULL DEFAULT '',
          lease_expires_at TEXT NOT NULL DEFAULT '',
          delivered_at TEXT NOT NULL DEFAULT ''
        )
      )SQL"),
      QStringLiteral(R"SQL(
        CREATE INDEX IF NOT EXISTS task_reminder_jobs_ready_index
        ON task_reminder_jobs(state, snoozed_until, fire_at)
      )SQL"),
      QStringLiteral(R"SQL(
        CREATE INDEX IF NOT EXISTS task_reminder_jobs_task_index
        ON task_reminder_jobs(task_id)
      )SQL"),
      // Every installation gets a device-only list so tasks work without an
      // account.
      QStringLiteral(R"SQL(
        INSERT OR IGNORE INTO task_lists(id, account_id, name, color, position,
                                         capabilities_json)
        SELECT 'local-tasks', 'local-account', 'Tasks', '#9ece6a', 0,
               '{"createTask":true,"updateTask":true,"removeTask":true}'
        WHERE EXISTS (SELECT 1 FROM accounts WHERE id='local-account')
      )SQL"),
  };
  for (const QString& statement : statements) {
    if (!execute(statement, errorMessage)) {
      return false;
    }
  }
  // Idempotent additive column for databases created before recurrence_rule.
  QSqlQuery columns(m_database);
  if (!columns.exec(QStringLiteral("PRAGMA table_info(tasks)"))) {
    setError(errorMessage, sqlError(columns, QStringLiteral("inspect tasks schema")));
    return false;
  }
  bool hasRecurrenceRule = false;
  while (columns.next()) {
    if (columns.value(QStringLiteral("name")).toString() ==
        QStringLiteral("recurrence_rule")) {
      hasRecurrenceRule = true;
      break;
    }
  }
  if (!hasRecurrenceRule &&
      !execute(QStringLiteral(
                   "ALTER TABLE tasks ADD COLUMN recurrence_rule TEXT NOT NULL DEFAULT "
                   "''"),
               errorMessage)) {
    return false;
  }
  return true;
}

QList<TaskList> Database::taskLists(QString* errorMessage) const {
  QList<TaskList> result;
  QSqlQuery query(m_database);
  if (!query.exec(QStringLiteral("SELECT %1 FROM task_lists l JOIN accounts a ON "
                                 "a.id=l.account_id ORDER BY l.position, "
                                 "l.name COLLATE NOCASE, l.id")
                      .arg(kTaskListColumns))) {
    setError(errorMessage, sqlError(query, QStringLiteral("list task lists")));
    return result;
  }
  while (query.next()) {
    result.append(taskListFromQuery(query));
  }
  return result;
}

TaskList Database::taskList(const QString& listId, QString* errorMessage) const {
  QSqlQuery query(m_database);
  query.prepare(QStringLiteral("SELECT %1 FROM task_lists l JOIN accounts a ON "
                               "a.id=l.account_id WHERE l.id=?")
                    .arg(kTaskListColumns));
  query.addBindValue(listId);
  if (!query.exec()) {
    setError(errorMessage, sqlError(query, QStringLiteral("get task list")));
    return {};
  }
  if (!query.next()) {
    setError(errorMessage, QStringLiteral("Task list not found"));
    return {};
  }
  return taskListFromQuery(query);
}

bool Database::upsertTaskList(const TaskList& list, QString* errorMessage) {
  if (list.id.isEmpty() || list.accountId.isEmpty() || list.name.isEmpty()) {
    setError(errorMessage, QStringLiteral("A task list needs an id, account and name"));
    return false;
  }
  QJsonObject capabilities = list.capabilities;
  // The provider comes from the account; never store a copy that can drift.
  capabilities.remove(QStringLiteral("provider"));
  QSqlQuery query(m_database);
  query.prepare(QStringLiteral(R"SQL(
    INSERT INTO task_lists(id, account_id, remote_id, name, color, read_only, enabled,
                           position, sync_token, capabilities_json, last_sync_at)
    VALUES (?,?,?,?,?,?,?,?,?,?,?)
    ON CONFLICT(id) DO UPDATE SET
      remote_id=excluded.remote_id, name=excluded.name, color=excluded.color,
      read_only=excluded.read_only, enabled=excluded.enabled,
      position=excluded.position, sync_token=excluded.sync_token,
      capabilities_json=excluded.capabilities_json,
      last_sync_at=excluded.last_sync_at
  )SQL"));
  query.addBindValue(list.id);
  query.addBindValue(list.accountId);
  query.addBindValue(nonNull(list.remoteId));
  query.addBindValue(list.name);
  query.addBindValue(nonNull(list.color));
  query.addBindValue(list.readOnly);
  query.addBindValue(list.enabled);
  query.addBindValue(list.position);
  query.addBindValue(nonNull(list.syncToken));
  query.addBindValue(compactJson(capabilities));
  query.addBindValue(isoUtc(list.lastSyncAt));
  if (!query.exec()) {
    setError(errorMessage, sqlError(query, QStringLiteral("save task list")));
    return false;
  }
  return bumpChangeRevision(errorMessage);
}

bool Database::upsertLocalTaskList(TaskList* list, QString* errorMessage) {
  if (list == nullptr || list->name.trimmed().isEmpty()) {
    setError(errorMessage, QStringLiteral("A task list needs a name"));
    return false;
  }
  list->name = list->name.trimmed();
  if (list->id.isEmpty()) {
    list->id = newUuid();
  } else {
    QString lookupError;
    const TaskList existing = taskList(list->id, &lookupError);
    if (!existing.id.isEmpty() &&
        existing.accountId != QStringLiteral("local-account")) {
      setError(errorMessage,
               QStringLiteral("Only local task lists can be edited directly"));
      return false;
    }
    if (!existing.id.isEmpty()) {
      list->position = existing.position;
    }
  }
  list->accountId = QStringLiteral("local-account");
  list->remoteId.clear();
  list->readOnly = false;
  if (list->color.isEmpty()) {
    list->color = QStringLiteral("#9ece6a");
  }
  list->capabilities = {{QStringLiteral("createTask"), true},
                        {QStringLiteral("updateTask"), true},
                        {QStringLiteral("removeTask"), true}};
  const bool ok = upsertTaskList(*list, errorMessage);
  if (ok) {
    list->capabilities.insert(QStringLiteral("provider"), QStringLiteral("local"));
  }
  return ok;
}

bool Database::removeLocalTaskList(const QString& listId, QString* errorMessage) {
  if (listId == QString::fromLatin1(kLocalTaskListId)) {
    setError(errorMessage, QStringLiteral("The built-in Tasks list cannot be deleted"));
    return false;
  }
  QString lookupError;
  const TaskList existing = taskList(listId, &lookupError);
  if (existing.id.isEmpty()) {
    setError(errorMessage, lookupError);
    return false;
  }
  if (existing.accountId != QStringLiteral("local-account")) {
    setError(errorMessage, QStringLiteral("Only local task lists can be deleted"));
    return false;
  }
  return removeTaskList(listId, errorMessage);
}

bool Database::setTaskListEnabled(const QString& listId, const bool enabled,
                                  QString* errorMessage) {
  QSqlQuery query(m_database);
  query.prepare(QStringLiteral("UPDATE task_lists SET enabled=? WHERE id=?"));
  query.addBindValue(enabled);
  query.addBindValue(listId);
  if (!query.exec()) {
    setError(errorMessage, sqlError(query, QStringLiteral("update task list")));
    return false;
  }
  if (query.numRowsAffected() == 0) {
    setError(errorMessage, QStringLiteral("Task list not found"));
    return false;
  }
  return bumpChangeRevision(errorMessage);
}

QList<Task> Database::tasks(const TaskQuery& filter, QString* errorMessage) const {
  QList<Task> result;
  QStringList conditions{QStringLiteral("deleted=0")};
  QVariantList bindings;
  if (!filter.listIds.isEmpty()) {
    QStringList placeholders;
    for (const QString& id : filter.listIds) {
      placeholders.append(QStringLiteral("?"));
      bindings.append(id);
    }
    conditions.append(
        QStringLiteral("list_id IN (%1)").arg(placeholders.join(QLatin1Char(','))));
  }
  if (!filter.includeCompleted) {
    conditions.append(QStringLiteral("completed=0"));
  }
  if (filter.dueStart.isValid()) {
    conditions.append(QStringLiteral("due_date<>'' AND due_date>=?"));
    bindings.append(filter.dueStart.toString(Qt::ISODate));
  }
  if (filter.dueEnd.isValid()) {
    conditions.append(QStringLiteral("due_date<>'' AND due_date<=?"));
    bindings.append(filter.dueEnd.toString(Qt::ISODate));
  }
  const QString search = filter.searchText.trimmed();
  if (!search.isEmpty()) {
    const QString pattern = QLatin1Char('%') + escapeLike(search) + QLatin1Char('%');
    conditions.append(
        QStringLiteral("(title LIKE ? ESCAPE '\\' OR notes LIKE ? ESCAPE '\\')"));
    bindings.append(pattern);
    bindings.append(pattern);
  }
  const int limit = std::clamp(filter.limit, 1, kMaximumTaskQueryLimit);
  QSqlQuery query(m_database);
  // Open tasks first, then by due day (undated last), then oldest first.
  query.prepare(QStringLiteral("SELECT %1 FROM tasks WHERE %2 ORDER BY completed, "
                               "due_date='' , due_date, due_utc, created_at, id "
                               "LIMIT %3 OFFSET %4")
                    .arg(kTaskColumns, conditions.join(QStringLiteral(" AND ")))
                    .arg(limit)
                    .arg(std::max(0, filter.offset)));
  for (const QVariant& value : std::as_const(bindings)) {
    query.addBindValue(value);
  }
  if (!query.exec()) {
    setError(errorMessage, sqlError(query, QStringLiteral("list tasks")));
    return result;
  }
  while (query.next()) {
    result.append(taskFromQuery(query));
  }
  return result;
}

Task Database::task(const QString& taskId, QString* errorMessage) const {
  QSqlQuery query(m_database);
  query.prepare(QStringLiteral("SELECT %1 FROM tasks WHERE id=? AND deleted=0")
                    .arg(kTaskColumns));
  query.addBindValue(taskId);
  if (!query.exec()) {
    setError(errorMessage, sqlError(query, QStringLiteral("get task")));
    return {};
  }
  if (!query.next()) {
    setError(errorMessage, QStringLiteral("Task not found"));
    return {};
  }
  return taskFromQuery(query);
}

bool Database::saveLocalTask(Task* task, const qint64 expectedLocalRevision,
                             QString* errorMessage, Task* nextRecurringTask) {
  if (nextRecurringTask != nullptr) {
    *nextRecurringTask = {};
  }
  if (task == nullptr) {
    setError(errorMessage, QStringLiteral("No task to save"));
    return false;
  }
  const QString validation = validateTask(*task);
  if (!validation.isEmpty()) {
    setError(errorMessage, validation);
    return false;
  }
  QString listError;
  const TaskList list = taskList(task->listId, &listError);
  if (list.id.isEmpty()) {
    setError(errorMessage, listError);
    return false;
  }
  if (list.readOnly) {
    setError(errorMessage, QStringLiteral("This task list is read-only"));
    return false;
  }
  const bool local = list.capabilities.value(QStringLiteral("provider")).toString() ==
                     QStringLiteral("local");
  const QDateTime now = QDateTime::currentDateTimeUtc();

  Task existing;
  if (!task->id.isEmpty()) {
    QString lookupError;
    existing = this->task(task->id, &lookupError);
    if (existing.id.isEmpty() && lookupError != QStringLiteral("Task not found")) {
      setError(errorMessage, lookupError);
      return false;
    }
  }
  const bool creating = existing.id.isEmpty();
  if (!creating) {
    if (expectedLocalRevision >= 0 && existing.localRevision != expectedLocalRevision) {
      setError(errorMessage,
               QStringLiteral("The task changed; reload it and try again"));
      return false;
    }
    if (existing.listId != task->listId) {
      setError(errorMessage, QStringLiteral("Use tasks.move to move a task to "
                                            "another list"));
      return false;
    }
    // Provider-owned identity and payload always come from the stored row.
    task->remoteId = existing.remoteId;
    task->uid = existing.uid;
    task->etag = existing.etag;
    task->rawPayload = existing.rawPayload;
    task->rawFormat = existing.rawFormat;
    task->position = existing.position;
    task->createdAt = existing.createdAt;
  } else {
    if (task->id.isEmpty()) {
      task->id = newUuid();
    }
    task->remoteId.clear();
    task->etag.clear();
    task->rawPayload.clear();
    task->rawFormat.clear();
    if (task->uid.isEmpty()) {
      task->uid = newUuid();
    }
    task->createdAt = now;
  }
  // Validate parentId (must exist in same list, not self, no cycle).
  task->parentId = task->parentId.trimmed();
  if (!task->parentId.isEmpty()) {
    if (task->parentId == task->id) {
      setError(errorMessage, QStringLiteral("A task cannot be its own parent"));
      return false;
    }
    QString cursor = task->parentId;
    QSet<QString> visited{task->id};
    bool foundDirectParent = false;
    for (int depth = 0; depth < 32 && !cursor.isEmpty(); ++depth) {
      if (visited.contains(cursor)) {
        setError(errorMessage, QStringLiteral("Subtask hierarchy cannot contain a "
                                              "cycle"));
        return false;
      }
      visited.insert(cursor);
      QSqlQuery parentQuery(m_database);
      parentQuery.prepare(
          QStringLiteral("SELECT list_id, parent_id, deleted FROM tasks WHERE id=?"));
      parentQuery.addBindValue(cursor);
      if (!parentQuery.exec()) {
        setError(errorMessage,
                 sqlError(parentQuery, QStringLiteral("validate task parent")));
        return false;
      }
      if (!parentQuery.next()) {
        // Provider-supplied parentId values may reference a remoteId; keep
        // them unchanged on edit if the value didn't change.
        if (!creating && task->parentId == existing.parentId) {
          break;
        }
        setError(errorMessage, QStringLiteral("Parent task not found"));
        return false;
      }
      if (!foundDirectParent) {
        if (parentQuery.value(2).toBool() ||
            parentQuery.value(0).toString() != task->listId) {
          setError(errorMessage,
                   QStringLiteral("Parent task must be an open task in the same list"));
          return false;
        }
        foundDirectParent = true;
      }
      cursor = parentQuery.value(1).toString();
    }
  }
  task->title = task->title.trimmed();
  if (task->completed && !task->completedAt.isValid()) {
    task->completedAt = now;
  } else if (!task->completed) {
    task->completedAt = {};
  }
  task->deleted = false;
  task->updatedAt = now;
  task->localRevision = existing.localRevision + 1;
  if (local) {
    task->dirty = false;
    task->pendingOperation.clear();
  } else {
    task->dirty = true;
    // A create that has not reached the provider stays a create.
    task->pendingOperation =
        creating || existing.pendingOperation == QStringLiteral("create")
            ? QStringLiteral("create")
            : QStringLiteral("update");
  }

  QSqlQuery query(m_database);
  query.prepare(QStringLiteral(R"SQL(
    INSERT INTO tasks(id, list_id, remote_id, uid, etag, title, notes, due_date, due_utc,
                      completed, completed_at, priority, recurrence_rule, parent_id,
                      position, raw_payload, raw_format, dirty, deleted,
                      pending_operation, local_revision, created_at, updated_at)
    VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)
    ON CONFLICT(id) DO UPDATE SET
      title=excluded.title, notes=excluded.notes, due_date=excluded.due_date,
      due_utc=excluded.due_utc, completed=excluded.completed,
      completed_at=excluded.completed_at, priority=excluded.priority,
      recurrence_rule=excluded.recurrence_rule, parent_id=excluded.parent_id,
      dirty=excluded.dirty, deleted=excluded.deleted,
      pending_operation=excluded.pending_operation,
      local_revision=excluded.local_revision, updated_at=excluded.updated_at
  )SQL"));
  query.addBindValue(task->id);
  query.addBindValue(task->listId);
  query.addBindValue(nonNull(task->remoteId));
  query.addBindValue(nonNull(task->uid));
  query.addBindValue(nonNull(task->etag));
  query.addBindValue(task->title);
  query.addBindValue(nonNull(task->notes));
  query.addBindValue(task->dueDate.isValid() ? task->dueDate.toString(Qt::ISODate)
                                             : QStringLiteral(""));
  query.addBindValue(isoUtc(task->dueUtc));
  query.addBindValue(task->completed);
  query.addBindValue(isoUtc(task->completedAt));
  query.addBindValue(task->priority);
  query.addBindValue(nonNull(task->recurrenceRule));
  query.addBindValue(nonNull(task->parentId));
  query.addBindValue(nonNull(task->position));
  query.addBindValue(nonNull(task->rawPayload));
  query.addBindValue(nonNull(task->rawFormat));
  query.addBindValue(task->dirty);
  query.addBindValue(false);
  query.addBindValue(nonNull(task->pendingOperation));
  query.addBindValue(task->localRevision);
  query.addBindValue(isoUtc(task->createdAt));
  query.addBindValue(isoUtc(task->updatedAt));
  if (!query.exec()) {
    setError(errorMessage, sqlError(query, QStringLiteral("save task")));
    return false;
  }
  if (!rebuildTaskReminderJobs(*task, errorMessage)) {
    return false;
  }
  // Completing a recurring task spawns the next open occurrence.
  if (!creating && !existing.completed && task->completed &&
      !task->recurrenceRule.isEmpty()) {
    QString nextRule = task->recurrenceRule;
    bool allowSpawn = true;
    QStringList parts = nextRule.split(QLatin1Char(';'), Qt::SkipEmptyParts);
    for (qsizetype i = 0; i < parts.size(); ++i) {
      if (parts.at(i).trimmed().startsWith(QStringLiteral("COUNT="),
                                           Qt::CaseInsensitive)) {
        bool ok = false;
        const int count = parts.at(i).trimmed().sliced(6).toInt(&ok);
        if (ok) {
          if (count <= 1) {
            allowSpawn = false;
          } else {
            parts[i] = QStringLiteral("COUNT=%1").arg(count - 1);
            nextRule = parts.join(QLatin1Char(';'));
          }
        }
        break;
      }
    }
    if (allowSpawn) {
      const QDate anchorDate =
          task->dueDate.isValid() ? task->dueDate : QDateTime::currentDateTime().date();
      Event synth;
      synth.uid = QStringLiteral("task-rrule:") + task->id;
      synth.recurrenceRule = task->recurrenceRule;
      QDateTime windowStart;
      QDateTime windowEnd;
      if (task->dueUtc.isValid()) {
        const QString systemZone = QString::fromUtf8(QTimeZone::systemTimeZoneId());
        const QString zoneId =
            systemZone.isEmpty() ? QStringLiteral("UTC") : systemZone;
        synth.allDay = false;
        synth.timeKind = TimeKind::Zoned;
        synth.startUtc = task->dueUtc;
        synth.endUtc = task->dueUtc.addSecs(3600);
        synth.startTimeZone = zoneId;
        synth.endTimeZone = zoneId;
        windowStart = task->dueUtc;
        windowEnd = task->dueUtc.addYears(5);
      } else {
        synth.allDay = true;
        synth.timeKind = TimeKind::AllDay;
        synth.startDate = anchorDate;
        synth.endDate = anchorDate.addDays(1);
        windowStart = QDateTime(anchorDate, QTime(0, 0), QTimeZone::UTC);
        windowEnd = QDateTime(anchorDate.addYears(5), QTime(0, 0), QTimeZone::UTC);
      }
      const RecurrenceExpansionResult expansion =
          RecurrenceExpander::expand({synth}, windowStart, windowEnd, 50);
      for (const Event& occurrence : expansion.occurrences) {
        const bool after = task->dueUtc.isValid() ? occurrence.startUtc > task->dueUtc
                                                  : occurrence.startDate > anchorDate;
        if (!after) {
          continue;
        }
        Task next;
        next.listId = task->listId;
        next.title = task->title;
        next.notes = task->notes;
        next.priority = task->priority;
        next.recurrenceRule = nextRule;
        next.parentId = task->parentId;
        if (task->dueUtc.isValid()) {
          next.dueUtc = occurrence.startUtc;
          next.dueDate = occurrence.startUtc.toLocalTime().date();
        } else {
          next.dueDate = occurrence.startDate;
        }
        QString nextError;
        if (saveLocalTask(&next, -1, &nextError) && nextRecurringTask != nullptr) {
          *nextRecurringTask = next;
        }
        break;
      }
    }
  }
  return bumpChangeRevision(errorMessage);
}

bool Database::moveLocalTask(const QString& taskId, const QString& targetListId,
                             const qint64 expectedLocalRevision, Task* movedOut,
                             QString* errorMessage) {
  if (movedOut != nullptr) {
    *movedOut = {};
  }
  QString lookupError;
  const Task existing = task(taskId, &lookupError);
  if (existing.id.isEmpty()) {
    setError(errorMessage, lookupError);
    return false;
  }
  if (expectedLocalRevision >= 0 && existing.localRevision != expectedLocalRevision) {
    setError(errorMessage, QStringLiteral("The task changed; reload it and try again"));
    return false;
  }
  const TaskList sourceList = taskList(existing.listId, &lookupError);
  if (sourceList.id.isEmpty()) {
    setError(errorMessage, lookupError);
    return false;
  }
  if (sourceList.readOnly) {
    setError(errorMessage, QStringLiteral("The source task list is read-only"));
    return false;
  }
  const TaskList targetList = taskList(targetListId, &lookupError);
  if (targetList.id.isEmpty()) {
    setError(errorMessage, lookupError);
    return false;
  }
  if (targetList.readOnly) {
    setError(errorMessage, QStringLiteral("The destination task list is read-only"));
    return false;
  }
  if (existing.listId == targetListId) {
    if (movedOut != nullptr) {
      *movedOut = existing;
    }
    return true;
  }
  const bool sourceLocal =
      sourceList.capabilities.value(QStringLiteral("provider")).toString() ==
      QStringLiteral("local");
  const bool targetLocal =
      targetList.capabilities.value(QStringLiteral("provider")).toString() ==
      QStringLiteral("local");

  QSqlQuery savepoint(m_database);
  if (!savepoint.exec(QStringLiteral("SAVEPOINT move_local_task"))) {
    setError(errorMessage, sqlError(savepoint, QStringLiteral("start task move")));
    return false;
  }
  const auto fail = [this]() {
    QSqlQuery rollback(m_database);
    rollback.exec(QStringLiteral("ROLLBACK TO move_local_task"));
    rollback.exec(QStringLiteral("RELEASE move_local_task"));
    return false;
  };
  if (sourceLocal && targetLocal) {
    QSqlQuery detachChildren(m_database);
    detachChildren.prepare(
        QStringLiteral("UPDATE tasks SET parent_id='' WHERE parent_id=?"));
    detachChildren.addBindValue(taskId);
    if (!detachChildren.exec()) {
      setError(errorMessage,
               sqlError(detachChildren, QStringLiteral("detach subtasks")));
      return fail();
    }
    QSqlQuery update(m_database);
    update.prepare(QStringLiteral(
        "UPDATE tasks SET list_id=?, parent_id='', local_revision=local_revision+1, "
        "updated_at=? WHERE id=?"));
    update.addBindValue(targetListId);
    update.addBindValue(isoUtc(QDateTime::currentDateTimeUtc()));
    update.addBindValue(taskId);
    if (!update.exec()) {
      setError(errorMessage, sqlError(update, QStringLiteral("move task")));
      return fail();
    }
    if (!bumpChangeRevision(errorMessage)) {
      return fail();
    }
    QSqlQuery release(m_database);
    if (!release.exec(QStringLiteral("RELEASE move_local_task"))) {
      setError(errorMessage, sqlError(release, QStringLiteral("commit task move")));
      return fail();
    }
    if (movedOut != nullptr) {
      *movedOut = task(taskId);
    }
    return true;
  }

  // Involving a remote list: create at destination first, then remove source.
  Task destination;
  destination.listId = targetListId;
  destination.title = existing.title;
  destination.notes = existing.notes;
  destination.dueDate = existing.dueDate;
  destination.dueUtc = existing.dueUtc;
  destination.completed = existing.completed;
  destination.completedAt = existing.completedAt;
  destination.priority = existing.priority;
  destination.recurrenceRule = existing.recurrenceRule;
  if (!saveLocalTask(&destination, -1, errorMessage) ||
      !removeLocalTask(taskId, errorMessage)) {
    return fail();
  }
  QSqlQuery release(m_database);
  if (!release.exec(QStringLiteral("RELEASE move_local_task"))) {
    setError(errorMessage, sqlError(release, QStringLiteral("commit task move")));
    return fail();
  }
  if (movedOut != nullptr) {
    *movedOut = destination;
  }
  return true;
}

bool Database::removeLocalTask(const QString& taskId, QString* errorMessage) {
  QString lookupError;
  const Task existing = task(taskId, &lookupError);
  if (existing.id.isEmpty()) {
    setError(errorMessage, lookupError);
    return false;
  }
  const TaskList list = taskList(existing.listId, &lookupError);
  if (list.readOnly) {
    setError(errorMessage, QStringLiteral("This task list is read-only"));
    return false;
  }
  const bool local = list.capabilities.value(QStringLiteral("provider")).toString() ==
                     QStringLiteral("local");
  QSqlQuery query(m_database);
  if (local) {
    // Device-only tasks have nothing on a provider to remove.
    query.prepare(QStringLiteral("DELETE FROM tasks WHERE id=?"));
    query.addBindValue(taskId);
  } else {
    // Even a task without a provider identity yet keeps a tombstone: its
    // upload may already be under way, and once that lands the removal
    // still has to reach the provider. A sync finding the tombstone with
    // nothing uploaded simply drops it.
    query.prepare(QStringLiteral(
        "UPDATE tasks SET deleted=1, dirty=1, pending_operation='remove', "
        "local_revision=local_revision+1, updated_at=? WHERE id=?"));
    query.addBindValue(isoUtc(QDateTime::currentDateTimeUtc()));
    query.addBindValue(taskId);
  }
  if (!query.exec()) {
    setError(errorMessage, sqlError(query, QStringLiteral("remove task")));
    return false;
  }
  QSqlQuery dropReminders(m_database);
  dropReminders.prepare(
      QStringLiteral("DELETE FROM task_reminder_jobs WHERE task_id=?"));
  dropReminders.addBindValue(taskId);
  if (!dropReminders.exec()) {
    setError(errorMessage,
             sqlError(dropReminders, QStringLiteral("remove task reminders")));
    return false;
  }
  return bumpChangeRevision(errorMessage);
}

TaskList Database::taskListByRemoteId(const QString& accountId, const QString& remoteId,
                                      QString* errorMessage) const {
  QSqlQuery query(m_database);
  query.prepare(
      QStringLiteral("SELECT %1 FROM task_lists l JOIN accounts a ON "
                     "a.id=l.account_id WHERE l.account_id=? AND l.remote_id=?")
          .arg(kTaskListColumns));
  query.addBindValue(accountId);
  query.addBindValue(remoteId);
  if (!query.exec()) {
    setError(errorMessage, sqlError(query, QStringLiteral("find task list")));
    return {};
  }
  return query.next() ? taskListFromQuery(query) : TaskList{};
}

QSet<QString> Database::taskRemoteIds(const QString& listId,
                                      QString* errorMessage) const {
  QSet<QString> ids;
  QSqlQuery query(m_database);
  query.prepare(
      QStringLiteral("SELECT remote_id FROM tasks WHERE list_id=? AND remote_id<>''"));
  query.addBindValue(listId);
  if (!query.exec()) {
    setError(errorMessage, sqlError(query, QStringLiteral("list task remote ids")));
    return ids;
  }
  while (query.next()) {
    ids.insert(query.value(0).toString());
  }
  return ids;
}

bool Database::removeTaskList(const QString& listId, QString* errorMessage) {
  QSqlQuery query(m_database);
  query.prepare(QStringLiteral("DELETE FROM task_lists WHERE id=?"));
  query.addBindValue(listId);
  if (!query.exec()) {
    setError(errorMessage, sqlError(query, QStringLiteral("remove task list")));
    return false;
  }
  return bumpChangeRevision(errorMessage);
}

QList<Task> Database::pendingTaskWrites(const QString& listId,
                                        QString* errorMessage) const {
  QList<Task> result;
  QSqlQuery query(m_database);
  query.prepare(QStringLiteral("SELECT %1 FROM tasks WHERE list_id=? AND "
                               "pending_operation<>'' ORDER BY updated_at, id")
                    .arg(kTaskColumns));
  query.addBindValue(listId);
  if (!query.exec()) {
    setError(errorMessage, sqlError(query, QStringLiteral("list pending tasks")));
    return result;
  }
  while (query.next()) {
    result.append(taskFromQuery(query));
  }
  return result;
}

bool Database::applyRemoteTasks(const QString& listId, const QList<Task>& remote,
                                const bool complete, bool* changed,
                                QString* errorMessage) {
  if (changed != nullptr) {
    *changed = false;
  }
  if (!m_database.transaction()) {
    setError(errorMessage, m_database.lastError().text());
    return false;
  }
  const auto fail = [this, errorMessage](const QSqlQuery& query,
                                         const QString& context) {
    setError(errorMessage, sqlError(query, context));
    m_database.rollback();
    return false;
  };
  bool anyChange = false;
  QSet<QString> seen;
  const QString now = isoUtc(QDateTime::currentDateTimeUtc());
  for (const Task& incoming : remote) {
    if (incoming.remoteId.isEmpty()) {
      continue;
    }
    seen.insert(incoming.remoteId);
    QSqlQuery existing(m_database);
    existing.prepare(
        QStringLiteral("SELECT id, etag, pending_operation, due_date, due_utc, "
                       "priority, recurrence_rule FROM tasks "
                       "WHERE list_id=? AND remote_id=?"));
    existing.addBindValue(listId);
    existing.addBindValue(incoming.remoteId);
    if (!existing.exec()) {
      return fail(existing, QStringLiteral("find remote task"));
    }
    const bool known = existing.next();
    if (known &&
        (!existing.value(2).toString().isEmpty() ||
         (!incoming.etag.isEmpty() && existing.value(1).toString() == incoming.etag))) {
      // A local write is still owed, or nothing changed.
      continue;
    }
    Task merged = incoming;
    if (known) {
      Task prior;
      prior.dueDate = QDate::fromString(existing.value(3).toString(), Qt::ISODate);
      prior.dueUtc = dateTimeFromIso(existing.value(4).toString());
      prior.priority = existing.value(5).toInt();
      prior.recurrenceRule = existing.value(6).toString();
      mergeGoogleLocalFields(prior, &merged);
    }
    QSqlQuery write(m_database);
    if (known) {
      write.prepare(QStringLiteral(R"SQL(
        UPDATE tasks SET uid=?, etag=?, title=?, notes=?, due_date=?, due_utc=?,
          completed=?, completed_at=?, priority=?, recurrence_rule=?, parent_id=?,
          position=?, raw_payload=?, raw_format=?, dirty=0, deleted=0,
          local_revision=local_revision+1, updated_at=?
        WHERE id=?
      )SQL"));
    } else {
      write.prepare(QStringLiteral(R"SQL(
        INSERT INTO tasks(uid, etag, title, notes, due_date, due_utc, completed,
                          completed_at, priority, recurrence_rule, parent_id, position,
                          raw_payload, raw_format, updated_at, id, list_id, remote_id,
                          local_revision, created_at)
        VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,1,?)
      )SQL"));
    }
    write.addBindValue(nonNull(merged.uid));
    write.addBindValue(nonNull(merged.etag));
    write.addBindValue(nonNull(merged.title));
    write.addBindValue(nonNull(merged.notes));
    write.addBindValue(merged.dueDate.isValid() ? merged.dueDate.toString(Qt::ISODate)
                                                : QStringLiteral(""));
    write.addBindValue(isoUtc(merged.dueUtc));
    write.addBindValue(merged.completed);
    write.addBindValue(isoUtc(merged.completedAt));
    write.addBindValue(merged.priority);
    write.addBindValue(nonNull(merged.recurrenceRule));
    write.addBindValue(nonNull(merged.parentId));
    write.addBindValue(nonNull(merged.position));
    write.addBindValue(nonNull(merged.rawPayload));
    write.addBindValue(nonNull(merged.rawFormat));
    write.addBindValue(merged.updatedAt.isValid() ? isoUtc(merged.updatedAt) : now);
    const QString storedTaskId = known ? existing.value(0).toString() : newUuid();
    if (known) {
      write.addBindValue(storedTaskId);
    } else {
      write.addBindValue(storedTaskId);
      write.addBindValue(listId);
      write.addBindValue(merged.remoteId);
      write.addBindValue(merged.createdAt.isValid() ? isoUtc(merged.createdAt) : now);
    }
    if (!write.exec()) {
      return fail(write, QStringLiteral("store remote task"));
    }
    Task synced = merged;
    synced.id = storedTaskId;
    synced.listId = listId;
    if (!rebuildTaskReminderJobs(synced, errorMessage)) {
      m_database.rollback();
      return false;
    }
    anyChange = true;
  }
  if (complete) {
    QSqlQuery stale(m_database);
    stale.prepare(
        QStringLiteral("SELECT id, remote_id FROM tasks WHERE list_id=? AND "
                       "remote_id<>'' AND pending_operation=''"));
    stale.addBindValue(listId);
    if (!stale.exec()) {
      return fail(stale, QStringLiteral("find removed tasks"));
    }
    QStringList removed;
    while (stale.next()) {
      if (!seen.contains(stale.value(1).toString())) {
        removed.append(stale.value(0).toString());
      }
    }
    for (const QString& id : std::as_const(removed)) {
      QSqlQuery remove(m_database);
      remove.prepare(QStringLiteral("DELETE FROM tasks WHERE id=?"));
      remove.addBindValue(id);
      if (!remove.exec()) {
        return fail(remove, QStringLiteral("remove task"));
      }
      anyChange = true;
    }
  }
  if (anyChange && !bumpChangeRevision(errorMessage)) {
    m_database.rollback();
    return false;
  }
  if (!m_database.commit()) {
    setError(errorMessage, m_database.lastError().text());
    return false;
  }
  if (changed != nullptr) {
    *changed = anyChange;
  }
  return true;
}

bool Database::completeTaskWrite(const QString& taskId, const qint64 sentRevision,
                                 const QString& remoteId, const QString& etag,
                                 const QString& rawPayload, const QString& rawFormat,
                                 const Task* uploaded, QString* errorMessage) {
  QSqlQuery current(m_database);
  current.prepare(
      QStringLiteral("SELECT pending_operation, local_revision, list_id, due_date, "
                     "due_utc, priority, recurrence_rule FROM tasks WHERE id=?"));
  current.addBindValue(taskId);
  if (!current.exec()) {
    setError(errorMessage, sqlError(current, QStringLiteral("find sent task")));
    return false;
  }
  if (!current.next()) {
    return true;
  }
  const QString operation = current.value(0).toString();
  const bool editedSince = current.value(1).toLongLong() != sentRevision;
  const QString listId = current.value(2).toString();
  Task prior;
  prior.dueDate = QDate::fromString(current.value(3).toString(), Qt::ISODate);
  prior.dueUtc = dateTimeFromIso(current.value(4).toString());
  prior.priority = current.value(5).toInt();
  prior.recurrenceRule = current.value(6).toString();
  QSqlQuery write(m_database);
  if (operation == QStringLiteral("remove") && !editedSince) {
    write.prepare(QStringLiteral("DELETE FROM tasks WHERE id=?"));
    write.addBindValue(taskId);
  } else {
    // A later edit still has to be sent, now as an update of this resource.
    write.prepare(QStringLiteral(R"SQL(
      UPDATE tasks SET remote_id=?, etag=?, raw_payload=?, raw_format=?,
        dirty=?, pending_operation=?
      WHERE id=?
    )SQL"));
    write.addBindValue(remoteId);
    write.addBindValue(nonNull(etag));
    write.addBindValue(nonNull(rawPayload));
    write.addBindValue(nonNull(rawFormat));
    write.addBindValue(editedSince);
    write.addBindValue(editedSince ? (operation == QStringLiteral("remove")
                                          ? QStringLiteral("remove")
                                          : QStringLiteral("update"))
                                   : QStringLiteral(""));
    write.addBindValue(taskId);
  }
  if (!write.exec()) {
    setError(errorMessage, sqlError(write, QStringLiteral("record task write")));
    return false;
  }
  if (uploaded != nullptr && !editedSince && operation != QStringLiteral("remove")) {
    Task merged = *uploaded;
    mergeGoogleLocalFields(prior, &merged);
    QSqlQuery fields(m_database);
    fields.prepare(QStringLiteral(R"SQL(
      UPDATE tasks SET title=?, notes=?, due_date=?, due_utc=?, completed=?,
        completed_at=?, priority=?, recurrence_rule=? WHERE id=?
    )SQL"));
    fields.addBindValue(nonNull(merged.title));
    fields.addBindValue(nonNull(merged.notes));
    fields.addBindValue(merged.dueDate.isValid() ? merged.dueDate.toString(Qt::ISODate)
                                                 : QStringLiteral(""));
    fields.addBindValue(isoUtc(merged.dueUtc));
    fields.addBindValue(merged.completed);
    fields.addBindValue(isoUtc(merged.completedAt));
    fields.addBindValue(merged.priority);
    fields.addBindValue(nonNull(merged.recurrenceRule));
    fields.addBindValue(taskId);
    if (!fields.exec()) {
      setError(errorMessage, sqlError(fields, QStringLiteral("record uploaded task")));
      return false;
    }
    merged.id = taskId;
    merged.listId = listId;
    merged.deleted = false;
    if (!rebuildTaskReminderJobs(merged, errorMessage)) {
      return false;
    }
  }
  return bumpChangeRevision(errorMessage);
}

bool Database::rebuildTaskReminderJobs(const Task& task, QString* errorMessage) {
  if (task.id.isEmpty()) {
    return true;
  }
  if (task.deleted || task.completed || !task.dueDate.isValid()) {
    QSqlQuery remove(m_database);
    remove.prepare(
        QStringLiteral("DELETE FROM task_reminder_jobs WHERE task_id=? AND state IN "
                       "('pending','snoozed')"));
    remove.addBindValue(task.id);
    if (!remove.exec()) {
      setError(errorMessage, sqlError(remove, QStringLiteral("clear task reminders")));
      return false;
    }
    return true;
  }
  const int reminderHour =
      std::clamp(setting(QStringLiteral("taskReminderHour"), 9).toInt(9), 0, 23);
  const QDateTime fireAt =
      task.dueUtc.isValid()
          ? task.dueUtc.toUTC()
          : QDateTime(task.dueDate, QTime(reminderHour, 0), QTimeZone::LocalTime)
                .toUTC();
  if (!fireAt.isValid()) {
    return true;
  }
  const QString fingerprint = QStringLiteral("task:%1:%2").arg(task.id, isoUtc(fireAt));
  // Drop pending jobs for old fire times; keep snoozed/delivered/dismissed slots.
  QSqlQuery prune(m_database);
  prune.prepare(QStringLiteral(
      "DELETE FROM task_reminder_jobs WHERE task_id=? AND state='pending' AND "
      "fingerprint<>?"));
  prune.addBindValue(task.id);
  prune.addBindValue(fingerprint);
  if (!prune.exec()) {
    setError(errorMessage, sqlError(prune, QStringLiteral("prune task reminders")));
    return false;
  }
  QSqlQuery insert(m_database);
  insert.prepare(QStringLiteral(R"SQL(
    INSERT INTO task_reminder_jobs(task_id, fingerprint, fire_at, state, task_revision)
    VALUES (?, ?, ?, 'pending', ?)
    ON CONFLICT(fingerprint) DO UPDATE SET
      task_revision=excluded.task_revision,
      fire_at=CASE WHEN task_reminder_jobs.state IN ('pending','snoozed')
                   THEN excluded.fire_at ELSE task_reminder_jobs.fire_at END
  )SQL"));
  insert.addBindValue(task.id);
  insert.addBindValue(fingerprint);
  insert.addBindValue(isoUtc(fireAt));
  insert.addBindValue(task.localRevision);
  if (!insert.exec()) {
    setError(errorMessage, sqlError(insert, QStringLiteral("schedule task reminder")));
    return false;
  }
  return true;
}

bool Database::rebuildAllTaskReminderJobs(QString* errorMessage) {
  QSqlQuery query(m_database);
  if (!query.exec(QStringLiteral("SELECT ") + kTaskColumns +
                  QStringLiteral(" FROM tasks WHERE deleted=0 AND completed=0 AND "
                                 "due_date<>''"))) {
    setError(errorMessage,
             sqlError(query, QStringLiteral("list tasks for reminder rebuild")));
    return false;
  }
  QList<Task> rows;
  while (query.next()) {
    rows.append(taskFromQuery(query));
  }
  for (const Task& item : rows) {
    if (!rebuildTaskReminderJobs(item, errorMessage)) {
      return false;
    }
  }
  return true;
}

QList<TaskReminderJob> Database::taskReminders(const int limit,
                                               QString* errorMessage) const {
  QList<TaskReminderJob> result;
  QSqlQuery query(m_database);
  query.prepare(QStringLiteral(R"SQL(
    SELECT j.* FROM task_reminder_jobs j
    JOIN tasks t ON t.id=j.task_id
    WHERE t.deleted=0 AND t.completed=0
      AND j.state IN ('pending','snoozed','claimed')
    ORDER BY COALESCE(NULLIF(j.snoozed_until,''), j.fire_at), j.id LIMIT ?
  )SQL"));
  query.addBindValue(qBound(1, limit, 500));
  if (!query.exec()) {
    setError(errorMessage, sqlError(query, QStringLiteral("list task reminders")));
    return result;
  }
  while (query.next()) {
    result.append(taskReminderFromQuery(query));
  }
  return result;
}

QList<TaskReminderJob> Database::dueTaskReminders(const QDateTime& now, const int limit,
                                                  QString* errorMessage) const {
  QList<TaskReminderJob> result;
  QSqlQuery query(m_database);
  query.prepare(QStringLiteral(R"SQL(
    SELECT j.* FROM task_reminder_jobs j
    JOIN tasks t ON t.id=j.task_id
    WHERE t.deleted=0 AND t.completed=0 AND (
      (j.state='pending' AND j.fire_at<=? AND j.fire_at>=?)
      OR (j.state='snoozed' AND j.snoozed_until<=?)
    )
    ORDER BY COALESCE(NULLIF(j.snoozed_until,''), j.fire_at), j.id LIMIT ?
  )SQL"));
  const QString nowIso = isoUtc(now);
  query.addBindValue(nowIso);
  query.addBindValue(isoUtc(now.addSecs(-kStaleReminderGraceSeconds)));
  query.addBindValue(nowIso);
  query.addBindValue(qBound(1, limit, 500));
  if (!query.exec()) {
    setError(errorMessage, sqlError(query, QStringLiteral("list due task reminders")));
    return result;
  }
  while (query.next()) {
    result.append(taskReminderFromQuery(query));
  }
  return result;
}

bool Database::claimTaskReminderDelivery(const qint64 id, const QString& claimToken,
                                         const QDateTime& claimedAt,
                                         const QDateTime& leaseExpiresAt, bool* claimed,
                                         QString* errorMessage) {
  if (claimed != nullptr) {
    *claimed = false;
  }
  QSqlQuery query(m_database);
  query.prepare(QStringLiteral(R"SQL(
    UPDATE task_reminder_jobs
    SET state='claimed', claimed_at=?, claim_token=?, lease_expires_at=?
    WHERE id=? AND state IN ('pending','snoozed')
  )SQL"));
  query.addBindValue(isoUtc(claimedAt));
  query.addBindValue(claimToken);
  query.addBindValue(isoUtc(leaseExpiresAt));
  query.addBindValue(id);
  if (!query.exec()) {
    setError(errorMessage, sqlError(query, QStringLiteral("claim task reminder")));
    return false;
  }
  if (claimed != nullptr) {
    *claimed = query.numRowsAffected() > 0;
  }
  return true;
}

bool Database::finishTaskReminderDelivery(const qint64 id, const QString& claimToken,
                                          const QDateTime& deliveredAt,
                                          QString* errorMessage) {
  QSqlQuery query(m_database);
  query.prepare(QStringLiteral(R"SQL(
    UPDATE task_reminder_jobs
    SET state='delivered', delivered_at=?, claim_token='', lease_expires_at=''
    WHERE id=? AND state='claimed' AND claim_token=?
  )SQL"));
  query.addBindValue(isoUtc(deliveredAt));
  query.addBindValue(id);
  query.addBindValue(claimToken);
  if (!query.exec()) {
    setError(errorMessage, sqlError(query, QStringLiteral("finish task reminder")));
    return false;
  }
  if (query.numRowsAffected() == 0) {
    setError(errorMessage, QStringLiteral("Task reminder claim is no longer active"));
    return false;
  }
  return true;
}

bool Database::releaseTaskReminderDelivery(const qint64 id, const QString& claimToken,
                                           QString* errorMessage) {
  QSqlQuery query(m_database);
  query.prepare(QStringLiteral(R"SQL(
    UPDATE task_reminder_jobs
    SET state=CASE WHEN snoozed_until<>'' THEN 'snoozed' ELSE 'pending' END,
        claim_token='', lease_expires_at=''
    WHERE id=? AND state='claimed' AND claim_token=?
  )SQL"));
  query.addBindValue(id);
  query.addBindValue(claimToken);
  if (!query.exec()) {
    setError(errorMessage, sqlError(query, QStringLiteral("release task reminder")));
    return false;
  }
  return true;
}

bool Database::recoverExpiredTaskReminderDeliveries(const QDateTime& recoveredAt,
                                                    QString* errorMessage) {
  QSqlQuery query(m_database);
  query.prepare(QStringLiteral(R"SQL(
    UPDATE task_reminder_jobs
    SET state=CASE WHEN snoozed_until<>'' THEN 'snoozed' ELSE 'pending' END,
        claim_token='', lease_expires_at=''
    WHERE state='claimed' AND lease_expires_at<>'' AND lease_expires_at<=?
  )SQL"));
  query.addBindValue(isoUtc(recoveredAt));
  if (!query.exec()) {
    setError(errorMessage,
             sqlError(query, QStringLiteral("recover task reminder deliveries")));
    return false;
  }
  return true;
}

bool Database::snoozeTaskReminder(const qint64 id, const int minutes,
                                  const QDateTime& now, QString* errorMessage) {
  const int bounded = std::clamp(minutes, 1, 7 * 24 * 60);
  QSqlQuery query(m_database);
  query.prepare(QStringLiteral(R"SQL(
    UPDATE task_reminder_jobs
    SET state='snoozed', snoozed_until=?, claim_token='', lease_expires_at=''
    WHERE id=?
  )SQL"));
  query.addBindValue(isoUtc(now.toUTC().addSecs(static_cast<qint64>(bounded) * 60)));
  query.addBindValue(id);
  if (!query.exec()) {
    setError(errorMessage, sqlError(query, QStringLiteral("snooze task reminder")));
    return false;
  }
  if (query.numRowsAffected() == 0) {
    setError(errorMessage, QStringLiteral("Task reminder not found"));
    return false;
  }
  return bumpChangeRevision(errorMessage);
}

bool Database::dismissTaskReminder(const qint64 id, QString* errorMessage) {
  QSqlQuery query(m_database);
  query.prepare(QStringLiteral(R"SQL(
    UPDATE task_reminder_jobs
    SET state='dismissed', snoozed_until='', claim_token='', lease_expires_at=''
    WHERE id=?
  )SQL"));
  query.addBindValue(id);
  if (!query.exec()) {
    setError(errorMessage, sqlError(query, QStringLiteral("dismiss task reminder")));
    return false;
  }
  if (query.numRowsAffected() == 0) {
    setError(errorMessage, QStringLiteral("Task reminder not found"));
    return false;
  }
  return bumpChangeRevision(errorMessage);
}

}  // namespace omacalendar
