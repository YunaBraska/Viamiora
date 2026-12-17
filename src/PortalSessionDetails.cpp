#include "PortalSession.hpp"
#include "PortalConfig.hpp"
#include "PortalRequest.hpp"
#include "PortalForm.hpp"
#include "MeetingInvitation.hpp"
#include "MeetingBooking.hpp"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QTemporaryFile>
#include <QUrlQuery>

namespace {
struct InviteList {
    QVariantList participants;
    QVariantList moderators;
    QHash<QString, bool> roles;
    bool reliable = false;
};

InviteList parseInvites(const QJsonValue &inviteValue) {
    QJsonArray rawInvites = inviteValue.toArray();
    InviteList list;
    QSet<int> ids;
    list.reliable = inviteValue.isArray();
    if (inviteValue.isString()) {
        const auto inviteDocument = QJsonDocument::fromJson(inviteValue.toString().toUtf8());
        list.reliable = inviteDocument.isArray();
        if (list.reliable) rawInvites = inviteDocument.array();
    }
    for (const bool moderatorRole : {true, false}) {
        for (const auto &entry : rawInvites) {
            const auto invite = entry.toObject();
            if (!invite.value(QStringLiteral("is_moderator")).isBool()) {
                list.reliable = false;
                continue;
            }
            if (invite.value(QStringLiteral("is_moderator")).toBool() != moderatorRole) continue;
            const auto email = invite.value(QStringLiteral("email")).toString().trimmed();
            const auto key = email.toCaseFolded();
            if (!MeetingInvitation::validAddress(email)) {
                list.reliable = false;
                continue;
            }
            const auto id = invite.value(QStringLiteral("id")).toInt();
            if (list.roles.contains(key) || (id > 0 && ids.contains(id))) {
                list.reliable = false;
                continue;
            }
            if (id > 0) ids.insert(id);
            list.roles.insert(key, moderatorRole);
            (moderatorRole ? list.moderators : list.participants).append(
                QVariantMap{{QStringLiteral("email"), email},
                            {QStringLiteral("id"), id}});
        }
    }
    return list;
}
}

QVariantMap PortalSession::listedMeeting(int id) const {
    for (const auto *list : {&m_meetings, &m_historicalMeetings}) {
        for (const auto &item : *list) {
            const auto meeting = item.toMap();
            if (meeting.value(QStringLiteral("id")).toInt() == id) return meeting;
        }
    }
    return {};
}

void PortalSession::fetchMeetingLinks(int id) {
    if (m_rescheduling && (!m_pendingReschedule || m_pendingReschedule->id != id)) return;
    if (m_invitationMeetingId != id && !m_inviting && !m_invitationStatus.isEmpty()) {
        m_invitationStatus.clear();
        m_invitationMeetingId = 0;
        emit changed();
    }
    if (m_detailMeetingId != id) {
        m_meetingLinks.clear();
        m_detailMeetingId = 0;
        if (!m_rescheduleStatus.isEmpty()) {
            m_rescheduleStatus.clear();
            emit changed();
        }
    }
    m_linkStatus.clear();
    cancelReply(m_detailReply);
    if (!m_signedIn || id <= 0 || (id != m_createdMeetingId && listedMeeting(id).isEmpty())) {
        m_meetingLinks.clear();
        m_detailMeetingId = 0;
        m_linksBusy = false;
        m_linkStatus = tr("This meeting is no longer available. Refresh the overview.");
        emit linksChanged();
        return;
    }
    m_detailMeetingId = id;
    m_linksBusy = true;
    emit linksChanged();
    // The verification read also supplies the open detail view.
    if (m_inviting && m_invitationMeetingId == id &&
        (!m_invitationQueue.isEmpty() || !m_removingEmail.isEmpty())) return;
    requestMeetingDetails(id, false);
}

