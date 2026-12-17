/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this file,
 * You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "webapppackage.h"

#include <cstring>

#include <QBuffer>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QMutexLocker>
#include <QPainter>
#include <QSaveFile>
#include <QStringList>

#include <rpm/rpmbuild.h>
#include <rpm/rpmlib.h>
#include <rpm/rpmlog.h>
#include <rpm/rpmmacro.h>
#include <rpm/rpmspec.h>
#include <rpm/rpmts.h>

namespace {
// The apps start the browser, are named after it and require its package,
// which has the binary's name.
const auto BrowserBinary = QStringLiteral("/usr/bin/sailfish-browser");
// The icon sizes Sailfish OS launchers use, as for the browser's own icon.
const int IconSizes[] = { 86, 108, 128, 172, 256 };

QString browserName()
{
    return QFileInfo(BrowserBinary).fileName();
}

// librpm keeps its configuration and macros in global state.
QMutex buildMutex;

QString escapeDesktopEntryValue(const QString &value)
{
    QString escaped;
    for (const QChar character : value) {
        switch (character.unicode()) {
        case '\\': escaped.append(QStringLiteral("\\\\")); break;
        case '\n': escaped.append(QStringLiteral("\\n")); break;
        case '\r': escaped.append(QStringLiteral("\\r")); break;
        case '\t': escaped.append(QStringLiteral("\\t")); break;
        default:
            if (character.unicode() >= 0x20 && character.unicode() != 0x7f) {
                escaped.append(character);
            }
        }
    }
    return escaped;
}

// A single line of spec text that expands to itself.
QString specText(const QString &value)
{
    QString text = value.simplified();
    text.replace(QLatin1Char('%'), QStringLiteral("%%"));
    return text;
}

bool writeFile(const QString &path, const QByteArray &data, QString *error)
{
    QDir().mkpath(QFileInfo(path).path());
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) {
        *error = QStringLiteral("cannot write %1: %2").arg(path, file.errorString());
        return false;
    }
    QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner | QFile::ReadGroup | QFile::ReadOther);
    return true;
}

// The icon centred on a transparent square of the given size.
QImage launcherIcon(const QImage &icon, int size)
{
    QImage square(size, size, QImage::Format_ARGB32_Premultiplied);
    square.fill(Qt::transparent);
    const QImage scaled = icon.scaled(size, size, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    QPainter painter(&square);
    painter.drawImage((size - scaled.width()) / 2, (size - scaled.height()) / 2, scaled);
    painter.end();
    return square;
}

struct File
{
    QString path;   // installed path
    QByteArray data;
    QString linkTarget;
};

// Runs librpmbuild on the prepared build root: no build scripts, no
// dependency generators, no post-processing.
bool rpmBuild(const QString &specPath, const QString &buildRoot, const QString &outDir, QString *error)
{
    static bool configured = false;
    if (!configured) {
        if (rpmReadConfigFiles(nullptr, nullptr) != 0) {
            *error = QStringLiteral("cannot read the rpm configuration");
            return false;
        }
        configured = true;
    }

    const QByteArray out = QFile::encodeName(outDir);
    const QByteArray fileAttrs = QFile::encodeName(outDir + QStringLiteral("/fileattrs"));
    const QList<QPair<QByteArray, QByteArray>> macros = {
        { "_topdir", out },
        { "_rpmdir", out },
        { "_builddir", out },
        { "_tmppath", out },
        { "_rpmfilename", "%{NAME}.rpm" },
        { "__os_install_post", "%{nil}" },
        { "__check_files", "%{nil}" },
        { "_build_id_links", "none" },
        // Would ask a shell, which the browser's sandbox does not have.
        { "_smp_build_ncpus", "1" },
        // The file classifier needs at least one attribute definition; the
        // dependency generators of rpm-build are not wanted.
        { "_fileattrsdir", fileAttrs },
    };
    for (const auto &macro : macros) {
        rpmPushMacro(nullptr, macro.first.constData(), nullptr, macro.second.constData(), RMIL_CMDLINE);
    }

    bool built = false;
    const QByteArray spec = QFile::encodeName(specPath);
    QByteArray root = QFile::encodeName(buildRoot);
    rpmSpec parsed = rpmSpecParse(spec.constData(), RPMSPEC_ANYARCH | RPMSPEC_FORCE, root.constData());
    if (!parsed) {
        *error = QStringLiteral("cannot parse the spec: %1").arg(QString::fromUtf8(rpmlogMessage()));
    } else {
        struct rpmBuildArguments_s arguments;
        memset(&arguments, 0, sizeof(arguments));
        arguments.buildAmount = RPMBUILD_PACKAGEBINARY;
        arguments.buildRootOverride = root.data();
        rpmts ts = rpmtsCreate();
        const int rc = rpmSpecBuild(ts, parsed, &arguments);
        rpmtsFree(ts);
        rpmSpecFree(parsed);
        built = rc == 0;
        if (!built) {
            *error = QStringLiteral("rpm build failed: %1").arg(QString::fromUtf8(rpmlogMessage()));
        }
    }

    for (auto macro = macros.crbegin(); macro != macros.crend(); ++macro) {
        rpmPopMacro(nullptr, macro->first.constData());
    }
    return built;
}
}

