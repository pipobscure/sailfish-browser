/****************************************************************************
**
** Copyright (c) 2014 Jolla Ltd.
** Copyright (c) 2026 Jolla Mobile Ltd
** Contact: Raine Makelainen <raine.makelainen@jolla.com>
**
****************************************************************************/

/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this file,
 * You can obtain one at http://mozilla.org/MPL/2.0/. */

#include <QDir>
#include <QCryptographicHash>
#include <QtConcurrent>

#include "desktopbookmarkwriter.h"
#include "browserpaths.h"
#include "faviconmanager.h"
#include "datafetcher.h"
#include "../webapp.h"

static bool dbw_testMode = false;

namespace {

QString escapeDesktopEntryValue(const QString &value)
{
    QString escaped;
    escaped.reserve(value.size());
    for (const QChar character : value) {
        switch (character.unicode()) {
        case '\\':
            escaped.append(QStringLiteral("\\\\"));
            break;
        case '\n':
            escaped.append(QStringLiteral("\\n"));
            break;
        case '\r':
            escaped.append(QStringLiteral("\\r"));
            break;
        case '\t':
            escaped.append(QStringLiteral("\\t"));
            break;
        default:
            if (character.unicode() >= 0x20 && character.unicode() != 0x7f) {
                escaped.append(character);
            }
            break;
        }
    }
    return escaped;
}

// Quotes an Exec argument as the Desktop Entry Specification asks.
QString quoteExecArgument(const QString &argument)
{
    QString quoted(QLatin1Char('"'));
    for (const QChar character : argument) {
        if (character == QLatin1Char('"') || character == QLatin1Char('`')
                || character == QLatin1Char('$') || character == QLatin1Char('\\')) {
            quoted.append(QLatin1Char('\\'));
        }
        quoted.append(character);
    }
    quoted.append(QLatin1Char('"'));
    // A literal percent sign must be written as %%.
    return quoted.replace(QLatin1Char('%'), QStringLiteral("%%"));
}

// Web apps are named after their start address, so adding a page twice
// gives the same app. The id is also a D-Bus name element.
QString webAppId(const QString &url)
{
    return QStringLiteral("w") + QString::fromLatin1(
                QCryptographicHash::hash(url.toUtf8(), QCryptographicHash::Sha256).toHex().left(20));
}

}

DesktopBookmarkWriter::DesktopBookmarkWriter(QObject *parent)
    : QObject(parent)
{
    connect(&m_writer, &QFutureWatcher<QString>::finished,
            this, &DesktopBookmarkWriter::desktopFileWritten);
}

DesktopBookmarkWriter::~DesktopBookmarkWriter()
{
    if (m_writer.isRunning()) {
        m_writer.waitForFinished();
    }
}

void DesktopBookmarkWriter::setTestModeEnabled(bool testMode)
{
    dbw_testMode = testMode;
}

bool DesktopBookmarkWriter::isTestModeEnabled()
{
    return dbw_testMode;
}

void DesktopBookmarkWriter::save(const QString &url, const QString &title, const QString &icon)
{
    QString effectiveIcon = icon;
    if (url.trimmed().isEmpty() || title.trimmed().isEmpty()) {
        emit saved(QString());
        return;
    }

    if (icon.isEmpty()) {
        effectiveIcon = FaviconManager::defaultDesktopBookmarkIcon();
    }

    if (icon.startsWith(QStringLiteral("https://")) || icon.startsWith(QStringLiteral("http://"))) {
        DataFetcher *fetcher = new DataFetcher(this);
        connect(fetcher, &DataFetcher::statusChanged,
                this, [this, url, title, fetcher]() {
            if (fetcher->status() == DataFetcher::Error) {
                m_writer.setFuture(QtConcurrent::run(this, &DesktopBookmarkWriter::write, url, title,
                                                     FaviconManager::defaultDesktopBookmarkIcon()));
                fetcher->deleteLater();
            } else if (fetcher->status() == DataFetcher::Ready) {
                m_writer.setFuture(QtConcurrent::run(this, &DesktopBookmarkWriter::write, url, title,
                                                     fetcher->data()));
                fetcher->deleteLater();
            }
        });
        fetcher->fetch(icon);
    } else {
        m_writer.setFuture(QtConcurrent::run(this, &DesktopBookmarkWriter::write, url, title, effectiveIcon));
    }
}

