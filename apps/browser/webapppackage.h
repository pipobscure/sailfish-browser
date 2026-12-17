/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this file,
 * You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef WEBAPPPACKAGE_H
#define WEBAPPPACKAGE_H

#include <QImage>
#include <QString>
#include <QUrl>

// A web app in the app grid is a small package of its own, built on the
// device: the home screen can only delete application entries by
// uninstalling the package that owns them, and only an application entry
// opens with the browser that created it. The package holds
//
//   /usr/share/applications/<browser>-webapp-<id>.desktop
//   /usr/libexec/<browser>/apps/<id>     a relative link to the browser
//   /usr/share/icons/hicolor/<n>x<n>/apps/<browser>-webapp-<id>.png
//   /etc/sailjail/permissions/<browser>-webapp-<id>.profile
//
// where <browser> is the browser's binary and package name. The app runs as
// "<link> x-webapp:<id>" (see WebApp): the home screen tells windows apart by
// their program's base name, so each app has a link of its own.
namespace WebAppPackage {

struct Contents
{
    QString id;
    QString name;
    QUrl startUrl;
    QImage icon;
    // The D-Bus name the app owns (see WebApp).
    QString serviceName;
    // The browser's application and organisation names, which choose the
    // app's data directories in the sandbox.
    QString organizationName;
    QString applicationName;
    // The browser's name, for the package summary the install dialog shows.
    QString productName;
};

QString packageName(const QString &id);
QString desktopFilePath(const QString &id);
QString launcherPath(const QString &id);
// Whether the app's package is installed, as far as the home screen sees it.
bool installed(const QString &id);

// Builds the package in workDir, which it replaces, and returns the path of
// the package file. Returns an empty string and sets error when it fails.
// Blocks: call it from a worker thread. Builds run one at a time.
QString build(const Contents &contents, const QString &workDir, QString *error);

}

#endif // WEBAPPPACKAGE_H
