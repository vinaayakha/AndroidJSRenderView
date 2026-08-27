/* ------------------------------------------------------------------ */
/* HTML fragment parser                                                */
/* ------------------------------------------------------------------ */

/*
 * Builds the shell's <body> markup into real DOM nodes.
 *
 * This is not a browser parser and does not try to be: no error recovery
 * for mis-nested tags, no <table> foster parenting, no document.write. It
 * handles what an SPA shell actually contains — a mount point, maybe a
 * loading spinner, maybe some no-JS fallback markup — and that is where
 * `document.getElementById('root')` comes from. Without it a bundle mounts
 * into null and renders nothing.
 */

var VOID_TAGS = {
    area: 1, base: 1, br: 1, col: 1, embed: 1, hr: 1, img: 1, input: 1,
    link: 1, meta: 1, param: 1, source: 1, track: 1, wbr: 1,
};

/* Tags whose content is text, not markup. */
var RAW_TAGS = { script: 1, style: 1, textarea: 1, title: 1 };

/* Used only to decide whether inter-tag whitespace is meaningful. */
var INLINE_TAGS = {
    a: 1, abbr: 1, b: 1, bdi: 1, bdo: 1, br: 1, cite: 1, code: 1, data: 1,
    dfn: 1, em: 1, i: 1, kbd: 1, label: 1, mark: 1, q: 1, s: 1, samp: 1,
    small: 1, span: 1, strong: 1, sub: 1, sup: 1, time: 1, u: 1, var: 1,
    img: 1, input: 1, button: 1, select: 1, textarea: 1,
};

var ENTITIES = {
    amp: '&', lt: '<', gt: '>', quot: '"', apos: "'", nbsp: ' ',
    copy: '©', reg: '®', hellip: '…', mdash: '—',
    ndash: '–', lsquo: '‘', rsquo: '’',
    ldquo: '“', rdquo: '”',
};

function decodeEntities(text) {
    if (text.indexOf('&') < 0) return text;
    return text.replace(/&(#x?[0-9a-fA-F]+|[a-zA-Z]+);/g, function (whole, body) {
        if (body.charAt(0) === '#') {
            var code = body.charAt(1) === 'x' || body.charAt(1) === 'X'
                ? parseInt(body.slice(2), 16)
                : parseInt(body.slice(1), 10);
            if (!isFinite(code) || code < 0 || code > 0x10ffff) return whole;
            try { return String.fromCodePoint(code); } catch (e) { return whole; }
        }
        return ENTITIES[body] !== undefined ? ENTITIES[body] : whole;
    });
}

function parseAttributes(source) {
    var attrs = [];
    var re = /([^\s=\/>]+)(?:\s*=\s*(?:"([^"]*)"|'([^']*)'|([^\s"'>]*)))?/g;
    var m;
    while ((m = re.exec(source))) {
        var name = m[1];
        if (!name) continue;
        var value = m[2] !== undefined ? m[2]
                  : m[3] !== undefined ? m[3]
                  : m[4] !== undefined ? m[4]
                  : '';
        attrs.push([name, decodeEntities(value)]);
    }
    return attrs;
}

function parseFragment(html, container) {
    var stack = [container];
    var i = 0;
    var len = html.length;

    function top() { return stack[stack.length - 1]; }

    function appendText(text) {
        if (!text) return;
        var decoded = decodeEntities(text);
        if (!/\S/.test(decoded)) {
            /*
             * Whitespace between two inline elements is a real space — drop
             * it and adjacent links run together into one word. Whitespace
             * around block boxes is just source formatting.
             */
            var parent = top();
            var last = parent.lastChild;
            if (!last) return;
            var lastInline = last.nodeType === NODE_TEXT ||
                (last.nodeType === NODE_ELEMENT && INLINE_TAGS[last.localName]);
            if (!lastInline) return;
            top().appendChild(document.createTextNode(' '));
            return;
        }
        /* Collapse runs the way `white-space: normal` does. */
        top().appendChild(document.createTextNode(decoded.replace(/\s+/g, ' ')));
    }

    while (i < len) {
        var lt = html.indexOf('<', i);
        if (lt < 0) { appendText(html.slice(i)); break; }
        if (lt > i) appendText(html.slice(i, lt));

        if (html.substr(lt, 4) === '<!--') {
            var end = html.indexOf('-->', lt);
            i = end < 0 ? len : end + 3;
            continue;
        }
        if (html.charAt(lt + 1) === '!') {
            var gt0 = html.indexOf('>', lt);
            i = gt0 < 0 ? len : gt0 + 1;
            continue;
        }

        var closing = html.charAt(lt + 1) === '/';
        var nameStart = lt + (closing ? 2 : 1);
        var gt = html.indexOf('>', nameStart);
        if (gt < 0) { appendText(html.slice(lt)); break; }

        var inner = html.slice(nameStart, gt);
        var selfClosing = inner.charAt(inner.length - 1) === '/';
        if (selfClosing) inner = inner.slice(0, -1);

        var spaceAt = inner.search(/[\s]/);
        var tag = (spaceAt < 0 ? inner : inner.slice(0, spaceAt)).toLowerCase();
        var attrSource = spaceAt < 0 ? '' : inner.slice(spaceAt);
        i = gt + 1;

        if (!tag) continue;

        if (closing) {
            /* Unwind to the matching open tag; ignore strays rather than
             * closing something the author did not mean to close. */
            for (var k = stack.length - 1; k > 0; k--) {
                if (stack[k].localName === tag) { stack.length = k; break; }
            }
            continue;
        }

        if (RAW_TAGS[tag]) {
            /* Already handled by the loader; consume and drop the content. */
            var closeTag = '</' + tag;
            var closeAt = html.toLowerCase().indexOf(closeTag, i);
            i = closeAt < 0 ? len : html.indexOf('>', closeAt) + 1;
            continue;
        }

        var el = document.createElement(tag);
        var attrs = parseAttributes(attrSource);
        for (var a = 0; a < attrs.length; a++) el.setAttribute(attrs[a][0], attrs[a][1]);
        top().appendChild(el);

        if (!selfClosing && !VOID_TAGS[tag]) stack.push(el);
    }
}

N.parseBodyHtml = function () {
    var markup = N.bodyHtml();
    if (!markup) return;
    parseFragment(markup, document.body);
    N.invalidate();
};

/* innerHTML can now do the real thing rather than refusing markup. */
Object.defineProperty(Element.prototype, 'innerHTML', {
    configurable: true,
    get: function () { return this.textContent; },
    set: function (value) {
        while (this._children.length) {
            var c = this._children[0];
            this.removeChild(c);
            c._dispose();
        }
        var s = value == null ? '' : String(value);
        if (!s) return;
        if (s.indexOf('<') < 0) {
            this.appendChild(document.createTextNode(decodeEntities(s)));
            return;
        }
        parseFragment(s, this);
    },
});

Element.prototype.insertAdjacentHTML = function (position, html) {
    var frag = document.createDocumentFragment();
    parseFragment(String(html), frag);
    var kids = frag._children.slice();
    for (var i = 0; i < kids.length; i++) {
        if (position === 'beforeend') this.appendChild(kids[i]);
        else if (position === 'afterbegin') this.insertBefore(kids[i], this.firstChild);
        else if (position === 'beforebegin') this.parentNode.insertBefore(kids[i], this);
        else if (position === 'afterend') this.parentNode.insertBefore(kids[i], this.nextSibling);
    }
};
