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
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QSaveFile>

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

    // The manifest seen on an earlier run decides the scope until the page
    // has loaded again.
    m_dataDir = dataDirectory(id);
    QFile stored(m_dataDir + QStringLiteral("/manifest.json"));
    if (stored.open(QIODevice::ReadOnly)) {
        const QJsonObject saved = QJsonDocument::fromJson(stored.readAll()).object();
        applyManifest(saved.value(QStringLiteral("manifest")).toObject(),
                      QUrl(saved.value(QStringLiteral("url")).toString()));
    }
}

QString WebApp::dataDirectory(const QString &id)
{
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
            + QStringLiteral("/webapps/") + id;
}

namespace {
bool sameOrigin(const QUrl &a, const QUrl &b)
{
    return a.scheme() == b.scheme() && a.host() == b.host() && a.port() == b.port();
}

// The longest side of an icon's "sizes", 0 when unknown, -1 for "any".
int iconSize(const QString &sizes)
{
    int best = 0;
    for (const QString &size : sizes.split(QLatin1Char(' '), QString::SkipEmptyParts)) {
        if (size.compare(QLatin1String("any"), Qt::CaseInsensitive) == 0) {
            return -1;
        }
        const QStringList wh = size.toLower().split(QLatin1Char('x'));
        if (wh.size() == 2) {
            best = qMax(best, qMax(wh.at(0).toInt(), wh.at(1).toInt()));
        }
    }
    return best;
}
}

void WebApp::applyManifest(const QJsonObject &manifest, const QUrl &manifestUrl)
{
    if (manifest.isEmpty() || !manifestUrl.isValid()) {
        return;
    }

    // https://www.w3.org/TR/appmanifest/#scope-member: the scope must be
    // same-origin with the start url, which must be inside it; the default
    // is the start url's directory.
    QUrl scope = manifestUrl.resolved(QUrl(manifest.value(QStringLiteral("scope")).toString()));
    if (manifest.value(QStringLiteral("scope")).toString().isEmpty()) {
        scope = m_startUrl.resolved(QUrl(QStringLiteral(".")));
    }
    scope.setQuery(QString());
    scope.setFragment(QString());
    if (sameOrigin(scope, m_startUrl) && m_startUrl.path().startsWith(scope.path())) {
        m_scope = scope;
    }
}

void WebApp::useManifest(const QString &href)
{
    const QUrl manifestUrl(href);
    if (href.isEmpty() || !manifestUrl.isValid()
            || (manifestUrl.scheme() != QLatin1String("https")
                && manifestUrl.scheme() != QLatin1String("http"))) {
        return;
    }
    if (!m_network) {
        m_network = new QNetworkAccessManager(this);
    }

    QNetworkReply *reply = m_network->get(QNetworkRequest(manifestUrl));
    connect(reply, &QNetworkReply::finished, this, [this, reply, manifestUrl]() {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            qWarning() << "Web app" << m_id << "could not load its manifest" << reply->errorString();
            return;
        }
        const QJsonObject manifest = QJsonDocument::fromJson(reply->readAll()).object();
        if (manifest.isEmpty()) {
            return;
        }
        applyManifest(manifest, manifestUrl);

        QDir().mkpath(m_dataDir);
        QSaveFile stored(m_dataDir + QStringLiteral("/manifest.json"));
        if (stored.open(QIODevice::WriteOnly)) {
            QJsonObject saved;
            saved.insert(QStringLiteral("url"), manifestUrl.toString());
            saved.insert(QStringLiteral("manifest"), manifest);
            stored.write(QJsonDocument(saved).toJson());
            stored.commit();
        }

        // The launcher label: short_name is meant for it.
        QString name = manifest.value(QStringLiteral("short_name")).toString().trimmed();
        if (name.isEmpty()) {
            name = manifest.value(QStringLiteral("name")).toString().trimmed();
        }

        // Prefer an icon for any purpose (not only maskable or monochrome)
        // and the smallest one that is still large enough for the launcher,
        // else the largest.
        const int wanted = 256;
        QUrl iconUrl;
        int iconScore = 0;
        for (const QJsonValue &value : manifest.value(QStringLiteral("icons")).toArray()) {
            const QJsonObject icon = value.toObject();
            const QString purpose = icon.value(QStringLiteral("purpose")).toString(QStringLiteral("any"));
            if (!purpose.split(QLatin1Char(' ')).contains(QLatin1String("any"))) {
                continue;
            }
            const QString src = icon.value(QStringLiteral("src")).toString();
            if (src.isEmpty()) {
                continue;
            }
            int size = iconSize(icon.value(QStringLiteral("sizes")).toString());
            if (size < 0) {
                size = wanted;   // "any": scalable
            }
            const int score = size >= wanted ? 100000 - size : size;
            if (!iconUrl.isValid() || score > iconScore) {
                iconUrl = manifestUrl.resolved(QUrl(src));
                iconScore = score;
            }
        }

        if (!name.isEmpty()) {
            m_name = name;
        }
        if (iconUrl.isValid()) {
            saveIcon(iconUrl);
        } else {
            updateDesktopEntry(m_name, QString());
        }
    });
}

