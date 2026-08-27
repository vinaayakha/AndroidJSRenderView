/* ------------------------------------------------------------------ */
/* window, location, history                                           */
/* ------------------------------------------------------------------ */

/*
 * The `open=` parameter arrives here. React Router (and every other router)
 * reads location and listens for popstate, so making those real is all it
 * takes for a host-side route change to drive the SPA.
 */

function parseUrl(href, base) {
    var out = { href: href, protocol: 'https:', host: '', hostname: '', port: '',
                pathname: '/', search: '', hash: '', origin: '' };
    var s = String(href);

    var hashAt = s.indexOf('#');
    if (hashAt >= 0) { out.hash = s.slice(hashAt); s = s.slice(0, hashAt); }
    var qAt = s.indexOf('?');
    if (qAt >= 0) { out.search = s.slice(qAt); s = s.slice(0, qAt); }

    var schemeAt = s.indexOf('://');
    if (schemeAt >= 0) {
        out.protocol = s.slice(0, schemeAt + 1);
        var rest = s.slice(schemeAt + 3);
        var slash = rest.indexOf('/');
        out.host = slash >= 0 ? rest.slice(0, slash) : rest;
        out.pathname = slash >= 0 ? rest.slice(slash) : '/';
    } else if (base) {
        var b = parseUrl(base);
        out.protocol = b.protocol;
        out.host = b.host;
        out.pathname = s.charAt(0) === '/' ? s : b.pathname.replace(/[^/]*$/, '') + s;
    } else {
        out.pathname = s || '/';
    }

    var colon = out.host.lastIndexOf(':');
    out.hostname = colon > 0 ? out.host.slice(0, colon) : out.host;
    out.port = colon > 0 ? out.host.slice(colon + 1) : '';
    out.origin = out.protocol + '//' + out.host;
    out.href = out.origin + out.pathname + out.search + out.hash;
    return out;
}

var baseUrl = viewport.baseUrl || 'https://localhost/';
var routeParts = parseUrl(viewport.route || '/', baseUrl);

var location = {
    _parts: routeParts,
    get href() { return this._parts.href; },
    set href(v) { navigate(v, true); },
    get protocol() { return this._parts.protocol; },
    get host() { return this._parts.host; },
    get hostname() { return this._parts.hostname; },
    get port() { return this._parts.port; },
    get origin() { return this._parts.origin; },
    get pathname() { return this._parts.pathname; },
    set pathname(v) { navigate(v, true); },
    get search() { return this._parts.search; },
    get hash() { return this._parts.hash; },
    set hash(v) { navigate(this._parts.pathname + this._parts.search +
                           (v.charAt(0) === '#' ? v : '#' + v), true); },
    assign: function (v) { navigate(v, true); },
    replace: function (v) { navigate(v, false); },
    reload: function () {},
    toString: function () { return this._parts.href; },
};

var historyStack = [routeParts.href];
var historyIndex = 0;
var historyStates = [null];

var history = {
    get length() { return historyStack.length; },
    get state() { return historyStates[historyIndex]; },
    get scrollRestoration() { return 'auto'; },
    set scrollRestoration(_v) {},

    pushState: function (state, title, url) {
        if (url != null) {
            location._parts = parseUrl(String(url), baseUrl);
            historyStack = historyStack.slice(0, historyIndex + 1);
            historyStates = historyStates.slice(0, historyIndex + 1);
            historyStack.push(location._parts.href);
            historyStates.push(state === undefined ? null : state);
            historyIndex = historyStack.length - 1;
        } else {
            historyStates[historyIndex] = state === undefined ? null : state;
        }
    },

    replaceState: function (state, title, url) {
        if (url != null) {
            location._parts = parseUrl(String(url), baseUrl);
            historyStack[historyIndex] = location._parts.href;
        }
        historyStates[historyIndex] = state === undefined ? null : state;
    },

    go: function (delta) {
        var target = historyIndex + (delta || 0);
        if (target < 0 || target >= historyStack.length) return;
        historyIndex = target;
        location._parts = parseUrl(historyStack[target], baseUrl);
        firePopState();
    },
    back: function () { this.go(-1); },
    forward: function () { this.go(1); },
};

function firePopState() {
    var ev = new JsrvEvent('popstate', { bubbles: false, cancelable: false });
    ev.state = historyStates[historyIndex];
    dispatchLocal(window, ev);
}

function navigate(url, push) {
    if (push) history.pushState(null, '', url);
    else history.replaceState(null, '', url);
    firePopState();
}

/* ------------------------------------------------------------------ */
/* matchMedia                                                          */
/* ------------------------------------------------------------------ */

var mediaQueries = [];

function evaluateMedia(query) {
    var q = String(query).toLowerCase();
    var w = N.viewport().width;
    var ok = true;

    var min = /min-width\s*:\s*([\d.]+)px/.exec(q);
    if (min) ok = ok && w >= parseFloat(min[1]);
    var max = /max-width\s*:\s*([\d.]+)px/.exec(q);
    if (max) ok = ok && w <= parseFloat(max[1]);
    if (q.indexOf('prefers-color-scheme') >= 0) {
        var wantsDark = q.indexOf('dark') >= 0;
        ok = ok && (wantsDark === !!viewport.dark);
    }
    return ok;
}

