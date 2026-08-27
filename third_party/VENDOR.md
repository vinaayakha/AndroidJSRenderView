# Vendored third-party sources

| Library     | Version  | Upstream                                  | License      |
|-------------|----------|-------------------------------------------|--------------|
| quickjs-ng  | v0.16.2  | https://github.com/quickjs-ng/quickjs     | MIT          |
| yoga        | v3.2.1   | https://github.com/facebook/yoga          | MIT          |

Both are vendored as plain source trees (`.git` removed) and compiled by
`jsrv/src/main/cpp/CMakeLists.txt`. Nothing here is patched; to upgrade,
re-clone at the new tag and re-run the build.

quickjs-ng compiles from exactly four translation units:
`dtoa.c libregexp.c libunicode.c quickjs.c`.