void WebApp::discoverManifest()
{
    if (!m_network) {
        m_network = new QNetworkAccessManager(this);
    }
    QNetworkRequest request(m_startUrl);
    request.setAttribute(QNetworkRequest::FollowRedirectsAttribute, true);
    QNetworkReply *reply = m_network->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            qWarning() << "Web app" << m_id << "could not load its start page" << reply->errorString();
            return;
        }
        // <link rel="manifest" href="..."> in either attribute order.
        const QString html = QString::fromUtf8(reply->read(512 * 1024));
        static const QRegularExpression link(
                    QStringLiteral("<link\\b[^>]*\\brel\\s*=\\s*[\"']?[^\"'>]*\\bmanifest\\b[^>]*>"),
                    QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression href(
                    QStringLiteral("\\bhref\\s*=\\s*(?:\"([^\"]*)\"|'([^']*)'|([^\\s>]+))"),
                    QRegularExpression::CaseInsensitiveOption);
        const QRegularExpressionMatch linkMatch = link.match(html);
        if (!linkMatch.hasMatch()) {
            qInfo() << "Web app" << m_id << "has no manifest";
            updateDesktopEntry(m_name, QString());
            return;
        }
        const QRegularExpressionMatch hrefMatch = href.match(linkMatch.captured(0));
        QString value = hrefMatch.captured(1) + hrefMatch.captured(2) + hrefMatch.captured(3);
        value.replace(QLatin1String("&amp;"), QLatin1String("&"));
        const QUrl manifestUrl = reply->url().resolved(QUrl(value));
        qInfo() << "Web app" << m_id << "manifest" << manifestUrl;
        useManifest(manifestUrl.toString());
    });
}

void WebApp::saveIcon(const QUrl &iconUrl)
{
    QNetworkReply *reply = m_network->get(QNetworkRequest(iconUrl));
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        reply->deleteLater();
        QImage image;
        if (reply->error() != QNetworkReply::NoError || !image.loadFromData(reply->readAll())) {
            qWarning() << "Web app" << m_id << "could not load its icon" << reply->url();
            updateDesktopEntry(m_name, QString());
            return;
        }
        if (qMax(image.width(), image.height()) > 512) {
            image = image.scaled(512, 512, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        }
        const QString path = m_dataDir + QStringLiteral("/icon.png");
        QSaveFile file(path);
        if (file.open(QIODevice::WriteOnly) && image.save(&file, "PNG") && file.commit()) {
            updateDesktopEntry(m_name, path);
        }
    });
}

void WebApp::updateDesktopEntry(const QString &name, const QString &iconPath)
{
    // The browser records where it wrote the app's desktop entry; entries
    // from older versions are found by the app's id in their Exec line.
    QString desktopPath;
    QFile pointer(m_dataDir + QStringLiteral("/desktop-entry"));
    if (pointer.open(QIODevice::ReadOnly)) {
        desktopPath = QString::fromUtf8(pointer.readAll()).trimmed();
    } else {
        const QString dir = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
                + QStringLiteral("/applications");
        const QByteArray marker = QStringLiteral("x-webapp:%1 ").arg(m_id).toUtf8();
        for (const QFileInfo &entry : QDir(dir).entryInfoList(QStringList(QStringLiteral("*.desktop")), QDir::Files)) {
            QFile candidate(entry.filePath());
            if (candidate.open(QIODevice::ReadOnly) && candidate.readAll().contains(marker)) {
                desktopPath = entry.filePath();
                break;
            }
        }
    }
    if (desktopPath.isEmpty()) {
        return;
    }
    QFile desktop(desktopPath);
    if (!desktop.open(QIODevice::ReadOnly)) {
        return;
    }
    QStringList lines = QString::fromUtf8(desktop.readAll()).split(QLatin1Char('\n'));
    desktop.close();

    bool changed = false;
    for (QString &line : lines) {
        QString updated = line;
        if (!name.isEmpty() && (line.startsWith(QLatin1String("Name=")) || line.startsWith(QLatin1String("Comment=")))) {
            updated = line.left(line.indexOf(QLatin1Char('=')) + 1) + QString(name).remove(QLatin1Char('\n'));
        } else if (!iconPath.isEmpty() && line.startsWith(QLatin1String("Icon="))) {
            updated = QStringLiteral("Icon=") + iconPath;
        }
        if (updated != line) {
            line = updated;
            changed = true;
        }
    }
    if (!changed) {
        return;
    }
    // Written by rename so the launcher notices the change.
    QSaveFile out(desktopPath);
    if (out.open(QIODevice::WriteOnly)) {
        out.write(lines.join(QLatin1Char('\n')).toUtf8());
        out.commit();
    }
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
    const QString profile = dataDirectory(id);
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
    webApp->discoverManifest();
    return app->exec();
}
