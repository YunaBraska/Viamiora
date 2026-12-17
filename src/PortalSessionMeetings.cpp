#include "PortalSession.hpp"
#include "PortalConfig.hpp"
#include "PortalRequest.hpp"
#include "MeetingBooking.hpp"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QUrlQuery>
#include <QFutureWatcher>
#include <QtConcurrent>

#include <algorithm>
#include <cstdlib>
#include <utility>

namespace {
QJsonObject parsePortalResponse(const QByteArray &body) {
    const auto response = QJsonDocument::fromJson(body).object();
    const auto status = response.value(QStringLiteral("status"));
    if (!status.isUndefined() && status.toString() != QStringLiteral("ok")) return {};
    return response;
}

QString numericPin(const QJsonValue &value) {
    const auto pin = value.isString() ? value.toString() : QString::number(value.toInteger(-1));
    static const QRegularExpression digits(QStringLiteral(R"(^[0-9]{4,12}\z)"));
    return digits.match(pin).hasMatch() ? pin : QString();
}

// The portal may supply the PIN separately. Reject conflicts and duplicate parameters.
QString checkedLinkPin(QString &address, const QString &expected) {
    if (address.isEmpty()) return {};
    const QUrl url(address);
    auto pins = QUrlQuery(url).allQueryItemValues(QStringLiteral("pin"));
    const auto fragment = url.fragment(QUrl::FullyEncoded);
    const auto marker = fragment.indexOf(QLatin1Char('?'));
    if (marker >= 0)
        pins += QUrlQuery(fragment.mid(marker + 1)).allQueryItemValues(QStringLiteral("pin"));
    if (pins.isEmpty()) return {};
    const auto pin = numericPin(pins.first());
    if (pins.size() == 1 && !pin.isEmpty() && (expected.isEmpty() || expected == pin)) return pin;
    address.clear();
    return {};
}
}

PortalSession::MeetingAccess PortalSession::meetingAccess(const QJsonObject &meeting) const {
    MeetingAccess access{
        m_config.safeMeetingUrl(meeting.value(QStringLiteral("full_url")).toString()),
        m_config.safeMeetingUrl(meeting.value(QStringLiteral("moderator_url")).toString()),
        numericPin(meeting.value(QStringLiteral("pin"))),
        numericPin(meeting.value(QStringLiteral("lobby_pin")))
    };
    const auto guestPin = checkedLinkPin(access.participant, access.participantPin);
    const auto hostPin = checkedLinkPin(access.moderator, access.moderatorPin);
    const bool moderatorConfirmed = !hostPin.isEmpty() && hostPin == access.moderatorPin;
    if (access.moderatorPin.isEmpty()) access.moderatorPin = hostPin;
    if (access.participantPin.isEmpty()) access.participantPin = guestPin;
    if (!access.participantPin.isEmpty() && access.participantPin == access.moderatorPin) {
        access.participant.clear();
        access.participantPin.clear();
    }

    // Some portals return a detail page for guests and a join URL only for moderators.
    const QUrl portal(m_portalUrl);
    const QUrl guest(access.participant);
    QUrl room(access.moderator);
    const auto id = meeting.value(QStringLiteral("id")).toInt();
    if (guest.host() == portal.host() && guest.port(443) == portal.port(443) &&
        guest.path() == QStringLiteral("/meeting/%1/").arg(id) &&
        !guest.hasQuery() && !guest.hasFragment() && !access.participantPin.isEmpty() &&
        room.path().startsWith(QStringLiteral("/webapp/")) && moderatorConfirmed && !room.hasQuery()) {
        auto fragment = room.fragment(QUrl::FullyEncoded);
        const auto marker = fragment.indexOf(QLatin1Char('?'));
        QUrlQuery query(fragment.mid(marker + 1));
        if (marker >= 0 && query.queryItems().size() == 2 &&
            !query.queryItemValue(QStringLiteral("conference")).isEmpty()) {
            query.removeAllQueryItems(QStringLiteral("pin"));
            query.addQueryItem(QStringLiteral("pin"), access.participantPin);
            room.setFragment(fragment.left(marker + 1) + query.query(QUrl::FullyEncoded), QUrl::StrictMode);
            const auto link = m_config.safeMeetingUrl(room.toString(QUrl::FullyEncoded));
            if (!link.isEmpty()) access.participant = link;
        }
    }
    return access;
}

