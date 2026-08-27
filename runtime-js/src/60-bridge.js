/* ------------------------------------------------------------------ */
/* Native module bridge                                                */
/* ------------------------------------------------------------------ */

/*
 * `Native.camera.takePhoto(...)` -> a promise. Modules are registered on
 * the Kotlin side; this proxy makes any name callable and lets the host
 * reject unknown ones, so JS needs no registration step of its own.
 */
var Native = new Proxy({}, {
    get: function (_target, moduleName) {
        if (typeof moduleName !== 'string') return undefined;
        return new Proxy({}, {
            get: function (_t, method) {
                if (typeof method !== 'string') return undefined;
                if (method === 'then') return undefined;   /* not a thenable */
                return function () {
                    var args = Array.prototype.slice.call(arguments);
                    return N.nativeCall(moduleName, method, args);
                };
            },
        });
    },
});

window.Native = Native;

/* ------------------------------------------------------------------ */
/* Host hooks                                                          */
/* ------------------------------------------------------------------ */
/* Called from C by name; see jsrv_view_open / jsrv_view_resize etc. */

N.onRouteChange = function (payload) {
    if (!payload || !payload.route) return;
    /* A host-driven route change is a navigation, not a replacement: the
     * app's back handling should be able to return to where it was. */
    navigate(payload.route, true);
    N.invalidate();
};

N.onResize = function (payload) {
    viewport = N.viewport();
    if (payload) {
        if (payload.width != null) viewport.width = payload.width;
        if (payload.height != null) viewport.height = payload.height;
    }
    refreshMediaQueries();
    dispatchLocal(window, new JsrvEvent('resize', { bubbles: false }));
};

N.onBackPressed = function () {
    /* Report whether JS consumed it, so the Activity knows to finish. */
    var ev = new JsrvEvent('jsrv:back', { bubbles: false, cancelable: true });
    dispatchLocal(window, ev);
    if (ev.defaultPrevented) return true;

    if (historyIndex > 0) { history.back(); return true; }
    return false;
};

N.onHostEvent = function (payload) {
    var ev = new JsrvEvent((payload && payload.name) || 'hostevent', { bubbles: false });
    ev.detail = payload && payload.detail !== undefined ? payload.detail : payload;
    dispatchLocal(window, ev);
};

N.saveState = function () {
    var ev = new JsrvEvent('jsrv:savestate', { bubbles: false });
    ev.state = {};
    dispatchLocal(window, ev);
    return { route: location.pathname + location.search + location.hash,
             history: { stack: historyStack, index: historyIndex, states: historyStates },
             app: ev.state };
};

N.restoreState = function (saved) {
    if (!saved) return;
    if (saved.history && saved.history.stack) {
        historyStack = saved.history.stack;
        historyStates = saved.history.states || historyStack.map(function () { return null; });
        historyIndex = saved.history.index || 0;
    }
    if (saved.route) location._parts = parseUrl(saved.route, baseUrl);

    var ev = new JsrvEvent('jsrv:restorestate', { bubbles: false });
    ev.state = saved.app || {};
    dispatchLocal(window, ev);
    firePopState();
};

/* ------------------------------------------------------------------ */
/* Boot                                                                */
/* ------------------------------------------------------------------ */

/* Bundles routinely register for these; firing them keeps app code that
 * waits for the document happy. */
function fireReady() {
    document.readyState = 'complete';
    dispatchLocal(document, new JsrvEvent('DOMContentLoaded', { bubbles: false }));
    dispatchLocal(window, new JsrvEvent('load', { bubbles: false }));
}

document.readyState = 'loading';
Promise.resolve().then(fireReady);

console.log('[jsrv] runtime ready, viewport ' +
            viewport.width + 'x' + viewport.height +
            ' @' + viewport.density + 'x route=' + viewport.route);
