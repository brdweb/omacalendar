#pragma once

#include <QByteArray>
#include <QHash>
#include <QJsonValue>
#include <QList>
#include <QSet>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QString>
#include <functional>

#include "core/domain.h"
#include "core/recurrenceexpander.h"
#include "core/tasks.h"

namespace omacalendar {

// Daemon-private metadata for a read-only iCalendar subscription.  This type
// is intentionally not part of the presentation DTOs: subscription URLs and
// validators can contain bearer-like secrets and must never cross IPC.
struct IcsSubscription {
  QString accountId;
  QString url;
  QString etag;
  QString lastModified;
  int refreshSeconds = 3600;
  QDateTime lastSuccessAt;
  QString lastErrorCode;
  QString lastErrorMessage;
};

// A point-in-time copy of the database written by Database::createBackup.
struct DatabaseBackup {
  QString path;
  qint64 sizeBytes = 0;
  QDateTime createdAt;
};

// A completed provider fetch window. Coverage is daemon-private state used to
// distinguish "there are no events here" from "this range has not been
// hydrated yet". Rows are normalized to UTC and merged when they overlap.
struct SyncCoverage {
  QString calendarId;
  QDateTime startUtc;
  QDateTime endUtc;
  bool complete = false;
  QDateTime updatedAt;
};

// One lossless provider object shared by every normalized Event parsed from it.
// CalDAV resources commonly contain a recurring master and many exceptions; the
// raw VCALENDAR therefore belongs here rather than being copied into every row.
struct ProviderResource {
  QString calendarId;
  QString canonicalKey;
  QString remoteRevision;
  QString format;
  QString rawPayload;
};

struct EventSearchQuery {
  QString text;
  QStringList calendarIds;
  QDateTime startUtc;
  QDateTime endUtc;
  QString accountId;
  QString invitationState;
  // Case-insensitive substring of a guest's or the organizer's address or
  // name. With it set, text may be empty.
  QString attendee;
  int limit = 100;
  int offset = 0;
};

struct EventSearchPage {
  QList<Event> events;
  int total = 0;
};

struct TaskQuery {
  QStringList listIds;
  bool includeCompleted = true;
  // Inclusive due-day bounds; either set excludes undated tasks.
  QDate dueStart;
  QDate dueEnd;
  // Optional case-insensitive substring matched against title or notes.
  QString searchText;
  int limit = 2000;
  int offset = 0;
};

class Database final {
 public:
  Database();
  ~Database();

  Database(const Database&) = delete;
  Database& operator=(const Database&) = delete;

  bool open(const QString& path, QString* errorMessage = nullptr);
  void close();
  [[nodiscard]] bool isOpen() const;
  [[nodiscard]] int schemaVersion() const;
  [[nodiscard]] qint64 changeRevision() const;
  // Writes a consistent copy of the open database with VACUUM INTO to
  // `directory`/calendar-<UTC timestamp>.sqlite3. The directory is created
  // owner-only (0700) and the copy is owner-only (0600) from its first byte.
  // Afterwards only the newest `keep` backups in the directory are kept.
  bool createBackup(const QString& directory, int keep, const QDateTime& now,
                    DatabaseBackup* backup, QString* errorMessage = nullptr);

  bool upsertAccount(Account account, QString* errorMessage = nullptr);
  [[nodiscard]] QList<Account> accounts(QString* errorMessage = nullptr) const;
  [[nodiscard]] Account account(const QString& accountId,
                                QString* errorMessage = nullptr) const;
  bool removeAccount(const QString& accountId, QString* errorMessage = nullptr);

  bool upsertCalendar(Calendar calendar, QString* errorMessage = nullptr);
  bool removeLocalCalendar(const QString& calendarId, QString* errorMessage = nullptr);
  bool removeCalendarCache(const QString& calendarId, QString* errorMessage = nullptr);
  bool updateCalendarPreferences(const QString& calendarId, bool enabled,
                                 const QString& colorOverride, int position,
                                 bool ignoreAlerts, QString* errorMessage = nullptr);
  [[nodiscard]] QList<Calendar> calendars(const QString& accountId = {},
                                          QString* errorMessage = nullptr) const;
  [[nodiscard]] Calendar calendar(const QString& calendarId,
                                  QString* errorMessage = nullptr) const;
  [[nodiscard]] Calendar calendarByRemoteId(const QString& accountId,
                                            const QString& remoteId,
                                            QString* errorMessage = nullptr) const;

