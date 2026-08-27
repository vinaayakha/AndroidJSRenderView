/* Host-side regression tests for the CSS lexer, parser and cascade. */
#include <stdio.h>
#include <string.h>

#include "style/css_lexer.h"
#include "style/css_parser.h"
#include "style/color.h"
#include "style/style_resolve.h"

static int fails = 0;

#define CHECK(cond, fmt, ...)                                        \
    do { if (!(cond)) { printf("  FAIL " fmt "\n", ##__VA_ARGS__); fails++; } } while (0)

static void test_lexer_dot(void) {
    /* The bug this exists for: a bare '.' opening the number branch made
     * `.card` lex as the dimension `0card`, silently killing every class
     * selector in the sheet. */
    css_lexer lx;
    css_token t;
    const char* src = ".card";
    css_lexer_init(&lx, src, strlen(src));

    css_lexer_next(&lx, &t);
    CHECK(t.type == CSS_TOK_DELIM && t.delim == '.',
          "'.card' first token: expected DELIM '.', got type=%d", t.type);
    css_lexer_next(&lx, &t);
    CHECK(t.type == CSS_TOK_IDENT && t.len == 4 && !memcmp(t.ptr, "card", 4),
          "'.card' second token: expected IDENT 'card', got type=%d", t.type);

    /* Real decimals must still lex as numbers. */
    const char* nums = ".5em -.25 1.5 -3px +.5";
    css_lexer_init(&lx, nums, strlen(nums));
    css_lexer_next_skip_ws(&lx, &t);
    CHECK(t.type == CSS_TOK_DIMENSION && t.num == 0.5, "'.5em' -> DIMENSION 0.5, got %d/%g", t.type, t.num);
    css_lexer_next_skip_ws(&lx, &t);
    CHECK(t.type == CSS_TOK_NUMBER && t.num == -0.25, "'-.25' -> NUMBER -0.25, got %d/%g", t.type, t.num);
    css_lexer_next_skip_ws(&lx, &t);
    CHECK(t.type == CSS_TOK_NUMBER && t.num == 1.5, "'1.5' -> NUMBER 1.5, got %d/%g", t.type, t.num);
    css_lexer_next_skip_ws(&lx, &t);
    CHECK(t.type == CSS_TOK_DIMENSION && t.num == -3, "'-3px' -> DIMENSION -3, got %d/%g", t.type, t.num);
    css_lexer_next_skip_ws(&lx, &t);
    CHECK(t.type == CSS_TOK_NUMBER && t.num == 0.5, "'+.5' -> NUMBER 0.5, got %d/%g", t.type, t.num);
}

static void test_stylesheet(void) {
    atom_table* atoms = atom_table_new();
    const char* css =
        "body { background: #0f1420; color: #e6edf3; padding: 20px; }\n"
        ".card { background: linear-gradient(160deg, #1c2333, #141a28);\n"
        "        border: 1px solid #2a3348; border-radius: 14px; padding: 18px; }\n"
        ".btn { background: #2563eb; border-radius: 10px; padding: 12px 18px; }\n"
        ".btn.ghost { background: #232c40; }\n"
        ".row { flex-direction: row; gap: 10px; }\n"
        "#main .item:hover { color: red; }\n"
        "@media (max-width: 400px) { .card { padding: 8px; } }\n";

    css_stylesheet* sheet = css_stylesheet_parse(css, strlen(css), atoms);
    CHECK(sheet != NULL, "stylesheet parsed");
    if (!sheet) return;

    CHECK(sheet->rule_count == 7, "expected 7 rules, got %u", sheet->rule_count);

    /* Every class rule must land in a class bucket, or matching never sees it. */
    unsigned class_bucketed = 0;
    for (unsigned b = 0; b < sheet->bucket_cap; b++) class_bucketed += sheet->by_class[b].count;
    CHECK(class_bucketed >= 5, "class rules bucketed: expected >=5, got %u", class_bucketed);

    unsigned tag_bucketed = 0;
    for (unsigned b = 0; b < sheet->bucket_cap; b++) tag_bucketed += sheet->by_tag[b].count;
    CHECK(tag_bucketed >= 1, "tag rules bucketed: expected >=1, got %u", tag_bucketed);

    /* .card: gradient + 4 border widths + 4 border colours + 4 radii + 4 padding */
    const css_rule* card = &sheet->rules[1];
    CHECK(card->block.count >= 16, ".card decl count: expected >=16, got %u", card->block.count);
    CHECK(css_decl_block_find(&card->block, CSS_PROP_BACKGROUND_IMAGE) != NULL,
          ".card should carry a gradient");
    const css_decl* pad = css_decl_block_find(&card->block, CSS_PROP_PADDING_TOP);
    CHECK(pad && pad->v.len.value == 18.f, ".card padding-top should be 18px");
    const css_decl* rad = css_decl_block_find(&card->block, CSS_PROP_BORDER_TL_RADIUS);
    CHECK(rad && rad->v.len.value == 14.f, ".card radius should be 14px");

    /* .btn background is a plain colour through the `background` shorthand. */
    const css_decl* bg = css_decl_block_find(&sheet->rules[2].block, CSS_PROP_BACKGROUND_COLOR);
    CHECK(bg && bg->v.color == 0xFF2563EBu, ".btn background-color should be #2563eb, got %08x",
          bg ? bg->v.color : 0);

    /* Specificity ordering: .btn.ghost (two classes) must outrank .btn. */
    CHECK(sheet->rules[3].selectors[0].specificity > sheet->rules[2].selectors[0].specificity,
          ".btn.ghost must be more specific than .btn");

    /* padding: 12px 18px -> vertical 12, horizontal 18 */
    const css_decl* pl = css_decl_block_find(&sheet->rules[2].block, CSS_PROP_PADDING_LEFT);
    const css_decl* pt = css_decl_block_find(&sheet->rules[2].block, CSS_PROP_PADDING_TOP);
    CHECK(pl && pl->v.len.value == 18.f, "padding shorthand: left should be 18");
    CHECK(pt && pt->v.len.value == 12.f, "padding shorthand: top should be 12");

    CHECK(sheet->media_count == 1, "expected 1 media query, got %u", sheet->media_count);

    css_stylesheet_free(sheet);
    atom_table_free(atoms);
}

static void test_values(void) {
    atom_table* atoms = atom_table_new();
    arena a;
    arena_init(&a, 4096);
    css_decl out[8];

    uint32_t n = css_parse_value(CSS_PROP_FLEX, "1", 1, out, 8, &a, atoms);
    CHECK(n == 3, "`flex: 1` should expand to 3 decls, got %u", n);
    CHECK(out[2].prop == CSS_PROP_FLEX_BASIS && out[2].v.len.value == 0.f,
          "`flex: 1` basis must be 0, not auto");

    n = css_parse_value(CSS_PROP_MARGIN, "0 auto", 6, out, 8, &a, atoms);
    CHECK(n == 4, "`margin: 0 auto` -> 4 decls, got %u", n);
    CHECK(out[1].v.len.unit == CSS_UNIT_AUTO, "margin-right should be auto");

    n = css_parse_value(CSS_PROP_LINE_HEIGHT, "1.5", 3, out, 8, &a, atoms);
    CHECK(n == 1 && out[0].v.len.unit == CSS_UNIT_UNDEFINED && out[0].v.len.value == 1.5f,
          "unitless line-height is a multiple, not px");

    n = css_parse_value(CSS_PROP_BACKGROUND_COLOR, "rgba(255, 0, 0, 0.5)", 20, out, 8, &a, atoms);
    CHECK(n == 1 && (out[0].v.color >> 24) == 128, "rgba alpha 0.5 -> 128, got %u",
          n ? (out[0].v.color >> 24) : 0);

    CHECK(css_parse_color("#fff", 4) == 0xFFFFFFFFu, "#fff");
    CHECK(css_parse_color("rebeccapurple", 13) == 0xFF663399u, "named colour");
    CHECK(css_parse_color("hsl(0, 100%, 50%)", 17) == 0xFFFF0000u, "hsl red");
    CHECK(css_parse_color("nonsense", 8) == JSRV_COLOR_INVALID, "invalid colour rejected");

    arena_free(&a);
    atom_table_free(atoms);
}

static void test_attr_selectors(void) {
    atom_table* atoms = atom_table_new();
    const char* css =
        "input[type=submit]{background:#efefef}"
        "a[href^=\"https\"]{color:green}"
        "[disabled]{opacity:0.5}"
        "img[src$='.png']{border-width:0}";
    css_stylesheet* sheet = css_stylesheet_parse(css, strlen(css), atoms);
    CHECK(sheet && sheet->rule_count == 4, "4 attribute rules, got %u",
          sheet ? sheet->rule_count : 0);
    if (!sheet) return;

    const css_compound* c0 = &sheet->rules[0].selectors[0].compounds[0];
    CHECK(c0->attr_count == 1 && c0->attrs[0].op == ATTR_EQUALS,
          "[type=submit] should be one EQUALS condition, got count=%u op=%u",
          c0->attr_count, c0->attrs[0].op);
    CHECK(!(c0->pseudo_mask & 0x8000u), "[type=submit] must stay matchable");

    const css_compound* c1 = &sheet->rules[1].selectors[0].compounds[0];
    CHECK(c1->attrs[0].op == ATTR_PREFIX, "^= should be ATTR_PREFIX, got %u",
          c1->attrs[0].op);

    const css_compound* c2 = &sheet->rules[2].selectors[0].compounds[0];
    CHECK(c2->attrs[0].op == ATTR_EXISTS, "[disabled] should be ATTR_EXISTS, got %u",
          c2->attrs[0].op);

    const css_compound* c3 = &sheet->rules[3].selectors[0].compounds[0];
    CHECK(c3->attrs[0].op == ATTR_SUFFIX, "$= should be ATTR_SUFFIX, got %u",
          c3->attrs[0].op);

    css_stylesheet_free(sheet);
    atom_table_free(atoms);
}

/*
 * Navigation teardown regression.
 *
 * clear_sheets freed each entry's media_active but left the pointer in the
 * slot; add_sheet only assigns media_active when the sheet actually has an
 * @media block, so a slot that previously held one and is reused by a sheet
 * without one keeps the dangling pointer — and the next teardown frees it
 * twice.
 *
 * Order is the whole bug: it needs a sheet WITH @media replaced by one
 * WITHOUT. That is exactly navigating from a page whose CSS uses media
 * queries to one whose CSS does not, which is why it only showed up on the
 * second back-navigation and not on a reload.
 */
static void test_sheet_reuse(void) {
    atom_table* atoms = atom_table_new();
    style_engine engine;
    style_engine_init(&engine, atoms);

    const char* with_media = "@media (max-width: 400px){ .a{color:red} }";
    const char* no_media   = ".b{color:blue}";

    for (int cycle = 0; cycle < 4; cycle++) {
        /* Alternate so each slot swings between having and not having
         * @media, which is what leaves the stale pointer behind. */
        const char* css = (cycle % 2 == 0) ? with_media : no_media;
        style_engine_add_sheet(&engine, css_stylesheet_parse(css, strlen(css), atoms));
        CHECK(engine.sheet_count == 1, "cycle %d: expected 1 sheet, got %u",
              cycle, engine.sheet_count);
        style_engine_clear_sheets(&engine);
        CHECK(engine.sheet_count == 0, "cycle %d: sheets not cleared", cycle);
    }

    style_engine_free(&engine);
    atom_table_free(atoms);
}

int main(void) {
    printf("lexer:\n");      test_lexer_dot();
    printf("stylesheet:\n"); test_stylesheet();
    printf("values:\n");     test_values();
    printf("attr selectors:\n"); test_attr_selectors();
    printf("sheet reuse:\n");    test_sheet_reuse();
    printf(fails ? "\n%d FAILURES\n" : "\nall passed\n", fails);
    return fails ? 1 : 0;
}
