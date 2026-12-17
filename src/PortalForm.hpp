#pragma once

#include <QUrl>

// Form decoders read '+' as a space. Encode raw values once, including literal '+' and '%'.
struct PortalForm {
    QByteArray body;

    void add(QByteArrayView name, const QString &value) {
        if (!body.isEmpty()) body += '&';
        body.append(name);
        body += '=';
        body += QUrl::toPercentEncoding(value);
    }
};
