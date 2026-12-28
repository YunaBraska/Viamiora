#include <QGuiApplication>
#include <QQuickWindow>
#include <QSslConfiguration>
#include <QTimer>

// Drive the real QML on a disposable runner. The capture project never ships.
static void capture() {
    QTimer::singleShot(0, [] {
        const auto args = QCoreApplication::arguments();
        if (qgetenv("RUNNER_ENVIRONMENT") != "github-hosted" || args.size() != 4)
            qFatal("Expected an isolated runner, local port, certificate and output directory");
        auto *window = qobject_cast<QQuickWindow *>(QGuiApplication::allWindows().value(0));
        for (auto *candidate : QGuiApplication::allWindows())
            if (candidate->objectName() == "viamioraWindow")
                window = qobject_cast<QQuickWindow *>(candidate);
        if (!window || window->objectName() != "viamioraWindow") qFatal("Missing main window");
        const auto certificates = QSslCertificate::fromPath(args[2]);
        if (certificates.size() != 1 || !args[1].toUShort()) qFatal("Invalid test endpoint");
        auto ssl = QSslConfiguration::defaultConfiguration();
        ssl.addCaCertificate(certificates.first());
        QSslConfiguration::setDefaultConfiguration(ssl);
        window->resize(1280, 800);
        const auto enter = [window](const char *name, const QString &value) {
            auto *field = window->findChild<QObject *>(name);
            if (!field || !field->setProperty("text", value)) qFatal("Missing field: %s", name);
        };
        enter("portalAddress", "https://127.0.0.1:" + args[1]);
        enter("portalUsername", "creator@example.invalid");
        enter("portalPassword", "local-password");
        if (!QMetaObject::invokeMethod(window, "authenticate")) qFatal("Login not available");

        auto *session = window->property("portalSession").value<QObject *>();
        if (!session) qFatal("Missing portal session");
        auto *poll = new QTimer(window);
        QObject::connect(poll, &QTimer::timeout, window, [=] {
            if (!window->isExposed() || !session->property("signedIn").toBool() ||
                session->property("busy").toBool() || session->property("historicalBusy").toBool() ||
                session->property("meetings").toList().size() != 5) return;
            poll->stop();
            const auto save = [=](const QString &name) {
                const auto image = window->grabWindow();
                if ((image.size() != QSize(1280, 800) && image.size() != QSize(2560, 1600)) ||
                    !image.convertToFormat(QImage::Format_RGB32).save(args[3] + "/" + name + ".png"))
                    qFatal("Unexpected Mac screenshot size or write error");
            };
            const auto afterFrame = [window](auto action) {
                QObject::connect(window, &QQuickWindow::frameSwapped, window, action,
                    Qt::ConnectionType(Qt::QueuedConnection | Qt::SingleShotConnection));
                window->update();
            };
            afterFrame([=] {
                save("meetings");
                if (!QMetaObject::invokeMethod(window, "openSchedule")) qFatal("Cannot open planner");
                afterFrame([=] {
                    if (window->property("section").toInt() != 1) qFatal("Planner not visible");
                    save("schedule");
                    QCoreApplication::quit();
                });
            });
        });
        poll->start(100);
        QTimer::singleShot(45000, window, [=] {
            qFatal("Meeting view not ready: %s", qPrintable(session->property("status").toString()));
        });
    });
}
Q_COREAPP_STARTUP_FUNCTION(capture)
