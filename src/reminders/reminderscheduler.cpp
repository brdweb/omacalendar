#include "reminders/reminderscheduler.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QProcess>
#include <QStandardPaths>
#include <QTime>
#include <QTimeZone>
#include <QTimer>
#include <QUrlQuery>
#include <QUuid>
#include <algorithm>
#include <utility>

namespace omacalendar {
namespace {

constexpr auto kDesktopEntry = "org.omacalendar.OmaCalendar";
constexpr int kReminderClaimLeaseSeconds = 2 * 60;
// Above this many simultaneous invitations a single digest notification is
// sent instead of one notification per invitation.
constexpr int kInvitationDigestThreshold = 5;
// Invitations for occurrences that ended before this cutoff are imported
// silently (fingerprint recorded, no notification). Covers historical
// invitation backfill after adding a calendar with past invites.
constexpr int kInvitationPastCutoffHours = 48;
// Reminder bookkeeping kept in the database metadata table.
constexpr auto kReminderTimeZoneKey = "reminder_time_zone";
constexpr auto kHorizonRefreshedAtKey = "reminder_horizon_refreshed_at";
constexpr int kHorizonStartDelayMs = 60 * 1000;
constexpr int kHorizonCheckIntervalMs = 24 * 60 * 60 * 1000;

QString notificationPrivacy(const Database* database) {
  return database == nullptr ? QStringLiteral("generic")
                             : database
                                   ->setting(QStringLiteral("notificationPrivacy"),
                                             QStringLiteral("generic"))
                                   .toString();
}

// The freedesktop notification summary is plain text (servers escape it
// themselves), so titles go there verbatim. Bodies may carry markup and get
// the escaped form.
QString eventTitle(const Event& event) {
  return event.summary.trimmed().isEmpty()
             ? QCoreApplication::translate("omacalendar::ReminderScheduler",
                                           "Calendar event")
             : event.summary;
}

// "Wed 9:30 AM" under the C locale (what the daemon's systemd unit usually
// gets); the session's weekday names and short time format otherwise.
QString reminderStartLabel(const QDateTime& start) {
  const QLocale locale;
  if (locale.language() == QLocale::C) {
    return start.toString(QStringLiteral("ddd h:mm AP"));
  }
  return locale.toString(start, QStringLiteral("ddd ")) +
         locale.toString(start.time(), QLocale::ShortFormat);
}

QString escapedEventTitle(const Event& event) {
  return eventTitle(event).toHtmlEscaped();
}

QString invitationDigestFingerprint(QStringList memberFingerprints,
                                    const bool changedOnly) {
  std::sort(memberFingerprints.begin(), memberFingerprints.end());
  QCryptographicHash hash(QCryptographicHash::Sha256);
  hash.addData(QByteArrayLiteral("invitation-digest:v1\n"));
  hash.addData(changedOnly ? QByteArrayLiteral("changed-only\n")
                           : QByteArrayLiteral("new-or-mixed\n"));
  for (const QString& fingerprint : std::as_const(memberFingerprints)) {
    const QByteArray encoded = fingerprint.toUtf8();
    hash.addData(QByteArray::number(encoded.size()));
    hash.addData(QByteArrayLiteral(":"));
    hash.addData(encoded);
    hash.addData(QByteArrayLiteral("\n"));
  }
  return QStringLiteral("invitation-digest:v1:") +
         QString::fromLatin1(hash.result().toHex());
}

// Only absolute http(s) links with a host may be opened from a notification,
// as in the desktop app.
QUrl meetingUrl(const QString& value) {
  if (value.isEmpty() || value != value.trimmed()) {
    return {};
  }
  const QUrl url(value, QUrl::StrictMode);
  const QString scheme = url.scheme().toLower();
  if (!url.isValid() || url.isRelative() || url.host().isEmpty() ||
      (scheme != QStringLiteral("http") && scheme != QStringLiteral("https"))) {
    return {};
  }
  return url;
}

}  // namespace

FreedesktopNotificationBackend::FreedesktopNotificationBackend(QObject* parent)
    : NotificationBackend(parent),
      m_interface(new QDBusInterface(QStringLiteral("org.freedesktop.Notifications"),
                                     QStringLiteral("/org/freedesktop/Notifications"),
                                     QStringLiteral("org.freedesktop.Notifications"),
                                     QDBusConnection::sessionBus(), this)) {
  QDBusConnection::sessionBus().connect(
      QStringLiteral("org.freedesktop.Notifications"),
      QStringLiteral("/org/freedesktop/Notifications"),
      QStringLiteral("org.freedesktop.Notifications"), QStringLiteral("ActionInvoked"),
      this, SLOT(onActionInvoked(uint, QString)));
  if (m_interface->isValid()) {
    auto* watcher = new QDBusPendingCallWatcher(
        m_interface->asyncCall(QStringLiteral("GetCapabilities")), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher]() {
      const QDBusPendingReply<QStringList> reply = *watcher;
      if (!reply.isError()) {
        m_supportsActions = reply.value().contains(QStringLiteral("actions"));
      }
      watcher->deleteLater();
    });
  }
}

FreedesktopNotificationBackend::~FreedesktopNotificationBackend() = default;

