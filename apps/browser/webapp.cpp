/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this file,
 * You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "webapp.h"

#include <algorithm>

#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDBusReply>
#include <QDir>
#include <QGuiApplication>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickView>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QtQml>
#include <QFileInfo>
#include <QHash>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QSaveFile>

#include <webengine.h>
#include <webenginesettings.h>

#include "faviconmanager.h"

namespace {
// Not an option: the sandbox only lets the browser's launcher start it with
// arguments matching its Exec line, "%U", which takes no options.
const auto WebAppScheme = QStringLiteral("x-webapp:");
const auto LaunchArgument = QStringLiteral("x-webapp:launch");
// Marks the start page link of an app in the app grid: #x-webapp=<id>.
const auto LinkMarker = QStringLiteral("x-webapp=");
const auto BrowserService = QStringLiteral("org.sailfishos.browser");
const auto WebAppInterface = QStringLiteral("org.sailfishos.browser.webapp");
// A launch that never gets its app gives up after this long.
const int LauncherIdleTimeout = 30000;

// D-Bus name elements may contain only [A-Za-z0-9_] and must not start with a
// digit; desktop files written by DesktopBookmarkWriter use such ids.
bool validId(const QString &id)
{
    static const QRegularExpression pattern(QStringLiteral("^[A-Za-z_][A-Za-z0-9_]{0,63}$"));
    return pattern.match(id).hasMatch();
}

bool webUrl(const QUrl &url)
{
    return url.isValid() && (url.scheme() == QLatin1String("https") || url.scheme() == QLatin1String("http"));
}

QString webAppsDirectory()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
            + QStringLiteral("/webapps");
}

QString applicationsDirectory()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
            + QStringLiteral("/applications");
}

// The app id in an app grid link, empty when the link is not one.
QString linkId(const QUrl &url)
{
    static const QRegularExpression marker(
                QStringLiteral("(?:^|&)x-webapp=([A-Za-z_][A-Za-z0-9_]{0,63})$"));
    if (!webUrl(url)) {
        return QString();
    }
    return marker.match(url.fragment(QUrl::FullyEncoded)).captured(1);
}

QString unescapeDesktopEntryValue(const QString &value)
{
    QString unescaped;
    unescaped.reserve(value.size());
    for (int i = 0; i < value.size(); ++i) {
        if (value.at(i) != QLatin1Char('\\') || i + 1 == value.size()) {
            unescaped.append(value.at(i));
            continue;
        }
        switch (value.at(++i).unicode()) {
        case 's': unescaped.append(QLatin1Char(' ')); break;
        case 'n': unescaped.append(QLatin1Char('\n')); break;
        case 't': unescaped.append(QLatin1Char('\t')); break;
        case 'r': unescaped.append(QLatin1Char('\r')); break;
        default: unescaped.append(value.at(i)); break;
        }
    }
    return unescaped;
}

// A key's value in the [Desktop Entry] group, unescaped.
QString desktopEntryValue(const QStringList &lines, const QString &key)
{
    bool inGroup = false;
    const QString prefix = key + QLatin1Char('=');
    for (const QString &line : lines) {
        if (line.startsWith(QLatin1Char('['))) {
            inGroup = line.trimmed() == QLatin1String("[Desktop Entry]");
        } else if (inGroup && line.startsWith(prefix)) {
            return unescapeDesktopEntryValue(line.mid(prefix.length()));
        }
    }
    return QString();
}

// The arguments of an Exec value, unquoted as the Desktop Entry
// Specification asks.
QStringList execArguments(const QString &exec)
{
    QStringList arguments;
    QString argument;
    bool inArgument = false;
    bool quoted = false;
    for (int i = 0; i < exec.size(); ++i) {
        const QChar character = exec.at(i);
        if (quoted) {
            if (character == QLatin1Char('"')) {
                quoted = false;
            } else if (character == QLatin1Char('\\') && i + 1 < exec.size()) {
                argument.append(exec.at(++i));
            } else {
                argument.append(character);
            }
        } else if (character == QLatin1Char('"')) {
            quoted = true;
            inArgument = true;
        } else if (character == QLatin1Char(' ')) {
            if (inArgument) {
                arguments.append(argument);
                argument.clear();
                inArgument = false;
            }
        } else {
            argument.append(character);
            inArgument = true;
        }
    }
    if (inArgument) {
        arguments.append(argument);
    }
    for (QString &each : arguments) {
        each.replace(QStringLiteral("%%"), QStringLiteral("%"));
    }
    return arguments;
}

