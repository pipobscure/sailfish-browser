/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this file,
 * You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "webapp.h"

#include <algorithm>

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QDir>
#include <QGuiApplication>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickView>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QtQml>
#include <QFileInfo>

#include <webengine.h>
#include <webenginesettings.h>

namespace {
// Not an option: the sandbox only lets the browser's launcher start it with
// arguments matching its Exec line, "%U", which takes no options.
const auto WebAppScheme = QStringLiteral("x-webapp:");
const auto BrowserService = QStringLiteral("org.sailfishos.browser");

// D-Bus name elements may contain only [A-Za-z0-9_] and must not start with a
// digit; desktop files written by DesktopBookmarkWriter use such ids.
bool validId(const QString &id)
{
    static const QRegularExpression pattern(QStringLiteral("^[A-Za-z_][A-Za-z0-9_]{0,63}$"));
    return pattern.match(id).hasMatch();
}
}

bool WebApp::requested(const QStringList &arguments)
{
    return arguments.value(1).startsWith(WebAppScheme);
}

QString WebApp::serviceName(const QString &id)
{
    return BrowserService + QStringLiteral(".webapp.") + id;
}

QString WebApp::browserWindowClassPrefix()
{
    return BrowserService;
}

WebApp::WebApp(const QString &id, const QUrl &startUrl, const QString &name, QObject *parent)
    : QObject(parent)
    , m_id(id)
    , m_name(name.isEmpty() ? startUrl.host() : name)
    , m_startUrl(startUrl)
{
    // Without a manifest the app covers its whole origin.
    m_scope.setScheme(startUrl.scheme());
    m_scope.setHost(startUrl.host());
    m_scope.setPort(startUrl.port());
    m_scope.setPath(QStringLiteral("/"));
}

bool WebApp::inScope(const QUrl &url) const
{
    // The view reports an empty url before the first load.
    if (url.isEmpty() || url.scheme() == QLatin1String("about") || url.scheme() == QLatin1String("data")
            || url.scheme() == QLatin1String("blob")) {
        return true;
    }
    const QString path = url.path().isEmpty() ? QStringLiteral("/") : url.path();
    return url.scheme() == m_scope.scheme()
            && url.host() == m_scope.host()
            && url.port() == m_scope.port()
            && path.startsWith(m_scope.path());
}

void WebApp::openExternally(const QUrl &url) const
{
    qInfo() << "Web app" << m_id << "opens" << url << "in the browser";
    QDBusMessage message = QDBusMessage::createMethodCall(
                BrowserService, QStringLiteral("/"), BrowserService, QStringLiteral("openUrl"));
    message.setArguments(QVariantList() << QStringList(url.toString()));
    QDBusConnection::sessionBus().asyncCall(message);
}

QString WebApp::useWindowClass(const QString &prefix)
{
    // Qt names the Wayland surface class (xdg app_id) after the reversed
    // organization domain followed by the executable's base name. The domain
    // has no other use on Linux.
    QStringList domain = prefix.split(QLatin1Char('.'), QString::SkipEmptyParts);
    std::reverse(domain.begin(), domain.end());
    QCoreApplication::setOrganizationDomain(domain.join(QLatin1Char('.')));
    return windowClassFor(prefix);
}

QString WebApp::windowClassFor(const QString &prefix)
{
    return prefix + QLatin1Char('.')
            + QFileInfo(QCoreApplication::applicationFilePath()).baseName();
}

void WebApp::activate()
{
    emit activationRequested();
}

int WebApp::run(QGuiApplication *app, QQuickView *view)
{
    const QStringList arguments = app->arguments();
    const QString id = arguments.value(1).mid(WebAppScheme.length());
    const QUrl startUrl(arguments.value(2));
    const QString name = arguments.value(3);
    if (!validId(id) || !startUrl.isValid()
            || (startUrl.scheme() != QLatin1String("https") && startUrl.scheme() != QLatin1String("http"))) {
        qWarning() << "Usage:" << arguments.value(0) << WebAppScheme + QStringLiteral("<id>") << "<url> [<name>]";
        return 1;
    }

    // One instance per app: hand a second launch to the running one.
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.registerService(serviceName(id))) {
        QDBusMessage message = QDBusMessage::createMethodCall(
                    serviceName(id), QStringLiteral("/"),
                    QStringLiteral("org.sailfishos.browser.webapp"), QStringLiteral("activate"));
        bus.call(message, QDBus::NoBlock);
        return 0;
    }

    WebApp *webApp = new WebApp(id, startUrl, name, app);
    bus.registerObject(QStringLiteral("/"), webApp, QDBusConnection::ExportScriptableSlots);

    // Each app keeps its own Gecko profile: a profile can only be used by one
    // engine at a time, and an app's storage, service workers and caches
    // belong to it rather than to the browser.
    const QString profile = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
            + QStringLiteral("/webapps/") + id;
    QDir().mkpath(profile);
    SailfishOS::WebEngine::initialize(profile);
    SailfishOS::WebEngineSettings::initialize();

    QObject::connect(webApp, &WebApp::activationRequested, view, [view]() {
        view->showFullScreen();
        view->raise();
        view->requestActivate();
    });

    view->setTitle(webApp->name());
    qInfo() << "Web app window class" << useWindowClass(windowClassPrefix(id));
    view->rootContext()->setContextProperty(QStringLiteral("WebApp"), webApp);
    view->setSource(QUrl::fromLocalFile(QStringLiteral(DEPLOYMENT_PATH "webapp.qml")));
    view->showFullScreen();
    return app->exec();
}
