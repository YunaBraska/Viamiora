#include "MeetingBooking.hpp"

#include <QDateTime>
#include <QRegularExpression>
#include <QTextDocument>
#include <QUrlQuery>

QString MeetingBooking::formAction(const QByteArray &html) {
    static const QRegularExpression form(QStringLiteral(R"(<form\b[^>]*>)"),
                                         QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression action(QStringLiteral(R"REGEX(\baction\s*=\s*(['"])(.*?)\1)REGEX"),
                                           QRegularExpression::CaseInsensitiveOption);
    const auto match = form.match(QString::fromUtf8(html));
    if (!match.hasMatch()) return {};
    const auto attribute = action.match(match.captured());
    auto path = attribute.captured(2);
    path.replace(QStringLiteral("&amp;"), QStringLiteral("&"));
    return path.size() <= 2048 ? path : QString();
}

bool MeetingBooking::hasRescheduleLink(const QByteArray &html, const QUrl &origin, int meetingId) {
    static const QRegularExpression link(QStringLiteral(R"REGEX(<a\b[^>]*\bhref\s*=\s*(['"])(.*?)\1)REGEX"),
                                         QRegularExpression::CaseInsensitiveOption);
    auto matches = link.globalMatch(QString::fromUtf8(html));
    while (matches.hasNext()) {
        auto address = matches.next().captured(2);
        address.replace(QStringLiteral("&amp;"), QStringLiteral("&"));
        if (address.size() > 2048) continue;
        const QUrl target = origin.resolved(QUrl(address));
        if (target.scheme() == origin.scheme() && target.host() == origin.host() &&
            target.port(443) == origin.port(443) &&
            target.path() == QStringLiteral("/meeting/%1/rebook/").arg(meetingId) &&
            QUrlQuery(target).queryItemValue(QStringLiteral("popup")) == QStringLiteral("1"))
            return true;
    }
    return false;
}

std::optional<MeetingBooking::RescheduleForm> MeetingBooking::rescheduleForm(const QByteArray &html) {
    const auto source = QString::fromUtf8(html);
    static const QRegularExpression formTag(QStringLiteral(R"(<form\b[^>]*>)"),
                                            QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression postMethod(QStringLiteral(R"REGEX(\bmethod\s*=\s*(['"])post\1)REGEX"),
                                               QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression inputTag(QStringLiteral(R"(<input\b[^>]*>)"),
                                             QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression nameAttribute(QStringLiteral(R"REGEX(\bname\s*=\s*(['"])(.*?)\1)REGEX"),
                                                   QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression valueAttribute(QStringLiteral(R"REGEX(\bvalue\s*=\s*(['"])(.*?)\1)REGEX"),
                                                    QRegularExpression::CaseInsensitiveOption);
    const auto form = formTag.match(source);
    if (!form.hasMatch() || !postMethod.match(form.captured()).hasMatch()) return std::nullopt;
    const auto end = source.indexOf(QStringLiteral("</form>"), form.capturedEnd(), Qt::CaseInsensitive);
    if (end < 0) return std::nullopt;
    RescheduleForm result;
    result.action = formAction(html);
    QStringList dates;
    const auto body = source.mid(form.capturedEnd(), end - form.capturedEnd());
    const bool usesDatePicker = body.contains(QStringLiteral("data-vue=\"DateTimePicker\"")) &&
                                body.contains(QStringLiteral("data-single=\"true\""));
    auto inputs = inputTag.globalMatch(body);
    while (inputs.hasNext()) {
        const auto tag = inputs.next().captured();
        const auto name = nameAttribute.match(tag).captured(2);
        QTextDocument decoded;
        decoded.setHtml(valueAttribute.match(tag).captured(2));
        const auto value = decoded.toPlainText();
        if (name == QStringLiteral("csrfmiddlewaretoken")) result.csrf = value;
        else if (name == QStringLiteral("recurring")) result.recurring = value;
        else if (name == QStringLiteral("title")) result.title = value;
        else if (name == QStringLiteral("date")) dates.append(value);
    }
    if (dates.size() == 3) {
        result.date = dates[0];
        result.start = dates[1];
        result.end = dates[2];
    }
    result.dynamicDatePicker = usesDatePicker && dates.isEmpty();
    if (result.action.isEmpty() || result.action.size() > 2048 ||
        result.csrf.isEmpty() || result.csrf.size() > 512 ||
        result.recurring.size() > 128 ||
        result.title.isEmpty() || result.title.size() > 100 ||
        (dates.size() != 3 && !result.dynamicDatePicker) ||
        (!result.dynamicDatePicker &&
         (!QDate::fromString(result.date, Qt::ISODate).isValid() ||
          !QTime::fromString(result.start, QStringLiteral("HH:mm")).isValid() ||
          !QTime::fromString(result.end, QStringLiteral("HH:mm")).isValid()))) return std::nullopt;
    return result;
}

