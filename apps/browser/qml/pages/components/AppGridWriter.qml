/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this file,
 * You can obtain one at http://mozilla.org/MPL/2.0/. */

import QtQuick 2.0
import Sailfish.Silica 1.0
import Sailfish.Browser 1.0

// Adds a page to the app grid and tells how it went. A web page becomes an
// app, which takes a moment to prepare before the system asks to install it.
DesktopBookmarkWriter {
    onPreparing: {
        //: Shown while a web page is being turned into an app, %1 is its title
        //% "Preparing %1 for the App Grid"
        Notices.show(qsTrId("sailfish_browser-la-preparing_web_app").arg(title), Notice.Short)
    }
    onFailed: {
        console.warn("Could not add", title, "to the App Grid:", reason)
        //: %1 is the title of the page that could not be added to the app grid
        //% "Could not add %1 to the App Grid"
        Notices.show(qsTrId("sailfish_browser-la-add_web_app_failed").arg(title), Notice.Long)
    }
    onSaved: destroy()
}
