/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this file,
 * You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef WEBAPP_H
#define WEBAPP_H

#include <QObject>
#include <QString>
#include <QUrl>

class QGuiApplication;
class QQuickView;

// A web app added to the app grid runs as its own instance of the browser:
//
//   <browser> x-webapp:<id> <start url> [<name>]
//
// with its own Gecko profile, its own D-Bus name and a window without browser
// chrome. Launching the same app again activates the running instance.
class WebApp : public QObject
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.sailfishos.browser.webapp")
    Q_PROPERTY(QString appId READ appId CONSTANT)
    Q_PROPERTY(QString name READ name CONSTANT)
    Q_PROPERTY(QUrl startUrl READ startUrl CONSTANT)
    Q_PROPERTY(QUrl scope READ scope CONSTANT)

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

    // Whether a navigation to url stays inside the app.
    Q_INVOKABLE bool inScope(const QUrl &url) const;
    // Hands a url that leaves the app to the default browser.
    Q_INVOKABLE void openExternally(const QUrl &url) const;

public slots:
    // Called over D-Bus when the app is launched again.
    Q_SCRIPTABLE void activate();

signals:
    void activationRequested();

private:
    WebApp(const QString &id, const QUrl &startUrl, const QString &name, QObject *parent);
    static QString serviceName(const QString &id);

    QString m_id;
    QString m_name;
    QUrl m_startUrl;
    QUrl m_scope;
};

#endif // WEBAPP_H