QStringList readDesktopEntry(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return QStringList();
    }
    return QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'));
}

// The web app an entry in the app grid starts, if any: a link of this
// version or an application entry of an older one.
QString entryAppId(const QStringList &lines)
{
    const QString type = desktopEntryValue(lines, QStringLiteral("Type"));
    if (type == QLatin1String("Link")) {
        return linkId(QUrl(desktopEntryValue(lines, QStringLiteral("URL"))));
    }
    if (type == QLatin1String("Application")) {
        for (const QString &argument : execArguments(desktopEntryValue(lines, QStringLiteral("Exec")))) {
            if (argument.startsWith(WebAppScheme) && argument != LaunchArgument) {
                const QString id = argument.mid(WebAppScheme.length());
                return validId(id) ? id : QString();
            }
        }
    }
    return QString();
}

// Web app entries in the app grid by app id.
QHash<QString, QString> webAppEntries()
{
    QHash<QString, QString> entries;
    const QFileInfoList files = QDir(applicationsDirectory()).entryInfoList(
                QStringList(QStringLiteral("*.desktop")), QDir::Files);
    for (const QFileInfo &file : files) {
        const QString id = entryAppId(readDesktopEntry(file.filePath()));
        if (!id.isEmpty()) {
            entries.insert(id, file.filePath());
        }
    }
    return entries;
}

bool writeFile(const QString &path, const QByteArray &data)
{
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size() && file.commit();
}

// Turns an application entry of an older version into a link. Returns false
// when the entry is not one or could not be rewritten.
// Returns the path of the new link entry, or an empty string.
QString migrateEntry(const QString &path, const QString &id)
{
    QStringList lines = readDesktopEntry(path);
    if (desktopEntryValue(lines, QStringLiteral("Type")) != QLatin1String("Application")) {
        return QString();
    }
    QUrl startUrl(desktopEntryValue(lines, QStringLiteral("X-Browser-WebApp-Url")));
    if (!webUrl(startUrl)) {
        // <browser> x-webapp:<id> <url> [<name>]
        const QStringList arguments = execArguments(desktopEntryValue(lines, QStringLiteral("Exec")));
        startUrl = QUrl(arguments.value(arguments.indexOf(WebAppScheme + id) + 1));
    }
    if (!webUrl(startUrl)) {
        return QString();
    }

    QStringList migrated;
    bool inGroup = false;
    for (const QString &line : lines) {
        if (line.startsWith(QLatin1Char('['))) {
            inGroup = line.trimmed() == QLatin1String("[Desktop Entry]");
        } else if (inGroup && (line.startsWith(QLatin1String("Exec="))
                               || line.startsWith(QLatin1String("X-apkd-packageName="))
                               || line.startsWith(QLatin1String("X-Browser-WebApp-Url=")))) {
            continue;
        } else if (inGroup && line.startsWith(QLatin1String("Type="))) {
            migrated.append(QStringLiteral("Type=Link"));
            migrated.append(QStringLiteral("URL=") + WebApp::linkUrl(startUrl, id).replace(QLatin1Char('\\'), QStringLiteral("\\\\")));
            migrated.append(QStringLiteral("X-Browser-WebApp-Url=")
                            + startUrl.toString().replace(QLatin1Char('\\'), QStringLiteral("\\\\")));
            continue;
        }
        migrated.append(line);
    }
    // Under a new name: the home screen keeps the type of an entry it has
    // seen, and refuses to launch an application entry that became a link.
    QString linkPath = path;
    linkPath.replace(QRegularExpression(QStringLiteral("\\.desktop$")), QStringLiteral("-link.desktop"));
    if (linkPath == path || !writeFile(linkPath, migrated.join(QLatin1Char('\n')).toUtf8())) {
        return QString();
    }
    QFile::remove(path);
    qInfo() << "Web app" << id << "entry" << linkPath << "is now a link to" << startUrl;
    return linkPath;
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
    loadIcon();
}

QString WebApp::dataDirectory(const QString &id)
{
    return webAppsDirectory() + QLatin1Char('/') + id;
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
            setName(name);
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
            emit iconPathChanged();
            // The file keeps its name: clear the icon first so that images
            // showing it load it again.
            m_icon = QUrl();
            emit iconChanged();
            loadIcon();
        }
    });
}

