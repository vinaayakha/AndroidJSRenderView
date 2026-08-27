cmake_minimum_required(VERSION 3.22.1)
project(jsrv C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

set(TP "${CMAKE_CURRENT_SOURCE_DIR}/../../../../third_party")

# ---------------------------------------------------------------- flags
# Optimisation is set per target: the interpreter loop wants -O3, the glue
# and layout code are fine at -O2 and we would rather have the size back.
set(JSRV_WARN -Wall -Wextra -Wno-unused-parameter)

# ---------------------------------------------------------------- quickjs
add_library(quickjs STATIC
    ${TP}/quickjs-ng/dtoa.c
    ${TP}/quickjs-ng/libregexp.c
    ${TP}/quickjs-ng/libunicode.c
    ${TP}/quickjs-ng/quickjs.c
)
target_include_directories(quickjs PUBLIC ${TP}/quickjs-ng)
target_compile_definitions(quickjs PRIVATE
    _GNU_SOURCE
    # Keep the stack check; Android threads have modest stacks.
    $<$<CONFIG:Release>:NDEBUG>
)
target_compile_options(quickjs PRIVATE
    -funsigned-char
    -fwrapv
    -Wno-implicit-fallthrough
    -Wno-sign-compare
    -Wno-unused-but-set-variable
    -Wno-unused-parameter
    -Wno-unused-variable
    -Wno-array-bounds
    -Wno-format-truncation
    $<$<CONFIG:Release>:-O3>
)

# ---------------------------------------------------------------- yoga
file(GLOB_RECURSE YOGA_SRC CONFIGURE_DEPENDS ${TP}/yoga/yoga/*.cpp)
add_library(yoga STATIC ${YOGA_SRC})
target_include_directories(yoga PUBLIC ${TP}/yoga)
target_compile_options(yoga PRIVATE
    -fno-omit-frame-pointer
    -fexceptions
    -Wno-unused-parameter
    $<$<CONFIG:Release>:-O2>
)

# ---------------------------------------------------------------- jsrv
add_library(jsrv SHARED
    core/runtime.c
    core/view.c
    core/node.c
    core/arena.c
    core/strpool.c
    core/displaylist.c
    core/eventloop.c
    core/hittest.c
    style/css_lexer.c
    style/css_parser.c
    style/style_apply.c
    style/style_resolve.c
    style/color.c
    layout/layout.cpp
    layout/text_layout.c
    paint/paint.c
    net/loader.c
    net/loader_run.c
    engine/quickjs/qjs_engine.c
    engine/quickjs/qjs_bindings.c
    engine/quickjs/qjs_dom.c
    platform/android/jni_bridge.c
    platform/android/android_host.c
)

target_include_directories(jsrv
    PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR}/include
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}
)
target_compile_options(jsrv PRIVATE ${JSRV_WARN}
    -fvisibility=hidden
    $<$<CONFIG:Release>:-O2 -ffunction-sections -fdata-sections>
)
target_link_options(jsrv PRIVATE
    $<$<CONFIG:Release>:-Wl,--gc-sections -Wl,--exclude-libs,ALL>
    -Wl,-z,max-page-size=16384
)

find_library(log-lib log)
find_library(android-lib android)
find_library(jnigraphics-lib jnigraphics)

target_link_libraries(jsrv PRIVATE
    quickjs
    yoga
    ${log-lib}
    ${android-lib}
    ${jnigraphics-lib}
)
