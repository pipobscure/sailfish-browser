/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this file,
 * You can obtain one at http://mozilla.org/MPL/2.0/. */

// A web app from the app grid: the site's own page and nothing else, no
// address bar, tabs or browser menu. Pages outside the app's scope open in
// the browser.

import QtQuick 2.6
import Sailfish.Silica 1.0
import Sailfish.WebView 1.0

ApplicationWindow {
    id: window

    allowedOrientations: defaultAllowedOrientations
    _defaultPageOrientations: Orientation.All

    cover: Component {
        CoverBackground {
            Label {
                anchors {
                    left: parent.left
                    right: parent.right
                    verticalCenter: parent.verticalCenter
                    margins: Theme.paddingLarge
                }
                text: WebApp.name
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
                maximumLineCount: 3
                font.pixelSize: Theme.fontSizeLarge
                color: Theme.highlightColor
            }
        }
    }

    initialPage: Component {
        WebViewPage {
            allowedOrientations: Orientation.All

            WebView {
                id: webView

                anchors.fill: parent
                url: WebApp.startUrl

                property bool manifestChecked

                onLoadingChanged: {
                    if (loading || manifestChecked) {
                        return
                    }
                    manifestChecked = true
                    runJavaScript("(function() {"
                                  + " var link = document.querySelector('link[rel~=\\\"manifest\\\"]');"
                                  + " return link ? link.href : ''; })()",
                                  function(href) { WebApp.useManifest(href || "") })
                }

                onUrlChanged: {
                    if (WebApp.inScope(url)) {
                        return
                    }
                    // Leaving the app: show the page in the browser and stay
                    // where we were.
                    WebApp.openExternally(url)
                    if (canGoBack) {
                        goBack()
                    } else {
                        url = WebApp.startUrl
                    }
                }
            }
        }
    }
}