void WebApp::setName(const QString &name)
{
    if (m_name != name) {
        m_name = name;
        emit nameChanged();
    }
}

void WebApp::loadIcon()
{
    // The icon from the manifest, else the one the app was added with: the
    // page's favicon as a data url, a file or a theme icon name.
    QUrl icon;
    const QString saved = m_dataDir + QStringLiteral("/icon.png");
    if (QFileInfo(saved).isFile()) {
        icon = QUrl::fromLocalFile(saved);
    } else {
        QFile desktop(desktopEntryPath());
        if (desktop.open(QIODevice::ReadOnly)) {
            for (const QByteArray &line : desktop.readAll().split('\n')) {
                if (!line.startsWith("Icon=")) {
                    continue;
                }
                const QString value = QString::fromUtf8(line.mid(5)).trimmed();
                if (value.startsWith(QLatin1String("data:image/"))) {
                    icon = QUrl(value);
                } else if (value.startsWith(QLatin1Char('/'))) {
                    icon = QUrl::fromLocalFile(value);
                } else if (!value.isEmpty() && value != FaviconManager::defaultDesktopBookmarkIcon()) {
                    icon = QUrl(QStringLiteral("image://theme/") + value);
                }
                break;
            }
        }
    }
    if (m_icon != icon) {
        m_icon = icon;
        emit iconChanged();
    }
}

QString WebApp::desktopEntryPath() const
{
    return desktopEntry(m_id);
}