void FreedesktopNotificationBackend::send(const CalendarNotification& notification) {
  if (m_interface == nullptr || !m_interface->isValid()) {
    QTimer::singleShot(0, this,
                       [this, fingerprint = notification.fingerprint,
                        deliveryToken = notification.deliveryToken]() {
                         emit notificationResult(
                             fingerprint, deliveryToken, 0,
                             QStringLiteral("Notification service unavailable"));
                       });
    return;
  }
  QStringList actions = notification.actions;
  if (!m_supportsActions) {
    const qsizetype defaultIndex = actions.indexOf(QStringLiteral("default"));
    actions =
        defaultIndex >= 0 && defaultIndex % 2 == 0 && defaultIndex + 1 < actions.size()
            ? QStringList{actions.at(defaultIndex), actions.at(defaultIndex + 1)}
            : QStringList{};
  }
  const QVariantList arguments{
      QStringLiteral("OmaCalendar"),
      uint(0),
      QString::fromLatin1(kDesktopEntry),
      notification.summary,
      notification.body,
      actions,
      notification.hints,
      notification.timeoutMilliseconds,
  };
  auto* watcher = new QDBusPendingCallWatcher(
      m_interface->asyncCallWithArgumentList(QStringLiteral("Notify"), arguments),
      this);
  connect(watcher, &QDBusPendingCallWatcher::finished, this,
          [this, watcher, fingerprint = notification.fingerprint,
           deliveryToken = notification.deliveryToken]() {
            const QDBusPendingReply<uint> reply = *watcher;
            if (reply.isError()) {
              emit notificationResult(fingerprint, deliveryToken, 0,
                                      reply.error().message());
            } else {
              emit notificationResult(fingerprint, deliveryToken, reply.value(), {});
            }
            watcher->deleteLater();
          });
}

void FreedesktopNotificationBackend::onActionInvoked(const uint notificationId,
                                                     const QString& action) {
  emit actionInvoked(notificationId, action);
}

QStringList ReminderScheduler::linkOpenerCommand(const QUrl& url,
                                                 const bool underSystemd,
                                                 const QString& systemdRun) {
  const QString target = url.toString(QUrl::FullyEncoded);
  if (underSystemd && !systemdRun.isEmpty()) {
    // A sandboxed service must not become the parent of the browser or
    // meeting client: start xdg-open in its own transient user unit instead.
    return {systemdRun,
            QStringLiteral("--user"),
            QStringLiteral("--quiet"),
            QStringLiteral("--collect"),
            QStringLiteral("--no-block"),
            QStringLiteral("--"),
            QStringLiteral("xdg-open"),
            target};
  }
  return {QStringLiteral("xdg-open"), target};
}

ReminderScheduler::ReminderScheduler(Database* database, QObject* parent)
    : ReminderScheduler(
          database, new FreedesktopNotificationBackend(),
          []() { return QDateTime::currentDateTimeUtc(); },
          [](const QUrl& url) {
            QStringList command = linkOpenerCommand(
                url, qEnvironmentVariableIsSet("INVOCATION_ID"),
                QStandardPaths::findExecutable(QStringLiteral("systemd-run")));
            const QString program = command.takeFirst();
            return QProcess::startDetached(program, command);
          },
          parent) {
  m_backend->setParent(this);
  connectSystemSleep();
}

ReminderScheduler::ReminderScheduler(Database* database, NotificationBackend* backend,
                                     NowProvider nowProvider, LinkOpener linkOpener,
                                     QObject* parent)
    : QObject(parent),
      m_database(database),
      m_backend(backend),
      m_nowProvider(std::move(nowProvider)),
      m_linkOpener(std::move(linkOpener)) {
  m_timer.setInterval(30000);
  connect(&m_timer, &QTimer::timeout, this, &ReminderScheduler::checkNow);
  connect(&m_horizonTimer, &QTimer::timeout, this, [this]() {
    // The first refresh runs shortly after start; later ones daily.
    m_horizonTimer.start(kHorizonCheckIntervalMs);
    refreshReminderHorizons();
  });
  initializeBackend();
}

QDateTime ReminderScheduler::now() const {
  return m_nowProvider ? m_nowProvider().toUTC() : QDateTime::currentDateTimeUtc();
}

void ReminderScheduler::initializeBackend() {
  if (m_backend == nullptr) {
    return;
  }
  connect(m_backend, &NotificationBackend::notificationResult, this,
          &ReminderScheduler::onNotificationResult);
  connect(m_backend, &NotificationBackend::actionInvoked, this,
          &ReminderScheduler::onActionInvoked);
}

void ReminderScheduler::connectSystemSleep() {
  QDBusConnection::systemBus().connect(QStringLiteral("org.freedesktop.login1"),
                                       QStringLiteral("/org/freedesktop/login1"),
                                       QStringLiteral("org.freedesktop.login1.Manager"),
                                       QStringLiteral("PrepareForSleep"), this,
                                       SLOT(onPrepareForSleep(bool)));
}

void ReminderScheduler::start() {
  if (m_database == nullptr || !m_database->isOpen()) {
    return;
  }
  QString error;
  if (!m_database->recoverClaimedNotificationDeliveries(now(), &error)) {
    emit notificationError(QStringLiteral("recovery"), error);
  } else {
    QStringList calendarIds;
    for (const Calendar& calendar : m_database->calendars({}, &error)) {
      if (calendar.enabled) {
        calendarIds.append(calendar.id);
      }
    }
    if (!error.isEmpty()) {
      emit notificationError(QStringLiteral("invitation-scan"), error);
    } else if (baselineInvitations(calendarIds)) {
      for (const QString& calendarId : std::as_const(calendarIds)) {
        m_initializedInvitationCalendars.insert(calendarId);
      }
      scanInvitations(calendarIds);
    }
  }
  checkTimeZone();
  m_timer.start();
  m_horizonTimer.start(kHorizonStartDelayMs);
  QTimer::singleShot(0, this, &ReminderScheduler::checkNow);
}

void ReminderScheduler::stop() {
  m_timer.stop();
  m_horizonTimer.stop();
}

void ReminderScheduler::checkTimeZone() {
  if (m_database == nullptr || !m_database->isOpen()) {
    return;
  }
  const QByteArray zone = QTimeZone::systemTimeZoneId();
  if (!m_reminderTimeZone.isEmpty() && zone == m_reminderTimeZone) {
    return;
  }
  QString error;
  const QString stored =
      m_database->metadataValue(QString::fromLatin1(kReminderTimeZoneKey), &error);
  if (!error.isEmpty()) {
    emit notificationError(QStringLiteral("time-zone"), error);
    return;
  }
  if (stored != QString::fromUtf8(zone)) {
    // All-day reminders fire relative to local midnight; their stored UTC fire
    // times were computed under the previous zone.
    bool changed = false;
    if (!m_database->rebaseAllDayReminderJobs(now(), &changed, &error) ||
        !m_database->setMetadataValue(QString::fromLatin1(kReminderTimeZoneKey),
                                      QString::fromUtf8(zone), &error)) {
      emit notificationError(QStringLiteral("time-zone"), error);
      return;
    }
    if (changed) {
      emit reminderStateChanged();
    }
  }
  m_reminderTimeZone = zone;
}

