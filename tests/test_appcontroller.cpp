#include <QFileInfo>
#include <QJSEngine>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalServer>
#include <QLocalSocket>
#include <QProcess>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QTextStream>
#include <QTimeZone>
#include <QTranslator>
#include <QtTest/QtTest>
#include <atomic>
#include <ctime>
#include <thread>

#include "app/appcontroller.h"
#include "app/applicationinstance.h"
#include "app/startuprequest.h"
#include "core/paths.h"
#include "core/translations.h"
#include "ipc/ipcprotocol.h"

using namespace omacalendar;

namespace {

// Answers the desktop controller like omacalendard does, with events.list
// capped at the daemon's default page size so multi-page ranges are
// exercised. Calendar visibility, sets, operations and conflicts can change.
class FakeDaemon final : public QObject {
 public:
  static constexpr int kPageCap = 500;

  // Pages holding more than maxEventsPerResponse events fail the way
  // omacalendard does when a response exceeds the IPC frame limit.
  explicit FakeDaemon(const int eventsPerRange,
                      const int maxEventsPerResponse = kPageCap)
      : m_eventsPerRange(eventsPerRange), m_maxEventsPerResponse(maxEventsPerResponse) {
    connect(&m_server, &QLocalServer::newConnection, this, [this]() {
      while (QLocalSocket* socket = m_server.nextPendingConnection()) {
        m_sockets.append(socket);
        connect(socket, &QLocalSocket::readyRead, this,
                [this, socket]() { read(socket); });
      }
    });
  }

  bool listen() {
    const QString path = paths::socketFile();
    QDir().mkpath(QFileInfo(path).absolutePath());
    QLocalServer::removeServer(path);
    return m_server.listen(path);
  }

  [[nodiscard]] QList<QJsonObject> eventListRequests() const {
    return m_eventListRequests;
  }

  // Every method received, in order.
  [[nodiscard]] QStringList methods() const { return m_methods; }
  void clearMethods() { m_methods.clear(); }
  [[nodiscard]] QJsonArray subscribedTopics() const { return m_subscribedTopics; }
  void setOperations(const QJsonArray& items) { m_operations = items; }
  void setConflicts(const QJsonArray& conflicts) { m_conflicts = conflicts; }
  void setContacts(const QJsonArray& contacts) { m_contacts = contacts; }
  void setAccounts(const QJsonArray& accounts) { m_accounts = accounts; }
  // Answer this method with a revision conflict until cleared.
  void setFailingMethod(const QString& method) { m_failingMethod = method; }
  // Event mutations and sync.setInteractive requests received, oldest first,
  // as {method, params}.
  [[nodiscard]] QList<QPair<QString, QJsonObject>> mutations() const {
    return m_mutations;
  }
  void setSyncStatus(const QString& accountId, const QJsonObject& status) {
    m_syncStatuses.insert(accountId, status);
  }

  // Behave like an IPC 2.1 daemon, which has no settings.getMany.
  void setSettingsGetManySupported(const bool supported) {
    m_settingsGetManySupported = supported;
  }
  void setStoredSetting(const QString& key, const QJsonValue& value) {
    m_settings.insert(key, value);
  }

  void setTasks(const QJsonArray& lists, const QJsonArray& tasks) {
    m_taskLists = lists;
    m_tasks = tasks;
  }
  void setTasksSupported(const bool supported) { m_tasksSupported = supported; }
  [[nodiscard]] int subscribeCount() const { return m_subscribeCount; }
  [[nodiscard]] int taskPageRequests() const { return m_taskPageRequests; }

  // Reported as events.list coverage, like a range still being hydrated.
  void setCoverage(const QJsonObject& coverage) { m_coverage = coverage; }

  void broadcast(const QString& event, const QJsonObject& data = {}) {
    for (QLocalSocket* socket : std::as_const(m_sockets)) {
      socket->write(ipc::frame(
          {{QStringLiteral("event"), event}, {QStringLiteral("data"), data}}));
    }
  }

 private:
  void read(QLocalSocket* socket) {
    QByteArray& buffer = m_buffers[socket];
    buffer.append(socket->readAll());
    qsizetype newline = -1;
    while ((newline = buffer.indexOf('\n')) >= 0) {
      const QJsonObject request =
          QJsonDocument::fromJson(buffer.left(newline)).object();
      buffer.remove(0, newline + 1);
      const QJsonObject params = request.value(QStringLiteral("params")).toObject();
      QJsonObject response{{QStringLiteral("id"), request.value("id")},
                           {QStringLiteral("result"), QJsonObject()}};
      const QString method = request.value(QStringLiteral("method")).toString();
      m_methods.append(method);
      if (method == QStringLiteral("system.subscribe")) {
        m_subscribedTopics = params.value(QStringLiteral("topics")).toArray();
        ++m_subscribeCount;
        if (!m_tasksSupported && m_subscribedTopics.contains(QStringLiteral("tasks"))) {
          m_subscribedTopics = {};
          response.remove(QStringLiteral("result"));
          response.insert(
              QStringLiteral("error"),
              QJsonObject{{QStringLiteral("code"), QStringLiteral("invalid_params")},
                          {QStringLiteral("message"),
                           QStringLiteral("Unsupported subscription topic: tasks")},
                          {QStringLiteral("retryable"), false}});
        }
      }
      if (method == QStringLiteral("settings.getMany")) {
        if (m_settingsGetManySupported) {
          QJsonObject values = params.value(QStringLiteral("fallbacks")).toObject();
          for (auto it = m_settings.constBegin(); it != m_settings.constEnd(); ++it) {
            values.insert(it.key(), it.value());
          }
          response.insert(QStringLiteral("result"),
                          QJsonObject{{QStringLiteral("values"), values}});
        } else {
          response.remove(QStringLiteral("result"));
          response.insert(
              QStringLiteral("error"),
              QJsonObject{{QStringLiteral("code"), QStringLiteral("method_not_found")},
                          {QStringLiteral("message"),
                           QStringLiteral("Unknown method: settings.getMany")},
                          {QStringLiteral("retryable"), false}});
        }
      } else if (method == QStringLiteral("settings.get")) {
        const QString key = params.value(QStringLiteral("key")).toString();
        response.insert(QStringLiteral("result"),
                        QJsonObject{{QStringLiteral("key"), key},
                                    {QStringLiteral("value"),
                                     m_settings.contains(key)
                                         ? m_settings.value(key)
                                         : params.value(QStringLiteral("fallback"))}});
      } else if (method == QStringLiteral("calendars.list")) {
        response.insert(QStringLiteral("result"),
                        QJsonObject{{QStringLiteral("calendars"), m_calendars}});
      } else if (method == QStringLiteral("calendarSets.list")) {
        response.insert(
            QStringLiteral("result"),
            QJsonObject{{QStringLiteral("calendarSets"),
                         QJsonArray{QJsonObject{
                             {QStringLiteral("id"), QStringLiteral("focus")},
                             {QStringLiteral("calendarIds"),
                              QJsonArray{QStringLiteral("local-default")}}}}},
                        {QStringLiteral("activeId"), m_activeSet}});
      } else if (method == QStringLiteral("calendarSets.activate")) {
        m_activeSet = params.value(QStringLiteral("calendarSetId")).toString();
      } else if (method == QStringLiteral("calendars.updatePreferences")) {
        for (int index = 0; index < m_calendars.size(); ++index) {
          QJsonObject calendar = m_calendars.at(index).toObject();
          if (calendar.value(QStringLiteral("id")) ==
              params.value(QStringLiteral("calendarId"))) {
            calendar.insert(QStringLiteral("enabled"),
                            params.value(QStringLiteral("enabled")));
            m_calendars.replace(index, calendar);
            break;
          }
        }
      } else if (method == QStringLiteral("outbox.list")) {
        response.insert(QStringLiteral("result"),
                        QJsonObject{{QStringLiteral("items"), m_operations},
                                    {QStringLiteral("count"), m_operations.size()}});
      } else if (!m_failingMethod.isEmpty() && method == m_failingMethod) {
        m_mutations.append({method, params});
        response.remove(QStringLiteral("result"));
        response.insert(
            QStringLiteral("error"),
            QJsonObject{
                {QStringLiteral("code"), QStringLiteral("conflict")},
                {QStringLiteral("message"), QStringLiteral("The event changed")},
                {QStringLiteral("retryable"), false}});
      } else if (method == QStringLiteral("taskLists.list") ||
                 method == QStringLiteral("tasks.list")) {
        if (!m_tasksSupported) {
          response.remove(QStringLiteral("result"));
          response.insert(
              QStringLiteral("error"),
              QJsonObject{{QStringLiteral("code"), QStringLiteral("method_not_found")},
                          {QStringLiteral("message"), QStringLiteral("Unknown method")},
                          {QStringLiteral("retryable"), false}});
        } else if (method == QStringLiteral("taskLists.list")) {
          response.insert(QStringLiteral("result"),
                          QJsonObject{{QStringLiteral("lists"), m_taskLists}});
        } else {
          // Pages hold at most two tasks, so loading more takes several.
          const int offset = params.value(QStringLiteral("offset")).toInt();
          QJsonArray page;
          for (int index = offset; index < std::min(offset + 2, int(m_tasks.size()));
               ++index) {
            page.append(m_tasks.at(index));
          }
          ++m_taskPageRequests;
          response.insert(
              QStringLiteral("result"),
              QJsonObject{{QStringLiteral("tasks"), page},
                          {QStringLiteral("hasMore"), offset + 2 < m_tasks.size()},
                          {QStringLiteral("nextOffset"), offset + int(page.size())}});
        }
      } else if (method.startsWith(QStringLiteral("tasks.")) ||
                 method.startsWith(QStringLiteral("taskLists."))) {
        m_mutations.append({method, params});
      } else if (method == QStringLiteral("freebusy.query")) {
        m_mutations.append({method, params});
        response.insert(
            QStringLiteral("result"),
            QJsonObject{
                {QStringLiteral("requestId"), QStringLiteral("request-1")},
                {QStringLiteral("start"), params.value("start")},
                {QStringLiteral("end"), params.value("end")},
                {QStringLiteral("self"),
                 QJsonArray{QJsonObject{{QStringLiteral("start"),
                                         QStringLiteral("2026-09-28T09:00:00.000Z")},
                                        {QStringLiteral("end"),
                                         QStringLiteral("2026-09-28T10:00:00.000Z")}}}},
                {QStringLiteral("attendees"), QJsonObject{}},
                {QStringLiteral("pending"), params.value("attendees")},
                {QStringLiteral("unavailable"), QJsonArray{}}});
      } else if (method == QStringLiteral("events.search")) {
        m_mutations.append({method, params});
        response.insert(QStringLiteral("result"),
                        QJsonObject{{QStringLiteral("events"), QJsonArray{}}});
      } else if (method == QStringLiteral("events.update") ||
                 method == QStringLiteral("events.create")) {
        m_mutations.append({method, params});
        QJsonObject event = params.value(QStringLiteral("event")).toObject();
        if (method == QStringLiteral("events.create")) {
          event.insert(QStringLiteral("id"),
                       QStringLiteral("created-%1").arg(m_mutations.size()));
        }
        event.insert(QStringLiteral("localRevision"), ++m_revision);
        response.insert(QStringLiteral("result"),
                        QJsonObject{{QStringLiteral("event"), event}});
      } else if (method == QStringLiteral("events.remove")) {
        m_mutations.append({method, params});
        response.insert(
            QStringLiteral("result"),
            QJsonObject{{QStringLiteral("undoToken"),
                         QStringLiteral("token-%1").arg(m_mutations.size())}});
      } else if (method == QStringLiteral("sync.setInteractive") ||
                 method == QStringLiteral("google.oauthCancel")) {
        m_mutations.append({method, params});
      } else if (method == QStringLiteral("google.oauthStart")) {
        m_mutations.append({method, params});
        response.insert(
            QStringLiteral("result"),
            QJsonObject{
                {QStringLiteral("accountId"), QStringLiteral("google-new")},
                {QStringLiteral("state"), QStringLiteral("waiting_for_browser")}});
      } else if (method == QStringLiteral("events.undo")) {
        m_mutations.append({method, params});
        response.insert(
            QStringLiteral("result"),
            QJsonObject{{QStringLiteral("undone"), true},
                        {QStringLiteral("event"),
                         QJsonObject{{QStringLiteral("id"), QStringLiteral("restored")},
                                     {QStringLiteral("localRevision"), 70}}}});
      } else if (method == QStringLiteral("accounts.list")) {
        response.insert(QStringLiteral("result"),
                        QJsonObject{{QStringLiteral("accounts"), m_accounts}});
      } else if (method == QStringLiteral("sync.status")) {
        response.insert(QStringLiteral("result"),
                        m_syncStatuses.value(params.value("accountId").toString()));
      } else if (method == QStringLiteral("reminders.list")) {
        response.insert(
            QStringLiteral("result"),
            QJsonObject{{QStringLiteral("reminders"),
                         QJsonArray{QJsonObject{
                             {QStringLiteral("id"), 91},
                             {QStringLiteral("kind"), QStringLiteral("task")},
                             {QStringLiteral("state"), QStringLiteral("pending")}}}}});
      } else if (method == QStringLiteral("reminders.snooze") ||
                 method == QStringLiteral("reminders.dismiss") ||
                 method == QStringLiteral("ics.update") ||
                 method == QStringLiteral("taskLists.upsert") ||
                 method == QStringLiteral("taskLists.remove") ||
                 method == QStringLiteral("tasks.move") ||
                 method == QStringLiteral("calendars.updatePreferences")) {
        m_mutations.append({method, params});
        if (method == QStringLiteral("tasks.move")) {
          response.insert(
              QStringLiteral("result"),
              QJsonObject{{QStringLiteral("id"), params.value("taskId")},
                          {QStringLiteral("listId"), params.value("targetListId")}});
        } else {
          response.insert(QStringLiteral("result"),
                          QJsonObject{{QStringLiteral("ok"), true}});
        }
      } else if (method == QStringLiteral("ics.status")) {
        response.insert(
            QStringLiteral("result"),
            QJsonObject{
                {QStringLiteral("provider"), QStringLiteral("ics")},
                {QStringLiteral("subscriptions"),
                 QJsonArray{QJsonObject{
                     {QStringLiteral("accountId"), QStringLiteral("ics-1")},
                     {QStringLiteral("displayName"), QStringLiteral("Holidays")},
                     {QStringLiteral("url"),
                      QStringLiteral("https://example.test/cal.ics")},
                     {QStringLiteral("refreshSeconds"), 3600}}}}});
      } else if (method == QStringLiteral("system.backup")) {
        response.insert(
            QStringLiteral("result"),
            QJsonObject{
                {QStringLiteral("path"),
                 QStringLiteral("/data/backups/calendar-20261113T101502Z.sqlite3")},
                {QStringLiteral("sizeBytes"), 4096},
                {QStringLiteral("createdAt"), QStringLiteral("2026-11-13T10:15:02Z")}});
      } else if (method == QStringLiteral("contacts.suggest")) {
        response.insert(QStringLiteral("result"),
                        QJsonObject{{QStringLiteral("prefix"), params.value("prefix")},
                                    {QStringLiteral("contacts"), m_contacts}});
      } else if (method == QStringLiteral("conflicts.list")) {
        response.insert(QStringLiteral("result"),
                        QJsonObject{{QStringLiteral("conflicts"), m_conflicts},
                                    {QStringLiteral("count"), m_conflicts.size()}});
      } else if (method == QStringLiteral("events.list")) {
        m_eventListRequests.append(params);
        const QJsonObject page = eventPage(params);
        if (page.value(QStringLiteral("events")).toArray().size() >
            m_maxEventsPerResponse) {
          response.remove(QStringLiteral("result"));
          response.insert(
              QStringLiteral("error"),
              QJsonObject{
                  {QStringLiteral("code"), QStringLiteral("response_too_large")},
                  {QStringLiteral("message"),
                   QStringLiteral("Response must be requested in smaller pages")},
                  {QStringLiteral("retryable"), false}});
        } else {
          response.insert(QStringLiteral("result"), page);
        }
      }
      socket->write(ipc::frame(response));
    }
  }