  bool applyRemoteEvent(Event event, QString* errorMessage = nullptr,
                        bool* conflicted = nullptr);
  bool removeRemoteEvent(const QString& calendarId, const QString& remoteId,
                         const QString& remotePayload = {},
                         QString* errorMessage = nullptr, bool* conflicted = nullptr);
  // A response may be spread across independently committed chunks. Intermediate
  // chunks leave sync state and coverage unchanged; only the final chunk
  // publishes the cursor and prunes orphaned provider resources.
  bool applyRemoteSyncBatch(const Calendar& calendar, const QList<Event>& events,
                            const QStringList& deletedRemoteIds,
                            const QStringList& prunedRemoteIds = {},
                            QString* errorMessage = nullptr,
                            const QList<ProviderResource>& providerResources = {},
                            bool finalizeCalendar = true);
  // Commits a bounded replacement and its completed coverage marker in one
  // savepoint. Failed parsing/database work therefore cannot make an
  // uncovered range look complete after restart.
  bool applyRemoteRangeSyncBatch(const Calendar& calendar, const QList<Event>& events,
                                 const QStringList& deletedRemoteIds,
                                 const QStringList& prunedRemoteIds,
                                 const QDateTime& coverageStartUtc,
                                 const QDateTime& coverageEndUtc,
                                 QString* errorMessage = nullptr,
                                 bool replaceExistingCoverage = false,
                                 const QList<ProviderResource>& providerResources = {});
  // Replaces one ICS feed cache and its success metadata as a single durable
  // unit. The outer savepoint also contains the remote-sync batch, so a
  // failure after event staging cannot expose new events with old validators
  // (or vice versa).
  bool applyIcsFeedReplacement(const Calendar& calendar,
                               const QList<Event>& replacementEvents,
                               const QStringList& staleRemoteIds, const QString& etag,
                               const QString& lastModified, const QDateTime& successAt,
                               QString* errorMessage = nullptr);
  // Records an HTTP/precondition conflict against the durable mutation that
  // encountered it. Provider payloads remain stored only in the daemon DB;
  // presentation Conflict DTOs expose the canonical snapshots instead.
  bool recordProviderConflict(qint64 mutationId, const Event* remoteEvent,
                              QString* errorMessage = nullptr);
  bool clearCleanRemoteEvents(const QString& calendarId,
                              QString* errorMessage = nullptr);
  bool removeCleanEventsExcept(const QString& calendarId,
                               const QStringList& retainedRemoteIds,
                               QString* errorMessage = nullptr);
  bool saveLocalEvent(Event* event, OutboxOperation operation,
                      QString* errorMessage = nullptr,
                      const QString& clientMutationId = {},
                      const QString& recurrenceScope = QStringLiteral("series"),
                      const QString& sendUpdates = QStringLiteral("none"),
                      qint64 expectedLocalRevision = -1,
                      const QString& dependencyMutationId = {});
  // Atomically updates the canonical event to a calendar on the same account
  // and, for remote providers, queues one daemon-private Move mutation.
  bool moveLocalEvent(Event* event, QString* errorMessage = nullptr,
                      const QString& clientMutationId = {},
                      const QString& recurrenceScope = QStringLiteral("series"),
                      const QString& sendUpdates = QStringLiteral("none"),
                      qint64 expectedLocalRevision = -1);
  // Atomically queues the create-then-delete sequence used for moves between
  // accounts/providers and detached recurrence occurrences. The source removal
  // depends on the destination create, so a crash cannot expose a half-queued
  // move or delete the source early. A detached source may be a newly generated
  // occurrence whose series master supplies the expected local revision.
  bool moveEventAcrossAccounts(
      const Event& source, Event* destination, QString* errorMessage = nullptr,
      const QString& clientMutationId = {},
      const QString& recurrenceScope = QStringLiteral("series"),
      const QString& sendUpdates = QStringLiteral("none"),
      qint64 expectedLocalRevision = -1);
  bool markLocalEventRemoved(const QString& eventId, QString* errorMessage = nullptr);
  [[nodiscard]] Event event(const QString& eventId,
                            QString* errorMessage = nullptr) const;
  [[nodiscard]] Event eventByRemoteId(const QString& calendarId,
                                      const QString& remoteId,
                                      QString* errorMessage = nullptr) const;
  [[nodiscard]] QList<Event> eventsBetween(const QDateTime& startUtc,
                                           const QDateTime& endUtc,
                                           const QStringList& calendarIds = {},
                                           QString* errorMessage = nullptr) const;
  // The 366-day statistics window can legitimately contain more than the
  // agenda's 10,000 occurrences. Keep the same expansion semantics with a
  // larger, still bounded, yearly budget.
  [[nodiscard]] QList<Event> dailyCountEventsBetween(
      const QDateTime& startUtc, const QDateTime& endUtc,
      const QStringList& calendarIds = {}, QString* errorMessage = nullptr) const;
  // Invitation reads deliberately stay daemon-private. They apply the same
  // recurrence semantics as eventsBetween(), but discard unrelated bounded
  // rows before decoding them from SQLite.
  [[nodiscard]] QList<Event> invitationEventsBetween(
      const QDateTime& startUtc, const QDateTime& endUtc,
      QString* errorMessage = nullptr) const;
  // Fetches invitation seen flags in bounded batches instead of issuing one
  // settings query per presentation row. Missing/invalid values remain false.
  [[nodiscard]] QHash<QString, bool> invitationSeenStates(
      const QStringList& eventIds, QString* errorMessage = nullptr) const;
  [[nodiscard]] QList<Event> eventsForCalendars(const QStringList& calendarIds,
                                                QString* errorMessage = nullptr) const;
  [[nodiscard]] Event eventByUid(const QString& calendarId, const QString& uid,
                                 const QString& recurrenceId = {},
                                 QString* errorMessage = nullptr) const;
  [[nodiscard]] QList<Event> eventsByUid(const QString& calendarId, const QString& uid,
                                         QString* errorMessage = nullptr) const;
  // Distinct guest and organizer addresses from cached events whose address
  // starts with, or whose name contains, prefix; most used first.
  [[nodiscard]] QJsonArray contactSuggestions(const QString& prefix, int limit,
                                              QString* errorMessage = nullptr) const;
  [[nodiscard]] QList<Event> searchEvents(const QString& text,
                                          const QStringList& calendarIds = {},
                                          int limit = 100, int offset = 0,
                                          QString* errorMessage = nullptr) const;
  // Applies every filter in the indexed SQL query before LIMIT/OFFSET and
  // returns the total for that exact filtered result set.
  [[nodiscard]] EventSearchPage searchEvents(const EventSearchQuery& search,
                                             QString* errorMessage = nullptr) const;

