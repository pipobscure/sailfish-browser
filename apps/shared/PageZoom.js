/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

// Zooms the page the way desktop Firefox does: CSS pixels grow and the page
// lays itself out again for the narrower viewport, unlike pinch zoom.
//
// The view sends the zoom as "embed:fullZoom" { zoom }. The zoom belongs to
// the browsing context, so later pages keep it; a page that gets a new
// browsing context (one loaded in another process) asks for it again with
// "embed:fullZoomWanted".

(function() {
    var zoom = 0;

    function apply() {
        if (!zoom) {
            return;
        }
        try {
            var context = docShell.browsingContext;
            if (context.fullZoom !== zoom) {
                context.fullZoom = zoom;
            }
        } catch (e) {
        }
    }

    addMessageListener("embed:fullZoom", function(message) {
        zoom = message.data.zoom || 1;
        apply();
    });

    addEventListener("DOMWindowCreated", apply, true);
    addEventListener("pageshow", apply, true);

    sendAsyncMessage("embed:fullZoomWanted", {});
})();