namespace WebAppPackage {

QString packageName(const QString &id)
{
    return browserName() + QStringLiteral("-webapp-") + id;
}

QString desktopFilePath(const QString &id)
{
    return QStringLiteral("/usr/share/applications/") + packageName(id) + QStringLiteral(".desktop");
}

QString launcherPath(const QString &id)
{
    return QStringLiteral("/usr/libexec/") + browserName() + QStringLiteral("/apps/") + id;
}

bool installed(const QString &id)
{
    return QFileInfo(desktopFilePath(id)).isFile();
}

QString build(const Contents &contents, const QString &workDir, QString *error)
{
    QString ignored;
    if (!error) {
        error = &ignored;
    }
    const QString &id = contents.id;
    const QString package = packageName(id);
    const QString name = contents.name.simplified();
    if (id.isEmpty() || name.isEmpty() || !contents.startUrl.isValid() || contents.icon.isNull()) {
        *error = QStringLiteral("incomplete web app");
        return QString();
    }

    QList<File> files;
    // Exec is "<link> x-webapp:<id>", nothing that needs quoting: the app
    // finds its start page and name here (see WebApp::run).
    files.append({ desktopFilePath(id), QStringLiteral(
                       "[Desktop Entry]\n"
                       "Type=Application\n"
                       "Name=%1\n"
                       "Comment=%1\n"
                       "Icon=%2\n"
                       "Exec=/usr/bin/invoker --type=silica-qt5 -- %3 x-webapp:%4\n"
                       "X-Browser-WebApp-Url=%5\n"
                       "\n"
                       "[X-Sailjail]\n"
                       "Permissions=WebView;Internet;Notifications;Audio;Camera;Location;UserDirs\n"
                       "OrganizationName=%6\n"
                       "ApplicationName=%7\n").arg(escapeDesktopEntryValue(name), package,
                                                   launcherPath(id), id,
                                                   escapeDesktopEntryValue(contents.startUrl.toString(QUrl::FullyEncoded)),
                                                   contents.organizationName, contents.applicationName).toUtf8(),
                   QString() });
    // A relative link: rpm rejects absolute ones.
    files.append({ launcherPath(id), QByteArray(),
                   QDir(QFileInfo(launcherPath(id)).path()).relativeFilePath(BrowserBinary) });
    for (int size : IconSizes) {
        QByteArray png;
        QBuffer buffer(&png);
        if (!buffer.open(QIODevice::WriteOnly) || !launcherIcon(contents.icon, size).save(&buffer, "PNG")) {
            *error = QStringLiteral("cannot write the %1 pixel icon").arg(size);
            return QString();
        }
        files.append({ QStringLiteral("/usr/share/icons/hicolor/%1x%1/apps/%2.png").arg(size).arg(package),
                       png, QString() });
    }
    // Used when the app runs in the browser's sandbox.
    files.append({ QStringLiteral("/etc/sailjail/permissions/") + package + QStringLiteral(".profile"),
                   QStringLiteral("# -*- mode: sh -*-\n"
                                  "# Sailjail profile of the web app %1 of %2.\n"
                                  "dbus-user.own %3\n").arg(name, contents.productName,
                                                            contents.serviceName).toUtf8(),
                   QString() });

    QMutexLocker lock(&buildMutex);

    QDir work(workDir);
    if (work.exists() && !work.removeRecursively()) {
        *error = QStringLiteral("cannot clear %1").arg(workDir);
        return QString();
    }
    const QString root = workDir + QStringLiteral("/root");
    const QString out = workDir + QStringLiteral("/out");
    if (!QDir().mkpath(root) || !QDir().mkpath(out + QStringLiteral("/fileattrs"))) {
        *error = QStringLiteral("cannot create %1").arg(workDir);
        return QString();
    }
    // Matches no file.
    if (!writeFile(out + QStringLiteral("/fileattrs/none.attr"), "%__none_path ^$\n", error)) {
        return QString();
    }

    QStringList fileList;
    for (const File &file : files) {
        const QString path = root + file.path;
        if (!file.linkTarget.isEmpty()) {
            QDir().mkpath(QFileInfo(path).path());
            if (!QFile::link(file.linkTarget, path)) {
                *error = QStringLiteral("cannot create the link %1").arg(path);
                return QString();
            }
        } else if (!writeFile(path, file.data, error)) {
            return QString();
        }
        fileList.append(file.path);
    }

    const QString summary = specText(QStringLiteral("%1 (%2 web app)").arg(name, contents.productName));
    const QString spec = QStringLiteral(
                "Name: %1\n"
                "Version: 1\n"
                // Adding the app again updates it.
                "Release: %2\n"
                "Summary: %3\n"
                "License: MPL-2.0\n"
                "BuildArch: noarch\n"
                "Requires: %4\n"
                "AutoReqProv: no\n"
                "\n"
                "%description\n"
                "%5\n"
                "\n"
                "%files\n"
                "%defattr(-,root,root,-)\n"
                "%6\n").arg(package,
                            QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyyMMddHHmmss")),
                            summary, browserName(),
                            specText(QStringLiteral("The web app %1 at %2, added to the app grid by %3.")
                                     .arg(name, contents.startUrl.toString(QUrl::FullyEncoded),
                                          contents.productName)),
                            fileList.join(QLatin1Char('\n')));
    const QString specPath = workDir + QStringLiteral("/") + package + QStringLiteral(".spec");
    if (!writeFile(specPath, spec.toUtf8(), error)) {
        return QString();
    }

    if (!rpmBuild(specPath, root, out, error)) {
        return QString();
    }
    const QString rpm = out + QLatin1Char('/') + package + QStringLiteral(".rpm");
    if (!QFileInfo(rpm).isFile()) {
        *error = QStringLiteral("rpm did not write %1").arg(rpm);
        return QString();
    }
    // Only the package is needed now.
    QDir(root).removeRecursively();
    return rpm;
}

}
