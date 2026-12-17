/****************************************************************************
**
** Copyright (c) 2014 Jolla Ltd.
** Contact: Raine Makelainen <raine.makelainen@jolla.com>
**
****************************************************************************/

/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this file,
 * You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef DESKTOPBOOKMARKWRITER_H
#define DESKTOPBOOKMARKWRITER_H

#include <QObject>
#include <QFutureWatcher>

class DesktopBookmarkWriter : public QObject
{
    Q_OBJECT

public:
    explicit DesktopBookmarkWriter(QObject *parent = 0);
    ~DesktopBookmarkWriter();

    static void setTestModeEnabled(bool testMode);
    static bool isTestModeEnabled();

    // A web page becomes an app in the app grid (see WebAppInstaller),
    // other urls become links.
    Q_INVOKABLE void save(const QString &url, const QString &title, const QString &icon);

signals:
    // Empty desktopFile when nothing was saved.
    void saved(const QString &desktopFile);
    // A web app is being prepared; the system asks to confirm its
    // installation next.
    void preparing(const QString &title);
    // Adding a web app failed for the given reason.
    void failed(const QString &title, const QString &reason);

private slots:
    void desktopFileWritten();

private:
    QString uniqueDesktopFileName(QString title);
    QString write(const QString &url, const QString &title, const QString &icon);

    QFutureWatcher<QString> m_writer;

    static QString desktopFilePattern();

    friend class tst_desktopbookmarkwriter;
};

#endif // DESKTOPBOOKMARKWRITER_H