QVariantMap PortalSession::MeetingAccess::identity(const QJsonObject &meeting) const {
    const auto webLink = [](const QString &address) {
        return QUrl(address).path().startsWith(QStringLiteral("/webapp/")) ? address : QString();
    };
    return {{QStringLiteral("fullUrl"), webLink(participant)},
            {QStringLiteral("identityUrl"), webLink(moderator)},
            {QStringLiteral("roomName"), meeting.value(QStringLiteral("room_name")).toString().left(120)},
            {QStringLiteral("manageable"), meeting.value(QStringLiteral("can_change")).toBool()}};
}

QVariantList PortalSession::parseMeetingList(const QJsonArray &results) {
    QVariantList meetings;
    for (const auto &result : results) {
        const auto item = result.toObject();
        const auto path = item.value(QStringLiteral("url")).toString();
        const auto id = item.value(QStringLiteral("id")).toInt();
        const auto listed = meetingAccess(item).identity(item);
        auto entry = m_meetingIdentityCache.value(id, listed);
        // Sparse lists omit details. Explicit changes supersede the entire old set of links.
        const auto changed = [&](const QString &field, const QString &key) {
            return item.contains(field) && listed.value(key) != entry.value(key);
        };
        if (changed(QStringLiteral("can_change"), QStringLiteral("manageable")) ||
            changed(QStringLiteral("full_url"), QStringLiteral("fullUrl")) ||
            changed(QStringLiteral("moderator_url"), QStringLiteral("identityUrl"))) {
            m_meetingIdentityCache.remove(id);
            if (m_detailMeetingId == id) cancelMeetingLinks();
            entry = listed;
        }
        entry.insert(QStringLiteral("id"), id);
        entry.insert(QStringLiteral("title"), item.value(QStringLiteral("title")).toString());
        entry.insert(QStringLiteral("start"), item.value(QStringLiteral("ts_start")).toString());
        entry.insert(QStringLiteral("end"), item.value(QStringLiteral("ts_stop")).toString());
        entry.insert(QStringLiteral("url"), path == QStringLiteral("/meeting/%1/").arg(id) ? path : QString());
        meetings.append(entry);
    }
    return meetings;
}

QJsonObject PortalSession::meetingFromResponse(const QByteArray &body, int id) {
    const auto meeting = parsePortalResponse(body).value(QStringLiteral("meeting")).toObject();
    return meeting.value(QStringLiteral("id")).toInt() == id ? meeting : QJsonObject{};
}

