/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this file,
 * You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef WEBAPPMANIFEST_H
#define WEBAPPMANIFEST_H

#include <QImage>
#include <QJsonObject>
#include <QObject>
#include <QUrl>

class QNetworkAccessManager;

// Loads a site's Web App Manifest and the icon it offers for a launcher,
// without a view: for the browser when it adds a page to the app grid and
// for a running web app. Emits finished() once, also when there is no
// manifest or it cannot be loaded.
class WebAppManifest : public QObject
{
    Q_OBJECT

public:
    // Uses network, or a network access manager of its own.
    explicit WebAppManifest(QNetworkAccessManager *network = nullptr, QObject *parent = nullptr);

    // Finds the manifest link in the page, then loads it.
    void discover(const QUrl &pageUrl);
    // Loads the manifest at manifestUrl.
    void load(const QUrl &manifestUrl);

    QJsonObject manifest() const { return m_manifest; }
    QUrl manifestUrl() const { return m_manifestUrl; }
    // The launcher label from the manifest, empty without one.
    QString name() const;
    // The manifest's icon, null without one.
    QImage icon() const { return m_icon; }

    // Writes the manifest, if any, as manifest.json and the icon, if any, as
    // icon.png into an app's data directory, where WebApp finds them. Returns
    // the icon's path when it wrote one.
    QString save(const QString &dataDir) const;

    // The manifest's icon that suits a launcher best.
    static QUrl iconUrl(const QJsonObject &manifest, const QUrl &manifestUrl);

signals:
    void finished();

private:
    void loadIcon();
    void finish();

    QNetworkAccessManager *m_network;
    QJsonObject m_manifest;
    QUrl m_manifestUrl;
    QImage m_icon;
};

#endif // WEBAPPMANIFEST_H