void WebApp::updateDesktopEntry(const QString &name, const QString &iconPath)
{
    const QString desktopPath = desktopEntryPath();
    if (desktopPath.isEmpty()) {
        return;
    }
    QStringList lines = readDesktopEntry(desktopPath);
    if (lines.isEmpty()) {
        return;
    }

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

void WebApp::activateNotification(const QString &name, const QString &action, const QString &origin)
{
    emit activationRequested();
    emit notificationActivated(name, action, origin);
}

QString WebApp::iconPath() const
{
    const QString path = m_dataDir + QStringLiteral("/icon.png");
    return QFileInfo::exists(path) ? path : QString();
}

QString WebApp::linkUrl(const QUrl &startUrl, const QString &id)
{
    // Another browser opening the link just shows the start page.
    QUrl link(startUrl);
    const QString fragment = startUrl.fragment(QUrl::FullyEncoded);
    link.setFragment((fragment.isEmpty() ? QString() : fragment + QLatin1Char('&')) + LinkMarker + id,
                     QUrl::TolerantMode);
    return link.toString(QUrl::FullyEncoded);
}

QString WebApp::desktopEntry(const QString &id)
{
    // The browser records where it wrote the app's desktop entry; entries
    // from older versions, and another entry of an app added twice, are
    // found by the app's id.
    QFile pointer(dataDirectory(id) + QStringLiteral("/desktop-entry"));
    if (pointer.open(QIODevice::ReadOnly)) {
        const QString path = QString::fromUtf8(pointer.readAll()).trimmed();
        if (QFileInfo::exists(path)) {
            return path;
        }
    }
    return webAppEntries().value(id);
}

bool WebApp::openLink(const QString &url)
{
    const QString id = linkId(QUrl(url));
    if (id.isEmpty() || !QFileInfo(dataDirectory(id)).isDir()) {
        return false;
    }
    // The app starts where its entry says, whatever else the link holds.
    const QStringList entry = readDesktopEntry(desktopEntry(id));
    const QUrl startUrl(desktopEntryValue(entry, QStringLiteral("X-Browser-WebApp-Url")));
    if (linkId(QUrl(desktopEntryValue(entry, QStringLiteral("URL")))) != id || !webUrl(startUrl)) {
        return false;
    }
    const QString name = desktopEntryValue(entry, QStringLiteral("Name"));

    // A running app shows itself; otherwise the launcher starts it.
    qInfo() << "Opening web app" << id;
    QDBusConnection bus = QDBusConnection::sessionBus();
    QDBusPendingCallWatcher *activation = new QDBusPendingCallWatcher(bus.asyncCall(
                QDBusMessage::createMethodCall(serviceName(id), QStringLiteral("/"),
                                               WebAppInterface, QStringLiteral("activate"))));
    QObject::connect(activation, &QDBusPendingCallWatcher::finished, [=](QDBusPendingCallWatcher *call) {
        call->deleteLater();
        if (!call->isError()) {
            return;
        }
        QDBusMessage launch = QDBusMessage::createMethodCall(
                    WebAppLauncher::serviceName(), WebAppLauncher::objectPath(),
                    WebAppLauncher::serviceName(), QStringLiteral("launch"));
        launch.setArguments(QVariantList() << id << startUrl.toString() << name);
        QDBusPendingCallWatcher *launched = new QDBusPendingCallWatcher(bus.asyncCall(launch));
        QObject::connect(launched, &QDBusPendingCallWatcher::finished, [id](QDBusPendingCallWatcher *call) {
            call->deleteLater();
            if (call->isError()) {
                qWarning() << "Could not start web app" << id << call->error().message();
            }
        });
    });
    return true;
}

// The last guard before an app's data, its logins included, is deleted:
// keep it while any desktop entry mentions the app at all, whatever its form.
static bool mentionedInEntries(const QString &id)
{
    const QByteArray needle = id.toUtf8();
    QDir dir(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
             + QStringLiteral("/applications"));
    for (const QFileInfo &entry : dir.entryInfoList(QStringList(QStringLiteral("*.desktop")), QDir::Files)) {
        QFile file(entry.filePath());
        if (!file.open(QIODevice::ReadOnly) || file.readAll().contains(needle)) {
            // Unreadable counts as mentioning it.
            return true;
        }
    }
    return false;
}

void WebApp::maintainDesktopEntries()
{
    QHash<QString, QString> entries = webAppEntries();
    for (auto entry = entries.cbegin(); entry != entries.cend(); ++entry) {
        // Application entries of older versions cannot be deleted from the
        // app grid.
        const QString migrated = migrateEntry(entry.value(), entry.key());
        const QString path = migrated.isEmpty() ? entry.value() : migrated;

        // Links are found through the app's data, which the link needs.
        const QString dataDir = dataDirectory(entry.key());
        const QString pointer = dataDir + QStringLiteral("/desktop-entry");
        QFile recorded(pointer);
        if (!recorded.open(QIODevice::ReadOnly) || QString::fromUtf8(recorded.readAll()).trimmed() != path) {
            QDir().mkpath(dataDir);
            writeFile(pointer, path.toUtf8());
        }
    }

    // An app deleted from the app grid leaves its data behind; remove it
    // unless the app is still running. Never when the entries could not be
    // looked at.
    if (!QFileInfo(applicationsDirectory()).isDir() || !QFileInfo(applicationsDirectory()).isReadable()) {
        return;
    }
    QDBusConnectionInterface *bus = QDBusConnection::sessionBus().interface();
    QDir apps(webAppsDirectory());
    for (const QString &id : apps.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        if (!validId(id) || entries.contains(id) || !desktopEntry(id).isEmpty()
                || mentionedInEntries(id)) {
            continue;
        }
        const QDBusReply<bool> running = bus ? bus->isServiceRegistered(serviceName(id)) : QDBusReply<bool>();
        if (!running.isValid() || running.value()) {
            continue;
        }
        qInfo() << "Removing the data of deleted web app" << id;
        QDir(apps.filePath(id)).removeRecursively();
    }
}

bool WebApp::claim(const QString &id)
{
    // One instance per app: hand a second launch to the running one.
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (bus.registerService(serviceName(id))) {
        return true;
    }
    QDBusMessage message = QDBusMessage::createMethodCall(
                serviceName(id), QStringLiteral("/"), WebAppInterface, QStringLiteral("activate"));
    bus.call(message, QDBus::NoBlock);
    return false;
}

WebApp *WebApp::start(QGuiApplication *app, QQuickView *view, const QString &id,
                      const QUrl &startUrl, const QString &name)
{
    WebApp *webApp = new WebApp(id, startUrl, name, app);
    QDBusConnection::sessionBus().registerObject(QStringLiteral("/"), webApp,
                                                 QDBusConnection::ExportScriptableSlots);

    // Each app keeps its own Gecko profile: a profile can only be used by one
    // engine at a time, and an app's storage, service workers and caches
    // belong to it rather than to the browser.
    const QString profile = dataDirectory(id);
    QDir().mkpath(profile);
    SailfishOS::WebEngine::initialize(profile);
    SailfishOS::WebEngineSettings::initialize();
    // Pages see that they run as an installed app:
    // matchMedia("(display-mode: standalone)") matches. EmbedLite's
    // EmbedLiteDisplayMode applies this to the app's top-level pages.
    SailfishOS::WebEngineSettings::instance()->setPreference(
                QStringLiteral("embedlite.display_mode"), QStringLiteral("standalone"));

    QObject::connect(webApp, &WebApp::activationRequested, view, [view]() {
        view->showFullScreen();
        view->raise();
        view->requestActivate();
    });

    view->setTitle(webApp->name());
    QObject::connect(webApp, &WebApp::nameChanged, view, [view, webApp]() {
        view->setTitle(webApp->name());
    });
    qInfo() << "Web app window class" << useWindowClass(windowClassPrefix(id));
    view->rootContext()->setContextProperty(QStringLiteral("WebApp"), webApp);
    view->setSource(QUrl::fromLocalFile(QStringLiteral(DEPLOYMENT_PATH "webapp.qml")));
    view->showFullScreen();
    webApp->discoverManifest();
    return webApp;
}

int WebApp::run(QGuiApplication *app, QQuickView *view)
{
    const QStringList arguments = app->arguments();
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (arguments.value(1) == LaunchArgument) {
        WebAppLauncher *launcher = new WebAppLauncher(app, view);
        // The object first: D-Bus delivers the launch call as soon as the
        // name is ours.
        if (!bus.registerObject(WebAppLauncher::objectPath(), launcher, QDBusConnection::ExportScriptableSlots)
                || !bus.registerService(WebAppLauncher::serviceName())) {
            qWarning() << "Web app launcher could not register" << WebAppLauncher::serviceName();
            return 1;
        }
        return app->exec();
    }

    const QString id = arguments.value(1).mid(WebAppScheme.length());
    const QUrl startUrl(arguments.value(2));
    const QString name = arguments.value(3);
    if (!validId(id) || !webUrl(startUrl)) {
        qWarning() << "Usage:" << arguments.value(0) << WebAppScheme + QStringLiteral("<id>") << "<url> [<name>]";
        return 1;
    }

    if (!claim(id)) {
        return 0;
    }
    start(app, view, id, startUrl, name);
    return app->exec();
}

WebAppLauncher::WebAppLauncher(QGuiApplication *app, QQuickView *view)
    : QObject(app)
    , m_app(app)
    , m_view(view)
{
    // Started by hand, or the caller went away.
    m_idle.setSingleShot(true);
    connect(&m_idle, &QTimer::timeout, app, &QCoreApplication::quit);
    m_idle.start(LauncherIdleTimeout);
}

QString WebAppLauncher::serviceName()
{
    return BrowserService + QStringLiteral(".webapps");
}

QString WebAppLauncher::objectPath()
{
    return QStringLiteral("/launcher");
}

void WebAppLauncher::launch(const QString &id, const QString &url, const QString &name)
{
    const QUrl startUrl(url);
    if (!validId(id) || !webUrl(startUrl)) {
        qWarning() << "Web app launcher got an invalid app" << id << url;
        return;
    }

    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!m_id.isEmpty()) {
        // Calls queued for the launcher before it gave up its name reach
        // this process although it became an app: show this one, pass the
        // others on to a new launcher.
        if (id == m_id) {
            if (m_webApp) {
                m_webApp->activate();
            }
        } else {
            QDBusMessage forward = QDBusMessage::createMethodCall(
                        serviceName(), objectPath(), serviceName(), QStringLiteral("launch"));
            forward.setArguments(QVariantList() << id << url << name);
            bus.call(forward, QDBus::NoBlock);
        }
        return;
    }

    m_idle.stop();
    if (!WebApp::claim(id)) {
        // Already running; it has been asked to show itself.
        QTimer::singleShot(0, m_app, &QCoreApplication::quit);
        return;
    }
    m_id = id;
    // The next launch needs a launcher of its own.
    bus.unregisterService(serviceName());
    qInfo() << "Web app launcher starts" << id;
    // Not while the launch call is being answered.
    QTimer::singleShot(0, this, [this, startUrl, name]() {
        m_webApp = WebApp::start(m_app, m_view, m_id, startUrl, name);
    });
}
