# Vendored third-party sources

| Library    | Version | Upstream                              | License |
|------------|---------|---------------------------------------|---------|
| quickjs-ng | v0.16.2 | https://github.com/quickjs-ng/quickjs | MIT     |
| yoga       | v3.2.1  | https://github.com/facebook/yoga      | MIT     |

Both are vendored as plain source trees and compiled by
`jsrv/src/main/cpp/CMakeLists.txt`. Nothing is patched: to upgrade, re-clone
at the new tag, re-run the trim below, and rebuild.

Each tree is trimmed to what the build actually compiles. The upstream
repos carry their own websites, test corpora, language bindings and a
prebuilt `soloader-0.5.1.aar` — none of which we use, and a prebuilt binary
we neither link nor audited has no business in an SDK's dependency tree.

- **quickjs-ng** compiles from exactly four translation units:
  `dtoa.c libregexp.c libunicode.c quickjs.c`. Every top-level header stays,
  because `quickjs.c` includes most of them.
- **yoga** compiles from `yoga/**/*.cpp`. Everything outside `yoga/yoga/`
  was removed.
