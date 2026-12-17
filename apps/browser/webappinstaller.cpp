/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this file,
 * You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "webappinstaller.h"

#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QFont>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPainter>
#include <QSaveFile>
#include <QtConcurrent>

#include "browserbranding.h"
#include "webapp.h"
#include "webappmanifest.h"
#include "webapppackage.h"

namespace {
const auto InstallationHandler = QStringLiteral("org.sailfishos.installationhandler");
const auto InstallationHandlerPath = QStringLiteral("/org/sailfishos/installationhandler");
// The person may take their time with the confirmation dialog, which does
// not report being dismissed.
const int InstallTimeout = 10 * 60 * 1000;
const int InstallPollInterval = 2000;

// Installers waiting to install, the first one installing.
QList<WebAppInstaller *> installQueue;

QString productName()
{
#ifdef BROWSER_APP_NAME
    return QStringLiteral(BROWSER_APP_NAME);
#else
    //% "Browser"
    return qtTrId("sailfish-browser-ap-name");
#endif
}

qint64 modified(const QString &path)
{
    const QFileInfo file(path);
    return file.exists() ? file.lastModified().toMSecsSinceEpoch() : -1;
}
}

WebAppInstaller::WebAppInstaller(QObject *parent)
    : QObject(parent)
{
    connect(&m_build, &QFutureWatcher<QPair<QString, QString>>::finished, this, &WebAppInstaller::built);
    m_poll.setInterval(InstallPollInterval);
    connect(&m_poll, &QTimer::timeout, this, &WebAppInstaller::checkInstalled);
    m_timeout.setSingleShot(true);
    m_timeout.setInterval(InstallTimeout);
    connect(&m_timeout, &QTimer::timeout, this, [this]() {
        qInfo() << "Web app" << m_id << "was not installed";
        finish(false, QString());
    });
}

WebAppInstaller::~WebAppInstaller()
{
    if (m_build.isRunning()) {
        m_build.waitForFinished();
    }
    leaveQueue();
}

QImage WebAppInstaller::localImage(const QString &source)
{
    QImage image;
    if (source.startsWith(QLatin1String("data:"))) {
        const int comma = source.indexOf(QLatin1Char(','));
        if (comma < 0) {
            return image;
        }
        const QString header = source.mid(5, comma - 5);
        const QByteArray data = source.mid(comma + 1).toLatin1();
        image.loadFromData(header.endsWith(QLatin1String(";base64"))
                           ? QByteArray::fromBase64(data) : QByteArray::fromPercentEncoding(data));
    } else if (source.startsWith(QLatin1String("file:"))) {
        image.load(QUrl(source).toLocalFile());
    } else if (source.startsWith(QLatin1Char('/'))) {
        image.load(source);
    }
    return image;
}

QImage WebAppInstaller::placeholderIcon(const QString &name, const QString &id)
{
    const int size = 256;
    QImage icon(size, size, QImage::Format_ARGB32_Premultiplied);
    icon.fill(Qt::transparent);
    QPainter painter(&icon);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor::fromHsv(qHash(id) % 360, 160, 170));
    painter.drawEllipse(QRectF(8, 8, size - 16, size - 16));
    QFont font;
    font.setPixelSize(size / 2);
    font.setBold(true);
    painter.setFont(font);
    painter.setPen(Qt::white);
    painter.drawText(QRect(0, 0, size, size), Qt::AlignCenter, name.left(1).toUpper());
    painter.end();
    return icon;
}

void WebAppInstaller::add(const QUrl &startUrl, const QString &title, const QString &favicon)
{
    m_id = WebApp::idForUrl(startUrl);
    m_startUrl = startUrl;
    m_title = title.simplified();
    m_network = new QNetworkAccessManager(this);
    m_manifest = new WebAppManifest(m_network, this);
    connect(m_manifest, &WebAppManifest::finished, this, &WebAppInstaller::manifestLoaded);
    qInfo() << "Adding web app" << m_id << "for" << startUrl;

    // The favicon first: it is the icon unless the manifest has one.
    const QUrl faviconUrl(favicon);
    if (faviconUrl.scheme() == QLatin1String("https") || faviconUrl.scheme() == QLatin1String("http")) {
        QNetworkRequest request(faviconUrl);
        request.setAttribute(QNetworkRequest::FollowRedirectsAttribute, true);
        QNetworkReply *reply = m_network->get(request);
        connect(reply, &QNetworkReply::finished, this, [this, reply]() {
            reply->deleteLater();
            if (reply->error() == QNetworkReply::NoError) {
                m_favicon.loadFromData(reply->readAll());
            }
            m_manifest->discover(m_startUrl);
        });
    } else {
        m_favicon = localImage(favicon);
        m_manifest->discover(m_startUrl);
    }
}

