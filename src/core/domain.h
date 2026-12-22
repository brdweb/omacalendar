#pragma once

#include <QDate>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <optional>

namespace omacalendar {

inline constexpr int kIpcProtocolMajor = 2;
inline constexpr int kIpcProtocolMinor = 3;
// The SQLite user_version this build creates and migrates to.
inline constexpr int kDatabaseSchemaVersion = 4;

enum class ProviderKind {
  Local,
  CalDav,
  Google,
  Ics,
  Unknown,
};

enum class TimeKind {
  Zoned,
  Floating,
  AllDay,
};

enum class OutboxOperation {
  Create,
  Update,
  Move,
  Remove,
};

enum class OutboxState {
  Pending,
  Sending,
  RetryWait,
  Blocked,
  Done,
};

struct Account {
  QString id;
  ProviderKind provider = ProviderKind::Unknown;
  QString displayName;
  QString principal;
  QString endpoint;
  bool enabled = true;
  QString authStatus = QStringLiteral("not_configured");
  QDateTime createdAt;
  QDateTime updatedAt;
};

struct Calendar {
  QString id;
  QString accountId;
  QString remoteId;
  QString href;
  QString name;
  QString description;
  QString color = QStringLiteral("#7aa2f7");
  QString timeZone;
  bool readOnly = false;
  bool enabled = true;
  QString colorOverride;
  int position = 0;
  bool ignoreAlerts = false;
  QString etag;
  QString syncToken;
  QJsonObject capabilities;
  QDateTime lastSyncAt;
};

[[nodiscard]] bool canDeleteCalendar(const Calendar& calendar);

struct Event {
  QString id;
  QString calendarId;
  QString remoteId;
  QString uid;
  QString etag;
  QString summary;
  QString description;
  QString location;
  QString url;
  QString conferenceUrl;
  QDateTime startUtc;
  QDateTime endUtc;
  QDate startDate;
  QDate endDate;
  QString startTimeZone;
  QString endTimeZone;
  bool allDay = false;
  TimeKind timeKind = TimeKind::Zoned;
  QString status = QStringLiteral("confirmed");
  QString transparency = QStringLiteral("opaque");
  QString visibility = QStringLiteral("default");
  // "#rrggbb" when the event overrides its calendar colour; empty otherwise.
  QString color;
  QString recurrenceRule;
  QString recurrenceId;
  int sequence = 0;
  QJsonObject organizer;
  QJsonArray attendees;
  QJsonArray reminders;
  QString rawPayload;
  QString rawFormat;
  // Set by the daemon when the user asks for a new conference (Google Meet).
  // It travels only in outbox payloads and is never stored on the event row.
  QString conferenceRequestId;
  bool dirty = false;
  bool deleted = false;
  qint64 localRevision = 0;
  QString syncState = QStringLiteral("clean");
  QDateTime createdAt;
  QDateTime updatedAt;
};

struct OutboxItem {
  qint64 id = 0;
  QString accountId;
  QString calendarId;
  QString eventId;
  OutboxOperation operation = OutboxOperation::Create;
  OutboxState state = OutboxState::Pending;
  QString idempotencyKey;
  QString dependencyId;
  QString expectedRevision;
  QString recurrenceScope = QStringLiteral("series");
  QString sendUpdates = QStringLiteral("none");
  QJsonObject payload;
  int attempts = 0;
  QDateTime nextAttemptAt;
  QDateTime notBefore;
  QDateTime leaseUntil;
  QString errorCode;
  QString errorMessage;
  QDateTime createdAt;
  QDateTime updatedAt;
};

struct CalendarSet {
  QString id;
  QString name;
  bool isDefault = false;
  QString defaultCalendarId;
  QStringList calendarIds;
  QDateTime createdAt;
  QDateTime updatedAt;
};

struct Conflict {
  qint64 id = 0;
  QString eventId;
  qint64 mutationId = 0;
  QString kind = QStringLiteral("remote_changed");
  QString localRevision;
  QString remoteRevision;
  QJsonObject localSnapshot;
  QJsonObject remoteSnapshot;
  QString state = QStringLiteral("unresolved");
  qint64 resolutionRevision = 0;
  QDateTime createdAt;
  QDateTime resolvedAt;
};

struct ReminderJob {
  qint64 id = 0;
  QString eventId;
  QString occurrenceId;
  QString fingerprint;
  QDateTime fireAt;
  QDateTime snoozedUntil;
  QString state = QStringLiteral("pending");
  qint64 eventRevision = 0;
  QDateTime claimedAt;
  QDateTime leaseExpiresAt;
  QDateTime deliveredAt;
};

QString providerKindToString(ProviderKind kind);
ProviderKind providerKindFromString(const QString& value);
QString timeKindToString(TimeKind kind);
TimeKind timeKindFromString(const QString& value);
QString outboxOperationToString(OutboxOperation operation);
OutboxOperation outboxOperationFromString(const QString& value);
QString outboxStateToString(OutboxState state);
OutboxState outboxStateFromString(const QString& value);

QJsonObject toJson(const Account& account);
QJsonObject toJson(const Calendar& calendar);
QJsonObject toJson(const Event& event);
QJsonObject toJson(const OutboxItem& item);
QJsonObject toJson(const CalendarSet& set);
QJsonObject toJson(const Conflict& conflict);
QJsonObject toJson(const ReminderJob& reminder);

// Storage payloads include provider-owned metadata and are never returned over IPC.
QJsonObject toStorageJson(const Event& event);

Account accountFromJson(const QJsonObject& object);
Calendar calendarFromJson(const QJsonObject& object);
Event eventFromJson(const QJsonObject& object);

QString newUuid();
QString isoUtc(const QDateTime& value);

// A per-event colour is "#rrggbb" in lower case, or empty to use the calendar
// colour. Returns that canonical form, or std::nullopt when the value is
// neither empty nor a six-digit hex colour.
std::optional<QString> normalizedEventColor(const QString& value);

// All-day spans are stored with an exclusive end date, so a one-day event ends
// the following day. Providers may publish an inclusive end date instead, and
// SQL range predicates compare the stored end date directly, so every import
// and every write normalizes the span through this helper. A start-less or
// timed event is returned untouched.
QDate exclusiveAllDayEnd(const QDate& startDate, const QDate& endDate);
QDateTime dateTimeFromIso(const QString& value);

// Pending reminders older than this grace window are dismissed instead of
// delivered unless their occurrence is still upcoming. Shared by the due
// query and the stale sweep; changing it changes both consistently.
inline constexpr int kStaleReminderGraceSeconds = 2 * 3600;

// Bounds on reminder work. A feed or provider can publish any number of
// alarms with any offset; scheduling expands each alarm across every
// occurrence, so both the alarm count and the offset are capped before any
// job is generated.
inline constexpr int kMaximumRemindersPerEvent = 10;
// 366 days, in minutes. Offsets beyond this are clamped when scheduling and
// ignored when parsing provider alarms.
inline constexpr qint64 kMaximumReminderOffsetMinutes = 366LL * 24 * 60;
// Upper bound on pending/snoozed reminder jobs generated for one calendar.
inline constexpr int kMaximumPendingReminderJobsPerCalendar = 20000;

// Clamps a reminder offset (minutes before the start; negative means after)
// to +/-kMaximumReminderOffsetMinutes.
qint64 clampedReminderOffsetMinutes(qint64 minutes);
// The clamped relative offset of a reminder, read from a bare number or from
// an object's minutesBefore/offsetMinutes/minutes member. Empty for absolute
// ("at") reminders and for values that are not finite numbers.
std::optional<qint64> reminderOffsetMinutes(const QJsonValue& reminder);
// A stable key for a reminder's trigger ("m:<minutes>" for a relative offset,
// "a:<UTC ISO time>" for an absolute one) so alarms that would fire at the
// same instant collapse. Empty when the reminder has no usable trigger.
QString reminderTriggerKey(const QJsonValue& reminder);
// Drops reminders with duplicate or unusable triggers and keeps at most
// kMaximumRemindersPerEvent, preserving order.
QJsonArray boundedReminders(const QJsonArray& reminders);

// Canonical change-detection fingerprint for invitation notifications: a SHA-256
// over the invitation content (attendee local RSVP state excluded, attendees
// sorted). Both the daemon's reminder scheduler and the database baseline
// persistence must derive identical fingerprints for the same event.
QString invitationFingerprint(const Event& event);

// Outlook and Exchange name zones with Windows ids such as "Pacific Standard
// Time". Returns the default IANA id for such a name, or an empty string when
// |timeZone| is not a known Windows zone id.
QString ianaIdForWindowsTimeZone(const QString& timeZone);

// Validates an external web link (absolute URL with a host, HTTPS only when
// requireHttps is true) and returns its encoded string, or empty if unsafe.
[[nodiscard]] QString safeWebUrl(const QString& value, bool requireHttps = false);

// Scans plain text (a URL, location, or description) for a known video
// conferencing HTTPS link (Google Meet, Teams, Jitsi, Whereby, Zoom, Webex,
// BigBlueButton). Returns the first safe HTTPS link found, or empty.
[[nodiscard]] QString detectedMeetingUrl(const QString& text);

// RFC 5545 recurrence IDs are commonly represented in either iCalendar basic
// form (20260904T090000), ISO form, or with TZID/RANGE parameters.  Providers
// are allowed to choose any of those equivalent spellings.  These helpers
// produce a provider-neutral identity while retaining all-day and floating
// time semantics.  For zoned events an explicit TZID wins; otherwise the
// supplied event timezone is used for local-wall-time IDs.
QString canonicalRecurrenceIdentity(const QString& value, bool allDay,
                                    TimeKind timeKind = TimeKind::Zoned,
                                    const QString& timeZone = {});
bool recurrenceIdentityEqual(const QString& left, const QString& right, bool allDay,
                             TimeKind timeKind = TimeKind::Zoned,
                             const QString& timeZone = {});
bool recurrenceIdentityEqual(const Event& left, const Event& right);

}  // namespace omacalendar

Q_DECLARE_METATYPE(omacalendar::Account)
Q_DECLARE_METATYPE(omacalendar::Calendar)
Q_DECLARE_METATYPE(omacalendar::Event)
Q_DECLARE_METATYPE(omacalendar::OutboxItem)
