/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this file,
 * You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef WEBAPP_H
#define WEBAPP_H

#include <QObject>
#include <QString>
#include <QTimer>
#include <QUrl>

class QJsonObject;

class QGuiApplication;
class QNetworkAccessManager;
class QQuickView;
class WebAppManifest;

// A web app added to the app grid runs as its own instance of the browser:
//
//   <link to the browser> x-webapp:<id> [<start url> [<name>]]
//
// with its own Gecko profile, its own D-Bus name and a window without browser
// chrome. Launching the same app again activates the running instance.
//
// Its entry in the app grid comes with a package of its own (see
// WebAppPackage), so the home screen can delete it by uninstalling the
// package. Without a start url, the app takes it and its name from the
// package's entry.
//
// Earlier versions added apps as links to the start page marked with
// "#x-webapp=<id>". The home screen hands such a link to the browser, which
// starts the app through the launcher service (see WebAppLauncher) instead
// of opening a tab, until the app has a package.
class WebApp : public QObject
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.sailfishos.browser.webapp")
    Q_PROPERTY(QString appId READ appId CONSTANT)
    Q_PROPERTY(QString name READ name NOTIFY nameChanged)
    // The app's icon as the app grid shows it, empty when the app only has
    // the generic bookmark icon.
    Q_PROPERTY(QUrl icon READ icon NOTIFY iconChanged)
    Q_PROPERTY(QUrl startUrl READ startUrl CONSTANT)
    Q_PROPERTY(QUrl scope READ scope CONSTANT)
    // Shown on the app's notifications, which the home screen would
    // otherwise show with the browser's icon.
    Q_PROPERTY(QString iconPath READ iconPath NOTIFY iconPathChanged)
    Q_PROPERTY(QString serviceName READ ownServiceName CONSTANT)
    // The page's zoom as desktop Firefox's (1 is 100 %), kept for the app.
    Q_PROPERTY(qreal zoom READ zoom WRITE setZoom NOTIFY zoomChanged)

public:
    // Returns true when the arguments ask for a web app.
    static bool requested(const QStringList &arguments);
    // Runs the web app until it quits and returns the exit code.
    static int run(QGuiApplication *app, QQuickView *view);
    // The id of the app for a start page: adding a page twice gives the same
    // app. The id is also a D-Bus name element.
    static QString idForUrl(const QUrl &startUrl);
    // The D-Bus name the app owns while it runs.
    static QString serviceName(const QString &id);

    QString appId() const { return m_id; }
    QString name() const { return m_name; }
    QUrl startUrl() const { return m_startUrl; }
    QUrl scope() const { return m_scope; }
    QUrl icon() const { return m_icon; }
    QString iconPath() const;
    QString ownServiceName() const { return serviceName(m_id); }
    qreal zoom() const { return m_zoom; }
    void setZoom(qreal zoom);

    // Whether a navigation to url stays inside the app.
    Q_INVOKABLE bool inScope(const QUrl &url) const;
    // Hands a url that leaves the app to the default browser.
    Q_INVOKABLE void openExternally(const QUrl &url) const;
    // Called with the page's <link rel="manifest"> href once it has loaded:
    // takes the app's name, icon and scope from the Web App Manifest and
    // updates the app's entry in the app grid.
    Q_INVOKABLE void useManifest(const QString &href);
    // Finds the manifest link in the start page without the view.
    void discoverManifest();

    // The app's Gecko profile, where the browser also records an app's link
    // entry and the app keeps its manifest and icon.
    static QString dataDirectory(const QString &id);
    // The app grid link that starts the app.
    static QString linkUrl(const QUrl &startUrl, const QString &id);
    // When url is the app grid link of an installed web app, activates the
    // app or starts it and returns true; the browser then leaves it alone.
    static bool openLink(const QString &url);
    // Called when the browser starts: turns app entries of older versions
    // into links and removes the data of apps deleted from the app grid.
    static void maintainDesktopEntries();
    // Offers once to install a package for each app that only has a link
    // entry of an earlier version, and removes links of apps that have
    // packages. Shows the system's confirmation dialog for each app.
    static void offerPackages();
    // Removes the link entries of an app, which its package replaces.
    static void removeLinkEntries(const QString &id);

public slots:
    // Called over D-Bus when the app is launched again.
    Q_SCRIPTABLE void activate();
    // Called over D-Bus by the home screen when one of the app's
    // notifications or its action is tapped.
    Q_SCRIPTABLE void activateNotification(const QString &name, const QString &action, const QString &origin);

signals:
    void activationRequested();
    void nameChanged();
    void iconChanged();
    void notificationActivated(const QString &name, const QString &action, const QString &origin);
    void iconPathChanged();
    void zoomChanged();

private:
    friend class WebAppLauncher;

    WebApp(const QString &id, const QUrl &startUrl, const QString &name, QObject *parent);
    // Tries to own the app's D-Bus name; when another instance has it, asks
    // that one to show itself and returns false.
    static bool claim(const QString &id);
    // Opens the app's window; the app's D-Bus name must be owned.
    static WebApp *start(QGuiApplication *app, QQuickView *view, const QString &id,
                         const QUrl &startUrl, const QString &name);
    static QString desktopEntry(const QString &id);
    void applyManifest(const QJsonObject &manifest, const QUrl &manifestUrl);
    void manifestLoaded(WebAppManifest *manifest);
    void updateDesktopEntry(const QString &name, const QString &iconPath);
    QString desktopEntryPath() const;
    void setName(const QString &name);
    void loadIcon();
    QString settingsPath() const;

    QString m_id;
    QString m_name;
    QUrl m_startUrl;
    QUrl m_scope;
    QUrl m_icon;
    qreal m_zoom = 1;
    QString m_dataDir;
    QNetworkAccessManager *m_network = nullptr;
};

// Started by D-Bus activation when the browser opens a web app's link, as
//
//   <browser> x-webapp:launch
//
// since the sandbox only lets the browser's launcher start it with arguments
// matching its Exec line. The first launch call turns the process into that
// app; it gives up the launcher name first, so the next launch starts a new
// process.
class WebAppLauncher : public QObject
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.sailfishos.browser.webapps")

public:
    WebAppLauncher(QGuiApplication *app, QQuickView *view);
    static QString serviceName();
    static QString objectPath();

public slots:
    Q_SCRIPTABLE void launch(const QString &id, const QString &url, const QString &name);

private:
    QGuiApplication *m_app;
    QQuickView *m_view;
    QString m_id;
    WebApp *m_webApp = nullptr;
    QTimer m_idle;
};

#endif // WEBAPP_H
