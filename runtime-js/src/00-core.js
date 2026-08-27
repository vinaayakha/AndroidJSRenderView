/*
 * jsrv runtime layer: a DOM implemented in JavaScript over native node
 * handles.
 *
 * Why here and not in C: react-dom alone touches something like two hundred
 * DOM surfaces, and the long tail of them is conformance grind, not
 * performance. None of it is hot — a reconciler touches the DOM during
 * reconcile and never during a frame. Layout, text and paint, which ARE
 * hot, all live in C. This file is the cold half.
 *
 * Every node here is a thin object around a `_h` integer handle owned by
 * native. Handles are never pointers, so a stale one fails a generation
 * check instead of corrupting memory.
 */

var N = globalThis.__jsrv;

/* handle -> Node, so native events can find their JS object */
var registry = new Map();

var NODE_ELEMENT = 1;
var NODE_TEXT = 3;
var NODE_COMMENT = 8;
var NODE_DOCUMENT = 9;
var NODE_FRAGMENT = 11;

/* :hover/:active/... bits, mirroring PSEUDO_* in css_parser.h */
var PSEUDO = { hover: 1, active: 2, focus: 4, disabled: 8, checked: 16 };
