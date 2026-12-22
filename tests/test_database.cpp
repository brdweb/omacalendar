// Copyright (c) 2026

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest/QtTest>
#include <algorithm>
#include <utility>

#include "core/database.h"
#include "core/recurrenceexpander.h"
#include "providers/caldav/caldavtimekinds.h"

using namespace omacalendar;

namespace {

Account makeAccount(const QString& id, const QString& name) {
  Account account;
  account.id = id;
  account.provider = ProviderKind::Google;
  account.displayName = name;
  account.principal = "user@example.com";
  account.endpoint = "https://example.local/";
  account.enabled = true;
  account.authStatus = QStringLiteral("connected");
  account.createdAt = QDateTime(QDate(2026, 1, 1), QTime(0, 0), QTimeZone::utc());
  account.updatedAt = account.createdAt;
  return account;
}

Calendar makeCalendar(const QString& id, const QString& accountId) {
  Calendar calendar;
  calendar.id = id;
  calendar.accountId = accountId;
  calendar.remoteId = QStringLiteral("remote-") + id;
  calendar.href = QStringLiteral("/cal/") + id;
  calendar.name = QStringLiteral("Calendar ") + id;
  calendar.description = QStringLiteral("Test calendar");
  calendar.color = QStringLiteral("#7aa2f7");
  calendar.timeZone = "UTC";
  calendar.readOnly = false;
  calendar.enabled = true;
  calendar.etag = QStringLiteral("etag-") + id;
  calendar.syncToken = QStringLiteral("sync-") + id;
  calendar.capabilities = QJsonObject{{"read", true}};
  calendar.lastSyncAt = QDateTime(QDate(2026, 1, 2), QTime(0, 0), QTimeZone::utc());
  return calendar;
}

Event makeRemoteEvent(const QString& calendarId, const QString& id, int offsetHours) {
  Event event;
  event.id = id;
  event.calendarId = calendarId;
  event.remoteId = QStringLiteral("remote-") + id;
  event.uid = QStringLiteral("uid-") + id;
  event.summary = QStringLiteral("Remote ");
  event.summary.append(id);
  event.description = QStringLiteral("");
  event.location = QStringLiteral("");
  event.etag = QStringLiteral("etag-") + id;
  event.recurrenceRule = QStringLiteral("");
  event.recurrenceId = QStringLiteral("");
  event.rawPayload = QStringLiteral("");
  event.rawFormat = QStringLiteral("");
  event.startUtc =
      QDateTime(QDate(2026, 2, 1), QTime(8 + offsetHours, 0), QTimeZone::utc());
  event.endUtc = event.startUtc.addSecs(3600);
  event.startDate = event.startUtc.date();
  event.endDate = event.endUtc.date();
  event.startTimeZone = QStringLiteral("UTC");
  event.endTimeZone = QStringLiteral("UTC");
  event.status = QStringLiteral("confirmed");
  event.transparency = QStringLiteral("opaque");
  event.allDay = false;
  event.createdAt = QDateTime(QDate(2026, 1, 3), QTime(9, 0), QTimeZone::utc());
  event.updatedAt = event.createdAt;
  return event;
}

Event makeLocalEvent(const QString& calendarId, const QString& id) {
  Event event;
  event.id = id;
  event.calendarId = calendarId;
  event.remoteId = QStringLiteral("");
  event.uid = id.isEmpty() ? QStringLiteral("") : QStringLiteral("local-uid-") + id;
  event.summary = QStringLiteral("Local ") + id;
  event.description = QStringLiteral("");
  event.location = QStringLiteral("");
  event.etag = QStringLiteral("etag-") + id;
  event.recurrenceRule = QStringLiteral("");
  event.recurrenceId = QStringLiteral("");
  event.rawPayload = QStringLiteral("");
  event.rawFormat = QStringLiteral("");
  event.startUtc = QDateTime(QDate(2026, 3, 1), QTime(10, 0), QTimeZone::utc());
  event.endUtc = event.startUtc.addSecs(7200);
  event.startDate = event.startUtc.date();
  event.endDate = event.endUtc.date();
  event.startTimeZone = QStringLiteral("UTC");
  event.endTimeZone = QStringLiteral("UTC");
  event.status = QStringLiteral("confirmed");
  event.transparency = QStringLiteral("opaque");
  event.allDay = false;
  return event;
}

void assertOwnerOnlyPermissions(const QString& path) {
  const QFileInfo info(path);
  if (!info.exists()) {
    return;
  }
  QVERIFY(info.permission(QFileDevice::ReadOwner));
  QVERIFY(info.permission(QFileDevice::WriteOwner));
  const QFileDevice::Permissions exposed =
      info.permissions() &
      (QFileDevice::ExeOwner | QFileDevice::ReadGroup | QFileDevice::WriteGroup |
       QFileDevice::ExeGroup | QFileDevice::ReadOther | QFileDevice::WriteOther |
       QFileDevice::ExeOther);
  QCOMPARE(exposed, QFileDevice::Permissions{});
}

QSqlDatabase calendarConnection() {
  for (const QString& name : QSqlDatabase::connectionNames()) {
    if (name.startsWith(QStringLiteral("omacalendar-"))) {
      return QSqlDatabase::database(name, false);
    }
  }
  return {};
}

}  // namespace

class DatabaseTest final : public QObject {
  Q_OBJECT

 private slots:
  void schemaAndSettings() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    Database db;
    QCOMPARE(db.isOpen(), false);