  QJsonObject eventPage(const QJsonObject& params) const {
    // Event ids carry the requested range start so a test can tell which
    // range produced them.
    const QString rangeStart = params.value(QStringLiteral("start")).toString();
    const int offset =
        qBound(0, params.value(QStringLiteral("offset")).toInt(), m_eventsPerRange);
    const int limit =
        qMin(params.value(QStringLiteral("limit")).toInt(kPageCap), kPageCap);
    const int count = qMin(limit, m_eventsPerRange - offset);
    QJsonArray events;
    for (int index = offset; index < offset + count; ++index) {
      events.append(QJsonObject{
          {QStringLiteral("id"), QStringLiteral("%1/%2").arg(rangeStart).arg(index)},
          {QStringLiteral("calendarId"), QStringLiteral("local-default")},
          {QStringLiteral("summary"), QStringLiteral("Event %1").arg(index)},
          {QStringLiteral("allDay"), false},
          {QStringLiteral("timeKind"), QStringLiteral("zoned")},
          {QStringLiteral("startTimeZone"), QStringLiteral("UTC")},
          {QStringLiteral("startUtc"), rangeStart},
          {QStringLiteral("endUtc"), rangeStart},
      });
    }
    const int next = offset + count;
    QJsonObject page{{QStringLiteral("events"), events},
                     {QStringLiteral("offset"), offset},
                     {QStringLiteral("limit"), limit},
                     {QStringLiteral("total"), m_eventsPerRange},
                     {QStringLiteral("hasMore"), next < m_eventsPerRange},
                     {QStringLiteral("nextOffset"), next}};
    if (!m_coverage.isEmpty()) {
      page.insert(QStringLiteral("coverage"), m_coverage);
    }
    return page;
  }

  QLocalServer m_server;
  QList<QLocalSocket*> m_sockets;
  QHash<QLocalSocket*, QByteArray> m_buffers;
  QStringList m_methods;
  QJsonObject m_settings;
  bool m_settingsGetManySupported = true;
  QList<QJsonObject> m_eventListRequests;
  QJsonArray m_subscribedTopics;
  QJsonArray m_operations;
  QJsonArray m_conflicts;
  QJsonArray m_contacts;
  QJsonArray m_accounts;
  QList<QPair<QString, QJsonObject>> m_mutations;
  QString m_failingMethod;
  int m_revision = 10;
  QHash<QString, QJsonObject> m_syncStatuses;
  QJsonObject m_coverage;
  QJsonArray m_taskLists;
  QJsonArray m_tasks;
  bool m_tasksSupported = true;
  int m_subscribeCount = 0;
  int m_taskPageRequests = 0;
  QJsonArray m_calendars{
      QJsonObject{{QStringLiteral("id"), QStringLiteral("local-default")},
                  {QStringLiteral("enabled"), true}},
      QJsonObject{{QStringLiteral("id"), QStringLiteral("secondary")},
                  {QStringLiteral("enabled"), true}}};
  QString m_activeSet = QStringLiteral("all-calendars");
  int m_eventsPerRange = 0;
  int m_maxEventsPerResponse = kPageCap;
};

}  // namespace

class AppControllerTest final : public QObject {
  Q_OBJECT

 private slots:
  void initTestCase();
  void pluralFormsRenderSingularAndPlural_data();
  void pluralFormsRenderSingularAndPlural();
  void monthDayPatternFollowsLocale_data();
  void monthDayPatternFollowsLocale();
  void selectedDateKeepsLocalCalendarDate_data();
  void selectedDateKeepsLocalCalendarDate();
  void wallTimeConversionRejectsDstGap();
  void wallTimeConversionResolvesDstOverlapToStandardTime();
  void wallTimeConversionRejectsInvalidInput();
  void localTimeConversionsMatchDesktopTime();
  void exposesSystemTimeZoneChoices();
  void freshPreferencesDefaultToGenericNotifications();
  void browserGoogleFlowRejectsEmptyClientId();
  void externalEventUrlValidation();
  void rejectedExternalEventUrlIsUserVisible();
  void startupArgumentsRouteDeepLinks();
  void startupArgumentsRouteLocalIcsFiles();
  void startupArgumentsRejectUnsafeImportTargets();
  void webcalArgumentBecomesSubscribeRequest();
  void httpsArgumentIsNotASubscribeRequest();
  void forwardedWebcalReachesPrimary();
  void controllerDispatchesValidatedIcsFile();
  void applicationInstanceAllowsOnePrimary();
  void fallbackRuntimeDirectoryMustBePrivate();
  void applicationInstanceRoutesActivation();
  void nativeAndFlatpakInstancesAreIndependent();
  void flatpakActivationRecoversAfterKilledPrimary();
  void rangeLoadingFollowsEveryEventPage();
  void staleRangePagesAreDiscarded();
  void oversizedRangePagesAreRequestedInSmallerPages();
  void requestsOnlyVisibleCalendars();
  void notificationsReloadOnlyWhatChanged();
  void activityListsLoadAndRefreshIndependently();
  void preferencesLoadInOneRequest();
  void defaultReminderPreferencesLoad();
  void preferencesFallBackWithoutGetMany();
  void contactSuggestionsAreRelayed();
  void backupReportsThePath();
  void quickAddTextBecomesAnEditorDraft();
  void accountSyncStatesFollowTheDaemon();
  void undoAndRedoWalkTheHistory();
  void secondaryTimeLabelsFollowBothZones();
  void windowActivityReachesTheDaemon();
  void failedUndoStaysAvailable();
  void guestOnlySearchReachesTheDaemon();
  void freeBusyAnswersMergeAndFindASlot();
  void pdfExportValidatesItsRequest();
  void pdfExportWaitsForHydration();
  void oauthUrlNotificationRejectsNonGoogleHosts();
  void errorCodesMapToFriendlyTextAndAction_data();
  void errorCodesMapToFriendlyTextAndAction();
  void syncErrorsCarryTheirAccountAndAction();
  void googleSignInCanBeCancelled();
  void tasksLoadRefreshAndMutate();
  void subscriptionFallsBackWithoutTasks();
  void remindersLazyLoadIcsAndTaskListActions();
  void deepLinksRouteNewSectionsAndActions();

 private:
  QTemporaryDir m_xdgRoot;
};

void AppControllerTest::initTestCase() {
  QVERIFY(m_xdgRoot.isValid());
  qputenv("XDG_DATA_HOME", m_xdgRoot.filePath(QStringLiteral("data")).toUtf8());
  qputenv("XDG_CACHE_HOME", m_xdgRoot.filePath(QStringLiteral("cache")).toUtf8());
  qputenv("XDG_CONFIG_HOME", m_xdgRoot.filePath(QStringLiteral("config")).toUtf8());
  qputenv("XDG_RUNTIME_DIR", m_xdgRoot.filePath(QStringLiteral("runtime")).toUtf8());
  qputenv("OMACALENDAR_DISABLE_DAEMON_AUTOSTART", "1");
}

void AppControllerTest::pluralFormsRenderSingularAndPlural_data() {
  QTest::addColumn<QString>("locale");
  // en_US loads the English catalogue directly; C (a systemd unit without
  // LANG) and de_DE (no German catalogue yet) fall back to it.
  QTest::newRow("en_US") << QStringLiteral("en_US");
  QTest::newRow("C") << QStringLiteral("C");
  QTest::newRow("de_DE") << QStringLiteral("de_DE");
}

void AppControllerTest::pluralFormsRenderSingularAndPlural() {
#ifndef OMACALENDAR_TEST_QM_DIR
  QSKIP("Built without Qt LinguistTools; no catalogue to load");
#else
  QFETCH(QString, locale);
  QTranslator translator;
  QVERIFY(omacalendar::translations::load(&translator, QLocale(locale),
                                          QStringLiteral(OMACALENDAR_TEST_QM_DIR)));
  QVERIFY(QCoreApplication::installTranslator(&translator));
  const auto uninstall =
      qScopeGuard([&translator]() { QCoreApplication::removeTranslator(&translator); });

  // C++ (app and daemon) and QML strings share the catalogue.
  QCOMPARE(QCoreApplication::translate("omacalendar::AppController",
                                       "Exported %n event(s) to %1", nullptr, 1),
           QStringLiteral("Exported 1 event to %1"));
  QCOMPARE(QCoreApplication::translate("omacalendar::AppController",
                                       "Exported %n event(s) to %1", nullptr, 3),
           QStringLiteral("Exported 3 events to %1"));
  QCOMPARE(QCoreApplication::translate("omacalendar::ReminderScheduler",
                                       "%n calendar invitation(s)", nullptr, 1),
           QStringLiteral("1 calendar invitation"));
  QCOMPARE(QCoreApplication::translate("omacalendar::ReminderScheduler",
                                       "%n calendar invitation(s)", nullptr, 2),
           QStringLiteral("2 calendar invitations"));
  QCOMPARE(QCoreApplication::translate("MonthCell", "%n event(s)", nullptr, 1),
           QStringLiteral("1 event"));
  QCOMPARE(QCoreApplication::translate("MonthCell", "%n event(s)", nullptr, 0),
           QStringLiteral("0 events"));
#endif
}

void AppControllerTest::monthDayPatternFollowsLocale_data() {
  QTest::addColumn<QString>("locale");
  QTest::addColumn<QString>("monthDay");
  QTest::addColumn<QString>("shortMonthDay");
  QTest::addColumn<QString>("weekdayMonthDay");
  QTest::addColumn<QString>("shortWeekdayMonthDay");
  QTest::addColumn<QString>("formatted");
  QTest::newRow("C") << QStringLiteral("C") << QStringLiteral("MMMM d")
                     << QStringLiteral("MMM d") << QStringLiteral("dddd, MMMM d")
                     << QStringLiteral("ddd, MMM d")
                     << QStringLiteral("Thursday, March 5");
  QTest::newRow("en_US") << QStringLiteral("en_US") << QStringLiteral("MMMM d")
                         << QStringLiteral("MMM d") << QStringLiteral("dddd, MMMM d")
                         << QStringLiteral("ddd, MMM d")
                         << QStringLiteral("Thursday, March 5");
  QTest::newRow("en_GB") << QStringLiteral("en_GB") << QStringLiteral("d MMMM")
                         << QStringLiteral("d MMM") << QStringLiteral("dddd, d MMMM")
                         << QStringLiteral("ddd, d MMM")
                         << QStringLiteral("Thursday, 5 March");
  QTest::newRow("de_DE") << QStringLiteral("de_DE") << QStringLiteral("d. MMMM")
                         << QStringLiteral("d. MMM") << QStringLiteral("dddd, d. MMMM")
                         << QStringLiteral("ddd, d. MMM")
                         << QStringLiteral("Donnerstag, 5. März");
  // The year's own suffix goes with it: "2026年" and "2026 г.".
  QTest::newRow("ja_JP") << QStringLiteral("ja_JP") << QStringLiteral("M月d日")
                         << QStringLiteral("M月d日") << QStringLiteral("M月d日dddd")
                         << QStringLiteral("M月d日ddd")
                         << QStringLiteral("3月5日木曜日");
  QTest::newRow("ru_RU") << QStringLiteral("ru_RU") << QStringLiteral("d MMMM")
                         << QStringLiteral("d MMM") << QStringLiteral("dddd, d MMMM")
                         << QStringLiteral("ddd, d MMM")
                         << QStringLiteral("четверг, 5 марта");
}

