/****************************************************************************
**
** Copyright (c) 2026 Jolla Mobile Ltd
**
****************************************************************************/

/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this file,
 * You can obtain one at http://mozilla.org/MPL/2.0/. */

#ifndef BROWSERBRANDING_H
#define BROWSERBRANDING_H

// The system browser is called "Browser", a translated name, and uses the
// theme's browser icon. A browser installed next to it is built with its own
// name and icon so that people can tell the two apart:
//   BROWSER_APP_NAME  its name, not translated; covers show it
//   BROWSER_APP_ICON  its launcher icon, a file path or an image://theme URL

#ifndef BROWSER_APP_ICON
#define BROWSER_APP_ICON "image://theme/icon-launcher-browser"
#endif

#endif // BROWSERBRANDING_H