void PortalSession::requestMeetingDetails(int id, bool verifyInvitations) {
    const auto generation = m_generation;
    QNetworkRequest request = portalRequest(QUrl(m_portalUrl + QStringLiteral("/api/v1/meeting/") +
                                QString::number(id) + QStringLiteral("/")),
                                "application/json", m_config.language());
    request.setTransferTimeout(15000);
    auto *reply = m_network.get(request);
    (verifyInvitations ? m_invitationReply : m_detailReply) = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply, generation, id, verifyInvitations] {
        auto &pending = verifyInvitations ? m_invitationReply : m_detailReply;
        if (pending != reply || generation != m_generation) return;
        pending = nullptr;
        const auto body = reply->readAll();
        const bool loaded = reply->error() == QNetworkReply::NoError &&
            reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200 &&
            body.size() <= 256 * 1024;
        reply->deleteLater();
        const auto meeting = loaded ? meetingFromResponse(body, id) : QJsonObject{};
        const auto invites = parseInvites(meeting.value(QStringLiteral("invites")));
        if (verifyInvitations) {
            bool submitted = false;
            if (!m_removingEmail.isEmpty()) {
                const bool removed = invites.reliable && !invites.roles.contains(m_removingEmail);
                m_invitationStatus = removed ? tr("Invitation removed.")
                    : tr("Removal could not be confirmed. Check the meeting in the portal.");
                m_removingEmail.clear();
            } else {
                submitted = invites.reliable && !m_invitationQueue.isEmpty() && m_invitationFailures == 0;
                for (const auto &batch : m_invitationQueue) {
                    for (const auto &email : batch.emails) {
                        const auto role = invites.roles.constFind(email.toCaseFolded());
                        if (role == invites.roles.cend() || role.value() != batch.moderator)
                            submitted = false;
                    }
                }
                m_invitationQueue.clear();
                m_invitationStatus = submitted ? tr("Invitations submitted.")
                    : tr("Invitations could not be confirmed. Check the meeting in the portal.");
            }
            m_inviting = false;
            emit changed();
            if (submitted) emit invitationsSubmitted(id);
            if (generation != m_generation || m_detailMeetingId != id) return;
        }
        m_linksBusy = false;
        const auto unconfirmedReschedule = [this, id] {
            if (!m_pendingReschedule || m_pendingReschedule->id != id) return;
            m_pendingReschedule.reset();
            m_rescheduling = false;
            m_rescheduleStatus = tr("Time change was not confirmed. Check the portal.");
            emit changed();
        };
        if (meeting.isEmpty()) {
            unconfirmedReschedule();
            m_meetingLinks.clear();
            m_detailMeetingId = 0;
            m_linkStatus = loaded ? tr("The portal returned an unsupported meeting detail.")
                : tr("Meeting links could not be loaded. Open the meeting in your browser.");
            emit linksChanged();
            return;
        }
        const auto access = rememberMeetingIdentity(id, meeting);
        const auto detailPath = meeting.value(QStringLiteral("url")).toString();
        const auto roomName = meeting.value(QStringLiteral("room_name")).toString().trimmed().left(120);
        const auto sipCandidate = meeting.value(QStringLiteral("sip")).toString().trimmed();
        static const QRegularExpression sipAddress(QStringLiteral(R"(^sip:[A-Za-z0-9._+%-]+@[A-Za-z0-9.-]+$)"));
        const auto sip = sipCandidate.size() <= 200 && sipAddress.match(sipCandidate).hasMatch()
            ? sipCandidate : QString();
        const auto start = QDateTime::fromString(meeting.value(QStringLiteral("ts_start")).toString(), Qt::ISODate);
        const auto end = QDateTime::fromString(meeting.value(QStringLiteral("ts_stop")).toString(), Qt::ISODate);
        const bool timeValid = start.isValid() && end.isValid() && end > start;
        const bool canReschedule = meeting.value(QStringLiteral("can_change")).toBool() &&
            !meeting.value(QStringLiteral("is_recurring_series")).toBool() &&
            (meeting.value(QStringLiteral("recurring")).isNull() ||
             meeting.value(QStringLiteral("recurring")).isUndefined()) && timeValid &&
            start.toMSecsSinceEpoch() > QDateTime::currentMSecsSinceEpoch();
        m_meetingLinks = QVariantMap{{QStringLiteral("id"), id},
                                     {QStringLiteral("participantUrl"), access.participant},
                                     {QStringLiteral("title"), meeting.value(QStringLiteral("title")).toString()},
                                     {QStringLiteral("startMs"), timeValid ? start.toMSecsSinceEpoch() : 0},
                                     {QStringLiteral("endMs"), timeValid ? end.toMSecsSinceEpoch() : 0},
                                     {QStringLiteral("canReschedule"), canReschedule},
                                     {QStringLiteral("description"), meeting.value(QStringLiteral("description")).isString()
                                         ? meeting.value(QStringLiteral("description")).toString().left(65536) : QString()},
                                     {QStringLiteral("moderatorUrl"), access.moderator},
                                     {QStringLiteral("participantPin"), access.participantPin},
                                     {QStringLiteral("moderatorPin"), access.moderatorPin},
                                     {QStringLiteral("roomName"), roomName},
                                     {QStringLiteral("sip"), sip},
                                     {QStringLiteral("participants"), invites.participants},
                                     {QStringLiteral("moderators"), invites.moderators},
                                     {QStringLiteral("canChange"), !meeting.value(QStringLiteral("title")).toString().trimmed().isEmpty() && invites.reliable &&
                                         meeting.value(QStringLiteral("can_change")).toBool()},
                                     {QStringLiteral("detailsUrl"), detailPath == QStringLiteral("/meeting/%1/").arg(id)
                                         ? m_portalUrl + detailPath : QString()}};
        m_detailMeetingId = id;
        if (m_pendingReschedule && m_pendingReschedule->id == id) {
            const bool confirmed = timeValid &&
                qAbs(start.toMSecsSinceEpoch() - m_pendingReschedule->startMs) < 60000 &&
                qAbs(end.toMSecsSinceEpoch() - m_pendingReschedule->endMs) < 60000;
            m_pendingReschedule.reset();
            m_rescheduling = false;
            m_rescheduleStatus = confirmed ? tr("Time updated.")
                : tr("Time change was not confirmed. Check the portal.");
            emit changed();
            if (confirmed) {
                emit meetingRescheduled(id);
                refreshMeetings();
            }
        }
        if (access.participant.isEmpty() && access.moderator.isEmpty())
            m_linkStatus = tr("This meeting has no shareable links in the portal response.");
        emit linksChanged();
    });
}

