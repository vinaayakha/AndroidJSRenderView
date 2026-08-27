# AndroidJSRenderView

A native Android `View` that runs a JavaScript SPA and paints it with
Android's own Skia. No WebView.

```kotlin
val view = JsRenderView(context)
view.registerModule(CameraModule())        // JS -> Android APIs
view.open = "/settings"                    // deep-link a route
view.load("https://myDomain.tld/index.html")
```

```xml
<dev.jsrv.JsRenderView
    android:layout_width="match_parent"
    android:layout_height="match_parent"
    app:src="https://myDomain.tld/index.html"
    app:open="/settings" />
```

## How it fits together

```
 JsRenderView (Kotlin, open class)
   │  onMeasure ── asks the real layout engine for a content size
   │  onDraw ───── one JNI call, replays a display list into Canvas
   │  onTouch ──── forwards pointers, gets back "consumed?"
   ▼
 libjsrv.so  (C11 + a little C++, ~1.5 MB stripped per ABI)
   ├── engine seam  jsrv_engine vtable ──► quickjs-ng   (hermes/v8 drop in here)
   ├── loader       index.html ─► stylesheets + entry module ─► import graph
   ├── DOM          native node tree, 32-bit generation-checked handles
   ├── style        CSS lexer ─► parser ─► bucketed cascade
   ├── layout       Yoga flexbox + inline text runs
   ├── paint        tree walk ─► flat u32 opcode stream
   └── platform     JNI bridge + host callbacks
        ▲
        │ resolve_font / measure_text / break_text
        └── Android's text stack does shaping, fallback, emoji, bidi
```

Two decisions drive everything else:

**The display list.** Paint emits a flat `u32` opcode stream plus a byte pool
for text. Kotlin wraps both in direct `ByteBuffer`s that alias native memory
and replays them into a hardware-accelerated `Canvas`. One JNI call per
frame, zero copies, and Android's Skia does the rasterisation.

**The DOM lives in JavaScript.** `react-dom` touches on the order of two
hundred DOM surfaces, and the long tail of that is conformance grind, not
performance — a reconciler touches the DOM during reconcile and never during
a frame. So the cold half (Node, Element, events, `window`, `history`) is
~48 KB of JS in `runtime-js/`, sitting on a small integer-handle API. The hot
half — layout, text, paint, hit testing — is all C.

## What runs

| | |
|---|---|
| Engine | quickjs-ng 0.16.2, behind a vtable so Hermes/V8 can replace it |
| Layout | Yoga 3.2.1 flexbox; `display:block` models as a column flex |
| CSS | lexer, parser, cascade with specificity, `@media`, bucketed rule matching |
| Text | runs, greedy line breaking, `text-align`, measured by Android |
| Paint | rects, rounded rects, borders, linear gradients, shadows, opacity layers, transforms, clipping |
| Input | pointer events, tap-vs-scroll slop, `:active`, native scroll with fling velocity |
| Routing | `open=` → `location` + `history` + `popstate` |
| Bridge | typed async modules; no reflection, so the surface is exactly what the host registered |

## Building

```bash
./gradlew :demo:assembleDebug
```

Needs NDK 28.2.13676358, CMake 3.22.1, JDK 17, and `node` for the JS runtime
step (set `JSRV_NODE` if it is not on `PATH`).

Host-side tests for the parsers, which is where the subtle bugs live:

```bash
clang -I jsrv/src/main/cpp -I jsrv/src/main/cpp/include -std=c11 \
  -fsanitize=address,undefined -o /tmp/csstest tools/css_test.c \
  jsrv/src/main/cpp/style/{css_lexer,css_parser,style_apply,color}.c \
  jsrv/src/main/cpp/core/{arena,strpool}.c && /tmp/csstest
```

## Against WebView

The goal is WebView's useful surface without its cost, embeddable anywhere a
`View` goes, with gated access to Android APIs.

| | WebView | jsrv |
|---|---|---|
| Binary cost | ~100 MB system component, separate process, own renderer | **1.5 MB** stripped per ABI, in-process |
| Embedding | A `View`, but heavyweight; nesting in scrollers is a known pain | `ViewGroup` subclass; `onMeasure` asks the real layout engine, so `wrap_content` works |
| JS ↔ native | `@JavascriptInterface` — reflection, any loaded page reaches it | Typed modules, permission-gated, origin-scoped, no reflection |
| HTML/CSS/DOM | Full Chromium | Subset — see below |
| Text | Chromium's stack | Android's own: shaping, fallback, emoji, bidi for free |
| Images | Everything | Whatever `BitmapFactory` decodes |
| Storage | Real origin-scoped storage | `localStorage` → `SharedPreferences`, scoped per origin |
| Keyboard | Full IME | Real `InputConnection`: composing text, autocorrect, caret, input types |
| Canvas 2D / WebGL / WebGPU | Yes | **No** — see below |
| Workers, IndexedDB, service workers | Yes | No |

### Where GPU content stands

WebGPU is not on the near roadmap and pretending otherwise would be
dishonest: an implementation means Dawn or wgpu-native, and either adds
roughly 8–10 MB per ABI — the exact bloat this project exists to avoid.
The ladder, cheapest first:

1. **Available today.** `<native-view type="gl">` hosts a real
   `SurfaceView`/`GLSurfaceView`. JS lays it out; the host owns what is
   drawn in it. Costs nothing and covers maps, video and custom GPU views.
2. **Tractable.** A WebGL2 subset over GLES3. GLSL ES passes straight
   through, so there is no shader translation to write — a few thousand
   lines of C, no new dependency.
3. **Expensive.** WebGPU via wgpu-native, as an opt-in artifact so apps
   that do not need it do not pay for it.

Canvas 2D is a better near-term fit than either: the display list already
speaks in the primitives it needs.

## Known limits

These are deliberate or unfinished, not accidental:

- **`react-dom` is not verified.** The mini-DOM was built for it and Preact,
  Vue 3 and Solid, but only hand-written DOM code and a live server-rendered
  page have actually been run through it. Root event delegation, the
  property-vs-attribute tables and input value interception are the parts
  most likely to need work. `preact/compat` is the low-risk path.
- **No CSS grid, floats, or a true inline formatting context.** Inline-level
  siblings flow in a wrapping row, which puts them beside each other and
  wraps them, but there is no baseline alignment across differing font
  sizes and no per-line boxes. Mixed inline-and-block children still stack.
  This is the single largest remaining rendering gap.
- **No tables.** Modelled as nested flex, which keeps rows on rows and
  cells beside each other and gets column widths wrong.
- **Bare import specifiers do not resolve.** There is no package map, so the
  bundle must already be bundled. The loader warns rather than failing late.
- **Computed dynamic imports are unreachable.** The loader pre-fetches the
  graph by scanning for literal specifiers, because module resolution inside
  the engine is synchronous and must not block on I/O. `import(someVar)`
  cannot be seen.
- **No true block formatting.** `display:block` is modelled as a column
  flex, which is close but not identical: margins do not collapse, and
  children of a synthesized container need flex-shrink forced off so they
  overflow rather than squash.
- **Single-threaded.** JS, layout and paint all run on the UI thread. That
  makes `onMeasure` honest and removes a class of commit races; moving frame
  production off-thread is a change to `JsRenderView` and nothing below it.
- **RecyclerView integration is not built.** The `View` lifecycle contract is
  (detach pauses the frame loop, state save/restore round-trips through JS),
  but the virtualised `<recycler>` element and engine-context pooling are not.
