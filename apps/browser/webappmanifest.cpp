/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this file,
 * You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "webappmanifest.h"

#include <QDebug>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSaveFile>

namespace {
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

bool webUrl(const QUrl &url)
{
    return url.isValid() && (url.scheme() == QLatin1String("https") || url.scheme() == QLatin1String("http"));
}

QNetworkRequest request(const QUrl &url)
{
    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::FollowRedirectsAttribute, true);
    return request;
}
}

WebAppManifest::WebAppManifest(QNetworkAccessManager *network, QObject *parent)
    : QObject(parent)
    , m_network(network ? network : new QNetworkAccessManager(this))
{
}

QString WebAppManifest::name() const
{
    // The launcher label: short_name is meant for it.
    QString name = m_manifest.value(QStringLiteral("short_name")).toString().simplified();
    if (name.isEmpty()) {
        name = m_manifest.value(QStringLiteral("name")).toString().simplified();
    }
    return name;
}

QUrl WebAppManifest::iconUrl(const QJsonObject &manifest, const QUrl &manifestUrl)
{
    // Prefer an icon for any purpose (not only maskable or monochrome) and
    // the smallest one that is still large enough for the launcher, else the
    // largest.
    const int wanted = 256;
    QUrl best;
    int bestScore = 0;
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
        if (!best.isValid() || score > bestScore) {
            best = manifestUrl.resolved(QUrl(src));
            bestScore = score;
        }
    }
    return best;
}

void WebAppManifest::discover(const QUrl &pageUrl)
{
    if (!webUrl(pageUrl)) {
        finish();
        return;
    }
    QNetworkReply *reply = m_network->get(request(pageUrl));
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            qWarning() << "Could not load" << reply->url() << "to find its web app manifest:" << reply->errorString();
            finish();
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
            qInfo() << reply->url() << "has no web app manifest";
            finish();
            return;
        }
        const QRegularExpressionMatch hrefMatch = href.match(linkMatch.captured(0));
        QString value = hrefMatch.captured(1) + hrefMatch.captured(2) + hrefMatch.captured(3);
        value.replace(QLatin1String("&amp;"), QLatin1String("&"));
        load(reply->url().resolved(QUrl(value)));
    });
}

void WebAppManifest::load(const QUrl &manifestUrl)
{
    if (!webUrl(manifestUrl)) {
        finish();
        return;
    }
    QNetworkReply *reply = m_network->get(request(manifestUrl));
    connect(reply, &QNetworkReply::finished, this, [this, reply, manifestUrl]() {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            qWarning() << "Could not load the web app manifest" << manifestUrl << reply->errorString();
            finish();
            return;
        }
        m_manifest = QJsonDocument::fromJson(reply->readAll()).object();
        if (m_manifest.isEmpty()) {
            finish();
            return;
        }
        // Relative urls in it resolve against the url it was asked for.
        m_manifestUrl = manifestUrl;
        loadIcon();
    });
}

void WebAppManifest::loadIcon()
{
    const QUrl url = iconUrl(m_manifest, m_manifestUrl);
    if (!webUrl(url)) {
        finish();
        return;
    }
    QNetworkReply *reply = m_network->get(request(url));
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        reply->deleteLater();
        QImage image;
        if (reply->error() != QNetworkReply::NoError || !image.loadFromData(reply->readAll())) {
            qWarning() << "Could not load the web app icon" << reply->url();
        } else {
            if (qMax(image.width(), image.height()) > 512) {
                image = image.scaled(512, 512, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            }
            m_icon = image;
        }
        finish();
    });
}

void WebAppManifest::finish()
{
    emit finished();
}

QString WebAppManifest::save(const QString &dataDir) const
{
    QDir().mkpath(dataDir);
    if (!m_manifest.isEmpty()) {
        QSaveFile stored(dataDir + QStringLiteral("/manifest.json"));
        if (stored.open(QIODevice::WriteOnly)) {
            QJsonObject saved;
            saved.insert(QStringLiteral("url"), m_manifestUrl.toString());
            saved.insert(QStringLiteral("manifest"), m_manifest);
            stored.write(QJsonDocument(saved).toJson());
            stored.commit();
        }
    }
    if (!m_icon.isNull()) {
        const QString path = dataDir + QStringLiteral("/icon.png");
        QSaveFile file(path);
        if (file.open(QIODevice::WriteOnly) && m_icon.save(&file, "PNG") && file.commit()) {
            return path;
        }
    }
    return QString();
}