bool PortalSession::rescheduleMeeting(int meetingId, qint64 startMs, qint64 endMs) {
    const auto now = QDateTime::currentMSecsSinceEpoch();
    const auto currentStart = m_meetingLinks.value(QStringLiteral("startMs")).toLongLong();
    const auto currentEnd = m_meetingLinks.value(QStringLiteral("endMs")).toLongLong();
    const auto title = m_meetingLinks.value(QStringLiteral("title")).toString().trimmed();
    const auto original = QDateTime::fromMSecsSinceEpoch(currentStart);
    const auto proposed = QDateTime::fromMSecsSinceEpoch(startMs);
    const auto proposedEnd = QDateTime::fromMSecsSinceEpoch(endMs);
    if (!m_signedIn || m_busy || m_creatingMeeting || m_inviting || m_linksBusy || m_rescheduling ||
        meetingId <= 0 || meetingId != m_detailMeetingId ||
        !m_meetingLinks.value(QStringLiteral("canReschedule")).toBool() ||
        title.isEmpty() || title.size() > 100 || startMs <= now || endMs <= startMs ||
        endMs - startMs > 24 * 60 * 60 * 1000 ||
        (startMs == currentStart && endMs == currentEnd) ||
        proposed.date() != original.date() || proposedEnd.date() != original.date() ||
        proposed.offsetFromUtc() != original.offsetFromUtc() ||
        proposedEnd.offsetFromUtc() != original.offsetFromUtc()) {
        m_rescheduleStatus = tr("Choose a future time and try again.");
        emit changed();
        return false;
    }
    m_rescheduling = true;
    m_rescheduleStatus.clear();
    emit changed();
    const auto generation = m_generation;
    const QUrl origin(m_portalUrl);
    const auto detailPath = QStringLiteral("/meeting/%1/").arg(meetingId);
    const auto formPath = detailPath + QStringLiteral("rebook/");
    const QUrl detailUrl(m_portalUrl + detailPath);
    const QUrl formUrl(m_portalUrl + formPath + QStringLiteral("?popup=1"));
    const auto reject = [this] {
        m_rescheduling = false;
        m_rescheduleStatus = tr("Time cannot be changed here. Open the portal.");
        emit changed();
    };
    QNetworkRequest detailRequest = portalRequest(detailUrl, "text/html", m_config.language());
    detailRequest.setTransferTimeout(15000);
    m_rescheduleReply = m_network.get(detailRequest);
    auto *detailReply = m_rescheduleReply.data();
    connect(detailReply, &QNetworkReply::finished, this,
            [this, detailReply, generation, meetingId, startMs, endMs, title, original,
             origin, detailUrl, detailPath, formUrl, formPath, reject] {
        if (m_rescheduleReply != detailReply) return;
        m_rescheduleReply = nullptr;
        const auto html = detailReply->readAll();
        const auto status = detailReply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto error = detailReply->error();
        const auto finalUrl = detailReply->url();
        detailReply->deleteLater();
        if (generation != m_generation) return;
        if (error != QNetworkReply::NoError || status != 200 || html.size() > 256 * 1024 ||
            finalUrl != detailUrl || !MeetingBooking::hasRescheduleLink(html, origin, meetingId)) {
            reject();
            return;
        }
        QNetworkRequest formRequest = portalRequest(formUrl, "text/html", m_config.language());
        formRequest.setTransferTimeout(15000);
        m_rescheduleReply = m_network.get(formRequest);
        auto *formReply = m_rescheduleReply.data();
        connect(formReply, &QNetworkReply::finished, this,
                [this, formReply, generation, meetingId, startMs, endMs, title, original,
                 origin, detailUrl, detailPath, formUrl, formPath, reject] {
            if (m_rescheduleReply != formReply) return;
            m_rescheduleReply = nullptr;
            const auto html = formReply->readAll();
            const auto status = formReply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const auto error = formReply->error();
            const auto finalUrl = formReply->url();
            formReply->deleteLater();
            if (generation != m_generation) return;
            const auto form = html.size() <= 64 * 1024 ? MeetingBooking::rescheduleForm(html)
                                                       : std::nullopt;
            const auto action = form ? finalUrl.resolved(QUrl(form->action)) : QUrl();
            if (error != QNetworkReply::NoError || status != 200 || finalUrl != formUrl || !form ||
                action.scheme() != origin.scheme() || action.host() != origin.host() ||
                action.port(443) != origin.port(443) || action.path() != formPath ||
                QUrlQuery(action).queryItemValue(QStringLiteral("popup")) != QStringLiteral("1") ||
                QUrlQuery(action).queryItemValue(QStringLiteral("recurring")) != QStringLiteral("None") ||
                form->title != title ||
                (!form->dynamicDatePicker &&
                 (form->date != original.toString(QStringLiteral("yyyy-MM-dd")) ||
                  form->start != original.toString(QStringLiteral("HH:mm")) ||
                  form->end != QDateTime::fromMSecsSinceEpoch(
                      m_meetingLinks.value(QStringLiteral("endMs")).toLongLong()).toString(QStringLiteral("HH:mm"))))) {
                reject();
                return;
            }
            const auto start = QDateTime::fromMSecsSinceEpoch(startMs);
            const auto end = QDateTime::fromMSecsSinceEpoch(endMs);
            PortalForm fields;
            fields.add("csrfmiddlewaretoken", form->csrf);
            fields.add("recurring", form->recurring);
            fields.add("title", title);
            fields.add("date", start.toString(QStringLiteral("yyyy-MM-dd")));
            fields.add("date_start", start.toString(QStringLiteral("yyyy-MM-dd")));
            fields.add("date", start.toString(QStringLiteral("HH:mm")));
            fields.add("time_start", start.toString(QStringLiteral("HH:mm")));
            fields.add("date", end.toString(QStringLiteral("HH:mm")));
            fields.add("time_stop", end.toString(QStringLiteral("HH:mm")));
            QNetworkRequest request = portalRequest(action, "text/html", m_config.language());
            request.setHeader(QNetworkRequest::ContentTypeHeader,
                              QStringLiteral("application/x-www-form-urlencoded"));
            request.setRawHeader("X-CSRFToken", form->csrf.toUtf8());
            request.setRawHeader("Origin", origin.toEncoded());
            request.setRawHeader("Referer", formUrl.toEncoded());
            request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                                 QNetworkRequest::SameOriginRedirectPolicy);
            request.setTransferTimeout(15000);
            m_rescheduleReply = m_network.post(request, fields.body);
            auto *reply = m_rescheduleReply.data();
            connect(reply, &QNetworkReply::finished, this,
                    [this, reply, generation, meetingId, startMs, endMs, detailPath, origin, reject] {
                if (m_rescheduleReply != reply) return;
                m_rescheduleReply = nullptr;
                const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
                const auto finalUrl = reply->url();
                reply->deleteLater();
                if (generation != m_generation) return;
                if (isRateLimited(status) || status == 400 || status == 401 || status == 403 || status == 404 || status == 405 ||
                    finalUrl.scheme() != origin.scheme() || finalUrl.host() != origin.host() ||
                    finalUrl.port(443) != origin.port(443) ||
                    (finalUrl.path() != detailPath && finalUrl.path() !=
                     QStringLiteral("/meeting/%1/rebook/").arg(meetingId))) {
                    reject();
                    return;
                }
                m_pendingReschedule = PendingReschedule{meetingId, startMs, endMs};
                fetchMeetingLinks(meetingId);
            });
        });
    });
    return true;
}

