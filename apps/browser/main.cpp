/****************************************************************************
**
** Copyright (c) 2013 - 2021 Jolla Ltd.
** Copyright (c) 2020 Open Mobile Platform LLC.
** Copyright (c) 2026 Jolla Mobile Ltd
**
****************************************************************************/

/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this file,
 * You can obtain one at http://mozilla.org/MPL/2.0/. */

#include <QGuiApplication>
#include <QQuickView>
#include <qqmldebug.h>
#include <QtQml>
#include <QTranslator>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QTimer>

#include "browser.h"
// Registered QML types
#include "declarativebookmarkmodel.h"
#include "bookmarkfiltermodel.h"
#include "desktopbookmarkwriter.h"
#include "downloadstatus.h"
#include "browserservice.h"
#include "persistenttabmodel.h"
#include "privatetabmodel.h"
#include "declarativehistorymodel.h"
#include "declarativetabfiltermodel.h"
#include "declarativewebcontainer.h"
#include <qmoznativeview.h>
#include "declarativeloginmodel.h"
#include "loginfiltermodel.h"
#include "datafetcher.h"
#include "inputregion.h"
#include "hostedthumbnailgrabber.h"
#include "searchenginemodel.h"
#include "secureaction.h"
#include "faviconmanager.h"
#include "bookmarkmanager.h"
#include "webapp.h"

#include <webengine.h>
#include "browserbranding.h"

#ifdef HAS_BOOSTER
#include <MDeclarativeCache>
#endif

#include <signal.h>

static QObject *search_model_factory(QQmlEngine *, QJSEngine *)
{
    return new SearchEngineModel;
}

static QObject *faviconmanager_factory(QQmlEngine *, QJSEngine *)
{
    return FaviconManager::instance();
}

static QObject *bookmarkmanager_factory(QQmlEngine *, QJSEngine *)
{
    return BookmarkManager::instance();
}