void AppControllerTest::monthDayPatternFollowsLocale() {
  QFETCH(QString, locale);
  QFETCH(QString, monthDay);
  QFETCH(QString, shortMonthDay);
  QFETCH(QString, weekdayMonthDay);
  QFETCH(QString, shortWeekdayMonthDay);
  QFETCH(QString, formatted);
  const QLocale target(locale);
  using omacalendar::AppController;
  QCOMPARE(AppController::datePatternForLocale(target, QStringLiteral("monthDay")),
           monthDay);
  QCOMPARE(AppController::datePatternForLocale(target, QStringLiteral("shortMonthDay")),
           shortMonthDay);
  QCOMPARE(
      AppController::datePatternForLocale(target, QStringLiteral("weekdayMonthDay")),
      weekdayMonthDay);
  QCOMPARE(AppController::datePatternForLocale(target,
                                               QStringLiteral("shortWeekdayMonthDay")),
           shortWeekdayMonthDay);
  QCOMPARE(target.toString(QDate(2026, 3, 5), weekdayMonthDay), formatted);
  // Whatever the locale, no year survives.
  QVERIFY(!weekdayMonthDay.contains(QLatin1Char('y')));
}

void AppControllerTest::selectedDateKeepsLocalCalendarDate_data() {
  QTest::addColumn<QByteArray>("zone");
  for (const auto& zone : {"UTC", "America/New_York", "America/Los_Angeles",
                           "Europe/Berlin", "Pacific/Kiritimati"}) {
    QTest::newRow(zone) << QByteArray(zone);
  }
}

void AppControllerTest::selectedDateKeepsLocalCalendarDate() {
  QFETCH(QByteArray, zone);
  const auto originalZone = qgetenv("TZ");
  const auto restore = qScopeGuard([&] {
    originalZone.isNull() ? qunsetenv("TZ") : qputenv("TZ", originalZone);
    tzset();
  });
  qputenv("TZ", zone);
  tzset();
  AppController controller;
  QJSEngine engine;
  QJSEngine::setObjectOwnership(&controller, QJSEngine::CppOwnership);
  engine.globalObject().setProperty(QStringLiteral("controller"),
                                    engine.newQObject(&controller));
  // Exercise the real native property conversion used by QML Date getters,
  // including navigation across year boundaries and both US DST transitions.
  for (const auto& date :
       {QDate(2026, 9, 9), QDate(2027, 1, 1), QDate(2026, 3, 8), QDate(2026, 11, 1)}) {
    for (const bool propertyWrite : {false, true}) {
      const auto value = QStringLiteral("new Date(%1, %2, %3)")
                             .arg(date.year())
                             .arg(date.month() - 1)
                             .arg(date.day());
      const auto script =
          propertyWrite ? QStringLiteral("controller.selectedDate = %1").arg(value)
                        : QStringLiteral("controller.setSelectedDate(%1)").arg(value);
      const auto result = engine.evaluate(script);
      QVERIFY2(!result.isError(), qPrintable(result.toString()));
      QCOMPARE(engine.evaluate(QStringLiteral("controller.selectedDate.getFullYear()"))
                   .toInt(),
               date.year());
      QCOMPARE(
          engine.evaluate(QStringLiteral("controller.selectedDate.getMonth()")).toInt(),
          date.month() - 1);
      QCOMPARE(
          engine.evaluate(QStringLiteral("controller.selectedDate.getDate()")).toInt(),
          date.day());
    }
  }
}

void AppControllerTest::nativeAndFlatpakInstancesAreIndependent() {
  // Unix sockets are limited to 108 bytes, including the temporary prefix.
  QTemporaryDir runtime(QStringLiteral("/tmp/omac-instance-XXXXXX"));
  QVERIFY(runtime.isValid());
  const QByteArray originalFlatpak = qgetenv("FLATPAK_ID");
  const QByteArray originalRuntime = qgetenv("XDG_RUNTIME_DIR");
  const auto restore = qScopeGuard([&]() {
    originalFlatpak.isNull() ? qunsetenv("FLATPAK_ID")
                             : qputenv("FLATPAK_ID", originalFlatpak);
    originalRuntime.isNull() ? qunsetenv("XDG_RUNTIME_DIR")
                             : qputenv("XDG_RUNTIME_DIR", originalRuntime);
  });
  qputenv("XDG_RUNTIME_DIR", runtime.path().toUtf8());
  qunsetenv("FLATPAK_ID");
  ApplicationInstance native;
  QVERIFY(native.claimPrimary());
  qputenv("FLATPAK_ID", "org.omacalendar.OmaCalendar");
  ApplicationInstance sandbox;
  QVERIFY(sandbox.claimPrimary());
  ApplicationInstance secondSandbox;
  QVERIFY(!secondSandbox.claimPrimary());
  qunsetenv("FLATPAK_ID");
  ApplicationInstance secondNative;
  QVERIFY(!secondNative.claimPrimary());
}

void AppControllerTest::flatpakActivationRecoversAfterKilledPrimary() {
  QTemporaryDir runtime(QStringLiteral("/tmp/omac-crash-XXXXXX"));
  QVERIFY(runtime.isValid());
  const QByteArray originalFlatpak = qgetenv("FLATPAK_ID");
  const QByteArray originalRuntime = qgetenv("XDG_RUNTIME_DIR");
  const auto restore = qScopeGuard([&]() {
    originalFlatpak.isNull() ? qunsetenv("FLATPAK_ID")
                             : qputenv("FLATPAK_ID", originalFlatpak);
    originalRuntime.isNull() ? qunsetenv("XDG_RUNTIME_DIR")
                             : qputenv("XDG_RUNTIME_DIR", originalRuntime);
  });
  qputenv("XDG_RUNTIME_DIR", runtime.path().toUtf8());
  qputenv("FLATPAK_ID", "org.omacalendar.OmaCalendar");
  QVERIFY(QDir().mkpath(paths::runtimeDirectory()));
  // Reproduce a legacy PID lock that appears owned by a currently live process
  // after PID reuse. Flatpak primary ownership must not depend on this data.
  QFile legacy(QDir(paths::runtimeDirectory())
                   .filePath(QStringLiteral("app-instance.sock.lock")));
  QVERIFY(legacy.open(QIODevice::WriteOnly));
  QTextStream(&legacy) << QCoreApplication::applicationPid() << '\n'
                       << QFileInfo(QCoreApplication::applicationFilePath()).fileName()
                       << '\n'
                       << QSysInfo::machineHostName() << "\n\n"
                       << QSysInfo::bootUniqueId() << '\n';
  legacy.close();

  QProcess child;
  child.start(QCoreApplication::applicationFilePath(),
              {QStringLiteral("--hold-flatpak-activation-lock")});
  QVERIFY(child.waitForStarted(2000));
  QVERIFY(child.waitForReadyRead(2000));
  QCOMPARE(child.readAllStandardOutput().trimmed(), QByteArray("ready"));
  ApplicationInstance contender;
  QVERIFY(!contender.claimPrimary());
  child.kill();  // No Qt destructors: the kernel must release the file lock.
  QVERIFY(child.waitForFinished(2000));
  QCOMPARE(child.exitStatus(), QProcess::CrashExit);
  {
    ApplicationInstance recovered;
    QVERIFY(recovered.claimPrimary());
  }
  ApplicationInstance reopened;
  QVERIFY(reopened.claimPrimary());
}

void AppControllerTest::wallTimeConversionRejectsDstGap() {
  if (!QTimeZone::isTimeZoneIdAvailable(QByteArrayLiteral("America/New_York"))) {
    QSKIP("IANA time-zone database unavailable");
  }
  AppController controller;
  QCOMPARE(
      controller.wallTimeToUtc(QStringLiteral("2026-03-08"), QStringLiteral("02:30"),
                               QStringLiteral("America/New_York")),
      QString());
}

void AppControllerTest::wallTimeConversionResolvesDstOverlapToStandardTime() {
  if (!QTimeZone::isTimeZoneIdAvailable(QByteArrayLiteral("America/New_York"))) {
    QSKIP("IANA time-zone database unavailable");
  }
  AppController controller;
  const QString utc =
      controller.wallTimeToUtc(QStringLiteral("2026-11-01"), QStringLiteral("01:30"),
                               QStringLiteral("America/New_York"));
  QCOMPARE(utc, QStringLiteral("2026-11-01T06:30:00.000Z"));
  QCOMPARE(controller.utcToWallTime(utc, QStringLiteral("America/New_York")),
           QStringLiteral("2026-11-01T01:30:00.000"));
}

void AppControllerTest::wallTimeConversionRejectsInvalidInput() {
  AppController controller;
  QVERIFY(!controller.isValidTimeZone(QStringLiteral("Mars/Olympus_Mons")));
  QCOMPARE(controller.wallTimeToUtc(QStringLiteral("2026-02-30"),
                                    QStringLiteral("09:00"), QStringLiteral("UTC")),
           QString());
  QCOMPARE(
      controller.utcToWallTime(QStringLiteral("not-a-date"), QStringLiteral("UTC")),
      QString());
}

void AppControllerTest::localTimeConversionsMatchDesktopTime() {
  AppController controller;
  // Do not force TZ: this also covers minimal /etc environments where the
  // named system-zone fallback can disagree with Qt's actual local clock.
  for (const auto& date : {QDate(2030, 1, 15), QDate(2030, 7, 15)}) {
    const QDateTime local(date, QTime(9, 30), QTimeZone::LocalTime);
    const QString utc = local.toUTC().toString(Qt::ISODateWithMs);
    QCOMPARE(controller.wallTimeToUtc(date.toString(Qt::ISODate),
                                      QStringLiteral("09:30"), {}),
             utc);
    QCOMPARE(controller.utcToWallTime(utc, {}),
             local.toString(QStringLiteral("yyyy-MM-dd'T'HH:mm:ss.zzz")));
    // An explicit named zone is independent of the desktop's local clock.
    QCOMPARE(controller.wallTimeToUtc(date.toString(Qt::ISODate),
                                      QStringLiteral("09:30"), QStringLiteral("UTC")),
             date.toString(Qt::ISODate) + QStringLiteral("T09:30:00.000Z"));
  }
}

void AppControllerTest::exposesSystemTimeZoneChoices() {
  AppController controller;
  QVERIFY(!controller.systemTimeZoneId().isEmpty());
  QVERIFY(controller.isValidTimeZone(controller.systemTimeZoneId()));
  const QStringList choices = controller.availableTimeZoneIds();
  QVERIFY(!choices.isEmpty());
  QCOMPARE(choices.first(), controller.systemTimeZoneId());
  QVERIFY(choices.contains(QStringLiteral("UTC")));
}

void AppControllerTest::freshPreferencesDefaultToGenericNotifications() {
  AppController controller;
  QCOMPARE(
      controller.preferences().value(QStringLiteral("notificationPrivacy")).toString(),
      QStringLiteral("generic"));
}

void AppControllerTest::pdfExportValidatesItsRequest() {
  AppController controller;
  const QVariantMap options{{QStringLiteral("firstDate"), QStringLiteral("2026-09-28")},
                            {QStringLiteral("lastDate"), QStringLiteral("2026-10-04")}};
  controller.exportPdf(options, QUrl());
  QCOMPARE(controller.lastError(),
           QStringLiteral("Choose a local destination for the PDF"));
  const QUrl destination =
      QUrl::fromLocalFile(m_xdgRoot.filePath(QStringLiteral("print.pdf")));
  QVariantMap backwards = options;
  backwards.insert(QStringLiteral("lastDate"), QStringLiteral("2026-09-01"));
  controller.exportPdf(backwards, destination);
  QCOMPARE(controller.lastError(),
           QStringLiteral("Choose a valid date range to print"));
  QVariantMap tooLong = options;
  tooLong.insert(QStringLiteral("firstDate"), QStringLiteral("2025-01-01"));
  controller.exportPdf(tooLong, destination);
  QCOMPARE(controller.lastError(), QStringLiteral("Print at most one year at a time"));
  // A whole-year month grid is allowed: it widens to whole months first.
  QVariantMap year{{QStringLiteral("firstDate"), QStringLiteral("2026-01-15")},
                   {QStringLiteral("lastDate"), QStringLiteral("2026-12-10")},
                   {QStringLiteral("layout"), QStringLiteral("month")}};
  controller.exportPdf(year, destination);
  QCOMPARE(controller.lastError(),
           QStringLiteral("Connect to the calendar service to print"));
  QVERIFY(!QFile::exists(destination.toLocalFile()));
}