  [[nodiscard]] QList<OutboxItem> readyOutbox(int limit = 100,
                                              QString* errorMessage = nullptr) const;
  [[nodiscard]] QList<OutboxItem> outboxItems(int limit = 100,
                                              QString* errorMessage = nullptr) const;
  bool recoverExpiredOutbox(QString* errorMessage = nullptr);
  bool updateOutboxState(qint64 id, OutboxState state, int attempts,
                         const QDateTime& nextAttemptAt, const QString& errorCode = {},
                         const QString& errorMessage = {},
                         QString* databaseError = nullptr);
  bool completeOutbox(qint64 id, const Event* remoteEvent = nullptr,
                      QString* errorMessage = nullptr);
  // A provider acknowledgement that also returns a canonical resource snapshot
  // must commit both pieces of state together. If staging any parsed event fails,
  // the outbox item remains unacknowledged and startup recovery can safely retry.
  bool completeOutboxWithRemoteSyncBatch(
      qint64 id, const Event* remoteEvent, const Calendar& calendar,
      const QList<Event>& events, const QStringList& deletedRemoteIds = {},
      const QStringList& prunedRemoteIds = {}, QString* errorMessage = nullptr,
      const QList<ProviderResource>& providerResources = {});
  bool discardOutbox(qint64 id, QString* errorMessage = nullptr);

  [[nodiscard]] QList<CalendarSet> calendarSets(QString* errorMessage = nullptr) const;
  bool upsertCalendarSet(CalendarSet* set, QString* errorMessage = nullptr);
  bool removeCalendarSet(const QString& setId, QString* errorMessage = nullptr);
  bool activateCalendarSet(const QString& setId, QString* errorMessage = nullptr);