Q_DECL_EXPORT int main(int argc, char *argv[])
{
    // Ignore SIGPIPE
    // JB#58602 and mozilla bugs:
    // https://bugzilla.mozilla.org/show_bug.cgi?id=767815#c3
    // https://bugzilla.mozilla.org/show_bug.cgi?id=886166
    signal(SIGPIPE, SIG_IGN);

    // Disable crash guard and prefer egl for webgl.
    setenv("MOZ_DISABLE_CRASH_GUARD", "1", 1);
    setenv("MOZ_WEBGL_PREFER_EGL", "1", 1);

    QQuickWindow::setDefaultAlphaBuffer(true);

    if (!qgetenv("QML_DEBUGGING_ENABLED").isEmpty()) {
        QQmlDebuggingEnabler qmlDebuggingEnabler;
    }

#ifdef HAS_BOOSTER
    QScopedPointer<QGuiApplication> app(MDeclarativeCache::qApplication(argc, argv));
    QScopedPointer<QQuickView> view(MDeclarativeCache::qQuickView());
#else
    QScopedPointer<QGuiApplication> app(new QGuiApplication(argc, argv));
    QScopedPointer<QQuickView> view(new QQuickView);
#endif
#ifdef BROWSER_QML_IMPORT_PATH
    // A browser installed next to the system one brings its own copies of the
    // WebView and engine QML modules; find those before the system ones.
    view->engine()->addImportPath(QStringLiteral(BROWSER_QML_IMPORT_PATH));
#endif
    app->setQuitOnLastWindowClosed(false);
    app->setAttribute(Qt::AA_SynthesizeTouchForUnhandledMouseEvents, true);

    if (WebApp::requested(app->arguments())) {
        // Same names as the browser: they choose the sandbox's data dirs.
        app->setApplicationName(QStringLiteral("browser"));
        app->setOrganizationName(QStringLiteral("org.sailfishos"));
        app->setQuitOnLastWindowClosed(true);
        return WebApp::run(app.data(), view.data());
    }
    BrowserService *service = new BrowserService(app.data());
    // Handle command line launch
    if (!service->registered()) {

        QDBusMessage message;
        if (app->arguments().contains("-dumpMemory")) {
            int index = app->arguments().indexOf("-dumpMemory");
            QString fileName;
            if (index + 1 < app->arguments().size()) {
                fileName = app->arguments().at(index + 1);
            }

            message = QDBusMessage::createMethodCall(service->serviceName(), "/",
                                                     service->serviceName(), "dumpMemoryInfo");
            message.setArguments(QVariantList() << fileName);
        } else {
            message = QDBusMessage::createMethodCall(service->serviceName(), "/",
                                                     service->serviceName(), "openUrl");
            QStringList args;
            // Pass url argument if given
            if (app->arguments().count() > 1) {
                args << app->arguments().at(1);
            }
            message.setArguments(QVariantList() << args);
        }

        QDBusConnection::sessionBus().asyncCall(message);
        if (QCoreApplication::hasPendingEvents()) {
            QCoreApplication::processEvents();
        }

        return 0;
    }

    BrowserUIService *uiService = new BrowserUIService(app.data());

    QString translationPath("/usr/share/translations/");
    QTranslator engineeringEnglish;
    engineeringEnglish.load("sailfish-browser_eng_en", translationPath);
    qApp->installTranslator(&engineeringEnglish);

    QTranslator translator;
    translator.load(QLocale(), "sailfish-browser", "-", translationPath);
    qApp->installTranslator(&translator);

#ifdef BROWSER_APP_NAME
    const QString appName = QStringLiteral(BROWSER_APP_NAME);
    // Label the covers, which otherwise look like the system browser's.
    const QString coverLabel = appName;
#else
    //% "Browser"
    const QString appName = qtTrId("sailfish-browser-ap-name");
    const QString coverLabel;
#endif
    view->setTitle(appName);
    view->rootContext()->setContextProperty(QStringLiteral("browserIcon"),
                                            QStringLiteral(BROWSER_APP_ICON));
    view->rootContext()->setContextProperty(QStringLiteral("browserCoverLabel"), coverLabel);

    app->setApplicationName(QStringLiteral("browser"));
    app->setOrganizationName(QStringLiteral("org.sailfishos"));

    const char *uri = "Sailfish.Browser";

    // Use QtQuick 2.1 for Sailfish.Browser imports
    qmlRegisterRevision<QQuickItem, 1>(uri, 1, 0);
    qmlRegisterRevision<QWindow, 1>(uri, 1, 0);

    qmlRegisterUncreatableType<DeclarativeTabModel>(uri, 1, 0, "TabModel", "TabModel is abstract!");
    qmlRegisterUncreatableType<PrivateTabModel>(uri, 1, 0, "PrivateTabModel", "");

    // non-captive portal content
    qmlRegisterType<DeclarativeBookmarkModel>(uri, 1, 0, "BookmarkModel");
    qmlRegisterUncreatableType<PersistentTabModel>(uri, 1, 0, "PersistentTabModel", "");
    qmlRegisterType<DeclarativeHistoryModel>(uri, 1, 0, "HistoryModel");
    qmlRegisterType<BookmarkFilterModel>(uri, 1, 0, "BookmarkFilterModel");
    qmlRegisterType<DeclarativeLoginModel>(uri, 1, 0, "LoginModel");
    qmlRegisterType<LoginFilterModel>(uri, 1, 0, "LoginFilterModel");
    qmlRegisterType<DeclarativeTabFilterModel>(uri, 1, 0, "TabFilterModel");
    qmlRegisterSingletonType<BookmarkManager>(uri, 1, 0, "BookmarkManager", bookmarkmanager_factory);

    qmlRegisterSingletonType<FaviconManager>(uri, 1, 0, "FaviconManager", faviconmanager_factory);
    qmlRegisterUncreatableType<DownloadStatus>(uri, 1, 0, "DownloadStatus", "");
    qmlRegisterType<DeclarativeWebContainer>(uri, 1, 0, "WebContainer");
    if (DeclarativeWebContainer::nativePresentationEnabled()) {
        qmlRegisterType<QMozNativeView>(uri, 1, 0, "BrowserContentView");
    } else {
        qmlRegisterType<QuickMozView>(uri, 1, 0, "BrowserContentView");
    }
    qmlRegisterType<DesktopBookmarkWriter>(uri, 1, 0, "DesktopBookmarkWriter");
    qmlRegisterType<DataFetcher>(uri, 1, 0, "DataFetcher");
    qmlRegisterType<InputRegion>(uri, 1, 0, "InputRegion");
    qmlRegisterType<HostedThumbnailGrabber>(uri, 1, 0, "HostedThumbnailGrabber");
    qmlRegisterType<SecureAction>(uri, 1, 0, "SecureAction");
    qmlRegisterSingletonType<SearchEngineModel>(uri, 1, 0, "SearchEngineModel", search_model_factory);

    Browser *browser = new Browser(view.data(), DEPLOYMENT_PATH, app.data());

    // A browser started only to hand a web app's link to the app quits again:
    // the home screen would otherwise show its window as a running browser.
    static bool browserShown = false;
    QObject::connect(view.data(), &QWindow::visibleChanged, [](bool visible) {
        if (visible && !browserShown) {
            // Apps added to the app grid by earlier versions get packages,
            // which needs the person to confirm each: only once the browser
            // is in use, not when it is started in the background.
            QTimer::singleShot(3000, &WebApp::offerPackages);
        }
        browserShown = browserShown || visible;
    });
    auto quitIfOnlyForLink = []() {
        QTimer::singleShot(3000, qApp, []() {
            if (browserShown) {
                return;
            }
            qInfo() << "Browser was started only for a web app: quitting";
            SailfishOS::WebEngine *engine = SailfishOS::WebEngine::instance();
            QObject::connect(engine, &SailfishOS::WebEngine::contextDestroyed, qApp, []() { qApp->exit(); });
            if (engine->isInitialized()) {
                engine->stopEmbedding();
            } else {
                QObject::connect(engine, &SailfishOS::WebEngine::initialized, engine, [engine]() {
                    engine->stopEmbedding();
                });
            }
            // Like closing the browser: do not linger if the engine hangs.
            QTimer::singleShot(15000, qApp, []() { qApp->exit(); });
        });
    };

    // A web app's link from the app grid starts the app without showing the
    // browser, which may have been started just to open the link.
    auto openUrl = [browser, quitIfOnlyForLink](const QString &url) {
        if (WebApp::openLink(url)) {
            quitIfOnlyForLink();
        } else {
            browser->openUrl(url);
        }
    };
    browser->connect(service, &BrowserService::openUrlRequested,
                     browser, openUrl);
    browser->connect(service, &BrowserService::activateNewTabViewRequested,
                     browser, &Browser::openNewTabView);
    browser->connect(service, &BrowserService::dumpMemoryInfoRequested,
                     browser, &Browser::dumpMemoryInfo);

    if (uiService) {
        browser->connect(uiService, &BrowserUIService::openUrlRequested,
                        browser, openUrl);
        browser->connect(uiService, &BrowserUIService::openSettingsRequested,
                        browser, &Browser::openSettings);
        browser->connect(uiService, &BrowserUIService::activateNewTabViewRequested,
                        browser, &Browser::openNewTabView);
        browser->connect(uiService, &BrowserUIService::showChrome,
                        browser, &Browser::showChrome);
        browser->connect(uiService, &BrowserUIService::notificationActivated,
                        browser, &Browser::activateNotification);
    }

    browser->connect(service, &BrowserService::cancelTransferRequested,
                     browser, &Browser::cancelDownload);
    browser->connect(service, &BrowserService::restartTransferRequested,
                     browser, &Browser::restartDownload);
    // Started with a web app's link: start the app, keep the browser hidden.
    if (app->arguments().count() >= 2 && WebApp::openLink(app->arguments().last())) {
        quitIfOnlyForLink();
    } else {
        browser->load();
    }
    QTimer::singleShot(0, &WebApp::maintainDesktopEntries);
    return app->exec();
}