void AppControllerTest::pdfExportWaitsForHydration() {
  FakeDaemon daemon(3);
  QVERIFY(daemon.listen());
  daemon.setCoverage({{QStringLiteral("complete"), false},
                      {QStringLiteral("hydrationScheduled"), true}});
  AppController controller;
  QTRY_VERIFY(controller.connected());
  QTRY_VERIFY(!controller.calendars().isEmpty());
  const auto pdfRequests = [&daemon]() {
    int count = 0;
    for (const QJsonObject& request : daemon.eventListRequests()) {
      // The export reads from the day before its first day.
      count += request.value(QStringLiteral("start"))
                   .toString()
                   .startsWith(QStringLiteral("2026-09-27"));
    }
    return count;
  };
  const QString path = m_xdgRoot.filePath(QStringLiteral("hydrating.pdf"));
  controller.exportPdf({{QStringLiteral("firstDate"), QStringLiteral("2026-09-28")},
                        {QStringLiteral("lastDate"), QStringLiteral("2026-09-30")},
                        {QStringLiteral("visibleOnly"), false}},
                       QUrl::fromLocalFile(path));
  QTRY_COMPARE(pdfRequests(), 1);
  QTRY_COMPARE(controller.statusText(), QStringLiteral("Downloading events to print…"));
  QVERIFY(!QFile::exists(path));
  // Finished hydration is announced with events.changed; the export reads the
  // range again rather than printing the partial cache.
  daemon.broadcast(QStringLiteral("events.changed"));
  QTRY_COMPARE(pdfRequests(), 2);
  QVERIFY(!QFile::exists(path));
}

void AppControllerTest::errorCodesMapToFriendlyTextAndAction_data() {
  QTest::addColumn<QString>("code");
  QTest::addColumn<QString>("provider");
  QTest::addColumn<QString>("action");
  QTest::addColumn<QString>("fragment");
  // Codes as the daemon and its providers report them.
  QTest::newRow("google expired") << "invalid_grant" << "google" << "sign_in"
                                  << "sign in again";
  QTest::newRow("google needs auth") << "authentication_required" << "google"
                                     << "sign_in" << "sign in again";
  QTest::newRow("google scopes") << "oauth_scope_upgrade" << "google" << "sign_in"
                                 << "free/busy";
  QTest::newRow("google timeout") << "authorization_timeout" << "google" << "sign_in"
                                  << "timed out";
  QTest::newRow("google denied") << "access_denied" << "google" << "sign_in"
                                 << "not granted";
  QTest::newRow("caldav password") << "http_401" << "caldav" << "account_settings"
                                   << "username or password";
  QTest::newRow("caldav credentials") << "authentication_required" << "caldav"
                                      << "account_settings" << "username or password";
  QTest::newRow("ics forbidden") << "http_403" << "ics" << "account_settings"
                                 << "refused access";
  QTest::newRow("keyring") << "keyring_error" << "google" << "retry" << "keyring";
  QTest::newRow("keyring lookup") << "credentials_unavailable" << "ics" << "retry"
                                  << "keyring";
  QTest::newRow("no secret service") << "helper_unavailable" << "" << "retry"
                                     << "Secret Service";
  QTest::newRow("host") << "host_not_found" << "caldav" << "retry"
                        << "could not be found";
  QTest::newRow("offline") << "network_unavailable" << "caldav" << "retry"
                           << "internet connection";
  QTest::newRow("network") << "network_error" << "ics" << "retry"
                           << "internet connection";
  QTest::newRow("tls") << "tls_error" << "caldav" << "retry" << "secure connection";
  QTest::newRow("timeout") << "timeout" << "ics" << "retry" << "too long";
  QTest::newRow("rate limit") << "http_429" << "caldav" << "retry" << "limiting";
  QTest::newRow("google rate limit") << "rateLimitExceeded" << "google" << "retry"
                                     << "limiting";
  QTest::newRow("server") << "http_503" << "caldav" << "retry" << "having trouble";
  QTest::newRow("not found") << "http_404" << "caldav" << "account_settings"
                             << "No calendar was found";
  QTest::newRow("database") << "database_error" << "" << "" << "local database";
}

void AppControllerTest::errorCodesMapToFriendlyTextAndAction() {
  QFETCH(QString, code);
  QFETCH(QString, provider);
  QFETCH(QString, action);
  QFETCH(QString, fragment);
  AppController controller;
  const QString raw = QStringLiteral("Raw service text");
  const QVariantMap friendly = controller.describeError(code, raw, provider);
  const QString message = friendly.value(QStringLiteral("message")).toString();
  QVERIFY2(message.contains(fragment, Qt::CaseInsensitive), qPrintable(message));
  QVERIFY(message != raw);
  QVERIFY2(!message.contains(QLatin1Char('_')), qPrintable(message));
  QCOMPARE(friendly.value(QStringLiteral("action")).toString(), action);
  // The service's wording stays available under Details.
  QCOMPARE(friendly.value(QStringLiteral("details")).toString(),
           QStringLiteral("%1 (%2)").arg(raw, code));
}

void AppControllerTest::syncErrorsCarryTheirAccountAndAction() {
  FakeDaemon daemon(0);
  daemon.setAccounts(
      QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("dav-1")},
                             {QStringLiteral("provider"), QStringLiteral("caldav")}},
                 QJsonObject{{QStringLiteral("id"), QStringLiteral("google-1")},
                             {QStringLiteral("provider"), QStringLiteral("google")}}});
  QVERIFY(daemon.listen());
  AppController controller;
  QTRY_COMPARE(controller.accounts().size(), 2);
  QTRY_VERIFY(daemon.subscribeCount() > 0);

  daemon.broadcast(
      QStringLiteral("sync.statusChanged"),
      {{QStringLiteral("accountId"), QStringLiteral("dav-1")},
       {QStringLiteral("status"),
        QJsonObject{{QStringLiteral("state"), QStringLiteral("error")},
                    {QStringLiteral("errorCode"), QStringLiteral("http_401")},
                    {QStringLiteral("message"),
                     QStringLiteral("CalDAV credentials were rejected")}}}});
  QTRY_COMPARE(controller.lastErrorAction(), QStringLiteral("account_settings"));
  QVERIFY(controller.lastError().contains(QStringLiteral("username or password")));
  QCOMPARE(controller.lastErrorAccountId(), QStringLiteral("dav-1"));
  QCOMPARE(controller.lastErrorDetails(),
           QStringLiteral("CalDAV credentials were rejected (http_401)"));

  daemon.broadcast(
      QStringLiteral("sync.statusChanged"),
      {{QStringLiteral("accountId"), QStringLiteral("google-1")},
       {QStringLiteral("status"),
        QJsonObject{
            {QStringLiteral("state"), QStringLiteral("reauthorization_required")},
            {QStringLiteral("errorCode"), QStringLiteral("authentication_required")},
            {QStringLiteral("message"), QStringLiteral("Token has been revoked")}}}});
  QTRY_COMPARE(controller.lastErrorAction(), QStringLiteral("sign_in"));
  QCOMPARE(controller.lastErrorAccountId(), QStringLiteral("google-1"));

  controller.dismissError();
  QVERIFY(controller.lastError().isEmpty());
  QVERIFY(controller.lastErrorAction().isEmpty());
  QVERIFY(controller.lastErrorAccountId().isEmpty());
  QVERIFY(controller.lastErrorDetails().isEmpty());

  // An unknown code keeps the service's text and offers nothing to press.
  daemon.broadcast(
      QStringLiteral("sync.statusChanged"),
      {{QStringLiteral("accountId"), QStringLiteral("dav-1")},
       {QStringLiteral("status"),
        QJsonObject{{QStringLiteral("state"), QStringLiteral("error")},
                    {QStringLiteral("errorCode"), QStringLiteral("something_new")},
                    {QStringLiteral("message"), QStringLiteral("Odd failure")}}}});
  QTRY_COMPARE(controller.lastError(), QStringLiteral("Odd failure"));
  QVERIFY(controller.lastErrorAction().isEmpty());
  QVERIFY(controller.lastErrorDetails().isEmpty());
}

void AppControllerTest::googleSignInCanBeCancelled() {
  FakeDaemon daemon(0);
  daemon.setAccounts(QJsonArray{
      QJsonObject{{QStringLiteral("id"), QStringLiteral("google-new")},
                  {QStringLiteral("provider"), QStringLiteral("google")},
                  {QStringLiteral("authStatus"), QStringLiteral("authorizing")}}});
  QVERIFY(daemon.listen());
  AppController controller;
  QTRY_COMPARE(controller.accounts().size(), 1);
  QTRY_VERIFY(daemon.subscribeCount() > 0);
  QVERIFY(controller.googleSignInState().isEmpty());

  const auto cancels = [&daemon]() {
    QList<QJsonObject> result;
    for (const auto& [method, params] : daemon.mutations()) {
      if (method == QStringLiteral("google.oauthCancel")) {
        result.append(params);
      }
    }
    return result;
  };

  controller.connectGoogleConfigured(QStringLiteral("Work"));
  QTRY_COMPARE(controller.googleSignInState(), QStringLiteral("waiting"));
  QCOMPARE(controller.googleSignInAccountId(), QStringLiteral("google-new"));
  controller.cancelGoogleSignIn();
  QCOMPARE(controller.googleSignInState(), QStringLiteral("cancelled"));
  QTRY_COMPARE(cancels().size(), 1);
  QCOMPARE(cancels().first().value(QStringLiteral("accountId")).toString(),
           QStringLiteral("google-new"));
  // Nothing is waiting any more, so a second cancel sends nothing.
  controller.cancelGoogleSignIn();
  QTest::qWait(50);
  QCOMPARE(cancels().size(), 1);

  // The daemon gives up on an abandoned browser.
  controller.connectGoogleConfigured(QStringLiteral("Work"));
  QTRY_COMPARE(controller.googleSignInState(), QStringLiteral("waiting"));
  daemon.broadcast(QStringLiteral("sync.statusChanged"),
                   {{QStringLiteral("accountId"), QStringLiteral("google-new")},
                    {QStringLiteral("status"),
                     QJsonObject{{QStringLiteral("state"), QStringLiteral("error")},
                                 {QStringLiteral("errorCode"),
                                  QStringLiteral("authorization_timeout")},
                                 {QStringLiteral("message"),
                                  QStringLiteral("Google authorization timed out")}}}});
  QTRY_COMPARE(controller.googleSignInState(), QStringLiteral("timed_out"));
  QVERIFY(controller.lastError().contains(QStringLiteral("timed out")));
  QCOMPARE(controller.lastErrorAction(), QStringLiteral("sign_in"));

  // A token arriving starts the first sync.
  controller.connectGoogleConfigured(QStringLiteral("Work"));
  QTRY_COMPARE(controller.googleSignInState(), QStringLiteral("waiting"));
  daemon.broadcast(
      QStringLiteral("sync.statusChanged"),
      {{QStringLiteral("accountId"), QStringLiteral("google-new")},
       {QStringLiteral("status"),
        QJsonObject{{QStringLiteral("state"), QStringLiteral("syncing")}}}});
  QTRY_COMPARE(controller.googleSignInState(), QStringLiteral("connected"));
}

void AppControllerTest::oauthUrlNotificationRejectsNonGoogleHosts() {
  FakeDaemon daemon(0);
  QVERIFY(daemon.listen());
  AppController controller;
  QList<QUrl> opened;
  controller.setUrlOpenerForTesting([&opened](const QUrl& url) {
    opened.append(url);
    return true;
  });
  QTRY_VERIFY(controller.connected());
  // The fake daemon only knows the client once it has subscribed.
  QTRY_VERIFY(daemon.subscribeCount() > 0);

  const QStringList rejected{
      QStringLiteral("http://accounts.google.com/o/oauth2/v2/auth"),
      QStringLiteral("https://accounts.google.com.evil.example/o/oauth2/v2/auth"),
      QStringLiteral("https://evil.example/o/oauth2/v2/auth"),
      QStringLiteral("https://user@accounts.google.com/o/oauth2/v2/auth"),
      QStringLiteral("https://accounts.google.com:8443/o/oauth2/v2/auth"),
      QStringLiteral("file:///etc/passwd"),
      QStringLiteral("javascript:alert(1)"),
  };
  const QString rejectedMessage = QStringLiteral(
      "The calendar service sent a sign-in link that is not "
      "Google's, so it was not opened");
  QStringList seenErrors;
  connect(&controller, &AppController::lastErrorChanged, &controller,
          [&controller, &seenErrors]() { seenErrors.append(controller.lastError()); });
  for (const QString& url : rejected) {
    daemon.broadcast(QStringLiteral("google.oauthUrl"), {{QStringLiteral("url"), url}});
  }
  // Other refreshes may clear the banner, so check what was reported.
  QTRY_VERIFY(seenErrors.contains(rejectedMessage));

  // Notifications arrive in order, so once the accepted URL is opened every
  // rejected one before it has been handled.
  const QString accepted =
      QStringLiteral("https://accounts.google.com/o/oauth2/v2/auth?state=x");
  daemon.broadcast(QStringLiteral("google.oauthUrl"),
                   {{QStringLiteral("url"), accepted}});
  QTRY_COMPARE(opened.size(), 1);
  QCOMPARE(opened.constFirst(), QUrl(accepted));
}