void ReminderScheduler::refreshReminderHorizons() {
  if (m_horizonRunning || m_database == nullptr || !m_database->isOpen()) {
    return;
  }
  QString error;
  const QDateTime last = dateTimeFromIso(
      m_database->metadataValue(QString::fromLatin1(kHorizonRefreshedAtKey), &error));
  if (!error.isEmpty()) {
    emit notificationError(QStringLiteral("reminder-horizon"), error);
    return;
  }
  const QDateTime current = now();
  if (last.isValid() && last <= current &&
      last.addDays(kHorizonRefreshDays) > current) {
    return;
  }
  m_horizonRunning = true;
  m_horizonCursor.clear();
  extendHorizonChunk();
}

void ReminderScheduler::extendHorizonChunk() {
  if (m_database == nullptr || !m_database->isOpen()) {
    m_horizonRunning = false;
    return;
  }
  const QDateTime current = now();
  QString error;
  QString last;
  const qsizetype processed = m_database->extendReminderHorizons(
      current, m_horizonCursor, kHorizonChunkSize, &last, &error);
  if (processed < 0) {
    m_horizonRunning = false;
    emit notificationError(QStringLiteral("reminder-horizon"), error);
    return;
  }
  if (processed >= kHorizonChunkSize) {
    // Yield to the event loop between chunks so IPC stays responsive.
    m_horizonCursor = last;
    QTimer::singleShot(0, this, &ReminderScheduler::extendHorizonChunk);
    return;
  }
  m_horizonRunning = false;
  m_horizonCursor.clear();
  if (!m_database->setMetadataValue(QString::fromLatin1(kHorizonRefreshedAtKey),
                                    isoUtc(current), &error)) {
    emit notificationError(QStringLiteral("reminder-horizon"), error);
    return;
  }
  emit reminderStateChanged();
}

bool ReminderScheduler::isInQuietHours(const QDateTime& utcNow) const {
  if (m_database == nullptr || !m_database->isOpen()) {
    return false;
  }
  const QJsonValue enabledVal =
      m_database->setting(QStringLiteral("quietHoursEnabled"), false);
  const bool enabled =
      enabledVal.toBool() || enabledVal.toString() == QStringLiteral("true");
  if (!enabled) {
    return false;
  }
  const int startHour = std::clamp(
      m_database->setting(QStringLiteral("quietHoursStart"), 22).toInt(22), 0, 23);
  const int endHour = std::clamp(
      m_database->setting(QStringLiteral("quietHoursEnd"), 7).toInt(7), 0, 23);
  if (startHour == endHour) {
    return false;
  }
  const int hour = utcNow.toLocalTime().time().hour();
  return startHour > endHour ? (hour >= startHour || hour < endHour)
                             : (hour >= startHour && hour < endHour);
}

void ReminderScheduler::checkNow() {
  if (m_sleeping || m_database == nullptr || !m_database->isOpen() ||
      m_backend == nullptr) {
    return;
  }
  checkTimeZone();
  const QDateTime current = now();
  QString error;
  if (!m_database->recoverExpiredReminderDeliveries(current, &error)) {
    emit notificationError(QStringLiteral("recovery"), error);
    return;
  }
  if (!m_database->recoverExpiredTaskReminderDeliveries(current, &error)) {
    emit notificationError(QStringLiteral("task-recovery"), error);
    return;
  }
  if (isInQuietHours(current)) {
    return;
  }
  if (!m_deferredCalendarIds.isEmpty()) {
    const QStringList deferred = std::exchange(m_deferredCalendarIds, {});
    QStringList initializedCalendarIds;
    for (const QString& calendarId : deferred) {
      if (m_initializedInvitationCalendars.contains(calendarId)) {
        initializedCalendarIds.append(calendarId);
      }
    }
    scanInvitations(initializedCalendarIds);
  }
  const qint64 dismissed =
      m_database->dismissStaleReminders(current, kStaleReminderGraceSeconds, &error);
  if (dismissed < 0) {
    emit notificationError(QStringLiteral("stale-sweep"), error);
    return;
  }
  if (dismissed > 0) {
    emit reminderStateChanged();
  }
  for (auto iterator = m_pending.begin(); iterator != m_pending.end();) {
    if ((iterator->kind == DeliveryKind::Reminder ||
         iterator->kind == DeliveryKind::TaskReminder) &&
        iterator->leaseExpiresAt.isValid() && iterator->leaseExpiresAt <= current) {
      iterator = m_pending.erase(iterator);
    } else {
      ++iterator;
    }
  }
  error.clear();
  const QList<ReminderJob> due = m_database->dueReminders(current, 100, &error);
  if (!error.isEmpty()) {
    emit notificationError(QStringLiteral("reminder-query"), error);
    return;
  }
  bool progressed = false;
  for (const ReminderJob& reminder : due) {
    progressed = deliver(reminder) || progressed;
  }
  const QJsonValue taskRemindersEnabledVal =
      m_database->setting(QStringLiteral("taskRemindersEnabled"), true);
  const bool taskRemindersEnabled =
      taskRemindersEnabledVal.isUndefined() || taskRemindersEnabledVal.isNull() ||
      taskRemindersEnabledVal.toBool() ||
      taskRemindersEnabledVal.toString() == QStringLiteral("true");
  if (taskRemindersEnabled) {
    QString taskError;
    const QList<TaskReminderJob> dueTasks =
        m_database->dueTaskReminders(current, 100, &taskError);
    if (!taskError.isEmpty()) {
      emit notificationError(QStringLiteral("task-reminder-query"), taskError);
    } else {
      for (const TaskReminderJob& reminder : dueTasks) {
        progressed = deliverTask(reminder) || progressed;
      }
    }
  }
  // A full window with progress means a backlog is still waiting; drain it on
  // the next loop turn instead of waiting a whole timer interval. Without
  // progress (e.g. a failing backend) the timer interval applies instead.
  if (progressed && due.size() >= 100) {
    QTimer::singleShot(0, this, &ReminderScheduler::checkNow);
  }
}

