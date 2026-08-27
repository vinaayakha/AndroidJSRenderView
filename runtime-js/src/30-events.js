/* ------------------------------------------------------------------ */
/* Events                                                              */
/* ------------------------------------------------------------------ */

function JsrvEvent(type, init) {
    init = init || {};
    this.type = type;
    this.bubbles = init.bubbles !== false;
    this.cancelable = init.cancelable !== false;
    this.defaultPrevented = false;
    this.target = null;
    this.currentTarget = null;
    this.eventPhase = 0;
    this.timeStamp = Date.now();
    this._stopped = false;
    this._stoppedImmediate = false;
    if (init.detail !== undefined) this.detail = init.detail;
}

JsrvEvent.prototype.preventDefault = function () {
    if (this.cancelable) this.defaultPrevented = true;
};
JsrvEvent.prototype.stopPropagation = function () { this._stopped = true; };
JsrvEvent.prototype.stopImmediatePropagation = function () {
    this._stopped = true;
    this._stoppedImmediate = true;
};

Node.prototype.addEventListener = function (type, handler, options) {
    if (!handler) return;
    if (!this._listeners) this._listeners = Object.create(null);
    var capture = options === true || (options && options.capture);
    var key = capture ? '!' + type : type;
    var list = this._listeners[key] || (this._listeners[key] = []);
    if (list.indexOf(handler) < 0) list.push(handler);

    /* Tell native which event families this subtree cares about so hit
     * testing can skip everything that has no listener at all. */
    if (this._h) N.setListener(this._h, type, true);
};

Node.prototype.removeEventListener = function (type, handler, options) {
    if (!this._listeners) return;
    var capture = options === true || (options && options.capture);
    var key = capture ? '!' + type : type;
    var list = this._listeners[key];
    if (!list) return;
    var i = list.indexOf(handler);
    if (i >= 0) list.splice(i, 1);
    if (!list.length && !(this._listeners[type] || []).length && this._h)
        N.setListener(this._h, type, false);
};

function invokeListeners(node, event, capture) {
    var key = capture ? '!' + event.type : event.type;
    var list = node._listeners && node._listeners[key];
    if (!list || !list.length) return;

    event.currentTarget = node;
    var copy = list.slice();
    for (var i = 0; i < copy.length; i++) {
        try {
            var h = copy[i];
            if (typeof h === 'function') h.call(node, event);
            else if (h && typeof h.handleEvent === 'function') h.handleEvent(event);
        } catch (err) {
            console.error('listener for "' + event.type + '" threw:', err && (err.stack || err.message || err));
        }
        if (event._stoppedImmediate) return;
    }
}

/** Fires on one node only, no capture or bubble. */
function dispatchLocal(node, event) {
    event.target = node;
    invokeListeners(node, event, false);
    return !event.defaultPrevented;
}

/** Full capture -> target -> bubble, the way the DOM does it. */
function dispatchEvent(node, event) {
    event.target = node;

    var path = [];
    for (var n = node; n; n = n.parentNode) path.push(n);

    event.eventPhase = 1;
    for (var i = path.length - 1; i > 0; i--) {
        invokeListeners(path[i], event, true);
        if (event._stopped) { event.eventPhase = 0; return !event.defaultPrevented; }
    }

    event.eventPhase = 2;
    invokeListeners(node, event, true);
    if (!event._stoppedImmediate) invokeListeners(node, event, false);

    if (event.bubbles && !event._stopped) {
        event.eventPhase = 3;
        for (var k = 1; k < path.length; k++) {
            invokeListeners(path[k], event, false);
            if (event._stopped) break;
        }
    }
    event.eventPhase = 0;
    return !event.defaultPrevented;
}

Node.prototype.dispatchEvent = function (event) { return dispatchEvent(this, event); };

/* ------------------------------------------------------------------ */
/* Native -> JS event entry point                                      */
/* ------------------------------------------------------------------ */

N.setOnEvent(function (handle, type, numbers, detail) {
    var target = registry.get(handle);
    if (!target) return;

    /* A native edit changed the control's value; refresh the JS mirror
     * before any handler reads it. */
    if (type === 'input' && target._attrs) {
        var live = N.getAttribute(handle, 'value');
        target._attrs['value'] = live == null ? '' : live;
    }

    var event = new JsrvEvent(type, { bubbles: true, cancelable: true });
    if (numbers && numbers.length >= 2) {
        event.clientX = event.pageX = event.x = numbers[0];
        event.clientY = event.pageY = event.y = numbers[1];
        event.screenX = numbers[0];
        event.screenY = numbers[1];
    }
    if (detail) for (var k in detail) event[k] = detail[k];

    if (type === 'pointerdown' || type === 'pointerup' || type === 'pointermove' ||
        type === 'pointercancel') {
        event.pointerId = 1;
        event.pointerType = 'touch';
        event.button = 0;
        event.buttons = type === 'pointerup' ? 0 : 1;
    }
    if (type === 'click') { event.button = 0; event.detail = 1; }

    /* Elements are also given the touch aliases, because plenty of code
     * still listens for touchstart/touchend rather than pointer events. */
    dispatchEvent(target, event);

    var alias = type === 'pointerdown' ? 'touchstart'
              : type === 'pointerup'   ? 'touchend'
              : type === 'pointermove' ? 'touchmove'
              : type === 'pointercancel' ? 'touchcancel' : null;
    if (alias) {
        var touch = { identifier: 1, clientX: event.clientX, clientY: event.clientY,
                      pageX: event.pageX, pageY: event.pageY, target: target };
        var te = new JsrvEvent(alias, { bubbles: true, cancelable: true });
        te.touches = alias === 'touchend' || alias === 'touchcancel' ? [] : [touch];
        te.changedTouches = [touch];
        te.targetTouches = te.touches;
        dispatchEvent(target, te);
    }

    var mouseAlias = type === 'pointerdown' ? 'mousedown'
                   : type === 'pointerup'   ? 'mouseup'
                   : type === 'pointermove' ? 'mousemove' : null;
    if (mouseAlias) {
        var me = new JsrvEvent(mouseAlias, { bubbles: true, cancelable: true });
        me.clientX = event.clientX; me.clientY = event.clientY;
        me.pageX = event.pageX; me.pageY = event.pageY;
        me.button = 0;
        dispatchEvent(target, me);
    }
});