void AppControllerTest::tasksLoadRefreshAndMutate() {
  FakeDaemon daemon(0);
  QVERIFY(daemon.listen());
  daemon.setTasks(
      {QJsonObject{{QStringLiteral("id"), QStringLiteral("local-tasks")},
                   {QStringLiteral("name"), QStringLiteral("Tasks")}}},
      {QJsonObject{{QStringLiteral("id"), QStringLiteral("task-1")},
                   {QStringLiteral("listId"), QStringLiteral("local-tasks")},
                   {QStringLiteral("title"), QStringLiteral("Water plants")}}});
  AppController controller;
  QSignalSpy changed(&controller, &AppController::tasksChanged);
  QTRY_VERIFY(controller.connected());
  QTRY_COMPARE(controller.tasks().size(), 1);
  QCOMPARE(controller.taskLists().size(), 1);
  QVERIFY(controller.tasksSupported());
  QVERIFY(daemon.subscribedTopics().contains(QStringLiteral("tasks")));

  // Every page is read.
  QJsonArray many;
  for (int index = 0; index < 5; ++index) {
    many.append(QJsonObject{{QStringLiteral("id"), QStringLiteral("t%1").arg(index)},
                            {QStringLiteral("listId"), QStringLiteral("local-tasks")}});
  }
  daemon.setTasks({QJsonObject{{QStringLiteral("id"), QStringLiteral("local-tasks")}}},
                  many);
  const int pagesBefore = daemon.taskPageRequests();
  daemon.broadcast(QStringLiteral("tasks.changed"));
  QTRY_COMPARE(controller.tasks().size(), 5);
  QCOMPARE(daemon.taskPageRequests() - pagesBefore, 3);

  // A change notification reloads the tasks.
  daemon.setTasks({QJsonObject{{QStringLiteral("id"), QStringLiteral("local-tasks")}}},
                  {});
  daemon.clearMethods();
  daemon.broadcast(QStringLiteral("tasks.changed"),
                   {{QStringLiteral("listIds"), QJsonArray{"local-tasks"}}});
  QTRY_VERIFY(controller.tasks().isEmpty());
  QVERIFY(!daemon.methods().contains(QStringLiteral("events.list")));

  controller.createTask({{QStringLiteral("title"), QStringLiteral("Buy milk")}});
  controller.setTaskCompleted(QStringLiteral("task-1"), true);
  controller.updateTask({{QStringLiteral("id"), QStringLiteral("task-1")},
                         {QStringLiteral("notes"), QStringLiteral("Oat")},
                         {QStringLiteral("localRevision"), 4}});
  controller.removeTask(QStringLiteral("task-1"));
  QTRY_COMPARE(daemon.mutations().size(), 4);
  const auto mutations = daemon.mutations();
  QCOMPARE(mutations.at(0).first, QStringLiteral("tasks.create"));
  QCOMPARE(mutations.at(0).second.value("task").toObject().value("title").toString(),
           QStringLiteral("Buy milk"));
  QCOMPARE(mutations.at(1).second.value("task").toObject().value("completed").toBool(),
           true);
  QCOMPARE(mutations.at(2).second.value("expectedLocalRevision").toInteger(), 4);
  QCOMPARE(mutations.at(3).first, QStringLiteral("tasks.remove"));

  // An older daemon without tasks hides them instead of reporting an error.
  daemon.setTasksSupported(false);
  daemon.broadcast(QStringLiteral("tasks.changed"));
  QTRY_VERIFY(!controller.tasksSupported());
  QVERIFY(controller.lastError().isEmpty());
}

void AppControllerTest::subscriptionFallsBackWithoutTasks() {
  FakeDaemon daemon(0);
  daemon.setTasksSupported(false);
  QVERIFY(daemon.listen());
  AppController controller;
  QTRY_VERIFY(controller.connected());
  // An older daemon refuses the tasks topic; the controller subscribes to
  // everything else so other notifications keep arriving.
  QTRY_COMPARE(daemon.subscribeCount(), 2);
  QTRY_VERIFY(daemon.subscribedTopics().contains(QStringLiteral("events")));
  QVERIFY(!daemon.subscribedTopics().contains(QStringLiteral("tasks")));
  QTRY_VERIFY(!controller.tasksSupported());
  QVERIFY(controller.lastError().isEmpty());
}

void AppControllerTest::browserGoogleFlowRejectsEmptyClientId() {
  AppController controller;
  controller.connectGoogleWithClientId(QStringLiteral("   "),
                                       QStringLiteral("Test account"));
  QCOMPARE(controller.lastError(),
           QStringLiteral("Enter a Google Desktop OAuth client ID"));
}

void AppControllerTest::externalEventUrlValidation() {
  AppController controller;
  const QStringList accepted{
      QStringLiteral("https://meet.example.test/rooms/123?auth=a%20b#join"),
      QStringLiteral("http://localhost:8080/conference"),
      QStringLiteral("HTTPS://calendar.example.test/event"),
  };
  for (const QString& value : accepted) {
    QVERIFY2(controller.canOpenExternalEventUrl(value), qPrintable(value));
  }

  const QStringList rejected{
      QString(),
      QStringLiteral(" https://example.test/meeting"),
      QStringLiteral("https://example.test/meeting "),
      QStringLiteral("https:example.test/meeting"),
      QStringLiteral("https:///missing-host"),
      QStringLiteral("//example.test/meeting"),
      QStringLiteral("meeting-room"),
      QStringLiteral("file:///etc/passwd"),
      QStringLiteral("javascript:alert(1)"),
      QStringLiteral("data:text/html,hello"),
      QStringLiteral("mailto:host@example.test"),
      QStringLiteral("tel:+15555550123"),
      QStringLiteral("webcal://example.test/calendar"),
      QStringLiteral("omacalendar://event/123"),
      QStringLiteral("https://exa mple.test/meeting"),
      QStringLiteral("https://example.test/%ZZ"),
  };
  for (const QString& value : rejected) {
    QVERIFY2(!controller.canOpenExternalEventUrl(value), qPrintable(value));
  }
}

void AppControllerTest::rejectedExternalEventUrlIsUserVisible() {
  AppController controller;
  controller.openExternalEventUrl(QStringLiteral("file:///etc/passwd"));
  QCOMPARE(controller.lastError(),
           QStringLiteral("Only valid HTTP or HTTPS event links can be opened"));
}

void AppControllerTest::startupArgumentsRouteDeepLinks() {
  const StartupRequest request = startupRequestFromArguments(
      {QStringLiteral("omacalendar"), QStringLiteral("omacalendar://invitations")});
  QVERIFY(request.type == StartupRequestType::DeepLink);
  QCOMPARE(request.url, QUrl(QStringLiteral("omacalendar://invitations")));
}

void AppControllerTest::startupArgumentsRouteLocalIcsFiles() {
  QTemporaryFile file(m_xdgRoot.filePath(QStringLiteral("calendar-XXXXXX.ICS")));
  QVERIFY(file.open());
  QCOMPARE(file.write("BEGIN:VCALENDAR\r\nEND:VCALENDAR\r\n"), 32);
  QVERIFY(file.flush());

  StartupRequest request = startupRequestFromArguments(
      {QStringLiteral("omacalendar"), QUrl::fromLocalFile(file.fileName()).toString()});
  QVERIFY(request.type == StartupRequestType::IcsImport);
  QCOMPARE(request.url.toLocalFile(), QFileInfo(file.fileName()).canonicalFilePath());

  request =
      startupRequestFromArguments({QStringLiteral("omacalendar"), file.fileName()});
  QVERIFY(request.type == StartupRequestType::IcsImport);
  QCOMPARE(request.url.toLocalFile(), QFileInfo(file.fileName()).canonicalFilePath());
}

void AppControllerTest::startupArgumentsRejectUnsafeImportTargets() {
  QTemporaryFile wrongExtension(
      m_xdgRoot.filePath(QStringLiteral("calendar-XXXXXX.txt")));
  QVERIFY(wrongExtension.open());
  wrongExtension.write("BEGIN:VCALENDAR\r\nEND:VCALENDAR\r\n");
  QVERIFY(wrongExtension.flush());

  const QString missingPath = m_xdgRoot.filePath(QStringLiteral("does-not-exist.ics"));
  const QList<QStringList> rejectedArguments{
      {QStringLiteral("omacalendar"),
       QStringLiteral("https://calendar.example.test/events.ics")},
      {QStringLiteral("omacalendar"),
       QUrl::fromLocalFile(wrongExtension.fileName()).toString()},
      {QStringLiteral("omacalendar"), QUrl::fromLocalFile(missingPath).toString()},
      {QStringLiteral("omacalendar"), QStringLiteral("file://remote/events.ics")},
      {QStringLiteral("omacalendar"), QStringLiteral("file:///%ZZ.ics")},
  };

  for (const QStringList& arguments : rejectedArguments) {
    const StartupRequest request = startupRequestFromArguments(arguments);
    QVERIFY2(request.type == StartupRequestType::None,
             qPrintable(arguments.constLast()));
    QVERIFY(!request.url.isValid());
  }
}

void AppControllerTest::webcalArgumentBecomesSubscribeRequest() {
  for (const QString& link :
       {QStringLiteral("webcal://calendar.example.test/team.ics"),
        QStringLiteral("webcals://calendar.example.test/team.ics?token=abc"),
        QStringLiteral("WEBCAL://calendar.example.test/holidays")}) {
    const StartupRequest request =
        startupRequestFromArguments({QStringLiteral("omacalendar"), link});
    QVERIFY2(request.type == StartupRequestType::IcsSubscribe, qPrintable(link));
    QCOMPARE(request.url, QUrl(link));
  }

  // The controller only asks the UI to show the prefilled form.
  AppController controller;
  QSignalSpy subscribeSpy(&controller, &AppController::openIcsSubscriptionRequested);
  QSignalSpy importSpy(&controller, &AppController::openIcsImportRequested);
  controller.handleStartupRequest(startupRequestFromArguments(
      {QStringLiteral("omacalendar"),
       QStringLiteral("webcal://calendar.example.test/team.ics")}));
  QCOMPARE(subscribeSpy.count(), 1);
  QCOMPARE(subscribeSpy.constFirst().constFirst().toUrl(),
           QUrl(QStringLiteral("webcal://calendar.example.test/team.ics")));
  QCOMPARE(importSpy.count(), 0);

  // Links without a host or with embedded credentials are refused.
  for (const QString& link : {QStringLiteral("webcal:///team.ics"),
                              QStringLiteral("webcal://user:secret@example.test/a"),
                              QStringLiteral("webcal://exa mple.test/a")}) {
    const StartupRequest request =
        startupRequestFromArguments({QStringLiteral("omacalendar"), link});
    QVERIFY2(request.type == StartupRequestType::None, qPrintable(link));
  }
  controller.handleIcsSubscribeLink(QUrl(QStringLiteral("https://example.test/a.ics")));
  QCOMPARE(subscribeSpy.count(), 1);
  QCOMPARE(controller.lastError(),
           QStringLiteral("Only a webcal:// or webcals:// link can be subscribed to"));
}

void AppControllerTest::httpsArgumentIsNotASubscribeRequest() {
  for (const QString& link :
       {QStringLiteral("https://calendar.example.test/team.ics"),
        QStringLiteral("http://calendar.example.test/team.ics"),
        QStringLiteral("feed://calendar.example.test/team.ics")}) {
    const StartupRequest request =
        startupRequestFromArguments({QStringLiteral("omacalendar"), link});
    QVERIFY2(request.type == StartupRequestType::None, qPrintable(link));
    QVERIFY(!request.url.isValid());
  }
}

void AppControllerTest::forwardedWebcalReachesPrimary() {
  ApplicationInstance primary;
  QVERIFY(primary.claimPrimary());
  AppController controller;
  connect(&primary, &ApplicationInstance::activationRequested, &controller,
          [&controller](const QString& argument) {
            controller.handleStartupRequest(
                startupRequestFromArguments({QStringLiteral("omacalendar"), argument}));
          });
  QSignalSpy subscribeSpy(&controller, &AppController::openIcsSubscriptionRequested);

  const QUrl link(
      QStringLiteral("webcals://calendar.example.test/team.ics?token=a%20b"));
  const StartupRequest request = startupRequestFromArguments(
      {QStringLiteral("omacalendar"), link.toString(QUrl::FullyEncoded)});
  QVERIFY(request.type == StartupRequestType::IcsSubscribe);
  // The secondary blocks until the primary acknowledges, so it runs on another
  // thread while this one serves the primary's socket.
  std::atomic<int> forwarded{-1};
  std::thread secondaryThread([&forwarded, &request]() {
    ApplicationInstance secondary;
    forwarded =
        secondary.forwardToPrimary(request.url.toString(QUrl::FullyEncoded)) ? 1 : 0;
  });
  QTRY_COMPARE(subscribeSpy.count(), 1);
  secondaryThread.join();
  QCOMPARE(forwarded.load(), 1);
  QCOMPARE(subscribeSpy.constFirst().constFirst().toUrl(), link);
}

void AppControllerTest::controllerDispatchesValidatedIcsFile() {
  QTemporaryFile file(m_xdgRoot.filePath(QStringLiteral("calendar-XXXXXX.ics")));
  QVERIFY(file.open());
  file.write("BEGIN:VCALENDAR\r\nEND:VCALENDAR\r\n");
  QVERIFY(file.flush());

  AppController controller;
  QSignalSpy importSpy(&controller, &AppController::openIcsImportRequested);
  controller.handleIcsImportFile(QUrl::fromLocalFile(file.fileName()));
  QCOMPARE(importSpy.count(), 1);
  QCOMPARE(importSpy.constFirst().constFirst().toUrl().toLocalFile(),
           QFileInfo(file.fileName()).canonicalFilePath());

  controller.handleIcsImportFile(
      QUrl(QStringLiteral("https://calendar.example.test/events.ics")));
  QCOMPARE(importSpy.count(), 1);
  QCOMPARE(controller.lastError(),
           QStringLiteral("Only a readable local .ics file can be imported"));
}

void AppControllerTest::applicationInstanceRoutesActivation() {
  ApplicationInstance instance;
  QSignalSpy activationSpy(&instance, &ApplicationInstance::activationRequested);
  const QString deepLink = QStringLiteral("omacalendar://settings/accounts");
  QVERIFY(instance.activate(deepLink));
  QCOMPARE(activationSpy.count(), 1);
  QCOMPARE(activationSpy.constFirst().constFirst().toString(), deepLink);
}