void ReminderScheduler::eventsChanged(const QStringList& calendarIds) {
  if (m_sleeping || isInQuietHours(now())) {
    for (const QString& calendarId : calendarIds) {
      if (!m_deferredCalendarIds.contains(calendarId)) {
        m_deferredCalendarIds.append(calendarId);
      }
    }
    return;
  }
  QStringList initializedCalendarIds;
  for (const QString& calendarId : calendarIds) {
    if (m_initializedInvitationCalendars.contains(calendarId)) {
      initializedCalendarIds.append(calendarId);
    }
  }
  scanInvitations(initializedCalendarIds);
  checkNow();
}

void ReminderScheduler::tasksChanged(const QStringList&) { checkNow(); }

void ReminderScheduler::syncCompleted(const QString& accountId) {
  if (m_database == nullptr || !m_database->isOpen() || accountId.isEmpty()) {
    return;
  }
  QString error;
  QStringList newCalendarIds;
  for (const Calendar& calendar : m_database->calendars(accountId, &error)) {
    if (calendar.enabled && !m_initializedInvitationCalendars.contains(calendar.id)) {
      newCalendarIds.append(calendar.id);
    }
  }
  if (!error.isEmpty()) {
    emit notificationError(QStringLiteral("invitation-baseline"), error);
    return;
  }
  if (baselineInvitations(newCalendarIds)) {
    for (const QString& calendarId : std::as_const(newCalendarIds)) {
      m_initializedInvitationCalendars.insert(calendarId);
    }
  }
}

void ReminderScheduler::handlePrepareForSleep(const bool sleeping) {
  m_sleeping = sleeping;
  if (!sleeping) {
    const QStringList changedCalendars = std::exchange(m_deferredCalendarIds, {});
    QTimer::singleShot(0, this, [this, changedCalendars]() {
      if (!changedCalendars.isEmpty()) {
        eventsChanged(changedCalendars);
      } else {
        checkNow();
      }
    });
  }
}

bool ReminderScheduler::deliver(const ReminderJob& reminder) {
  const Event event = m_database->event(reminder.eventId);
  if (event.id.isEmpty() || event.deleted ||
      event.status.compare(QStringLiteral("cancelled"), Qt::CaseInsensitive) == 0) {
    if (m_database->dismissReminder(reminder.id)) {
      emit reminderStateChanged();
    }
    return false;
  }
  if (!event.recurrenceId.isEmpty()) {
    QString seriesError;
    const bool seriesRemovalPending =
        m_database->hasPendingSeriesRemoval(event.calendarId, event.uid, &seriesError);
    if (!seriesError.isEmpty()) {
      emit notificationError(reminder.fingerprint, seriesError);
      return false;
    }
    if (seriesRemovalPending) {
      // Keep the job pending: acknowledgement deletes the whole series and its
      // jobs atomically, while undo makes this same job deliverable again.
      return false;
    }
  }
  const QDateTime claimedAt = now();
  const QDateTime leaseExpiresAt = claimedAt.addSecs(kReminderClaimLeaseSeconds);
  const QString deliveryToken = QUuid::createUuid().toString(QUuid::WithoutBraces);
  // Defensive re-check for jobs that aged past the grace window between the
  // due query and this claim (e.g. a long event-loop stall). Snoozed jobs are
  // explicit user intent and always deliver. An unparseable occurrence id is
  // not evidence of a past occurrence: the due query resolves chronology from
  // event_instances, so only a validly parsed past occurrence dismisses here.
  if (reminder.state.compare(QStringLiteral("pending"), Qt::CaseInsensitive) == 0 &&
      reminder.fireAt < claimedAt.addSecs(-kStaleReminderGraceSeconds)) {
    bool occurrenceStarted = false;
    if (event.allDay) {
      const QString identity = canonicalRecurrenceIdentity(
          reminder.occurrenceId, true, event.timeKind, event.startTimeZone);
      const QDate occurrenceDate =
          identity.startsWith(QStringLiteral("D:"))
              ? QDate::fromString(identity.sliced(2), Qt::ISODate)
              : QDate{};
      occurrenceStarted =
          occurrenceDate.isValid() && occurrenceDate <= claimedAt.toLocalTime().date();
    } else {
      const QDateTime occurrence = dateTimeFromIso(reminder.occurrenceId);
      occurrenceStarted = occurrence.isValid() && occurrence <= claimedAt;
    }
    if (occurrenceStarted) {
      if (m_database->dismissReminder(reminder.id)) {
        emit reminderStateChanged();
      }
      return false;
    }
  }
  bool claimed = false;
  QString error;
  if (!m_database->claimReminderDelivery(reminder.id, deliveryToken, claimedAt,
                                         leaseExpiresAt, &claimed, &error)) {
    emit notificationError(reminder.fingerprint, error);
    return false;
  }
  if (!claimed) {
    return false;
  }
  PendingDelivery pending;
  pending.kind = DeliveryKind::Reminder;
  pending.reminderId = reminder.id;
  pending.eventId = event.id;
  pending.occurrenceId = reminder.occurrenceId;
  pending.fingerprint = QStringLiteral("reminder:") + reminder.fingerprint;
  pending.deliveryToken = deliveryToken;
  pending.leaseExpiresAt = leaseExpiresAt;
  pending.joinUrl = meetingUrl(event.conferenceUrl);
  if (!pending.joinUrl.isValid()) {
    pending.joinUrl = meetingUrl(detectedMeetingUrl(event.url));
  }
  if (!event.allDay) {
    const QDateTime occurrence = dateTimeFromIso(reminder.occurrenceId);
    pending.occurrenceStart = occurrence.isValid() ? occurrence : event.startUtc;
  }
  m_pending.insert(deliveryToken, pending);
  CalendarNotification notification =
      reminderNotification(event, reminder, pending.joinUrl, pending.occurrenceStart);
  notification.deliveryToken = deliveryToken;
  m_backend->send(notification);
  return true;
}