void WebAppInstaller::manifestLoaded()
{
    QString name = m_manifest->name();
    if (name.isEmpty()) {
        name = m_title.isEmpty() ? m_startUrl.host() : m_title;
    }
    // Where the app finds them when it starts (see WebApp).
    const QString dataDir = WebApp::dataDirectory(m_id);
    m_manifest->save(dataDir);
    QImage icon = m_manifest->icon();
    if (icon.isNull()) {
        icon = m_favicon.isNull() ? placeholderIcon(name, m_id) : m_favicon;
        // The app shows it, as the package's icon is for the home screen.
        QSaveFile file(dataDir + QStringLiteral("/icon.png"));
        if (file.open(QIODevice::WriteOnly) && icon.save(&file, "PNG")) {
            file.commit();
        }
    }
    install(m_id, m_startUrl, name, icon);
}

void WebAppInstaller::install(const QString &id, const QUrl &startUrl, const QString &name, const QImage &icon)
{
    m_id = id;
    m_startUrl = startUrl;
    m_name = name;
    QDir().mkpath(WebApp::dataDirectory(id));

    WebAppPackage::Contents contents;
    contents.id = id;
    contents.name = name;
    contents.startUrl = startUrl;
    contents.icon = icon;
    contents.serviceName = WebApp::serviceName(id);
    contents.organizationName = QCoreApplication::organizationName();
    contents.applicationName = QCoreApplication::applicationName();
    contents.productName = productName();
    const QString workDir = workDirectory();
    m_build.setFuture(QtConcurrent::run([contents, workDir]() {
        QString error;
        const QString package = WebAppPackage::build(contents, workDir, &error);
        return qMakePair(package, error);
    }));
}

QString WebAppInstaller::workDirectory() const
{
    return WebApp::dataDirectory(m_id) + QStringLiteral("/package");
}

void WebAppInstaller::built()
{
    const QPair<QString, QString> result = m_build.result();
    if (result.first.isEmpty()) {
        qWarning() << "Could not build the package of web app" << m_id << result.second;
        finish(false, result.second);
        return;
    }
    m_package = result.first;
    qInfo() << "Built" << m_package;
    requestInstall();
}

void WebAppInstaller::requestInstall()
{
    installQueue.append(this);
    if (installQueue.first() == this) {
        startInstall();
    }
}

void WebAppInstaller::startInstall()
{
    m_waiting = true;
    m_entryModified = modified(WebAppPackage::desktopFilePath(m_id));
    QDBusConnection bus = QDBusConnection::sessionBus();
    bus.connect(InstallationHandler, InstallationHandlerPath, InstallationHandler,
                QStringLiteral("installFinished"), this, SLOT(installFinished(bool,QString)));

    QDBusMessage call = QDBusMessage::createMethodCall(InstallationHandler, InstallationHandlerPath,
                                                       InstallationHandler, QStringLiteral("installFiles"));
    call.setArguments(QVariantList() << QStringList(QUrl::fromLocalFile(m_package).toString()));
    QDBusPendingCallWatcher *watcher = new QDBusPendingCallWatcher(bus.asyncCall(call, InstallTimeout), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher *watcher) {
        watcher->deleteLater();
        // The reply may wait for the dialog; only a refused call is an error.
        if (watcher->isError() && watcher->error().type() != QDBusError::NoReply
                && watcher->error().type() != QDBusError::Timeout) {
            qWarning() << "Could not ask to install web app" << m_id << watcher->error().message();
            finish(false, watcher->error().message());
        }
    });
    m_poll.start();
    m_timeout.start();
}

void WebAppInstaller::installFinished(bool success, const QString &error)
{
    if (!m_waiting) {
        return;
    }
    if (success) {
        checkInstalled();
    } else {
        qWarning() << "Web app" << m_id << "was not installed:" << error;
        finish(false, error.isEmpty() ? QStringLiteral("installation failed") : error);
    }
}

void WebAppInstaller::checkInstalled()
{
    // The package's entry appeared or changed.
    const qint64 entryModified = modified(WebAppPackage::desktopFilePath(m_id));
    if (entryModified >= 0 && entryModified != m_entryModified) {
        finish(true, QString());
    }
}

void WebAppInstaller::leaveQueue()
{
    const bool installing = !installQueue.isEmpty() && installQueue.first() == this;
    installQueue.removeAll(this);
    if (installing && !installQueue.isEmpty()) {
        installQueue.first()->startInstall();
    }
}

void WebAppInstaller::finish(bool installed, const QString &error)
{
    if (m_finished) {
        return;
    }
    m_finished = true;
    m_waiting = false;
    m_poll.stop();
    m_timeout.stop();
    QDBusConnection::sessionBus().disconnect(InstallationHandler, InstallationHandlerPath, InstallationHandler,
                                             QStringLiteral("installFinished"), this,
                                             SLOT(installFinished(bool,QString)));
    leaveQueue();
    // The package was only needed for the installation.
    QDir(workDirectory()).removeRecursively();
    if (installed) {
        qInfo() << "Web app" << m_id << "is installed";
        // Its package entry takes over from links of earlier versions.
        WebApp::removeLinkEntries(m_id);
    }
    emit finished(installed, installed ? WebAppPackage::desktopFilePath(m_id) : QString(), error);
}