void AppControllerTest::applicationInstanceAllowsOnePrimary() {
  ApplicationInstance primary;
  ApplicationInstance secondary;
  QVERIFY(primary.claimPrimary());
  QVERIFY(!secondary.claimPrimary());
}

void AppControllerTest::fallbackRuntimeDirectoryMustBePrivate() {
  QTemporaryDir temporary(QStringLiteral("/tmp/omac-runtime-XXXXXX"));
  QVERIFY(temporary.isValid());
  const QByteArray originalRuntime = qgetenv("XDG_RUNTIME_DIR");
  const QByteArray originalTemp = qgetenv("TMPDIR");
  const auto restore = qScopeGuard([&]() {
    originalRuntime.isNull() ? qunsetenv("XDG_RUNTIME_DIR")
                             : qputenv("XDG_RUNTIME_DIR", originalRuntime);
    originalTemp.isNull() ? qunsetenv("TMPDIR") : qputenv("TMPDIR", originalTemp);
  });
  qunsetenv("XDG_RUNTIME_DIR");
  qputenv("TMPDIR", temporary.path().toUtf8());
  if (!paths::runtimeDirectory().startsWith(temporary.path())) {
    QSKIP("Qt does not use TMPDIR for its temporary path on this platform");
  }
  const QString fallback = paths::runtimeDirectory();
  QVERIFY(QDir().mkpath(fallback));
  QVERIFY(QFile::setPermissions(fallback,
                                QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                    QFileDevice::ExeOwner | QFileDevice::ReadOther |
                                    QFileDevice::WriteOther | QFileDevice::ExeOther));
  ApplicationInstance unsafe;
  QVERIFY(!unsafe.claimPrimary());
  QVERIFY(!unsafe.forwardToPrimary(QStringLiteral("omacalendar://settings")));

  QVERIFY(QDir().rmdir(fallback));
  QVERIFY(QFile::link(temporary.path(), fallback));
  ApplicationInstance linked;
  QVERIFY(!linked.claimPrimary());
  QVERIFY(!linked.forwardToPrimary(QStringLiteral("omacalendar://settings")));
  QVERIFY(QFile::remove(fallback));

  ApplicationInstance primary;
  QVERIFY(primary.claimPrimary());
  ApplicationInstance secondary;
  QVERIFY(!secondary.claimPrimary());
}

int main(int argc, char* argv[]) {
  QCoreApplication application(argc, argv);
  if (application.arguments().contains(
          QStringLiteral("--hold-flatpak-activation-lock"))) {
    ApplicationInstance instance;
    if (!instance.claimPrimary()) {
      return 2;
    }
    QTextStream(stdout) << "ready" << Qt::endl;
    return application.exec();
  }
  AppControllerTest test;
  return QTest::qExec(&test, argc, argv);
}

void AppControllerTest::rangeLoadingFollowsEveryEventPage() {
  // More events than one daemon page holds: the controller must keep reading
  // instead of showing only the first page.
  constexpr int kEvents = 2 * FakeDaemon::kPageCap + 3;
  FakeDaemon daemon(kEvents);
  QVERIFY(daemon.listen());
  AppController controller;
  QTRY_VERIFY(controller.connected());

  controller.loadRange(QDate(2026, 1, 1), QDate(2026, 12, 31));
  const QString prefix = QStringLiteral("2026-01-01");
  QTRY_COMPARE(controller.eventsModel()->rowCount(), kEvents);
  const QVariantList events = controller.events();
  QCOMPARE(events.size(), kEvents);
  QSet<QString> ids;
  for (const QVariant& event : events) {
    const QString id = event.toMap().value(QStringLiteral("id")).toString();
    QVERIFY2(id.startsWith(prefix), qPrintable(id));
    ids.insert(id);
  }
  QCOMPARE(ids.size(), kEvents);

  QList<int> offsets;
  for (const QJsonObject& request : daemon.eventListRequests()) {
    if (request.value(QStringLiteral("start")).toString().startsWith(prefix)) {
      offsets.append(request.value(QStringLiteral("offset")).toInt());
      QVERIFY(request.value(QStringLiteral("limit")).toInt() >= FakeDaemon::kPageCap);
    }
  }
  QCOMPARE(offsets, (QList<int>{0, FakeDaemon::kPageCap, 2 * FakeDaemon::kPageCap}));
}

void AppControllerTest::staleRangePagesAreDiscarded() {
  constexpr int kEvents = FakeDaemon::kPageCap + 10;
  FakeDaemon daemon(kEvents);
  QVERIFY(daemon.listen());
  AppController controller;
  QTRY_VERIFY(controller.connected());
  // Calendar scope must be known before an event request can be sent.
  QTRY_VERIFY(!daemon.eventListRequests().isEmpty());

  // The first range is superseded before its first page arrives. Neither its
  // pages nor its follow-up requests may reach the model.
  controller.loadRange(QDate(2026, 3, 1), QDate(2026, 3, 31));
  controller.loadRange(QDate(2026, 5, 1), QDate(2026, 5, 31));
  const QString current = QStringLiteral("2026-05-01");
  QTRY_COMPARE(controller.eventsModel()->rowCount(), kEvents);
  QTRY_VERIFY(!controller.events().isEmpty() && controller.events()
                                                    .constFirst()
                                                    .toMap()
                                                    .value(QStringLiteral("id"))
                                                    .toString()
                                                    .startsWith(current));
  for (const QVariant& event : controller.events()) {
    const QString id = event.toMap().value(QStringLiteral("id")).toString();
    QVERIFY2(id.startsWith(current), qPrintable(id));
  }
  int supersededPages = 0;
  for (const QJsonObject& request : daemon.eventListRequests()) {
    if (request.value(QStringLiteral("start"))
            .toString()
            .startsWith(QStringLiteral("2026-03-01"))) {
      ++supersededPages;
    }
  }
  QCOMPARE(supersededPages, 1);
}

void AppControllerTest::oversizedRangePagesAreRequestedInSmallerPages() {
  // Large events can make a full page exceed the IPC frame limit. The
  // controller must shrink its pages instead of abandoning the range.
  constexpr int kEvents = 2 * FakeDaemon::kPageCap + 3;
  constexpr int kMaxEventsPerResponse = 120;
  FakeDaemon daemon(kEvents, kMaxEventsPerResponse);
  QVERIFY(daemon.listen());
  AppController controller;
  QTRY_VERIFY(controller.connected());

  controller.loadRange(QDate(2026, 1, 1), QDate(2026, 12, 31));
  const QString prefix = QStringLiteral("2026-01-01");
  QTRY_COMPARE(controller.eventsModel()->rowCount(), kEvents);
  QSet<QString> ids;
  for (const QVariant& event : controller.events()) {
    const QString id = event.toMap().value(QStringLiteral("id")).toString();
    QVERIFY2(id.startsWith(prefix), qPrintable(id));
    ids.insert(id);
  }
  QCOMPARE(ids.size(), kEvents);
  QVERIFY2(controller.lastError().isEmpty(), qPrintable(controller.lastError()));

  QList<int> limits;
  for (const QJsonObject& request : daemon.eventListRequests()) {
    if (request.value(QStringLiteral("start")).toString().startsWith(prefix)) {
      limits.append(request.value(QStringLiteral("limit")).toInt());
    }
  }
  // 500 → 250 → 125 are rejected; 62-event pages then cover the range.
  QCOMPARE(limits.mid(0, 4), (QList<int>{500, 250, 125, 62}));
  QVERIFY(limits.size() > 4);
  for (int index = 3; index < limits.size(); ++index) {
    QCOMPARE(limits.at(index), 62);
  }
}

void AppControllerTest::requestsOnlyVisibleCalendars() {
  FakeDaemon daemon(3);
  QVERIFY(daemon.listen());
  AppController controller;
  QTRY_VERIFY(controller.connected());
  QTRY_VERIFY(!daemon.eventListRequests().isEmpty());
  QCOMPARE(daemon.eventListRequests()
               .constLast()
               .value(QStringLiteral("calendarIds"))
               .toArray(),
           (QJsonArray{QStringLiteral("local-default"), QStringLiteral("secondary")}));
  const qsizetype beforeHide = daemon.eventListRequests().size();
  controller.setCalendarVisibility(QStringLiteral("secondary"), false);
  QTRY_VERIFY(daemon.eventListRequests().size() > beforeHide);
  QCOMPARE(daemon.eventListRequests()
               .constLast()
               .value(QStringLiteral("calendarIds"))
               .toArray(),
           QJsonArray{QStringLiteral("local-default")});

  controller.setCalendarVisibility(QStringLiteral("local-default"), false);
  QTRY_COMPARE(controller.eventsModel()->rowCount(), 0);
  const qsizetype beforeEmptyRange = daemon.eventListRequests().size();
  controller.loadRange(QDate(2026, 5, 1), QDate(2026, 5, 31));
  QCOMPARE(daemon.eventListRequests().size(), beforeEmptyRange);

  controller.setCalendarVisibility(QStringLiteral("secondary"), true);
  QTRY_VERIFY(daemon.eventListRequests().size() > beforeEmptyRange);
  QCOMPARE(daemon.eventListRequests()
               .constLast()
               .value(QStringLiteral("calendarIds"))
               .toArray(),
           QJsonArray{QStringLiteral("secondary")});
  QTRY_COMPARE(controller.eventsModel()->rowCount(), 3);
  const qsizetype beforeActiveSet = daemon.eventListRequests().size();
  controller.activateCalendarSet(QStringLiteral("focus"));
  QTRY_COMPARE(controller.activeCalendarSetId(), QStringLiteral("focus"));
  QTRY_COMPARE(controller.eventsModel()->rowCount(), 0);
  QCOMPARE(daemon.eventListRequests().size(), beforeActiveSet);
  controller.setCalendarVisibility(QStringLiteral("local-default"), true);
  QTRY_VERIFY(daemon.eventListRequests().size() > beforeActiveSet);
  QCOMPARE(daemon.eventListRequests()
               .constLast()
               .value(QStringLiteral("calendarIds"))
               .toArray(),
           QJsonArray{QStringLiteral("local-default")});
}

namespace {

// Waits past the controller's refresh debounce and any follow-up requests.
QStringList settledMethods(FakeDaemon& daemon) {
  QTest::qWait(400);
  QStringList methods = daemon.methods();
  methods.sort();
  return methods;
}

}  // namespace

void AppControllerTest::notificationsReloadOnlyWhatChanged() {
  FakeDaemon daemon(3);
  QVERIFY(daemon.listen());
  AppController controller;
  QTRY_VERIFY(controller.connected());
  QTRY_VERIFY(daemon.methods().contains(QStringLiteral("events.list")));
  settledMethods(daemon);

  daemon.clearMethods();
  daemon.broadcast(QStringLiteral("events.changed"));
  QCOMPARE(settledMethods(daemon), (QStringList{QStringLiteral("events.list"),
                                                QStringLiteral("invitations.list")}));

  daemon.clearMethods();
  daemon.broadcast(QStringLiteral("calendarSets.changed"));
  QCOMPARE(settledMethods(daemon), QStringList{QStringLiteral("calendarSets.list")});

  // Reminder delivery changes nothing the app presents.
  daemon.clearMethods();
  daemon.broadcast(QStringLiteral("reminders.changed"));
  QCOMPARE(settledMethods(daemon), QStringList());

  daemon.clearMethods();
  daemon.broadcast(QStringLiteral("calendars.changed"));
  QCOMPARE(settledMethods(daemon),
           (QStringList{QStringLiteral("calendarSets.list"),
                        QStringLiteral("calendars.list"), QStringLiteral("events.list"),
                        QStringLiteral("invitations.list"),
                        QStringLiteral("settings.getMany")}));

  // Notifications inside the debounce window merge into one reload.
  daemon.clearMethods();
  daemon.broadcast(QStringLiteral("events.changed"));
  daemon.broadcast(QStringLiteral("events.changed"));
  daemon.broadcast(QStringLiteral("calendarSets.changed"));
  QCOMPARE(settledMethods(daemon), (QStringList{QStringLiteral("calendarSets.list"),
                                                QStringLiteral("events.list"),
                                                QStringLiteral("invitations.list")}));
}

void AppControllerTest::activityListsLoadAndRefreshIndependently() {
  FakeDaemon daemon(0);
  daemon.setOperations(
      QJsonArray{QJsonObject{{QStringLiteral("id"), 11},
                             {QStringLiteral("state"), QStringLiteral("blocked")}}});
  daemon.setConflicts(QJsonArray{
      QJsonObject{{QStringLiteral("id"), 12},
                  {QStringLiteral("strategy"), QStringLiteral("keep_remote")}}});
  QVERIFY(daemon.listen());
  AppController controller;
  QTRY_COMPARE(controller.operationsModel()->rowCount(), 1);
  QTRY_COMPARE(controller.conflictsModel()->rowCount(), 1);
  QCOMPARE(controller.operations()
               .constFirst()
               .toMap()
               .value(QStringLiteral("state"))
               .toString(),
           QStringLiteral("blocked"));
  QCOMPARE(
      controller.conflicts().constFirst().toMap().value(QStringLiteral("id")).toInt(),
      12);
  QVERIFY(daemon.subscribedTopics().contains(QStringLiteral("operations")));
  QVERIFY(daemon.subscribedTopics().contains(QStringLiteral("conflicts")));
  settledMethods(daemon);

  daemon.setOperations(
      QJsonArray{QJsonObject{{QStringLiteral("id"), 11},
                             {QStringLiteral("state"), QStringLiteral("pending")}},
                 QJsonObject{{QStringLiteral("id"), 13},
                             {QStringLiteral("state"), QStringLiteral("blocked")}}});
  daemon.clearMethods();
  daemon.broadcast(QStringLiteral("operations.changed"));
  QCOMPARE(settledMethods(daemon), QStringList{QStringLiteral("outbox.list")});
  QCOMPARE(controller.operationsModel()->rowCount(), 2);
  QCOMPARE(controller.operations()
               .constFirst()
               .toMap()
               .value(QStringLiteral("state"))
               .toString(),
           QStringLiteral("pending"));
  QCOMPARE(controller.conflictsModel()->rowCount(), 1);

  daemon.setConflicts({});
  daemon.clearMethods();
  daemon.broadcast(QStringLiteral("conflicts.changed"));
  QCOMPARE(settledMethods(daemon), QStringList{QStringLiteral("conflicts.list")});
  QCOMPARE(controller.conflictsModel()->rowCount(), 0);
  QCOMPARE(controller.operationsModel()->rowCount(), 2);
}