QString MeetingBooking::initialPin(const QByteArray &html) {
    static const QRegularExpression input(QStringLiteral(R"(<input\b[^>]*>)"),
                                          QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression name(QStringLiteral(R"REGEX(\bname\s*=\s*(['"])initial-pin\1)REGEX"),
                                         QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression value(QStringLiteral(R"REGEX(\bvalue\s*=\s*(['"])(.*?)\1)REGEX"),
                                          QRegularExpression::CaseInsensitiveOption);
    auto matches = input.globalMatch(QString::fromUtf8(html));
    while (matches.hasNext()) {
        const auto tag = matches.next().captured();
        if (!name.match(tag).hasMatch()) continue;
        const auto pin = value.match(tag).captured(2);
        static const QRegularExpression digits(QStringLiteral(R"(^[0-9]{4,12}$)"));
        return digits.match(pin).hasMatch() ? pin : QString();
    }
    return {};
}

bool MeetingBooking::supportsModeratorPin(const QByteArray &html) {
    static const QRegularExpression field(
        QStringLiteral(R"REGEX(<input\b[^>]*\bname\s*=\s*['"]lobby_pin['"][^>]*>)REGEX"),
        QRegularExpression::CaseInsensitiveOption);
    return field.match(QString::fromUtf8(html)).hasMatch();
}

QByteArray MeetingBooking::requestBody(const QByteArray &csrf, const QString &title,
                                       qint64 startMs, qint64 endMs, int type,
                                       const QString &pin, const QString &initialPin,
                                       const QString &moderatorPin) {
    const auto start = QDateTime::fromMSecsSinceEpoch(startMs);
    const auto end = QDateTime::fromMSecsSinceEpoch(endMs);
    QUrlQuery form;
    form.addQueryItem(QStringLiteral("csrfmiddlewaretoken"), QString::fromLatin1(csrf));
    form.addQueryItem(QStringLiteral("wizard"), QStringLiteral("1"));
    form.addQueryItem(QStringLiteral("meeting_type"), QString::number(type));
    form.addQueryItem(QStringLiteral("title"), title);
    form.addQueryItem(QStringLiteral("date"), start.toString(QStringLiteral("yyyy-MM-dd")));
    form.addQueryItem(QStringLiteral("date_start"), start.toString(QStringLiteral("yyyy-MM-dd")));
    form.addQueryItem(QStringLiteral("date"), start.toString(QStringLiteral("HH:mm")));
    form.addQueryItem(QStringLiteral("time_start"), start.toString(QStringLiteral("HH:mm")));
    form.addQueryItem(QStringLiteral("date"), end.toString(QStringLiteral("HH:mm")));
    form.addQueryItem(QStringLiteral("time_stop"), end.toString(QStringLiteral("HH:mm")));
    form.addQueryItem(QStringLiteral("recurring_rule"), QString());
    form.addQueryItem(QStringLiteral("layout"), QStringLiteral("automatic"));
    form.addQueryItem(QStringLiteral("use_pin"), QStringLiteral("on"));
    form.addQueryItem(QStringLiteral("pin"), pin);
    form.addQueryItem(QStringLiteral("initial-pin"), initialPin);
    if (!moderatorPin.isEmpty()) {
        form.addQueryItem(QStringLiteral("use_lobby_pin"), QStringLiteral("on"));
        form.addQueryItem(QStringLiteral("lobby_pin"), moderatorPin);
    }
    form.addQueryItem(QStringLiteral("source_meeting"), QString());
    return form.query(QUrl::FullyEncoded).toUtf8();
}

int MeetingBooking::responseId(int status, QNetworkReply::NetworkError error,
                               const QUrl &url) {
    if (status < 200 || status >= 300 || error != QNetworkReply::NoError) return 0;
    static const QRegularExpression invitePath(QStringLiteral(R"(^/meeting/([0-9]+)/invite/$)"));
    const auto match = invitePath.match(url.path());
    if (!match.hasMatch()) return 0;
    const QUrlQuery query(url);
    if (query.queryItemValue(QStringLiteral("wizard_current")) != QStringLiteral("2")) return 0;
    return match.captured(1).toInt();
}

int MeetingBooking::newMatchingId(const QVariantList &meetings, const QSet<int> &knownIds,
                                  const QString &title, qint64 startMs, qint64 endMs) {
    int found = 0;
    for (const auto &entry : meetings) {
        const auto item = entry.toMap();
        const int id = item.value(QStringLiteral("id")).toInt();
        if (id <= 0 || knownIds.contains(id) ||
            item.value(QStringLiteral("title")).toString() != title) continue;
        const auto start = QDateTime::fromString(item.value(QStringLiteral("start")).toString(), Qt::ISODate);
        const auto end = QDateTime::fromString(item.value(QStringLiteral("end")).toString(), Qt::ISODate);
        if (!start.isValid() || !end.isValid() ||
            qAbs(start.toMSecsSinceEpoch() - startMs) > 1000 ||
            qAbs(end.toMSecsSinceEpoch() - endMs) > 1000) continue;
        if (found) return 0;
        found = id;
    }
    return found;
}