bool PortalSession::removeInvitation(int meetingId, int inviteId) {
    if (!m_signedIn || m_busy || m_inviting || m_creatingMeeting || m_rescheduling || m_linksBusy ||
        meetingId <= 0 || inviteId <= 0 || meetingId != m_detailMeetingId ||
        !m_meetingLinks.value(QStringLiteral("canChange")).toBool()) return false;
    QString email;
    for (const auto &role : {QStringLiteral("moderators"), QStringLiteral("participants")})
        for (const auto &entry : m_meetingLinks.value(role).toList())
            if (entry.toMap().value(QStringLiteral("id")).toInt() == inviteId)
                email = entry.toMap().value(QStringLiteral("email")).toString();
    if (email.isEmpty()) return false;

    m_invitationMeetingId = meetingId;
    m_invitationStatus = tr("Removing invitation…");
    m_inviting = true;
    emit changed();
    const auto generation = m_generation;
    const auto detailPath = QStringLiteral("/meeting/%1/").arg(meetingId);
    const auto removePath = QStringLiteral("/meeting/%1/invite/%2/remove/").arg(meetingId).arg(inviteId);
    const QUrl formUrl(m_portalUrl + removePath + QStringLiteral("?popup=1"));
    m_invitationReply = m_network.get(portalRequest(formUrl, "text/html", m_config.language()));
    auto *formReply = m_invitationReply.data();
    connect(formReply, &QNetworkReply::finished, this,
            [this, formReply, generation, meetingId, inviteId, email, formUrl, removePath, detailPath] {
        if (m_invitationReply != formReply) return;
        m_invitationReply = nullptr;
        const auto html = formReply->readAll();
        const auto status = formReply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto error = formReply->error();
        const auto finalUrl = formReply->url();
        formReply->deleteLater();
        if (generation != m_generation) return;
        std::optional<MeetingInvitation::RemovalForm> form;
        if (html.size() <= 64 * 1024) form = MeetingInvitation::removalForm(html, email);
        const auto actionUrl = form ? finalUrl.resolved(QUrl(form->action)) : QUrl();
        const QUrl origin(m_portalUrl);
        const QUrlQuery actionQuery(actionUrl);
        if (error != QNetworkReply::NoError || status != 200 ||
            finalUrl.path() != removePath || !form ||
            actionUrl.scheme() != origin.scheme() || actionUrl.host() != origin.host() ||
            actionUrl.port(443) != origin.port(443) || actionUrl.path() != removePath ||
            actionQuery.queryItemValue(QStringLiteral("popup")) != QStringLiteral("1")) {
            m_inviting = false;
            m_invitationStatus = tr("Invitation could not be removed. Open the meeting in the portal.");
            emit changed();
            return;
        }
        PortalForm fields;
        fields.add("csrfmiddlewaretoken", form->csrf);
        fields.add("confirm", form->confirm);
        QNetworkRequest request = portalRequest(actionUrl, "text/html", m_config.language());
        request.setHeader(QNetworkRequest::ContentTypeHeader,
                          QStringLiteral("application/x-www-form-urlencoded"));
        request.setRawHeader("X-CSRFToken", form->csrf.toUtf8());
        request.setRawHeader("Origin", origin.toEncoded());
        request.setRawHeader("Referer", formUrl.toEncoded());
        m_invitationReply = m_network.post(request, fields.body);
        auto *reply = m_invitationReply.data();
        connect(reply, &QNetworkReply::finished, this,
                [this, reply, generation, meetingId, inviteId, email, detailPath] {
            if (m_invitationReply != reply) return;
            m_invitationReply = nullptr;
            const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const auto error = reply->error();
            const auto finalUrl = reply->url();
            const QUrl origin(m_portalUrl);
            reply->deleteLater();
            if (generation != m_generation) return;
            if (error != QNetworkReply::NoError || status < 200 || status >= 400 ||
                finalUrl.scheme() != origin.scheme() || finalUrl.host() != origin.host() ||
                finalUrl.port(443) != origin.port(443) ||
                (finalUrl.path() != detailPath &&
                 finalUrl.path() != QStringLiteral("/meeting/%1/invite/%2/remove/").arg(meetingId).arg(inviteId))) {
                m_inviting = false;
                m_invitationStatus = tr("Invitation could not be removed. Open the meeting in the portal.");
                emit changed();
                return;
            }
            m_removingEmail = email.toCaseFolded();
            m_invitationStatus = tr("Checking invitation…");
            emit changed();
            if (meetingId == m_detailMeetingId) cancelReply(m_detailReply);
            requestMeetingDetails(meetingId, true);
        });
    });
    return true;
}