    QString error;
    QVERIFY(db.open(directory.filePath("store.sqlite"), &error));
    QVERIFY(db.isOpen());
    QCOMPARE(error, QString());
    QCOMPARE(db.schemaVersion(), kDatabaseSchemaVersion);
    const qint64 initialRevision = db.changeRevision();
    QVERIFY(db.setSetting("timezone", QStringLiteral("UTC"), &error));
    QVERIFY(db.changeRevision() > initialRevision);
    QCOMPARE(db.setting("timezone", QStringLiteral("auto"), &error).toString(),
             QStringLiteral("UTC"));
    QCOMPARE(db.setting("missing", 123, &error).toInt(), 123);
  }

  void backupProducesOpenableConsistentCopy() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QString error;
    Database db;
    QVERIFY2(db.open(directory.filePath(QStringLiteral("store.sqlite")), &error),
             qPrintable(error));
    const Account account =
        makeAccount(QStringLiteral("acc-backup"), QStringLiteral("Backup"));
    QVERIFY2(db.upsertAccount(account, &error), qPrintable(error));
    const Calendar calendar = makeCalendar(QStringLiteral("cal-backup"), account.id);
    QVERIFY2(db.upsertCalendar(calendar, &error), qPrintable(error));
    for (int index = 0; index < 3; ++index) {
      QVERIFY2(
          db.applyRemoteEvent(
              makeRemoteEvent(calendar.id, QStringLiteral("bk-%1").arg(index), index),
              &error),
          qPrintable(error));
    }
    QVERIFY2(db.setSetting(QStringLiteral("timezone"), QStringLiteral("Europe/Oslo"),
                           &error),
             qPrintable(error));

    const QString backupDirectory = directory.filePath(QStringLiteral("backups"));
    const QDateTime first(QDate(2026, 11, 13), QTime(10, 15, 2), QTimeZone::utc());
    DatabaseBackup backup;
    QVERIFY2(db.createBackup(backupDirectory, 3, first, &backup, &error),
             qPrintable(error));
    QCOMPARE(backup.path,
             QDir(backupDirectory)
                 .filePath(QStringLiteral("calendar-20261113T101502Z.sqlite3")));
    QCOMPARE(backup.createdAt, first);
    QVERIFY(backup.sizeBytes > 0);
    QCOMPARE(backup.sizeBytes, QFileInfo(backup.path).size());
    QCOMPARE(QFile::permissions(backup.path),
             QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ReadUser |
                 QFileDevice::WriteUser);
    QCOMPARE(QFile::permissions(backupDirectory),
             QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner |
                 QFileDevice::ReadUser | QFileDevice::WriteUser | QFileDevice::ExeUser);
    // Nothing but the finished backup is left behind.
    QCOMPARE(QDir(backupDirectory).entryList(QDir::Files | QDir::Hidden | QDir::System),
             QStringList{QStringLiteral("calendar-20261113T101502Z.sqlite3")});

    // Changes after the snapshot are not in it.
    QVERIFY2(db.applyRemoteEvent(
                 makeRemoteEvent(calendar.id, QStringLiteral("after"), 4), &error),
             qPrintable(error));

    {
      Database copy;
      QVERIFY2(copy.open(backup.path, &error), qPrintable(error));
      QCOMPARE(copy.schemaVersion(), db.schemaVersion());
      QCOMPARE(copy.accounts(&error).size(), db.accounts(&error).size());
      QCOMPARE(copy.account(account.id, &error).id, account.id);
      QCOMPARE(copy.calendars(account.id, &error).size(), 1);
      QCOMPARE(copy.setting(QStringLiteral("timezone"), {}, &error).toString(),
               QStringLiteral("Europe/Oslo"));
      QCOMPARE(copy.event(QStringLiteral("bk-2"), &error).id, QStringLiteral("bk-2"));
      QVERIFY(copy.event(QStringLiteral("after"), &error).id.isEmpty());
    }
    {
      const QString connection = QStringLiteral("backup-integrity");
      {
        QSqlDatabase raw =
            QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
        raw.setDatabaseName(backup.path);
        QVERIFY(raw.open());
        QSqlQuery query(raw);
        QVERIFY(query.exec(QStringLiteral("PRAGMA integrity_check")) && query.next());
        QCOMPARE(query.value(0).toString(), QStringLiteral("ok"));
        QVERIFY(query.exec(QStringLiteral("SELECT COUNT(*) FROM events WHERE "
                                          "calendar_id='cal-backup'")) &&
                query.next());
        QCOMPARE(query.value(0).toInt(), 3);
        raw.close();
      }
      QSqlDatabase::removeDatabase(connection);
    }

    // Same second: a sequence suffix instead of an overwrite.
    DatabaseBackup second;
    QVERIFY2(db.createBackup(backupDirectory, 3, first, &second, &error),
             qPrintable(error));
    QCOMPARE(QFileInfo(second.path).fileName(),
             QStringLiteral("calendar-20261113T101502Z-2.sqlite3"));

    // Retention keeps the newest three, ordered by time then sequence.
    for (int minute = 1; minute <= 3; ++minute) {
      QVERIFY2(db.createBackup(backupDirectory, 3, first.addSecs(minute * 60), nullptr,
                               &error),
               qPrintable(error));
    }
    // Unrelated files in the directory are never touched.
    QFile unrelated(QDir(backupDirectory).filePath(QStringLiteral("notes.txt")));
    QVERIFY(unrelated.open(QIODevice::WriteOnly));
    unrelated.close();
    QVERIFY2(
        db.createBackup(backupDirectory, 3, first.addSecs(4 * 60), nullptr, &error),
        qPrintable(error));
    QStringList remaining =
        QDir(backupDirectory).entryList(QDir::Files | QDir::Hidden, QDir::Name);
    QCOMPARE(remaining,
             (QStringList{QStringLiteral("calendar-20261113T101702Z.sqlite3"),
                          QStringLiteral("calendar-20261113T101802Z.sqlite3"),
                          QStringLiteral("calendar-20261113T101902Z.sqlite3"),
                          QStringLiteral("notes.txt")}));

    // A backup made while the clock is behind the newest one is still kept.
    DatabaseBackup older;
    QVERIFY2(db.createBackup(backupDirectory, 3, first, &older, &error),
             qPrintable(error));
    QVERIFY(QFileInfo::exists(older.path));
    remaining = QDir(backupDirectory).entryList(QDir::Files, QDir::Name);
    QCOMPARE(remaining.size(), 4);
    QVERIFY(!remaining.contains(QStringLiteral("calendar-20261113T101702Z.sqlite3")));
  }

  void contactSuggestionsComeFromCachedGuests() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    Database db;
    QString error;
    QVERIFY2(db.open(directory.filePath(QStringLiteral("store.sqlite")), &error),
             qPrintable(error));
    const Account account =
        makeAccount(QStringLiteral("acc-contacts"), QStringLiteral("Contacts"));
    QVERIFY2(db.upsertAccount(account, &error), qPrintable(error));
    const Calendar calendar = makeCalendar(QStringLiteral("cal-contacts"), account.id);
    QVERIFY2(db.upsertCalendar(calendar, &error), qPrintable(error));

    const auto guest = [](const QString& email, const QString& name) {
      return QJsonObject{{QStringLiteral("email"), email},
                         {QStringLiteral("displayName"), name}};
    };
    for (int index = 0; index < 3; ++index) {
      Event event =
          makeRemoteEvent(calendar.id, QStringLiteral("meeting-%1").arg(index), index);
      event.organizer = guest(QStringLiteral("Sam@Example.com"), QStringLiteral("Sam"));
      event.attendees = QJsonArray{
          guest(QStringLiteral("sam@example.com"), {}),
          guest(QStringLiteral("alex@example.com"), QStringLiteral("Alex Rivera"))};
      if (index == 0) {
        event.attendees.append(
            guest(QStringLiteral("sally_50%@example.com"), QStringLiteral("Sally")));
      }
      QVERIFY2(db.applyRemoteEvent(event, &error), qPrintable(error));
    }
    Event removed = makeRemoteEvent(calendar.id, QStringLiteral("removed"), 5);
    removed.attendees = QJsonArray{guest(QStringLiteral("ghost@example.com"), {})};
    removed.deleted = true;
    QVERIFY2(db.applyRemoteEvent(removed, &error), qPrintable(error));

    const QJsonArray byPrefix = db.contactSuggestions(QStringLiteral("SA"), 8, &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(byPrefix.size(), 2);
    // Case-folded, de-duplicated and ordered by use.
    QCOMPARE(byPrefix.at(0).toObject().value(QStringLiteral("email")).toString(),
             QStringLiteral("sam@example.com"));
    QCOMPARE(byPrefix.at(1).toObject().value(QStringLiteral("email")).toString(),
             QStringLiteral("sally_50%@example.com"));

    const QJsonArray byName = db.contactSuggestions(QStringLiteral("river"), 8, &error);
    QCOMPARE(byName.size(), 1);
    QCOMPARE(byName.at(0).toObject().value(QStringLiteral("displayName")).toString(),
             QStringLiteral("Alex Rivera"));
    // LIKE wildcards in the typed text match literally.
    QCOMPARE(db.contactSuggestions(QStringLiteral("sally_50%"), 8, &error).size(), 1);
    QCOMPARE(db.contactSuggestions(QStringLiteral("s%"), 8, &error).size(), 0);
    QCOMPARE(db.contactSuggestions(QStringLiteral("ghost"), 8, &error).size(), 0);
    QCOMPARE(db.contactSuggestions(QStringLiteral("a"), 1, &error).size(), 1);
  }

  void connectionUsesTunedPragmas() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    Database db;
    QString error;
    QVERIFY2(db.open(directory.filePath("store.sqlite"), &error), qPrintable(error));

    QSqlDatabase connection;
    for (const QString& name : QSqlDatabase::connectionNames()) {
      if (name.startsWith(QStringLiteral("omacalendar-"))) {
        connection = QSqlDatabase::database(name, false);
      }
    }
    QVERIFY(connection.isOpen());
    const auto pragma = [&connection](const QString& name) {
      QSqlQuery query(connection);
      if (!query.exec(QStringLiteral("PRAGMA %1").arg(name)) || !query.next()) {
        return QVariant();
      }
      return query.value(0);
    };
    QCOMPARE(pragma(QStringLiteral("journal_mode")).toString(), QStringLiteral("wal"));
    // FULL (2): see Database::open for why NORMAL is not used.
    QCOMPARE(pragma(QStringLiteral("synchronous")).toInt(), 2);
    QCOMPARE(pragma(QStringLiteral("temp_store")).toInt(), 2);
    QCOMPARE(pragma(QStringLiteral("cache_size")).toInt(), -16384);
    QCOMPARE(pragma(QStringLiteral("mmap_size")).toLongLong(), 67108864LL);
    QCOMPARE(pragma(QStringLiteral("foreign_keys")).toInt(), 1);
    connection = QSqlDatabase();

    // Closing runs PRAGMA optimize and must leave a database that reopens.
    db.close();
    Database reopened;
    QVERIFY2(reopened.open(directory.filePath("store.sqlite"), &error),
             qPrintable(error));
    QCOMPARE(reopened.schemaVersion(), kDatabaseSchemaVersion);
  }

  void inclusiveAllDayEndDatesAreNormalizedOnWrite() {
    // Whatever a caller supplies, an all-day span must reach storage with an
    // exclusive end date: SQL range predicates compare it directly. See #28.
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    Database db;
    QVERIFY(db.open(directory.filePath("store.sqlite")));
    QString error;

    Account account = makeAccount("acc-inclusive", "Inclusive");
    QVERIFY(db.upsertAccount(account, &error));
    Calendar cal = makeCalendar("cal-inclusive", account.id);
    QVERIFY(db.upsertCalendar(cal, &error));

    Event inclusive = makeRemoteEvent(cal.id, "inclusive", 0);
    inclusive.allDay = true;
    inclusive.timeKind = TimeKind::AllDay;
    inclusive.startUtc = QDateTime(QDate(2026, 9, 26), QTime(0, 0), QTimeZone::utc());
    inclusive.endUtc = QDateTime(QDate(2026, 9, 27), QTime(0, 0), QTimeZone::utc());
    inclusive.startDate = QDate(2026, 9, 26);
    inclusive.endDate = QDate(2026, 9, 26);
    QVERIFY2(db.applyRemoteEvent(inclusive, &error),
             qPrintable(error.isEmpty() ? QStringLiteral("missing error") : error));

    const Event stored = db.eventByRemoteId(cal.id, inclusive.remoteId, &error);
    QVERIFY(stored.allDay);
    QCOMPARE(stored.startDate, QDate(2026, 9, 26));
    QCOMPARE(stored.endDate, QDate(2026, 9, 27));

    // The row has to be stored exclusive, not merely corrected after reading:
    // a read-time fix never sees a row the range predicate already discarded.
    const QList<Event> sameDay = db.eventsBetween(
        QDateTime(QDate(2026, 9, 26), QTime(0, 0), QTimeZone::utc()),
        QDateTime(QDate(2026, 9, 27), QTime(0, 0), QTimeZone::utc()), {cal.id}, &error);
    QCOMPARE(sameDay.size(), 1);
    QCOMPARE(sameDay.first().remoteId, inclusive.remoteId);
    QCOMPARE(sameDay.first().endDate, QDate(2026, 9, 27));
  }

  void legacyInclusiveAllDayRowsAreRepairedOnOpen() {
    // A cache written before the read paths normalized inclusive end dates is
    // repaired when the daemon next opens it, so the affected events reappear
    // in range queries without a resync. See #28.
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("store.sqlite"));
    QString error;

    Account account = makeAccount("acc-legacy", "Legacy");
    Calendar cal = makeCalendar("cal-legacy", account.id);
    Database db;
    QVERIFY(db.open(path));
    QVERIFY(db.upsertAccount(account, &error));
    QVERIFY(db.upsertCalendar(cal, &error));

    Event legacy = makeRemoteEvent(cal.id, "legacy", 0);
    legacy.allDay = true;
    legacy.timeKind = TimeKind::AllDay;
    legacy.startUtc = QDateTime(QDate(2026, 9, 26), QTime(0, 0), QTimeZone::utc());
    legacy.endUtc = QDateTime(QDate(2026, 9, 27), QTime(0, 0), QTimeZone::utc());
    legacy.startDate = QDate(2026, 9, 26);
    legacy.endDate = QDate(2026, 9, 27);
    QVERIFY2(db.applyRemoteEvent(legacy, &error),
             qPrintable(error.isEmpty() ? QStringLiteral("missing error") : error));
    db.close();

    // Rewrite the span the way a pre-fix provider read path stored it. The save
    // path is not the source of these rows, so it cannot produce one now.
    const QString connectionName =
        QStringLiteral("legacy-all-day-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    {
      QSqlDatabase raw =
          QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName);
      raw.setDatabaseName(path);
      QVERIFY(raw.open());
      QSqlQuery query(raw);
      QVERIFY2(query.exec(QStringLiteral(
                   "UPDATE events SET end_date=start_date WHERE all_day=1")),
               qPrintable(query.lastError().text()));
      QVERIFY2(query.exec(QStringLiteral("UPDATE event_instances "
                                         "SET end_date=start_date WHERE all_day=1")),
               qPrintable(query.lastError().text()));
      raw.close();
    }
    QSqlDatabase::removeDatabase(connectionName);

    Database reopened;
    QVERIFY2(reopened.open(path, &error), qPrintable(error));
    const QList<Event> sameDay = reopened.eventsBetween(
        QDateTime(QDate(2026, 9, 26), QTime(0, 0), QTimeZone::utc()),
        QDateTime(QDate(2026, 9, 27), QTime(0, 0), QTimeZone::utc()), {cal.id}, &error);
    QCOMPARE(sameDay.size(), 1);
    QCOMPARE(sameDay.first().startDate, QDate(2026, 9, 26));
    QCOMPARE(sameDay.first().endDate, QDate(2026, 9, 27));
  }

  void schema3OpenIsRepeatableAndClean() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("store.sqlite"));

    Database db;
    QString error;
    QVERIFY2(db.open(path, &error), qPrintable(error));
    QCOMPARE(db.schemaVersion(), kDatabaseSchemaVersion);
    const QList<Account> firstAccounts = db.accounts(&error);
    QCOMPARE(firstAccounts.size(), 1);
    QCOMPARE(firstAccounts.first().id, QStringLiteral("local-account"));

    // Reopening the same database object must remain a clean schema-3 path.
    QVERIFY2(db.open(path, &error), qPrintable(error));
    const QList<Account> secondAccounts = db.accounts(&error);
    QCOMPARE(secondAccounts.size(), 1);
    QCOMPARE(secondAccounts.first().id, QStringLiteral("local-account"));

    // Simulate daemon restart with a fresh process handle.
    Database reopened;
    QVERIFY2(reopened.open(path, &error), qPrintable(error));
    QCOMPARE(reopened.schemaVersion(), kDatabaseSchemaVersion);
    const QList<Account> thirdAccounts = reopened.accounts(&error);
    QCOMPARE(thirdAccounts.size(), 1);
    QCOMPARE(thirdAccounts.first().provider, ProviderKind::Local);

    QCOMPARE(QDir(directory.path())
                 .entryList({QStringLiteral("*.pre-v2-*.backup")}, QDir::Files)
                 .size(),
             0);
  }

  void schema3RepairsDuplicateUnresolvedConflicts() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("store.sqlite"));

    Database db;
    QString error;
    QVERIFY2(db.open(path, &error), qPrintable(error));
    Account account =
        makeAccount(QStringLiteral("repair-account"), QStringLiteral("Repair"));
    Calendar calendar = makeCalendar(QStringLiteral("repair-calendar"), account.id);
    QVERIFY2(db.upsertAccount(account, &error), qPrintable(error));
    QVERIFY2(db.upsertCalendar(calendar, &error), qPrintable(error));

    Event initial = makeRemoteEvent(calendar.id, QStringLiteral("repair-event"), 0);
    QVERIFY2(db.applyRemoteEvent(initial, &error), qPrintable(error));
    Event local = db.event(initial.id, &error);
    local.summary = QStringLiteral("Local repair edit");
    QVERIFY2(
        db.saveLocalEvent(&local, OutboxOperation::Update, &error,
                          QStringLiteral("repair-mutation"), QStringLiteral("series"),
                          QStringLiteral("none"), local.localRevision),
        qPrintable(error));
    const QList<OutboxItem> operations = db.outboxItems(20, &error);
    const auto mutation = std::find_if(
        operations.cbegin(), operations.cend(), [&local](const auto& item) {
          return item.eventId == local.id && item.state != OutboxState::Done;
        });
    QVERIFY(mutation != operations.cend());

    Event remote = initial;
    remote.id.clear();
    remote.etag = QStringLiteral("repair-v2");
    remote.summary = QStringLiteral("Remote repair edit");
    bool conflicted = false;
    QVERIFY2(db.applyRemoteEvent(remote, &error, &conflicted), qPrintable(error));
    QVERIFY(conflicted);
    QCOMPARE(db.conflicts(true, &error).size(), 1);
    db.close();

    const QString connectionName =
        QStringLiteral("duplicate-conflicts-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    {
      QSqlDatabase raw =
          QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName);
      raw.setDatabaseName(path);
      QVERIFY(raw.open());
      QSqlQuery query(raw);
      QVERIFY(
          query.exec(QStringLiteral("DROP INDEX conflicts_unresolved_event_index")));
      query.prepare(QStringLiteral(R"SQL(
        INSERT INTO conflicts
          (event_id,mutation_id,kind,local_revision,remote_revision,
           local_snapshot_json,remote_snapshot_json,remote_payload,state,
           resolution_revision,created_at,resolved_at)
        SELECT event_id,?,kind,local_revision,remote_revision,
               local_snapshot_json,remote_snapshot_json,remote_payload,
               'unresolved',0,?,''
        FROM conflicts WHERE event_id=? ORDER BY id LIMIT 1
      )SQL"));
      query.addBindValue(mutation->id);
      query.addBindValue(QStringLiteral("2030-01-01T00:00:00.000Z"));
      query.addBindValue(local.id);
      QVERIFY2(query.exec(), qPrintable(query.lastError().text()));

      // This is newer, but the repair must still prefer the durable
      // mutation-linked row over a pull-only row.
      query.prepare(QStringLiteral(R"SQL(
        INSERT INTO conflicts
          (event_id,mutation_id,kind,local_revision,remote_revision,
           local_snapshot_json,remote_snapshot_json,remote_payload,state,
           resolution_revision,created_at,resolved_at)
        SELECT event_id,NULL,kind,local_revision,remote_revision,
               local_snapshot_json,remote_snapshot_json,remote_payload,
               'unresolved',0,?,''
        FROM conflicts WHERE event_id=? ORDER BY id LIMIT 1
      )SQL"));
      query.addBindValue(QStringLiteral("2031-01-01T00:00:00.000Z"));
      query.addBindValue(local.id);
      QVERIFY2(query.exec(), qPrintable(query.lastError().text()));
      raw.close();
    }
    QSqlDatabase::removeDatabase(connectionName);

    QVERIFY2(db.open(path, &error), qPrintable(error));
    const QList<Conflict> unresolved = db.conflicts(true, &error);
    QCOMPARE(unresolved.size(), 1);
    QCOMPARE(unresolved.first().eventId, local.id);
    QCOMPARE(unresolved.first().mutationId, mutation->id);

    const QList<Conflict> history = db.conflicts(false, &error);
    QCOMPARE(history.size(), 3);
    QCOMPARE(std::count_if(history.cbegin(), history.cend(),
                           [](const Conflict& item) {
                             return item.state == QStringLiteral("superseded");
                           }),
             2);
    for (const Conflict& item : history) {
      if (item.state == QStringLiteral("superseded")) {
        QVERIFY(item.resolvedAt.isValid());
        QVERIFY(item.resolutionRevision > 0);
      }
    }

    const QString verifyConnectionName =
        QStringLiteral("verify-conflict-index-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    {
      QSqlDatabase verify =
          QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), verifyConnectionName);
      verify.setDatabaseName(path);
      QVERIFY(verify.open());
      QSqlQuery query(verify);
      QVERIFY(
          query.exec(QStringLiteral("SELECT sql FROM sqlite_master WHERE type='index' "
                                    "AND name='conflicts_unresolved_event_index'")));
      QVERIFY(query.next());
      QVERIFY(query.value(0).toString().contains(QStringLiteral("state='unresolved'")));
      verify.close();
    }
    QSqlDatabase::removeDatabase(verifyConnectionName);

    // The repair is safe to run on every schema-3 startup.
    QVERIFY2(db.open(path, &error), qPrintable(error));
    QCOMPARE(db.conflicts(true, &error).size(), 1);
    QCOMPARE(db.conflicts(false, &error).size(), 3);
  }

  void schema2RepairsOrphanCoveredByNewerResolutionOnly() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("store.sqlite"));

    Database db;
    QString error;
    QVERIFY2(db.open(path, &error), qPrintable(error));
    Account account = makeAccount(QStringLiteral("orphan-repair-account"),
                                  QStringLiteral("Orphan repair"));
    Calendar calendar =
        makeCalendar(QStringLiteral("orphan-repair-calendar"), account.id);
    QVERIFY2(db.upsertAccount(account, &error), qPrintable(error));
    QVERIFY2(db.upsertCalendar(calendar, &error), qPrintable(error));

    const auto createPullConflict = [&db, &calendar, &error](
                                        const QString& id, const QString& mutationId) {
      Event initial = makeRemoteEvent(calendar.id, id, 0);
      if (!db.applyRemoteEvent(initial, &error)) {
        return Event{};
      }
      Event local = db.event(initial.id, &error);
      local.summary = QStringLiteral("Local ") + id;
      if (!db.saveLocalEvent(&local, OutboxOperation::Update, &error, mutationId,
                             QStringLiteral("series"), QStringLiteral("none"),
                             local.localRevision)) {
        return Event{};
      }
      Event remote = initial;
      remote.id.clear();
      remote.etag = QStringLiteral("remote-v2-") + id;
      remote.summary = QStringLiteral("Remote ") + id;
      bool conflicted = false;
      if (!db.applyRemoteEvent(remote, &error, &conflicted) || !conflicted) {
        return Event{};
      }
      return local;
    };

    const Event coveredOrphan = createPullConflict(QStringLiteral("covered-orphan"),
                                                   QStringLiteral("covered-mutation"));
    QVERIFY2(!coveredOrphan.id.isEmpty(), qPrintable(error));
    const Event genuineNewer = createPullConflict(QStringLiteral("genuine-newer"),
                                                  QStringLiteral("newer-mutation"));
    QVERIFY2(!genuineNewer.id.isEmpty(), qPrintable(error));

    const QList<OutboxItem> operations = db.outboxItems(20, &error);
    const auto mutationFor = [&operations](const QString& eventId) {
      const auto mutation = std::find_if(
          operations.cbegin(), operations.cend(), [&eventId](const OutboxItem& item) {
            return item.eventId == eventId && item.state != OutboxState::Done;
          });
      return mutation == operations.cend() ? qint64{0} : mutation->id;
    };
    const qint64 coveredMutationId = mutationFor(coveredOrphan.id);
    const qint64 newerMutationId = mutationFor(genuineNewer.id);
    QVERIFY(coveredMutationId > 0);
    QVERIFY(newerMutationId > 0);
    db.close();

    const QString connectionName =
        QStringLiteral("resolved-orphan-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    {
      QSqlDatabase raw =
          QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName);
      raw.setDatabaseName(path);
      QVERIFY(raw.open());
      QSqlQuery query(raw);
      QVERIFY(
          query.exec(QStringLiteral("DROP INDEX conflicts_unresolved_event_index")));

      // Exact legacy ordering: an unlinked pull conflict remains unresolved,
      // then a newer mutation-linked duplicate is resolved by the user.
      query.prepare(QStringLiteral(R"SQL(
        INSERT INTO conflicts
          (event_id,mutation_id,kind,local_revision,remote_revision,
           local_snapshot_json,remote_snapshot_json,remote_payload,state,
           resolution_revision,created_at,resolved_at)
        SELECT event_id,?,kind,local_revision,remote_revision,
               local_snapshot_json,remote_snapshot_json,remote_payload,
               'keep_remote',77,?,?
        FROM conflicts WHERE event_id=? AND state='unresolved' LIMIT 1
      )SQL"));
      query.addBindValue(coveredMutationId);
      query.addBindValue(QStringLiteral("2030-01-01T00:00:00.000Z"));
      query.addBindValue(QStringLiteral("2030-01-01T00:01:00.000Z"));
      query.addBindValue(coveredOrphan.id);
      QVERIFY2(query.exec(), qPrintable(query.lastError().text()));

      // A historical resolution must not hide a genuinely newer conflict for
      // the same event. Its created_at precedes the unresolved row even though
      // its auto-increment id is larger.
      query.prepare(QStringLiteral(R"SQL(
        INSERT INTO conflicts
          (event_id,mutation_id,kind,local_revision,remote_revision,
           local_snapshot_json,remote_snapshot_json,remote_payload,state,
           resolution_revision,created_at,resolved_at)
        SELECT event_id,?,kind,local_revision,remote_revision,
               local_snapshot_json,remote_snapshot_json,remote_payload,
               'keep_local',55,?,?
        FROM conflicts WHERE event_id=? AND state='unresolved' LIMIT 1
      )SQL"));
      query.addBindValue(newerMutationId);
      query.addBindValue(QStringLiteral("2020-01-01T00:00:00.000Z"));
      query.addBindValue(QStringLiteral("2020-01-01T00:01:00.000Z"));
      query.addBindValue(genuineNewer.id);
      QVERIFY2(query.exec(), qPrintable(query.lastError().text()));
      raw.close();
    }
    QSqlDatabase::removeDatabase(connectionName);

    QVERIFY2(db.open(path, &error), qPrintable(error));
    const QList<Conflict> unresolved = db.conflicts(true, &error);
    QCOMPARE(unresolved.size(), 1);
    QCOMPARE(unresolved.first().eventId, genuineNewer.id);

    const QList<Conflict> history = db.conflicts(false, &error);
    const auto covered = std::find_if(
        history.cbegin(), history.cend(), [&coveredOrphan](const auto& item) {
          return item.eventId == coveredOrphan.id && item.mutationId == 0;
        });
    QVERIFY(covered != history.cend());
    QCOMPARE(covered->state, QStringLiteral("superseded"));
    QVERIFY(covered->resolvedAt.isValid());
    QVERIFY(std::any_of(history.cbegin(), history.cend(),
                        [&coveredOrphan](const Conflict& item) {
                          return item.eventId == coveredOrphan.id &&
                                 item.state == QStringLiteral("keep_remote");
                        }));
    QVERIFY(std::any_of(history.cbegin(), history.cend(),
                        [&genuineNewer](const Conflict& item) {
                          return item.eventId == genuineNewer.id &&
                                 item.state == QStringLiteral("keep_local");
                        }));

    // Reopening is idempotent and leaves the genuine newer conflict visible.
    QVERIFY2(db.open(path, &error), qPrintable(error));
    QCOMPARE(db.conflicts(true, &error).size(), 1);
    QCOMPARE(db.conflicts(true, &error).first().eventId, genuineNewer.id);
  }

  void archivesSchemaOneBeforeCleanStart() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("legacy.sqlite"));
    const QString savedWal = path + QStringLiteral(".test-wal-snapshot");
    const QString savedShm = path + QStringLiteral(".test-shm-snapshot");
    const QString connection =
        QStringLiteral("legacy-%1").arg(QUuid::createUuid().toString());
    {
      QSqlDatabase legacy =
          QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
      legacy.setDatabaseName(path);
      QVERIFY(legacy.open());
      {
        QSqlQuery query(legacy);
        QVERIFY(query.exec(QStringLiteral("PRAGMA journal_mode=WAL")));
        QVERIFY(query.next());
        QCOMPARE(query.value(0).toString().toLower(), QStringLiteral("wal"));
        QVERIFY(query.exec(QStringLiteral("PRAGMA wal_autocheckpoint=0")));
        QVERIFY(query.exec(QStringLiteral(
            "CREATE TABLE legacy_events(id TEXT PRIMARY KEY, title TEXT)")));
        QVERIFY(query.exec(
            QStringLiteral("INSERT INTO legacy_events VALUES('one','Preserve me')")));
        QVERIFY(query.exec(QStringLiteral("PRAGMA user_version=1")));
        QVERIFY(query.exec(QStringLiteral("PRAGMA wal_checkpoint(FULL)")));
        QVERIFY(query.next());
        QCOMPARE(query.value(0).toInt(), 0);
        QVERIFY(QFileInfo::exists(path + QStringLiteral("-wal")));
        QVERIFY(QFileInfo::exists(path + QStringLiteral("-shm")));
        QVERIFY(QFile::copy(path + QStringLiteral("-wal"), savedWal));
        QVERIFY(QFile::copy(path + QStringLiteral("-shm"), savedShm));
      }
      legacy.close();
    }
    QSqlDatabase::removeDatabase(connection);
    // SQLite normally removes clean WAL state with the last connection. Restore
    // valid checkpointed sidecars so the transition has a complete file set to
    // archive, as it would after an interrupted daemon shutdown.
    QFile::remove(path + QStringLiteral("-wal"));
    QFile::remove(path + QStringLiteral("-shm"));
    QVERIFY(QFile::rename(savedWal, path + QStringLiteral("-wal")));
    QVERIFY(QFile::rename(savedShm, path + QStringLiteral("-shm")));

    Database db;
    QString error;
    QVERIFY2(db.open(path, &error), qPrintable(error));
    QCOMPARE(db.schemaVersion(), kDatabaseSchemaVersion);
    const QList<Account> accounts = db.accounts(&error);
    QCOMPARE(accounts.size(), 1);
    QCOMPARE(accounts.first().provider, ProviderKind::Local);
    const QStringList backups =
        QDir(directory.path())
            .entryList({QStringLiteral("legacy.sqlite.pre-v2-*.backup")}, QDir::Files);
    QCOMPARE(backups.size(), 1);
    const QFileInfo backup(directory.filePath(backups.first()));
    QVERIFY(QFileInfo(path).exists());
    QVERIFY(QFileInfo::exists(backup.filePath() + QStringLiteral("-wal")));
    QVERIFY(QFileInfo::exists(backup.filePath() + QStringLiteral("-shm")));
    assertOwnerOnlyPermissions(backup.filePath());
    assertOwnerOnlyPermissions(backup.filePath() + QStringLiteral("-wal"));
    assertOwnerOnlyPermissions(backup.filePath() + QStringLiteral("-shm"));
    const QString verifyConnection =
        QStringLiteral("legacy-verify-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    {
      QSqlDatabase verify =
          QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), verifyConnection);
      verify.setDatabaseName(backup.filePath());
      QVERIFY(verify.open());
      QSqlQuery verifyQuery(verify);
      QVERIFY(verifyQuery.exec(QStringLiteral("PRAGMA user_version")));
      QVERIFY(verifyQuery.next());
      QCOMPARE(verifyQuery.value(0).toInt(), 1);
      QVERIFY(verifyQuery.exec(
          QStringLiteral("SELECT title FROM legacy_events WHERE id='one'")));
      QVERIFY(verifyQuery.next());
      QCOMPARE(verifyQuery.value(0).toString(), QStringLiteral("Preserve me"));
      verify.close();
    }
    QSqlDatabase::removeDatabase(verifyConnection);
    const QList<Account> cleanAccounts = db.accounts(&error);
    QCOMPARE(cleanAccounts.size(), 1);
    QCOMPARE(cleanAccounts.first().provider, ProviderKind::Local);
    QVERIFY2(db.open(path, &error), qPrintable(error));
    QCOMPARE(
        QDir(directory.path())
            .entryList({QStringLiteral("legacy.sqlite.pre-v2-*.backup")}, QDir::Files)
            .size(),
        1);
    QVERIFY(!QFileInfo::exists(path + QStringLiteral(".schema2-transition")));
    assertOwnerOnlyPermissions(path);
    assertOwnerOnlyPermissions(path + QStringLiteral("-wal"));
    assertOwnerOnlyPermissions(path + QStringLiteral("-shm"));
  }

  void permissionsAreSetForSchema2Databases() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("store.sqlite"));
    Database db;
    QString error;
    QVERIFY2(db.open(path, &error), qPrintable(error));
    const Account account = makeAccount("perm-account", "Perms");
    QVERIFY2(db.upsertAccount(account, &error), qPrintable(error));
    Event local = makeLocalEvent(QStringLiteral("local-default"),
                                 QStringLiteral("permission-test"));
    QVERIFY2(db.saveLocalEvent(&local, OutboxOperation::Create, &error),
             qPrintable(error));
    db.close();
    assertOwnerOnlyPermissions(path);
    assertOwnerOnlyPermissions(path + QStringLiteral("-wal"));
    assertOwnerOnlyPermissions(path + QStringLiteral("-shm"));
  }

  void blockedSchema2InitializationKeepsLegacyDatabaseRecoverable() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("legacy.sqlite"));
    const QString stagingPath = path + QStringLiteral(".schema2-transition");
    const QString connection =
        QStringLiteral("legacy-failure-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    {
      QSqlDatabase legacy =
          QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
      legacy.setDatabaseName(path);
      QVERIFY(legacy.open());
      {
        QSqlQuery query(legacy);
        QVERIFY(query.exec(QStringLiteral(
            "CREATE TABLE legacy_events(id TEXT PRIMARY KEY, title TEXT)")));
        QVERIFY(query.exec(
            QStringLiteral("INSERT INTO legacy_events VALUES('one','Keep me')")));
        QVERIFY(query.exec(QStringLiteral("PRAGMA user_version = 1")));
      }
      legacy.close();
    }
    QSqlDatabase::removeDatabase(connection);
    QVERIFY(QDir().mkpath(stagingPath));

    Database db;
    QString error;
    QVERIFY(!db.open(path, &error));
    QVERIFY(!db.isOpen());
    QVERIFY(!error.isEmpty());
    QCOMPARE(
        QDir(directory.path())
            .entryList({QStringLiteral("legacy.sqlite.pre-v2-*.backup")}, QDir::Files)
            .size(),
        1);
    QVERIFY(QFileInfo::exists(path));
    const QString verifyConnection =
        QStringLiteral("legacy-failure-check-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    {
      QSqlDatabase verify =
          QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), verifyConnection);
      verify.setDatabaseName(path);
      QVERIFY(verify.open());
      QSqlQuery verifyQuery(verify);
      QVERIFY(verifyQuery.exec(QStringLiteral("PRAGMA user_version")));
      QVERIFY(verifyQuery.next());
      QCOMPARE(verifyQuery.value(0).toInt(), 1);
      QVERIFY(verifyQuery.exec(
          QStringLiteral("SELECT title FROM legacy_events WHERE id='one'")));
      QVERIFY(verifyQuery.next());
      QCOMPARE(verifyQuery.value(0).toString(), QStringLiteral("Keep me"));
      verify.close();
    }
    QSqlDatabase::removeDatabase(verifyConnection);

    // Removing the external obstruction makes the same preserved schema-1
    // database retryable; the failed attempt's timestamped archive remains.
    QVERIFY(QDir().rmdir(stagingPath));
    error.clear();
    QVERIFY2(db.open(path, &error), qPrintable(error));
    QCOMPARE(db.schemaVersion(), kDatabaseSchemaVersion);
    QCOMPARE(
        QDir(directory.path())
            .entryList({QStringLiteral("legacy.sqlite.pre-v2-*.backup")}, QDir::Files)
            .size(),
        2);
  }

  void newerSchemaIsRejectedWithoutArchival() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("future.sqlite"));
    const QString connection =
        QStringLiteral("future-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    {
      QSqlDatabase future =
          QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
      future.setDatabaseName(path);
      QVERIFY(future.open());
      {
        QSqlQuery query(future);
        QVERIFY(query.exec(QStringLiteral(
            "CREATE TABLE legacy_events(id TEXT PRIMARY KEY, title TEXT)")));
        QVERIFY(query.exec(
            QStringLiteral("INSERT INTO legacy_events VALUES('one','Keep me')")));
        QVERIFY(query.exec(QStringLiteral("PRAGMA user_version = %1")
                               .arg(kDatabaseSchemaVersion + 1)));
      }
      future.close();
    }
    QSqlDatabase::removeDatabase(connection);

    Database db;
    QString error;
    QVERIFY(!db.open(path, &error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(
        QDir(directory.path())
            .entryList({QStringLiteral("future.sqlite.pre-v2-*.backup")}, QDir::Files)
            .size(),
        0);
    const QString verifyConnection =
        QStringLiteral("future-check-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    {
      QSqlDatabase verify =
          QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), verifyConnection);
      verify.setDatabaseName(path);
      QVERIFY(verify.open());
      QSqlQuery verifyQuery(verify);
      QVERIFY(verifyQuery.exec(QStringLiteral("PRAGMA user_version")));
      QVERIFY(verifyQuery.next());
      QCOMPARE(verifyQuery.value(0).toInt(), kDatabaseSchemaVersion + 1);
      QVERIFY(verifyQuery.exec(
          QStringLiteral("SELECT title FROM legacy_events WHERE id='one'")));
      QVERIFY(verifyQuery.next());
      QCOMPARE(verifyQuery.value(0).toString(), QStringLiteral("Keep me"));
      verify.close();
    }
    QSqlDatabase::removeDatabase(verifyConnection);
  }

  void schemaThreeMigratesToFourPreservingRows() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString freshPath = directory.filePath(QStringLiteral("fresh.sqlite"));
    const QString path = directory.filePath(QStringLiteral("schema-three.sqlite"));
    QString error;

    const auto shape = [](const QSqlDatabase& connection) {
      QStringList result;
      QSqlQuery query(connection);
      if (!query.exec(QStringLiteral("PRAGMA table_info(events)"))) {
        return result;
      }
      while (query.next()) {
        result.append(QStringLiteral("column:%1:%2:%3")
                          .arg(query.value(QStringLiteral("name")).toString(),
                               query.value(QStringLiteral("type")).toString(),
                               query.value(QStringLiteral("notnull")).toString()));
      }
      if (!query.exec(QStringLiteral(
              "SELECT name FROM sqlite_master WHERE type='index' "
              "AND tbl_name='reminder_jobs' AND name NOT LIKE 'sqlite_%'"))) {
        return result;
      }
      while (query.next()) {
        result.append(QStringLiteral("index:") + query.value(0).toString());
      }
      result.sort();
      return result;
    };

    QStringList freshShape;
    {
      Database fresh;
      QVERIFY2(fresh.open(freshPath, &error), qPrintable(error));
      freshShape = shape(calendarConnection());
      fresh.close();
    }
    QVERIFY(freshShape.contains(QStringLiteral("column:color:TEXT:0")));
    QVERIFY(freshShape.contains(QStringLiteral("index:reminder_jobs_event_index")));

    Database db;
    QVERIFY2(db.open(path, &error), qPrintable(error));
    Event kept = makeLocalEvent(QStringLiteral("local-default"),
                                QStringLiteral("schema-three-kept"));
    kept.summary = QStringLiteral("Survives the upgrade");
    kept.startUtc = QDateTime::currentDateTimeUtc().addDays(1);
    kept.endUtc = kept.startUtc.addSecs(3600);
    kept.reminders = QJsonArray{10};
    QVERIFY2(db.saveLocalEvent(&kept, OutboxOperation::Create, &error),
             qPrintable(error));
    db.close();

    // A schema-3 file has neither the colour column nor the reminder index.
    const QString connectionName =
        QStringLiteral("schema-three-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    int reminderJobs = 0;
    {
      QSqlDatabase raw =
          QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName);
      raw.setDatabaseName(path);
      QVERIFY(raw.open());
      {
        QSqlQuery sql(raw);
        QVERIFY2(sql.exec(QStringLiteral("DROP INDEX reminder_jobs_event_index")),
                 qPrintable(sql.lastError().text()));
        QVERIFY2(sql.exec(QStringLiteral("ALTER TABLE events DROP COLUMN color")),
                 qPrintable(sql.lastError().text()));
        QVERIFY(sql.exec(QStringLiteral("PRAGMA user_version = 3")));
        QVERIFY(sql.exec(QStringLiteral(
            "SELECT COUNT(*) FROM reminder_jobs WHERE event_id='schema-three-kept'")));
        QVERIFY(sql.next());
        reminderJobs = sql.value(0).toInt();
      }
      QVERIFY(!shape(raw).contains(QStringLiteral("column:color:TEXT:0")));
      raw.close();
    }
    QSqlDatabase::removeDatabase(connectionName);
    QVERIFY(reminderJobs > 0);

    Database upgraded;
    QVERIFY2(upgraded.open(path, &error), qPrintable(error));
    QCOMPARE(upgraded.schemaVersion(), kDatabaseSchemaVersion);
    QCOMPARE(shape(calendarConnection()), freshShape);
    Event migrated = upgraded.event(kept.id, &error);
    QCOMPARE(migrated.summary, kept.summary);
    QCOMPARE(migrated.color, QString());
    {
      QSqlQuery sql(calendarConnection());
      QVERIFY(sql.exec(QStringLiteral(
          "SELECT COUNT(*) FROM reminder_jobs WHERE event_id='schema-three-kept'")));
      QVERIFY(sql.next());
      QCOMPARE(sql.value(0).toInt(), reminderJobs);
      // Per-event reminder lookups use the new index instead of a scan.
      QVERIFY(sql.exec(QStringLiteral(
          "EXPLAIN QUERY PLAN DELETE FROM reminder_jobs WHERE event_id='x'")));
      QStringList plan;
      while (sql.next()) {
        plan.append(sql.value(3).toString());
      }
      QVERIFY2(plan.join(QLatin1Char('\n'))
                   .contains(QStringLiteral("reminder_jobs_event_index")),
               qPrintable(plan.join(QLatin1Char('\n'))));
    }

    migrated.color = QStringLiteral("#9ece6a");
    QVERIFY2(upgraded.saveLocalEvent(&migrated, OutboxOperation::Update, &error),
             qPrintable(error));
    upgraded.close();
    QVERIFY2(upgraded.open(path, &error), qPrintable(error));
    QCOMPARE(upgraded.schemaVersion(), kDatabaseSchemaVersion);
    QCOMPARE(upgraded.event(kept.id, &error).color, QStringLiteral("#9ece6a"));
  }

  void eventColorIsStoredAndClearedAsNull() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    Database db;
    QString error;
    QVERIFY2(db.open(directory.filePath(QStringLiteral("store.sqlite")), &error),
             qPrintable(error));
    Event event =
        makeLocalEvent(QStringLiteral("local-default"), QStringLiteral("colored"));
    event.color = QStringLiteral("#f7768e");
    QVERIFY2(db.saveLocalEvent(&event, OutboxOperation::Create, &error),
             qPrintable(error));
    QCOMPARE(db.event(event.id, &error).color, QStringLiteral("#f7768e"));
    QCOMPARE(
        toJson(db.event(event.id, &error)).value(QStringLiteral("color")).toString(),
        QStringLiteral("#f7768e"));
    const QDateTime from = event.startUtc.addSecs(-60);
    const QList<Event> ranged = db.eventsBetween(from, event.endUtc.addSecs(60));
    QVERIFY(std::any_of(ranged.cbegin(), ranged.cend(), [](const Event& value) {
      return value.color == QStringLiteral("#f7768e");
    }));

    event.color.clear();
    QVERIFY2(db.saveLocalEvent(&event, OutboxOperation::Update, &error),
             qPrintable(error));
    QSqlQuery stored(calendarConnection());
    QVERIFY(stored.exec(QStringLiteral("SELECT color FROM events WHERE id='colored'")));
    QVERIFY(stored.next());
    QVERIFY(stored.value(0).isNull());
    QCOMPARE(db.event(event.id, &error).color, QString());
  }

  void accountAndCalendarCrud() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    Database db;
    QVERIFY(db.open(directory.filePath("store.sqlite")));

    Account google = makeAccount("acc-google", "Google");
    Account caldav = makeAccount("acc-caldav", "Caldav");
    QString error;
    QVERIFY(db.upsertAccount(google, &error));
    QVERIFY(db.upsertAccount(caldav, &error));
    const QList<Account> accounts = db.accounts(&error);
    QCOMPARE(accounts.size(), 3);
    QVERIFY(std::any_of(accounts.cbegin(), accounts.cend(), [](const Account& account) {
      return account.provider == ProviderKind::Local &&
             account.id == QStringLiteral("local-account");
    }));

    Calendar gcal = makeCalendar("cal-google", google.id);
    Calendar ccal = makeCalendar("cal-caldav", caldav.id);
    QVERIFY(db.upsertCalendar(gcal, &error));
    QVERIFY(db.upsertCalendar(ccal, &error));

    const QList<Calendar> gcalendars = db.calendars(google.id, &error);
    const QList<Calendar> ccalendars = db.calendars(caldav.id, &error);
    QCOMPARE(gcalendars.size(), 1);
    QCOMPARE(ccalendars.size(), 1);
    QCOMPARE(gcalendars.first().accountId, google.id);
    QCOMPARE(ccalendars.first().id, ccal.id);

    const QList<CalendarSet> sets = db.calendarSets(&error);
    QCOMPARE(sets.size(), 1);
    QVERIFY(sets.first().calendarIds.contains(QStringLiteral("local-default")));
    QVERIFY(sets.first().calendarIds.contains(gcal.id));
    QVERIFY(sets.first().calendarIds.contains(ccal.id));

    QCOMPARE(db.removeAccount(google.id, &error), true);
    const QList<Calendar> nowForGoogle = db.calendars(google.id, &error);
    QVERIFY(nowForGoogle.isEmpty());
    const QList<Calendar> all = db.calendars({}, &error);
    // The seeded device-only calendar remains alongside the CalDAV fixture.
    QCOMPARE(all.size(), 2);
  }

  void localCalendarRemovalCascadesTransactionally() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    Database db;
    QString error;
    QVERIFY2(db.open(directory.filePath("store.sqlite"), &error), qPrintable(error));

    Calendar local = makeCalendar("local-removable", "local-account");
    local.remoteId.clear();
    local.href.clear();
    local.etag.clear();
    local.syncToken.clear();
    QVERIFY2(db.upsertCalendar(local, &error), qPrintable(error));

    Event retained = makeLocalEvent(local.id, "retained");
    QVERIFY2(db.saveLocalEvent(&retained, OutboxOperation::Create, &error),
             qPrintable(error));
    Event pendingRemoval = makeLocalEvent(local.id, "pending-remove");
    QVERIFY2(db.saveLocalEvent(&pendingRemoval, OutboxOperation::Create, &error),
             qPrintable(error));
    const qint64 expectedRevision = pendingRemoval.localRevision;
    pendingRemoval.deleted = true;
    QVERIFY2(db.saveLocalEvent(&pendingRemoval, OutboxOperation::Remove, &error,
                               QStringLiteral("local-delete"), QStringLiteral("series"),
                               QStringLiteral("none"), expectedRevision),
             qPrintable(error));
    const QList<OutboxItem> queuedOperations = db.outboxItems();
    QVERIFY(std::any_of(
        queuedOperations.cbegin(), queuedOperations.cend(),
        [&local](const OutboxItem& item) { return item.calendarId == local.id; }));

    const qint64 beforeRejectedRemoval = db.changeRevision();
    QVERIFY(!db.removeLocalCalendar(QStringLiteral("local-default"), &error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(db.changeRevision(), beforeRejectedRemoval);

    Account remote = makeAccount("remote-owner", "Remote");
    QVERIFY2(db.upsertAccount(remote, &error), qPrintable(error));
    Calendar remoteCalendar = makeCalendar("remote-calendar", remote.id);
    QVERIFY2(db.upsertCalendar(remoteCalendar, &error), qPrintable(error));
    const qint64 beforeRemoteRejection = db.changeRevision();
    QVERIFY(!db.removeLocalCalendar(remoteCalendar.id, &error));
    QCOMPARE(db.changeRevision(), beforeRemoteRejection);

    const qint64 beforeRemoval = db.changeRevision();
    QVERIFY2(db.removeLocalCalendar(local.id, &error), qPrintable(error));
    QVERIFY(db.changeRevision() > beforeRemoval);
    QVERIFY(db.calendar(local.id).id.isEmpty());
    QVERIFY(db.event(retained.id).id.isEmpty());
    QVERIFY(db.event(pendingRemoval.id).id.isEmpty());
    const QList<OutboxItem> remainingOperations = db.outboxItems();
    QVERIFY(std::none_of(
        remainingOperations.cbegin(), remainingOperations.cend(),
        [&local](const OutboxItem& item) { return item.calendarId == local.id; }));
    const QList<CalendarSet> remainingSets = db.calendarSets(&error);
    QVERIFY(std::none_of(remainingSets.cbegin(), remainingSets.cend(),
                         [&local](const CalendarSet& set) {
                           return set.calendarIds.contains(local.id);
                         }));
  }

  void eventsOutboxFlow() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    Database db;
    QVERIFY(db.open(directory.filePath("store.sqlite")));
    QString error;

    Account account = makeAccount("acc-events", "Events");
    QVERIFY(db.upsertAccount(account, &error));
    Calendar cal = makeCalendar("cal-events", account.id);
    QVERIFY(db.upsertCalendar(cal, &error));

    Event remote1 = makeRemoteEvent(cal.id, "remote-1", 0);
    Event remote2 = makeRemoteEvent(cal.id, "remote-2", 3);
    QVERIFY2(db.applyRemoteEvent(remote1, &error),
             qPrintable(error.isEmpty() ? QStringLiteral("missing error") : error));
    QVERIFY2(db.applyRemoteEvent(remote2, &error),
             qPrintable(error.isEmpty() ? QStringLiteral("missing error") : error));

    const QDateTime queryStart(QDate(2026, 2, 1), QTime(7, 30), QTimeZone::utc());
    const QDateTime queryEnd(QDate(2026, 2, 1), QTime(12, 0), QTimeZone::utc());
    const QList<Event> overlap = db.eventsBetween(queryStart, queryEnd, {}, &error);
    QCOMPARE(overlap.size(), 2);

    Event allDay = makeRemoteEvent(cal.id, "all-day", 0);
    allDay.summary = QStringLiteral("All Day");
    allDay.allDay = true;
    allDay.startUtc = QDateTime(QDate(2026, 2, 1), QTime(0, 0), QTimeZone::utc());
    allDay.endUtc = QDateTime(QDate(2026, 2, 2), QTime(0, 0), QTimeZone::utc());
    allDay.startDate = QDate(2026, 2, 1);
    allDay.endDate = QDate(2026, 2, 2);
    QVERIFY2(db.applyRemoteEvent(allDay, &error),
             qPrintable(error.isEmpty() ? QStringLiteral("missing error") : error));

    const QList<Event> allDayOverlap = db.eventsBetween(
        QDateTime(QDate(2026, 2, 1), QTime(0, 0), QTimeZone::utc()),
        QDateTime(QDate(2026, 2, 3), QTime(0, 0), QTimeZone::utc()), {cal.id}, &error);
    QCOMPARE(allDayOverlap.size(), 3);

    QList<Event> outOfRange = db.eventsBetween(queryEnd, queryStart, {}, &error);
    QVERIFY(outOfRange.isEmpty());
    QVERIFY(!error.isEmpty());

    Event localOne = makeLocalEvent(cal.id, QString());
    QVERIFY2(db.saveLocalEvent(&localOne, OutboxOperation::Create, &error),
             qPrintable(error.isEmpty() ? QStringLiteral("missing error") : error));

    Event localTwo = makeLocalEvent(cal.id, QString());
    localTwo.summary = QStringLiteral("Local Two");
    QVERIFY2(db.saveLocalEvent(&localTwo, OutboxOperation::Create, &error),
             qPrintable(error.isEmpty() ? QStringLiteral("missing error") : error));

    QList<OutboxItem> readyAll = db.readyOutbox(100, &error);
    QCOMPARE(readyAll.size(), 2);
    const OutboxItem first = readyAll.first();
    QCOMPARE(first.operation, OutboxOperation::Create);
    QCOMPARE(first.state, OutboxState::Pending);
    QVERIFY2(db.updateOutboxState(first.id, OutboxState::Sending, 1,
                                  QDateTime::currentDateTimeUtc(), QStringLiteral(""),
                                  QStringLiteral(""), &error),
             qPrintable(error.isEmpty() ? QStringLiteral("missing error") : error));

    QList<OutboxItem> readyLimit = db.readyOutbox(1, &error);
    QCOMPARE(readyLimit.size(), 1);
    QCOMPARE(readyLimit.first().id, readyAll[1].id);

    Event removed = localTwo;
    QVERIFY(db.markLocalEventRemoved(removed.id, &error));
    QString lookupError;
    const Event reread = db.event(removed.id, &lookupError);
    QVERIFY(reread.id.isEmpty());
    QVERIFY(!lookupError.isEmpty());

    // A create that has never left the pending queue can be cancelled
    // locally. Neither a tombstone nor a remote Remove operation is needed.
    const QList<OutboxItem> readyAfterCancellation = db.readyOutbox(20, &error);
    QVERIFY(readyAfterCancellation.isEmpty());
  }

  void tasksAreStoredPerList() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    Database db;
    QString error;
    QVERIFY2(db.open(directory.filePath("store.sqlite"), &error), qPrintable(error));

    // Every installation has the device-only list.
    const QList<TaskList> lists = db.taskLists(&error);
    QCOMPARE(lists.size(), 1);
    QCOMPARE(lists.first().id, QString::fromLatin1(kLocalTaskListId));
    QCOMPARE(lists.first().capabilities.value("provider").toString(),
             QStringLiteral("local"));

    Task buy;
    buy.listId = QString::fromLatin1(kLocalTaskListId);
    buy.title = QStringLiteral("  Buy milk  ");
    buy.dueDate = QDate(2026, 10, 2);
    QVERIFY2(db.saveLocalTask(&buy, -1, &error), qPrintable(error));
    QVERIFY(!buy.id.isEmpty());
    QCOMPARE(buy.title, QStringLiteral("Buy milk"));
    QVERIFY(!buy.dirty);
    QVERIFY(buy.pendingOperation.isEmpty());

    Task later;
    later.listId = buy.listId;
    later.title = QStringLiteral("Someday");
    QVERIFY2(db.saveLocalTask(&later, -1, &error), qPrintable(error));

    Task empty;
    empty.listId = buy.listId;
    empty.title = QStringLiteral("   ");
    QVERIFY(!db.saveLocalTask(&empty, -1, &error));
    QCOMPARE(error, QStringLiteral("A task needs a title"));

    // Completing stamps the time; a stale revision is refused.
    Task done = db.task(buy.id, &error);
    done.completed = true;
    QVERIFY2(db.saveLocalTask(&done, buy.localRevision, &error), qPrintable(error));
    QVERIFY(done.completedAt.isValid());
    Task stale = done;
    stale.title = QStringLiteral("Stale");
    QVERIFY(!db.saveLocalTask(&stale, buy.localRevision, &error));

    TaskQuery open;
    open.includeCompleted = false;
    QCOMPARE(db.tasks(open, &error).size(), 1);
    TaskQuery due;
    due.dueStart = QDate(2026, 10, 1);
    due.dueEnd = QDate(2026, 10, 3);
    const QList<Task> dueTasks = db.tasks(due, &error);
    QCOMPARE(dueTasks.size(), 1);
    QCOMPARE(dueTasks.first().id, buy.id);

    TaskQuery page;
    page.limit = 1;
    page.offset = 1;
    const QList<Task> second = db.tasks(page, &error);
    QCOMPARE(second.size(), 1);
    QVERIFY(second.first().id != db.tasks({}, &error).first().id);

    QVERIFY2(db.removeLocalTask(later.id, &error), qPrintable(error));
    QCOMPARE(db.tasks({}, &error).size(), 1);

    // A provider list keeps the write it owes on the task row.
    Account account = makeAccount("acc-tasks", "Tasks account");
    QVERIFY(db.upsertAccount(account, &error));
    TaskList remote;
    remote.id = QStringLiteral("remote-list");
    remote.accountId = account.id;
    remote.remoteId = QStringLiteral("list-1");
    remote.name = QStringLiteral("Work");
    QVERIFY2(db.upsertTaskList(remote, &error), qPrintable(error));
    Task report;
    report.listId = remote.id;
    report.title = QStringLiteral("Send report");
    QVERIFY2(db.saveLocalTask(&report, -1, &error), qPrintable(error));
    QVERIFY(report.dirty);
    QCOMPARE(report.pendingOperation, QStringLiteral("create"));
    report.notes = QStringLiteral("Before Friday");
    QVERIFY2(db.saveLocalTask(&report, -1, &error), qPrintable(error));
    // An edit before the first upload is still a create.
    QCOMPARE(report.pendingOperation, QStringLiteral("create"));
    // Never uploaded, so removing it needs nothing from the provider.
    QVERIFY2(db.removeLocalTask(report.id, &error), qPrintable(error));
    QVERIFY(db.task(report.id, &error).id.isEmpty());

    // Removing the account removes its lists and tasks.
    QVERIFY(db.removeAccount(account.id, &error));
    QCOMPARE(db.taskLists(&error).size(), 1);
  }

  void conferenceRequestSurvivesFoldedEdits() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    Database db;
    QVERIFY(db.open(directory.filePath("store.sqlite")));
    QString error;
    Account account = makeAccount("acc-conference", "Conference");
    QVERIFY(db.upsertAccount(account, &error));
    Calendar cal = makeCalendar("cal-conference", account.id);
    QVERIFY(db.upsertCalendar(cal, &error));

    Event local = makeLocalEvent(cal.id, QString());
    local.conferenceRequestId = QStringLiteral("meet-request");
    QVERIFY2(db.saveLocalEvent(&local, OutboxOperation::Create, &error),
             qPrintable(error));
    // A later edit that says nothing about the conference is folded into the
    // same queued create and must not drop the request.
    Event edited = db.event(local.id, &error);
    QVERIFY(edited.conferenceRequestId.isEmpty());
    edited.summary = QStringLiteral("Renamed");
    QVERIFY2(db.saveLocalEvent(&edited, OutboxOperation::Update, &error),
             qPrintable(error));
    const QList<OutboxItem> ready = db.readyOutbox(10, &error);
    QCOMPARE(ready.size(), 1);
    QCOMPARE(ready.first().operation, OutboxOperation::Create);
    const Event queued = eventFromJson(ready.first().payload);
    QCOMPARE(queued.summary, QStringLiteral("Renamed"));
    QCOMPARE(queued.conferenceRequestId, QStringLiteral("meet-request"));
  }

  void eventByUidMatchesCanonicalRecurrenceForms() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    Database db;
    QString error;
    QVERIFY2(db.open(directory.filePath(QStringLiteral("store.sqlite")), &error),
             qPrintable(error));
    Account account =
        makeAccount(QStringLiteral("acc-identity"), QStringLiteral("Identity"));
    QVERIFY2(db.upsertAccount(account, &error), qPrintable(error));
    Calendar calendar = makeCalendar(QStringLiteral("cal-identity"), account.id);
    QVERIFY2(db.upsertCalendar(calendar, &error), qPrintable(error));

    Event master = makeRemoteEvent(calendar.id, QStringLiteral("identity-master"), 0);
    master.uid = QStringLiteral("identity-series");
    master.recurrenceRule = QStringLiteral("FREQ=DAILY;COUNT=3");
    master.startTimeZone = QStringLiteral("America/New_York");
    QVERIFY2(db.applyRemoteEvent(master, &error), qPrintable(error));

    Event exception = master;
    exception.id = QStringLiteral("identity-exception");
    exception.remoteId = QStringLiteral("remote-identity-exception");
    exception.recurrenceRule.clear();
    exception.recurrenceId = QStringLiteral("TZID=America/New_York:20260904T090000");
    exception.startUtc = QDateTime(QDate(2026, 9, 4), QTime(13, 0), QTimeZone::UTC);
    exception.endUtc = exception.startUtc.addSecs(3600);
    QVERIFY2(db.applyRemoteEvent(exception, &error), qPrintable(error));

    const Event byBasic = db.eventByUid(calendar.id, master.uid,
                                        QStringLiteral("20260904T090000"), &error);
    QCOMPARE(byBasic.id, exception.id);
    const Event byRange = db.eventByUid(
        calendar.id, master.uid,
        QStringLiteral("RANGE=THISANDFUTURE;TZID=America/New_York:2026-09-04T09:00:00"),
        &error);
    QCOMPARE(byRange.id, exception.id);

    Event pulled = exception;
    pulled.id.clear();
    pulled.remoteId.clear();
    pulled.recurrenceId = QStringLiteral("20260904T130000Z");
    pulled.summary = QStringLiteral("Canonical pull refresh");
    QVERIFY2(db.applyRemoteEvent(pulled, &error), qPrintable(error));
    QCOMPARE(db.eventsByUid(calendar.id, master.uid, &error).size(), 2);
    QCOMPARE(db.event(exception.id, &error).summary,
             QStringLiteral("Canonical pull refresh"));
    QVERIFY(db.eventByUid(calendar.id, master.uid,
                          QStringLiteral("TZID=America/New_York:20260905T090000"),
                          &error)
                .id.isEmpty());
  }

  void moveRejectsCanonicalRecurrenceCollision() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    Database db;
    QString error;
    QVERIFY2(db.open(directory.filePath(QStringLiteral("store.sqlite")), &error),
             qPrintable(error));

    Account account = makeAccount(QStringLiteral("acc-move-identity"),
                                  QStringLiteral("Move identity"));
    QVERIFY2(db.upsertAccount(account, &error), qPrintable(error));
    Calendar sourceCalendar =
        makeCalendar(QStringLiteral("cal-move-identity-source"), account.id);
    Calendar targetCalendar =
        makeCalendar(QStringLiteral("cal-move-identity-target"), account.id);
    QVERIFY2(db.upsertCalendar(sourceCalendar, &error), qPrintable(error));
    QVERIFY2(db.upsertCalendar(targetCalendar, &error), qPrintable(error));

    Event source =
        makeRemoteEvent(sourceCalendar.id, QStringLiteral("move-identity-source"), 0);
    source.uid = QStringLiteral("move-identity-series");
    source.recurrenceId = QStringLiteral("TZID=America/New_York:20260904T090000");
    source.startTimeZone = QStringLiteral("America/New_York");
    source.endTimeZone = QStringLiteral("America/New_York");
    source.startUtc = QDateTime(QDate(2026, 9, 4), QTime(13, 0), QTimeZone::UTC);
    source.endUtc = source.startUtc.addSecs(3600);
    QVERIFY2(db.applyRemoteEvent(source, &error), qPrintable(error));
    source = db.event(source.id, &error);

    Event target = source;
    target.id = QStringLiteral("move-identity-target-event");
    target.remoteId = QStringLiteral("remote-move-identity-target-event");
    target.calendarId = targetCalendar.id;
    target.recurrenceId = QStringLiteral("20260904T130000Z");
    target.etag = QStringLiteral("etag-move-identity-target-event");
    QVERIFY2(db.applyRemoteEvent(target, &error), qPrintable(error));

    Event requestedMove = source;
    requestedMove.calendarId = targetCalendar.id;
    QVERIFY(!db.moveLocalEvent(
        &requestedMove, &error, QStringLiteral("move-identity-collision"),
        QStringLiteral("series"), QStringLiteral("none"), source.localRevision));
    QVERIFY2(!error.isEmpty(), qPrintable(error));
    QCOMPARE(db.event(source.id, &error).calendarId, sourceCalendar.id);
    QVERIFY(db.outboxItems(20, &error).isEmpty());
  }

  void explicitRemoteIdentityKeepsLocalRevisionMonotonic() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    Database db;
    QString error;
    QVERIFY2(db.open(directory.filePath(QStringLiteral("store.sqlite")), &error),
             qPrintable(error));

    Account account =
        makeAccount(QStringLiteral("acc-revisions"), QStringLiteral("Revisions"));
    QVERIFY2(db.upsertAccount(account, &error), qPrintable(error));
    Calendar calendar = makeCalendar(QStringLiteral("cal-revisions"), account.id);
    QVERIFY2(db.upsertCalendar(calendar, &error), qPrintable(error));

    Event remote = makeRemoteEvent(calendar.id, QStringLiteral("stable-row"), 0);
    remote.localRevision = 0;
    QVERIFY2(db.applyRemoteEvent(remote, &error), qPrintable(error));
    const Event first = db.event(remote.id, &error);
    QVERIFY2(first.localRevision > 0, qPrintable(error));

    Event refreshed = remote;
    refreshed.summary = QStringLiteral("Refreshed remotely");
    refreshed.etag = QStringLiteral("etag-stable-row-v2");
    refreshed.localRevision = 0;
    QVERIFY2(db.applyRemoteEvent(refreshed, &error), qPrintable(error));
    const Event second = db.event(remote.id, &error);
    QVERIFY(second.localRevision > first.localRevision);

    Event local = second;
    local.summary = QStringLiteral("Edited locally");
    QVERIFY2(db.saveLocalEvent(&local, OutboxOperation::Update, &error,
                               QStringLiteral("revision-ack"), QStringLiteral("series"),
                               QStringLiteral("none"), second.localRevision),
             qPrintable(error));
    const qint64 optimisticRevision = local.localRevision;
    QVERIFY(optimisticRevision > second.localRevision);
    const QList<OutboxItem> ready = db.readyOutbox(10, &error);
    QCOMPARE(ready.size(), 1);

    Event acknowledged = local;
    acknowledged.etag = QStringLiteral("etag-stable-row-v3");
    QVERIFY2(db.completeOutbox(ready.first().id, &acknowledged, &error),
             qPrintable(error));
    const Event afterAcknowledgement = db.event(remote.id, &error);
    QVERIFY(afterAcknowledgement.localRevision >= optimisticRevision);

    // CalDAV follows a successful write by parsing the acknowledged VCALENDAR
    // and applying that canonical remote snapshot with the known local row ID.
    // A parser-produced revision of zero must never reset the optimistic row.
    Event parsedAcknowledgement = refreshed;
    parsedAcknowledgement.id = remote.id;
    parsedAcknowledgement.summary = local.summary;
    parsedAcknowledgement.etag = acknowledged.etag;
    parsedAcknowledgement.localRevision = 0;
    QVERIFY2(db.applyRemoteEvent(parsedAcknowledgement, &error), qPrintable(error));
    const Event final = db.event(remote.id, &error);
    QVERIFY(final.localRevision > afterAcknowledgement.localRevision);
    QCOMPARE(final.summary, local.summary);
    QVERIFY(!final.dirty);
  }

  void mutationRecoveryUndoConflictAndReminders() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    Database db;
    QString error;
    QVERIFY2(db.open(directory.filePath("store.sqlite"), &error), qPrintable(error));

    Account account = makeAccount("acc-durable", "Durable");
    QVERIFY(db.upsertAccount(account, &error));
    Calendar calendar = makeCalendar("cal-durable", account.id);
    QVERIFY(db.upsertCalendar(calendar, &error));

    Event pending = makeLocalEvent(calendar.id, QString());
    pending.summary = QStringLiteral("Crash recovery");
    QVERIFY(db.saveLocalEvent(&pending, OutboxOperation::Create, &error,
                              QStringLiteral("mutation-crash")));
    QList<OutboxItem> ready = db.readyOutbox(10, &error);
    QCOMPARE(ready.size(), 1);
    QVERIFY(db.updateOutboxState(ready.first().id, OutboxState::Sending, 1, QDateTime(),
                                 {}, {}, &error));
    QVERIFY(db.readyOutbox(10, &error).isEmpty());
    QVERIFY(db.recoverExpiredOutbox(&error));
    ready = db.readyOutbox(10, &error);
    QCOMPARE(ready.size(), 1);
    QCOMPARE(ready.first().state, OutboxState::Pending);
    QCOMPARE(ready.first().errorCode, QStringLiteral("recovered_after_restart"));

    Event acknowledged = pending;
    acknowledged.remoteId = QStringLiteral("remote-pending");
    acknowledged.etag = QStringLiteral("v1");
    QVERIFY(db.completeOutbox(ready.first().id, &acknowledged, &error));

    Event removeCandidate = makeRemoteEvent(calendar.id, "remove-me", 1);
    QVERIFY(db.applyRemoteEvent(removeCandidate, &error));
    QVERIFY(db.markLocalEventRemoved(removeCandidate.id, &error));
    const QList<OutboxItem> operations = db.outboxItems(20, &error);
    const auto removeIt =
        std::find_if(operations.cbegin(), operations.cend(),
                     [&removeCandidate](const OutboxItem& item) {
                       return item.eventId == removeCandidate.id &&
                              item.operation == OutboxOperation::Remove &&
                              item.state != OutboxState::Done;
                     });
    QVERIFY(removeIt != operations.cend());
    QVERIFY(removeIt->notBefore > QDateTime::currentDateTimeUtc());
    error.clear();
    const QList<OutboxItem> delayedReady = db.readyOutbox(20, &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QVERIFY(delayedReady.isEmpty());
    QVERIFY(db.discardOutbox(removeIt->id, &error));
    const Event restored = db.event(removeCandidate.id, &error);
    QVERIFY(!restored.deleted);
    QCOMPARE(restored.syncState, QStringLiteral("clean"));

    Event conflicted = makeRemoteEvent(calendar.id, "conflicted", 2);
    QVERIFY(db.applyRemoteEvent(conflicted, &error));
    conflicted = db.event(conflicted.id, &error);
    conflicted.summary = QStringLiteral("Local edit");
    QVERIFY(db.saveLocalEvent(&conflicted, OutboxOperation::Update, &error,
                              QStringLiteral("mutation-conflict"),
                              QStringLiteral("series"), QStringLiteral("none"),
                              conflicted.localRevision));
    Event remoteChanged = conflicted;
    remoteChanged.id.clear();
    remoteChanged.summary = QStringLiteral("Remote edit");
    remoteChanged.etag = QStringLiteral("v2");
    remoteChanged.dirty = false;
    bool didConflict = false;
    QVERIFY(db.applyRemoteEvent(remoteChanged, &error, &didConflict));
    QVERIFY(didConflict);
    const QList<Conflict> conflicts = db.conflicts(true, &error);
    QCOMPARE(conflicts.size(), 1);
    QVERIFY(db.resolveConflict(conflicts.first().id, QStringLiteral("keep_remote"), {},
                               &error));
    QCOMPARE(db.event(conflicted.id, &error).summary, QStringLiteral("Remote edit"));

    Event reminder = makeLocalEvent(QStringLiteral("local-default"), QString());
    reminder.summary = QStringLiteral("Recurring reminder");
    reminder.startUtc = QDateTime::currentDateTimeUtc().addSecs(3600);
    reminder.endUtc = reminder.startUtc.addSecs(1800);
    reminder.startDate = reminder.startUtc.date();
    reminder.endDate = reminder.endUtc.date();
    reminder.recurrenceRule = QStringLiteral("FREQ=DAILY;COUNT=3");
    reminder.reminders =
        QJsonArray{QJsonObject{{QStringLiteral("method"), QStringLiteral("popup")},
                               {QStringLiteral("minutes"), 15}}};
    QVERIFY(db.saveLocalEvent(&reminder, OutboxOperation::Create, &error));
    const QList<ReminderJob> reminders = db.reminders(20, &error);
    QCOMPARE(reminders.size(), 3);
    for (const ReminderJob& job : reminders) {
      QVERIFY(!job.occurrenceId.isEmpty());
      const QDateTime occurrence = dateTimeFromIso(job.occurrenceId);
      QVERIFY(occurrence.isValid());
      QCOMPARE(job.fireAt, occurrence.addSecs(-15 * 60));
    }
  }

  void pullAndProviderConflictsConvergePerEvent() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    Database db;
    QString error;
    QVERIFY2(db.open(directory.filePath(QStringLiteral("store.sqlite")), &error),
             qPrintable(error));

    Account account = makeAccount(QStringLiteral("converge-account"),
                                  QStringLiteral("Conflict convergence"));
    Calendar calendar = makeCalendar(QStringLiteral("converge-calendar"), account.id);
    QVERIFY2(db.upsertAccount(account, &error), qPrintable(error));
    QVERIFY2(db.upsertCalendar(calendar, &error), qPrintable(error));

    Event initial = makeRemoteEvent(calendar.id, QStringLiteral("pull-then-412"), 0);
    initial.rawPayload = QStringLiteral("remote-v1");
    QVERIFY2(db.applyRemoteEvent(initial, &error), qPrintable(error));
    Event local = db.event(initial.id, &error);
    local.summary = QStringLiteral("Local pending edit");
    QVERIFY2(db.saveLocalEvent(&local, OutboxOperation::Update, &error,
                               QStringLiteral("pull-then-412-mutation"),
                               QStringLiteral("series"), QStringLiteral("none"),
                               local.localRevision),
             qPrintable(error));
    const QList<OutboxItem> operations = db.outboxItems(20, &error);
    const auto mutation = std::find_if(
        operations.cbegin(), operations.cend(), [&local](const auto& item) {
          return item.eventId == local.id && item.state != OutboxState::Done;
        });
    QVERIFY(mutation != operations.cend());

    Event remote = initial;
    remote.id.clear();
    remote.etag = QStringLiteral("remote-v2");
    remote.summary = QStringLiteral("Remote concurrent edit");
    remote.rawPayload = QStringLiteral("remote-v2-payload");
    for (int repeat = 0; repeat < 2; ++repeat) {
      bool conflicted = false;
      QVERIFY2(db.applyRemoteEvent(remote, &error, &conflicted), qPrintable(error));
      QVERIFY(conflicted);
      const QList<Conflict> pullConflicts = db.conflicts(true, &error);
      QCOMPARE(pullConflicts.size(), 1);
      QCOMPARE(pullConflicts.first().eventId, local.id);
      QCOMPARE(pullConflicts.first().mutationId, 0);
    }

    // The provider's stale precondition result upgrades the pull-discovered
    // row instead of creating a second user-visible conflict.
    QVERIFY2(db.recordProviderConflict(mutation->id, &remote, &error),
             qPrintable(error));
    QList<Conflict> unresolved = db.conflicts(true, &error);
    QCOMPARE(unresolved.size(), 1);
    QCOMPARE(unresolved.first().eventId, local.id);
    QCOMPARE(unresolved.first().mutationId, mutation->id);
    QCOMPARE(
        unresolved.first().remoteSnapshot.value(QStringLiteral("summary")).toString(),
        remote.summary);

    // A later pull cannot erase the mutation association, and a repeated 412
    // remains idempotent.
    bool conflicted = false;
    QVERIFY2(db.applyRemoteEvent(remote, &error, &conflicted), qPrintable(error));
    QVERIFY(conflicted);
    QVERIFY2(db.recordProviderConflict(mutation->id, &remote, &error),
             qPrintable(error));
    unresolved = db.conflicts(true, &error);
    QCOMPARE(unresolved.size(), 1);
    QCOMPARE(unresolved.first().mutationId, mutation->id);

    Event deleted = makeRemoteEvent(calendar.id, QStringLiteral("repeated-delete"), 1);
    QVERIFY2(db.applyRemoteEvent(deleted, &error), qPrintable(error));
    Event dirtyDeleted = db.event(deleted.id, &error);
    dirtyDeleted.summary = QStringLiteral("Local edit before remote delete");
    QVERIFY2(db.saveLocalEvent(&dirtyDeleted, OutboxOperation::Update, &error,
                               QStringLiteral("repeated-delete-mutation"),
                               QStringLiteral("series"), QStringLiteral("none"),
                               dirtyDeleted.localRevision),
             qPrintable(error));
    for (int repeat = 0; repeat < 2; ++repeat) {
      bool deleteConflict = false;
      QVERIFY2(db.removeRemoteEvent(calendar.id, deleted.remoteId,
                                    QStringLiteral("remote-delete"), &error,
                                    &deleteConflict),
               qPrintable(error));
      QVERIFY(deleteConflict);
    }
    unresolved = db.conflicts(true, &error);
    QCOMPARE(std::count_if(unresolved.cbegin(), unresolved.cend(),
                           [&dirtyDeleted](const Conflict& item) {
                             return item.eventId == dirtyDeleted.id;
                           }),
             1);
  }

  void newestConflictResolutionUsesProviderAndLocalTimestamps() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    Database db;
    QString error;
    QVERIFY2(db.open(directory.filePath(QStringLiteral("store.sqlite")), &error),
             qPrintable(error));
    Account account =
        makeAccount(QStringLiteral("newest-account"), QStringLiteral("Newest update"));
    Calendar calendar = makeCalendar(QStringLiteral("newest-calendar"), account.id);
    QVERIFY2(db.upsertAccount(account, &error), qPrintable(error));
    QVERIFY2(db.upsertCalendar(calendar, &error), qPrintable(error));

    Event remoteWins = makeRemoteEvent(calendar.id, QStringLiteral("remote-wins"), 0);
    QVERIFY2(db.applyRemoteEvent(remoteWins, &error), qPrintable(error));
    Event local = db.event(remoteWins.id, &error);
    local.summary = QStringLiteral("Older local edit");
    QVERIFY2(db.saveLocalEvent(&local, OutboxOperation::Update, &error,
                               QStringLiteral("remote-wins-mutation"),
                               QStringLiteral("series"), QStringLiteral("none"),
                               local.localRevision),
             qPrintable(error));
    local = db.event(remoteWins.id, &error);
    Event newerRemote = remoteWins;
    newerRemote.id.clear();
    newerRemote.etag = QStringLiteral("remote-wins-v2");
    newerRemote.summary = QStringLiteral("Newer remote edit");
    newerRemote.updatedAt = local.updatedAt.addSecs(60);
    bool conflicted = false;
    QVERIFY2(db.applyRemoteEvent(newerRemote, &error, &conflicted), qPrintable(error));
    QVERIFY(conflicted);
    bool queuedLocalWrites = false;
    QCOMPARE(db.resolveNewestConflicts(&queuedLocalWrites, &error), 1);
    QVERIFY(!queuedLocalWrites);
    QCOMPARE(db.event(remoteWins.id, &error).summary,
             QStringLiteral("Newer remote edit"));
    QVERIFY(db.conflicts(true, &error).isEmpty());

    Event localWins = makeRemoteEvent(calendar.id, QStringLiteral("local-wins"), 1);
    QVERIFY2(db.applyRemoteEvent(localWins, &error), qPrintable(error));
    local = db.event(localWins.id, &error);
    local.summary = QStringLiteral("Newer local edit");
    QVERIFY2(db.saveLocalEvent(&local, OutboxOperation::Update, &error,
                               QStringLiteral("local-wins-mutation"),
                               QStringLiteral("series"), QStringLiteral("none"),
                               local.localRevision),
             qPrintable(error));
    local = db.event(localWins.id, &error);
    Event olderRemote = localWins;
    olderRemote.id.clear();
    olderRemote.etag = QStringLiteral("local-wins-v2");
    olderRemote.summary = QStringLiteral("Older remote edit");
    olderRemote.updatedAt = local.updatedAt.addSecs(-60);
    conflicted = false;
    QVERIFY2(db.applyRemoteEvent(olderRemote, &error, &conflicted), qPrintable(error));
    QVERIFY(conflicted);
    queuedLocalWrites = false;
    QCOMPARE(db.resolveNewestConflicts(&queuedLocalWrites, &error), 1);
    QVERIFY(queuedLocalWrites);
    QCOMPARE(db.event(localWins.id, &error).summary,
             QStringLiteral("Newer local edit"));
    QVERIFY(db.conflicts(true, &error).isEmpty());
  }

  void newestConflictResolutionPreservesUncertainOrdering() {
    for (const QString& scenario :
         {QStringLiteral("missing_remote_time"), QStringLiteral("equal_times"),
          QStringLiteral("same_second"), QStringLiteral("remote_deletion")}) {
      QTemporaryDir directory;
      QVERIFY(directory.isValid());
      Database db;
      QString error;
      QVERIFY2(db.open(directory.filePath(QStringLiteral("store.sqlite")), &error),
               qPrintable(error));
      const Account account =
          makeAccount(QStringLiteral("uncertain-account"), scenario);
      const Calendar calendar =
          makeCalendar(QStringLiteral("uncertain-calendar"), account.id);
      QVERIFY2(db.upsertAccount(account, &error), qPrintable(error));
      QVERIFY2(db.upsertCalendar(calendar, &error), qPrintable(error));
      Event original = makeRemoteEvent(calendar.id, scenario, 0);
      QVERIFY2(db.applyRemoteEvent(original, &error), qPrintable(error));
      Event local = db.event(original.id, &error);
      local.summary = QStringLiteral("Preserve this unsent edit");
      QVERIFY2(db.saveLocalEvent(&local, OutboxOperation::Update, &error, scenario,
                                 QStringLiteral("series"), QStringLiteral("none"),
                                 local.localRevision),
               qPrintable(error));
      local = db.event(original.id, &error);
      bool conflicted = false;
      if (scenario == QStringLiteral("remote_deletion")) {
        QVERIFY2(
            db.removeRemoteEvent(calendar.id, original.remoteId,
                                 QStringLiteral("remote-delete"), &error, &conflicted),
            qPrintable(error));
      } else {
        Event remote = original;
        remote.id.clear();
        remote.etag = QStringLiteral("different-provider-revision");
        remote.summary = QStringLiteral("Competing provider edit");
        remote.updatedAt = scenario == QStringLiteral("equal_times") ? local.updatedAt
                           : scenario == QStringLiteral("same_second")
                               ? QDateTime::fromSecsSinceEpoch(
                                     local.updatedAt.toSecsSinceEpoch(), QTimeZone::UTC)
                               : QDateTime();
        QVERIFY2(db.applyRemoteEvent(remote, &error, &conflicted), qPrintable(error));
      }
      QVERIFY2(conflicted, qPrintable(scenario));
      const qint64 before = db.changeRevision();
      bool queued = true;
      QCOMPARE(db.resolveNewestConflicts(&queued, &error), 0);
      QVERIFY(!queued);
      QCOMPARE(db.changeRevision(), before);
      QCOMPARE(db.event(original.id, &error).summary, local.summary);
      QCOMPARE(db.conflicts(true, &error).size(), 1);
      QCOMPARE(db.conflicts(true, &error).first().state, QStringLiteral("unresolved"));
    }
  }

  void conflictBookkeepingPreservesEditChronology() {
    for (const bool acknowledgeEarlierWrite : {false, true}) {
      QTemporaryDir directory;
      QVERIFY(directory.isValid());
      Database db;
      QString error;
      QVERIFY2(db.open(directory.filePath(QStringLiteral("store.sqlite")), &error),
               qPrintable(error));
      const Account account = makeAccount(QStringLiteral("chronology-account"),
                                          QStringLiteral("Edit chronology"));
      const Calendar calendar =
          makeCalendar(QStringLiteral("chronology-calendar"), account.id);
      QVERIFY2(db.upsertAccount(account, &error), qPrintable(error));
      QVERIFY2(db.upsertCalendar(calendar, &error), qPrintable(error));
      Event original = makeRemoteEvent(calendar.id, QStringLiteral("chronology"), 0);
      QVERIFY2(db.applyRemoteEvent(original, &error), qPrintable(error));
      Event local = db.event(original.id, &error);
      local.summary = QStringLiteral("First local edit");
      QVERIFY2(db.saveLocalEvent(&local, OutboxOperation::Update, &error,
                                 QStringLiteral("chronology-first"),
                                 QStringLiteral("series"), QStringLiteral("none"),
                                 local.localRevision),
               qPrintable(error));
      const auto firstOperations = db.readyOutbox(10, &error);
      QCOMPARE(firstOperations.size(), 1);
      const qint64 firstMutationId = firstOperations.first().id;
      Event acknowledgement = local;
      acknowledgement.etag = QStringLiteral("acknowledged-provider-revision");
      if (acknowledgeEarlierWrite) {
        QVERIFY2(db.updateOutboxState(firstMutationId, OutboxState::Sending, 1,
                                      QDateTime::currentDateTimeUtc().addSecs(60), {},
                                      {}, &error),
                 qPrintable(error));
        local.summary = QStringLiteral("Second pending local edit");
        QVERIFY2(db.saveLocalEvent(&local, OutboxOperation::Update, &error,
                                   QStringLiteral("chronology-second"),
                                   QStringLiteral("series"), QStringLiteral("none"),
                                   local.localRevision),
                 qPrintable(error));
      }
      const QDateTime editedAt = db.event(local.id, &error).updatedAt;
      Event competing = original;
      competing.id.clear();
      competing.etag = QStringLiteral("competing-provider-revision");
      competing.summary = QStringLiteral("Same-second competing provider edit");
      competing.updatedAt =
          QDateTime::fromSecsSinceEpoch(editedAt.toSecsSinceEpoch(), QTimeZone::UTC);

      // Network completion and repeated conflict observation may happen much
      // later than the actual edit; neither establishes a newer local version.
      QTest::qWait(1100);
      if (acknowledgeEarlierWrite) {
        QVERIFY2(db.completeOutbox(firstMutationId, &acknowledgement, &error),
                 qPrintable(error));
      } else {
        QVERIFY2(db.recordProviderConflict(firstMutationId, &competing, &error),
                 qPrintable(error));
        bool queued = true;
        QCOMPARE(db.resolveNewestConflicts(&queued, &error), 0);
        QVERIFY(!queued);
      }
      bool conflicted = false;
      QVERIFY2(db.applyRemoteEvent(competing, &error, &conflicted), qPrintable(error));
      QVERIFY(conflicted);
      if (!acknowledgeEarlierWrite) {
        QVERIFY2(db.recordProviderConflict(firstMutationId, &competing, &error),
                 qPrintable(error));
      }
      bool queued = true;
      QCOMPARE(db.resolveNewestConflicts(&queued, &error), 0);
      QVERIFY(!queued);
      QCOMPARE(db.event(local.id, &error).updatedAt, editedAt);
      QCOMPARE(db.event(local.id, &error).summary, local.summary);
      QCOMPARE(db.conflicts(true, &error).size(), 1);
      QCOMPARE(db.conflicts(true, &error).first().state, QStringLiteral("unresolved"));
    }
  }

  void providerConflictsResolveAtomically() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString databasePath = directory.filePath(QStringLiteral("store.sqlite"));
    Database db;
    QString error;
    QVERIFY2(db.open(databasePath, &error), qPrintable(error));

    Account account = makeAccount(QStringLiteral("acc-provider-conflicts"),
                                  QStringLiteral("Provider conflicts"));
    QVERIFY2(db.upsertAccount(account, &error), qPrintable(error));
    Calendar calendar =
        makeCalendar(QStringLiteral("cal-provider-conflicts"), account.id);
    QVERIFY2(db.upsertCalendar(calendar, &error), qPrintable(error));

    const auto executeExternally = [&databasePath](const QString& statement) {
      const QString connectionName =
          QStringLiteral("conflict-trigger-%1")
              .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
      bool succeeded = false;
      {
        QSqlDatabase connection =
            QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName);
        connection.setDatabaseName(databasePath);
        if (connection.open()) {
          QSqlQuery query(connection);
          succeeded = query.exec(statement);
          connection.close();
        }
      }
      QSqlDatabase::removeDatabase(connectionName);
      return succeeded;
    };

    struct ResolutionCase {
      QString name;
      QString strategy;
      bool remoteDeleted = false;
    };
    const QList<ResolutionCase> cases = {
        {QStringLiteral("keep-remote"), QStringLiteral("keep_remote"), false},
        {QStringLiteral("keep-local"), QStringLiteral("keep_local"), false},
        {QStringLiteral("merge"), QStringLiteral("merge"), false},
        {QStringLiteral("recreate-deleted"), QStringLiteral("keep_local"), true},
    };

    for (qsizetype index = 0; index < cases.size(); ++index) {
      const ResolutionCase& resolution = cases.at(index);
      Event initial = makeRemoteEvent(
          calendar.id, QStringLiteral("atomic-%1").arg(index), static_cast<int>(index));
      initial.rawPayload = QStringLiteral("BEGIN:VCALENDAR\r\nEND:VCALENDAR\r\n");
      QVERIFY2(db.applyRemoteEvent(initial, &error), qPrintable(error));

      Event local = db.event(initial.id, &error);
      local.summary = QStringLiteral("Local %1").arg(resolution.name);
      const qint64 expectedRevision = local.localRevision;
      QVERIFY2(db.saveLocalEvent(&local, OutboxOperation::Update, &error,
                                 QStringLiteral("atomic-mutation-%1").arg(index),
                                 QStringLiteral("series"), QStringLiteral("none"),
                                 expectedRevision),
               qPrintable(error));
      const QList<OutboxItem> queued = db.outboxItems(100, &error);
      const auto queuedMutation = std::find_if(
          queued.cbegin(), queued.cend(), [&local](const OutboxItem& item) {
            return item.eventId == local.id && item.state != OutboxState::Done;
          });
      QVERIFY(queuedMutation != queued.cend());

      Event remote = initial;
      remote.id = local.id;
      remote.summary = QStringLiteral("Remote %1").arg(resolution.name);
      remote.etag = QStringLiteral("remote-v2-%1").arg(index);
      remote.rawPayload =
          QStringLiteral("BEGIN:VCALENDAR\r\nX-REMOTE:%1\r\nEND:VCALENDAR\r\n")
              .arg(index);
      error.clear();
      QVERIFY2(
          db.recordProviderConflict(
              queuedMutation->id, resolution.remoteDeleted ? nullptr : &remote, &error),
          qPrintable(error));

      const QList<Conflict> unresolved = db.conflicts(true, &error);
      const auto conflict = std::find_if(
          unresolved.cbegin(), unresolved.cend(),
          [&local](const Conflict& item) { return item.eventId == local.id; });
      QVERIFY(conflict != unresolved.cend());
      QCOMPARE(conflict->mutationId, queuedMutation->id);
      QCOMPARE(conflict->localSnapshot.value(QStringLiteral("summary")).toString(),
               local.summary);
      if (resolution.remoteDeleted) {
        QCOMPARE(conflict->kind, QStringLiteral("remote_deleted"));
        QVERIFY(conflict->remoteSnapshot.isEmpty());
      } else {
        QCOMPARE(conflict->kind, QStringLiteral("remote_changed"));
        QCOMPARE(conflict->remoteSnapshot.value(QStringLiteral("summary")).toString(),
                 remote.summary);
      }
      const QList<OutboxItem> blocked = db.outboxItems(100, &error);
      const auto blockedMutation = std::find_if(
          blocked.cbegin(), blocked.cend(), [queuedMutation](const OutboxItem& item) {
            return item.id == queuedMutation->id;
          });
      QVERIFY(blockedMutation != blocked.cend());
      QCOMPARE(blockedMutation->state, OutboxState::Blocked);
      QCOMPARE(db.event(local.id, &error).syncState, QStringLiteral("conflict"));

      // Simulate an already-open legacy schema-2 database that still contains
      // the historical pull/provider duplicate. Resolution must be defensive
      // even before the next startup repair runs.
      QVERIFY(executeExternally(
          QStringLiteral("DROP INDEX conflicts_unresolved_event_index")));
      QVERIFY(executeExternally(QStringLiteral(R"SQL(
        INSERT INTO conflicts
          (event_id,mutation_id,kind,local_revision,remote_revision,
           local_snapshot_json,remote_snapshot_json,remote_payload,state,
           resolution_revision,created_at,resolved_at)
        SELECT event_id,NULL,kind,local_revision,remote_revision,
               local_snapshot_json,remote_snapshot_json,remote_payload,
               'unresolved',0,created_at,'' FROM conflicts WHERE id=%1
      )SQL")
                                    .arg(conflict->id)));
      const QList<Conflict> duplicates = db.conflicts(true, &error);
      QCOMPARE(std::count_if(
                   duplicates.cbegin(), duplicates.cend(),
                   [&local](const Conflict& item) { return item.eventId == local.id; }),
               2);

      const QString triggerName = QStringLiteral("reject_resolution_%1").arg(index);
      QVERIFY(executeExternally(
          QStringLiteral("CREATE TRIGGER %1 BEFORE UPDATE ON events WHEN OLD.id='%2' "
                         "BEGIN SELECT RAISE(ABORT,'forced resolution failure'); END")
              .arg(triggerName, local.id)));
      QJsonObject mergeDraft = conflict->localSnapshot;
      mergeDraft.insert(QStringLiteral("summary"),
                        QStringLiteral("Merged %1").arg(resolution.name));
      error.clear();
      QVERIFY(
          !db.resolveConflict(conflict->id, resolution.strategy, mergeDraft, &error));
      QVERIFY(!error.isEmpty());

      const QList<Conflict> afterRollback = db.conflicts(true, &error);
      QCOMPARE(std::count_if(
                   afterRollback.cbegin(), afterRollback.cend(),
                   [&local](const Conflict& item) { return item.eventId == local.id; }),
               2);
      const QList<OutboxItem> afterRollbackOutbox = db.outboxItems(100, &error);
      const auto preservedMutation =
          std::find_if(afterRollbackOutbox.cbegin(), afterRollbackOutbox.cend(),
                       [queuedMutation](const OutboxItem& item) {
                         return item.id == queuedMutation->id;
                       });
      QVERIFY(preservedMutation != afterRollbackOutbox.cend());
      QCOMPARE(preservedMutation->state, OutboxState::Blocked);
      QCOMPARE(db.event(local.id, &error).summary, local.summary);

      QVERIFY(executeExternally(QStringLiteral("DROP TRIGGER %1").arg(triggerName)));
      error.clear();
      QVERIFY2(
          db.resolveConflict(conflict->id, resolution.strategy, mergeDraft, &error),
          qPrintable(error));
      const QList<Conflict> resolvedConflicts = db.conflicts(true, &error);
      QVERIFY(std::none_of(
          resolvedConflicts.cbegin(), resolvedConflicts.cend(),
          [&local](const Conflict& item) { return item.eventId == local.id; }));
      QVERIFY(executeExternally(QStringLiteral(R"SQL(
        CREATE UNIQUE INDEX conflicts_unresolved_event_index
        ON conflicts(event_id) WHERE state='unresolved'
      )SQL")));

      const Event resolved = db.event(local.id, &error);
      if (resolution.strategy == QStringLiteral("keep_remote")) {
        QCOMPARE(resolved.summary, remote.summary);
        QCOMPARE(resolved.syncState, QStringLiteral("clean"));
      } else if (resolution.strategy == QStringLiteral("merge")) {
        QCOMPARE(resolved.summary,
                 mergeDraft.value(QStringLiteral("summary")).toString());
      } else {
        QCOMPARE(resolved.summary, local.summary);
      }
      if (resolution.remoteDeleted) {
        QVERIFY(resolved.remoteId.isEmpty());
        const QList<OutboxItem> recreated = db.outboxItems(100, &error);
        QVERIFY(std::any_of(recreated.cbegin(), recreated.cend(),
                            [&local](const OutboxItem& item) {
                              return item.eventId == local.id &&
                                     item.operation == OutboxOperation::Create &&
                                     item.state == OutboxState::Pending;
                            }));
      }
    }
  }

  void crossAccountMoveQueueIsAtomicAndDependencyOrdered() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("store.sqlite"));
    Database db;
    QString error;
    QVERIFY2(db.open(path, &error), qPrintable(error));

    Account targetAccount =
        makeAccount(QStringLiteral("cross-target-account"), QStringLiteral("Target"));
    QVERIFY2(db.upsertAccount(targetAccount, &error), qPrintable(error));
    Calendar targetCalendar =
        makeCalendar(QStringLiteral("cross-target-calendar"), targetAccount.id);
    QVERIFY2(db.upsertCalendar(targetCalendar, &error), qPrintable(error));

    Event source =
        makeLocalEvent(QStringLiteral("local-default"), QStringLiteral("cross-source"));
    QVERIFY2(db.saveLocalEvent(&source, OutboxOperation::Create, &error),
             qPrintable(error));
    Event destination = source;
    destination.calendarId = targetCalendar.id;
    QVERIFY2(db.moveEventAcrossAccounts(source, &destination, &error,
                                        QStringLiteral("cross-move"),
                                        QStringLiteral("series"),
                                        QStringLiteral("none"), source.localRevision),
             qPrintable(error));
    QVERIFY(destination.id != source.id);
    const QList<OutboxItem> operations = db.outboxItems(20, &error);
    const auto destinationOperation = std::find_if(
        operations.cbegin(), operations.cend(), [](const OutboxItem& item) {
          return item.idempotencyKey == QStringLiteral("cross-move:destination");
        });
    const auto sourceOperation = std::find_if(
        operations.cbegin(), operations.cend(), [](const OutboxItem& item) {
          return item.idempotencyKey == QStringLiteral("cross-move:source");
        });
    QVERIFY(destinationOperation != operations.cend());
    QVERIFY(sourceOperation != operations.cend());
    QCOMPARE(sourceOperation->dependencyId, QString::number(destinationOperation->id));
    QVERIFY(db.event(source.id, &error).deleted);

    // A retried IPC request reuses the durable destination rather than
    // creating another copy.
    Event retried = source;
    retried.calendarId = targetCalendar.id;
    QVERIFY2(db.moveEventAcrossAccounts(source, &retried, &error,
                                        QStringLiteral("cross-move"),
                                        QStringLiteral("series"),
                                        QStringLiteral("none"), source.localRevision),
             qPrintable(error));
    QCOMPARE(retried.id, destination.id);

    // Force the second half of a different move to fail. The outer savepoint
    // must roll back both the destination row and its create operation.
    Event rollbackSource = makeLocalEvent(QStringLiteral("local-default"),
                                          QStringLiteral("cross-rollback-source"));
    QVERIFY2(db.saveLocalEvent(&rollbackSource, OutboxOperation::Create, &error),
             qPrintable(error));
    const QString connectionName =
        QStringLiteral("cross-move-trigger-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    {
      QSqlDatabase raw =
          QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName);
      raw.setDatabaseName(path);
      QVERIFY(raw.open());
      QSqlQuery trigger(raw);
      QVERIFY2(trigger.exec(QStringLiteral(R"SQL(
        CREATE TRIGGER fail_cross_move_source BEFORE INSERT ON outbox
        WHEN new.idempotency_key='cross-rollback:source'
        BEGIN SELECT RAISE(ABORT, 'forced cross move failure'); END
      )SQL")),
               qPrintable(trigger.lastError().text()));
      raw.close();
    }
    QSqlDatabase::removeDatabase(connectionName);
    Event rolledBackDestination = rollbackSource;
    rolledBackDestination.calendarId = targetCalendar.id;
    rolledBackDestination.id.clear();
    QVERIFY(!db.moveEventAcrossAccounts(
        rollbackSource, &rolledBackDestination, &error,
        QStringLiteral("cross-rollback"), QStringLiteral("series"),
        QStringLiteral("none"), rollbackSource.localRevision));
    QVERIFY(db.event(rolledBackDestination.id).id.isEmpty());
    const QList<OutboxItem> afterRollback = db.outboxItems(50, &error);
    QVERIFY(std::none_of(
        afterRollback.cbegin(), afterRollback.cend(), [](const OutboxItem& item) {
          return item.idempotencyKey.startsWith(QStringLiteral("cross-rollback:"));
        }));
    QVERIFY(!db.event(rollbackSource.id, &error).deleted);
  }

  void filteredSearchPaginatesAfterAllFilters() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    Database db;
    QString error;
    QVERIFY2(db.open(directory.filePath(QStringLiteral("store.sqlite")), &error),
             qPrintable(error));

    Account account =
        makeAccount(QStringLiteral("search-account"), QStringLiteral("Search"));
    Account otherAccount = makeAccount(QStringLiteral("search-other-account"),
                                       QStringLiteral("Search other"));
    QVERIFY2(db.upsertAccount(account, &error), qPrintable(error));
    QVERIFY2(db.upsertAccount(otherAccount, &error), qPrintable(error));
    Calendar calendar = makeCalendar(QStringLiteral("search-calendar"), account.id);
    Calendar otherCalendar =
        makeCalendar(QStringLiteral("search-other-calendar"), otherAccount.id);
    QVERIFY2(db.upsertCalendar(calendar, &error), qPrintable(error));
    QVERIFY2(db.upsertCalendar(otherCalendar, &error), qPrintable(error));

    const auto saveMatch = [&db, &error](const QString& calendarId, const QString& id,
                                         const QDateTime& start,
                                         const QString& responseStatus,
                                         const QString& partstat = {}) {
      Event event = makeRemoteEvent(calendarId, id, 0);
      event.summary = QStringLiteral("Filtered needle ") + id;
      event.startUtc = start;
      event.endUtc = start.addSecs(3600);
      event.startDate = start.date();
      event.endDate = event.endUtc.date();
      QJsonObject attendee{
          {QStringLiteral("email"), QStringLiteral("user@example.com")}};
      if (!responseStatus.isEmpty()) {
        attendee.insert(QStringLiteral("responseStatus"), responseStatus);
      }
      if (!partstat.isEmpty()) {
        attendee.insert(QStringLiteral("partstat"), partstat);
      }
      event.attendees = QJsonArray{attendee};
      return db.applyRemoteEvent(event, &error);
    };
    QVERIFY2(saveMatch(calendar.id, QStringLiteral("search-out-of-range"),
                       QDateTime(QDate(2026, 9, 10), QTime(12, 0), QTimeZone::UTC),
                       QStringLiteral("accepted")),
             qPrintable(error));
    QVERIFY2(saveMatch(calendar.id, QStringLiteral("search-declined"),
                       QDateTime(QDate(2026, 9, 8), QTime(16, 0), QTimeZone::UTC),
                       QStringLiteral("declined")),
             qPrintable(error));
    QVERIFY2(saveMatch(calendar.id, QStringLiteral("search-newer-valid"),
                       QDateTime(QDate(2026, 9, 8), QTime(12, 0), QTimeZone::UTC),
                       QStringLiteral("accepted")),
             qPrintable(error));
    QVERIFY2(saveMatch(calendar.id, QStringLiteral("search-older-valid"),
                       QDateTime(QDate(2026, 9, 7), QTime(12, 0), QTimeZone::UTC), {},
                       QStringLiteral("ACCEPTED")),
             qPrintable(error));
    QVERIFY2(saveMatch(otherCalendar.id, QStringLiteral("search-other-account-match"),
                       QDateTime(QDate(2026, 9, 8), QTime(18, 0), QTimeZone::UTC),
                       QStringLiteral("accepted")),
             qPrintable(error));

    EventSearchQuery search;
    search.text = QStringLiteral("Filtered needle");
    search.calendarIds = {calendar.id, otherCalendar.id};
    search.accountId = account.id;
    search.startUtc = QDateTime(QDate(2026, 9, 1), QTime(0, 0), QTimeZone::UTC);
    search.endUtc = QDateTime(QDate(2026, 9, 9), QTime(0, 0), QTimeZone::UTC);
    search.invitationState = QStringLiteral("accepted");
    search.limit = 1;

    EventSearchPage first = db.searchEvents(search, &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(first.total, 2);
    QCOMPARE(first.events.size(), 1);
    QCOMPARE(first.events.front().id, QStringLiteral("search-newer-valid"));

    search.offset = 1;
    EventSearchPage second = db.searchEvents(search, &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(second.total, 2);
    QCOMPARE(second.events.size(), 1);
    QCOMPARE(second.events.front().id, QStringLiteral("search-older-valid"));

    // Guests and organizers filter by address or name, with or without text,
    // and LIKE wildcards in the filter are literal.
    Event withGuest = makeRemoteEvent(calendar.id, QStringLiteral("search-guest"), 0);
    withGuest.summary = QStringLiteral("Filtered needle planning");
    withGuest.attendees = QJsonArray{
        QJsonObject{{QStringLiteral("email"), QStringLiteral("sam_lee@example.com")},
                    {QStringLiteral("displayName"), QStringLiteral("Sam Lee")}}};
    withGuest.organizer =
        QJsonObject{{QStringLiteral("email"), QStringLiteral("boss@corp.example")}};
    QVERIFY2(db.applyRemoteEvent(withGuest, &error), qPrintable(error));
    const auto guestSearch = [&db, &error](const QString& text,
                                           const QString& attendee) {
      EventSearchQuery query;
      query.text = text;
      query.attendee = attendee;
      const EventSearchPage page = db.searchEvents(query, &error);
      QStringList ids;
      for (const Event& event : page.events) {
        ids.append(event.id);
      }
      return ids;
    };
    QCOMPARE(guestSearch({}, QStringLiteral("SAM LEE")),
             QStringList{QStringLiteral("search-guest")});
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(guestSearch({}, QStringLiteral("sam_")),
             QStringList{QStringLiteral("search-guest")});
    QVERIFY(guestSearch({}, QStringLiteral("sa_l")).isEmpty());
    QVERIFY(guestSearch({}, QStringLiteral("%")).isEmpty());
    QCOMPARE(guestSearch({}, QStringLiteral("boss@corp")),
             QStringList{QStringLiteral("search-guest")});
    QCOMPARE(guestSearch(QStringLiteral("Filtered needle"), QStringLiteral("sam")),
             QStringList{QStringLiteral("search-guest")});
    QVERIFY(guestSearch(QStringLiteral("unrelated"), QStringLiteral("sam")).isEmpty());
    QVERIFY(guestSearch({}, {}).isEmpty());
  }

  void sameAccountMoveIsAtomicDurableAndRecoverable() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("store.sqlite"));
    Database db;
    QString error;
    QVERIFY2(db.open(path, &error), qPrintable(error));

    Account account =
        makeAccount(QStringLiteral("move-account"), QStringLiteral("Move account"));
    QVERIFY2(db.upsertAccount(account, &error), qPrintable(error));
    Calendar sourceCalendar = makeCalendar(QStringLiteral("move-source"), account.id);
    Calendar targetCalendar = makeCalendar(QStringLiteral("move-target"), account.id);
    QVERIFY2(db.upsertCalendar(sourceCalendar, &error), qPrintable(error));
    QVERIFY2(db.upsertCalendar(targetCalendar, &error), qPrintable(error));

    Event source = makeRemoteEvent(sourceCalendar.id, QStringLiteral("move-event"), 0);
    source.rawFormat = QStringLiteral("google-json");
    source.rawPayload = QStringLiteral("{\"id\":\"remote-move-event\"}");
    QVERIFY2(db.applyRemoteEvent(source, &error), qPrintable(error));
    source = db.event(source.id, &error);
    const qint64 beforeMoveRevision = db.changeRevision();

    Event moved = source;
    moved.calendarId = targetCalendar.id;
    QVERIFY2(db.moveLocalEvent(&moved, &error, QStringLiteral("move-mutation"),
                               QStringLiteral("series"), QStringLiteral("none"),
                               source.localRevision),
             qPrintable(error));
    QVERIFY(db.changeRevision() > beforeMoveRevision);
    QCOMPARE(moved.id, source.id);
    QCOMPARE(moved.calendarId, targetCalendar.id);
    QCOMPARE(moved.remoteId, source.remoteId);
    QVERIFY(moved.dirty);
    QCOMPARE(moved.syncState, QStringLiteral("pending"));

    QList<OutboxItem> operations = db.outboxItems(20, &error);
    const auto moveIt = std::find_if(
        operations.cbegin(), operations.cend(), [](const OutboxItem& item) {
          return item.idempotencyKey == QStringLiteral("move-mutation");
        });
    QVERIFY(moveIt != operations.cend());
    QCOMPARE(moveIt->operation, OutboxOperation::Move);
    QCOMPARE(moveIt->accountId, account.id);
    QCOMPARE(moveIt->calendarId, targetCalendar.id);
    QCOMPARE(moveIt->expectedRevision, source.etag);
    QCOMPARE(moveIt->payload.value(QStringLiteral("_move"))
                 .toObject()
                 .value(QStringLiteral("sourceCalendarId"))
                 .toString(),
             sourceCalendar.id);
    QVERIFY(!toJson(*moveIt).contains(QStringLiteral("payload")));
    QVERIFY(!toJson(*moveIt).contains(QStringLiteral("expectedRevision")));

    // A provider pull that runs before outbox drain must not recreate the
    // source row while the optimistic move owns its remote identity.
    Event pulledSource = source;
    pulledSource.id.clear();
    QVERIFY2(db.applyRemoteEvent(pulledSource, &error), qPrintable(error));
    QVERIFY(db.eventsForCalendars({sourceCalendar.id}, &error).isEmpty());
    QCOMPARE(db.event(source.id, &error).calendarId, targetCalendar.id);

    QVERIFY2(
        db.updateOutboxState(moveIt->id, OutboxState::Sending, 1, {}, {}, {}, &error),
        qPrintable(error));
    db.close();
    QVERIFY2(db.open(path, &error), qPrintable(error));
    QVERIFY2(db.recoverExpiredOutbox(&error), qPrintable(error));
    const QList<OutboxItem> recovered = db.readyOutbox(20, &error);
    const auto recoveredMove =
        std::find_if(recovered.cbegin(), recovered.cend(), [](const OutboxItem& item) {
          return item.idempotencyKey == QStringLiteral("move-mutation");
        });
    QVERIFY(recoveredMove != recovered.cend());
    QCOMPARE(recoveredMove->state, OutboxState::Pending);
    QCOMPARE(recoveredMove->errorCode, QStringLiteral("recovered_after_restart"));

    // A definitive provider failure can be discarded without losing either
    // the event or its source provider identity.
    QVERIFY2(db.discardOutbox(recoveredMove->id, &error), qPrintable(error));
    Event restored = db.event(source.id, &error);
    QCOMPARE(restored.calendarId, sourceCalendar.id);
    QCOMPARE(restored.remoteId, source.remoteId);
    QCOMPARE(restored.rawPayload, source.rawPayload);
    QVERIFY(!restored.dirty);
    QCOMPARE(restored.syncState, QStringLiteral("clean"));

    Event acknowledgedMove = restored;
    acknowledgedMove.calendarId = targetCalendar.id;
    QVERIFY2(
        db.moveLocalEvent(&acknowledgedMove, &error,
                          QStringLiteral("move-mutation-ack"), QStringLiteral("series"),
                          QStringLiteral("none"), restored.localRevision),
        qPrintable(error));
    operations = db.outboxItems(20, &error);
    const auto ackIt = std::find_if(
        operations.cbegin(), operations.cend(), [](const OutboxItem& item) {
          return item.idempotencyKey == QStringLiteral("move-mutation-ack");
        });
    QVERIFY(ackIt != operations.cend());
    Event remoteAck = acknowledgedMove;
    remoteAck.etag = QStringLiteral("move-etag-v2");
    remoteAck.rawPayload = QStringLiteral("{\"id\":\"remote-move-event\"}");
    QVERIFY2(db.completeOutbox(ackIt->id, &remoteAck, &error), qPrintable(error));
    const Event acknowledged = db.event(source.id, &error);
    QCOMPARE(acknowledged.calendarId, targetCalendar.id);
    QCOMPARE(acknowledged.etag, QStringLiteral("move-etag-v2"));
    QVERIFY(!acknowledged.dirty);

    Calendar localTarget = makeCalendar(QStringLiteral("local-move-target"),
                                        QStringLiteral("local-account"));
    localTarget.remoteId.clear();
    localTarget.href.clear();
    QVERIFY2(db.upsertCalendar(localTarget, &error), qPrintable(error));
    Event local =
        makeLocalEvent(QStringLiteral("local-default"), QStringLiteral("local-move"));
    QVERIFY2(db.saveLocalEvent(&local, OutboxOperation::Create, &error),
             qPrintable(error));
    local.calendarId = localTarget.id;
    QVERIFY2(db.moveLocalEvent(&local, &error, QStringLiteral("local-move-id"),
                               QStringLiteral("series"), QStringLiteral("none"),
                               local.localRevision),
             qPrintable(error));
    QCOMPARE(db.event(local.id, &error).calendarId, localTarget.id);
    QVERIFY(!db.event(local.id, &error).dirty);
    const QList<OutboxItem> afterLocalMove = db.outboxItems(100, &error);
    QVERIFY(std::none_of(
        afterLocalMove.cbegin(), afterLocalMove.cend(), [](const OutboxItem& item) {
          return item.idempotencyKey == QStringLiteral("local-move-id");
        }));
  }

  void remoteSyncBatchIsAtomic() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    Database db;
    QString error;
    QVERIFY(db.open(directory.filePath(QStringLiteral("store.sqlite")), &error));
    Account account = makeAccount(QStringLiteral("acc-batch"), QStringLiteral("Batch"));
    QVERIFY(db.upsertAccount(account, &error));
    Calendar calendar = makeCalendar(QStringLiteral("cal-batch"), account.id);
    calendar.syncToken = QStringLiteral("old-token");
    QVERIFY(db.upsertCalendar(calendar, &error));
    Event retained = makeRemoteEvent(calendar.id, QStringLiteral("retained"), 0);
    Event pruned = makeRemoteEvent(calendar.id, QStringLiteral("pruned"), 2);
    QVERIFY(db.applyRemoteEvent(retained, &error));
    QVERIFY(db.applyRemoteEvent(pruned, &error));

    Calendar replacement = calendar;
    replacement.syncToken = QStringLiteral("new-token");
    Event staged = makeRemoteEvent(calendar.id, QStringLiteral("staged"), 4);
    Event invalid =
        makeRemoteEvent(QStringLiteral("other-calendar"), QStringLiteral("invalid"), 5);
    error.clear();
    QVERIFY(!db.applyRemoteSyncBatch(replacement, {staged, invalid}, {},
                                     {pruned.remoteId}, &error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(db.calendar(calendar.id).syncToken, QStringLiteral("old-token"));
    QVERIFY(db.eventByRemoteId(calendar.id, staged.remoteId).id.isEmpty());
    QVERIFY(!db.eventByRemoteId(calendar.id, pruned.remoteId).id.isEmpty());

    error.clear();
    QVERIFY2(
        db.applyRemoteSyncBatch(replacement, {staged}, {}, {pruned.remoteId}, &error),
        qPrintable(error));
    QCOMPARE(db.calendar(calendar.id).syncToken, QStringLiteral("new-token"));
    QVERIFY(!db.eventByRemoteId(calendar.id, staged.remoteId).id.isEmpty());
    QVERIFY(db.eventByRemoteId(calendar.id, pruned.remoteId).id.isEmpty());
  }

  void calDavTimeMetadataRefreshIsAtomicAndPreservesPendingEdits() {
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("time-refresh.sqlite"));
    Database db;
    QString error;
    QVERIFY2(db.open(path, &error), qPrintable(error));
    Account account =
        makeAccount(QStringLiteral("refresh-account"), QStringLiteral("CalDAV"));
    account.provider = ProviderKind::CalDav;
    QVERIFY(db.upsertAccount(account, &error));
    Calendar calendar = makeCalendar(QStringLiteral("refresh-calendar"), account.id);
    QVERIFY(db.upsertCalendar(calendar, &error));
    Event first = makeRemoteEvent(calendar.id, QStringLiteral("a-legacy"), 0);
    first.startTimeZone.clear();
    first.endTimeZone.clear();
    first.rawPayload = QStringLiteral("retained floating source");
    first.rawFormat = QStringLiteral("text/calendar");
    QVERIFY(db.applyRemoteEvent(first, &error));
    Event second = first;
    second.id = QStringLiteral("b-legacy");
    second.remoteId += QStringLiteral("-second");
    second.uid += QStringLiteral("-second");
    QVERIFY(db.applyRemoteEvent(second, &error));
    Event explicitZone = first;
    explicitZone.id = QStringLiteral("c-intentional-zone");
    explicitZone.remoteId += QStringLiteral("-zone");
    explicitZone.uid += QStringLiteral("-zone");
    explicitZone.startTimeZone = QStringLiteral("America/New_York");
    explicitZone.endTimeZone = explicitZone.startTimeZone;
    QVERIFY(db.applyRemoteEvent(explicitZone, &error));
    first = db.event(first.id);
    first.summary = QStringLiteral("Unsent local title");
    first.description = QStringLiteral("Preserve local notes");
    QVERIFY(db.saveLocalEvent(&first, OutboxOperation::Update, &error,
                              QStringLiteral("stable-refresh-mutation")));
    Event conflictingRemote = first;
    conflictingRemote.etag = QStringLiteral("changed-provider-revision");
    conflictingRemote.description = QStringLiteral("Concurrent provider notes");
    QVERIFY(db.recordProviderConflict(db.outboxItems().first().id, &conflictingRemote,
                                      &error));
    const OutboxItem queued = db.outboxItems().first();
    const Conflict beforeConflict = db.conflicts().first();
    const QJsonObject beforeEvent = toStorageJson(db.event(first.id));
    const QJsonObject beforeSecond = toStorageJson(db.event(second.id));
    const QJsonObject beforeZone = toStorageJson(db.event(explicitZone.id));
    const qint64 revision = db.changeRevision();
    const auto resolver = [](const Event&, TimeKind* kind, QString*) {
      *kind = TimeKind::Floating;
      return true;
    };
    const auto builder = [&resolver](const QByteArray& payload,
                                     caldav::CalDavTimeKindLookup* lookup,
                                     QString* message) {
      if (payload != QByteArrayLiteral("retained floating source")) {
        if (message != nullptr) {
          *message = QStringLiteral("unexpected retained payload: %1")
                         .arg(QString::fromUtf8(payload));
        }
        return false;
      }
      *lookup = resolver;
      return true;
    };
    int calls = 0;
    QVERIFY(!caldav::refreshCalDavTimeKinds(
        db, account.id,
        [&calls, &resolver](const QByteArray& payload,
                            caldav::CalDavTimeKindLookup* lookup, QString*) {
          if (payload != QByteArrayLiteral("retained floating source")) return false;
          *lookup = [&calls, &resolver](const Event& value, TimeKind* kind,
                                        QString* message) {
            if (++calls == 2) {
              *message = QStringLiteral("interrupted source lookup");
              return false;
            }
            return resolver(value, kind, message);
          };
          return true;
        },
        &error));
    QCOMPARE(db.changeRevision(), revision);
    QCOMPARE(toStorageJson(db.event(first.id)), beforeEvent);
    QCOMPARE(toStorageJson(db.event(second.id)), beforeSecond);
    QCOMPARE(db.outboxItems().first().payload, queued.payload);
    QCOMPARE(db.conflicts().first().localSnapshot, beforeConflict.localSnapshot);
    QCOMPARE(db.conflicts().first().remoteSnapshot, beforeConflict.remoteSnapshot);
    QCOMPARE(
        db.providerState(account.id, {}, QStringLiteral("caldav_time_kind_version"), 0)
            .toInt(),
        0);

    // Force the final checkpoint write to fail after event/outbox updates.
    const QString connection = QStringLiteral("time-refresh-injector");
    {
      QSqlDatabase inject =
          QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
      inject.setDatabaseName(path);
      QVERIFY(inject.open());
      QSqlQuery query(inject);
      QVERIFY(query.exec(QStringLiteral(
          "CREATE TRIGGER reject_refresh_checkpoint BEFORE INSERT ON provider_state "
          "WHEN new.key='caldav_time_kind_version' BEGIN SELECT "
          "RAISE(ABORT,'checkpoint unavailable'); END")));
      error.clear();
      QVERIFY(!caldav::refreshCalDavTimeKinds(db, account.id, builder, &error));
      QVERIFY(error.contains(QStringLiteral("checkpoint unavailable")));
      QCOMPARE(toStorageJson(db.event(first.id)), beforeEvent);
      QCOMPARE(db.outboxItems().first().payload, queued.payload);
      QCOMPARE(db.changeRevision(), revision);
      QVERIFY(query.exec(QStringLiteral("DROP TRIGGER reject_refresh_checkpoint")));
      inject.close();
    }
    QSqlDatabase::removeDatabase(connection);
    db.close();
    QVERIFY(db.open(path, &error));
    error.clear();
    QVERIFY2(caldav::refreshCalDavTimeKinds(db, account.id, builder, &error),
             qPrintable(error));
    QJsonObject expected = beforeEvent;
    expected.insert(QStringLiteral("timeKind"), QStringLiteral("floating"));
    QCOMPARE(toStorageJson(db.event(first.id)), expected);
    expected = beforeSecond;
    expected.insert(QStringLiteral("timeKind"), QStringLiteral("floating"));
    QCOMPARE(toStorageJson(db.event(second.id)), expected);
    QCOMPARE(toStorageJson(db.event(explicitZone.id)), beforeZone);
    const OutboxItem after = db.outboxItems().first();
    expected = queued.payload;
    expected.insert(QStringLiteral("timeKind"), QStringLiteral("floating"));
    QCOMPARE(after.payload, expected);
    QCOMPARE(toJson(after), toJson(queued));
    QCOMPARE(after.expectedRevision, queued.expectedRevision);
    QCOMPARE(after.createdAt, queued.createdAt);
    QCOMPARE(after.updatedAt, queued.updatedAt);
    const Conflict afterConflict = db.conflicts().first();
    expected = beforeConflict.localSnapshot;
    expected.insert(QStringLiteral("timeKind"), QStringLiteral("floating"));
    QCOMPARE(afterConflict.localSnapshot, expected);
    expected = beforeConflict.remoteSnapshot;
    expected.insert(QStringLiteral("timeKind"), QStringLiteral("floating"));
    QCOMPARE(afterConflict.remoteSnapshot, expected);
    QCOMPARE(afterConflict.id, beforeConflict.id);
    QCOMPARE(afterConflict.mutationId, beforeConflict.mutationId);
    QCOMPARE(afterConflict.createdAt, beforeConflict.createdAt);
    QCOMPARE(db.calendar(calendar.id).syncToken, calendar.syncToken);
    QCOMPARE(
        db.providerState(account.id, {}, QStringLiteral("caldav_time_kind_version"), 0)
            .toInt(),
        1);
    db.close();
    QVERIFY(db.open(path, &error));
    QVERIFY(caldav::refreshCalDavTimeKinds(
        db, account.id,
        [](const QByteArray&, caldav::CalDavTimeKindLookup*, QString*) {
          return false;
        },
        &error));
    QCOMPARE(db.event(first.id).timeKind, TimeKind::Floating);
  }

  void calDavTimeMetadataBuildsOneLookupPerRetainedResource() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    Database db;
    QString error;
    QVERIFY2(db.open(directory.filePath(QStringLiteral("time-refresh-cache.sqlite")),
                     &error),
             qPrintable(error));
    Account account =
        makeAccount(QStringLiteral("refresh-cache-account"), QStringLiteral("CalDAV"));
    account.provider = ProviderKind::CalDav;
    QVERIFY2(db.upsertAccount(account, &error), qPrintable(error));
    Calendar calendar =
        makeCalendar(QStringLiteral("refresh-cache-calendar"), account.id);
    QVERIFY2(db.upsertCalendar(calendar, &error), qPrintable(error));

    const QString firstResource = QStringLiteral("https://example.test/a.ics");
    const QString secondResource = QStringLiteral("https://example.test/b.ics");
    const QString firstPayload = QStringLiteral("retained resource a");
    const QString secondPayload = QStringLiteral("retained resource b");
    QList<Event> events;
    constexpr int kEventCount = 130;
    events.reserve(kEventCount);
    for (int index = 0; index < kEventCount; ++index) {
      Event event = makeRemoteEvent(calendar.id, QStringLiteral("cached-%1").arg(index),
                                    index % 8);
      const int resourceIndex = index / (kEventCount / 2);
      const int seriesIndex = index % (kEventCount / 2);
      const QString resource = resourceIndex == 0 ? firstResource : secondResource;
      event.uid = QStringLiteral("cached-series-%1").arg(resourceIndex);
      event.remoteId = resource;
      if (seriesIndex > 0) {
        event.recurrenceId = QDate(2031, 1, 1)
                                 .addDays(seriesIndex)
                                 .toString(QStringLiteral("yyyyMMdd'T'090000'Z'"));
        event.remoteId += QLatin1Char('#') + event.recurrenceId;
      }
      event.startTimeZone.clear();
      event.endTimeZone.clear();
      events.append(event);
    }
    const QList<ProviderResource> resources = {
        {calendar.id, firstResource, QStringLiteral("etag-a"),
         QStringLiteral("text/calendar"), firstPayload},
        {calendar.id, secondResource, QStringLiteral("etag-b"),
         QStringLiteral("text/calendar"), secondPayload},
    };
    QVERIFY2(db.applyRemoteSyncBatch(calendar, events, {}, {}, &error, resources),
             qPrintable(error));

    int builderCalls = 0;
    int lookupCalls = 0;
    QSet<QByteArray> observedPayloads;
    const caldav::CalDavTimeKindLookupBuilder builder =
        [&builderCalls, &lookupCalls, &observedPayloads](
            const QByteArray& payload, caldav::CalDavTimeKindLookup* lookup, QString*) {
          ++builderCalls;
          observedPayloads.insert(payload);
          *lookup = [&lookupCalls](const Event&, TimeKind* kind, QString*) {
            ++lookupCalls;
            *kind = TimeKind::Floating;
            return true;
          };
          return true;
        };
    QVERIFY2(caldav::refreshCalDavTimeKinds(db, account.id, builder, &error),
             qPrintable(error));
    QCOMPARE(builderCalls, 2);
    QCOMPARE(lookupCalls, kEventCount);
    QCOMPARE(observedPayloads,
             QSet<QByteArray>({firstPayload.toUtf8(), secondPayload.toUtf8()}));
    for (const Event& event : std::as_const(events)) {
      QCOMPARE(db.event(event.id).timeKind, TimeKind::Floating);
    }

    QVERIFY(caldav::refreshCalDavTimeKinds(db, account.id, builder, &error));
    QCOMPARE(builderCalls, 2);
    QCOMPARE(lookupCalls, kEventCount);
  }

  void providerResourcesAreNormalizedAndHydrated() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("resources.sqlite"));
    Database db;
    QString error;
    QVERIFY2(db.open(path, &error), qPrintable(error));

    Account caldavAccount =
        makeAccount(QStringLiteral("resource-account"), QStringLiteral("CalDAV"));
    caldavAccount.provider = ProviderKind::CalDav;
    QVERIFY2(db.upsertAccount(caldavAccount, &error), qPrintable(error));
    Calendar calendar =
        makeCalendar(QStringLiteral("resource-calendar"), caldavAccount.id);
    QVERIFY2(db.upsertCalendar(calendar, &error), qPrintable(error));

    const QString resourceId =
        QStringLiteral("https://calendar.example.test/dav/team/series.ics");
    const QString payload = QStringLiteral(
        "BEGIN:VCALENDAR\r\nVERSION:2.0\r\nBEGIN:VEVENT\r\n"
        "UID:resource-series\r\nEND:VEVENT\r\nEND:VCALENDAR\r\n");
    Event master = makeRemoteEvent(calendar.id, QStringLiteral("resource-master"), 0);
    master.uid = QStringLiteral("resource-series");
    master.remoteId = resourceId;
    Event exception = master;
    exception.id = QStringLiteral("resource-exception");
    exception.remoteId = resourceId + QStringLiteral("#20260202T080000Z");
    exception.recurrenceId = QStringLiteral("20260202T080000Z");
    exception.startUtc = master.startUtc.addDays(1);
    exception.endUtc = master.endUtc.addDays(1);
    const QString unrelatedResourceId =
        QStringLiteral("https://calendar.example.test/dav/team/unrelated.ics");
    const QString unrelatedPayload = QStringLiteral(
        "BEGIN:VCALENDAR\r\nVERSION:2.0\r\nBEGIN:VEVENT\r\n"
        "UID:unrelated-series\r\nEND:VEVENT\r\nEND:VCALENDAR\r\n");
    Event unrelated =
        makeRemoteEvent(calendar.id, QStringLiteral("unrelated-event"), 3);
    unrelated.uid = QStringLiteral("unrelated-series");
    unrelated.remoteId = unrelatedResourceId;
    const QList<ProviderResource> resources = {
        {calendar.id, resourceId, QStringLiteral("etag-v1"),
         QStringLiteral("text/calendar"), payload},
        {calendar.id, unrelatedResourceId, QStringLiteral("etag-unrelated"),
         QStringLiteral("text/calendar"), unrelatedPayload}};
    QVERIFY2(db.applyRemoteSyncBatch(calendar, {master, exception, unrelated}, {}, {},
                                     &error, resources),
             qPrintable(error));
    QCOMPARE(db.event(master.id, &error).rawPayload, payload);
    QCOMPARE(db.event(exception.id, &error).rawPayload, payload);
    const QList<Event> series = db.eventsByUid(calendar.id, master.uid, &error);
    QCOMPARE(series.size(), 2);
    QVERIFY(std::all_of(series.cbegin(), series.cend(), [&payload](const Event& event) {
      return event.rawPayload == payload;
    }));

    Account googleAccount =
        makeAccount(QStringLiteral("json-account"), QStringLiteral("Google"));
    QVERIFY2(db.upsertAccount(googleAccount, &error), qPrintable(error));
    Calendar googleCalendar =
        makeCalendar(QStringLiteral("json-calendar"), googleAccount.id);
    QVERIFY2(db.upsertCalendar(googleCalendar, &error), qPrintable(error));
    Event googleEvent =
        makeRemoteEvent(googleCalendar.id, QStringLiteral("google-payload"), 0);
    googleEvent.rawPayload = QStringLiteral("{\"id\":\"google-payload\"}");
    googleEvent.rawFormat = QStringLiteral("google-json");
    QVERIFY2(db.applyRemoteSyncBatch(googleCalendar, {googleEvent}, {}, {}, &error),
             qPrintable(error));
    db.close();

    const QString connection =
        QStringLiteral("resource-storage-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    {
      QSqlDatabase verify =
          QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
      verify.setDatabaseName(path);
      QVERIFY(verify.open());
      QSqlQuery query(verify);
      QVERIFY(query.exec(QStringLiteral(
          "SELECT COUNT(*),COALESCE(SUM(length(raw_payload)),0) FROM events "
          "WHERE calendar_id='resource-calendar'")));
      QVERIFY(query.next());
      QCOMPARE(query.value(0).toInt(), 3);
      QCOMPARE(query.value(1).toInt(), 0);
      QVERIFY(
          query.exec(QStringLiteral("SELECT COUNT(*) FROM provider_resources "
                                    "WHERE calendar_id='resource-calendar'")));
      QVERIFY(query.next());
      QCOMPARE(query.value(0).toInt(), 2);
      QVERIFY(query.exec(
          QStringLiteral("SELECT raw_payload FROM provider_resources "
                         "WHERE calendar_id='resource-calendar' AND canonical_key="
                         "'https://calendar.example.test/dav/team/series.ics'")));
      QVERIFY(query.next());
      QCOMPARE(query.value(0).toString(), payload);
      QVERIFY(query.exec(
          QStringLiteral("SELECT raw_payload FROM events WHERE id='google-payload'")));
      QVERIFY(query.next());
      QCOMPARE(query.value(0).toString(), googleEvent.rawPayload);
      verify.close();
    }
    QSqlDatabase::removeDatabase(connection);

    Database reopened;
    QVERIFY2(reopened.open(path, &error), qPrintable(error));
    QCOMPARE(reopened.event(master.id, &error).rawPayload, payload);
    QCOMPARE(reopened.event(exception.id, &error).rawPayload, payload);
    const QList<Event> reopenedSeries =
        reopened.eventsByUid(calendar.id, master.uid, &error);
    QCOMPARE(reopenedSeries.size(), 2);
    QVERIFY(std::all_of(
        reopenedSeries.cbegin(), reopenedSeries.cend(),
        [&payload](const Event& event) { return event.rawPayload == payload; }));
  }

  void conflictedExceptionRetainsBaseWhileCleanSiblingAdvances() {
    QTemporaryDir directory;
    const QString path =
        directory.filePath(QStringLiteral("conflict-resources.sqlite"));
    Database db;
    QString error;
    QVERIFY2(db.open(path, &error), qPrintable(error));
    Account account = makeAccount(QStringLiteral("account"), QStringLiteral("CalDAV"));
    account.provider = ProviderKind::CalDav;
    QVERIFY(db.upsertAccount(account, &error));
    Calendar calendar = makeCalendar(QStringLiteral("calendar"), account.id);
    QVERIFY(db.upsertCalendar(calendar, &error));
    Event master = makeRemoteEvent(calendar.id, QStringLiteral("master"), 0);
    master.remoteId = QStringLiteral("https://example.test/calendar/series.ics");
    master.etag = QStringLiteral("e1");
    Event exception = master;
    exception.id = QStringLiteral("exception");
    exception.recurrenceId = QStringLiteral("20260202T080000Z");
    exception.remoteId += QStringLiteral("#20260202T080000Z");
    ProviderResource resource{calendar.id, master.remoteId, QStringLiteral("e1"),
                              QStringLiteral("text/calendar"),
                              QStringLiteral("old-base")};
    QVERIFY2(db.applyRemoteSyncBatch(calendar, {master, exception}, {}, {}, &error,
                                     {resource}),
             qPrintable(error));
    Event dirty = db.event(exception.id, &error);
    dirty.summary = QStringLiteral("Local edit");
    QVERIFY2(db.saveLocalEvent(&dirty, OutboxOperation::Update, &error),
             qPrintable(error));
    master.etag = QStringLiteral("e2");
    master.summary = QStringLiteral("Remote master changed");
    exception.etag = QStringLiteral("e2");
    resource.remoteRevision = QStringLiteral("e2");
    resource.rawPayload = QStringLiteral("new-base");
    QVERIFY2(db.applyRemoteSyncBatch(calendar, {master, exception}, {}, {}, &error,
                                     {resource}),
             qPrintable(error));
    QCOMPARE(db.event(master.id).rawPayload, QStringLiteral("new-base"));
    QCOMPARE(db.event(master.id).etag, QStringLiteral("e2"));
    QCOMPARE(db.event(exception.id).rawPayload, QStringLiteral("old-base"));
    QCOMPARE(db.event(exception.id).etag, QStringLiteral("e1"));
    QVERIFY(db.event(exception.id).dirty);
    db.close();
    QVERIFY2(db.open(path, &error), qPrintable(error));
    QCOMPARE(db.event(master.id).rawPayload, QStringLiteral("new-base"));
    QCOMPARE(db.event(exception.id).rawPayload, QStringLiteral("old-base"));
  }

  void schema2NormalizesLegacyCalDavPayloads() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("legacy-resources.sqlite"));
    Database db;
    QString error;
    QVERIFY2(db.open(path, &error), qPrintable(error));
    Account account = makeAccount(QStringLiteral("legacy-resource-account"),
                                  QStringLiteral("CalDAV"));
    account.provider = ProviderKind::CalDav;
    QVERIFY2(db.upsertAccount(account, &error), qPrintable(error));
    Calendar calendar =
        makeCalendar(QStringLiteral("legacy-resource-calendar"), account.id);
    QVERIFY2(db.upsertCalendar(calendar, &error), qPrintable(error));
    const QString resourceId = QStringLiteral("https://example.test/dav/legacy.ics");
    const QString payload = QStringLiteral("legacy-vcalendar-payload");
    Event master = makeRemoteEvent(calendar.id, QStringLiteral("legacy-master"), 0);
    master.uid = QStringLiteral("legacy-series");
    master.remoteId = resourceId;
    master.rawPayload = payload;
    master.rawFormat = QStringLiteral("text/calendar");
    Event exception = master;
    exception.id = QStringLiteral("legacy-exception");
    exception.remoteId = resourceId + QStringLiteral("#20260202T080000Z");
    exception.recurrenceId = QStringLiteral("20260202T080000Z");
    QVERIFY2(db.applyRemoteEvent(master, &error), qPrintable(error));
    QVERIFY2(db.applyRemoteEvent(exception, &error), qPrintable(error));
    db.close();

    const QString connection =
        QStringLiteral("legacy-resource-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    {
      QSqlDatabase legacy =
          QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connection);
      legacy.setDatabaseName(path);
      QVERIFY(legacy.open());
      QSqlQuery query(legacy);
      QVERIFY(query.exec(QStringLiteral("DROP TABLE provider_resources")));
      legacy.close();
    }
    QSqlDatabase::removeDatabase(connection);

    Database migrated;
    QVERIFY2(migrated.open(path, &error), qPrintable(error));
    QCOMPARE(migrated.event(master.id, &error).rawPayload, payload);
    QCOMPARE(migrated.event(exception.id, &error).rawPayload, payload);
    migrated.close();

    const QString verifyConnection =
        QStringLiteral("legacy-resource-verify-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    {
      QSqlDatabase verify =
          QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), verifyConnection);
      verify.setDatabaseName(path);
      QVERIFY(verify.open());
      QSqlQuery query(verify);
      QVERIFY(query.exec(
          QStringLiteral("SELECT COALESCE(SUM(length(raw_payload)),0) FROM events "
                         "WHERE calendar_id='legacy-resource-calendar'")));
      QVERIFY(query.next());
      QCOMPARE(query.value(0).toInt(), 0);
      QVERIFY(query.exec(
          QStringLiteral("SELECT COUNT(*),raw_payload FROM provider_resources "
                         "WHERE calendar_id='legacy-resource-calendar'")));
      QVERIFY(query.next());
      QCOMPARE(query.value(0).toInt(), 1);
      QCOMPARE(query.value(1).toString(), payload);
      verify.close();
    }
    QSqlDatabase::removeDatabase(verifyConnection);
  }

  void recurrenceMaterializationRejectsTruncatedReplacements() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    Database db;
    QString error;
    QVERIFY2(db.open(directory.filePath(QStringLiteral("recurrence.sqlite")), &error),
             qPrintable(error));
    Account account =
        makeAccount(QStringLiteral("recurrence-account"), QStringLiteral("Recurrence"));
    QVERIFY2(db.upsertAccount(account, &error), qPrintable(error));
    Calendar calendar = makeCalendar(QStringLiteral("recurrence-calendar"), account.id);
    QVERIFY2(db.upsertCalendar(calendar, &error), qPrintable(error));

    Event baseline = makeRemoteEvent(calendar.id, QStringLiteral("bounded-series"), 0);
    baseline.startUtc = QDateTime::currentDateTimeUtc().addSecs(-1);
    baseline.endUtc = baseline.startUtc.addSecs(1);
    baseline.startDate = baseline.startUtc.date();
    baseline.endDate = baseline.endUtc.date();
    baseline.recurrenceRule = QStringLiteral("FREQ=DAILY;COUNT=2");
    baseline.reminders = QJsonArray{10};
    QVERIFY2(db.applyRemoteSyncBatch(calendar, {baseline}, {}, {}, &error),
             qPrintable(error));

    Event excessiveInstances = baseline;
    excessiveInstances.recurrenceRule = QStringLiteral("FREQ=SECONDLY;COUNT=12000");
    excessiveInstances.reminders = {};
    error.clear();
    QVERIFY(!db.applyRemoteSyncBatch(calendar, {excessiveInstances}, {}, {}, &error));
    QVERIFY(error.contains(QStringLiteral("instance expansion")));
    QCOMPARE(db.event(baseline.id).recurrenceRule, baseline.recurrenceRule);

    Event excessiveReminders = baseline;
    excessiveReminders.recurrenceRule = QStringLiteral("FREQ=SECONDLY;COUNT=5000");
    error.clear();
    QVERIFY(!db.applyRemoteSyncBatch(calendar, {excessiveReminders}, {}, {}, &error));
    QVERIFY(error.contains(QStringLiteral("Reminder expansion")));
    QCOMPARE(db.event(baseline.id).recurrenceRule, baseline.recurrenceRule);
  }

  void scopedAcknowledgementAndCanonicalRangeAreAtomic() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("range-ack.sqlite"));
    Database db;
    QString error;
    QVERIFY2(db.open(path, &error), qPrintable(error));

    Account account =
        makeAccount(QStringLiteral("acc-range-ack"), QStringLiteral("Range ack"));
    account.provider = ProviderKind::CalDav;
    QVERIFY2(db.upsertAccount(account, &error), qPrintable(error));
    Calendar calendar = makeCalendar(QStringLiteral("cal-range-ack"), account.id);
    calendar.capabilities.insert(QStringLiteral("thisAndFuture"), true);
    calendar.capabilities.insert(QStringLiteral("thisAndFutureProven"), true);
    QVERIFY2(db.upsertCalendar(calendar, &error), qPrintable(error));

    Event master = makeRemoteEvent(calendar.id, QStringLiteral("range-ack-master"), 0);
    master.uid = QStringLiteral("range-ack-series");
    master.recurrenceRule = QStringLiteral("FREQ=DAILY;COUNT=5");
    master.rawPayload = QStringLiteral("original-resource");
    master.rawFormat = QStringLiteral("text/calendar");
    QVERIFY2(db.applyRemoteEvent(master, &error), qPrintable(error));

    Event future = master;
    future.id = QStringLiteral("range-ack-exception");
    future.remoteId = master.remoteId + QStringLiteral("#20260203T080000Z");
    future.recurrenceRule.clear();
    future.recurrenceId = QStringLiteral("20260203T080000Z");
    future.summary = QStringLiteral("Changed from here");
    future.startUtc = QDateTime(QDate(2026, 2, 3), QTime(10, 0), QTimeZone::UTC);
    future.endUtc = future.startUtc.addSecs(3600);
    future.createdAt = {};
    future.localRevision = 0;
    QVERIFY2(db.saveLocalEvent(&future, OutboxOperation::Update, &error,
                               QStringLiteral("range-ack-mutation"),
                               QStringLiteral("future"), QStringLiteral("none"), 0),
             qPrintable(error));
    const QList<OutboxItem> ready = db.readyOutbox(10, &error);
    QCOMPARE(ready.size(), 1);
    QVERIFY2(db.updateOutboxState(ready.first().id, OutboxState::Sending, 1, {}, {}, {},
                                  &error),
             qPrintable(error));

    Event canonicalMaster = master;
    canonicalMaster.etag = QStringLiteral("range-etag-v2");
    canonicalMaster.rawPayload = QStringLiteral("canonical-range-resource");
    Event canonicalRange = future;
    canonicalRange.recurrenceId =
        QStringLiteral("RANGE=THISANDFUTURE:20260203T080000Z");
    canonicalRange.remoteId =
        master.remoteId + QLatin1Char('#') + canonicalRange.recurrenceId;
    canonicalRange.etag = canonicalMaster.etag;
    canonicalRange.rawPayload = canonicalMaster.rawPayload;
    canonicalRange.rawFormat = QStringLiteral("text/calendar");
    canonicalRange.dirty = false;
    canonicalRange.syncState = QStringLiteral("clean");
    const QList<ProviderResource> canonicalResources = {
        {calendar.id, master.remoteId, canonicalMaster.etag,
         QStringLiteral("text/calendar"), canonicalMaster.rawPayload}};

    // This invalid staged sibling represents a failure at the old crash
    // boundary: completion has run inside the transaction, but canonical
    // resource staging cannot finish. Both pieces must roll back together.
    Event invalid = canonicalMaster;
    invalid.calendarId = QStringLiteral("wrong-calendar");
    error.clear();
    QVERIFY(!db.completeOutboxWithRemoteSyncBatch(
        ready.first().id, &canonicalRange, calendar,
        {canonicalMaster, canonicalRange, invalid}, {}, {}, &error,
        canonicalResources));
    QVERIFY(!error.isEmpty());
    const auto pendingAfterFailure = db.outboxItems(10, &error);
    QCOMPARE(pendingAfterFailure.size(), 1);
    QCOMPARE(pendingAfterFailure.first().state, OutboxState::Sending);
    QCOMPARE(db.event(future.id, &error).recurrenceId,
             QStringLiteral("20260203T080000Z"));

    error.clear();
    QVERIFY2(db.completeOutboxWithRemoteSyncBatch(
                 ready.first().id, &canonicalRange, calendar,
                 {canonicalMaster, canonicalRange}, {}, {}, &error, canonicalResources),
             qPrintable(error));

    Event futureRemoval = db.event(future.id, &error);
    futureRemoval.deleted = true;
    QVERIFY2(db.saveLocalEvent(&futureRemoval, OutboxOperation::Remove, &error,
                               QStringLiteral("range-remove-mutation"),
                               QStringLiteral("future"), QStringLiteral("none"),
                               futureRemoval.localRevision),
             qPrintable(error));
    const QList<OutboxItem> removalOperations = db.outboxItems(10, &error);
    const auto removalIt = std::find_if(
        removalOperations.cbegin(), removalOperations.cend(),
        [](const OutboxItem& item) {
          return item.idempotencyKey == QStringLiteral("range-remove-mutation");
        });
    QVERIFY(removalIt != removalOperations.cend());
    QVERIFY2(db.updateOutboxState(removalIt->id, OutboxState::Sending, 1, {}, {}, {},
                                  &error),
             qPrintable(error));
    Event canonicalCancellation = canonicalRange;
    canonicalCancellation.status = QStringLiteral("cancelled");
    canonicalCancellation.deleted = false;
    canonicalCancellation.rawPayload = QStringLiteral("canonical-range-cancellation");
    const QList<ProviderResource> cancellationResources = {
        {calendar.id, master.remoteId, canonicalCancellation.etag,
         QStringLiteral("text/calendar"), canonicalCancellation.rawPayload}};
    QVERIFY2(
        db.completeOutboxWithRemoteSyncBatch(removalIt->id, nullptr, calendar,
                                             {canonicalMaster, canonicalCancellation},
                                             {}, {}, &error, cancellationResources),
        qPrintable(error));
    db.close();

    Database reopened;
    QVERIFY2(reopened.open(path, &error), qPrintable(error));
    const Event persisted = reopened.event(future.id, &error);
    QCOMPARE(persisted.recurrenceId,
             QStringLiteral("RANGE=THISANDFUTURE:20260203T080000Z"));
    QCOMPARE(persisted.rawPayload, QStringLiteral("canonical-range-cancellation"));
    QCOMPARE(persisted.status, QStringLiteral("cancelled"));
    QVERIFY(!persisted.dirty);
    const QList<OutboxItem> completed = reopened.outboxItems(10, &error);
    QCOMPARE(completed.size(), 2);
    QVERIFY(std::all_of(
        completed.cbegin(), completed.cend(),
        [](const OutboxItem& item) { return item.state == OutboxState::Done; }));
    QVERIFY(reopened.calendar(calendar.id, &error)
                .capabilities.value(QStringLiteral("thisAndFutureProven"))
                .toBool());
  }

  void syncCoverageMergesPersistsAndRollsBackWithRangeBatch() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("coverage.sqlite"));
    Database db;
    QString error;
    QVERIFY2(db.open(path, &error), qPrintable(error));
    Account account =
        makeAccount(QStringLiteral("coverage-account"), QStringLiteral("Coverage"));
    QVERIFY2(db.upsertAccount(account, &error), qPrintable(error));
    Calendar calendar = makeCalendar(QStringLiteral("coverage-calendar"), account.id);
    QVERIFY2(db.upsertCalendar(calendar, &error), qPrintable(error));

    const QDateTime firstStart(QDate(2020, 1, 1), QTime(0, 0), QTimeZone::UTC);
    const QDateTime boundary(QDate(2021, 1, 1), QTime(0, 0), QTimeZone::UTC);
    const QDateTime secondEnd(QDate(2022, 1, 1), QTime(0, 0), QTimeZone::UTC);
    QVERIFY2(db.recordSyncCoverage(calendar.id, firstStart, boundary, &error),
             qPrintable(error));
    QVERIFY2(db.recordSyncCoverage(calendar.id, boundary, secondEnd, &error),
             qPrintable(error));
    const QList<SyncCoverage> merged = db.syncCoverage(calendar.id, &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(merged.size(), 1);
    QCOMPARE(merged.first().startUtc, firstStart);
    QCOMPARE(merged.first().endUtc, secondEnd);
    QVERIFY(db.isSyncRangeCovered(calendar.id, firstStart.addDays(1),
                                  secondEnd.addDays(-1), &error));

    Event previous = makeRemoteEvent(calendar.id, QStringLiteral("coverage-old"), 0);
    QVERIFY2(db.applyRemoteEvent(previous, &error), qPrintable(error));
    Event replacement =
        makeRemoteEvent(calendar.id, QStringLiteral("coverage-replacement"), 1);
    Event invalid = replacement;
    invalid.calendarId = QStringLiteral("wrong-calendar");
    const QDateTime failedStart(QDate(2010, 1, 1), QTime(0, 0), QTimeZone::UTC);
    const QDateTime failedEnd(QDate(2011, 1, 1), QTime(0, 0), QTimeZone::UTC);
    error.clear();
    QVERIFY(!db.applyRemoteRangeSyncBatch(calendar, {replacement, invalid}, {},
                                          {previous.remoteId}, failedStart, failedEnd,
                                          &error, true));
    QVERIFY(!error.isEmpty());
    error.clear();
    QVERIFY(!db.isSyncRangeCovered(calendar.id, failedStart, failedEnd, &error));
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QVERIFY(db.isSyncRangeCovered(calendar.id, firstStart, secondEnd, &error));
    QVERIFY(!db.eventByRemoteId(calendar.id, previous.remoteId).id.isEmpty());
    QVERIFY(db.eventByRemoteId(calendar.id, replacement.remoteId).id.isEmpty());

    error.clear();
    QVERIFY2(
        db.applyRemoteRangeSyncBatch(calendar, {replacement}, {}, {previous.remoteId},
                                     failedStart, failedEnd, &error),
        qPrintable(error));
    QVERIFY(db.isSyncRangeCovered(calendar.id, failedStart, failedEnd, &error));
    QVERIFY(db.eventByRemoteId(calendar.id, previous.remoteId).id.isEmpty());
    QVERIFY(!db.eventByRemoteId(calendar.id, replacement.remoteId).id.isEmpty());

    const QDateTime resetStart(QDate(2025, 1, 1), QTime(0, 0), QTimeZone::UTC);
    const QDateTime resetEnd(QDate(2031, 1, 1), QTime(0, 0), QTimeZone::UTC);
    error.clear();
    QVERIFY2(db.applyRemoteRangeSyncBatch(calendar, {}, {}, {}, resetStart, resetEnd,
                                          &error, true),
             qPrintable(error));
    QVERIFY(db.isSyncRangeCovered(calendar.id, resetStart, resetEnd, &error));
    QVERIFY(!db.isSyncRangeCovered(calendar.id, firstStart, secondEnd, &error));
    QVERIFY(!db.isSyncRangeCovered(calendar.id, failedStart, failedEnd, &error));

    db.close();
    Database reopened;
    QVERIFY2(reopened.open(path, &error), qPrintable(error));
    QVERIFY(reopened.isSyncRangeCovered(calendar.id, resetStart, resetEnd, &error));
    QVERIFY(!reopened.isSyncRangeCovered(calendar.id, firstStart, secondEnd, &error));
  }

  void icsFeedReplacementIsAtomic() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString databasePath = directory.filePath(QStringLiteral("store.sqlite"));
    Database db;
    QString error;
    QVERIFY2(db.open(databasePath, &error), qPrintable(error));

    Account account =
        makeAccount(QStringLiteral("acc-ics-batch"), QStringLiteral("ICS batch"));
    account.provider = ProviderKind::Ics;
    QVERIFY2(db.upsertAccount(account, &error), qPrintable(error));
    Calendar calendar = makeCalendar(QStringLiteral("cal-ics-batch"), account.id);
    calendar.readOnly = true;
    calendar.etag = QStringLiteral("old-calendar-etag");
    QVERIFY2(db.upsertCalendar(calendar, &error), qPrintable(error));

    IcsSubscription subscription;
    subscription.accountId = account.id;
    subscription.url = QStringLiteral("https://calendar.example.test/feed.ics");
    subscription.etag = QStringLiteral("old-feed-etag");
    subscription.lastModified = QStringLiteral("Wed, 26 Aug 2026 12:00:00 GMT");
    subscription.lastSuccessAt =
        QDateTime(QDate(2026, 8, 26), QTime(12, 0), QTimeZone::utc());
    subscription.lastErrorCode = QStringLiteral("old_error");
    subscription.lastErrorMessage = QStringLiteral("Previous refresh failed");
    QVERIFY2(db.upsertIcsSubscription(subscription, &error), qPrintable(error));

    Event retained = makeRemoteEvent(calendar.id, QStringLiteral("ics-retained"), 0);
    retained.summary = QStringLiteral("Cached retained event");
    Event stale = makeRemoteEvent(calendar.id, QStringLiteral("ics-stale"), 2);
    QVERIFY2(db.applyRemoteEvent(retained, &error), qPrintable(error));
    QVERIFY2(db.applyRemoteEvent(stale, &error), qPrintable(error));
    const qint64 previousRevision = db.changeRevision();

    const auto executeExternally = [&databasePath](const QString& statement) {
      const QString connectionName =
          QStringLiteral("ics-batch-trigger-%1")
              .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
      bool succeeded = false;
      {
        QSqlDatabase connection =
            QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName);
        connection.setDatabaseName(databasePath);
        if (connection.open()) {
          QSqlQuery query(connection);
          succeeded = query.exec(statement);
          connection.close();
        }
      }
      QSqlDatabase::removeDatabase(connectionName);
      return succeeded;
    };
    QVERIFY(executeExternally(QStringLiteral(R"SQL(
      CREATE TRIGGER fail_ics_feed_status
      BEFORE UPDATE OF etag,last_modified,last_success_at ON ics_subscriptions
      WHEN NEW.account_id='acc-ics-batch'
      BEGIN
        SELECT RAISE(ABORT, 'injected ICS metadata failure');
      END
    )SQL")));

    Calendar replacement = calendar;
    replacement.etag = QStringLiteral("new-calendar-etag");
    replacement.lastSyncAt =
        QDateTime(QDate(2026, 8, 29), QTime(13, 0), QTimeZone::utc());
    Event updated = retained;
    updated.id.clear();
    updated.summary = QStringLiteral("Replacement retained event");
    updated.etag = QStringLiteral("new-feed-etag");
    Event added = makeRemoteEvent(calendar.id, QStringLiteral("ics-added"), 4);
    added.id.clear();

    error.clear();
    QVERIFY(!db.applyIcsFeedReplacement(replacement, {updated, added}, {stale.remoteId},
                                        QStringLiteral("new-feed-etag"),
                                        QStringLiteral("Sat, 29 Aug 2026 13:00:00 GMT"),
                                        replacement.lastSyncAt, &error));
    QVERIFY(error.contains(QStringLiteral("injected ICS metadata failure")));

    // The failure occurs after the event/calendar batch has run. The outer
    // savepoint must still restore every prior row and the global revision.
    QCOMPARE(db.changeRevision(), previousRevision);
    const Calendar rolledBackCalendar = db.calendar(calendar.id, &error);
    QCOMPARE(rolledBackCalendar.etag, calendar.etag);
    QCOMPARE(rolledBackCalendar.lastSyncAt, calendar.lastSyncAt);
    const IcsSubscription rolledBackSubscription =
        db.icsSubscription(account.id, &error);
    QCOMPARE(rolledBackSubscription.etag, subscription.etag);
    QCOMPARE(rolledBackSubscription.lastModified, subscription.lastModified);
    QCOMPARE(rolledBackSubscription.lastSuccessAt, subscription.lastSuccessAt);
    QCOMPARE(rolledBackSubscription.lastErrorCode, subscription.lastErrorCode);
    QCOMPARE(db.eventByRemoteId(calendar.id, retained.remoteId, &error).summary,
             retained.summary);
    QVERIFY(!db.eventByRemoteId(calendar.id, stale.remoteId, &error).id.isEmpty());
    QVERIFY(db.eventByRemoteId(calendar.id, added.remoteId, &error).id.isEmpty());

    QVERIFY(executeExternally(QStringLiteral("DROP TRIGGER fail_ics_feed_status")));
    error.clear();
    QVERIFY2(db.applyIcsFeedReplacement(replacement, {updated, added}, {stale.remoteId},
                                        QStringLiteral("new-feed-etag"),
                                        QStringLiteral("Sat, 29 Aug 2026 13:00:00 GMT"),
                                        replacement.lastSyncAt, &error),
             qPrintable(error));

    const Calendar committedCalendar = db.calendar(calendar.id, &error);
    QCOMPARE(committedCalendar.etag, replacement.etag);
    QCOMPARE(committedCalendar.lastSyncAt, replacement.lastSyncAt);
    const IcsSubscription committedSubscription =
        db.icsSubscription(account.id, &error);
    QCOMPARE(committedSubscription.etag, QStringLiteral("new-feed-etag"));
    QCOMPARE(committedSubscription.lastModified,
             QStringLiteral("Sat, 29 Aug 2026 13:00:00 GMT"));
    QCOMPARE(committedSubscription.lastSuccessAt, replacement.lastSyncAt);
    QVERIFY(committedSubscription.lastErrorCode.isEmpty());
    QVERIFY(committedSubscription.lastErrorMessage.isEmpty());
    QCOMPARE(db.eventByRemoteId(calendar.id, retained.remoteId, &error).summary,
             updated.summary);
    QVERIFY(db.eventByRemoteId(calendar.id, stale.remoteId, &error).id.isEmpty());
    QVERIFY(!db.eventByRemoteId(calendar.id, added.remoteId, &error).id.isEmpty());
    QVERIFY(db.changeRevision() > previousRevision);
  }

  void finishedUntilSeriesStayOutsideRange() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    Database db;
    QString error;
    QVERIFY2(db.open(directory.filePath(QStringLiteral("store.sqlite")), &error),
             qPrintable(error));
    Event master = makeRemoteEvent(QStringLiteral("local-default"),
                                   QStringLiteral("old-until"), 0);
    master.recurrenceRule = QStringLiteral("RRULE:FREQ=DAILY;UNTIL=20260203T080000Z");
    QVERIFY2(db.applyRemoteEvent(master, &error), qPrintable(error));
    QSqlQuery stored(calendarConnection());
    QVERIFY(stored.exec(
        QStringLiteral("SELECT series_until_utc FROM events WHERE id='old-until'")));
    QVERIFY(stored.next());
    QVERIFY(!stored.value(0).isNull());
    QVERIFY(stored.value(0).toString() < QStringLiteral("2026-02-07"));

    const QDateTime after(QDate(2026, 2, 8), QTime(0, 0), QTimeZone::UTC);
    QVERIFY(db.eventsBetween(after, after.addDays(1)).isEmpty());
    const QDateTime last(QDate(2026, 2, 3), QTime(8, 30), QTimeZone::UTC);
    const QList<Event> overlap = db.eventsBetween(last, last.addSecs(1));
    QCOMPARE(overlap.size(), 1);
    QCOMPARE(overlap.first().id, master.id);
  }

  void countSeriesOverlapAndCacheInvalidation() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    Database db;
    QString error;
    QVERIFY2(db.open(directory.filePath(QStringLiteral("store.sqlite")), &error),
             qPrintable(error));
    Event master = makeRemoteEvent(QStringLiteral("local-default"),
                                   QStringLiteral("count-series"), 0);
    master.endUtc = master.startUtc.addSecs(4 * 3600);
    master.recurrenceRule = QStringLiteral("FREQ=DAILY;COUNT=3");
    QVERIFY2(db.applyRemoteEvent(master, &error), qPrintable(error));
    const QDateTime last(QDate(2026, 2, 3), QTime(11, 59), QTimeZone::UTC);
    QCOMPARE(db.eventsBetween(last, last.addSecs(60)).size(), 1);
    const QDateTime boundary(QDate(2026, 2, 3), QTime(12, 0), QTimeZone::UTC);
    QVERIFY(db.eventsBetween(boundary, boundary.addSecs(1)).isEmpty());
    const QDateTime newDay(QDate(2026, 2, 4), QTime(8, 0), QTimeZone::UTC);
    QVERIFY(db.eventsBetween(newDay, newDay.addSecs(3600)).isEmpty());

    master.recurrenceRule = QStringLiteral("FREQ=DAILY;COUNT=4");
    QVERIFY2(db.applyRemoteEvent(master, &error), qPrintable(error));
    QCOMPARE(db.eventsBetween(newDay, newDay.addSecs(3600)).size(), 1);

    Event cancelled = master;
    cancelled.id = QStringLiteral("count-cancellation");
    cancelled.remoteId = QStringLiteral("remote-count-cancellation");
    cancelled.recurrenceRule.clear();
    cancelled.recurrenceId = QStringLiteral("20260204T080000Z");
    cancelled.startUtc = newDay;
    cancelled.endUtc = newDay.addSecs(4 * 3600);
    cancelled.status = QStringLiteral("cancelled");
    cancelled.deleted = true;
    QVERIFY2(db.applyRemoteEvent(cancelled, &error), qPrintable(error));
    QVERIFY(db.eventsBetween(newDay, newDay.addSecs(3600)).isEmpty());
  }

  void zeroDurationCountSeriesAtFinalBoundary() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    Database db;
    QString error;
    QVERIFY2(db.open(directory.filePath(QStringLiteral("store.sqlite")), &error),
             qPrintable(error));

    Event timed = makeRemoteEvent(QStringLiteral("local-default"),
                                  QStringLiteral("instant-series"), 0);
    timed.endUtc = timed.startUtc;
    timed.recurrenceRule = QStringLiteral("FREQ=DAILY;COUNT=3");
    QVERIFY2(db.applyRemoteEvent(timed, &error), qPrintable(error));
    const QDateTime last = timed.startUtc.addDays(2);
    const QList<Event> atLast = db.eventsBetween(last, last.addSecs(1), {}, &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(atLast.size(), 1);
    QCOMPARE(atLast.first().uid, timed.uid);
    QVERIFY(db.eventsBetween(last.addSecs(1), last.addSecs(2)).isEmpty());

    Event floating = timed;
    floating.id = QStringLiteral("floating-instant-series");
    floating.remoteId = QStringLiteral("remote-floating-instant-series");
    floating.uid = floating.id;
    floating.timeKind = TimeKind::Floating;
    QVERIFY2(db.applyRemoteEvent(floating, &error), qPrintable(error));
    const QList<Event> floatingAtLast =
        db.eventsBetween(last, last.addSecs(1), {}, &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(floatingAtLast.size(), 2);
    QVERIFY(std::any_of(
        floatingAtLast.cbegin(), floatingAtLast.cend(),
        [&floating](const Event& event) { return event.uid == floating.uid; }));

    Event allDay = makeRemoteEvent(QStringLiteral("local-default"),
                                   QStringLiteral("all-day-final-date"), 0);
    allDay.allDay = true;
    allDay.timeKind = TimeKind::AllDay;
    allDay.startUtc = {};
    allDay.endUtc = {};
    allDay.startDate = QDate(2026, 2, 1);
    allDay.endDate = QDate(2026, 2, 2);
    allDay.recurrenceRule = QStringLiteral("FREQ=DAILY;COUNT=3");
    QVERIFY2(db.applyRemoteEvent(allDay, &error), qPrintable(error));
    const QDateTime finalDate(QDate(2026, 2, 3), QTime(0, 0), QTimeZone::UTC);
    const QList<Event> onFinalDate =
        db.eventsBetween(finalDate, finalDate.addDays(1), {}, &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QVERIFY(
        std::any_of(onFinalDate.cbegin(), onFinalDate.cend(),
                    [&allDay](const Event& event) { return event.uid == allDay.uid; }));
    QVERIFY(db.eventsBetween(finalDate.addDays(1), finalDate.addDays(2)).isEmpty());
  }

  void mixedSeriesAndExceptionsMatchUnboundedExpansion() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    Database db;
    QString error;
    QVERIFY2(db.open(directory.filePath(QStringLiteral("store.sqlite")), &error),
             qPrintable(error));
    const auto at = [](int day, int hour = 8) {
      return QDateTime(QDate(2026, 8, day), QTime(hour, 0), QTimeZone::UTC);
    };
    Event finished =
        makeRemoteEvent(QStringLiteral("local-default"), QStringLiteral("finished"), 0);
    finished.startUtc = at(1);
    finished.endUtc = at(1, 9);
    finished.recurrenceRule = QStringLiteral("FREQ=DAILY;COUNT=3");
    QVERIFY2(db.applyRemoteEvent(finished, &error), qPrintable(error));

    Event moved = finished;
    moved.id = QStringLiteral("moved-into-range");
    moved.remoteId = QStringLiteral("remote-moved-into-range");
    moved.recurrenceRule.clear();
    moved.recurrenceId = QStringLiteral("20260802T080000Z");
    moved.startUtc = at(10);
    moved.endUtc = at(10, 9);
    QVERIFY2(db.applyRemoteEvent(moved, &error), qPrintable(error));
    Event range = finished;
    range.id = QStringLiteral("shifted-range");
    range.remoteId = QStringLiteral("remote-shifted-range");
    range.recurrenceRule.clear();
    range.recurrenceId = QStringLiteral("RANGE=THISANDFUTURE:20260803T080000Z");
    range.startUtc = at(10);
    range.endUtc = at(10, 9);
    QVERIFY2(db.applyRemoteEvent(range, &error), qPrintable(error));

    Event infinite =
        makeRemoteEvent(QStringLiteral("local-default"), QStringLiteral("infinite"), 0);
    infinite.startUtc = at(1);
    infinite.endUtc = at(1, 9);
    infinite.recurrenceRule = QStringLiteral("FREQ=DAILY");
    QVERIFY2(db.applyRemoteEvent(infinite, &error), qPrintable(error));
    Event cancelled = infinite;
    cancelled.id = QStringLiteral("cancelled-slot");
    cancelled.remoteId = QStringLiteral("remote-cancelled-slot");
    cancelled.recurrenceRule.clear();
    cancelled.recurrenceId = QStringLiteral("20260811T080000Z");
    cancelled.startUtc = at(11);
    cancelled.endUtc = at(11, 9);
    cancelled.deleted = true;
    cancelled.status = QStringLiteral("cancelled");
    QVERIFY2(db.applyRemoteEvent(cancelled, &error), qPrintable(error));

    Event allDay = makeRemoteEvent(QStringLiteral("local-default"),
                                   QStringLiteral("all-day-series"), 0);
    allDay.allDay = true;
    allDay.timeKind = TimeKind::AllDay;
    allDay.startUtc = {};
    allDay.endUtc = {};
    allDay.startDate = QDate(2026, 8, 9);
    allDay.endDate = QDate(2026, 8, 11);
    allDay.recurrenceRule = QStringLiteral("FREQ=DAILY;COUNT=2");
    QVERIFY2(db.applyRemoteEvent(allDay, &error), qPrintable(error));

    QList<Event> unbounded;
    for (const QString& uid : {finished.uid, infinite.uid, allDay.uid}) {
      unbounded.append(db.eventsByUid(QStringLiteral("local-default"), uid, &error));
    }
    const QList<QPair<QDateTime, QDateTime>> windows{
        {at(10, 0), at(12, 0)},
        {at(3, 8), at(3, 9)},
        {at(15, 0), at(16, 0)},
    };
    for (const auto& [start, end] : windows) {
      const auto reference = RecurrenceExpander::expand(unbounded, start, end);
      QVERIFY(!reference.truncated);
      const QList<Event> actual = db.eventsBetween(start, end);
      QCOMPARE(actual.size(), reference.occurrences.size());
      for (qsizetype index = 0; index < actual.size(); ++index) {
        QCOMPARE(actual.at(index).id, reference.occurrences.at(index).id);
        QCOMPARE(actual.at(index).startUtc, reference.occurrences.at(index).startUtc);
        QCOMPARE(actual.at(index).startDate, reference.occurrences.at(index).startDate);
        QCOMPARE(actual.at(index).recurrenceId,
                 reference.occurrences.at(index).recurrenceId);
      }
    }
    const auto movedWindow = db.eventsBetween(at(10, 0), at(11, 0));
    QVERIFY(std::any_of(movedWindow.cbegin(), movedWindow.cend(),
                        [&moved](const Event& event) { return event.id == moved.id; }));
    QVERIFY(
        std::none_of(movedWindow.cbegin(), movedWindow.cend(),
                     [&range](const Event& event) { return event.id == range.id; }));
    QSqlQuery bound(calendarConnection());
    QVERIFY(bound.exec(QStringLiteral(
        "SELECT series_until_utc,series_until_date FROM events WHERE id='infinite'")));
    QVERIFY(bound.next());
    QVERIFY(bound.value(0).isNull());
    QVERIFY(bound.value(1).isNull());
  }

  void localSeriesEditsRefreshFiniteBounds() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    Database db;
    QString error;
    QVERIFY2(db.open(directory.filePath(QStringLiteral("store.sqlite")), &error),
             qPrintable(error));
    Event master = makeLocalEvent(QStringLiteral("local-default"),
                                  QStringLiteral("edited-series"));
    master.recurrenceRule = QStringLiteral("FREQ=DAILY;COUNT=2");
    QVERIFY2(db.saveLocalEvent(&master, OutboxOperation::Create, &error),
             qPrintable(error));
    const QDateTime oldSlot(QDate(2026, 3, 2), QTime(10, 0), QTimeZone::UTC);
    QCOMPARE(db.eventsBetween(oldSlot, oldSlot.addSecs(3600)).size(), 1);

    master.startUtc = master.startUtc.addDays(7);
    master.endUtc = master.endUtc.addDays(7);
    master.recurrenceRule = QStringLiteral("FREQ=DAILY;COUNT=3");
    QVERIFY2(db.saveLocalEvent(&master, OutboxOperation::Update, &error),
             qPrintable(error));
    QVERIFY(db.eventsBetween(oldSlot, oldSlot.addSecs(3600)).isEmpty());
    const QDateTime last(QDate(2026, 3, 10), QTime(11, 0), QTimeZone::UTC);
    QCOMPARE(db.eventsBetween(last, last.addSecs(1)).size(), 1);
    QSqlQuery bounds(calendarConnection());
    bounds.prepare(QStringLiteral("SELECT series_until_utc FROM events WHERE id=?"));
    bounds.addBindValue(master.id);
    QVERIFY(bounds.exec());
    QVERIFY(bounds.next());
    QCOMPARE(bounds.value(0).toString(), QStringLiteral("2026-03-10T12:00:00.000Z"));
  }

  void floatingSeriesUseDateBoundsAcrossLocalDays() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    Database db;
    QString error;
    QVERIFY2(db.open(directory.filePath(QStringLiteral("store.sqlite")), &error),
             qPrintable(error));
    Event floating = makeRemoteEvent(QStringLiteral("local-default"),
                                     QStringLiteral("floating-date-bound"), 0);
    const QDateTime first(QDate(2026, 3, 7), QTime(9, 0), QTimeZone::LocalTime);
    floating.startUtc = first.toUTC();
    floating.endUtc = first.addSecs(3600).toUTC();
    floating.startDate = floating.startUtc.date();
    floating.endDate = floating.endUtc.date();
    floating.startTimeZone.clear();
    floating.endTimeZone.clear();
    floating.timeKind = TimeKind::Floating;
    floating.recurrenceRule = QStringLiteral("FREQ=DAILY;COUNT=2");
    QVERIFY2(db.applyRemoteEvent(floating, &error), qPrintable(error));
    QSqlQuery bounds(calendarConnection());
    QVERIFY(bounds.exec(
        QStringLiteral("SELECT series_until_utc,series_until_date FROM events "
                       "WHERE id='floating-date-bound'")));
    QVERIFY(bounds.next());
    QVERIFY(bounds.value(0).isNull());
    QVERIFY(!bounds.value(1).isNull());
    const QDateTime second(QDate(2026, 3, 8), QTime(9, 30), QTimeZone::LocalTime);
    QCOMPARE(db.eventsBetween(second.toUTC(), second.toUTC().addSecs(1)).size(), 1);
    const QDateTime later(QDate(2026, 3, 13), QTime(9, 0), QTimeZone::LocalTime);
    QVERIFY(db.eventsBetween(later.toUTC(), later.toUTC().addSecs(1)).isEmpty());
  }

  void schemaTwoUpgradeBackfillsRecurringBounds() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("schema-two.sqlite"));
    QString error;
    Database db;
    QVERIFY2(db.open(path, &error), qPrintable(error));
    Event count = makeRemoteEvent(QStringLiteral("local-default"),
                                  QStringLiteral("upgrade-count"), 0);
    count.recurrenceRule = QStringLiteral("FREQ=DAILY;COUNT=3");
    QVERIFY2(db.applyRemoteEvent(count, &error), qPrintable(error));
    Event moved = count;
    moved.id = QStringLiteral("upgrade-exception");
    moved.remoteId = QStringLiteral("remote-upgrade-exception");
    moved.recurrenceRule.clear();
    moved.recurrenceId = QStringLiteral("20260202T080000Z");
    moved.startUtc = moved.startUtc.addDays(4);
    moved.endUtc = moved.endUtc.addDays(4);
    QVERIFY2(db.applyRemoteEvent(moved, &error), qPrintable(error));
    Event until = makeRemoteEvent(QStringLiteral("local-default"),
                                  QStringLiteral("upgrade-until"), 0);
    until.recurrenceRule = QStringLiteral("FREQ=DAILY;UNTIL=20260202T080000Z");
    QVERIFY2(db.applyRemoteEvent(until, &error), qPrintable(error));
    Event allDay = makeRemoteEvent(QStringLiteral("local-default"),
                                   QStringLiteral("upgrade-date"), 0);
    allDay.allDay = true;
    allDay.timeKind = TimeKind::AllDay;
    allDay.startUtc = {};
    allDay.endUtc = {};
    allDay.startDate = QDate(2026, 2, 1);
    allDay.endDate = QDate(2026, 2, 2);
    allDay.recurrenceRule = QStringLiteral("FREQ=DAILY;COUNT=2");
    QVERIFY2(db.applyRemoteEvent(allDay, &error), qPrintable(error));
    db.close();

    // A schema-2 artifact has neither the storage columns nor their indexes.
    const QString connectionName =
        QStringLiteral("downgrade-%1")
            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    {
      QSqlDatabase raw =
          QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName);
      raw.setDatabaseName(path);
      QVERIFY(raw.open());
      {
        QSqlQuery sql(raw);
        for (const QString& name :
             {QStringLiteral("events_series_utc_bound_index"),
              QStringLiteral("events_series_date_bound_index"),
              QStringLiteral("events_series_floating_bound_index"),
              QStringLiteral("events_exception_utc_index"),
              QStringLiteral("events_exception_date_index")}) {
          QVERIFY2(sql.exec(QStringLiteral("DROP INDEX %1").arg(name)),
                   qPrintable(sql.lastError().text()));
        }
        for (const QString& name :
             {QStringLiteral("series_until_utc"), QStringLiteral("series_until_date"),
              QStringLiteral("original_start_utc"),
              QStringLiteral("original_start_date")}) {
          QVERIFY2(
              sql.exec(QStringLiteral("ALTER TABLE events DROP COLUMN %1").arg(name)),
              qPrintable(sql.lastError().text()));
        }
        QVERIFY(sql.exec(QStringLiteral("PRAGMA user_version = 2")));
      }
      raw.close();
    }
    QSqlDatabase::removeDatabase(connectionName);

    Database upgraded;
    QVERIFY2(upgraded.open(path, &error), qPrintable(error));
    QCOMPARE(upgraded.schemaVersion(), kDatabaseSchemaVersion);
    QHash<QString, QPair<QVariant, QVariant>> values;
    {
      QSqlQuery bounds(calendarConnection());
      QVERIFY(bounds.exec(
          QStringLiteral("SELECT id,series_until_utc,series_until_date FROM events "
                         "WHERE id LIKE 'upgrade-%' ORDER BY id")));
      while (bounds.next()) {
        values.insert(bounds.value(0).toString(), {bounds.value(1), bounds.value(2)});
      }
    }
    QCOMPARE(values.size(), 4);
    QCOMPARE(values.value(count.id).first.toString(),
             QStringLiteral("2026-02-03T09:00:00.000Z"));
    QVERIFY(!values.value(until.id).first.isNull());
    QCOMPARE(values.value(allDay.id).second.toString(), QStringLiteral("2026-02-03"));
    QVERIFY(values.value(allDay.id).first.isNull());
    {
      QSqlQuery original(calendarConnection());
      QVERIFY(original.exec(QStringLiteral(
          "SELECT original_start_utc FROM events WHERE id='upgrade-exception'")));
      QVERIFY(original.next());
      QCOMPARE(original.value(0).toString(),
               QStringLiteral("2026-02-02T08:00:00.000Z"));
    }
    const QDateTime last(QDate(2026, 2, 3), QTime(8, 30), QTimeZone::UTC);
    const auto occurrences = upgraded.eventsBetween(last, last.addSecs(1));
    QVERIFY(std::any_of(occurrences.cbegin(), occurrences.cend(),
                        [&count](const Event& event) { return event.id == count.id; }));
    upgraded.close();
    QVERIFY2(upgraded.open(path, &error), qPrintable(error));
    QCOMPARE(upgraded.schemaVersion(), kDatabaseSchemaVersion);
    QCOMPARE(upgraded.eventsBetween(last, last.addSecs(1)).size(), occurrences.size());
  }

  void timedAllDayAndRangeInstancesPersist() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    Database db;
    QString error;
    QVERIFY(db.open(directory.filePath(QStringLiteral("store.sqlite")), &error));

    Event timed = makeLocalEvent(QStringLiteral("local-default"), QString());
    timed.summary = QStringLiteral("Timed instance");
    QVERIFY2(db.saveLocalEvent(&timed, OutboxOperation::Create, &error),
             qPrintable(error));
    Event allDay = makeLocalEvent(QStringLiteral("local-default"), QString());
    allDay.summary = QStringLiteral("All-day instance");
    allDay.allDay = true;
    allDay.startUtc = {};
    allDay.endUtc = {};
    allDay.startDate = QDate(2026, 3, 2);
    allDay.endDate = QDate(2026, 3, 3);
    QVERIFY2(db.saveLocalEvent(&allDay, OutboxOperation::Create, &error),
             qPrintable(error));

    Event master = makeRemoteEvent(QStringLiteral("local-default"),
                                   QStringLiteral("range-master"), 0);
    master.remoteId.clear();
    master.uid = QStringLiteral("range-series");
    master.startUtc = QDateTime(QDate(2026, 3, 3), QTime(9, 0), QTimeZone::UTC);
    master.endUtc = master.startUtc.addSecs(3600);
    master.recurrenceRule = QStringLiteral("FREQ=DAILY;COUNT=4");
    QVERIFY(db.applyRemoteEvent(master, &error));
    Event range = master;
    range.id.clear();
    range.recurrenceRule.clear();
    range.recurrenceId = QStringLiteral("RANGE=THISANDFUTURE:20260304T090000Z");
    range.startUtc = QDateTime(QDate(2026, 3, 4), QTime(11, 0), QTimeZone::UTC);
    range.endUtc = range.startUtc.addSecs(5400);
    QVERIFY(db.applyRemoteEvent(range, &error));

    const QList<Event> events =
        db.eventsBetween(QDateTime(QDate(2026, 3, 1), QTime(0, 0), QTimeZone::UTC),
                         QDateTime(QDate(2026, 3, 8), QTime(0, 0), QTimeZone::UTC),
                         {QStringLiteral("local-default")}, &error);
    QVERIFY(std::any_of(events.cbegin(), events.cend(), [](const Event& event) {
      return event.summary == QStringLiteral("Timed instance");
    }));
    QVERIFY(std::any_of(events.cbegin(), events.cend(), [](const Event& event) {
      return event.summary == QStringLiteral("All-day instance");
    }));
    QList<Event> ranged;
    for (const Event& event : events) {
      if (event.uid == QStringLiteral("range-series")) {
        ranged.append(event);
      }
    }
    QCOMPARE(ranged.size(), 4);
    QCOMPARE(ranged.at(0).startUtc.time(), QTime(9, 0));
    QCOMPARE(ranged.at(1).startUtc.time(), QTime(11, 0));
    QCOMPARE(ranged.at(2).startUtc.time(), QTime(11, 0));
    QCOMPARE(ranged.at(3).startUtc.time(), QTime(11, 0));
    QCOMPARE(ranged.at(3).startUtc.secsTo(ranged.at(3).endUtc), 5400);
  }

  void taskListsSubtasksMoveRecurrenceSearchAndReminders() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString dbPath = directory.filePath(QStringLiteral("tasks-v22.sqlite"));
    Database db;
    QString error;
    QVERIFY2(db.open(dbPath, &error), qPrintable(error));

    // Built-in local-tasks cannot be removed.
    QVERIFY(!db.removeLocalTaskList(QString::fromLatin1(kLocalTaskListId), &error));

    // Local task list CRUD.
    TaskList work;
    work.name = QStringLiteral("Work");
    work.color = QStringLiteral("#7aa2f7");
    QVERIFY2(db.upsertLocalTaskList(&work, &error), qPrintable(error));
    QVERIFY(!work.id.isEmpty());
    work.name = QStringLiteral("Work Updated");
    QVERIFY2(db.upsertLocalTaskList(&work, &error), qPrintable(error));
    QCOMPARE(db.taskList(work.id).name, QStringLiteral("Work Updated"));

    // Remote list edits/removals via local helpers are rejected.
    Account remote = makeAccount("remote-tasks-acc", "Remote");
    QVERIFY2(db.upsertAccount(remote, &error), qPrintable(error));
    TaskList remoteList;
    remoteList.id = QStringLiteral("remote-list-1");
    remoteList.accountId = remote.id;
    remoteList.remoteId = QStringLiteral("r1");
    remoteList.name = QStringLiteral("Remote List");
    remoteList.capabilities = {{QStringLiteral("createTask"), true}};
    QVERIFY2(db.upsertTaskList(remoteList, &error), qPrintable(error));
    TaskList badLocal = remoteList;
    badLocal.name = QStringLiteral("Hack");
    QVERIFY(!db.upsertLocalTaskList(&badLocal, &error));
    QVERIFY(!db.removeLocalTaskList(remoteList.id, &error));

    // Subtask parent validation and cycle rejection.
    Task parent;
    parent.listId = QString::fromLatin1(kLocalTaskListId);
    parent.title = QStringLiteral("Plan trip 100%_done");
    parent.notes = QStringLiteral("Book hotel");
    parent.dueDate = QDate(2027, 7, 1);
    QVERIFY2(db.saveLocalTask(&parent, -1, &error), qPrintable(error));
    Task child;
    child.listId = parent.listId;
    child.parentId = parent.id;
    child.title = QStringLiteral("Pack bags");
    QVERIFY2(db.saveLocalTask(&child, -1, &error), qPrintable(error));
    // Self-parent and cycle must fail.
    Task selfLoop = parent;
    selfLoop.parentId = parent.id;
    QVERIFY(!db.saveLocalTask(&selfLoop, -1, &error));
    Task cycle = parent;
    cycle.parentId = child.id;
    QVERIFY(!db.saveLocalTask(&cycle, -1, &error));
    // Cross-list parent must fail.
    Task wrongList;
    wrongList.listId = work.id;
    wrongList.parentId = parent.id;
    wrongList.title = QStringLiteral("Invalid child");
    QVERIFY(!db.saveLocalTask(&wrongList, -1, &error));

    // Search escapes SQL LIKE wildcards.
    TaskQuery searchQuery;
    searchQuery.searchText = QStringLiteral("100%_");
    const QList<Task> found = db.tasks(searchQuery, &error);
    QCOMPARE(found.size(), 1);
    QCOMPARE(found.first().id, parent.id);

    // Local-to-local move preserves id and detaches children.
    Task movedLocal;
    QVERIFY2(db.moveLocalTask(parent.id, work.id, -1, &movedLocal, &error),
             qPrintable(error));
    QCOMPARE(movedLocal.id, parent.id);
    QCOMPARE(movedLocal.listId, work.id);
    QVERIFY(db.task(child.id).parentId.isEmpty());

    // Moving involving a remote list creates at destination then removes source.
    Task movedRemote;
    QVERIFY2(db.moveLocalTask(parent.id, remoteList.id, -1, &movedRemote, &error),
             qPrintable(error));
    QVERIFY(movedRemote.id != parent.id);
    QCOMPARE(movedRemote.listId, remoteList.id);
    QVERIFY(db.task(parent.id).id.isEmpty());

    // Recurring task spawn respects COUNT=2 and terminates at COUNT=1.
    Task recur;
    recur.listId = work.id;
    recur.title = QStringLiteral("Weekly sync");
    recur.dueDate = QDate(2027, 7, 5);
    recur.recurrenceRule = QStringLiteral("FREQ=WEEKLY;COUNT=2");
    QVERIFY2(db.saveLocalTask(&recur, -1, &error), qPrintable(error));
    recur.completed = true;
    Task spawned;
    QVERIFY2(db.saveLocalTask(&recur, -1, &error, &spawned), qPrintable(error));
    QVERIFY(!spawned.id.isEmpty());
    QCOMPARE(spawned.dueDate, QDate(2027, 7, 12));
    QCOMPARE(spawned.recurrenceRule, QStringLiteral("FREQ=WEEKLY;COUNT=1"));
    spawned.completed = true;
    Task shouldBeEmpty;
    QVERIFY2(db.saveLocalTask(&spawned, -1, &error, &shouldBeEmpty), qPrintable(error));
    QVERIFY(shouldBeEmpty.id.isEmpty());

    // Task reminders CRUD, rebuildAllTaskReminderJobs,
    // claim/recover/finish/snooze/dismiss.
    Task dueTask;
    dueTask.listId = work.id;
    dueTask.title = QStringLiteral("Submit report");
    dueTask.dueDate = QDate(2027, 7, 10);
    QVERIFY2(db.saveLocalTask(&dueTask, -1, &error), qPrintable(error));
    QVERIFY2(db.setSetting(QStringLiteral("taskReminderHour"), 14, &error),
             qPrintable(error));
    QVERIFY2(db.rebuildAllTaskReminderJobs(&error), qPrintable(error));
    QList<TaskReminderJob> jobs = db.taskReminders(10, &error);
    const auto it = std::find_if(
        jobs.cbegin(), jobs.cend(),
        [&dueTask](const TaskReminderJob& j) { return j.taskId == dueTask.id; });
    QVERIFY(it != jobs.cend());
    const qint64 jobId = it->id;
    const QDateTime fireAt = it->fireAt;
    QCOMPARE(fireAt.toLocalTime().time().hour(), 14);
    bool claimed = false;
    QVERIFY2(db.claimTaskReminderDelivery(jobId, QStringLiteral("tok-1"), fireAt,
                                          fireAt.addSecs(30), &claimed, &error),
             qPrintable(error));
    QVERIFY(claimed);
    QVERIFY2(db.recoverExpiredTaskReminderDeliveries(fireAt.addSecs(60), &error),
             qPrintable(error));
    auto refreshed = db.taskReminders(10);
    auto foundJob =
        std::find_if(refreshed.cbegin(), refreshed.cend(),
                     [jobId](const TaskReminderJob& j) { return j.id == jobId; });
    QVERIFY(foundJob != refreshed.cend());
    QCOMPARE(foundJob->state, QStringLiteral("pending"));
    QVERIFY2(db.snoozeTaskReminder(jobId, 20, fireAt, &error), qPrintable(error));
    refreshed = db.taskReminders(10);
    foundJob =
        std::find_if(refreshed.cbegin(), refreshed.cend(),
                     [jobId](const TaskReminderJob& j) { return j.id == jobId; });
    QVERIFY(foundJob != refreshed.cend());
    QCOMPARE(foundJob->state, QStringLiteral("snoozed"));
    QVERIFY2(db.claimTaskReminderDelivery(jobId, QStringLiteral("tok-2"),
                                          fireAt.addSecs(1200), fireAt.addSecs(1260),
                                          &claimed, &error),
             qPrintable(error));
    QVERIFY(claimed);
    QVERIFY2(db.finishTaskReminderDelivery(jobId, QStringLiteral("tok-2"),
                                           fireAt.addSecs(1205), &error),
             qPrintable(error));
    refreshed = db.taskReminders(10);
    QVERIFY(std::none_of(refreshed.cbegin(), refreshed.cend(),
                         [jobId](const TaskReminderJob& j) { return j.id == jobId; }));

    // Delete custom local task list succeeds.
    QVERIFY2(db.removeLocalTaskList(work.id, &error), qPrintable(error));
    QVERIFY(db.taskList(work.id).id.isEmpty());
  }

  void idempotentTaskSchemaUpgradeOnSchema4Database() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("legacy-v4.sqlite"));
    {
      Database initial;
      QString error;
      QVERIFY2(initial.open(path, &error), qPrintable(error));
      initial.close();
    }
    const QString connName = QStringLiteral("strip-v4-conn");
    {
      QSqlDatabase raw = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connName);
      raw.setDatabaseName(path);
      QVERIFY(raw.open());
      QSqlQuery q(raw);
      QVERIFY(q.exec(QStringLiteral("DROP TABLE task_reminder_jobs")));
      QVERIFY(q.exec(QStringLiteral("DROP TABLE tasks")));
      QVERIFY(q.exec(QStringLiteral(
          "CREATE TABLE tasks ("
          "id TEXT PRIMARY KEY, list_id TEXT NOT NULL, remote_id TEXT NOT NULL DEFAULT "
          "'',"
          "uid TEXT NOT NULL DEFAULT '', etag TEXT NOT NULL DEFAULT '',"
          "title TEXT NOT NULL, notes TEXT NOT NULL DEFAULT '',"
          "due_date TEXT NOT NULL DEFAULT '', due_utc TEXT NOT NULL DEFAULT '',"
          "completed INTEGER NOT NULL DEFAULT 0, completed_at TEXT NOT NULL DEFAULT '',"
          "priority INTEGER NOT NULL DEFAULT 0, parent_id TEXT NOT NULL DEFAULT '',"
          "position TEXT NOT NULL DEFAULT '', raw_payload TEXT NOT NULL DEFAULT '',"
          "raw_format TEXT NOT NULL DEFAULT '', dirty INTEGER NOT NULL DEFAULT 0,"
          "deleted INTEGER NOT NULL DEFAULT 0, pending_operation TEXT NOT NULL DEFAULT "
          "'',"
          "local_revision INTEGER NOT NULL DEFAULT 1, created_at TEXT NOT NULL,"
          "updated_at TEXT NOT NULL)")));
      QVERIFY(q.exec(QStringLiteral("PRAGMA user_version = 4")));
      raw.close();
    }
    QSqlDatabase::removeDatabase(connName);

    Database upgraded;
    QString error;
    QVERIFY2(upgraded.open(path, &error), qPrintable(error));
    QCOMPARE(upgraded.schemaVersion(), kDatabaseSchemaVersion);
    Task task;
    task.listId = QString::fromLatin1(kLocalTaskListId);
    task.title = QStringLiteral("After upgrade");
    task.dueDate = QDate(2027, 8, 1);
    task.recurrenceRule = QStringLiteral("FREQ=DAILY");
    QVERIFY2(upgraded.saveLocalTask(&task, -1, &error), qPrintable(error));
    QCOMPARE(upgraded.task(task.id).recurrenceRule, QStringLiteral("FREQ=DAILY"));
    QCOMPARE(upgraded.taskReminders(10).size(), 1);
  }
};

QTEST_MAIN(DatabaseTest)
#include "test_database.moc"