bool ReminderScheduler::deliverTask(const TaskReminderJob& reminder) {
  const Task task = m_database->task(reminder.taskId);
  if (task.id.isEmpty() || task.deleted || task.completed) {
    if (m_database->dismissTaskReminder(reminder.id)) {
      emit reminderStateChanged();
    }
    return false;
  }
  const QDateTime claimedAt = now();
  const QDateTime leaseExpiresAt = claimedAt.addSecs(kReminderClaimLeaseSeconds);
  const QString deliveryToken = QUuid::createUuid().toString(QUuid::WithoutBraces);
  bool claimed = false;
  QString error;
  if (!m_database->claimTaskReminderDelivery(reminder.id, deliveryToken, claimedAt,
                                             leaseExpiresAt, &claimed, &error)) {
    emit notificationError(reminder.fingerprint, error);
    return false;
  }
  if (!claimed) {
    return false;
  }
  PendingDelivery pending;
  pending.kind = DeliveryKind::TaskReminder;
  pending.reminderId = reminder.id;
  pending.taskId = task.id;
  pending.fingerprint = reminder.fingerprint;
  pending.deliveryToken = deliveryToken;
  pending.leaseExpiresAt = leaseExpiresAt;
  m_pending.insert(deliveryToken, pending);
  CalendarNotification notification = taskReminderNotification(task, reminder);
  notification.deliveryToken = deliveryToken;
  m_backend->send(notification);
  return true;
}

CalendarNotification ReminderScheduler::taskReminderNotification(
    const Task& task, const TaskReminderJob& reminder) const {
  CalendarNotification notification;
  notification.fingerprint = reminder.fingerprint;
  const QString privacy = notificationPrivacy(m_database);
  const QString title =
      task.title.trimmed().isEmpty() ? tr("Task due") : task.title.trimmed();
  notification.summary = tr("Task reminder");
  if (privacy == QStringLiteral("full_details")) {
    notification.summary = title;
    notification.body = task.dueUtc.isValid()
                            ? reminderStartLabel(task.dueUtc.toLocalTime())
                            : tr("Due %1").arg(task.dueDate.toString(Qt::ISODate));
  } else if (privacy == QStringLiteral("title_only")) {
    notification.summary = title;
  } else {
    notification.body = tr("A task is due");
  }
  notification.actions = {QStringLiteral("default"),      tr("Open"),
                          QStringLiteral("completeTask"), tr("Mark done"),
                          QStringLiteral("snooze15"),     tr("Snooze 15 min"),
                          QStringLiteral("snooze60"),     tr("Snooze 1 hour"),
                          QStringLiteral("dismiss"),      tr("Dismiss")};
  notification.hints = {
      {QStringLiteral("desktop-entry"), QString::fromLatin1(kDesktopEntry)},
      {QStringLiteral("category"), QStringLiteral("x-omacalendar.task")},
      {QStringLiteral("x-omacalendar-fingerprint"), notification.fingerprint},
  };
  return notification;
}

bool ReminderScheduler::baselineInvitations(const QStringList& calendarIds) {
  if (calendarIds.isEmpty()) {
    return true;
  }
  QString error;
  const QList<Event> invitations =
      m_database->notificationEventsForCalendars(calendarIds, &error);
  if (!error.isEmpty()) {
    emit notificationError(QStringLiteral("invitation-baseline"), error);
    return false;
  }
  // Durable baselines survive daemon restarts. Only events without any
  // durable delivery record are baselined here: re-recording the current
  // fingerprint of a known event would swallow changes that arrived while
  // the daemon was offline.
  QList<Event> fresh;
  fresh.reserve(invitations.size());
  for (const Event& event : invitations) {
    error.clear();
    const bool durable =
        m_database->hasAnyNotificationDeliveryForEvent(event.id, &error);
    if (!error.isEmpty()) {
      emit notificationError(QStringLiteral("invitation-baseline"), error);
      return false;
    }
    if (!durable) {
      fresh.append(event);
    }
  }
  if (fresh.isEmpty()) {
    return true;
  }
  if (!m_database->persistInvitationBaselines(fresh, &error)) {
    emit notificationError(QStringLiteral("invitation-baseline"), error);
    return false;
  }
  for (const Event& event : fresh) {
    m_invitationBaseline.insert(event.id, invitationFingerprint(event));
  }
  return true;
}

