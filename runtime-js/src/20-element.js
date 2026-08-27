/* ------------------------------------------------------------------ */
/* CSSStyleDeclaration                                                 */
/* ------------------------------------------------------------------ */

/*
 * A Proxy rather than a fixed property list: frameworks set arbitrary
 * camelCase properties and any hard-coded list would be wrong the first
 * time someone used a property we forgot.
 */
function makeStyle(node) {
    var backing = Object.create(null);

    var api = {
        setProperty: function (prop, value) {
            backing[prop] = value;
            if (node._h) N.setStyle(node._h, prop, value == null ? '' : String(value));
        },
        removeProperty: function (prop) {
            var old = backing[prop];
            delete backing[prop];
            if (node._h) N.setStyle(node._h, prop, null);
            return old;
        },
        getPropertyValue: function (prop) { return backing[prop] || ''; },
        get cssText() {
            var out = '';
            for (var k in backing) out += k + ':' + backing[k] + ';';
            return out;
        },
        set cssText(text) {
            for (var k in backing) delete backing[k];
            if (node._h) N.setStyleText(node._h, text == null ? '' : String(text));
        },
    };

    return new Proxy(api, {
        get: function (target, prop) {
            if (prop in target) return target[prop];
            if (typeof prop !== 'string') return undefined;
            return backing[prop] || '';
        },
        set: function (target, prop, value) {
            if (typeof prop !== 'string') return true;
            if (prop === 'cssText') { target.cssText = value; return true; }
            if (value == null || value === '') {
                delete backing[prop];
                if (node._h) N.setStyle(node._h, prop, null);
            } else {
                /* React writes numbers for unitless properties and strings
                 * for everything else; native parses both. */
                backing[prop] = value;
                if (node._h) N.setStyle(node._h, prop, String(value));
            }
            return true;
        },
        has: function (target, prop) { return prop in target || prop in backing; },
        ownKeys: function () { return Object.keys(backing); },
        getOwnPropertyDescriptor: function (target, prop) {
            if (prop in target) return Object.getOwnPropertyDescriptor(target, prop);
            if (prop in backing) return { value: backing[prop], enumerable: true, configurable: true };
            return undefined;
        },
    });
}

/* ------------------------------------------------------------------ */
/* Element                                                             */
/* ------------------------------------------------------------------ */

function Element(tagName, handle) {
    Node.call(this, handle, NODE_ELEMENT);
    this.tagName = tagName.toUpperCase();
    this.localName = tagName.toLowerCase();
    this.namespaceURI = 'http://www.w3.org/1999/xhtml';
    this._attrs = Object.create(null);
    this._style = null;
    this.__jsrvNode = handle;
}
Element.prototype = Object.create(Node.prototype);
Element.prototype.constructor = Element;

Object.defineProperty(Element.prototype, 'style', {
    get: function () {
        if (!this._style) this._style = makeStyle(this);
        return this._style;
    },
    set: function (value) {
        if (typeof value === 'string') this.style.cssText = value;
    },
});

Element.prototype.setAttribute = function (name, value) {
    var v = value == null ? '' : String(value);
    this._attrs[name] = v;
    if (name === 'style') { this.style.cssText = v; return; }
    if (this._h) N.setAttribute(this._h, name, v);
};

Element.prototype.getAttribute = function (name) {
    return name in this._attrs ? this._attrs[name] : null;
};

Element.prototype.hasAttribute = function (name) { return name in this._attrs; };

Element.prototype.removeAttribute = function (name) {
    delete this._attrs[name];
    if (this._h) N.removeAttribute(this._h, name);
};

/*
 * `value` is a live property, not a cached attribute.
 *
 * The IME edits the control natively, so a JS-side copy goes stale the
 * moment the user types. Reading through to native keeps one source of
 * truth, which is what lets `input.value = ''` genuinely clear the field.
 */
Object.defineProperty(Element.prototype, 'value', {
    configurable: true,
    get: function () {
        if (!this._h) return this._attrs['value'] || '';
        var v = N.getAttribute(this._h, 'value');
        return v == null ? '' : v;
    },
    set: function (v) { this.setAttribute('value', v == null ? '' : String(v)); },
});

Object.defineProperty(Element.prototype, 'checked', {
    configurable: true,
    get: function () { return this.hasAttribute('checked'); },
    set: function (v) {
        if (v) this.setAttribute('checked', '');
        else this.removeAttribute('checked');
        N.setPseudo(this._h, PSEUDO.checked, !!v);
    },
});

