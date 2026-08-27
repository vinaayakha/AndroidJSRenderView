/* ------------------------------------------------------------------ */
/* Text and comment nodes                                              */
/* ------------------------------------------------------------------ */

function TextNode(text) {
    Node.call(this, N.createText(text == null ? '' : String(text)), NODE_TEXT);
    this._data = text == null ? '' : String(text);
}
TextNode.prototype = Object.create(Node.prototype);
TextNode.prototype.constructor = TextNode;

Object.defineProperty(TextNode.prototype, 'data', {
    get: function () { return this._data; },
    set: function (value) {
        var v = value == null ? '' : String(value);
        if (v === this._data) return;       /* React sets the same text a lot */
        this._data = v;
        if (this._h) N.setText(this._h, v);
    },
});
Object.defineProperty(TextNode.prototype, 'nodeValue', {
    get: function () { return this._data; },
    set: function (v) { this.data = v; },
});
Object.defineProperty(TextNode.prototype, 'length', {
    get: function () { return this._data.length; },
});

/* Comments hold no handle: they never render, so native never sees them. */
function CommentNode(text) {
    Node.call(this, 0, NODE_COMMENT);
    this.data = text == null ? '' : String(text);
}
CommentNode.prototype = Object.create(Node.prototype);
CommentNode.prototype.constructor = CommentNode;

function DocumentFragment() {
    Node.call(this, 0, NODE_FRAGMENT);
}
DocumentFragment.prototype = Object.create(Node.prototype);
DocumentFragment.prototype.constructor = DocumentFragment;

/* ------------------------------------------------------------------ */
/* Selector matching                                                   */
/* ------------------------------------------------------------------ */

/*
 * A small matcher for querySelector. Compound selectors with descendant
 * combinators cover what application code actually queries for; anything
 * more exotic returns null rather than a wrong element.
 */
function matchesCompound(el, sel) {
    if (el.nodeType !== NODE_ELEMENT) return false;
    var re = /([#.]?)([A-Za-z0-9_-]+)|(\*)/g;
    var m;
    while ((m = re.exec(sel))) {
        if (m[3]) continue;
        if (m[1] === '#') { if (el.id !== m[2]) return false; }
        else if (m[1] === '.') { if (!el.classList.contains(m[2])) return false; }
        else if (el.localName !== m[2].toLowerCase()) return false;
    }
    return true;
}

function matchesSelector(el, selector) {
    var parts = selector.trim().split(/\s+/);
    if (!matchesCompound(el, parts[parts.length - 1])) return false;
    var node = el.parentNode;
    for (var i = parts.length - 2; i >= 0; i--) {
        var found = false;
        while (node && node.nodeType === NODE_ELEMENT) {
            if (matchesCompound(node, parts[i])) { found = true; node = node.parentNode; break; }
            node = node.parentNode;
        }
        if (!found) return false;
    }
    return true;
}

function walk(root, visit) {
    for (var i = 0; i < root._children.length; i++) {
        var c = root._children[i];
        if (c.nodeType === NODE_ELEMENT) {
            if (visit(c) === false) return false;
            if (walk(c, visit) === false) return false;
        }
    }
    return true;
}

function querySelector(root, selector) {
    var found = null;
    var alternatives = selector.split(',');
    walk(root, function (el) {
        for (var i = 0; i < alternatives.length; i++) {
            if (matchesSelector(el, alternatives[i])) { found = el; return false; }
        }
        return true;
    });
    return found;
}

function querySelectorAll(root, selector) {
    var out = [];
    var alternatives = selector.split(',');
    walk(root, function (el) {
        for (var i = 0; i < alternatives.length; i++) {
            if (matchesSelector(el, alternatives[i])) { out.push(el); return true; }
        }
        return true;
    });
    return out;
}

Element.prototype.querySelector = function (s) { return querySelector(this, s); };
Element.prototype.querySelectorAll = function (s) { return querySelectorAll(this, s); };
Element.prototype.matches = function (s) { return matchesSelector(this, s); };
Element.prototype.closest = function (s) {
    var n = this;
    while (n && n.nodeType === NODE_ELEMENT) {
        if (matchesSelector(n, s)) return n;
        n = n.parentNode;
    }
    return null;
};
Element.prototype.getElementsByClassName = function (name) {
    return querySelectorAll(this, '.' + name);
};
Element.prototype.getElementsByTagName = function (name) {
    return querySelectorAll(this, name);
};

/* ------------------------------------------------------------------ */
/* Document                                                            */
/* ------------------------------------------------------------------ */

function JsrvDocument() {
    Node.call(this, 0, NODE_DOCUMENT);
    this._activeElement = null;
    this._sheets = [];
}
JsrvDocument.prototype = Object.create(Node.prototype);
JsrvDocument.prototype.constructor = JsrvDocument;

JsrvDocument.prototype.createElement = function (tag) {
    var name = String(tag);
    return new Element(name, N.createElement(name.toLowerCase()));
};
JsrvDocument.prototype.createElementNS = function (ns, tag) {
    return this.createElement(tag);
};
JsrvDocument.prototype.createTextNode = function (text) { return new TextNode(text); };
JsrvDocument.prototype.createComment = function (text) { return new CommentNode(text); };
JsrvDocument.prototype.createDocumentFragment = function () { return new DocumentFragment(); };

JsrvDocument.prototype.getElementById = function (id) {
    return querySelector(this, '#' + id);
};
JsrvDocument.prototype.querySelector = function (s) { return querySelector(this, s); };
JsrvDocument.prototype.querySelectorAll = function (s) { return querySelectorAll(this, s); };
JsrvDocument.prototype.getElementsByTagName = function (n) { return querySelectorAll(this, n); };
JsrvDocument.prototype.getElementsByClassName = function (n) { return querySelectorAll(this, '.' + n); };
JsrvDocument.prototype.elementFromPoint = function (x, y) {
    return registry.get(N.elementFromPoint(x, y)) || null;
};

Object.defineProperty(JsrvDocument.prototype, 'activeElement', {
    get: function () { return this._activeElement; },
});
Object.defineProperty(JsrvDocument.prototype, 'defaultView', {
    get: function () { return globalThis.window; },
});

/** Inject a stylesheet at runtime, the CSS-in-JS path. */
JsrvDocument.prototype.addStyleSheet = function (css) {
    return N.addStylesheet(String(css));
};

var document = new JsrvDocument();

/*
 * documentElement/body/head. Native already created a body node when the
 * view was constructed; adopting it keeps a single root rather than
 * building a parallel one that never gets painted.
 */
var viewport = N.viewport();

var html = new Element('html', N.createElement('html'));
var head = new Element('head', N.createElement('head'));
var body = new Element('body', N.createElement('body'));

document.appendChild(html);
html.appendChild(head);
html.appendChild(body);
N.setRoot(html._h);
html.style.width = '100%';
html.style.height = '100%';

document.documentElement = html;
document.head = head;
document.body = body;