  [[nodiscard]] QList<Conflict> conflicts(bool unresolvedOnly = true,
                                          QString* errorMessage = nullptr) const;
  bool resolveConflict(qint64 id, const QString& strategy,
                       const QJsonObject& mergedEvent = {},
                       QString* errorMessage = nullptr);
  int resolveNewestConflicts(bool* queuedLocalWrites = nullptr,
                             QString* errorMessage = nullptr);

  [[nodiscard]] QList<ReminderJob> reminders(int limit = 100,
                                             QString* errorMessage = nullptr) const;
  [[nodiscard]] QList<ReminderJob> dueReminders(const QDateTime& now, int limit = 50,
                                                QString* errorMessage = nullptr) const;
  // Detached-exception reminders stay queued while their recurring master is
  // hidden by an active series removal. This makes delete undo restore the
  // existing jobs instead of allowing a notification through or discarding it.
  [[nodiscard]] bool hasPendingSeriesRemoval(const QString& calendarId,
                                             const QString& uid,
                                             QString* errorMessage = nullptr) const;
  bool claimReminderDelivery(qint64 id, const QString& claimToken,
                             const QDateTime& claimedAt,
                             const QDateTime& leaseExpiresAt, bool* claimed,
                             QString* errorMessage = nullptr);
  bool finishReminderDelivery(qint64 id, const QString& claimToken,
                              const QDateTime& deliveredAt,
                              QString* errorMessage = nullptr);
  bool releaseReminderDelivery(qint64 id, const QString& claimToken,
                               QString* errorMessage = nullptr);
  bool recoverExpiredReminderDeliveries(const QDateTime& recoveredAt,
                                        QString* errorMessage = nullptr);
  bool recoverClaimedNotificationDeliveries(const QDateTime& recoveredAt,
                                            QString* errorMessage = nullptr);
  bool snoozeReminder(qint64 id, int minutes, QString* errorMessage = nullptr);
  bool snoozeReminderAt(qint64 id, int minutes, const QDateTime& now,
                        QString* errorMessage = nullptr);
  // Snoozes until an absolute time, such as the event's start: later than
  // now and at most a day away.
  bool snoozeReminderUntil(qint64 id, const QDateTime& until, const QDateTime& now,
                           QString* errorMessage = nullptr);
  bool dismissReminder(qint64 id, QString* errorMessage = nullptr);
  // Dismisses due pending jobs on muted calendars and long-overdue jobs whose
  // occurrences have started or passed. Jobs for still-upcoming occurrences
  // survive the stale sweep so an offline daemon can catch up on warnings.
  // Returns how many jobs were dismissed.
  [[nodiscard]] qint64 dismissStaleReminders(const QDateTime& now, int graceSeconds,
                                             QString* errorMessage = nullptr);
  bool markReminderDelivered(qint64 id, QString* errorMessage = nullptr);
  // Recomputes pending reminder jobs of all-day events against the current
  // local zone (their fire time is local midnight). Snoozed jobs are kept, and
  // a slot that was already delivered or dismissed is never scheduled again.
  bool rebaseAllDayReminderJobs(const QDateTime& now, bool* changed = nullptr,
                                QString* errorMessage = nullptr);
  // Re-expands instances and reminder jobs, anchored at `now`, for up to
  // `limit` non-deleted recurring masters with reminders whose series has not
  // ended, ordered by id after `afterEventId`. Settled slots are kept as for
  // rebaseAllDayReminderJobs. Returns how many masters were processed (fewer
  // than `limit` means the pass is complete) and the last id via lastEventId,
  // or -1 on error.
  qsizetype extendReminderHorizons(const QDateTime& now, const QString& afterEventId,
                                   int limit, QString* lastEventId,
                                   QString* errorMessage = nullptr);
  // Daemon-private bookkeeping in the metadata table. Missing keys read empty.
  [[nodiscard]] QString metadataValue(const QString& key,
                                      QString* errorMessage = nullptr) const;
  bool setMetadataValue(const QString& key, const QString& value,
                        QString* errorMessage = nullptr);
  [[nodiscard]] QList<Event> notificationEventsForCalendars(
      const QStringList& calendarIds, QString* errorMessage = nullptr) const;
  bool claimNotificationDelivery(const QString& fingerprint, const QString& kind,
                                 const QString& eventId, qint64 eventRevision,
                                 const QDateTime& claimedAt, bool* claimed,
                                 QString* errorMessage = nullptr);
  bool finishNotificationDelivery(const QString& fingerprint,
                                  const QDateTime& deliveredAt,
                                  QString* errorMessage = nullptr);
  bool releaseNotificationDelivery(const QString& fingerprint,
                                   QString* errorMessage = nullptr);
  [[nodiscard]] bool hasAnyNotificationDeliveryForEvent(
      const QString& eventId, QString* errorMessage = nullptr) const;
  [[nodiscard]] bool hasCompletedNotificationDeliveryForEvent(
      const QString& eventId, QString* errorMessage = nullptr) const;
  [[nodiscard]] bool isNotificationDeliveryCompleted(
      const QString& fingerprint, QString* errorMessage = nullptr) const;
  // Persists durable baseline markers for the given invitation events so a
  // daemon restart does not re-notify or silently re-suppress them.
  bool persistInvitationBaselines(const QList<Event>& invitations,
                                  QString* errorMessage = nullptr);

