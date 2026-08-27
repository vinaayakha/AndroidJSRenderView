#include "style/css_lexer.h"

#include <stdlib.h>
#include <string.h>

void css_lexer_init(css_lexer* lx, const char* src, size_t len) {
    lx->src = src;
    lx->cur = src;
    lx->end = src + len;
}

static int is_ws(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}
static int is_digit(char c) { return c >= '0' && c <= '9'; }
static int is_name_start(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' ||
           c == '-' || (unsigned char)c >= 0x80;
}
static int is_name(char c) { return is_name_start(c) || is_digit(c); }

/* Comments are whitespace as far as every caller is concerned. */
static void skip_comments(css_lexer* lx) {
    while (lx->cur + 1 < lx->end && lx->cur[0] == '/' && lx->cur[1] == '*') {
        lx->cur += 2;
        while (lx->cur + 1 < lx->end && !(lx->cur[0] == '*' && lx->cur[1] == '/'))
            lx->cur++;
        lx->cur = lx->cur + 1 < lx->end ? lx->cur + 2 : lx->end;
    }
}

void css_lexer_next(css_lexer* lx, css_token* t) {
    memset(t, 0, sizeof(*t));
    skip_comments(lx);

    if (lx->cur >= lx->end) { t->type = CSS_TOK_EOF; return; }

    const char* start = lx->cur;
    char c = *lx->cur;

    if (is_ws(c)) {
        while (lx->cur < lx->end && is_ws(*lx->cur)) {
            lx->cur++;
            skip_comments(lx);
        }
        t->type = CSS_TOK_WHITESPACE;
        t->ptr  = start;
        t->len  = (size_t)(lx->cur - start);
        return;
    }

    switch (c) {
        case ':': lx->cur++; t->type = CSS_TOK_COLON;     return;
        case ';': lx->cur++; t->type = CSS_TOK_SEMICOLON; return;
        case ',': lx->cur++; t->type = CSS_TOK_COMMA;     return;
        case '{': lx->cur++; t->type = CSS_TOK_LBRACE;    return;
        case '}': lx->cur++; t->type = CSS_TOK_RBRACE;    return;
        case '(': lx->cur++; t->type = CSS_TOK_LPAREN;    return;
        case ')': lx->cur++; t->type = CSS_TOK_RPAREN;    return;
        case '[': lx->cur++; t->type = CSS_TOK_LBRACKET;  return;
        case ']': lx->cur++; t->type = CSS_TOK_RBRACKET;  return;
        default: break;
    }

    if (c == '"' || c == '\'') {
        char quote = c;
        lx->cur++;
        const char* s = lx->cur;
        while (lx->cur < lx->end && *lx->cur != quote) {
            if (*lx->cur == '\\' && lx->cur + 1 < lx->end) lx->cur++;
            lx->cur++;
        }
        t->type = CSS_TOK_STRING;
        t->ptr  = s;
        t->len  = (size_t)(lx->cur - s);
        if (lx->cur < lx->end) lx->cur++;
        return;
    }

    if (c == '#') {
        lx->cur++;
        const char* s = lx->cur;
        while (lx->cur < lx->end && is_name(*lx->cur)) lx->cur++;
        t->type = CSS_TOK_HASH;
        t->ptr  = s;
        t->len  = (size_t)(lx->cur - s);
        return;
    }

    if (c == '@') {
        lx->cur++;
        const char* s = lx->cur;
        while (lx->cur < lx->end && is_name(*lx->cur)) lx->cur++;
        t->type = CSS_TOK_AT_KEYWORD;
        t->ptr  = s;
        t->len  = (size_t)(lx->cur - s);
        return;
    }

    /*
     * A number needs a digit somewhere up front. Getting this wrong is
     * expensive in a way that is hard to see: a bare '.' opening the branch
     * makes `.card` lex as the dimension `0card`, and every class selector
     * in the sheet silently stops matching.
     */
    int starts_number =
        is_digit(c) ||
        (c == '.' && lx->cur + 1 < lx->end && is_digit(lx->cur[1])) ||
        ((c == '-' || c == '+') && lx->cur + 1 < lx->end &&
         (is_digit(lx->cur[1]) ||
          (lx->cur[1] == '.' && lx->cur + 2 < lx->end && is_digit(lx->cur[2]))));
    if (starts_number) {
        char buf[64];
        const char* s = lx->cur;
        if (*lx->cur == '-' || *lx->cur == '+') lx->cur++;
        while (lx->cur < lx->end && is_digit(*lx->cur)) lx->cur++;
        if (lx->cur < lx->end && *lx->cur == '.') {
            lx->cur++;
            while (lx->cur < lx->end && is_digit(*lx->cur)) lx->cur++;
        }
        if (lx->cur < lx->end && (*lx->cur == 'e' || *lx->cur == 'E')) {
            const char* save = lx->cur;
            lx->cur++;
            if (lx->cur < lx->end && (*lx->cur == '+' || *lx->cur == '-')) lx->cur++;
            if (lx->cur < lx->end && is_digit(*lx->cur)) {
                while (lx->cur < lx->end && is_digit(*lx->cur)) lx->cur++;
            } else {
                lx->cur = save;
            }
        }
        size_t n = (size_t)(lx->cur - s);
        if (n >= sizeof(buf)) n = sizeof(buf) - 1;
        memcpy(buf, s, n);
        buf[n] = '\0';
        t->num = strtod(buf, NULL);
        t->ptr = s;
        t->len = (size_t)(lx->cur - s);

        if (lx->cur < lx->end && *lx->cur == '%') {
            lx->cur++;
            t->type = CSS_TOK_PERCENT;
        } else if (lx->cur < lx->end && is_name_start(*lx->cur)) {
            const char* u = lx->cur;
            while (lx->cur < lx->end && is_name(*lx->cur)) lx->cur++;
            t->type     = CSS_TOK_DIMENSION;
            t->unit     = u;
            t->unit_len = (size_t)(lx->cur - u);
        } else {
            t->type = CSS_TOK_NUMBER;
        }
        return;
    }

    if (is_name_start(c)) {
        const char* s = lx->cur;
        while (lx->cur < lx->end && is_name(*lx->cur)) lx->cur++;
        t->ptr = s;
        t->len = (size_t)(lx->cur - s);
        if (lx->cur < lx->end && *lx->cur == '(') {
            lx->cur++;
            t->type = CSS_TOK_FUNCTION;
        } else {
            t->type = CSS_TOK_IDENT;
        }
        return;
    }

    lx->cur++;
    t->type  = CSS_TOK_DELIM;
    t->delim = c;
    t->ptr   = start;
    t->len   = 1;
}

void css_lexer_peek(css_lexer* lx, css_token* t) {
    const char* save = lx->cur;
    css_lexer_next(lx, t);
    lx->cur = save;
}

void css_lexer_next_skip_ws(css_lexer* lx, css_token* t) {
    do { css_lexer_next(lx, t); } while (t->type == CSS_TOK_WHITESPACE);
}