void PortalSession::requestMeetingPages(QUrl address, QPointer<QNetworkReply> &pending,
                                        PageResult finish, QJsonArray rows, int page) {
    constexpr int pageSize = 100;
    constexpr int maxPages = 5;
    QUrlQuery query(address);
    query.removeAllQueryItems(QStringLiteral("offset"));
    query.removeAllQueryItems(QStringLiteral("limit"));
    query.addQueryItem(QStringLiteral("limit"), QString::number(pageSize));
    if (!rows.isEmpty()) query.addQueryItem(QStringLiteral("offset"), QString::number(rows.size()));
    address.setQuery(query);
    auto *reply = m_network.get(portalRequest(address, "application/json", m_config.language()));
    pending = reply;
    connect(reply, &QNetworkReply::finished, this,
            [this, &pending, reply, address, finish, rows = std::move(rows), page]() mutable {
        if (pending != reply) return;
        pending = nullptr;
        reply->deleteLater();
        const auto body = reply->readAll();
        if (reply->error() != QNetworkReply::NoError ||
            reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200 ||
            body.size() > 2 * 1024 * 1024) return finish(reply, {});

        auto data = parsePortalResponse(body);
        const auto results = data.value(QStringLiteral("results"));
        const auto batch = results.toArray();
        const auto count = data.value(QStringLiteral("count"));
        const auto next = data.value(QStringLiteral("next"));
        if (!results.isArray() || batch.size() > pageSize || (page > 1 && batch.isEmpty()) ||
            (!count.isUndefined() && count.toInt(-1) < rows.size() + batch.size()))
            return finish(reply, {});
        for (const auto &row : batch) rows.append(row);
        if (!next.isNull() && !next.isUndefined()) {
            // Only take a forward offset from the server. Keep the original host and date filters.
            const auto link = address.resolved(QUrl(next.toString(), QUrl::StrictMode));
            const auto offsets = QUrlQuery(link).allQueryItemValues(QStringLiteral("offset"));
            if (batch.isEmpty() || !link.isValid() || link.scheme() != address.scheme() ||
                link.authority() != address.authority() || link.path() != address.path() ||
                offsets.size() != 1 || offsets.first() != QString::number(rows.size()))
                return finish(reply, {});
            if (page < maxPages)
                return requestMeetingPages(address, pending, finish, std::move(rows), page + 1);
        } else if (count.toInt() > rows.size()) {
            return finish(reply, {});
        }
        QSet<int> ids;
        for (const auto &row : std::as_const(rows)) {
            const auto item = row.toObject();
            const auto id = item.value(QStringLiteral("id")).toInt();
            const auto start = QDateTime::fromString(item.value(QStringLiteral("ts_start")).toString(), Qt::ISODate);
            const auto stop = item.value(QStringLiteral("ts_stop"));
            if (id <= 0 || ids.contains(id) || !item.value(QStringLiteral("title")).isString() ||
                !start.isValid() || (!stop.isUndefined() && !stop.isNull() &&
                                    QDateTime::fromString(stop.toString(), Qt::ISODate) <= start))
                return finish(reply, {});
            ids.insert(id);
        }
        data.insert(QStringLiteral("results"), rows);
        finish(reply, data);
    });
}

void PortalSession::refreshMeetings() {
    if (!m_signedIn || m_busy || m_creatingMeeting || m_rescheduling) {
        if (!m_signedIn) {
            m_status = tr("Sign in to see upcoming meetings.");
            emit changed();
        }
        return;
    }
    m_busy = true;
    m_status = m_meetingsUpdatedAtMs == 0 ? tr("Loading meetings…") : QString();
    emit changed();
    fetchMeetings();
}