void ReminderScheduler::scanInvitations(const QStringList& calendarIds) {
  if (m_database == nullptr || !m_database->isOpen() || m_backend == nullptr ||
      calendarIds.isEmpty()) {
    return;
  }
  QString error;
  const QList<Event> invitations =
      m_database->notificationEventsForCalendars(calendarIds, &error);
  if (!error.isEmpty()) {
    emit notificationError(QStringLiteral("invitation-query"), error);
    return;
  }
  const QDateTime current = now();

  struct Deliverable {
    Event event;
    bool changed = false;
    QString fingerprint;
  };
  QList<Deliverable> deliverables;
  deliverables.reserve(invitations.size());
  QList<Event> silentBaselines;
  silentBaselines.reserve(invitations.size());

  for (const Event& event : invitations) {
    if (event.dirty) {
      continue;
    }
    error.clear();
    const QString fingerprint = invitationFingerprint(event);
    if (m_invitationBaseline.contains(event.id)) {
      if (m_invitationBaseline.value(event.id) == fingerprint) {
        continue;
      }
    } else {
      const bool fingerprintKnown =
          m_database->isNotificationDeliveryCompleted(fingerprint, &error);
      if (!error.isEmpty()) {
        emit notificationError(fingerprint, error);
        continue;
      }
      if (fingerprintKnown) {
        m_invitationBaseline.insert(event.id, fingerprint);
        continue;
      }
    }

    error.clear();
    const bool durableHistory =
        m_database->hasCompletedNotificationDeliveryForEvent(event.id, &error);
    if (!error.isEmpty()) {
      emit notificationError(QStringLiteral("invitation-history"), error);
      continue;
    }
    const bool seen =
        m_database
            ->setting(QStringLiteral("invitation_seen_%1").arg(event.id), false, &error)
            .toBool();
    if (!error.isEmpty()) {
      emit notificationError(fingerprint, error);
      continue;
    }
    if (seen && !durableHistory) {
      const bool claimOk = m_database->claimNotificationDelivery(
          fingerprint, QStringLiteral("invitation_seen"), event.id, event.localRevision,
          current, nullptr, &error);
      if (!claimOk && !error.isEmpty()) {
        emit notificationError(fingerprint, error);
        continue;
      }
      error.clear();
      if (!m_database->finishNotificationDelivery(fingerprint, current, &error) &&
          !error.isEmpty()) {
        emit notificationError(fingerprint, error);
        continue;
      }
      m_invitationBaseline.insert(event.id, fingerprint);
      continue;
    }

    const bool changed = durableHistory;
    const bool cancelled =
        event.deleted ||
        event.status.compare(QStringLiteral("cancelled"), Qt::CaseInsensitive) == 0;
    // Notifications cover recent invitations only. Older invitation history
    // (for example pulled in by the one-year backfill chunks after a new
    // calendar is added) and cancellations of long-past meetings are imported
    // silently; the baseline batch records their fingerprints once.
    if (invitationEndedBeforeCutoff(event, current) || (cancelled && !durableHistory)) {
      silentBaselines.append(event);
      continue;
    }
    deliverables.append({event, changed, fingerprint});
  }

  if (!silentBaselines.isEmpty() &&
      !m_database->persistInvitationBaselines(silentBaselines, &error)) {
    emit notificationError(QStringLiteral("invitation-baseline"), error);
  }
  if (deliverables.isEmpty()) {
    return;
  }
  if (deliverables.size() > kInvitationDigestThreshold) {
    // Claim every member fingerprint before sending. Recovery releases an
    // abandoned claim for an at-least-once retry, so a crash after backend
    // acceptance can duplicate a digest but cannot silently swallow it.
    PendingDelivery digest;
    digest.kind = DeliveryKind::InvitationDigest;
    digest.deliveryToken = QUuid::createUuid().toString(QUuid::WithoutBraces);
    bool changedOnly = true;
    for (const Deliverable& deliverable : deliverables) {
      bool claimed = false;
      const bool claimOk = m_database->claimNotificationDelivery(
          deliverable.fingerprint, QStringLiteral("invitation_digest"),
          deliverable.event.id, deliverable.event.localRevision, current, &claimed,
          &error);
      if (!claimOk && !error.isEmpty()) {
        emit notificationError(deliverable.fingerprint, error);
        continue;
      }
      if (!claimed) {
        continue;
      }
      digest.memberFingerprints.append(deliverable.fingerprint);
      digest.memberEventIds.append(deliverable.event.id);
      changedOnly = changedOnly && deliverable.changed;
      m_invitationBaseline.insert(deliverable.event.id, deliverable.fingerprint);
    }
    if (digest.memberFingerprints.isEmpty()) {
      return;
    }
    digest.fingerprint =
        invitationDigestFingerprint(digest.memberFingerprints, changedOnly);
    QList<Event> events;
    events.reserve(digest.memberFingerprints.size());
    for (const Deliverable& deliverable : deliverables) {
      if (digest.memberEventIds.contains(deliverable.event.id)) {
        events.append(deliverable.event);
      }
    }
    m_pending.insert(digest.deliveryToken, digest);
    CalendarNotification notification =
        invitationDigestNotification(events, changedOnly);
    notification.fingerprint = digest.fingerprint;
    notification.deliveryToken = digest.deliveryToken;
    notification.hints.insert(QStringLiteral("x-omacalendar-fingerprint"),
                              digest.fingerprint);
    m_backend->send(notification);
    emit reminderStateChanged();
    return;
  }
  for (const Deliverable& deliverable : std::as_const(deliverables)) {
    deliverInvitation(deliverable.event, deliverable.changed, deliverable.fingerprint);
  }
}

void ReminderScheduler::deliverInvitation(const Event& event, const bool changed,
                                          const QString& fingerprint) {
  bool claimed = false;
  QString error;
  const QString kind =
      changed ? QStringLiteral("invitation_changed") : QStringLiteral("invitation_new");
  if (!m_database->claimNotificationDelivery(
          fingerprint, kind, event.id, event.localRevision, now(), &claimed, &error)) {
    emit notificationError(fingerprint, error);
    return;
  }
  if (!claimed) {
    return;
  }
  PendingDelivery pending;
  pending.kind = DeliveryKind::Invitation;
  pending.eventId = event.id;
  pending.occurrenceId = event.recurrenceId;
  pending.fingerprint = fingerprint;
  pending.deliveryToken = QUuid::createUuid().toString(QUuid::WithoutBraces);
  m_pending.insert(pending.deliveryToken, pending);
  CalendarNotification notification =
      invitationNotification(event, changed, fingerprint);
  notification.deliveryToken = pending.deliveryToken;
  m_backend->send(notification);
}