  [[nodiscard]] QJsonValue providerState(const QString& accountId,
                                         const QString& calendarId, const QString& key,
                                         const QJsonValue& fallback = {},
                                         QString* errorMessage = nullptr) const;
  bool setProviderState(const QString& accountId, const QString& calendarId,
                        const QString& key, const QJsonValue& value,
                        QString* errorMessage = nullptr);
  bool clearProviderState(const QString& accountId, const QString& calendarId = {},
                          QString* errorMessage = nullptr);

  // Runs `classify` over every cached event row of the account and over the
  // event snapshots in its active outbox mutations and unresolved conflicts.
  // The classifier may change only `timeKind`; it must not edit other fields.
  // Changed rows get their series bounds, instances and reminder jobs rebuilt;
  // changed snapshots get only their "timeKind" key patched, so local edits
  // and mutation bookkeeping are kept verbatim. On success the provider-state
  // checkpoint `checkpointKey` is set to `checkpointVersion` in the same
  // savepoint: rows, snapshots, derived data and checkpoint commit together.
  using EventTimeKindClassifier = std::function<bool(Event*, QString*)>;
  bool reclassifyEventTimeKinds(const QString& accountId,
                                const EventTimeKindClassifier& classify,
                                const QString& checkpointKey, int checkpointVersion,
                                QString* errorMessage = nullptr);
  // Fills an event's empty raw payload from its retained provider resource.
  bool hydrateProviderResource(Event* event, QString* errorMessage = nullptr) const;

  bool upsertIcsSubscription(const IcsSubscription& subscription,
                             QString* errorMessage = nullptr);
  [[nodiscard]] IcsSubscription icsSubscription(const QString& accountId,
                                                QString* errorMessage = nullptr) const;
  [[nodiscard]] QList<IcsSubscription> icsSubscriptions(
      QString* errorMessage = nullptr) const;
  bool updateIcsSubscriptionResult(const QString& accountId, const QString& etag,
                                   const QString& lastModified,
                                   const QDateTime& successAt,
                                   const QString& errorCode = {},
                                   const QString& errorText = {},
                                   QString* errorMessage = nullptr);

  [[nodiscard]] QList<SyncCoverage> syncCoverage(const QString& calendarId,
                                                 QString* errorMessage = nullptr) const;
  [[nodiscard]] bool isSyncRangeCovered(const QString& calendarId,
                                        const QDateTime& startUtc,
                                        const QDateTime& endUtc,
                                        QString* errorMessage = nullptr) const;
  bool recordSyncCoverage(const QString& calendarId, const QDateTime& startUtc,
                          const QDateTime& endUtc, QString* errorMessage = nullptr);