function matchMedia(query) {
    var mql = {
        media: String(query),
        matches: evaluateMedia(query),
        _listeners: [],
        addEventListener: function (type, fn) { if (type === 'change') this._listeners.push(fn); },
        removeEventListener: function (type, fn) {
            var i = this._listeners.indexOf(fn);
            if (i >= 0) this._listeners.splice(i, 1);
        },
        addListener: function (fn) { this._listeners.push(fn); },
        removeListener: function (fn) { this.removeEventListener('change', fn); },
        onchange: null,
    };
    mediaQueries.push(mql);
    return mql;
}

function refreshMediaQueries() {
    for (var i = 0; i < mediaQueries.length; i++) {
        var mql = mediaQueries[i];
        var now = evaluateMedia(mql.media);
        if (now === mql.matches) continue;
        mql.matches = now;
        var ev = { matches: now, media: mql.media };
        if (typeof mql.onchange === 'function') mql.onchange(ev);
        for (var k = 0; k < mql._listeners.length; k++) {
            try { mql._listeners[k](ev); } catch (e) { console.error(e); }
        }
    }
}

/* ------------------------------------------------------------------ */
/* window                                                              */
/* ------------------------------------------------------------------ */

var window = globalThis;

window.window = window;
window.self = window;
window.document = document;
window.location = location;
window.history = history;
window.matchMedia = matchMedia;
window.Event = JsrvEvent;
window.CustomEvent = function (type, init) {
    JsrvEvent.call(this, type, init);
    this.detail = init && init.detail !== undefined ? init.detail : null;
};
window.CustomEvent.prototype = Object.create(JsrvEvent.prototype);
window.Node = Node;
window.Element = Element;
window.HTMLElement = Element;
window.Text = TextNode;
window.Comment = CommentNode;
window.DocumentFragment = DocumentFragment;

/*
 * Read through to native rather than trusting the snapshot taken at boot:
 * this file is evaluated in the View constructor, before the first measure
 * pass, so the cached viewport is 0x0 until a resize lands.
 */
function liveViewport() {
    viewport = N.viewport();
    return viewport;
}

Object.defineProperties(window, {
    innerWidth:        { get: function () { return liveViewport().width; }, configurable: true },
    innerHeight:       { get: function () { return liveViewport().height; }, configurable: true },
    outerWidth:        { get: function () { return liveViewport().width; }, configurable: true },
    outerHeight:       { get: function () { return liveViewport().height; }, configurable: true },
    devicePixelRatio:  { get: function () { return liveViewport().density; }, configurable: true },
    scrollX:           { get: function () { return 0; }, configurable: true },
    scrollY:           { get: function () { return 0; }, configurable: true },
    pageXOffset:       { get: function () { return 0; }, configurable: true },
    pageYOffset:       { get: function () { return 0; }, configurable: true },
});

window.navigator = {
    /* The same string the host sends on the wire, so feature detection and
     * server-side negotiation cannot disagree about what this client is. */
    userAgent: viewport.userAgent || 'jsrv/0.1 (Android)',
    vendor: 'Google Inc.',
    platform: 'Android',
    language: 'en-US',
    languages: ['en-US'],
    onLine: true,
    maxTouchPoints: 5,
};

window.screen = {
    get width() { return liveViewport().width; },
    get height() { return liveViewport().height; },
    get availWidth() { return liveViewport().width; },
    get availHeight() { return liveViewport().height; },
};

window.addEventListener = Node.prototype.addEventListener.bind(window);
window.removeEventListener = Node.prototype.removeEventListener.bind(window);
window.dispatchEvent = function (e) { return dispatchLocal(window, e); };
window.scrollTo = function () {};
window.getComputedStyle = function (el) {
    /* Real computed values live in C and are not worth a round trip per
     * property; the inline style is what code that calls this usually
     * wrote itself. */
    return el && el.style ? el.style : {};
};
window.getSelection = function () { return null; };
window.alert = function (msg) { console.warn('alert:', msg); };

/*
 * localStorage is backed by the host (SharedPreferences), scoped to the
 * document origin. It survives process death, which is the whole point —
 * an in-memory map looks identical until the first cold start.
 */
window.localStorage = {
    getItem: function (k) { return N.storageGet(String(k)); },
    setItem: function (k, v) { N.storageSet(String(k), String(v)); },
    removeItem: function (k) { N.storageRemove(String(k)); },
    clear: function () { N.storageClear(); },
    key: function (i) {
        var keys = N.storageKeys();
        return i >= 0 && i < keys.length ? keys[i] : null;
    },
    get length() { return N.storageKeys().length; },
};

/* sessionStorage really is per-session, so it stays in memory. */
window.sessionStorage = (function () {
    var store = Object.create(null);
    return {
        getItem: function (k) { return k in store ? store[k] : null; },
        setItem: function (k, v) { store[k] = String(v); },
        removeItem: function (k) { delete store[k]; },
        clear: function () { store = Object.create(null); },
        key: function (i) { return Object.keys(store)[i] || null; },
        get length() { return Object.keys(store).length; },
    };
})();