CalendarNotification ReminderScheduler::reminderNotification(
    const Event& event, const ReminderJob& reminder, const QUrl& joinUrl,
    const QDateTime& occurrenceStart) const {
  CalendarNotification notification;
  notification.fingerprint = QStringLiteral("reminder:") + reminder.fingerprint;
  const QString privacy = notificationPrivacy(m_database);
  notification.summary = tr("Calendar reminder");
  if (privacy == QStringLiteral("full_details")) {
    notification.summary = eventTitle(event);
    const QDateTime occurrence = dateTimeFromIso(reminder.occurrenceId);
    const QDateTime start =
        occurrence.isValid() ? occurrence.toLocalTime() : event.startUtc.toLocalTime();
    notification.body = event.allDay ? tr("All day") : reminderStartLabel(start);
    if (!event.location.isEmpty()) {
      notification.body += QStringLiteral(" — ") + event.location.toHtmlEscaped();
    }
  } else if (privacy == QStringLiteral("title_only")) {
    notification.summary = eventTitle(event);
  } else {
    notification.body = tr("An event is starting soon");
  }
  // Actions are (key, label) pairs: the key is what ActionInvoked reports
  // back, so only the label is translated.
  notification.actions = {QStringLiteral("default"), tr("Open")};
  if (joinUrl.isValid()) {
    notification.actions << QStringLiteral("join") << tr("Join meeting");
  }
  notification.actions << QStringLiteral("snooze5") << tr("Snooze 5 min")
                       << QStringLiteral("snooze10") << tr("Snooze 10 min");
  // Until start only makes sense while the start is still a minute away.
  if (occurrenceStart.isValid() && occurrenceStart > now().addSecs(60) &&
      occurrenceStart <= now().addDays(1)) {
    notification.actions << QStringLiteral("snoozeStart") << tr("Remind at start");
  }
  notification.actions << QStringLiteral("snooze30") << tr("Snooze 30 min")
                       << QStringLiteral("snooze60") << tr("Snooze 1 hour")
                       << QStringLiteral("dismiss") << tr("Dismiss");
  notification.hints = {
      {QStringLiteral("desktop-entry"), QString::fromLatin1(kDesktopEntry)},
      {QStringLiteral("category"), QStringLiteral("x-omacalendar.reminder")},
      {QStringLiteral("x-omacalendar-fingerprint"), notification.fingerprint},
  };
  return notification;
}

CalendarNotification ReminderScheduler::invitationNotification(
    const Event& event, const bool changed, const QString& fingerprint) const {
  CalendarNotification notification;
  notification.fingerprint = fingerprint;
  const QString privacy = notificationPrivacy(m_database);
  notification.summary =
      changed ? tr("Invitation updated") : tr("New calendar invitation");
  if (event.deleted ||
      event.status.compare(QStringLiteral("cancelled"), Qt::CaseInsensitive) == 0) {
    notification.summary = tr("Invitation cancelled");
  }
  if (privacy == QStringLiteral("full_details")) {
    notification.body = escapedEventTitle(event);
    if (!event.location.isEmpty()) {
      notification.body += QStringLiteral(" — ") + event.location.toHtmlEscaped();
    }
  } else if (privacy == QStringLiteral("title_only")) {
    notification.body = escapedEventTitle(event);
  } else {
    notification.body = changed ? tr("A calendar invitation changed")
                                : tr("You received an invitation");
  }
  notification.actions = {QStringLiteral("default"), tr("Open"),
                          QStringLiteral("dismiss"), tr("Dismiss")};
  notification.hints = {
      {QStringLiteral("desktop-entry"), QString::fromLatin1(kDesktopEntry)},
      {QStringLiteral("category"), QStringLiteral("x-omacalendar.invitation")},
      {QStringLiteral("x-omacalendar-fingerprint"), fingerprint},
  };
  return notification;
}

bool ReminderScheduler::invitationEndedBeforeCutoff(const Event& event,
                                                    const QDateTime& current) const {
  if (event.allDay) {
    return event.endDate.isValid() &&
           event.endDate <= current.toLocalTime().date().addDays(-2);
  }
  return event.endUtc.isValid() &&
         event.endUtc <= current.addSecs(-kInvitationPastCutoffHours * 3600);
}

CalendarNotification ReminderScheduler::invitationDigestNotification(
    const QList<Event>& events, const bool changedOnly) const {
  CalendarNotification notification;
  notification.fingerprint = QStringLiteral("invitation-digest");
  const QString privacy = notificationPrivacy(m_database);
  const int count = static_cast<int>(events.size());
  notification.summary = changedOnly ? tr("%n invitation(s) updated", nullptr, count)
                                     : tr("%n calendar invitation(s)", nullptr, count);
  if (privacy == QStringLiteral("full_details") ||
      privacy == QStringLiteral("title_only")) {
    QStringList titles;
    for (const Event& event : events) {
      titles.append(escapedEventTitle(event));
    }
    notification.body = titles.join(QStringLiteral(", "));
  } else {
    notification.body = tr("Open OmaCalendar to review them");
  }
  notification.actions = {QStringLiteral("default"), tr("Open")};
  notification.hints = {
      {QStringLiteral("desktop-entry"), QString::fromLatin1(kDesktopEntry)},
      {QStringLiteral("category"), QStringLiteral("x-omacalendar.invitation")},
  };
  return notification;
}

