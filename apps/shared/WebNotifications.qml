/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this file,
 * You can obtain one at http://mozilla.org/MPL/2.0/. */

// Shows the engine's web notifications (embed:notification, sent by
// EmbedLiteAlertsService) as Sailfish notifications.
//
// Tapping a notification or one of its actions makes the home screen call
//   <service> <path> <iface>.<method>(name, action, origin)
// which the owner hands to activate(). Going through D-Bus rather than the
// clicked() signal lets the home screen bring the application to the front.

import QtQuick 2.0
import Nemo.Notifications 1.0
import Sailfish.WebEngine 1.0

QtObject {
    id: root

    // Empty values make the home screen use the application's desktop entry.
    property string appName
    property string appIcon

    // Where taps on a notification go.
    property string service
    property string path
    property string iface
    property string method: "activateNotification"

    // name -> Notification
    property var _notifications: ({})

    // Hands a tap to the page or its service worker. Returns whether the
    // notification is still known to the engine: after a restart it is not.
    function activate(name, action) {
        if (!_notifications[name]) {
            return false
        }
        WebEngine.notifyObservers("embedui:notification", {
                                      "msg": "clicked",
                                      "name": name,
                                      "action": action || ""
                                  })
        return true
    }

    function _remoteAction(name, actionName, displayName, origin) {
        return {
            "name": actionName,
            "displayName": displayName,
            "service": service,
            "path": path,
            "iface": iface,
            "method": method,
            "arguments": [ name, actionName === "default" ? "" : actionName, origin ]
        }
    }

    function _show(data) {
        var name = data.name
        var previous = _notifications[name]
        var notification = previous || notificationComponent.createObject(root, { "name": name })
        if (!notification) {
            return
        }

        var actions = [ _remoteAction(name, "default", "", data.origin || "") ]
        var webActions = data.actions || []
        for (var i = 0; i < webActions.length; ++i) {
            // "default" is the home screen's name for tapping the notification.
            if (webActions[i].action && webActions[i].action !== "default") {
                actions.push(_remoteAction(name, webActions[i].action,
                                           webActions[i].title, data.origin || ""))
            }
        }

        notification.appName = appName
        notification.appIcon = appIcon
        notification.summary = data.title || ""
        notification.body = data.body || ""
        notification.previewSummary = notification.summary
        notification.previewBody = notification.body
        // Where the notification came from, below its text.
        notification.subText = data.host || ""
        notification.icon = data.icon || ""
        notification.timestamp = new Date()
        notification.remoteActions = actions
        _notifications[name] = notification
        // Publishing again replaces the shown notification (same tag).
        notification.publish()
    }

    function _close(name) {
        var notification = _notifications[name]
        if (!notification) {
            return
        }
        delete _notifications[name]
        notification.close()
        notification.destroy()
    }

    function _closed(notification) {
        if (_notifications[notification.name] !== notification) {
            return
        }
        delete _notifications[notification.name]
        WebEngine.notifyObservers("embedui:notification", {
                                      "msg": "closed",
                                      "name": notification.name
                                  })
        notification.destroy()
    }

    property Component notificationComponent: Component {
        Notification {
            id: notification
            property string name
            onClosed: root._closed(notification)
        }
    }

    property Connections _engine: Connections {
        target: WebEngine
        onRecvObserve: {
            if (message !== "embed:notification") {
                return
            }
            if (data.msg === "show") {
                root._show(data)
            } else if (data.msg === "close") {
                root._close(data.name)
            }
        }
    }

    Component.onCompleted: WebEngine.addObserver("embed:notification")
}