  [[nodiscard]] QList<TaskList> taskLists(QString* errorMessage = nullptr) const;
  [[nodiscard]] TaskList taskList(const QString& listId,
                                  QString* errorMessage = nullptr) const;
  bool upsertTaskList(const TaskList& list, QString* errorMessage = nullptr);
  // Creates or updates a device-only task list (account_id = 'local-account').
  bool upsertLocalTaskList(TaskList* list, QString* errorMessage = nullptr);
  // Deletes a custom device-only task list (built-in 'local-tasks' is protected).
  bool removeLocalTaskList(const QString& listId, QString* errorMessage = nullptr);
  bool setTaskListEnabled(const QString& listId, bool enabled,
                          QString* errorMessage = nullptr);
  [[nodiscard]] QList<Task> tasks(const TaskQuery& filter,
                                  QString* errorMessage = nullptr) const;
  [[nodiscard]] Task task(const QString& taskId, QString* errorMessage = nullptr) const;
  // Creates or updates a task from a client edit. Device-only lists are
  // written as is; other lists mark the task dirty with the provider write it
  // still needs. expectedLocalRevision (when not -1) guards against
  // overwriting a newer edit. Completing a recurring task spawns its next open
  // occurrence and returns it via nextRecurringTask when supplied.
  bool saveLocalTask(Task* task, qint64 expectedLocalRevision = -1,
                     QString* errorMessage = nullptr,
                     Task* nextRecurringTask = nullptr);
  // Moves a task between writable lists. Local-to-local moves update list_id in
  // place; moves involving a provider list create in the destination and remove
  // the source so a destination failure never drops the task.
  bool moveLocalTask(const QString& taskId, const QString& targetListId,
                     qint64 expectedLocalRevision = -1, Task* movedOut = nullptr,
                     QString* errorMessage = nullptr);
  bool removeLocalTask(const QString& taskId, QString* errorMessage = nullptr);

  // Task reminders.
  [[nodiscard]] QList<TaskReminderJob> taskReminders(
      int limit = 100, QString* errorMessage = nullptr) const;
  [[nodiscard]] QList<TaskReminderJob> dueTaskReminders(
      const QDateTime& now, int limit = 50, QString* errorMessage = nullptr) const;
  bool claimTaskReminderDelivery(qint64 id, const QString& claimToken,
                                 const QDateTime& claimedAt,
                                 const QDateTime& leaseExpiresAt, bool* claimed,
                                 QString* errorMessage = nullptr);
  bool finishTaskReminderDelivery(qint64 id, const QString& claimToken,
                                  const QDateTime& deliveredAt,
                                  QString* errorMessage = nullptr);
  bool releaseTaskReminderDelivery(qint64 id, const QString& claimToken,
                                   QString* errorMessage = nullptr);
  bool recoverExpiredTaskReminderDeliveries(const QDateTime& recoveredAt,
                                            QString* errorMessage = nullptr);
  bool snoozeTaskReminder(qint64 id, int minutes, const QDateTime& now,
                          QString* errorMessage = nullptr);
  bool dismissTaskReminder(qint64 id, QString* errorMessage = nullptr);
  bool rebuildTaskReminderJobs(const Task& task, QString* errorMessage = nullptr);
  bool rebuildAllTaskReminderJobs(QString* errorMessage = nullptr);

  // Provider sync. remoteId is the provider identity (a CalDAV resource URL
  // or a Google task id).
  [[nodiscard]] TaskList taskListByRemoteId(const QString& accountId,
                                            const QString& remoteId,
                                            QString* errorMessage = nullptr) const;
  // Every provider id stored for a list, removals still owed included.
  [[nodiscard]] QSet<QString> taskRemoteIds(const QString& listId,
                                            QString* errorMessage = nullptr) const;
  bool removeTaskList(const QString& listId, QString* errorMessage = nullptr);
  // Tasks with a provider write still owed, removals included, oldest first.
  [[nodiscard]] QList<Task> pendingTaskWrites(const QString& listId,
                                              QString* errorMessage = nullptr) const;
  // Applies a provider snapshot of a list. Tasks with a write still owed keep
  // their local state. With complete set, clean tasks missing from the
  // snapshot are removed. changed reports whether any row moved.
  bool applyRemoteTasks(const QString& listId, const QList<Task>& remote, bool complete,
                        bool* changed = nullptr, QString* errorMessage = nullptr);
  // Records a provider acknowledgement. A removal deletes the row. When the
  // task was edited again after sentRevision, it stays owed as an update.
  // Otherwise the row takes the uploaded fields (they can include changes
  // merged in from the provider) when uploaded is given.
  bool completeTaskWrite(const QString& taskId, qint64 sentRevision,
                         const QString& remoteId, const QString& etag,
                         const QString& rawPayload, const QString& rawFormat,
                         const Task* uploaded = nullptr,
                         QString* errorMessage = nullptr);

  [[nodiscard]] QJsonValue setting(const QString& key, const QJsonValue& fallback = {},
                                   QString* errorMessage = nullptr) const;
  bool setSetting(const QString& key, const QJsonValue& value,
                  QString* errorMessage = nullptr);