void DesktopBookmarkWriter::desktopFileWritten()
{
    QString path = m_writer.result();
    emit saved(path);
}

QString DesktopBookmarkWriter::uniqueDesktopFileName(QString title)
{
    QString filePath;
    if (!isTestModeEnabled()) {
        filePath = BrowserPaths::applicationsLocation();
    } else {
        filePath = BrowserPaths::dataLocation();
    }
    title = title.simplified().replace(QString(" "), QString("-"));
    title.replace(QLatin1Char('/'), QLatin1Char('-'));

    QDir dir(filePath);
    dir.mkpath(filePath);

    dir.setNameFilters(QStringList() << QString("sailfish-browser-%2*").arg(title));
    QStringList similarlyNamedFiles = dir.entryList();
    int count = similarlyNamedFiles.count();

    QString fileName = QString(desktopFilePattern()).arg(title).arg(count);
    while (similarlyNamedFiles.contains(fileName)) {
        ++count;
        fileName = QString(desktopFilePattern()).arg(title).arg(count);
    }

    return filePath + '/' + fileName;
}

QString DesktopBookmarkWriter::write(const QString &url, const QString &title, const QString &icon)
{
    QString fileName = uniqueDesktopFileName(title);
    const QString escapedTitle = escapeDesktopEntryValue(title.trimmed());
    const QUrl pageUrl(url.trimmed());
    if (pageUrl.scheme() == QLatin1String("https") || pageUrl.scheme() == QLatin1String("http")) {
        // A web page becomes an app: its own instance of the browser with
        // its own storage and no browser chrome (see webapp.h).
        const QString exec = QStringLiteral("/usr/bin/invoker --type=silica-qt5 -A -F %1 -- "
                                            "/usr/bin/sailfish-browser x-webapp:%2 %3 %4")
                .arg(quoteExecArgument(fileName), webAppId(pageUrl.toString()),
                     quoteExecArgument(pageUrl.toString()), quoteExecArgument(title.trimmed()));
        const QString data = QString("[Desktop Entry]\n"
                                     "Type=Application\n"
                                     "Name=%1\n"
                                     "Icon=%2\n"
                                     "Exec=%3\n"
                                     "Comment=%4\n"
                                     "X-Browser-WebApp-Url=%5\n"
                                     // Lets the home screen match the app's
                                     // window by its Wayland surface class.
                                     "X-apkd-packageName=%6\n").arg(escapedTitle,
                                                                        escapeDesktopEntryValue(icon),
                                                                        escapeDesktopEntryValue(exec),
                                                                        escapedTitle,
                                                                        escapeDesktopEntryValue(pageUrl.toString()))
                                     .arg(WebApp::windowClassFor(WebApp::windowClassPrefix(webAppId(pageUrl.toString()))));
        QFile desktopFile(fileName);
        if (desktopFile.open(QFile::WriteOnly)) {
            desktopFile.write(data.toUtf8());
            desktopFile.close();
            // The app updates its entry from the site's manifest.
            const QString dataDir = WebApp::dataDirectory(webAppId(pageUrl.toString()));
            QDir().mkpath(dataDir);
            QFile pointer(dataDir + QStringLiteral("/desktop-entry"));
            if (pointer.open(QFile::WriteOnly)) {
                pointer.write(fileName.toUtf8());
            }
            return fileName;
        }
        return QString();
    }

    QString desktopFileData = QString("[Desktop Entry]\n" \
                                      "Type=Link\n" \
                                      "Name=%1\n" \
                                      "Icon=%2\n" \
                                      "URL=%3\n" \
                                      "Comment=%4\n").arg(escapedTitle,
                                                          escapeDesktopEntryValue(icon),
                                                          escapeDesktopEntryValue(url.trimmed()),
                                                          escapedTitle);
    QFile desktopFile(fileName);
    if (desktopFile.open(QFile::WriteOnly)) {
        desktopFile.write(desktopFileData.toUtf8());
        desktopFile.flush();
        desktopFile.close();
        return fileName;
    }

    return QString();
}

QString DesktopBookmarkWriter::desktopFilePattern()
{
    return QStringLiteral("sailfish-browser-%2-%3.desktop");
}
