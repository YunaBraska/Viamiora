#pragma once

#include <QByteArray>
#include <QNetworkReply>
#include <QSet>
#include <QUrl>
#include <QVariantList>
#include <optional>

namespace MeetingBooking {
struct RescheduleForm {
    QString action;
    QString csrf;
    QString recurring;
    QString title;
    QString date;
    QString start;
    QString end;
    bool dynamicDatePicker = false;
};
[[nodiscard]] QString formAction(const QByteArray &html);
[[nodiscard]] bool hasRescheduleLink(const QByteArray &html, const QUrl &origin, int meetingId);
[[nodiscard]] std::optional<RescheduleForm> rescheduleForm(const QByteArray &html);
[[nodiscard]] QString initialPin(const QByteArray &html);
[[nodiscard]] bool supportsModeratorPin(const QByteArray &html);
[[nodiscard]] QByteArray requestBody(const QByteArray &csrf, const QString &title,
                                     qint64 startMs, qint64 endMs, int type,
                                     const QString &pin, const QString &initialPin,
                                     const QString &moderatorPin = {});
[[nodiscard]] int responseId(int status, QNetworkReply::NetworkError error,
                             const QUrl &url);
[[nodiscard]] int newMatchingId(const QVariantList &meetings, const QSet<int> &knownIds,
                                const QString &title, qint64 startMs, qint64 endMs);
}