void PortalSession::loadMeetingWeek(const QString &firstDay, const QString &lastDay) {
    const auto first = QDate::fromString(firstDay, Qt::ISODate);
    const auto last = QDate::fromString(lastDay, Qt::ISODate);
    if (!m_signedIn || !first.isValid() || !last.isValid() || last < first ||
        first.daysTo(last) > 6) return;
    if (first >= QDate::currentDate()) {
        if (m_historicalWeek.isEmpty() && m_historicalMeetings.isEmpty() &&
            m_historicalStatus.isEmpty() && !m_historicalBusy) return;
        cancelReply(m_historicalReply);
        m_historicalWeek.clear();
        m_historicalMeetings.clear();
        m_historicalStatus.clear();
        m_historicalBusy = false;
        emit historicalMeetingsChanged();
        return;
    }
    const auto key = firstDay + QLatin1Char('|') + lastDay;
    const auto now = QDateTime::currentMSecsSinceEpoch();
    if (key == m_historicalWeek && (m_historicalBusy || now < m_historicalRetryAtMs ||
        (m_historicalUpdatedAtMs > 0 && now - m_historicalUpdatedAtMs < 10 * 60 * 1000))) return;
    cancelReply(m_historicalReply);
    if (key != m_historicalWeek) {
        m_historicalMeetings.clear();
        m_historicalUpdatedAtMs = 0;
    }
    m_historicalWeek = key;
    const auto cached = m_historicalCache.constFind(key);
    if (cached != m_historicalCache.cend() && now - cached->updatedAtMs < 10 * 60 * 1000) {
        m_historicalMeetings = cached->meetings;
        m_historicalStatus = cached->status;
        m_historicalUpdatedAtMs = cached->updatedAtMs;
        m_historicalBusy = false;
        emit historicalMeetingsChanged();
        return;
    }
    if (now < m_historicalRetryAtMs || now < m_portalRetryAtMs) {
        m_historicalStatus = tr("Past meetings could not be loaded. Open the portal if needed.");
        m_historicalBusy = false;
        emit historicalMeetingsChanged();
        return;
    }
    m_historicalBusy = true;
    m_historicalStatus.clear();
    emit historicalMeetingsChanged();

    const auto begins = QDateTime(first.addDays(-1), QTime(0, 0), QTimeZone::systemTimeZone());
    const auto ends = QDateTime(last.addDays(1), QTime(0, 0), QTimeZone::systemTimeZone());
    QUrl address(m_portalUrl + QStringLiteral("/api/v1/meeting/"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("start"), begins.toUTC().toString(Qt::ISODate));
    query.addQueryItem(QStringLiteral("stop"), ends.toUTC().toString(Qt::ISODate));
    address.setQuery(query);
    requestMeetingPages(address, m_historicalReply, [this, key](QNetworkReply *reply, const QJsonObject &data) {
        const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto error = reply->error();
        const auto retryAfter = reply->rawHeader("Retry-After");
        m_historicalBusy = false;
        const auto now = QDateTime::currentMSecsSinceEpoch();
        if (error != QNetworkReply::NoError || status != 200) {
            m_historicalRetryAtMs = std::max(now + 2 * 60 * 1000,
                                               portalRetryAfterDeadlineMs(retryAfter, now));
            m_historicalStatus = tr("Past meetings could not be loaded. Open the portal if needed.");
            emit historicalMeetingsChanged();
            return;
        }
        if (data.isEmpty()) {
            m_historicalRetryAtMs = now + 2 * 60 * 1000;
            m_historicalStatus = tr("This portal does not provide a usable meeting history.");
            emit historicalMeetingsChanged();
            return;
        }
        const auto results = data.value(QStringLiteral("results")).toArray();
        m_historicalMeetings = parseMeetingList(results);
        m_historicalUpdatedAtMs = now;
        m_historicalStatus = data.value(QStringLiteral("next")).toString().isEmpty()
            ? QString() : tr("More past meetings are available in the portal.");
        m_historicalRetryAtMs = 0;
        m_historicalCache.insert(key, {m_historicalMeetings, m_historicalStatus, now});
        if (m_historicalCache.size() > 8) {
            auto oldest = m_historicalCache.begin();
            for (auto entry = m_historicalCache.begin(); entry != m_historicalCache.end(); ++entry)
                if (entry->updatedAtMs < oldest->updatedAtMs) oldest = entry;
            m_historicalCache.erase(oldest);
        }
        emit historicalMeetingsChanged();
    });
}

bool PortalSession::refreshMeetingsIfDue(bool inactive) {
    const auto now = QDateTime::currentMSecsSinceEpoch();
    if (!m_signedIn || m_busy || m_creatingMeeting || m_inviting || m_rescheduling || m_automaticRefreshDueAtMs == 0 ||
        now < m_automaticRefreshDueAtMs ||
        (inactive && now - m_lastMeetingFetchAtMs < 15 * 60 * 1000)) return false;
    refreshMeetings();
    return true;
}

void PortalSession::deferAfterLimit(QNetworkReply *reply) {
    const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (!isRateLimited(status)) return;
    const auto now = QDateTime::currentMSecsSinceEpoch();
    const auto deadline = portalRetryAfterDeadlineMs(reply->rawHeader("Retry-After"), now);
    m_portalRetryAtMs = std::max(m_portalRetryAtMs, deadline > now ? deadline :
        now + 60000 + QRandomGenerator::global()->bounded(30000));
    m_automaticRefreshDueAtMs = std::max(m_automaticRefreshDueAtMs, m_portalRetryAtMs);
}

void PortalSession::scheduleAutomaticRefresh(bool success, const QByteArray &retryAfter) {
    const auto now = QDateTime::currentMSecsSinceEpoch();
    if (success) m_automaticRefreshFailures = 0;
    else m_automaticRefreshFailures = std::min(m_automaticRefreshFailures + 1, 5);
    const qint64 base = success ? 5 * 60 * 1000
        : std::min<qint64>(60 * 60 * 1000, (5 * 60 * 1000LL) << m_automaticRefreshFailures);
    const qint64 delay = std::min<qint64>(60 * 60 * 1000,
        base + QRandomGenerator::global()->bounded(2 * 60 * 1000));
    m_automaticRefreshDueAtMs = std::max(now + delay, m_portalRetryAtMs);
    m_automaticRefreshDueAtMs = std::max(m_automaticRefreshDueAtMs,
                                         portalRetryAfterDeadlineMs(retryAfter, now));
}

void PortalSession::fetchMeetings() {
    m_lastMeetingFetchAtMs = QDateTime::currentMSecsSinceEpoch();
    const quint64 generation = m_generation;
    requestMeetingPages(QUrl(m_portalUrl + QStringLiteral("/api/v1/meeting/upcoming/")), m_reply,
                        [this, generation](QNetworkReply *reply, const QJsonObject &data) {
        const auto error = reply->error();
        const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto retryAfter = reply->rawHeader("Retry-After");
        const auto path = reply->url().path();
        const bool expired = status == 401 || status == 403
            || path.startsWith(QStringLiteral("/accounts/login"));
        if (expired && !m_pendingLogin && !m_username.isEmpty()) {
            const auto origin = m_portalUrl;
            const auto username = m_username;
            auto *watcher = new QFutureWatcher<std::optional<PortalCredential>>(this);
            connect(watcher, &QFutureWatcher<std::optional<PortalCredential>>::finished, this,
                    [this, watcher, generation, origin] {
                const auto saved = watcher->result();
                watcher->deleteLater();
                if (generation != m_generation || origin != m_portalUrl || !m_busy) return;
                if (saved) beginSignIn(*saved, LoginSource::Keychain);
                else {
                    resetSession();
                    fail(tr("The session expired. Sign in again."));
                }
            });
            watcher->setFuture(QtConcurrent::run([origin, username] {
                return CredentialStore::load(origin, username, nullptr);
            }));
            return;
        }
        if (error != QNetworkReply::NoError || status != 200 || expired) {
            scheduleAutomaticRefresh(false, retryAfter);
            if (m_pendingCreation) {
                m_creationStatus = tr("Booking could not be confirmed. Check the portal before trying again.");
                m_pendingCreation.reset();
            }
            if (expired) {
                resetSession();
                fail(tr("The session expired. Sign in again."));
            } else if (m_meetingsUpdatedAtMs == 0) {
                fail(tr("Meetings could not be loaded. Try signing in again."));
            } else {
                m_busy = false;
                m_status = tr("Meetings could not be refreshed. The last results remain visible.");
                emit changed();
            }
            return;
        }
        if (data.isEmpty()) {
            scheduleAutomaticRefresh(false);
            fail(m_meetingsUpdatedAtMs == 0
                ? tr("The portal returned an unsupported meeting list. Open the portal in your browser.")
                : tr("The portal returned an unsupported update. The last meetings remain visible."));
            return;
        }
        const auto results = data.value(QStringLiteral("results")).toArray();
        const auto meetings = parseMeetingList(results);
        const bool incomplete = !data.value(QStringLiteral("next")).toString().isEmpty();
        QSet<int> currentIds;
        for (const auto &value : meetings) currentIds.insert(value.toMap().value(QStringLiteral("id")).toInt());
        for (auto it = m_identityRetryAtMs.begin(); it != m_identityRetryAtMs.end(); ) {
            if (!currentIds.contains(it.key())) it = m_identityRetryAtMs.erase(it);
            else ++it;
        }
        if (m_meetings != meetings) { m_meetings = meetings; emit meetingsChanged(); }
        std::optional<PendingCreation> confirmedCreation;
        int confirmedId = 0;
        if (m_pendingCreation) {
            const auto id = MeetingBooking::newMatchingId(m_meetings, m_pendingCreation->knownIds,
                                                           m_pendingCreation->title,
                                                           m_pendingCreation->startMs,
                                                           m_pendingCreation->endMs);
            if (id > 0 && !incomplete && m_meetingsComplete) {
                m_createdMeetingId = id;
                m_creationStatus.clear();
                confirmedCreation = *m_pendingCreation;
                confirmedId = id;
            } else {
                m_creationStatus = tr("Booking could not be confirmed. Check the overview or portal before trying again.");
            }
            m_pendingCreation.reset();
        }
        m_meetingsComplete = !incomplete;
        m_meetingsUpdatedAtMs = QDateTime::currentMSecsSinceEpoch();
        scheduleAutomaticRefresh(true);
        m_signedIn = true;
        m_busy = false;
        m_status = incomplete ? tr("More upcoming meetings are available in the portal.") : QString();
        const auto login = std::exchange(m_pendingLogin, std::nullopt);
        if (login) {
            m_username = login->credential.username;
            m_config.rememberUsername(m_username);
        }
        if (login && login->source == LoginSource::Typed) {
            const auto origin = m_portalUrl;
            const auto currentGeneration = m_generation;
            auto *watcher = new QFutureWatcher<bool>(this);
            connect(watcher, &QFutureWatcher<bool>::finished, this,
                    [this, watcher, currentGeneration, origin, username = m_username] {
                const bool saved = watcher->result();
                watcher->deleteLater();
                if (currentGeneration != m_generation || origin != m_portalUrl || !m_signedIn) return;
                if (!saved) m_status = tr("Login could not be saved for next time.");
                else if (!containsLogin(m_savedLogins, origin, username))
                    m_savedLogins.prepend(QVariantMap{{QStringLiteral("origin"), origin},
                                                      {QStringLiteral("username"), username}});
                emit changed();
            });
            watcher->setFuture(QtConcurrent::run([origin, credential = login->credential] {
                return CredentialStore::save(origin, credential, nullptr);
            }));
        }
        if (m_bookingTypes.isEmpty() && !m_bookingReply) discoverBookingTypes();
        emit changed();
        if (confirmedCreation) {
            sendInvitations(confirmedId, confirmedCreation->title,
                            confirmedCreation->invitees, confirmedCreation->moderators);
            emit meetingCreated(confirmedId, confirmedCreation->title);
        }
    });
}

PortalSession::MeetingAccess PortalSession::rememberMeetingIdentity(int id, const QJsonObject &meeting) {
    m_identityRetryAtMs.remove(id);
    const auto access = meetingAccess(meeting);
    const auto identity = access.identity(meeting);
    m_meetingIdentityCache.insert(id, identity);
    const auto update = [id, &identity](QVariantList &meetings) {
        for (auto &value : meetings) {
            auto entry = value.toMap();
            if (entry.value(QStringLiteral("id")).toInt() != id) continue;
            entry.insert(identity);
            if (entry == value.toMap()) return false;
            value = entry;
            return true;
        }
        return false;
    };
    if (update(m_meetings)) emit meetingsChanged();
    if (update(m_historicalMeetings)) {
        if (m_historicalCache.contains(m_historicalWeek))
            m_historicalCache[m_historicalWeek].meetings = m_historicalMeetings;
        emit historicalMeetingsChanged();
    }
    return access;
}

void PortalSession::resolveCalendarMatches(const QVariantList &calendarEvents) {
    if (!m_signedIn || calendarEvents.isEmpty()) return;
    const auto now = QDateTime::currentMSecsSinceEpoch();
    if (now < m_portalRetryAtMs || now < m_nextIdentityFetchAtMs || !m_identityReplies.isEmpty()) return;
    const QUrl portal(m_portalUrl);
    const auto labels = portal.host().split(QLatin1Char('.'));
    const auto parentHost = labels.size() >= 3 ? labels.mid(1).join(QLatin1Char('.')) : QString();
    for (const auto &value : m_meetings + m_historicalMeetings) {
        const auto item = value.toMap();
        const int id = item.value(QStringLiteral("id")).toInt();
        if (id <= 0 || m_meetingIdentityCache.contains(id) || m_identityReplies.contains(id) ||
            now < m_identityRetryAtMs.value(id)
            || !item.value(QStringLiteral("fullUrl")).toString().isEmpty()
            || !item.value(QStringLiteral("roomName")).toString().isEmpty()) continue;
        const auto start = QDateTime::fromString(item.value(QStringLiteral("start")).toString(), Qt::ISODate);
        const auto end = QDateTime::fromString(item.value(QStringLiteral("end")).toString(), Qt::ISODate);
        if (!start.isValid() || !end.isValid()) continue;
        bool possibleMatch = false;
        for (const auto &eventValue : calendarEvents) {
            const auto event = eventValue.toMap();
            if (std::abs(start.toMSecsSinceEpoch() - event.value(QStringLiteral("startMs")).toLongLong()) >= 60000 ||
                std::abs(end.toMSecsSinceEpoch() - event.value(QStringLiteral("endMs")).toLongLong()) >= 60000)
                continue;
            const QUrl link(event.value(QStringLiteral("url")).toString());
            if (link.scheme() != QStringLiteral("https") || link.host().isEmpty()) continue;
            const auto title = item.value(QStringLiteral("title")).toString().trimmed();
            const auto calendarTitle = event.value(QStringLiteral("title")).toString().trimmed();
            const bool titleMatch = !title.isEmpty() && (title.compare(calendarTitle, Qt::CaseInsensitive) == 0 ||
                calendarTitle.startsWith(title + QStringLiteral(" ("), Qt::CaseInsensitive));
            if (titleMatch || link.host().compare(portal.host(), Qt::CaseInsensitive) == 0 ||
                (!parentHost.isEmpty() && link.host().compare(parentHost, Qt::CaseInsensitive) == 0)) {
                possibleMatch = true;
                break;
            }
        }
        if (!possibleMatch) continue;
        m_identityRetryAtMs.insert(id, now + 15 * 60 * 1000 +
            QRandomGenerator::global()->bounded(5 * 60 * 1000));
        m_nextIdentityFetchAtMs = now + 30 * 1000 +
            QRandomGenerator::global()->bounded(30 * 1000);
        const auto generation = m_generation;
        const auto address = QUrl(m_portalUrl + QStringLiteral("/api/v1/meeting/") +
                                  QString::number(id) + QStringLiteral("/"));
        auto *reply = m_network.get(portalRequest(address, "application/json", m_config.language()));
        m_identityReplies.insert(id, reply);
        connect(reply, &QNetworkReply::finished, this, [this, reply, generation, id] {
            if (m_identityReplies.value(id) != reply) return;
            m_identityReplies.remove(id);
            const auto body = reply->readAll();
            const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const auto retryAfter = reply->rawHeader("Retry-After");
            const auto error = reply->error();
            reply->deleteLater();
            if (isRateLimited(status)) {
                scheduleAutomaticRefresh(false, retryAfter);
                m_nextIdentityFetchAtMs = std::max(m_nextIdentityFetchAtMs, m_automaticRefreshDueAtMs);
            }
            if (generation != m_generation || error != QNetworkReply::NoError || status != 200 ||
                body.size() > 256 * 1024) return;
            const auto meeting = meetingFromResponse(body, id);
            if (!meeting.isEmpty()) rememberMeetingIdentity(id, meeting);
        });
        break;
    }
}