 private:
  bool migrate(QString* errorMessage);
  bool ensureOutboxMoveSchema(QString* errorMessage);
  bool ensureConflictUniquenessSchema(QString* errorMessage);
  bool ensureReminderDeliverySchema(QString* errorMessage);
  bool ensureSyncCoverageSchema(QString* errorMessage);
  bool ensureProviderResourcesSchema(QString* errorMessage);
  bool ensureReadPerformanceIndexes(QString* errorMessage);
  bool ensureTaskSchema(QString* errorMessage);
  bool repairInclusiveAllDayEndDates(QString* errorMessage);
  bool migrateSeriesBounds(QString* errorMessage);
  bool migrateEventColor(QString* errorMessage);
  bool migrateTaskRecurrenceAndReminders(QString* errorMessage);
  bool repairSeriesBounds(QString* errorMessage);
  bool archiveLegacyDatabase(const QString& path, QString* errorMessage);
  bool execute(const QString& sql, QString* errorMessage) const;
  bool bumpChangeRevision(QString* errorMessage = nullptr) const;
  bool upsertEventRecord(const Event& event, QString* errorMessage,
                         bool omitProviderPayload = false);
  bool applyRemoteEventInternal(Event event, QString* errorMessage, bool* conflicted,
                                bool omitProviderPayload);
  bool upsertProviderResource(const ProviderResource& resource, QString* errorMessage);
  bool removeOrphanedProviderResources(const QString& calendarId,
                                       QString* errorMessage);
  bool hydrateProviderResources(QList<Event>* events,
                                QString* errorMessage = nullptr) const;
  [[nodiscard]] static QString providerResourceKey(const QString& remoteId);
  bool completeOutboxInternal(qint64 id, const Event* remoteEvent,
                              bool manageTransaction, QString* errorMessage);
  bool upsertUnresolvedConflict(const QString& eventId, qint64 mutationId,
                                const QString& kind, const QString& localRevision,
                                const QString& remoteRevision,
                                const QJsonObject& localSnapshot,
                                const QJsonObject& remoteSnapshot,
                                const QString& remotePayload,
                                const QDateTime& createdAt, QString* errorMessage);
  // `now` anchors the expansion windows; an invalid value means the clock.
  bool rebuildEventInstances(const Event& event, QString* errorMessage,
                             const QDateTime& now = {});
  // Replace drops the event's pending/snoozed jobs and schedules afresh (an
  // edit). Reconcile keeps pending jobs whose fingerprint is unchanged, drops
  // the rest, and never re-creates a slot that is already settled.
  enum class ReminderRebuildMode { Replace, Reconcile };
  bool rebuildReminderJobs(const Event& event, QString* errorMessage,
                           const QDateTime& now = {},
                           ReminderRebuildMode mode = ReminderRebuildMode::Replace,
                           bool* changed = nullptr);
  bool reconcileReminderJobs(QList<Event> events, const QDateTime& now,
                             bool rebuildInstances, bool* changed,
                             QString* errorMessage);
  bool removeRemoteEventInternal(const QString& calendarId, const QString& remoteId,
                                 const QString& remotePayload, QString* errorMessage,
                                 bool* conflicted, bool manageTransaction);
  bool mergeSyncCoverageInternal(const QString& calendarId, const QDateTime& startUtc,
                                 const QDateTime& endUtc, QString* errorMessage);
  bool activeMoveReservesRemote(const QString& calendarId, const QString& remoteId,
                                bool* reserved, QString* errorMessage = nullptr) const;
  [[nodiscard]] Event eventFromQuery(const QSqlQuery& query) const;
  [[nodiscard]] OutboxItem outboxFromQuery(const QSqlQuery& query) const;
  [[nodiscard]] QList<Event> eventsBetweenInternal(const QDateTime& startUtc,
                                                   const QDateTime& endUtc,
                                                   const QStringList& calendarIds,
                                                   bool invitationsOnly,
                                                   qsizetype maximumOccurrences,
                                                   qsizetype maximumExpansionSteps,
                                                   QString* errorMessage) const;

  QString m_connectionName;
  QSqlDatabase m_database;
  mutable RecurrenceExpansionCache m_expansionCache;
};

}  // namespace omacalendar
