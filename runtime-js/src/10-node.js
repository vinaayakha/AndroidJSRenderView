/* ------------------------------------------------------------------ */
/* Node                                                                */
/* ------------------------------------------------------------------ */

function Node(handle, nodeType) {
    this._h = handle;
    this.nodeType = nodeType;
    this.parentNode = null;
    this._children = [];
    this._listeners = null;
    if (handle) registry.set(handle, this);
}

Object.defineProperties(Node.prototype, {
    childNodes:      { get: function () { return this._children; } },
    firstChild:      { get: function () { return this._children[0] || null; } },
    lastChild:       { get: function () { return this._children[this._children.length - 1] || null; } },
    parentElement:   { get: function () {
        return this.parentNode && this.parentNode.nodeType === NODE_ELEMENT ? this.parentNode : null;
    } },
    nextSibling: { get: function () {
        var p = this.parentNode;
        if (!p) return null;
        var i = p._children.indexOf(this);
        return i >= 0 ? (p._children[i + 1] || null) : null;
    } },
    previousSibling: { get: function () {
        var p = this.parentNode;
        if (!p) return null;
        var i = p._children.indexOf(this);
        return i > 0 ? p._children[i - 1] : null;
    } },
    ownerDocument: { get: function () { return document; } },
    isConnected: { get: function () {
        var n = this;
        while (n) { if (n === document.documentElement || n === document) return true; n = n.parentNode; }
        return false;
    } },
});

Node.prototype.appendChild = function (child) {
    if (!child) return child;
    /* A fragment inserts its children and stays empty, per spec. */
    if (child.nodeType === NODE_FRAGMENT) {
        var kids = child._children.slice();
        for (var i = 0; i < kids.length; i++) this.appendChild(kids[i]);
        child._children.length = 0;
        return child;
    }
    if (child.parentNode) child.parentNode.removeChild(child);

    this._children.push(child);
    child.parentNode = this;
    if (this._h && child._h) N.appendChild(this._h, child._h);
    return child;
};

Node.prototype.insertBefore = function (child, ref) {
    if (!ref) return this.appendChild(child);
    if (!child) return child;
    if (child.nodeType === NODE_FRAGMENT) {
        var kids = child._children.slice();
        for (var i = 0; i < kids.length; i++) this.insertBefore(kids[i], ref);
        child._children.length = 0;
        return child;
    }
    if (child.parentNode) child.parentNode.removeChild(child);

    var index = this._children.indexOf(ref);
    if (index < 0) return this.appendChild(child);
    this._children.splice(index, 0, child);
    child.parentNode = this;
    if (this._h && child._h) N.insertBefore(this._h, child._h, ref._h);
    return child;
};

Node.prototype.removeChild = function (child) {
    var index = this._children.indexOf(child);
    if (index < 0) return child;
    this._children.splice(index, 1);
    child.parentNode = null;
    if (this._h && child._h) N.removeChild(this._h, child._h);
    return child;
};

Node.prototype.replaceChild = function (newChild, oldChild) {
    this.insertBefore(newChild, oldChild);
    this.removeChild(oldChild);
    return oldChild;
};

Node.prototype.remove = function () {
    if (this.parentNode) this.parentNode.removeChild(this);
};

Node.prototype.contains = function (other) {
    while (other) { if (other === this) return true; other = other.parentNode; }
    return false;
};

Node.prototype.cloneNode = function (deep) {
    var copy;
    if (this.nodeType === NODE_TEXT) copy = document.createTextNode(this.data);
    else copy = document.createElement(this.tagName || 'div');

    if (this.nodeType === NODE_ELEMENT && this._attrs) {
        for (var k in this._attrs) copy.setAttribute(k, this._attrs[k]);
    }
    if (deep) {
        for (var i = 0; i < this._children.length; i++)
            copy.appendChild(this._children[i].cloneNode(true));
    }
    return copy;
};

/* Node is destroyed natively only when it is unreachable from JS too, so
 * this is explicit rather than finalizer-driven. */
Node.prototype._dispose = function () {
    for (var i = 0; i < this._children.length; i++) this._children[i]._dispose();
    if (this._h) { registry.delete(this._h); N.destroyNode(this._h); this._h = 0; }
};

Object.defineProperty(Node.prototype, 'textContent', {
    get: function () {
        if (this.nodeType === NODE_TEXT) return this.data;
        var out = '';
        for (var i = 0; i < this._children.length; i++) out += this._children[i].textContent;
        return out;
    },
    set: function (value) {
        if (this.nodeType === NODE_TEXT) { this.data = value; return; }
        while (this._children.length) {
            var c = this._children[0];
            this.removeChild(c);
            c._dispose();
        }
        if (value !== '' && value != null) this.appendChild(document.createTextNode(String(value)));
    },
});