QUrl PortalSession::calendarInvite(int id) {
    if (!m_signedIn || id <= 0) return {};
    const auto meeting = listedMeeting(id);
    const auto title = meeting.value(QStringLiteral("title")).toString();
    const auto start = QDateTime::fromString(meeting.value(QStringLiteral("start")).toString(), Qt::ISODate);
    const auto end = QDateTime::fromString(meeting.value(QStringLiteral("end")).toString(), Qt::ISODate);
    if (title.isEmpty() || !start.isValid() || !end.isValid() || end <= start) return {};
    const auto escaped = [](QString value) {
        value.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
        value.replace(QLatin1Char('\r'), QLatin1Char('\n'));
        value.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
        value.replace(QLatin1Char('\n'), QStringLiteral("\\n"));
        value.replace(QLatin1Char(','), QStringLiteral("\\,"));
        value.replace(QLatin1Char(';'), QStringLiteral("\\;"));
        return value;
    };
    const auto originId = QCryptographicHash::hash(m_portalUrl.toUtf8(), QCryptographicHash::Sha256).toHex().left(16);
    const auto utc = [](const QDateTime &time) { return time.toUTC().toString(QStringLiteral("yyyyMMdd'T'HHmmss'Z'")); };
    const auto detailsUrl = m_portalUrl + meeting.value(QStringLiteral("url")).toString();
    const QString content = QStringLiteral("BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:-//Viamiora//EN\r\n"
        "BEGIN:VEVENT\r\nUID:%1-%2@viamiora.local\r\nDTSTAMP:%3\r\nDTSTART:%4\r\nDTEND:%5\r\n"
        "SUMMARY:%6\r\nURL:%7\r\nEND:VEVENT\r\nEND:VCALENDAR\r\n")
        .arg(QString::fromLatin1(originId), QString::number(id), utc(QDateTime::currentDateTimeUtc()),
             utc(start), utc(end), escaped(title), escaped(detailsUrl));
    auto file = QSharedPointer<QTemporaryFile>::create(QDir::tempPath() + QStringLiteral("/Viamiora-XXXXXX.ics"));
    if (!file->open() || file->write(content.toUtf8()) != content.toUtf8().size() || !file->flush()) return {};
    file->close();
    m_calendarInvites.append(file);
    if (m_calendarInvites.size() > 8) m_calendarInvites.removeFirst();
    return QUrl::fromLocalFile(file->fileName());
}

void PortalSession::cancelMeetingLinks() {
    if (m_rescheduling) return;
    cancelReply(m_detailReply);
    m_linksBusy = false;
    m_meetingLinks.clear();
    m_detailMeetingId = 0;
    m_linkStatus.clear();
    emit linksChanged();
}
