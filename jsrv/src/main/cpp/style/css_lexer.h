#ifndef JSRV_CSS_LEXER_H_
#define JSRV_CSS_LEXER_H_

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum css_token_type {
    CSS_TOK_EOF = 0,
    CSS_TOK_IDENT,
    CSS_TOK_FUNCTION,      /* ident immediately followed by '('        */
    CSS_TOK_AT_KEYWORD,    /* @media                                   */
    CSS_TOK_HASH,          /* #id or #fff                              */
    CSS_TOK_STRING,
    CSS_TOK_NUMBER,        /* value in `num`, unit text in ptr/len     */
    CSS_TOK_PERCENT,
    CSS_TOK_DIMENSION,
    CSS_TOK_DELIM,         /* single char in `delim`                   */
    CSS_TOK_COLON,
    CSS_TOK_SEMICOLON,
    CSS_TOK_COMMA,
    CSS_TOK_LBRACE, CSS_TOK_RBRACE,
    CSS_TOK_LPAREN, CSS_TOK_RPAREN,
    CSS_TOK_LBRACKET, CSS_TOK_RBRACKET,
    CSS_TOK_WHITESPACE,
} css_token_type;

typedef struct css_token {
    css_token_type type;
    const char*    ptr;    /* borrowed slice of the source */
    size_t         len;
    double         num;
    const char*    unit;   /* for DIMENSION */
    size_t         unit_len;
    char           delim;
} css_token;

typedef struct css_lexer {
    const char* src;
    const char* cur;
    const char* end;
} css_lexer;

void css_lexer_init(css_lexer*, const char* src, size_t len);
/** Advances. Whitespace runs collapse into one CSS_TOK_WHITESPACE. */
void css_lexer_next(css_lexer*, css_token* out);
/** Peek without consuming. */
void css_lexer_peek(css_lexer*, css_token* out);
/** Next non-whitespace token. */
void css_lexer_next_skip_ws(css_lexer*, css_token* out);


#ifdef __cplusplus
}  /* extern "C" */
#endif
#endif