void AppControllerTest::preferencesLoadInOneRequest() {
  FakeDaemon daemon(0);
  daemon.setStoredSetting(QStringLiteral("timeFormat"), QStringLiteral("24h"));
  QVERIFY(daemon.listen());
  AppController controller;
  QTRY_VERIFY(controller.preferencesLoaded());
  const QStringList methods = settledMethods(daemon);
  QCOMPARE(methods.count(QStringLiteral("settings.getMany")), 1);
  QCOMPARE(methods.count(QStringLiteral("settings.get")), 0);
  QCOMPARE(controller.preferences().value(QStringLiteral("timeFormat")).toString(),
           QStringLiteral("24h"));
  QCOMPARE(controller.preferences().value(QStringLiteral("workDayStart")).toInt(), 8);
  // View preferences default to today's behaviour when unset.
  QCOMPARE(controller.preferences().value(QStringLiteral("hideWeekends")).toBool(),
           false);
  QCOMPARE(controller.preferences().value(QStringLiteral("hideDeclined")).toBool(),
           false);
  QCOMPARE(controller.preferences().value(QStringLiteral("weekViewDays")).toInt(), 7);
}

void AppControllerTest::defaultReminderPreferencesLoad() {
  FakeDaemon daemon(0);
  daemon.setStoredSetting(QStringLiteral("defaultAllDayReminderMinutes"),
                          QStringLiteral("none"));
  daemon.setStoredSetting(
      QStringLiteral("calendarDefaultReminders"),
      QJsonObject{{QStringLiteral("work"), 30},
                  {QStringLiteral("home"), QStringLiteral("none")}});
  QVERIFY(daemon.listen());
  AppController controller;
  QTRY_VERIFY(controller.preferencesLoaded());
  const QVariantMap preferences = controller.preferences();
  QCOMPARE(preferences.value(QStringLiteral("defaultReminderMinutes")).toInt(), 15);
  QCOMPARE(preferences.value(QStringLiteral("defaultAllDayReminderMinutes")).toString(),
           QStringLiteral("none"));
  const QVariantMap overrides =
      preferences.value(QStringLiteral("calendarDefaultReminders")).toMap();
  QCOMPARE(overrides.value(QStringLiteral("work")).toInt(), 30);
  QCOMPARE(overrides.value(QStringLiteral("home")).toString(), QStringLiteral("none"));
}

void AppControllerTest::preferencesFallBackWithoutGetMany() {
  FakeDaemon daemon(0);
  daemon.setSettingsGetManySupported(false);
  daemon.setStoredSetting(QStringLiteral("timeFormat"), QStringLiteral("24h"));
  QVERIFY(daemon.listen());
  AppController controller;
  QTRY_VERIFY(controller.preferencesLoaded());
  QStringList methods = settledMethods(daemon);
  QCOMPARE(methods.count(QStringLiteral("settings.getMany")), 1);
  // One fallback read per preference key.
  QCOMPARE(methods.count(QStringLiteral("settings.get")), 28);
  QCOMPARE(controller.preferences().value(QStringLiteral("timeFormat")).toString(),
           QStringLiteral("24h"));
  QVERIFY2(controller.lastError().isEmpty(), qPrintable(controller.lastError()));

  // Later reloads go straight to settings.get.
  daemon.clearMethods();
  daemon.broadcast(QStringLiteral("calendars.changed"));
  methods = settledMethods(daemon);
  QCOMPARE(methods.count(QStringLiteral("settings.getMany")), 0);
  QCOMPARE(methods.count(QStringLiteral("settings.get")), 28);
}

void AppControllerTest::contactSuggestionsAreRelayed() {
  FakeDaemon daemon(0);
  daemon.setContacts(QJsonArray{
      QJsonObject{{QStringLiteral("email"), QStringLiteral("sam@example.com")},
                  {QStringLiteral("displayName"), QStringLiteral("Sam")}}});
  QVERIFY(daemon.listen());
  AppController controller;
  QTRY_VERIFY(controller.connected());
  QSignalSpy ready(&controller, &AppController::contactSuggestionsReady);
  controller.suggestContacts(QStringLiteral("  sa "));
  QTRY_COMPARE(ready.count(), 1);
  QCOMPARE(ready.first().at(0).toString(), QStringLiteral("sa"));
  const QVariantList contacts = ready.first().at(1).toList();
  QCOMPARE(contacts.size(), 1);
  QCOMPARE(contacts.first().toMap().value(QStringLiteral("email")).toString(),
           QStringLiteral("sam@example.com"));
  // A blank prefix asks nothing.
  controller.suggestContacts(QStringLiteral("   "));
  QTest::qWait(200);
  QCOMPARE(ready.count(), 1);
}

void AppControllerTest::backupReportsThePath() {
  FakeDaemon daemon(0);
  QVERIFY(daemon.listen());
  AppController controller;
  QTRY_VERIFY(controller.connected());
  QVERIFY(controller.lastBackupPath().isEmpty());
  QSignalSpy changed(&controller, &AppController::lastBackupPathChanged);
  controller.backupDatabase();
  QTRY_COMPARE(changed.count(), 1);
  QVERIFY(daemon.methods().contains(QStringLiteral("system.backup")));
  QCOMPARE(controller.lastBackupPath(),
           QStringLiteral("/data/backups/calendar-20261113T101502Z.sqlite3"));
  QVERIFY(controller.lastError().isEmpty());
}

void AppControllerTest::quickAddTextBecomesAnEditorDraft() {
  AppController controller;
  const QVariantMap draft =
      controller.parseQuickAdd(QStringLiteral("Lunch with Sam fri 12:30 1h @ Café"));
  QCOMPARE(draft.value(QStringLiteral("title")).toString(),
           QStringLiteral("Lunch with Sam"));
  QCOMPARE(draft.value(QStringLiteral("location")).toString(), QStringLiteral("Café"));
  QCOMPARE(draft.value(QStringLiteral("startMinute")).toInt(), 12 * 60 + 30);
  QCOMPARE(draft.value(QStringLiteral("durationMinutes")).toInt(), 60);
  QCOMPARE(draft.value(QStringLiteral("allDay")).toBool(), false);
  const QDate date =
      QDate::fromString(draft.value(QStringLiteral("date")).toString(), Qt::ISODate);
  QVERIFY(date.isValid());
  QCOMPARE(date.dayOfWeek(), 5);
  QVERIFY(date >= QDate::currentDate() && date < QDate::currentDate().addDays(7));
  QVERIFY(draft.value(QStringLiteral("endDate")).toString().isEmpty());

  const QVariantMap untimed = controller.parseQuickAdd(QStringLiteral("Read"));
  QCOMPARE(untimed.value(QStringLiteral("title")).toString(), QStringLiteral("Read"));
  QVERIFY(untimed.value(QStringLiteral("date")).toString().isEmpty());
  QCOMPARE(untimed.value(QStringLiteral("startMinute")).toInt(), -1);
}

void AppControllerTest::accountSyncStatesFollowTheDaemon() {
  FakeDaemon daemon(0);
  daemon.setAccounts(
      QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("google-1")},
                             {QStringLiteral("provider"), QStringLiteral("google")}},
                 QJsonObject{{QStringLiteral("id"), QStringLiteral("local")},
                             {QStringLiteral("provider"), QStringLiteral("local")}},
                 QJsonObject{{QStringLiteral("id"), QStringLiteral("ics-1")},
                             {QStringLiteral("provider"), QStringLiteral("ics")}}});
  daemon.setSyncStatus(
      QStringLiteral("google-1"),
      {{QStringLiteral("state"), QStringLiteral("idle")},
       {QStringLiteral("lastSyncAt"), QStringLiteral("2026-09-28T09:00:00Z")}});
  // Subscriptions report their error and last success under other names.
  daemon.setSyncStatus(
      QStringLiteral("ics-1"),
      {{QStringLiteral("state"), QStringLiteral("error")},
       {QStringLiteral("errorMessage"), QStringLiteral("HTTP 404")},
       {QStringLiteral("lastSuccessAt"), QStringLiteral("2026-09-27T08:00:00Z")}});
  QVERIFY(daemon.listen());
  AppController controller;
  QTRY_COMPARE(controller.accountSyncStates().size(), 2);
  QVERIFY(!controller.accountSyncStates().contains(QStringLiteral("local")));
  const QVariantMap google =
      controller.accountSyncStates().value(QStringLiteral("google-1")).toMap();
  QCOMPARE(google.value(QStringLiteral("state")).toString(), QStringLiteral("idle"));
  QCOMPARE(google.value(QStringLiteral("lastSyncAt")).toString(),
           QStringLiteral("2026-09-28T09:00:00Z"));
  const QVariantMap ics =
      controller.accountSyncStates().value(QStringLiteral("ics-1")).toMap();
  QCOMPARE(ics.value(QStringLiteral("message")).toString(), QStringLiteral("HTTP 404"));
  QCOMPARE(ics.value(QStringLiteral("lastSyncAt")).toString(),
           QStringLiteral("2026-09-27T08:00:00Z"));

  QSignalSpy changed(&controller, &AppController::accountSyncStatesChanged);
  daemon.broadcast(
      QStringLiteral("sync.statusChanged"),
      {{QStringLiteral("accountId"), QStringLiteral("google-1")},
       {QStringLiteral("status"),
        QJsonObject{
            {QStringLiteral("state"), QStringLiteral("reauthorization_required")},
            {QStringLiteral("message"), QStringLiteral("Sign in again")}}}});
  QTRY_COMPARE(changed.count(), 1);
  QCOMPARE(controller.accountSyncStates()
               .value(QStringLiteral("google-1"))
               .toMap()
               .value(QStringLiteral("state"))
               .toString(),
           QStringLiteral("reauthorization_required"));
  QVERIFY(controller.statusText() != QStringLiteral("Calendar is up to date locally"));
}

void AppControllerTest::undoAndRedoWalkTheHistory() {
  FakeDaemon daemon(1);
  QVERIFY(daemon.listen());
  AppController controller;
  controller.loadRange(QDate(2026, 9, 1), QDate(2026, 10, 1));
  QTRY_COMPARE(controller.events().size(), 1);
  QVERIFY(!controller.canUndo());
  QSignalSpy completed(&controller, &AppController::mutationCompleted);
  const auto last = [&daemon]() { return daemon.mutations().last(); };
  const auto mutationCount = [&daemon]() { return daemon.mutations().size(); };

  // An edit is undone by saving the prior state over the new revision and
  // redone by saving the edit again.
  QVariantMap edited = controller.events().first().toMap();
  const QString eventId = edited.value(QStringLiteral("id")).toString();
  const QString original = edited.value(QStringLiteral("summary")).toString();
  edited.insert(QStringLiteral("summary"), QStringLiteral("Renamed"));
  edited.insert(QStringLiteral("localRevision"), 3);
  controller.saveEvent(edited, {});
  QTRY_VERIFY(controller.canUndo());
  QCOMPARE(completed.count(), 1);
  QCOMPARE(completed.first().at(1).toBool(), true);

  controller.undo();
  QTRY_COMPARE(mutationCount(), 2);
  QCOMPARE(last().first, QStringLiteral("events.update"));
  QCOMPARE(last().second.value("event").toObject().value("summary").toString(),
           original);
  QCOMPARE(last().second.value("expectedLocalRevision").toInt(), 11);
  QTRY_VERIFY(controller.canRedo());
  QVERIFY(!controller.canUndo());
  QCOMPARE(completed.count(), 1);

  controller.redo();
  QTRY_COMPARE(mutationCount(), 3);
  QCOMPARE(last().second.value("event").toObject().value("summary").toString(),
           QStringLiteral("Renamed"));
  QCOMPARE(last().second.value("expectedLocalRevision").toInt(), 12);
  QTRY_VERIFY(controller.canUndo());
  QVERIFY(!controller.canRedo());

  // A delete is undone with the daemon's token and redone by deleting the
  // restored event.
  controller.requestDeleteEvent(eventId, {});
  QTRY_COMPARE(mutationCount(), 4);
  QTRY_COMPARE(completed.count(), 2);
  QCOMPARE(completed.last().at(0).toString(), QStringLiteral("Event deleted"));
  controller.undo();
  QTRY_COMPARE(mutationCount(), 5);
  QCOMPARE(last().first, QStringLiteral("events.undo"));
  QCOMPARE(last().second.value("undoToken").toString(), QStringLiteral("token-4"));
  QTRY_VERIFY(controller.canRedo());
  controller.redo();
  QTRY_COMPARE(mutationCount(), 6);
  QCOMPARE(last().first, QStringLiteral("events.remove"));
  QCOMPARE(last().second.value("eventRef").toObject().value("eventId").toString(),
           QStringLiteral("restored"));
  QCOMPARE(last().second.value("expectedLocalRevision").toInt(), 70);
  // One step at a time: the next undo waits for this redo to finish.
  QTRY_VERIFY(!controller.canRedo());

  // A new change drops the redo steps; undoing a create deletes it.
  controller.undo();
  QTRY_COMPARE(mutationCount(), 7);
  QTRY_VERIFY(controller.canRedo());
  controller.saveEvent({{QStringLiteral("calendarId"), QStringLiteral("local-default")},
                        {QStringLiteral("summary"), QStringLiteral("New")}},
                       {});
  QTRY_COMPARE(mutationCount(), 8);
  QTRY_VERIFY(!controller.canRedo());
  controller.undo();
  QTRY_COMPARE(mutationCount(), 9);
  QCOMPARE(last().first, QStringLiteral("events.remove"));
  QCOMPARE(last().second.value("eventRef").toObject().value("eventId").toString(),
           QStringLiteral("created-8"));
}

