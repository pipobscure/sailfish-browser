/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this file,
 * You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef WEBAPPINSTALLER_H
#define WEBAPPINSTALLER_H

#include <QFutureWatcher>
#include <QImage>
#include <QObject>
#include <QPair>
#include <QTimer>
#include <QUrl>

class QNetworkAccessManager;
class WebAppManifest;

// Puts a web app into the app grid: builds its package (see WebAppPackage)
// and asks the system to install it, which shows the person a confirmation
// dialog. Installations run one at a time, as the installation handler does
// not say which package it reports on.
class WebAppInstaller : public QObject
{
    Q_OBJECT

public:
    explicit WebAppInstaller(QObject *parent = nullptr);
    ~WebAppInstaller();

    // Adds the page at startUrl as an app, named and drawn after its Web App
    // Manifest, else after title and favicon (a data, http(s) or file url,
    // or a path).
    void add(const QUrl &startUrl, const QString &title, const QString &favicon);
    // Installs an app the browser already keeps the data of.
    void install(const QString &id, const QUrl &startUrl, const QString &name, const QImage &icon);

    // An image from a data, file or local path source; null for others.
    static QImage localImage(const QString &source);
    // A plain icon with the name's first letter.
    static QImage placeholderIcon(const QString &name, const QString &id);

signals:
    // When installed, desktopFile is the app's entry in the app grid. Else
    // error says what failed; it is empty when the person did not install
    // the app.
    void finished(bool installed, const QString &desktopFile, const QString &error);

private slots:
    void installFinished(bool success, const QString &error);

private:
    void manifestLoaded();
    void built();
    void requestInstall();
    void startInstall();
    void leaveQueue();
    void checkInstalled();
    void finish(bool installed, const QString &error);
    QString workDirectory() const;

    QString m_id;
    QUrl m_startUrl;
    QString m_title;
    QImage m_favicon;
    QString m_name;
    QNetworkAccessManager *m_network = nullptr;
    WebAppManifest *m_manifest = nullptr;
    QFutureWatcher<QPair<QString, QString>> m_build;
    QString m_package;
    qint64 m_entryModified = -1;
    QTimer m_poll;
    QTimer m_timeout;
    bool m_waiting = false;
    bool m_finished = false;
};

#endif // WEBAPPINSTALLER_H
