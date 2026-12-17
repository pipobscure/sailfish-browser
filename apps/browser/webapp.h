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

// A web app added to the app grid runs as its own instance of the browser:
//
//   <browser> x-webapp:<id> <start url> [<name>]
//
// with its own Gecko profile, its own D-Bus name and a window without browser
// chrome. Launching the same app again activates the running instance.
//
// Its entry in the app grid is a link to the start page marked with
// "#x-webapp=<id>", so the home screen can delete it like any link. The home
// screen hands the link to the browser, which starts the app through the
// launcher service (see WebAppLauncher) instead of opening a tab.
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
    // Shown on the app's notifications: all web apps share the browser's
    // binary, after which the home screen would name them.
    Q_PROPERTY(QString iconPath READ iconPath NOTIFY iconPathChanged)
    Q_PROPERTY(QString serviceName READ ownServiceName CONSTANT)

public:
    // Returns true when the arguments ask for a web app.
    static bool requested(const QStringList &arguments);
    // Runs the web app until it quits and returns the exit code.
    static int run(QGuiApplication *app, QQuickView *view);
    // The home screen tells apart windows of the same binary by their
    // Wayland surface class, matched against X-apkd-packageName of the
    // desktop entry. Must be called before the window is shown; returns the
    // class, which is <prefix>.<executable base name>.
    static QString useWindowClass(const QString &prefix);
    static QString windowClassFor(const QString &prefix);
    static QString browserWindowClassPrefix();
    static QString windowClassPrefix(const QString &id) { return serviceName(id); }

    QString appId() const { return m_id; }
    QString name() const { return m_name; }
    QUrl startUrl() const { return m_startUrl; }
    QUrl scope() const { return m_scope; }
    QUrl icon() const { return m_icon; }
    QString iconPath() const;
    QString ownServiceName() const { return serviceName(m_id); }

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

    // Where the browser records an app's desktop entry and the app keeps its
    // manifest and icon.
    static QString dataDirectory(const QString &id);
    // The app grid link that starts the app.
    static QString linkUrl(const QUrl &startUrl, const QString &id);
    // When url is the app grid link of an installed web app, activates the
    // app or starts it and returns true; the browser then leaves it alone.
    static bool openLink(const QString &url);
    // Called when the browser starts: turns app entries of older versions
    // into links and removes the data of apps deleted from the app grid.
    static void maintainDesktopEntries();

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
    void saveIcon(const QUrl &iconUrl);
    void updateDesktopEntry(const QString &name, const QString &iconPath);
    QString desktopEntryPath() const;
    void setName(const QString &name);
    void loadIcon();
    static QString serviceName(const QString &id);

    QString m_id;
    QString m_name;
    QUrl m_startUrl;
    QUrl m_scope;
    QUrl m_icon;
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