void ReminderScheduler::onNotificationResult(const QString& fingerprint,
                                             const QString& deliveryToken,
                                             const uint notificationId,
                                             const QString& errorMessage) {
  const auto iterator = m_pending.find(deliveryToken);
  if (iterator == m_pending.end() || iterator->fingerprint != fingerprint) {
    return;
  }
  const PendingDelivery delivery = iterator.value();
  m_pending.erase(iterator);
  if (!errorMessage.isEmpty() || notificationId == 0) {
    QString databaseError;
    if (delivery.kind == DeliveryKind::Reminder) {
      m_database->releaseReminderDelivery(delivery.reminderId, delivery.deliveryToken,
                                          &databaseError);
    } else if (delivery.kind == DeliveryKind::TaskReminder) {
      m_database->releaseTaskReminderDelivery(delivery.reminderId,
                                              delivery.deliveryToken, &databaseError);
    } else if (delivery.kind == DeliveryKind::InvitationDigest) {
      for (const QString& memberFingerprint :
           std::as_const(delivery.memberFingerprints)) {
        m_database->releaseNotificationDelivery(memberFingerprint, &databaseError);
      }
      for (const QString& memberEventId : std::as_const(delivery.memberEventIds)) {
        m_invitationBaseline.remove(memberEventId);
      }
    } else {
      m_database->releaseNotificationDelivery(delivery.fingerprint, &databaseError);
    }
    emit notificationError(fingerprint,
                           !databaseError.isEmpty() ? databaseError : errorMessage);
    return;
  }

  QString databaseError;
  const bool persisted =
      delivery.kind == DeliveryKind::Reminder
          ? m_database->finishReminderDelivery(
                delivery.reminderId, delivery.deliveryToken, now(), &databaseError)
      : delivery.kind == DeliveryKind::TaskReminder
          ? m_database->finishTaskReminderDelivery(
                delivery.reminderId, delivery.deliveryToken, now(), &databaseError)
      : delivery.kind == DeliveryKind::InvitationDigest
          ? finishDigestMembers(delivery, &databaseError)
          : m_database->finishNotificationDelivery(delivery.fingerprint, now(),
                                                   &databaseError);
  // Keep the durable claim (or reminder lease) on persistence failure so
  // recovery can retry. A process death after D-Bus accepted the notification
  // but before this acknowledgement can therefore duplicate one notification;
  // the stable fingerprint lets cooperating notification servers suppress it.
  if (!persisted) {
    emit notificationError(fingerprint, databaseError);
  }
  if (delivery.kind == DeliveryKind::Invitation && !delivery.eventId.isEmpty()) {
    m_invitationBaseline.insert(delivery.eventId, delivery.fingerprint);
  }
  m_active.insert(notificationId, delivery);
  emit reminderStateChanged();
}

bool ReminderScheduler::finishDigestMembers(const PendingDelivery& digest,
                                            QString* errorMessage) {
  // Members were claimed before the digest was sent; the digest callback
  // finishes every claim. A member claim that cannot be finished stays
  // claimed until its recovery path retries it.
  bool persisted = true;
  for (const QString& memberFingerprint : std::as_const(digest.memberFingerprints)) {
    QString memberError;
    if (!m_database->finishNotificationDelivery(memberFingerprint, now(),
                                                &memberError)) {
      persisted = false;
      if (errorMessage != nullptr && errorMessage->isEmpty()) {
        *errorMessage = memberError;
      }
    }
  }
  return persisted;
}

void ReminderScheduler::onActionInvoked(const uint notificationId,
                                        const QString& action) {
  const auto iterator = m_active.find(notificationId);
  if (iterator == m_active.end()) {
    return;
  }
  const PendingDelivery delivery = iterator.value();
  bool changed = false;
  if (action == QStringLiteral("snoozeStart") &&
      delivery.kind == DeliveryKind::Reminder) {
    changed = m_database->snoozeReminderUntil(delivery.reminderId,
                                              delivery.occurrenceStart, now());
  } else if (action == QStringLiteral("join") &&
             delivery.kind == DeliveryKind::Reminder) {
    if (m_linkOpener && delivery.joinUrl.isValid()) {
      m_linkOpener(delivery.joinUrl);
    }
  } else if (action.startsWith(QStringLiteral("snooze")) &&
             delivery.kind == DeliveryKind::Reminder) {
    bool ok = false;
    const int minutes = action.sliced(6).toInt(&ok);
    changed = ok && m_database->snoozeReminderAt(delivery.reminderId, minutes, now());
  } else if (action == QStringLiteral("dismiss") &&
             delivery.kind == DeliveryKind::Reminder) {
    changed = m_database->dismissReminder(delivery.reminderId);
  } else if (action == QStringLiteral("completeTask") &&
             delivery.kind == DeliveryKind::TaskReminder) {
    Task task = m_database->task(delivery.taskId);
    if (!task.id.isEmpty() && !task.completed) {
      task.completed = true;
      QString saveError;
      if (m_database->saveLocalTask(&task, -1, &saveError)) {
        changed = true;
        emit taskCompletedFromNotification(task.listId);
      }
    }
  } else if (action.startsWith(QStringLiteral("snooze")) &&
             delivery.kind == DeliveryKind::TaskReminder) {
    bool ok = false;
    const int minutes = action.sliced(6).toInt(&ok);
    changed = ok && m_database->snoozeTaskReminder(delivery.reminderId, minutes, now());
  } else if (action == QStringLiteral("dismiss") &&
             delivery.kind == DeliveryKind::TaskReminder) {
    changed = m_database->dismissTaskReminder(delivery.reminderId);
  } else if (action == QStringLiteral("default")) {
    if (m_linkOpener) {
      m_linkOpener(eventDeepLink(delivery));
    }
  }
  if (changed) {
    emit reminderStateChanged();
  }
  m_active.erase(iterator);
}

QUrl ReminderScheduler::eventDeepLink(const PendingDelivery& delivery) const {
  QUrl url;
  url.setScheme(QStringLiteral("omacalendar"));
  if (delivery.kind == DeliveryKind::InvitationDigest) {
    url.setHost(QStringLiteral("invitations"));
    return url;
  }
  if (delivery.kind == DeliveryKind::TaskReminder) {
    url.setHost(QStringLiteral("tasks"));
    return url;
  }
  url.setHost(QStringLiteral("event"));
  url.setPath(QLatin1Char('/') + delivery.eventId);
  if (!delivery.occurrenceId.isEmpty()) {
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("recurrenceId"), delivery.occurrenceId);
    url.setQuery(query);
  }
  return url;
}

void ReminderScheduler::onPrepareForSleep(const bool sleeping) {
  handlePrepareForSleep(sleeping);
}

}  // namespace omacalendar
