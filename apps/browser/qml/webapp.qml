/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this file,
 * You can obtain one at http://mozilla.org/MPL/2.0/. */

// A web app from the app grid: the site's own page and nothing else, no
// address bar, tabs or browser menu. Pages outside the app's scope open in
// the browser.

import QtQuick 2.6
import Sailfish.Silica 1.0
import Sailfish.WebView 1.0
// Namespaced: shared/ also holds the browser's own WebView, which would
// shadow Sailfish.WebView's.
import "shared" as Shared

ApplicationWindow {
    id: window

    property Item webView
    // The latest picture of the page for the cover.
    property var coverGrab
    // The page's own icon, for apps that have no other.
    property string pageIcon

    function grabCover() {
        coverSettleTimer.stop()
        coverGrabTimer.stop()
        // An inactive view may no longer hold its page's picture.
        if (!webView || !webView.painted || webView.width < 1 || webView.height < 1
                || Qt.application.state !== Qt.ApplicationActive) {
            return
        }
        webView.grabToImage(function(result) { window.coverGrab = result },
                            Qt.size(Math.round(webView.width / 2), Math.round(webView.height / 2)))
    }

    allowedOrientations: defaultAllowedOrientations

    // The page's notifications, named after the app. Taps raise the window
    // through WebApp.activateNotification.
    Shared.WebNotifications {
        id: notifications

        appName: WebApp.name
        appIcon: WebApp.iconPath
        service: WebApp.serviceName
        path: "/"
        iface: "org.sailfishos.browser.webapp"
    }

    // Tells when the page plays media, and claims audio playback for it.
    Shared.ResourceController {
        id: resourceController
    }

    Connections {
        target: WebApp
        onNotificationActivated: notifications.activate(name, action)
    }
    _defaultPageOrientations: Orientation.All

    // Keep the cover's picture of the page current while the app is in use:
    // once the page has stopped changing, and every few seconds while it
    // keeps changing. The picture is taken while the app is on screen, so
    // that the cover shows the page as it was left.
    Timer {
        id: coverSettleTimer
        interval: 300
        onTriggered: window.grabCover()
    }
    Timer {
        id: coverGrabTimer
        interval: 2000
        onTriggered: window.grabCover()
    }
    Connections {
        target: window.webView
        onPlatformFrameGenerationChanged: {
            if (Qt.application.state !== Qt.ApplicationActive) {
                return
            }
            coverSettleTimer.restart()
            if (!coverGrabTimer.running) {
                coverGrabTimer.start()
            }
        }
    }

    cover: Component {
        CoverBackground {
            id: cover

            readonly property bool hasPreview: !!window.coverGrab

            Image {
                anchors.fill: parent
                visible: cover.hasPreview
                source: cover.hasPreview ? window.coverGrab.url : ""
                fillMode: Image.PreserveAspectCrop
                horizontalAlignment: Image.AlignLeft
                verticalAlignment: Image.AlignTop
            }

            // Shade under the name, so that it reads on any page.
            Rectangle {
                visible: cover.hasPreview
                anchors {
                    left: parent.left
                    right: parent.right
                    bottom: parent.bottom
                }
                height: titleRow.height + 2 * Theme.paddingLarge
                gradient: Gradient {
                    GradientStop { position: 0.0; color: "transparent" }
                    GradientStop { position: 0.4; color: Theme.rgba(Theme.overlayBackgroundColor, 0.8) }
                    GradientStop { position: 1.0; color: Theme.rgba(Theme.overlayBackgroundColor, 0.9) }
                }
            }

            Image {
                id: appIcon

                property bool failed

                readonly property url wanted: WebApp.icon != "" ? WebApp.icon
                                                                : window.pageIcon
                onWantedChanged: failed = false

                source: wanted != "" && !failed ? wanted : "image://theme/icon-launcher-bookmark"
                sourceSize { width: Theme.iconSizeLauncher; height: Theme.iconSizeLauncher }
                width: cover.hasPreview ? Theme.iconSizeMedium : Theme.iconSizeLauncher
                height: width
                fillMode: Image.PreserveAspectFit
                smooth: true
                cache: false
                onStatusChanged: {
                    if (status === Image.Error && source != "image://theme/icon-launcher-bookmark") {
                        failed = true
                    }
                }
            }

            Label {
                id: nameLabel
                text: WebApp.name
                truncationMode: TruncationMode.Elide
                color: Theme.primaryColor
            }

            // With a preview: icon and name in a row at the bottom. Without:
            // the icon in the middle and the name under it.
            Item {
                id: titleRow
                height: Math.max(appIcon.height, nameLabel.height)
                anchors {
                    left: parent.left
                    right: parent.right
                    bottom: parent.bottom
                    margins: Theme.paddingLarge
                }
            }

            states: [
                State {
                    when: cover.hasPreview
                    AnchorChanges {
                        target: appIcon
                        anchors.left: titleRow.left
                        anchors.verticalCenter: titleRow.verticalCenter
                    }
                    AnchorChanges {
                        target: nameLabel
                        anchors.left: appIcon.right
                        anchors.right: titleRow.right
                        anchors.verticalCenter: titleRow.verticalCenter
                    }
                    PropertyChanges {
                        target: nameLabel
                        anchors.leftMargin: Theme.paddingMedium
                        font.pixelSize: Theme.fontSizeSmall
                        horizontalAlignment: Text.AlignLeft
                        maximumLineCount: 1
                    }
                },
                State {
                    when: !cover.hasPreview
                    AnchorChanges {
                        target: appIcon
                        anchors.horizontalCenter: cover.horizontalCenter
                        anchors.verticalCenter: cover.verticalCenter
                    }
                    PropertyChanges {
                        target: appIcon
                        anchors.verticalCenterOffset: -Theme.paddingLarge - nameLabel.height / 2
                    }
                    AnchorChanges {
                        target: nameLabel
                        anchors.top: appIcon.bottom
                        anchors.left: cover.left
                        anchors.right: cover.right
                    }
                    PropertyChanges {
                        target: nameLabel
                        anchors.topMargin: Theme.paddingLarge
                        anchors.leftMargin: Theme.paddingLarge
                        anchors.rightMargin: Theme.paddingLarge
                        font.pixelSize: Theme.fontSizeLarge
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.Wrap
                        maximumLineCount: 2
                        color: Theme.highlightColor
                    }
                }
            ]
        }
    }

    initialPage: Component {
        WebViewPage {
            id: appPage

            // In portrait the camera covers the middle of the top edge, so
            // the page starts below it. The strip beside the camera holds
            // the page's zoom. Silica keeps pages clear of the camera in
            // landscape itself.
            readonly property int cutoutHeight: Math.max(0, Screen.topCutout.y + Screen.topCutout.height)
            readonly property bool cutoutAbove: orientation === Orientation.Portrait && cutoutHeight > 0
            readonly property bool cutoutBelow: orientation === Orientation.PortraitInverted && cutoutHeight > 0

            allowedOrientations: Orientation.All

            SilicaItem {
                id: cutoutStrip

                // The zoom steps of desktop Firefox.
                readonly property var zoomSteps: [0.3, 0.5, 0.67, 0.8, 0.9, 1, 1.1, 1.2, 1.33, 1.5, 1.7, 2, 2.4, 3, 4, 5]
                // The camera's edges, as seen in this orientation.
                readonly property int cameraLeft: appPage.cutoutBelow
                                                  ? width - Screen.topCutout.x - Screen.topCutout.width
                                                  : Screen.topCutout.x
                readonly property int cameraRight: cameraLeft + Screen.topCutout.width

                function zoomBy(direction) {
                    var zoom = WebApp.zoom
                    var steps = direction > 0 ? zoomSteps : zoomSteps.slice().reverse()
                    for (var i = 0; i < steps.length; ++i) {
                        if (direction > 0 ? steps[i] > zoom + 0.001 : steps[i] < zoom - 0.001) {
                            WebApp.zoom = steps[i]
                            return
                        }
                    }
                }

                visible: appPage.cutoutAbove || appPage.cutoutBelow
                width: parent.width
                height: appPage.cutoutHeight
                y: appPage.cutoutBelow ? parent.height - height : 0
                // As black as the camera, whatever the ambience.
                palette.colorScheme: Theme.LightOnDark

                Rectangle {
                    anchors.fill: parent
                    color: "black"
                }

                IconButton {
                    id: zoomOutButton

                    width: Math.min(Theme.itemSizeMedium, cutoutStrip.cameraLeft / 2)
                    height: parent.height
                    icon.source: "image://theme/icon-m-remove"
                    icon.sourceSize: Qt.size(Theme.iconSizeSmall, Theme.iconSizeSmall)
                    enabled: WebApp.zoom > cutoutStrip.zoomSteps[0] + 0.001
                    onClicked: cutoutStrip.zoomBy(-1)
                }

                // Tapping the zoom goes back to 100 %.
                BackgroundItem {
                    x: zoomOutButton.width
                    width: cutoutStrip.cameraLeft - x
                    height: parent.height
                    enabled: Math.abs(WebApp.zoom - 1) > 0.001
                    onClicked: WebApp.zoom = 1

                    Label {
                        anchors.centerIn: parent
                        text: Math.round(WebApp.zoom * 100) + " %"
                        font.pixelSize: Theme.fontSizeExtraSmall
                        color: parent.enabled ? (parent.highlighted ? cutoutStrip.palette.highlightColor
                                                                    : cutoutStrip.palette.primaryColor)
                                              : cutoutStrip.palette.secondaryColor
                    }
                }

                IconButton {
                    x: parent.width - width
                    width: Math.min(Theme.itemSizeMedium, (parent.width - cutoutStrip.cameraRight) / 2)
                    height: parent.height
                    icon.source: "image://theme/icon-m-add"
                    icon.sourceSize: Qt.size(Theme.iconSizeSmall, Theme.iconSizeSmall)
                    enabled: WebApp.zoom < cutoutStrip.zoomSteps[cutoutStrip.zoomSteps.length - 1] - 0.001
                    onClicked: cutoutStrip.zoomBy(1)
                }
            }

            // There is no back key and no toolbar: swiping the page to the
            // right goes back in the page's history, the way the page stack
            // goes back a page. The page slides aside over a back indicator,
            // and going back happens when it has slid far enough.
            //
            // The view sits in the right half of a flickable twice its width.
            // Swiping right scrolls towards the indicator in the left half;
            // swiping left is stopped at the bound and leaves the gesture to
            // the page. The web view hands a horizontal drag to its parent
            // under the same rules as the page stack's back gesture: when the
            // page cannot scroll that way, or the drag starts near the edge.
            Flickable {
                id: backSwipe

                readonly property real threshold: Theme.itemSizeMedium
                readonly property real offset: Math.max(0, width - contentX)
                property bool _returning

                function rest() {
                    cancelFlick()
                    returnAnimation.from = contentX
                    returnAnimation.restart()
                }

                anchors {
                    fill: parent
                    topMargin: appPage.cutoutAbove ? appPage.cutoutHeight : 0
                    bottomMargin: appPage.cutoutBelow ? appPage.cutoutHeight : 0
                }
                contentWidth: 2 * width
                contentHeight: height
                flickableDirection: Flickable.HorizontalFlick
                boundsBehavior: Flickable.StopAtBounds
                pressDelay: 0
                interactive: webView.canGoBack && !webView.textSelectionActive
                             && !webView.crashed && !returnAnimation.running

                onWidthChanged: {
                    returnAnimation.stop()
                    contentX = width
                }
                onDraggingChanged: {
                    if (dragging) {
                        return
                    }
                    if (offset >= threshold && webView.canGoBack) {
                        webView.goBack()
                    }
                    rest()
                }
                onMovementEnded: {
                    if (offset > 0 && !returnAnimation.running) {
                        rest()
                    }
                }

                NumberAnimation {
                    id: returnAnimation
                    target: backSwipe
                    property: "contentX"
                    to: backSwipe.width
                    duration: 200
                    easing.type: Easing.OutQuad
                }

                Icon {
                    x: backSwipe.width - backSwipe.offset / 2 - width / 2
                    anchors.verticalCenter: parent.verticalCenter
                    source: "image://theme/icon-m-back"
                    highlighted: backSwipe.offset >= backSwipe.threshold
                    opacity: Math.min(1, backSwipe.offset / backSwipe.threshold)
                    visible: backSwipe.offset > 0
                }

                WebView {
                    id: webView

                    x: backSwipe.width
                    width: backSwipe.width
                    height: backSwipe.height
                    url: WebApp.startUrl
                    // As Sailfish.WebView's own, except that the page keeps
                    // running in the background while it plays media.
                    active: resourceController.playbackHold
                            || !webViewPage
                            || _appActive && (webViewPage.status === PageStatus.Active
                                              || webViewPage.status === PageStatus.Deactivating)

                    property bool manifestChecked

                    Component.onCompleted: {
                        window.webView = webView
                        // Reports the page's icon (embed:pageMetadata).
                        loadFrameScript(Qt.resolvedUrl("shared/PageMetadata.js"))
                        addMessageListener("embed:pageMetadata")
                        // Zooms the page as WebApp.zoom says.
                        loadFrameScript(Qt.resolvedUrl("shared/PageZoom.js"))
                        addMessageListener("embed:fullZoomWanted")
                        sendZoom()
                    }

                    function sendZoom() {
                        sendAsyncMessage("embed:fullZoom", { "zoom": WebApp.zoom })
                    }
                    Component.onDestruction: window.webView = null

                    onLoadingChanged: {
                        if (!loading) {
                            coverSettleTimer.restart()
                        }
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

                Connections {
                    target: WebApp
                    onZoomChanged: webView.sendZoom()
                }

                Connections {
                    target: webView
                    onRecvAsyncMessage: {
                        if (message === "embed:fullZoomWanted") {
                            webView.sendZoom()
                        } else if (message === "embed:pageMetadata" && data.favicon
                                && WebApp.inScope(data.url || "")) {
                            window.pageIcon = data.favicon
                        }
                    }
                }
            }
        }
    }
}