Element.prototype.setAttributeNS = function (ns, name, value) { this.setAttribute(name, value); };
Element.prototype.getAttributeNS = function (ns, name) { return this.getAttribute(name); };
Element.prototype.removeAttributeNS = function (ns, name) { this.removeAttribute(name); };

Object.defineProperties(Element.prototype, {
    className: {
        get: function () { return this._attrs['class'] || ''; },
        set: function (v) { this.setAttribute('class', v); },
    },
    id: {
        get: function () { return this._attrs['id'] || ''; },
        set: function (v) { this.setAttribute('id', v); },
    },
    children: {
        get: function () {
            return this._children.filter(function (c) { return c.nodeType === NODE_ELEMENT; });
        },
    },
    firstElementChild: { get: function () { return this.children[0] || null; } },
    lastElementChild: { get: function () { var c = this.children; return c[c.length - 1] || null; } },
    /* Layout results, in CSS pixels. Reading these is a native round trip
     * but not a layout flush: the values are from the last committed pass. */
    offsetWidth:  { get: function () { return N.getBounds(this._h)[2]; } },
    offsetHeight: { get: function () { return N.getBounds(this._h)[3]; } },
    clientWidth:  { get: function () { return N.getBounds(this._h)[2]; } },
    clientHeight: { get: function () { return N.getBounds(this._h)[3]; } },
    scrollWidth:  { get: function () { return N.getBounds(this._h)[4]; } },
    scrollHeight: { get: function () { return N.getBounds(this._h)[5]; } },
    scrollTop: {
        get: function () { return this._scrollTop || 0; },
        set: function (v) { this._scrollTop = v; N.scrollTo(this._h, this._scrollLeft || 0, v); },
    },
    scrollLeft: {
        get: function () { return this._scrollLeft || 0; },
        set: function (v) { this._scrollLeft = v; N.scrollTo(this._h, v, this._scrollTop || 0); },
    },
    classList: {
        get: function () {
            var el = this;
            function list() { var c = el.className; return c ? c.split(/\s+/).filter(Boolean) : []; }
            return {
                add: function () {
                    var l = list();
                    for (var i = 0; i < arguments.length; i++)
                        if (l.indexOf(arguments[i]) < 0) l.push(arguments[i]);
                    el.className = l.join(' ');
                },
                remove: function () {
                    var drop = Array.prototype.slice.call(arguments);
                    el.className = list().filter(function (c) { return drop.indexOf(c) < 0; }).join(' ');
                },
                toggle: function (name, force) {
                    var has = list().indexOf(name) >= 0;
                    var want = force === undefined ? !has : !!force;
                    if (want) this.add(name); else this.remove(name);
                    return want;
                },
                contains: function (name) { return list().indexOf(name) >= 0; },
                get length() { return list().length; },
                item: function (i) { return list()[i] || null; },
            };
        },
    },
});

Element.prototype.getBoundingClientRect = function () {
    var b = N.getBounds(this._h);
    return {
        x: b[0], y: b[1], left: b[0], top: b[1],
        width: b[2], height: b[3],
        right: b[0] + b[2], bottom: b[1] + b[3],
        toJSON: function () { return this; },
    };
};

Element.prototype.scrollTo = function (x, y) {
    if (typeof x === 'object' && x) { y = x.top; x = x.left; }
    this._scrollLeft = x || 0;
    this._scrollTop = y || 0;
    N.scrollTo(this._h, this._scrollLeft, this._scrollTop);
};

Element.prototype.scrollIntoView = function () {
    var b = N.getBounds(this._h);
    var p = this.parentNode;
    while (p && p.nodeType === NODE_ELEMENT) {
        var pb = N.getBounds(p._h);
        if (pb[5] > pb[3] + 0.5) { p.scrollTop = b[1] - pb[1]; return; }
        p = p.parentNode;
    }
};

Element.prototype.focus = function () {
    if (document.activeElement === this) return;
    if (document.activeElement) document.activeElement.blur();
    document._activeElement = this;
    N.setPseudo(this._h, PSEUDO.focus, true);
    dispatchLocal(this, new JsrvEvent('focus', { bubbles: false }));
};

Element.prototype.blur = function () {
    if (document.activeElement !== this) return;
    document._activeElement = null;
    N.setPseudo(this._h, PSEUDO.focus, false);
    dispatchLocal(this, new JsrvEvent('blur', { bubbles: false }));
};