void AppControllerTest::secondaryTimeLabelsFollowBothZones() {
  FakeDaemon daemon(0);
  daemon.setStoredSetting(QStringLiteral("displayTimeZone"),
                          QStringLiteral("America/New_York"));
  QVERIFY(daemon.listen());
  AppController controller;
  QTRY_VERIFY(controller.preferencesLoaded());
  const auto hour = [](const QVariantMap& labels, const int index) {
    return labels.value(QStringLiteral("hours")).toList().at(index).toMap();
  };

  // New York moves its clocks on March 8, 2026 and London on March 29, so
  // 09:00 in New York is 14:00 in London before the 8th and 13:00 after.
  const QVariantMap winter = controller.secondaryTimeLabels(
      QStringLiteral("2026-03-02"), QStringLiteral("Europe/London"));
  QCOMPARE(hour(winter, 9).value(QStringLiteral("minute")).toInt(), 14 * 60);
  const QVariantMap between = controller.secondaryTimeLabels(
      QStringLiteral("2026-03-09"), QStringLiteral("Europe/London"));
  QCOMPARE(hour(between, 9).value(QStringLiteral("minute")).toInt(), 13 * 60);
  QCOMPARE(between.value(QStringLiteral("label")).toString(), QStringLiteral("London"));

  // Half-hour offsets keep their minutes, and late hours fall on the next
  // day there.
  const QVariantMap kolkata = controller.secondaryTimeLabels(
      QStringLiteral("2026-09-28"), QStringLiteral("Asia/Kolkata"));
  QCOMPARE(kolkata.value(QStringLiteral("hours")).toList().size(), 25);
  QCOMPARE(hour(kolkata, 9).value(QStringLiteral("minute")).toInt(), 18 * 60 + 30);
  QCOMPARE(hour(kolkata, 9).value(QStringLiteral("dayOffset")).toInt(), 0);
  QCOMPARE(hour(kolkata, 20).value(QStringLiteral("minute")).toInt(), 5 * 60 + 30);
  QCOMPARE(hour(kolkata, 20).value(QStringLiteral("dayOffset")).toInt(), 1);
  QCOMPARE(kolkata.value(QStringLiteral("offsetLabel")).toString(),
           QStringLiteral("UTC+5:30"));

  QVERIFY(controller
              .secondaryTimeLabels(QStringLiteral("2026-09-28"),
                                   QStringLiteral("Not/AZone"))
              .isEmpty());
}

void AppControllerTest::windowActivityReachesTheDaemon() {
  FakeDaemon daemon(0);
  QVERIFY(daemon.listen());
  AppController controller;
  QTRY_VERIFY(controller.connected());
  const auto interactiveRequests = [&daemon]() {
    QList<bool> values;
    for (const auto& request : daemon.mutations()) {
      if (request.first == QStringLiteral("sync.setInteractive")) {
        values.append(request.second.value(QStringLiteral("interactive")).toBool());
      }
    }
    return values;
  };
  controller.setInteractive(true);
  QTRY_COMPARE(interactiveRequests(), QList<bool>{true});
  // Only changes are sent; the renewal timer repeats "true" later.
  controller.setInteractive(true);
  controller.setInteractive(false);
  QTRY_COMPARE(interactiveRequests(), (QList<bool>{true, false}));
}

void AppControllerTest::failedUndoStaysAvailable() {
  FakeDaemon daemon(1);
  QVERIFY(daemon.listen());
  AppController controller;
  controller.loadRange(QDate(2026, 9, 1), QDate(2026, 10, 1));
  QTRY_COMPARE(controller.events().size(), 1);
  QVariantMap edited = controller.events().first().toMap();
  edited.insert(QStringLiteral("summary"), QStringLiteral("Renamed"));
  edited.insert(QStringLiteral("localRevision"), 3);
  controller.saveEvent(edited, {});
  QTRY_VERIFY(controller.canUndo());

  // A rejected undo leaves the step in place to try again.
  daemon.setFailingMethod(QStringLiteral("events.update"));
  controller.undo();
  QTRY_COMPARE(daemon.mutations().size(), 2);
  QTRY_VERIFY(!controller.lastError().isEmpty());
  QVERIFY(controller.canUndo());
  QVERIFY(!controller.canRedo());

  daemon.setFailingMethod({});
  controller.undo();
  QTRY_COMPARE(daemon.mutations().size(), 3);
  QTRY_VERIFY(controller.canRedo());
  QVERIFY(!controller.canUndo());
}

void AppControllerTest::guestOnlySearchReachesTheDaemon() {
  FakeDaemon daemon(0);
  QVERIFY(daemon.listen());
  AppController controller;
  QTRY_VERIFY(controller.connected());
  controller.searchEvents(QString(),
                          {{QStringLiteral("attendee"), QStringLiteral("sam")}});
  QTRY_COMPARE(daemon.mutations().size(), 1);
  QCOMPARE(daemon.mutations().first().first, QStringLiteral("events.search"));
  QCOMPARE(daemon.mutations().first().second.value("attendee").toString(),
           QStringLiteral("sam"));
}

void AppControllerTest::freeBusyAnswersMergeAndFindASlot() {
  FakeDaemon daemon(0);
  QVERIFY(daemon.listen());
  AppController controller;
  QTRY_VERIFY(controller.connected());
  QSignalSpy changed(&controller, &AppController::freeBusyChanged);
  controller.queryFreeBusy(QStringLiteral("2026-09-28T00:00:00.000Z"),
                           QStringLiteral("2026-10-05T00:00:00.000Z"),
                           {QStringLiteral("sam@example.com")},
                           QStringLiteral("calendar-1"), QStringLiteral("event-1"), {});
  QTRY_COMPARE(changed.count(), 1);
  const QJsonObject request = daemon.mutations().first().second;
  QCOMPARE(request.value("excludeEventId").toString(), QStringLiteral("event-1"));
  QCOMPARE(request.value("calendarId").toString(), QStringLiteral("calendar-1"));
  QCOMPARE(controller.freeBusy().value(QStringLiteral("pending")).toList().size(), 1);

  // A later answer for another request is ignored; this one merges in.
  daemon.broadcast(QStringLiteral("events.freeBusy"),
                   {{QStringLiteral("requestId"), QStringLiteral("other")},
                    {QStringLiteral("attendees"), QJsonObject{}}});
  daemon.broadcast(
      QStringLiteral("events.freeBusy"),
      {{QStringLiteral("requestId"), QStringLiteral("request-1")},
       {QStringLiteral("attendees"),
        QJsonObject{
            {QStringLiteral("sam@example.com"),
             QJsonArray{QJsonObject{
                 {QStringLiteral("start"), QStringLiteral("2026-09-28T10:00:00.000Z")},
                 {QStringLiteral("end"),
                  QStringLiteral("2026-09-28T11:00:00.000Z")}}}}}},
       {QStringLiteral("unavailable"), QJsonArray{}}});
  QTRY_COMPARE(changed.count(), 2);
  const QVariantMap merged = controller.freeBusy();
  QVERIFY(merged.value(QStringLiteral("pending")).toList().isEmpty());
  const QVariantList samBusy = merged.value(QStringLiteral("attendees"))
                                   .toMap()
                                   .value(QStringLiteral("sam@example.com"))
                                   .toList();
  QCOMPARE(samBusy.size(), 1);

  // You are busy 09:00-10:00 and Sam 10:00-11:00: the next free hour in
  // Berlin working hours (08:00-18:00, UTC+2) starts at 11:00 UTC.
  QVariantList busy = merged.value(QStringLiteral("self")).toList();
  busy.append(samBusy);
  QCOMPARE(controller.nextFreeSlot(busy, QStringLiteral("2026-09-28T09:00:00.000Z"), 60,
                                   8, 18, QStringLiteral("2026-10-05T00:00:00.000Z"),
                                   QStringLiteral("Europe/Berlin")),
           QStringLiteral("2026-09-28T11:00:00.000Z"));
  // With no room before the horizon there is no slot.
  QVERIFY(controller
              .nextFreeSlot(busy, QStringLiteral("2026-09-28T09:00:00.000Z"), 60, 8, 18,
                            QStringLiteral("2026-09-28T11:30:00.000Z"),
                            QStringLiteral("Europe/Berlin"))
              .isEmpty());
}

void AppControllerTest::remindersLazyLoadIcsAndTaskListActions() {
  FakeDaemon daemon(0);
  QVERIFY(daemon.listen());
  AppController controller;
  QTRY_VERIFY(controller.connected());
  settledMethods(daemon);

  // Before opening Reminders tab, reminders.changed triggers zero IPC calls.
  daemon.clearMethods();
  daemon.broadcast(QStringLiteral("reminders.changed"));
  QCOMPARE(settledMethods(daemon), QStringList());

  QSignalSpy remSpy(&controller, &AppController::remindersChanged);
  controller.loadReminders();
  QTRY_COMPARE(remSpy.count(), 1);
  QCOMPARE(controller.reminders().size(), 1);

  // After opening Reminders tab, reminders.changed reloads reminders.
  daemon.clearMethods();
  daemon.broadcast(QStringLiteral("reminders.changed"));
  QCOMPARE(settledMethods(daemon), QStringList{QStringLiteral("reminders.list")});

  controller.snoozeReminder(91, 15, QStringLiteral("task"));
  controller.dismissReminder(91, QStringLiteral("task"));
  QSignalSpy icsSpy(&controller, &AppController::icsSubscriptionsChanged);
  controller.loadIcsSubscriptions();
  QTRY_COMPARE(icsSpy.count(), 1);
  QVERIFY(controller.icsSubscriptions().contains(QStringLiteral("ics-1")));
  controller.updateIcsSubscription(
      {{QStringLiteral("accountId"), QStringLiteral("ics-1")},
       {QStringLiteral("displayName"), QStringLiteral("Updated")}});
  controller.upsertLocalTaskList({{QStringLiteral("name"), QStringLiteral("Work")}});
  controller.removeLocalTaskList(QStringLiteral("custom-1"));
  controller.moveTask(QStringLiteral("t1"), QStringLiteral("custom-1"));
  QTRY_VERIFY(daemon.mutations().size() >= 6);
}

void AppControllerTest::deepLinksRouteNewSectionsAndActions() {
  AppController controller;
  QSignalSpy sectionSpy(&controller, &AppController::openSectionRequested);
  QSignalSpy quickAddSpy(&controller, &AppController::openQuickAddRequested);
  QSignalSpy searchSpy(&controller, &AppController::openSearchRequested);
  QSignalSpy dateSpy(&controller, &AppController::openDateRequested);
  QSignalSpy viewSpy(&controller, &AppController::openViewRequested);

  controller.handleDeepLink(QUrl(QStringLiteral("omacalendar://quick-add")));
  controller.handleDeepLink(QUrl(QStringLiteral("omacalendar://tasks")));
  controller.handleDeepLink(QUrl(QStringLiteral("omacalendar://reminders")));
  controller.handleDeepLink(QUrl(QStringLiteral("omacalendar://date/2027-03-15")));
  controller.handleDeepLink(QUrl(QStringLiteral("omacalendar://date/today")));
  controller.handleDeepLink(QUrl(QStringLiteral("omacalendar://search?q=dentist")));
  controller.handleDeepLink(QUrl(QStringLiteral("omacalendar://view/week")));

  QCOMPARE(quickAddSpy.count(), 1);
  QCOMPARE(sectionSpy.count(), 2);
  QCOMPARE(sectionSpy.at(0).at(0).toString(), QStringLiteral("tasks"));
  QCOMPARE(sectionSpy.at(1).at(0).toString(), QStringLiteral("reminders"));
  QCOMPARE(dateSpy.count(), 2);
  QCOMPARE(dateSpy.at(0).at(0).toDate(), QDate(2027, 3, 15));
  QCOMPARE(dateSpy.at(1).at(0).toDate(), QDate::currentDate());
  QCOMPARE(searchSpy.count(), 1);
  QCOMPARE(searchSpy.at(0).at(0).toString(), QStringLiteral("dentist"));
  QCOMPARE(viewSpy.count(), 1);
  QCOMPARE(viewSpy.at(0).at(0).toString(), QStringLiteral("week"));

  controller.handleDeepLink(QUrl(QStringLiteral("omacalendar://date/bad")));
  QVERIFY(!controller.lastError().isEmpty());
  controller.handleDeepLink(QUrl(QStringLiteral("omacalendar://view/bad")));
  QVERIFY(!controller.lastError().isEmpty());
  QCOMPARE(dateSpy.count(), 2);
  QCOMPARE(viewSpy.count(), 1);
}

#include "test_appcontroller.moc"
