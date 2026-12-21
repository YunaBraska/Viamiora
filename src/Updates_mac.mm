#include <QAction>
#import <Sparkle/Sparkle.h>

QString configureUpdates(QAction &check) {
    NSBundle *app = NSBundle.mainBundle;
    if (![app objectForInfoDictionaryKey:@"SUPublicEDKey"]) return {};
    NSURL *url = [app.privateFrameworksURL URLByAppendingPathComponent:@"Sparkle.framework"];
    NSBundle *framework = [NSBundle bundleWithURL:url];
    Class type = [framework classNamed:@"SPUStandardUpdaterController"];
    SPUStandardUpdaterController *controller = [[type alloc] initWithStartingUpdater:NO
        updaterDelegate:nil userDriverDelegate:nil];
    if (![controller.updater startUpdater:nil]) {
        qWarning("Cannot start the signed update service");
        return {};
    }
    QObject::connect(&check, &QAction::triggered, &check, [controller] {
        if (controller.updater.canCheckForUpdates) [controller checkForUpdates:nil];
    });
    return QString::fromNSString([framework objectForInfoDictionaryKey:@"CFBundleShortVersionString"]);
}
