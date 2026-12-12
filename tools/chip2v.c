/*
 * chip2v.c - Public domain translator from the ternary hardware language
 * (as used in ter.chip) to IEEE 1364 Verilog.
 *
 * This is free and unencumbered software released into the public domain.
 *
 * Anyone is free to copy, modify, publish, use, compile, sell, or
 * distribute this software, either in source code form or as a compiled
 * binary, for any purpose, commercial or non-commercial, and by any
 * means.
 *
 * In jurisdictions that recognize copyright laws, the author or authors
 * of this software dedicate any and all copyright interest in the
 * software to the public domain. We make this dedication for the benefit
 * of the public at large and to the detriment of our heirs and
 * successors. We intend this dedication to be an overt act of
 * relinquishment in perpetuity of all present and future rights to this
 * software under copyright law.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
 * EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
 * MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.
 * IN NO EVENT SHALL THE AUTHORS BE LIABLE FOR ANY CLAIM, DAMAGES OR
 * OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE,
 * ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR
 * OTHER DEALINGS IN THE SOFTWARE.
 */

#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* =========================================================================
 * Utilities and Dynamic String Buffer (Strict C90)
 * ========================================================================= */

static void die(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    exit(1);
}

static void *xmalloc(size_t n)
{
    void *p = malloc(n ? n : 1);
    if (!p) {
        die("out of memory");
    }
    return p;
}

static void *xcalloc(size_t nmemb, size_t size)
{
    void *p = calloc(nmemb ? nmemb : 1, size ? size : 1);
    if (!p) {
        die("out of memory");
    }
    return p;
}

static void *xrealloc(void *ptr, size_t n)
{
    void *p = realloc(ptr, n ? n : 1);
    if (!p) {
        die("out of memory");
    }
    return p;
}

static char *xstrdup(const char *s)
{
    size_t len = strlen(s);
    char *p = (char *)xmalloc(len + 1);
    memcpy(p, s, len + 1);
    return p;
}

static char *xstrndup(const char *s, size_t n)
{
    char *p = (char *)xmalloc(n + 1);
    memcpy(p, s, n);
    p[n] = '\0';
    return p;
}

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} StrBuf;

static void sb_init(StrBuf *sb)
{
    sb->cap = 64;
    sb->len = 0;
    sb->data = (char *)xmalloc(sb->cap);
    sb->data[0] = '\0';
}

static void sb_reserve(StrBuf *sb, size_t extra)
{
    size_t needed = sb->len + extra + 1;
    if (needed <= sb->cap) {
        return;
    }
    while (sb->cap < needed) {
        sb->cap *= 2;
    }
    sb->data = (char *)xrealloc(sb->data, sb->cap);
}

static void sb_putc(StrBuf *sb, char c)
{
    sb_reserve(sb, 1);
    sb->data[sb->len++] = c;
    sb->data[sb->len] = '\0';
}

static void sb_puts(StrBuf *sb, const char *s)
{
    size_t n = strlen(s);
    sb_reserve(sb, n);
    memcpy(sb->data + sb->len, s, n);
    sb->len += n;
    sb->data[sb->len] = '\0';
}

static char *sb_take(StrBuf *sb)
{
    char *p = sb->data;
    sb->data = NULL;
    sb->len = 0;
    sb->cap = 0;
    return p;
}

static void sb_free(StrBuf *sb)
{
    free(sb->data);
    sb->data = NULL;
    sb->len = 0;
    sb->cap = 0;
}

static char *read_entire_stream(FILE *fp)
{
    StrBuf sb;
    char buf[4096];
    size_t n;
    sb_init(&sb);
    while ((n = fread(buf, 1, sizeof(buf), fp)) > 0) {
        sb_reserve(&sb, n);
        memcpy(sb.data + sb.len, buf, n);
        sb.len += n;
        sb.data[sb.len] = '\0';
    }
    if (ferror(fp)) {
        sb_free(&sb);
        die("error reading input");
    }
    return sb_take(&sb);
}

/* =========================================================================
 * Lexer
 * ========================================================================= */

typedef enum {
    TOK_EOF = 0,
    TOK_IDENT,
    TOK_INT,
    TOK_TER_LIT,
    TOK_VER_LIT,
    TOK_STR,

    /* Keywords */
    TOK_CHIP,
    TOK_MAIN,
    TOK_IN,
    TOK_OUT,
    TOK_IO,
    TOK_INT_KW,
    TOK_WIRE,
    TOK_REG,
    TOK_ASSIGN,
    TOK_CASE,
    TOK_DEFAULT,
    TOK_ALWAYS,
    TOK_INITIAL,
    TOK_POSEDGE,
    TOK_NEGEDGE,
    TOK_OR_KW,
    TOK_FOR,
    TOK_WHILE,
    TOK_IF,
    TOK_ELSE,
    TOK_WAIT,
    TOK_PRINTF,
    TOK_TIME,
    TOK_FINISH,

    /* Single-char punctuation */
    TOK_LPAREN,
    TOK_RPAREN,
    TOK_LBRACE,
    TOK_RBRACE,
    TOK_LBRACK,
    TOK_RBRACK,
    TOK_SEMI,
    TOK_COLON,
    TOK_COMMA,
    TOK_DOT,
    TOK_AT,
    TOK_HASH,
    TOK_QMARK,

    /* Operators */
    TOK_EQ,       /* = */
    TOK_EQEQ,     /* == */
    TOK_EQEQEQ,   /* === */
    TOK_NEQ,      /* != */
    TOK_NEQEQ,    /* !== */
    TOK_LT,       /* < */
    TOK_LE,       /* <= */
    TOK_GT,       /* > */
    TOK_GE,       /* >= */
    TOK_PLUS,     /* + */
    TOK_MINUS,    /* - */
    TOK_STAR,     /* * */
    TOK_SLASH,    /* / */
    TOK_PERCENT,  /* % */
    TOK_INC,      /* ++ */
    TOK_DEC,      /* -- */
    TOK_PLUSEQ,   /* += */
    TOK_MINUSEQ,  /* -= */
    TOK_STAREQ,   /* *= */
    TOK_SLASHEQ,  /* /= */
    TOK_PERCENTEQ,/* %= */
    TOK_ANDEQ,    /* &= */
    TOK_OREQ,     /* |= */
    TOK_XOREQ,    /* ^= */
    TOK_SHLEQ,    /* <<= */
    TOK_SHREQ,    /* >>= */
    TOK_AMP,      /* & */
    TOK_PIPE,     /* | */
    TOK_CARET,    /* ^ */
    TOK_TILDE,    /* ~ */
    TOK_BANG,     /* ! */
    TOK_ANDAND,   /* && */
    TOK_OROR,     /* || */
    TOK_SHL,      /* << */
    TOK_SHR,      /* >> */
    TOK_XNOR      /* ~^ or ^~ */
} TokKind;

typedef struct {
    TokKind kind;
    char *text;
    long int_val;
    int trit_width;   /* for TOK_TER_LIT: explicit width or 0 if unsized */
    int line;
    int col;
} Token;

typedef struct {
    const char *filename;
    const char *src;
    size_t pos;
    int line;
    int col;
    Token *tokens;
    size_t ntokens;
    size_t cap;
} Lexer;

static void lex_error(const Lexer *lx, int line, int col, const char *fmt, ...)
{
    va_list ap;
    fprintf(stderr, "%s:%d:%d: error: ", lx->filename, line, col);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    exit(1);
}

static void add_token(Lexer *lx, Token tok)
{
    if (lx->ntokens >= lx->cap) {
        lx->cap = lx->cap ? lx->cap * 2 : 256;
        lx->tokens = (Token *)xrealloc(lx->tokens, lx->cap * sizeof(Token));
    }
    lx->tokens[lx->ntokens++] = tok;
}

static int lex_peek(const Lexer *lx, size_t offset)
{
    size_t idx = lx->pos + offset;
    /* Check safely without scanning past NUL */
    size_t i;
    for (i = lx->pos; i <= idx; i++) {
        if (lx->src[i] == '\0') {
            return '\0';
        }
    }
    return (unsigned char)lx->src[idx];
}

static int lex_adv(Lexer *lx)
{
    int c = (unsigned char)lx->src[lx->pos];
    if (c == '\0') {
        return '\0';
    }
    lx->pos++;
    if (c == '\n') {
        lx->line++;
        lx->col = 1;
    } else {
        lx->col++;
    }
    return c;
}

static TokKind lookup_keyword(const char *s)
{
    if (strcmp(s, "chip") == 0) return TOK_CHIP;
    if (strcmp(s, "main") == 0) return TOK_MAIN;
    if (strcmp(s, "in") == 0) return TOK_IN;
    if (strcmp(s, "out") == 0) return TOK_OUT;
    if (strcmp(s, "io") == 0) return TOK_IO;
    if (strcmp(s, "int") == 0) return TOK_INT_KW;
    if (strcmp(s, "wire") == 0) return TOK_WIRE;
    if (strcmp(s, "reg") == 0) return TOK_REG;
    if (strcmp(s, "assign") == 0) return TOK_ASSIGN;
    if (strcmp(s, "case") == 0) return TOK_CASE;
    if (strcmp(s, "default") == 0) return TOK_DEFAULT;
    if (strcmp(s, "always") == 0) return TOK_ALWAYS;
    if (strcmp(s, "initial") == 0) return TOK_INITIAL;
    if (strcmp(s, "posedge") == 0) return TOK_POSEDGE;
    if (strcmp(s, "negedge") == 0) return TOK_NEGEDGE;
    if (strcmp(s, "or") == 0) return TOK_OR_KW;
    if (strcmp(s, "for") == 0) return TOK_FOR;
    if (strcmp(s, "while") == 0) return TOK_WHILE;
    if (strcmp(s, "if") == 0) return TOK_IF;
    if (strcmp(s, "else") == 0) return TOK_ELSE;
    if (strcmp(s, "wait") == 0) return TOK_WAIT;
    if (strcmp(s, "printf") == 0) return TOK_PRINTF;
    if (strcmp(s, "time") == 0) return TOK_TIME;
    if (strcmp(s, "$finish") == 0 || strcmp(s, "finish") == 0) return TOK_FINISH;
    return TOK_IDENT;
}

static int is_trit_char(int c)
{
    return c == '-' || c == '0' || c == '+' || c == '_' ||
           c == 'x' || c == 'X' || c == 'z' || c == 'Z' || c == '?';
}

static int is_ver_base(int c)
{
    int lc = tolower(c);
    return lc == 'b' || lc == 'o' || lc == 'd' || lc == 'h';
}

static int is_ver_digit(int c)
{
    return isxdigit(c) || c == '_' || c == 'x' || c == 'X' ||
           c == 'z' || c == 'Z' || c == '?';
}

static void tokenize(Lexer *lx, const char *filename, const char *src)
{
    lx->filename = filename;
    lx->src = src;
    lx->pos = 0;
    lx->line = 1;
    lx->col = 1;
    lx->tokens = NULL;
    lx->ntokens = 0;
    lx->cap = 0;

    for (;;) {
        int c = (unsigned char)lx->src[lx->pos];
        int sline = lx->line;
        int scol = lx->col;
        Token tok;

        memset(&tok, 0, sizeof(tok));
        tok.line = sline;
        tok.col = scol;

        if (c == '\0') {
            tok.kind = TOK_EOF;
            tok.text = xstrdup("");
            add_token(lx, tok);
            break;
        }

        if (isspace(c)) {
            lex_adv(lx);
            continue;
        }

        /* Comments */
        if (c == '/' && lx->src[lx->pos + 1] == '*') {
            lex_adv(lx);
            lex_adv(lx);
            while (lx->src[lx->pos] != '\0') {
                if (lx->src[lx->pos] == '*' && lx->src[lx->pos + 1] == '/') {
                    lex_adv(lx);
                    lex_adv(lx);
                    break;
                }
                lex_adv(lx);
            }
            if (lx->src[lx->pos] == '\0' &&
                !(lx->pos >= 2 && lx->src[lx->pos - 2] == '*' &&
                  lx->src[lx->pos - 1] == '/')) {
                lex_error(lx, sline, scol, "unterminated block comment");
            }
            continue;
        }
        if (c == '/' && lx->src[lx->pos + 1] == '/') {
            while (lx->src[lx->pos] != '\0' && lx->src[lx->pos] != '\n') {
                lex_adv(lx);
            }
            continue;
        }

        /* String literal */
        if (c == '"') {
            StrBuf sb;
            sb_init(&sb);
            lex_adv(lx); /* opening quote */
            while (lx->src[lx->pos] != '\0' && lx->src[lx->pos] != '"') {
                int ch = lex_adv(lx);
                if (ch == '\n') {
                    sb_free(&sb);
                    lex_error(lx, sline, scol, "unterminated string literal");
                }
                sb_putc(&sb, (char)ch);
                if (ch == '\\' && lx->src[lx->pos] != '\0') {
                    sb_putc(&sb, (char)lex_adv(lx));
                }
            }
            if (lx->src[lx->pos] != '"') {
                sb_free(&sb);
                lex_error(lx, sline, scol, "unterminated string literal");
            }
            lex_adv(lx); /* closing quote */
            tok.kind = TOK_STR;
            tok.text = sb_take(&sb);
            add_token(lx, tok);
            continue;
        }

        /* Unsized literal starting with ' */
        if (c == '\'') {
            int n1 = lex_peek(lx, 1);
            if (tolower(n1) == 't') {
                StrBuf sb;
                sb_init(&sb);
                lex_adv(lx); /* ' */
                lex_adv(lx); /* t */
                while (is_trit_char((unsigned char)lx->src[lx->pos])) {
                    int tc = lex_adv(lx);
                    if (tc != '_') {
                        sb_putc(&sb, (char)tc);
                    }
                }
                if (sb.len == 0) {
                    sb_free(&sb);
                    lex_error(lx, sline, scol, "empty ternary literal");
                }
                tok.kind = TOK_TER_LIT;
                tok.trit_width = 0;
                tok.text = sb_take(&sb);
                add_token(lx, tok);
                continue;
            } else if (is_ver_base(n1) ||
                       (tolower(n1) == 's' && is_ver_base(lex_peek(lx, 2)))) {
                StrBuf sb;
                sb_init(&sb);
                sb_putc(&sb, (char)lex_adv(lx)); /* ' */
                if (tolower((unsigned char)lx->src[lx->pos]) == 's') {
                    sb_putc(&sb, (char)lex_adv(lx));
                }
                sb_putc(&sb, (char)lex_adv(lx)); /* base */
                while (is_ver_digit((unsigned char)lx->src[lx->pos])) {
                    sb_putc(&sb, (char)lex_adv(lx));
                }
                tok.kind = TOK_VER_LIT;
                tok.text = sb_take(&sb);
                add_token(lx, tok);
                continue;
            }
            lex_error(lx, sline, scol, "unexpected character '''");
        }

        /* Numbers, sized ternary literals (N't...), or sized Verilog literals */
        if (isdigit(c)) {
            size_t start = lx->pos;
            long val = 0;
            while (isdigit((unsigned char)lx->src[lx->pos])) {
                val = val * 10 + (lx->src[lx->pos] - '0');
                lex_adv(lx);
            }
            if (lx->src[lx->pos] == '\'') {
                int n1 = lex_peek(lx, 1);
                if (tolower(n1) == 't') {
                    StrBuf sb;
                    sb_init(&sb);
                    lex_adv(lx); /* ' */
                    lex_adv(lx); /* t */
                    while (is_trit_char((unsigned char)lx->src[lx->pos])) {
                        int tc = lex_adv(lx);
                        if (tc != '_') {
                            sb_putc(&sb, (char)tc);
                        }
                    }
                    if (sb.len == 0) {
                        sb_free(&sb);
                        lex_error(lx, sline, scol, "empty ternary literal");
                    }
                    if (val <= 0) {
                        sb_free(&sb);
                        lex_error(lx, sline, scol,
                                  "ternary literal width must be positive");
                    }
                    if ((long)sb.len > val) {
                        sb_free(&sb);
                        lex_error(lx, sline, scol,
                                  "ternary literal exceeds declared width %ld",
                                  val);
                    }
                    tok.kind = TOK_TER_LIT;
                    tok.trit_width = (int)val;
                    tok.text = sb_take(&sb);
                    add_token(lx, tok);
                    continue;
                } else if (is_ver_base(n1) ||
                           (tolower(n1) == 's' && is_ver_base(lex_peek(lx, 2)))) {
                    StrBuf sb;
                    size_t i;
                    sb_init(&sb);
                    for (i = start; i < lx->pos; i++) {
                        sb_putc(&sb, lx->src[i]);
                    }
                    sb_putc(&sb, (char)lex_adv(lx)); /* ' */
                    if (tolower((unsigned char)lx->src[lx->pos]) == 's') {
                        sb_putc(&sb, (char)lex_adv(lx));
                    }
                    sb_putc(&sb, (char)lex_adv(lx)); /* base */
                    while (is_ver_digit((unsigned char)lx->src[lx->pos])) {
                        sb_putc(&sb, (char)lex_adv(lx));
                    }
                    tok.kind = TOK_VER_LIT;
                    tok.text = sb_take(&sb);
                    add_token(lx, tok);
                    continue;
                }
            }
            tok.kind = TOK_INT;
            tok.int_val = val;
            tok.text = xstrndup(lx->src + start, lx->pos - start);
            add_token(lx, tok);
            continue;
        }

        /* Identifiers / keywords (allow leading $ for $finish etc.) */
        if (isalpha(c) || c == '_' || c == '$') {
            size_t start = lx->pos;
            lex_adv(lx);
            while (isalnum((unsigned char)lx->src[lx->pos]) ||
                   lx->src[lx->pos] == '_' || lx->src[lx->pos] == '$') {
                lex_adv(lx);
            }
            tok.text = xstrndup(lx->src + start, lx->pos - start);
            tok.kind = lookup_keyword(tok.text);
            add_token(lx, tok);
            continue;
        }

        /* Multi-character and single-character operators/punctuation */
        lex_adv(lx);
        switch (c) {
        case '(': tok.kind = TOK_LPAREN; tok.text = xstrdup("("); break;
        case ')': tok.kind = TOK_RPAREN; tok.text = xstrdup(")"); break;
        case '{': tok.kind = TOK_LBRACE; tok.text = xstrdup("{"); break;
        case '}': tok.kind = TOK_RBRACE; tok.text = xstrdup("}"); break;
        case '[': tok.kind = TOK_LBRACK; tok.text = xstrdup("["); break;
        case ']': tok.kind = TOK_RBRACK; tok.text = xstrdup("]"); break;
        case ';': tok.kind = TOK_SEMI;   tok.text = xstrdup(";"); break;
        case ':': tok.kind = TOK_COLON;  tok.text = xstrdup(":"); break;
        case ',': tok.kind = TOK_COMMA;  tok.text = xstrdup(","); break;
        case '.': tok.kind = TOK_DOT;    tok.text = xstrdup("."); break;
        case '@': tok.kind = TOK_AT;     tok.text = xstrdup("@"); break;
        case '#': tok.kind = TOK_HASH;   tok.text = xstrdup("#"); break;
        case '?': tok.kind = TOK_QMARK;  tok.text = xstrdup("?"); break;

        case '=':
            if (lx->src[lx->pos] == '=') {
                lex_adv(lx);
                if (lx->src[lx->pos] == '=') {
                    lex_adv(lx);
                    tok.kind = TOK_EQEQEQ;
                    tok.text = xstrdup("===");
                } else {
                    tok.kind = TOK_EQEQ;
                    tok.text = xstrdup("==");
                }
            } else {
                tok.kind = TOK_EQ;
                tok.text = xstrdup("=");
            }
            break;

        case '!':
            if (lx->src[lx->pos] == '=') {
                lex_adv(lx);
                if (lx->src[lx->pos] == '=') {
                    lex_adv(lx);
                    tok.kind = TOK_NEQEQ;
                    tok.text = xstrdup("!==");
                } else {
                    tok.kind = TOK_NEQ;
                    tok.text = xstrdup("!=");
                }
            } else {
                tok.kind = TOK_BANG;
                tok.text = xstrdup("!");
            }
            break;

        case '<':
            if (lx->src[lx->pos] == '<') {
                lex_adv(lx);
                if (lx->src[lx->pos] == '=') {
                    lex_adv(lx);
                    tok.kind = TOK_SHLEQ;
                    tok.text = xstrdup("<<=");
                } else {
                    tok.kind = TOK_SHL;
                    tok.text = xstrdup("<<");
                }
            } else if (lx->src[lx->pos] == '=') {
                lex_adv(lx);
                tok.kind = TOK_LE;
                tok.text = xstrdup("<=");
            } else {
                tok.kind = TOK_LT;
                tok.text = xstrdup("<");
            }
            break;

        case '>':
            if (lx->src[lx->pos] == '>') {
                lex_adv(lx);
                if (lx->src[lx->pos] == '=') {
                    lex_adv(lx);
                    tok.kind = TOK_SHREQ;
                    tok.text = xstrdup(">>=");
                } else {
                    tok.kind = TOK_SHR;
                    tok.text = xstrdup(">>");
                }
            } else if (lx->src[lx->pos] == '=') {
                lex_adv(lx);
                tok.kind = TOK_GE;
                tok.text = xstrdup(">=");
            } else {
                tok.kind = TOK_GT;
                tok.text = xstrdup(">");
            }
            break;

        case '+':
            if (lx->src[lx->pos] == '+') {
                lex_adv(lx);
                tok.kind = TOK_INC;
                tok.text = xstrdup("++");
            } else if (lx->src[lx->pos] == '=') {
                lex_adv(lx);
                tok.kind = TOK_PLUSEQ;
                tok.text = xstrdup("+=");
            } else {
                tok.kind = TOK_PLUS;
                tok.text = xstrdup("+");
            }
            break;

        case '-':
            if (lx->src[lx->pos] == '-') {
                lex_adv(lx);
                tok.kind = TOK_DEC;
                tok.text = xstrdup("--");
            } else if (lx->src[lx->pos] == '=') {
                lex_adv(lx);
                tok.kind = TOK_MINUSEQ;
                tok.text = xstrdup("-=");
            } else {
                tok.kind = TOK_MINUS;
                tok.text = xstrdup("-");
            }
            break;

        case '*':
            if (lx->src[lx->pos] == '=') {
                lex_adv(lx);
                tok.kind = TOK_STAREQ;
                tok.text = xstrdup("*=");
            } else {
                tok.kind = TOK_STAR;
                tok.text = xstrdup("*");
            }
            break;

        case '/':
            if (lx->src[lx->pos] == '=') {
                lex_adv(lx);
                tok.kind = TOK_SLASHEQ;
                tok.text = xstrdup("/=");
            } else {
                tok.kind = TOK_SLASH;
                tok.text = xstrdup("/");
            }
            break;

        case '%':
            if (lx->src[lx->pos] == '=') {
                lex_adv(lx);
                tok.kind = TOK_PERCENTEQ;
                tok.text = xstrdup("%=");
            } else {
                tok.kind = TOK_PERCENT;
                tok.text = xstrdup("%");
            }
            break;

        case '&':
            if (lx->src[lx->pos] == '&') {
                lex_adv(lx);
                tok.kind = TOK_ANDAND;
                tok.text = xstrdup("&&");
            } else if (lx->src[lx->pos] == '=') {
                lex_adv(lx);
                tok.kind = TOK_ANDEQ;
                tok.text = xstrdup("&=");
            } else {
                tok.kind = TOK_AMP;
                tok.text = xstrdup("&");
            }
            break;

        case '|':
            if (lx->src[lx->pos] == '|') {
                lex_adv(lx);
                tok.kind = TOK_OROR;
                tok.text = xstrdup("||");
            } else if (lx->src[lx->pos] == '=') {
                lex_adv(lx);
                tok.kind = TOK_OREQ;
                tok.text = xstrdup("|=");
            } else {
                tok.kind = TOK_PIPE;
                tok.text = xstrdup("|");
            }
            break;

        case '^':
            if (lx->src[lx->pos] == '~') {
                lex_adv(lx);
                tok.kind = TOK_XNOR;
                tok.text = xstrdup("~^");
            } else if (lx->src[lx->pos] == '=') {
                lex_adv(lx);
                tok.kind = TOK_XOREQ;
                tok.text = xstrdup("^=");
            } else {
                tok.kind = TOK_CARET;
                tok.text = xstrdup("^");
            }
            break;

        case '~':
            if (lx->src[lx->pos] == '^') {
                lex_adv(lx);
                tok.kind = TOK_XNOR;
                tok.text = xstrdup("~^");
            } else {
                tok.kind = TOK_TILDE;
                tok.text = xstrdup("~");
            }
            break;

        default:
            lex_error(lx, sline, scol, "unexpected character '%c'", c);
            break;
        }
        add_token(lx, tok);
    }
}

static void free_lexer(Lexer *lx)
{
    size_t i;
    for (i = 0; i < lx->ntokens; i++) {
        free(lx->tokens[i].text);
    }
    free(lx->tokens);
    lx->tokens = NULL;
    lx->ntokens = 0;
}

/* =========================================================================
 * AST Data Structures
 * ========================================================================= */

typedef enum {
    DK_TERN = 0,
    DK_INT
} DataKind;

typedef enum {
    DIR_NONE = 0,
    DIR_IN,
    DIR_OUT,
    DIR_IO
} PortDir;

typedef struct Expr Expr;
typedef struct Stmt Stmt;

typedef enum {
    EXPR_IDENT,
    EXPR_INT,
    EXPR_TER_LIT,
    EXPR_VER_LIT,
    EXPR_STR,
    EXPR_TIME,
    EXPR_INDEX,
    EXPR_SLICE,
    EXPR_CONCAT,
    EXPR_REPL,
    EXPR_UNARY,
    EXPR_BINARY,
    EXPR_TERNARY,
    EXPR_CALL
} ExprKind;

struct Expr {
    ExprKind kind;
    int line;
    int col;
    char *text;
    long int_val;
    int trit_width;
    TokKind op;
    int is_postfix;
    Expr *left;
    Expr *right;
    Expr *cond;
    Expr **items;
    size_t nitems;
};

typedef struct {
    Expr **patterns;
    size_t npatterns;
    int is_default;
    Stmt *body;
} CaseArm;

typedef enum {
    STMT_EMPTY = 0,
    STMT_BLOCK,
    STMT_ASSIGN,
    STMT_EXPR,
    STMT_IF,
    STMT_FOR,
    STMT_WHILE,
    STMT_CASE,
    STMT_WAIT,
    STMT_PRINTF,
    STMT_FINISH
} StmtKind;

struct Stmt {
    StmtKind kind;
    int line;
    int col;
    /* STMT_BLOCK */
    Stmt **stmts;
    size_t nstmts;
    /* STMT_ASSIGN */
    Expr *lhs;
    Expr *rhs;
    TokKind assign_op;
    /* STMT_EXPR / STMT_WAIT */
    Expr *expr;
    /* STMT_IF / STMT_WHILE / STMT_FOR */
    Stmt *init_stmt;
    Expr *cond;
    Stmt *step_stmt;
    Stmt *then_stmt;
    Stmt *else_stmt;
    /* STMT_CASE */
    CaseArm *arms;
    size_t narms;
    int case_has_wild;
    /* STMT_PRINTF */
    char *fmt;
    Expr **args;
    size_t nargs;
};

typedef struct {
    char *name;
    PortDir dir;
    DataKind kind;
    int is_reg;
    int has_range;
    long msb;
    long lsb;
    int trit_width;
    Expr *init_expr;
} Sym;

typedef struct {
    char *port_name; /* NULL if positional */
    Expr *expr;
} PortConn;

typedef struct {
    int is_star;
    int is_posedge;
    int is_negedge;
    Expr *expr;
} SensItem;

typedef enum {
    MOD_INST = 0,
    MOD_CONT_ASSIGN,
    MOD_ALWAYS,
    MOD_INITIAL,
    MOD_COMB_CASE,
    MOD_COMB_IF,
    MOD_PROC_STMT
} ModItemKind;

typedef struct {
    ModItemKind kind;
    /* MOD_INST */
    char *chip_name;
    char *inst_name;
    PortConn *conns;
    size_t nconns;
    /* MOD_CONT_ASSIGN */
    Expr *lhs;
    Expr *rhs;
    /* MOD_ALWAYS */
    SensItem *sens;
    size_t nsens;
    /* Body statement (MOD_ALWAYS, MOD_INITIAL, MOD_COMB_*, MOD_PROC_STMT) */
    Stmt *stmt;
} ModItem;

typedef struct {
    char *name;
    int is_main;
    Sym *syms;
    size_t nsyms;
    size_t sym_cap;
    size_t *port_indices;
    size_t nports;
    ModItem *items;
    size_t nitems;
    size_t item_cap;
    int *ter_str_widths;
    size_t n_ter_str_widths;
} Module;

typedef struct {
    Module *mods;
    size_t nmods;
    size_t cap;
} Program;

/* =========================================================================
 * AST Constructors and Destructors
 * ========================================================================= */

static Expr *new_expr(ExprKind kind, int line, int col)
{
    Expr *e = (Expr *)xcalloc(1, sizeof(Expr));
    e->kind = kind;
    e->line = line;
    e->col = col;
    return e;
}

static Stmt *new_stmt(StmtKind kind, int line, int col)
{
    Stmt *s = (Stmt *)xcalloc(1, sizeof(Stmt));
    s->kind = kind;
    s->line = line;
    s->col = col;
    return s;
}

static void free_expr(Expr *e)
{
    size_t i;
    if (!e) {
        return;
    }
    free(e->text);
    free_expr(e->left);
    free_expr(e->right);
    free_expr(e->cond);
    for (i = 0; i < e->nitems; i++) {
        free_expr(e->items[i]);
    }
    free(e->items);
    free(e);
}

static void free_stmt(Stmt *s)
{
    size_t i, j;
    if (!s) {
        return;
    }
    for (i = 0; i < s->nstmts; i++) {
        free_stmt(s->stmts[i]);
    }
    free(s->stmts);
    free_expr(s->lhs);
    free_expr(s->rhs);
    free_expr(s->expr);
    free_stmt(s->init_stmt);
    free_expr(s->cond);
    free_stmt(s->step_stmt);
    free_stmt(s->then_stmt);
    free_stmt(s->else_stmt);
    for (i = 0; i < s->narms; i++) {
        for (j = 0; j < s->arms[i].npatterns; j++) {
            free_expr(s->arms[i].patterns[j]);
        }
        free(s->arms[i].patterns);
        free_stmt(s->arms[i].body);
    }
    free(s->arms);
    free(s->fmt);
    for (i = 0; i < s->nargs; i++) {
        free_expr(s->args[i]);
    }
    free(s->args);
    free(s);
}

static void free_program(Program *prog)
{
    size_t i, j, k;
    for (i = 0; i < prog->nmods; i++) {
        Module *m = &prog->mods[i];
        free(m->name);
        for (j = 0; j < m->nsyms; j++) {
            free(m->syms[j].name);
            free_expr(m->syms[j].init_expr);
        }
        free(m->syms);
        free(m->port_indices);
        for (j = 0; j < m->nitems; j++) {
            ModItem *it = &m->items[j];
            free(it->chip_name);
            free(it->inst_name);
            for (k = 0; k < it->nconns; k++) {
                free(it->conns[k].port_name);
                free_expr(it->conns[k].expr);
            }
            free(it->conns);
            free_expr(it->lhs);
            free_expr(it->rhs);
            for (k = 0; k < it->nsens; k++) {
                free_expr(it->sens[k].expr);
            }
            free(it->sens);
            free_stmt(it->stmt);
        }
        free(m->items);
        free(m->ter_str_widths);
    }
    free(prog->mods);
}

/* =========================================================================
 * Parser
 * ========================================================================= */

typedef struct {
    const char *filename;
    const Token *tokens;
    size_t ntokens;
    size_t pos;
} Parser;

static const Token *p_cur(const Parser *p)
{
    if (p->pos >= p->ntokens) {
        return &p->tokens[p->ntokens - 1];
    }
    return &p->tokens[p->pos];
}

static const Token *p_peek(const Parser *p, size_t off)
{
    size_t idx = p->pos + off;
    if (idx >= p->ntokens) {
        return &p->tokens[p->ntokens - 1];
    }
    return &p->tokens[idx];
}

static void parse_error(const Parser *p, const Token *tok, const char *fmt, ...)
{
    va_list ap;
    fprintf(stderr, "%s:%d:%d: error: ", p->filename, tok->line, tok->col);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    exit(1);
}

static const Token *p_adv(Parser *p)
{
    const Token *t = p_cur(p);
    if (p->pos + 1 < p->ntokens) {
        p->pos++;
    }
    return t;
}

static int p_match(Parser *p, TokKind kind)
{
    if (p_cur(p)->kind == kind) {
        p_adv(p);
        return 1;
    }
    return 0;
}

static const Token *p_expect(Parser *p, TokKind kind, const char *what)
{
    const Token *t = p_cur(p);
    if (t->kind != kind) {
        parse_error(p, t, "expected %s, got '%s'", what,
                    t->kind == TOK_EOF ? "<eof>" : t->text);
    }
    return p_adv(p);
}

static Sym *find_sym(Module *m, const char *name)
{
    size_t i;
    for (i = 0; i < m->nsyms; i++) {
        if (strcmp(m->syms[i].name, name) == 0) {
            return &m->syms[i];
        }
    }
    return NULL;
}

static size_t add_sym(Parser *p, Module *m, const Token *name_tok, Sym sym)
{
    if (find_sym(m, sym.name) != NULL) {
        parse_error(p, name_tok, "redeclaration of '%s'", sym.name);
    }
    if (m->nsyms >= m->sym_cap) {
        m->sym_cap = m->sym_cap ? m->sym_cap * 2 : 16;
        m->syms = (Sym *)xrealloc(m->syms, m->sym_cap * sizeof(Sym));
    }
    m->syms[m->nsyms] = sym;
    return m->nsyms++;
}

static void add_mod_item(Module *m, ModItem item)
{
    if (m->nitems >= m->item_cap) {
        m->item_cap = m->item_cap ? m->item_cap * 2 : 16;
        m->items = (ModItem *)xrealloc(m->items, m->item_cap * sizeof(ModItem));
    }
    m->items[m->nitems++] = item;
}

static Expr *parse_expr(Parser *p);
static Stmt *parse_stmt(Parser *p, int in_case_arm);

static long parse_const_int(Parser *p)
{
    const Token *t = p_cur(p);
    int neg = 0;
    if (p_match(p, TOK_MINUS)) {
        neg = 1;
    } else {
        p_match(p, TOK_PLUS);
    }
    t = p_expect(p, TOK_INT, "integer constant");
    return neg ? -t->int_val : t->int_val;
}

static Expr *parse_primary(Parser *p)
{
    const Token *t = p_cur(p);
    if (t->kind == TOK_IDENT) {
        Expr *e = new_expr(EXPR_IDENT, t->line, t->col);
        e->text = xstrdup(t->text);
        p_adv(p);
        return e;
    }
    if (t->kind == TOK_TIME) {
        Expr *e = new_expr(EXPR_TIME, t->line, t->col);
        p_adv(p);
        return e;
    }
    if (t->kind == TOK_INT) {
        Expr *e = new_expr(EXPR_INT, t->line, t->col);
        e->text = xstrdup(t->text);
        e->int_val = t->int_val;
        p_adv(p);
        return e;
    }
    if (t->kind == TOK_TER_LIT) {
        Expr *e = new_expr(EXPR_TER_LIT, t->line, t->col);
        e->text = xstrdup(t->text);
        e->trit_width = t->trit_width ? t->trit_width : (int)strlen(t->text);
        p_adv(p);
        return e;
    }
    if (t->kind == TOK_VER_LIT) {
        Expr *e = new_expr(EXPR_VER_LIT, t->line, t->col);
        e->text = xstrdup(t->text);
        p_adv(p);
        return e;
    }
    if (t->kind == TOK_STR) {
        Expr *e = new_expr(EXPR_STR, t->line, t->col);
        e->text = xstrdup(t->text);
        p_adv(p);
        return e;
    }
    if (p_match(p, TOK_LPAREN)) {
        Expr *e = parse_expr(p);
        p_expect(p, TOK_RPAREN, "')'");
        return e;
    }
    if (p_match(p, TOK_LBRACE)) {
        Expr *first = parse_expr(p);
        if (p_match(p, TOK_LBRACE)) {
            /* Replication {N{expr}} */
            Expr *inner = parse_expr(p);
            Expr *e = new_expr(EXPR_REPL, t->line, t->col);
            p_expect(p, TOK_RBRACE, "'}'");
            p_expect(p, TOK_RBRACE, "'}'");
            e->left = first;
            e->right = inner;
            return e;
        } else {
            Expr *e = new_expr(EXPR_CONCAT, t->line, t->col);
            size_t cap = 4;
            e->items = (Expr **)xmalloc(cap * sizeof(Expr *));
            e->items[e->nitems++] = first;
            while (p_match(p, TOK_COMMA)) {
                if (e->nitems >= cap) {
                    cap *= 2;
                    e->items = (Expr **)xrealloc(e->items, cap * sizeof(Expr *));
                }
                e->items[e->nitems++] = parse_expr(p);
            }
            p_expect(p, TOK_RBRACE, "'}'");
            return e;
        }
    }
    parse_error(p, t, "unexpected token '%s' in expression",
                t->kind == TOK_EOF ? "<eof>" : t->text);
    return NULL;
}

static Expr *parse_postfix(Parser *p)
{
    Expr *e = parse_primary(p);
    for (;;) {
        const Token *t = p_cur(p);
        if (p_match(p, TOK_LBRACK)) {
            Expr *first = parse_expr(p);
            if (p_match(p, TOK_COLON)) {
                Expr *second = parse_expr(p);
                Expr *sl = new_expr(EXPR_SLICE, t->line, t->col);
                p_expect(p, TOK_RBRACK, "']'");
                sl->left = e;
                sl->right = first;
                sl->cond = second;
                e = sl;
            } else {
                Expr *idx = new_expr(EXPR_INDEX, t->line, t->col);
                p_expect(p, TOK_RBRACK, "']'");
                idx->left = e;
                idx->right = first;
                e = idx;
            }
        } else if (e->kind == EXPR_IDENT && p_match(p, TOK_LPAREN)) {
            Expr *call = new_expr(EXPR_CALL, t->line, t->col);
            size_t cap = 4;
            call->text = xstrdup(e->text);
            free_expr(e);
            if (!p_match(p, TOK_RPAREN)) {
                call->items = (Expr **)xmalloc(cap * sizeof(Expr *));
                for (;;) {
                    if (call->nitems >= cap) {
                        cap *= 2;
                        call->items = (Expr **)xrealloc(
                            call->items, cap * sizeof(Expr *));
                    }
                    call->items[call->nitems++] = parse_expr(p);
                    if (!p_match(p, TOK_COMMA)) {
                        break;
                    }
                }
                p_expect(p, TOK_RPAREN, "')'");
            }
            e = call;
        } else if (t->kind == TOK_INC || t->kind == TOK_DEC) {
            Expr *u = new_expr(EXPR_UNARY, t->line, t->col);
            u->op = t->kind;
            u->is_postfix = 1;
            u->left = e;
            p_adv(p);
            e = u;
        } else {
            break;
        }
    }
    return e;
}

static Expr *parse_unary(Parser *p)
{
    const Token *t = p_cur(p);
    if (t->kind == TOK_PLUS || t->kind == TOK_MINUS || t->kind == TOK_BANG ||
        t->kind == TOK_TILDE || t->kind == TOK_INC || t->kind == TOK_DEC ||
        t->kind == TOK_AMP || t->kind == TOK_PIPE || t->kind == TOK_CARET) {
        Expr *u = new_expr(EXPR_UNARY, t->line, t->col);
        u->op = t->kind;
        u->is_postfix = 0;
        p_adv(p);
        u->left = parse_unary(p);
        return u;
    }
    return parse_postfix(p);
}

static int bin_prec(TokKind k)
{
    switch (k) {
    case TOK_OROR:
        return 1;
    case TOK_ANDAND:
        return 2;
    case TOK_PIPE:
        return 3;
    case TOK_CARET:
    case TOK_XNOR:
        return 4;
    case TOK_AMP:
        return 5;
    case TOK_EQEQ:
    case TOK_NEQ:
    case TOK_EQEQEQ:
    case TOK_NEQEQ:
        return 6;
    case TOK_LT:
    case TOK_LE:
    case TOK_GT:
    case TOK_GE:
        return 7;
    case TOK_SHL:
    case TOK_SHR:
        return 8;
    case TOK_PLUS:
    case TOK_MINUS:
        return 9;
    case TOK_STAR:
    case TOK_SLASH:
    case TOK_PERCENT:
        return 10;
    default:
        return 0;
    }
}

static Expr *parse_bin_prec(Parser *p, int min_prec)
{
    Expr *left = parse_unary(p);
    for (;;) {
        const Token *t = p_cur(p);
        int prec = bin_prec(t->kind);
        Expr *right;
        Expr *b;
        if (prec == 0 || prec < min_prec) {
            break;
        }
        p_adv(p);
        right = parse_bin_prec(p, prec + 1);
        b = new_expr(EXPR_BINARY, t->line, t->col);
        b->op = t->kind;
        b->left = left;
        b->right = right;
        left = b;
    }
    return left;
}

static Expr *parse_expr(Parser *p)
{
    Expr *e = parse_bin_prec(p, 1);
    if (p_match(p, TOK_QMARK)) {
        Expr *t = new_expr(EXPR_TERNARY, e->line, e->col);
        t->cond = e;
        t->left = parse_expr(p);
        p_expect(p, TOK_COLON, "':'");
        t->right = parse_expr(p);
        return t;
    }
    return e;
}

static int is_assign_op(TokKind k)
{
    return k == TOK_EQ || k == TOK_LE || k == TOK_PLUSEQ ||
           k == TOK_MINUSEQ || k == TOK_STAREQ || k == TOK_SLASHEQ ||
           k == TOK_PERCENTEQ || k == TOK_ANDEQ || k == TOK_OREQ ||
           k == TOK_XOREQ || k == TOK_SHLEQ || k == TOK_SHREQ;
}

/* Lookahead to detect a case label `<pat> [, <pat>]* :` or `default :`. */
static int is_case_label_ahead(const Parser *p)
{
    size_t i = p->pos;
    if (p->tokens[i].kind == TOK_DEFAULT) {
        return (i + 1 < p->ntokens && p->tokens[i + 1].kind == TOK_COLON);
    }
    for (;;) {
        TokKind k;
        if (i >= p->ntokens) {
            return 0;
        }
        k = p->tokens[i].kind;
        if (k != TOK_TER_LIT && k != TOK_VER_LIT && k != TOK_INT &&
            k != TOK_IDENT) {
            return 0;
        }
        i++;
        if (i >= p->ntokens) {
            return 0;
        }
        if (p->tokens[i].kind == TOK_COLON) {
            return 1;
        }
        if (p->tokens[i].kind == TOK_COMMA) {
            i++;
            continue;
        }
        return 0;
    }
}

static Stmt *parse_simple_assign_or_expr(Parser *p)
{
    const Token *t = p_cur(p);
    Expr *lhs = parse_unary(p);
    if (is_assign_op(p_cur(p)->kind)) {
        TokKind op = p_adv(p)->kind;
        Stmt *s = new_stmt(STMT_ASSIGN, t->line, t->col);
        s->lhs = lhs;
        s->assign_op = op;
        s->rhs = parse_expr(p);
        return s;
    } else {
        Stmt *s = new_stmt(STMT_EXPR, t->line, t->col);
        s->expr = lhs;
        return s;
    }
}

static int expr_has_wild(const Expr *e)
{
    size_t i;
    if (!e) {
        return 0;
    }
    if (e->kind == EXPR_TER_LIT || e->kind == EXPR_VER_LIT) {
        if (strchr(e->text, '?') != NULL) {
            return 1;
        }
    }
    if (expr_has_wild(e->left) || expr_has_wild(e->right) ||
        expr_has_wild(e->cond)) {
        return 1;
    }
    for (i = 0; i < e->nitems; i++) {
        if (expr_has_wild(e->items[i])) {
            return 1;
        }
    }
    return 0;
}

static Stmt *parse_block(Parser *p)
{
    const Token *t = p_expect(p, TOK_LBRACE, "'{'");
    Stmt *blk = new_stmt(STMT_BLOCK, t->line, t->col);
    size_t cap = 8;
    blk->stmts = (Stmt **)xmalloc(cap * sizeof(Stmt *));
    while (p_cur(p)->kind != TOK_RBRACE && p_cur(p)->kind != TOK_EOF) {
        if (blk->nstmts >= cap) {
            cap *= 2;
            blk->stmts = (Stmt **)xrealloc(blk->stmts, cap * sizeof(Stmt *));
        }
        blk->stmts[blk->nstmts++] = parse_stmt(p, 0);
    }
    p_expect(p, TOK_RBRACE, "'}'");
    return blk;
}

static Stmt *parse_case_stmt(Parser *p)
{
    const Token *t = p_expect(p, TOK_CASE, "'case'");
    Stmt *s = new_stmt(STMT_CASE, t->line, t->col);
    size_t arm_cap = 8;
    p_expect(p, TOK_LPAREN, "'('");
    s->expr = parse_expr(p);
    p_expect(p, TOK_RPAREN, "')'");
    p_expect(p, TOK_LBRACE, "'{'");

    s->arms = (CaseArm *)xmalloc(arm_cap * sizeof(CaseArm));
    while (p_cur(p)->kind != TOK_RBRACE && p_cur(p)->kind != TOK_EOF) {
        CaseArm arm;
        memset(&arm, 0, sizeof(arm));
        if (p_match(p, TOK_DEFAULT)) {
            arm.is_default = 1;
            p_expect(p, TOK_COLON, "':'");
        } else {
            size_t pat_cap = 4;
            arm.patterns = (Expr **)xmalloc(pat_cap * sizeof(Expr *));
            for (;;) {
                Expr *pat = parse_expr(p);
                if (expr_has_wild(pat)) {
                    s->case_has_wild = 1;
                }
                if (arm.npatterns >= pat_cap) {
                    pat_cap *= 2;
                    arm.patterns = (Expr **)xrealloc(
                        arm.patterns, pat_cap * sizeof(Expr *));
                }
                arm.patterns[arm.npatterns++] = pat;
                if (!p_match(p, TOK_COMMA)) {
                    break;
                }
            }
            p_expect(p, TOK_COLON, "':'");
        }

        if (p_cur(p)->kind == TOK_LBRACE) {
            arm.body = parse_block(p);
        } else {
            Stmt *blk = new_stmt(STMT_BLOCK, p_cur(p)->line, p_cur(p)->col);
            size_t cap = 4;
            blk->stmts = (Stmt **)xmalloc(cap * sizeof(Stmt *));
            while (p_cur(p)->kind != TOK_RBRACE &&
                   p_cur(p)->kind != TOK_EOF &&
                   !is_case_label_ahead(p)) {
                if (blk->nstmts >= cap) {
                    cap *= 2;
                    blk->stmts = (Stmt **)xrealloc(
                        blk->stmts, cap * sizeof(Stmt *));
                }
                blk->stmts[blk->nstmts++] = parse_stmt(p, 1);
            }
            arm.body = blk;
        }

        if (s->narms >= arm_cap) {
            arm_cap *= 2;
            s->arms = (CaseArm *)xrealloc(s->arms, arm_cap * sizeof(CaseArm));
        }
        s->arms[s->narms++] = arm;
    }
    p_expect(p, TOK_RBRACE, "'}'");
    return s;
}

static Stmt *parse_stmt(Parser *p, int in_case_arm)
{
    const Token *t = p_cur(p);
    (void)in_case_arm;

    if (t->kind == TOK_SEMI) {
        p_adv(p);
        return new_stmt(STMT_EMPTY, t->line, t->col);
    }
    if (t->kind == TOK_LBRACE) {
        return parse_block(p);
    }
    if (t->kind == TOK_CASE) {
        return parse_case_stmt(p);
    }
    if (p_match(p, TOK_IF)) {
        Stmt *s = new_stmt(STMT_IF, t->line, t->col);
        p_expect(p, TOK_LPAREN, "'('");
        s->cond = parse_expr(p);
        p_expect(p, TOK_RPAREN, "')'");
        s->then_stmt = parse_stmt(p, 0);
        if (p_match(p, TOK_ELSE)) {
            s->else_stmt = parse_stmt(p, 0);
        }
        return s;
    }
    if (p_match(p, TOK_FOR)) {
        Stmt *s = new_stmt(STMT_FOR, t->line, t->col);
        p_expect(p, TOK_LPAREN, "'('");
        if (p_cur(p)->kind != TOK_SEMI) {
            s->init_stmt = parse_simple_assign_or_expr(p);
        }
        p_expect(p, TOK_SEMI, "';'");
        if (p_cur(p)->kind != TOK_SEMI) {
            s->cond = parse_expr(p);
        }
        p_expect(p, TOK_SEMI, "';'");
        if (p_cur(p)->kind != TOK_RPAREN) {
            s->step_stmt = parse_simple_assign_or_expr(p);
        }
        p_expect(p, TOK_RPAREN, "')'");
        s->then_stmt = parse_stmt(p, 0);
        return s;
    }
    if (p_match(p, TOK_WHILE)) {
        Stmt *s = new_stmt(STMT_WHILE, t->line, t->col);
        p_expect(p, TOK_LPAREN, "'('");
        s->cond = parse_expr(p);
        p_expect(p, TOK_RPAREN, "')'");
        s->then_stmt = parse_stmt(p, 0);
        return s;
    }
    if (p_match(p, TOK_WAIT)) {
        Stmt *s = new_stmt(STMT_WAIT, t->line, t->col);
        s->expr = parse_expr(p);
        p_expect(p, TOK_SEMI, "';'");
        return s;
    }
    if (p_match(p, TOK_PRINTF)) {
        Stmt *s = new_stmt(STMT_PRINTF, t->line, t->col);
        const Token *fmt_tok;
        size_t cap = 4;
        p_expect(p, TOK_LPAREN, "'('");
        fmt_tok = p_expect(p, TOK_STR, "format string");
        s->fmt = xstrdup(fmt_tok->text);
        if (p_match(p, TOK_COMMA)) {
            s->args = (Expr **)xmalloc(cap * sizeof(Expr *));
            for (;;) {
                if (s->nargs >= cap) {
                    cap *= 2;
                    s->args = (Expr **)xrealloc(s->args, cap * sizeof(Expr *));
                }
                s->args[s->nargs++] = parse_expr(p);
                if (!p_match(p, TOK_COMMA)) {
                    break;
                }
            }
        }
        p_expect(p, TOK_RPAREN, "')'");
        p_expect(p, TOK_SEMI, "';'");
        return s;
    }
    if (p_match(p, TOK_FINISH)) {
        Stmt *s = new_stmt(STMT_FINISH, t->line, t->col);
        if (p_match(p, TOK_LPAREN)) {
            p_expect(p, TOK_RPAREN, "')'");
        }
        p_expect(p, TOK_SEMI, "';'");
        return s;
    }

    {
        Stmt *s = parse_simple_assign_or_expr(p);
        p_expect(p, TOK_SEMI, "';'");
        return s;
    }
}

static void parse_opt_range(Parser *p, int *has_range, long *msb, long *lsb)
{
    if (p_match(p, TOK_LBRACK)) {
        *has_range = 1;
        *msb = parse_const_int(p);
        p_expect(p, TOK_COLON, "':'");
        *lsb = parse_const_int(p);
        p_expect(p, TOK_RBRACK, "']'");
    } else {
        *has_range = 0;
        *msb = 0;
        *lsb = 0;
    }
}

static int calc_trit_width(int has_range, long msb, long lsb)
{
    long diff;
    if (!has_range) {
        return 1;
    }
    diff = msb >= lsb ? (msb - lsb) : (lsb - msb);
    return (int)(diff + 1);
}

static int is_port_kw(TokKind k)
{
    return k == TOK_IN || k == TOK_OUT || k == TOK_IO || k == TOK_INT_KW;
}

static void parse_port_list(Parser *p, Module *m)
{
    PortDir cur_dir = DIR_IN;
    DataKind cur_kind = DK_TERN;
    int cur_has_range = 0;
    long cur_msb = 0;
    long cur_lsb = 0;
    size_t port_cap = 8;

    m->port_indices = (size_t *)xmalloc(port_cap * sizeof(size_t));
    p_expect(p, TOK_LPAREN, "'('");
    if (p_match(p, TOK_RPAREN)) {
        return;
    }

    for (;;) {
        const Token *t = p_cur(p);
        Sym sym;
        const Token *name_tok;
        size_t idx;

        if (is_port_kw(t->kind)) {
            p_adv(p);
            if (t->kind == TOK_IN) {
                cur_dir = DIR_IN;
                cur_kind = DK_TERN;
            } else if (t->kind == TOK_OUT) {
                cur_dir = DIR_OUT;
                cur_kind = DK_TERN;
            } else if (t->kind == TOK_IO) {
                cur_dir = DIR_IO;
                cur_kind = DK_TERN;
            } else {
                cur_dir = DIR_IN;
                cur_kind = DK_INT;
            }
            parse_opt_range(p, &cur_has_range, &cur_msb, &cur_lsb);
        }

        name_tok = p_expect(p, TOK_IDENT, "port name");
        memset(&sym, 0, sizeof(sym));
        sym.name = xstrdup(name_tok->text);
        sym.dir = cur_dir;
        sym.kind = cur_kind;
        sym.has_range = cur_has_range;
        sym.msb = cur_msb;
        sym.lsb = cur_lsb;
        sym.trit_width = cur_kind == DK_TERN
                             ? calc_trit_width(cur_has_range, cur_msb, cur_lsb)
                             : 0;

        idx = add_sym(p, m, name_tok, sym);
        if (m->nports >= port_cap) {
            port_cap *= 2;
            m->port_indices = (size_t *)xrealloc(
                m->port_indices, port_cap * sizeof(size_t));
        }
        m->port_indices[m->nports++] = idx;

        if (!p_match(p, TOK_COMMA)) {
            break;
        }
    }
    p_expect(p, TOK_RPAREN, "')'");
}

static void parse_var_decl(Parser *p, Module *m)
{
    const Token *kw = p_adv(p);
    DataKind kind = (kw->kind == TOK_INT_KW) ? DK_INT : DK_TERN;
    int is_reg = (kw->kind == TOK_REG) ? 1 : 0;
    int has_range = 0;
    long msb = 0;
    long lsb = 0;

    parse_opt_range(p, &has_range, &msb, &lsb);

    for (;;) {
        const Token *name_tok = p_expect(p, TOK_IDENT, "variable name");
        Sym sym;
        memset(&sym, 0, sizeof(sym));
        sym.name = xstrdup(name_tok->text);
        sym.dir = DIR_NONE;
        sym.kind = kind;
        sym.is_reg = is_reg;
        sym.has_range = has_range;
        sym.msb = msb;
        sym.lsb = lsb;
        sym.trit_width = (kind == DK_TERN)
                             ? calc_trit_width(has_range, msb, lsb)
                             : 0;
        if (p_match(p, TOK_EQ)) {
            sym.init_expr = parse_expr(p);
        }
        add_sym(p, m, name_tok, sym);
        if (!p_match(p, TOK_COMMA)) {
            break;
        }
    }
    p_expect(p, TOK_SEMI, "';'");
}

static ModItem parse_always_item(Parser *p)
{
    ModItem item;
    memset(&item, 0, sizeof(item));
    item.kind = MOD_ALWAYS;
    p_expect(p, TOK_ALWAYS, "'always'");
    p_expect(p, TOK_AT, "'@'");
    p_expect(p, TOK_LPAREN, "'('");

    if (p_match(p, TOK_STAR)) {
        item.sens = (SensItem *)xcalloc(1, sizeof(SensItem));
        item.sens[0].is_star = 1;
        item.nsens = 1;
    } else {
        size_t cap = 4;
        item.sens = (SensItem *)xmalloc(cap * sizeof(SensItem));
        for (;;) {
            SensItem si;
            memset(&si, 0, sizeof(si));
            if (p_match(p, TOK_POSEDGE)) {
                si.is_posedge = 1;
            } else if (p_match(p, TOK_NEGEDGE)) {
                si.is_negedge = 1;
            }
            si.expr = parse_expr(p);
            if (item.nsens >= cap) {
                cap *= 2;
                item.sens = (SensItem *)xrealloc(
                    item.sens, cap * sizeof(SensItem));
            }
            item.sens[item.nsens++] = si;
            if (!p_match(p, TOK_COMMA) && !p_match(p, TOK_OR_KW)) {
                break;
            }
        }
    }

    p_expect(p, TOK_RPAREN, "')'");
    item.stmt = parse_stmt(p, 0);
    return item;
}

static ModItem parse_inst_item(Parser *p)
{
    ModItem item;
    const Token *chip_tok = p_expect(p, TOK_IDENT, "chip name");
    const Token *inst_tok = p_expect(p, TOK_IDENT, "instance name");
    size_t cap = 4;
    memset(&item, 0, sizeof(item));
    item.kind = MOD_INST;
    item.chip_name = xstrdup(chip_tok->text);
    item.inst_name = xstrdup(inst_tok->text);
    p_expect(p, TOK_LPAREN, "'('");

    if (!p_match(p, TOK_RPAREN)) {
        item.conns = (PortConn *)xmalloc(cap * sizeof(PortConn));
        for (;;) {
            PortConn pc;
            memset(&pc, 0, sizeof(pc));
            if (p_match(p, TOK_DOT)) {
                const Token *pt = p_expect(p, TOK_IDENT, "port name");
                pc.port_name = xstrdup(pt->text);
                p_expect(p, TOK_LPAREN, "'('");
                if (p_cur(p)->kind != TOK_RPAREN) {
                    pc.expr = parse_expr(p);
                }
                p_expect(p, TOK_RPAREN, "')'");
            } else {
                pc.expr = parse_expr(p);
            }
            if (item.nconns >= cap) {
                cap *= 2;
                item.conns = (PortConn *)xrealloc(
                    item.conns, cap * sizeof(PortConn));
            }
            item.conns[item.nconns++] = pc;
            if (!p_match(p, TOK_COMMA)) {
                break;
            }
        }
        p_expect(p, TOK_RPAREN, "')'");
    }
    p_expect(p, TOK_SEMI, "';'");
    return item;
}

static void parse_module_body(Parser *p, Module *m)
{
    p_expect(p, TOK_LBRACE, "'{'");
    while (p_cur(p)->kind != TOK_RBRACE && p_cur(p)->kind != TOK_EOF) {
        const Token *t = p_cur(p);
        if (t->kind == TOK_WIRE || t->kind == TOK_REG || t->kind == TOK_INT_KW) {
            parse_var_decl(p, m);
        } else if (t->kind == TOK_ALWAYS) {
            add_mod_item(m, parse_always_item(p));
        } else if (t->kind == TOK_INITIAL) {
            ModItem item;
            memset(&item, 0, sizeof(item));
            item.kind = MOD_INITIAL;
            p_adv(p);
            item.stmt = parse_stmt(p, 0);
            add_mod_item(m, item);
        } else if (t->kind == TOK_IDENT &&
                   p_peek(p, 1)->kind == TOK_IDENT &&
                   p_peek(p, 2)->kind == TOK_LPAREN) {
            add_mod_item(m, parse_inst_item(p));
        } else if (!m->is_main && t->kind == TOK_CASE) {
            ModItem item;
            memset(&item, 0, sizeof(item));
            item.kind = MOD_COMB_CASE;
            item.stmt = parse_case_stmt(p);
            add_mod_item(m, item);
        } else if (!m->is_main && t->kind == TOK_IF) {
            ModItem item;
            memset(&item, 0, sizeof(item));
            item.kind = MOD_COMB_IF;
            item.stmt = parse_stmt(p, 0);
            add_mod_item(m, item);
        } else if (!m->is_main && t->kind == TOK_ASSIGN) {
            ModItem item;
            memset(&item, 0, sizeof(item));
            item.kind = MOD_CONT_ASSIGN;
            p_adv(p);
            item.lhs = parse_unary(p);
            p_expect(p, TOK_EQ, "'='");
            item.rhs = parse_expr(p);
            p_expect(p, TOK_SEMI, "';'");
            add_mod_item(m, item);
        } else if (!m->is_main) {
            ModItem item;
            memset(&item, 0, sizeof(item));
            item.kind = MOD_CONT_ASSIGN;
            item.lhs = parse_unary(p);
            p_expect(p, TOK_EQ, "'='");
            item.rhs = parse_expr(p);
            p_expect(p, TOK_SEMI, "';'");
            add_mod_item(m, item);
        } else {
            ModItem item;
            memset(&item, 0, sizeof(item));
            item.kind = MOD_PROC_STMT;
            item.stmt = parse_stmt(p, 0);
            add_mod_item(m, item);
        }
    }
    p_expect(p, TOK_RBRACE, "'}'");
}

static Program parse_program(const char *filename, const Lexer *lx)
{
    Parser p;
    Program prog;
    p.filename = filename;
    p.tokens = lx->tokens;
    p.ntokens = lx->ntokens;
    p.pos = 0;

    memset(&prog, 0, sizeof(prog));

    while (p_cur(&p)->kind != TOK_EOF) {
        Module m;
        memset(&m, 0, sizeof(m));

        if (p_match(&p, TOK_CHIP)) {
            const Token *nt = p_expect(&p, TOK_IDENT, "chip name");
            m.name = xstrdup(nt->text);
            m.is_main = 0;
            parse_port_list(&p, &m);
            parse_module_body(&p, &m);
        } else if (p_match(&p, TOK_MAIN)) {
            m.name = xstrdup("main");
            m.is_main = 1;
            if (p_cur(&p)->kind == TOK_LPAREN) {
                parse_port_list(&p, &m);
            }
            parse_module_body(&p, &m);
        } else {
            parse_error(&p, p_cur(&p), "expected 'chip' or 'main', got '%s'",
                        p_cur(&p)->text);
        }

        if (prog.nmods >= prog.cap) {
            prog.cap = prog.cap ? prog.cap * 2 : 8;
            prog.mods = (Module *)xrealloc(prog.mods, prog.cap * sizeof(Module));
        }
        prog.mods[prog.nmods++] = m;
    }

    return prog;
}

/* =========================================================================
 * Semantic Analysis (reg inference & %t helper widths)
 * ========================================================================= */

static void mark_lvalue_reg(Module *m, const Expr *e)
{
    size_t i;
    if (!e) {
        return;
    }
    if (e->kind == EXPR_IDENT) {
        Sym *s = find_sym(m, e->text);
        if (s && s->kind == DK_TERN && s->dir != DIR_IN && s->dir != DIR_IO) {
            s->is_reg = 1;
        }
    } else if (e->kind == EXPR_INDEX || e->kind == EXPR_SLICE) {
        mark_lvalue_reg(m, e->left);
    } else if (e->kind == EXPR_CONCAT) {
        for (i = 0; i < e->nitems; i++) {
            mark_lvalue_reg(m, e->items[i]);
        }
    }
}

static int expr_trit_width(Module *m, const Expr *e)
{
    size_t i;
    if (!e) {
        return 1;
    }
    switch (e->kind) {
    case EXPR_IDENT: {
        Sym *s = find_sym(m, e->text);
        if (s && s->kind == DK_TERN) {
            return s->trit_width;
        }
        return 1;
    }
    case EXPR_TER_LIT:
        return e->trit_width > 0 ? e->trit_width : 1;
    case EXPR_INDEX:
        return 1;
    case EXPR_SLICE:
        if (e->right && e->cond &&
            e->right->kind == EXPR_INT && e->cond->kind == EXPR_INT) {
            long a = e->right->int_val;
            long b = e->cond->int_val;
            return (int)((a >= b ? a - b : b - a) + 1);
        }
        return 1;
    case EXPR_CONCAT: {
        int sum = 0;
        for (i = 0; i < e->nitems; i++) {
            sum += expr_trit_width(m, e->items[i]);
        }
        return sum > 0 ? sum : 1;
    }
    case EXPR_REPL:
        if (e->left && e->left->kind == EXPR_INT) {
            return (int)(e->left->int_val * expr_trit_width(m, e->right));
        }
        return 1;
    case EXPR_UNARY:
        return expr_trit_width(m, e->left);
    case EXPR_TERNARY: {
        int a = expr_trit_width(m, e->left);
        int b = expr_trit_width(m, e->right);
        return a > b ? a : b;
    }
    default:
        return 1;
    }
}

static void record_ter_str_width(Module *m, int w)
{
    size_t i;
    if (w <= 0) {
        w = 1;
    }
    for (i = 0; i < m->n_ter_str_widths; i++) {
        if (m->ter_str_widths[i] == w) {
            return;
        }
    }
    m->ter_str_widths = (int *)xrealloc(
        m->ter_str_widths, (m->n_ter_str_widths + 1) * sizeof(int));
    m->ter_str_widths[m->n_ter_str_widths++] = w;
}

static void scan_printf_widths(Module *m, const Stmt *s)
{
    const char *p = s->fmt;
    size_t arg_idx = 0;
    while (*p) {
        if (*p != '%') {
            if (*p == '\\' && p[1] != '\0') {
                p += 2;
            } else {
                p++;
            }
            continue;
        }
        p++;
        if (*p == '%') {
            p++;
            continue;
        }
        /* Flags */
        while (*p == '-' || *p == '+' || *p == ' ' || *p == '#' || *p == '0') {
            p++;
        }
        /* Width */
        while (isdigit((unsigned char)*p)) {
            p++;
        }
        /* Precision */
        if (*p == '.') {
            p++;
            while (isdigit((unsigned char)*p)) {
                p++;
            }
        }
        /* Length modifier */
        while (*p == 'l' || *p == 'h' || *p == 'z') {
            p++;
        }
        if (*p == 't') {
            int w = (arg_idx < s->nargs)
                        ? expr_trit_width(m, s->args[arg_idx])
                        : 1;
            record_ter_str_width(m, w);
        }
        if (*p != '\0') {
            p++;
        }
        arg_idx++;
    }
}

static void analyze_stmt(Module *m, const Stmt *s)
{
    size_t i;
    if (!s) {
        return;
    }
    switch (s->kind) {
    case STMT_BLOCK:
        for (i = 0; i < s->nstmts; i++) {
            analyze_stmt(m, s->stmts[i]);
        }
        break;
    case STMT_ASSIGN:
        mark_lvalue_reg(m, s->lhs);
        break;
    case STMT_EXPR:
        if (s->expr && s->expr->kind == EXPR_UNARY &&
            (s->expr->op == TOK_INC || s->expr->op == TOK_DEC)) {
            mark_lvalue_reg(m, s->expr->left);
        }
        break;
    case STMT_IF:
        analyze_stmt(m, s->then_stmt);
        analyze_stmt(m, s->else_stmt);
        break;
    case STMT_FOR:
        analyze_stmt(m, s->init_stmt);
        analyze_stmt(m, s->step_stmt);
        analyze_stmt(m, s->then_stmt);
        break;
    case STMT_WHILE:
        analyze_stmt(m, s->then_stmt);
        break;
    case STMT_CASE:
        for (i = 0; i < s->narms; i++) {
            analyze_stmt(m, s->arms[i].body);
        }
        break;
    case STMT_PRINTF:
        scan_printf_widths(m, s);
        break;
    default:
        break;
    }
}

static void analyze_module(Module *m)
{
    size_t i;
    for (i = 0; i < m->nsyms; i++) {
        if (m->syms[i].init_expr && m->syms[i].kind == DK_TERN &&
            m->syms[i].dir != DIR_IN && m->syms[i].dir != DIR_IO) {
            m->syms[i].is_reg = 1;
        }
    }
    for (i = 0; i < m->nitems; i++) {
        ModItem *it = &m->items[i];
        if (it->kind == MOD_ALWAYS || it->kind == MOD_INITIAL ||
            it->kind == MOD_COMB_CASE || it->kind == MOD_COMB_IF ||
            it->kind == MOD_PROC_STMT) {
            analyze_stmt(m, it->stmt);
        }
    }
}

/* =========================================================================
 * Verilog Code Emitter
 * ========================================================================= */

typedef struct {
    FILE *out;
    int indent;
} Emitter;

static void emit_indent(Emitter *em)
{
    int i;
    for (i = 0; i < em->indent; i++) {
        fputs("    ", em->out);
    }
}

static void emit_ter_lit(Emitter *em, const Expr *e)
{
    int len = (int)strlen(e->text);
    int w = e->trit_width > 0 ? e->trit_width : len;
    int i;
    fprintf(em->out, "%d'b", w * 2);
    for (i = len; i < w; i++) {
        fputs("00", em->out);
    }
    for (i = 0; i < len; i++) {
        char c = e->text[i];
        if (c == '0') {
            fputs("00", em->out);
        } else if (c == '+') {
            fputs("01", em->out);
        } else if (c == '-') {
            fputs("10", em->out);
        } else if (c == 'x' || c == 'X') {
            fputs("xx", em->out);
        } else if (c == 'z' || c == 'Z') {
            fputs("zz", em->out);
        } else if (c == '?') {
            fputs("??", em->out);
        } else {
            die("invalid trit digit '%c' in ternary literal", c);
        }
    }
}

static int is_ternary_base(Module *m, const Expr *e)
{
    if (!e) {
        return 0;
    }
    if (e->kind == EXPR_IDENT) {
        Sym *s = find_sym(m, e->text);
        if (s && s->kind == DK_INT) {
            return 0;
        }
        return 1;
    }
    return 1;
}

static const char *tok_op_str(TokKind op)
{
    switch (op) {
    case TOK_PLUS:    return "+";
    case TOK_MINUS:   return "-";
    case TOK_STAR:    return "*";
    case TOK_SLASH:   return "/";
    case TOK_PERCENT: return "%";
    case TOK_EQEQ:    return "==";
    case TOK_EQEQEQ:  return "===";
    case TOK_NEQ:     return "!=";
    case TOK_NEQEQ:   return "!==";
    case TOK_LT:      return "<";
    case TOK_LE:      return "<=";
    case TOK_GT:      return ">";
    case TOK_GE:      return ">=";
    case TOK_ANDAND:  return "&&";
    case TOK_OROR:    return "||";
    case TOK_AMP:     return "&";
    case TOK_PIPE:    return "|";
    case TOK_CARET:   return "^";
    case TOK_XNOR:    return "~^";
    case TOK_SHL:     return "<<";
    case TOK_SHR:     return ">>";
    case TOK_BANG:    return "!";
    case TOK_TILDE:   return "~";
    default:          return "?";
    }
}

static void emit_expr(Emitter *em, Module *m, const Expr *e);

static void emit_expr_paren(Emitter *em, Module *m, const Expr *e)
{
    if (e->kind == EXPR_BINARY || e->kind == EXPR_TERNARY) {
        fputc('(', em->out);
        emit_expr(em, m, e);
        fputc(')', em->out);
    } else {
        emit_expr(em, m, e);
    }
}

static void emit_expr(Emitter *em, Module *m, const Expr *e)
{
    size_t i;
    if (!e) {
        return;
    }
    switch (e->kind) {
    case EXPR_IDENT:
        fputs(e->text, em->out);
        break;
    case EXPR_INT:
        fputs(e->text, em->out);
        break;
    case EXPR_TER_LIT:
        emit_ter_lit(em, e);
        break;
    case EXPR_VER_LIT:
        fputs(e->text, em->out);
        break;
    case EXPR_STR:
        fprintf(em->out, "\"%s\"", e->text);
        break;
    case EXPR_TIME:
        fputs("$time", em->out);
        break;
    case EXPR_INDEX:
        emit_expr(em, m, e->left);
        fputc('[', em->out);
        if (is_ternary_base(m, e->left)) {
            if (e->right->kind == EXPR_INT) {
                long k = e->right->int_val;
                fprintf(em->out, "%ld:%ld", 2 * k + 1, 2 * k);
            } else {
                fputs("2*(", em->out);
                emit_expr(em, m, e->right);
                fputs(") +: 2", em->out);
            }
        } else {
            emit_expr(em, m, e->right);
        }
        fputc(']', em->out);
        break;
    case EXPR_SLICE:
        emit_expr(em, m, e->left);
        fputc('[', em->out);
        if (is_ternary_base(m, e->left) &&
            e->right->kind == EXPR_INT && e->cond->kind == EXPR_INT) {
            long a = e->right->int_val;
            long b = e->cond->int_val;
            if (a >= b) {
                fprintf(em->out, "%ld:%ld", 2 * a + 1, 2 * b);
            } else {
                fprintf(em->out, "%ld:%ld", 2 * a, 2 * b + 1);
            }
        } else if (is_ternary_base(m, e->left)) {
            fputs("2*(", em->out);
            emit_expr(em, m, e->right);
            fputs(")+1:2*(", em->out);
            emit_expr(em, m, e->cond);
            fputc(')', em->out);
        } else {
            emit_expr(em, m, e->right);
            fputc(':', em->out);
            emit_expr(em, m, e->cond);
        }
        fputc(']', em->out);
        break;
    case EXPR_CONCAT:
        fputc('{', em->out);
        for (i = 0; i < e->nitems; i++) {
            if (i > 0) {
                fputs(", ", em->out);
            }
            emit_expr(em, m, e->items[i]);
        }
        fputc('}', em->out);
        break;
    case EXPR_REPL:
        fputc('{', em->out);
        emit_expr(em, m, e->left);
        fputc('{', em->out);
        emit_expr(em, m, e->right);
        fputs("}}", em->out);
        break;
    case EXPR_UNARY:
        if (e->op == TOK_INC) {
            emit_expr(em, m, e->left);
            fputs(" + 1", em->out);
        } else if (e->op == TOK_DEC) {
            emit_expr(em, m, e->left);
            fputs(" - 1", em->out);
        } else {
            fputs(tok_op_str(e->op), em->out);
            emit_expr_paren(em, m, e->left);
        }
        break;
    case EXPR_BINARY:
        emit_expr_paren(em, m, e->left);
        fprintf(em->out, " %s ", tok_op_str(e->op));
        emit_expr_paren(em, m, e->right);
        break;
    case EXPR_TERNARY:
        emit_expr_paren(em, m, e->cond);
        fputs(" ? ", em->out);
        emit_expr(em, m, e->left);
        fputs(" : ", em->out);
        emit_expr(em, m, e->right);
        break;
    case EXPR_CALL:
        fputs(e->text, em->out);
        fputc('(', em->out);
        for (i = 0; i < e->nitems; i++) {
            if (i > 0) {
                fputs(", ", em->out);
            }
            emit_expr(em, m, e->items[i]);
        }
        fputc(')', em->out);
        break;
    }
}

static void emit_assign_inline(Emitter *em, Module *m, const Stmt *s)
{
    if (s->kind == STMT_ASSIGN) {
        emit_expr(em, m, s->lhs);
        if (s->assign_op == TOK_EQ) {
            fputs(" = ", em->out);
            emit_expr(em, m, s->rhs);
        } else if (s->assign_op == TOK_LE) {
            fputs(" <= ", em->out);
            emit_expr(em, m, s->rhs);
        } else {
            const char *op = "+";
            switch (s->assign_op) {
            case TOK_PLUSEQ:    op = "+";  break;
            case TOK_MINUSEQ:   op = "-";  break;
            case TOK_STAREQ:    op = "*";  break;
            case TOK_SLASHEQ:   op = "/";  break;
            case TOK_PERCENTEQ: op = "%";  break;
            case TOK_ANDEQ:     op = "&";  break;
            case TOK_OREQ:      op = "|";  break;
            case TOK_XOREQ:     op = "^";  break;
            case TOK_SHLEQ:     op = "<<"; break;
            case TOK_SHREQ:     op = ">>"; break;
            default: break;
            }
            fputs(" = ", em->out);
            emit_expr(em, m, s->lhs);
            fprintf(em->out, " %s ", op);
            emit_expr_paren(em, m, s->rhs);
        }
    } else if (s->kind == STMT_EXPR && s->expr) {
        if (s->expr->kind == EXPR_UNARY &&
            (s->expr->op == TOK_INC || s->expr->op == TOK_DEC)) {
            emit_expr(em, m, s->expr->left);
            fprintf(em->out, " = ");
            emit_expr(em, m, s->expr->left);
            fprintf(em->out, " %s 1", s->expr->op == TOK_INC ? "+" : "-");
        } else {
            emit_expr(em, m, s->expr);
        }
    }
}

static int ends_with_newline_escape(const char *s)
{
    size_t len = strlen(s);
    size_t bs = 0;
    if (len < 2 || s[len - 1] != 'n') {
        return 0;
    }
    while (len >= 2 + bs && s[len - 2 - bs] == '\\') {
        bs++;
    }
    return (bs % 2) == 1;
}

static void emit_printf_stmt(Emitter *em, Module *m, const Stmt *s)
{
    int use_display = ends_with_newline_escape(s->fmt);
    size_t fmt_len = strlen(s->fmt);
    size_t end_pos = use_display ? fmt_len - 2 : fmt_len;
    StrBuf out_fmt;
    size_t i = 0;
    size_t arg_idx = 0;
    int *wrap_w = (int *)xcalloc(s->nargs ? s->nargs : 1, sizeof(int));

    sb_init(&out_fmt);
    while (i < end_pos) {
        if (s->fmt[i] == '\\' && i + 1 < end_pos) {
            sb_putc(&out_fmt, s->fmt[i]);
            sb_putc(&out_fmt, s->fmt[i + 1]);
            i += 2;
            continue;
        }
        if (s->fmt[i] != '%') {
            sb_putc(&out_fmt, s->fmt[i]);
            i++;
            continue;
        }
        i++;
        if (i < end_pos && s->fmt[i] == '%') {
            sb_puts(&out_fmt, "%%");
            i++;
            continue;
        }
        {
            StrBuf mods;
            int has_mods = 0;
            char conv;
            sb_init(&mods);
            while (i < end_pos &&
                   (s->fmt[i] == '-' || s->fmt[i] == '+' ||
                    s->fmt[i] == ' ' || s->fmt[i] == '#' ||
                    s->fmt[i] == '0')) {
                sb_putc(&mods, s->fmt[i]);
                has_mods = 1;
                i++;
            }
            while (i < end_pos && isdigit((unsigned char)s->fmt[i])) {
                sb_putc(&mods, s->fmt[i]);
                has_mods = 1;
                i++;
            }
            if (i < end_pos && s->fmt[i] == '.') {
                sb_putc(&mods, s->fmt[i]);
                has_mods = 1;
                i++;
                while (i < end_pos && isdigit((unsigned char)s->fmt[i])) {
                    sb_putc(&mods, s->fmt[i]);
                    i++;
                }
            }
            while (i < end_pos &&
                   (s->fmt[i] == 'l' || s->fmt[i] == 'h' || s->fmt[i] == 'z')) {
                i++;
            }
            conv = (i < end_pos) ? s->fmt[i++] : '\0';
            if (conv == 't') {
                int w = (arg_idx < s->nargs)
                            ? expr_trit_width(m, s->args[arg_idx])
                            : 1;
                if (arg_idx < s->nargs) {
                    wrap_w[arg_idx] = w;
                }
                sb_puts(&out_fmt, "%s");
            } else if (conv == 'd' || conv == 'i' || conv == 'u') {
                sb_putc(&out_fmt, '%');
                if (has_mods) {
                    sb_puts(&out_fmt, mods.data);
                } else {
                    sb_putc(&out_fmt, '0');
                }
                sb_putc(&out_fmt, 'd');
            } else if (conv == 'x' || conv == 'X') {
                sb_putc(&out_fmt, '%');
                if (has_mods) {
                    sb_puts(&out_fmt, mods.data);
                } else {
                    sb_putc(&out_fmt, '0');
                }
                sb_putc(&out_fmt, 'h');
            } else if (conv == 'o') {
                sb_putc(&out_fmt, '%');
                if (has_mods) {
                    sb_puts(&out_fmt, mods.data);
                } else {
                    sb_putc(&out_fmt, '0');
                }
                sb_putc(&out_fmt, 'o');
            } else if (conv != '\0') {
                sb_putc(&out_fmt, '%');
                if (has_mods) {
                    sb_puts(&out_fmt, mods.data);
                }
                sb_putc(&out_fmt, conv);
            }
            sb_free(&mods);
            arg_idx++;
        }
    }

    emit_indent(em);
    fprintf(em->out, "%s(\"%s\"", use_display ? "$display" : "$write",
            out_fmt.data);
    for (i = 0; i < s->nargs; i++) {
        fputs(", ", em->out);
        if (wrap_w[i] > 0) {
            fprintf(em->out, "_ter_str_%d(", wrap_w[i]);
            emit_expr(em, m, s->args[i]);
            fputc(')', em->out);
        } else {
            emit_expr(em, m, s->args[i]);
        }
    }
    fputs(");\n", em->out);

    sb_free(&out_fmt);
    free(wrap_w);
}

static void emit_stmt(Emitter *em, Module *m, const Stmt *s);

static void emit_stmt_as_block_body(Emitter *em, Module *m, const Stmt *s)
{
    size_t i;
    if (!s) {
        return;
    }
    if (s->kind == STMT_BLOCK) {
        for (i = 0; i < s->nstmts; i++) {
            emit_stmt(em, m, s->stmts[i]);
        }
    } else {
        emit_stmt(em, m, s);
    }
}

static void emit_stmt(Emitter *em, Module *m, const Stmt *s)
{
    size_t i, j;
    if (!s) {
        return;
    }
    switch (s->kind) {
    case STMT_EMPTY:
        emit_indent(em);
        fputs(";\n", em->out);
        break;
    case STMT_BLOCK:
        emit_indent(em);
        fputs("begin\n", em->out);
        em->indent++;
        for (i = 0; i < s->nstmts; i++) {
            emit_stmt(em, m, s->stmts[i]);
        }
        em->indent--;
        emit_indent(em);
        fputs("end\n", em->out);
        break;
    case STMT_ASSIGN:
    case STMT_EXPR:
        emit_indent(em);
        emit_assign_inline(em, m, s);
        fputs(";\n", em->out);
        break;
    case STMT_IF: {
        const Stmt *cur = s;
        emit_indent(em);
        for (;;) {
            fputs("if (", em->out);
            emit_expr(em, m, cur->cond);
            fputs(") begin\n", em->out);
            em->indent++;
            emit_stmt_as_block_body(em, m, cur->then_stmt);
            em->indent--;
            emit_indent(em);
            if (!cur->else_stmt) {
                fputs("end\n", em->out);
                break;
            }
            if (cur->else_stmt->kind == STMT_IF) {
                fputs("end else ", em->out);
                cur = cur->else_stmt;
            } else {
                fputs("end else begin\n", em->out);
                em->indent++;
                emit_stmt_as_block_body(em, m, cur->else_stmt);
                em->indent--;
                emit_indent(em);
                fputs("end\n", em->out);
                break;
            }
        }
        break;
    }
    case STMT_FOR:
        emit_indent(em);
        fputs("for (", em->out);
        if (s->init_stmt) {
            emit_assign_inline(em, m, s->init_stmt);
        }
        fputs("; ", em->out);
        if (s->cond) {
            emit_expr(em, m, s->cond);
        }
        fputs("; ", em->out);
        if (s->step_stmt) {
            emit_assign_inline(em, m, s->step_stmt);
        }
        fputs(") begin\n", em->out);
        em->indent++;
        emit_stmt_as_block_body(em, m, s->then_stmt);
        em->indent--;
        emit_indent(em);
        fputs("end\n", em->out);
        break;
    case STMT_WHILE:
        emit_indent(em);
        fputs("while (", em->out);
        emit_expr(em, m, s->cond);
        fputs(") begin\n", em->out);
        em->indent++;
        emit_stmt_as_block_body(em, m, s->then_stmt);
        em->indent--;
        emit_indent(em);
        fputs("end\n", em->out);
        break;
    case STMT_CASE:
        emit_indent(em);
        fprintf(em->out, "%s (", s->case_has_wild ? "casez" : "case");
        emit_expr(em, m, s->expr);
        fputs(")\n", em->out);
        em->indent++;
        for (i = 0; i < s->narms; i++) {
            const CaseArm *arm = &s->arms[i];
            emit_indent(em);
            if (arm->is_default) {
                fputs("default", em->out);
            } else {
                for (j = 0; j < arm->npatterns; j++) {
                    if (j > 0) {
                        fputs(", ", em->out);
                    }
                    emit_expr(em, m, arm->patterns[j]);
                }
            }
            if (arm->body && arm->body->kind == STMT_BLOCK &&
                arm->body->nstmts == 1) {
                fputs(": ", em->out);
                /* Emit single statement inline after ':' */
                {
                    int saved = em->indent;
                    em->indent = 0;
                    emit_stmt(em, m, arm->body->stmts[0]);
                    em->indent = saved;
                }
            } else {
                fputs(": begin\n", em->out);
                em->indent++;
                emit_stmt_as_block_body(em, m, arm->body);
                em->indent--;
                emit_indent(em);
                fputs("end\n", em->out);
            }
        }
        em->indent--;
        emit_indent(em);
        fputs("endcase\n", em->out);
        break;
    case STMT_WAIT:
        emit_indent(em);
        if (s->expr->kind == EXPR_INT) {
            fprintf(em->out, "#%s;\n", s->expr->text);
        } else {
            fputs("#(", em->out);
            emit_expr(em, m, s->expr);
            fputs(");\n", em->out);
        }
        break;
    case STMT_PRINTF:
        emit_printf_stmt(em, m, s);
        break;
    case STMT_FINISH:
        emit_indent(em);
        fputs("$finish;\n", em->out);
        break;
    }
}

static void emit_tern_range(Emitter *em, const Sym *s)
{
    if (!s->has_range) {
        fputs("[1:0]", em->out);
    } else if (s->msb >= s->lsb) {
        fprintf(em->out, "[%ld:%ld]", 2 * s->msb + 1, 2 * s->lsb);
    } else {
        fprintf(em->out, "[%ld:%ld]", 2 * s->msb, 2 * s->lsb + 1);
    }
}

static void emit_ter_str_helper(Emitter *em, int w)
{
    int bits = w * 2;
    int chars = w * 8;
    emit_indent(em);
    fprintf(em->out, "function [%d:0] _ter_str_%d;\n", chars - 1, w);
    em->indent++;
    emit_indent(em);
    fprintf(em->out, "input [%d:0] v;\n", bits - 1);
    emit_indent(em);
    fputs("integer _k;\n", em->out);
    emit_indent(em);
    fprintf(em->out, "reg [%d:0] _tmp;\n", bits - 1);
    emit_indent(em);
    fputs("reg [7:0] _ch;\n", em->out);
    emit_indent(em);
    fputs("begin\n", em->out);
    em->indent++;
    emit_indent(em);
    fputs("_tmp = v;\n", em->out);
    emit_indent(em);
    fprintf(em->out, "_ter_str_%d = 0;\n", w);
    emit_indent(em);
    fprintf(em->out, "for (_k = 0; _k < %d; _k = _k + 1) begin\n", w);
    em->indent++;
    emit_indent(em);
    fputs("case (_tmp[1:0])\n", em->out);
    em->indent++;
    emit_indent(em);
    fputs("2'b00: _ch = \"0\";\n", em->out);
    emit_indent(em);
    fputs("2'b01: _ch = \"+\";\n", em->out);
    emit_indent(em);
    fputs("2'b10: _ch = \"-\";\n", em->out);
    emit_indent(em);
    fputs("default: _ch = \"x\";\n", em->out);
    em->indent--;
    emit_indent(em);
    fputs("endcase\n", em->out);
    emit_indent(em);
    fprintf(em->out, "_ter_str_%d = _ter_str_%d | (_ch << (8 * _k));\n", w, w);
    emit_indent(em);
    fputs("_tmp = _tmp >> 2;\n", em->out);
    em->indent--;
    emit_indent(em);
    fputs("end\n", em->out);
    em->indent--;
    emit_indent(em);
    fputs("end\n", em->out);
    em->indent--;
    emit_indent(em);
    fputs("endfunction\n\n", em->out);
}

static void emit_module(Emitter *em, Module *m)
{
    size_t i, j;
    int has_proc = 0;
    int has_init_vals = 0;

    fprintf(em->out, "module %s", m->name);
    if (m->nports > 0) {
        fputc('(', em->out);
        for (i = 0; i < m->nports; i++) {
            if (i > 0) {
                fputs(", ", em->out);
            }
            fputs(m->syms[m->port_indices[i]].name, em->out);
        }
        fputc(')', em->out);
    }
    fputs(";\n", em->out);

    em->indent = 1;

    /* Emit port and local declarations */
    for (i = 0; i < m->nsyms; i++) {
        const Sym *s = &m->syms[i];
        if (s->init_expr) {
            has_init_vals = 1;
        }
        if (s->dir != DIR_NONE) {
            const char *dir_kw = "input";
            if (s->dir == DIR_OUT) {
                dir_kw = "output";
            } else if (s->dir == DIR_IO) {
                dir_kw = "inout";
            }
            emit_indent(em);
            if (s->kind == DK_INT) {
                if (s->has_range) {
                    fprintf(em->out, "%s [%ld:%ld] %s;\n", dir_kw,
                            s->msb, s->lsb, s->name);
                } else {
                    fprintf(em->out, "%s [31:0] %s;\n", dir_kw, s->name);
                }
            } else {
                fprintf(em->out, "%s ", dir_kw);
                emit_tern_range(em, s);
                fprintf(em->out, " %s;\n", s->name);
                if (s->is_reg) {
                    emit_indent(em);
                    fputs("reg ", em->out);
                    emit_tern_range(em, s);
                    fprintf(em->out, " %s;\n", s->name);
                }
            }
        } else {
            emit_indent(em);
            if (s->kind == DK_INT) {
                fprintf(em->out, "integer %s;\n", s->name);
            } else {
                fprintf(em->out, "%s ", s->is_reg ? "reg" : "wire");
                emit_tern_range(em, s);
                fprintf(em->out, " %s;\n", s->name);
            }
        }
    }

    if (m->nsyms > 0) {
        fputc('\n', em->out);
    }

    /* Emit ternary string formatting helpers if %t was used */
    for (i = 0; i < m->n_ter_str_widths; i++) {
        emit_ter_str_helper(em, m->ter_str_widths[i]);
    }

    /* Emit structural / concurrent module items */
    for (i = 0; i < m->nitems; i++) {
        const ModItem *it = &m->items[i];
        if (it->kind == MOD_INST) {
            emit_indent(em);
            fprintf(em->out, "%s %s(", it->chip_name, it->inst_name);
            for (j = 0; j < it->nconns; j++) {
                if (j > 0) {
                    fputs(", ", em->out);
                }
                if (it->conns[j].port_name) {
                    fprintf(em->out, ".%s(", it->conns[j].port_name);
                    if (it->conns[j].expr) {
                        emit_expr(em, m, it->conns[j].expr);
                    }
                    fputc(')', em->out);
                } else {
                    emit_expr(em, m, it->conns[j].expr);
                }
            }
            fputs(");\n", em->out);
        } else if (it->kind == MOD_CONT_ASSIGN) {
            emit_indent(em);
            fputs("assign ", em->out);
            emit_expr(em, m, it->lhs);
            fputs(" = ", em->out);
            emit_expr(em, m, it->rhs);
            fputs(";\n", em->out);
        } else if (it->kind == MOD_ALWAYS) {
            emit_indent(em);
            fputs("always @(", em->out);
            for (j = 0; j < it->nsens; j++) {
                if (j > 0) {
                    fputs(" or ", em->out);
                }
                if (it->sens[j].is_star) {
                    fputc('*', em->out);
                } else {
                    if (it->sens[j].is_posedge) {
                        fputs("posedge ", em->out);
                    } else if (it->sens[j].is_negedge) {
                        fputs("negedge ", em->out);
                    }
                    emit_expr(em, m, it->sens[j].expr);
                }
            }
            fputs(") begin\n", em->out);
            em->indent++;
            emit_stmt_as_block_body(em, m, it->stmt);
            em->indent--;
            emit_indent(em);
            fputs("end\n", em->out);
        } else if (it->kind == MOD_INITIAL) {
            emit_indent(em);
            fputs("initial begin\n", em->out);
            em->indent++;
            emit_stmt_as_block_body(em, m, it->stmt);
            em->indent--;
            emit_indent(em);
            fputs("end\n", em->out);
        } else if (it->kind == MOD_COMB_CASE || it->kind == MOD_COMB_IF) {
            emit_indent(em);
            fputs("always @(*) begin\n", em->out);
            em->indent++;
            emit_stmt(em, m, it->stmt);
            em->indent--;
            emit_indent(em);
            fputs("end\n", em->out);
        } else if (it->kind == MOD_PROC_STMT) {
            has_proc = 1;
        }
    }

    /* Emit implicit initial block for main procedural code or var inits */
    if (has_proc || has_init_vals) {
        emit_indent(em);
        fputs("initial begin\n", em->out);
        em->indent++;
        for (i = 0; i < m->nsyms; i++) {
            if (m->syms[i].init_expr) {
                emit_indent(em);
                fprintf(em->out, "%s = ", m->syms[i].name);
                emit_expr(em, m, m->syms[i].init_expr);
                fputs(";\n", em->out);
            }
        }
        for (i = 0; i < m->nitems; i++) {
            if (m->items[i].kind == MOD_PROC_STMT) {
                emit_stmt(em, m, m->items[i].stmt);
            }
        }
        em->indent--;
        emit_indent(em);
        fputs("end\n", em->out);
    }

    em->indent = 0;
    fputs("endmodule\n\n", em->out);
}

static void emit_program(FILE *out, Program *prog)
{
    Emitter em;
    size_t i;
    em.out = out;
    em.indent = 0;

    fputs("/* Generated by chip2v (BCT encoding: 2'b00 = 0, 2'b01 = +, 2'b10 = -) */\n",
          out);
    fputs("`timescale 1ns/1ps\n\n", out);

    for (i = 0; i < prog->nmods; i++) {
        analyze_module(&prog->mods[i]);
        emit_module(&em, &prog->mods[i]);
    }
}

/* =========================================================================
 * CLI Driver
 * ========================================================================= */

static void usage(const char *progname)
{
    fprintf(stderr, "Usage: %s [-o output.v] [input.chip | -]\n", progname);
}

int main(int argc, char *argv[])
{
    const char *in_path = NULL;
    const char *out_path = NULL;
    FILE *in_fp = stdin;
    FILE *out_fp = stdout;
    char *src;
    Lexer lx;
    Program prog;
    int i;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            usage(argv[0]);
            return 0;
        } else if (strcmp(argv[i], "-o") == 0) {
            if (i + 1 >= argc) {
                usage(argv[0]);
                return 1;
            }
            out_path = argv[++i];
        } else if (!in_path) {
            in_path = argv[i];
        } else {
            usage(argv[0]);
            return 1;
        }
    }

    if (in_path && strcmp(in_path, "-") != 0) {
        in_fp = fopen(in_path, "rb");
        if (!in_fp) {
            die("cannot open '%s': %s", in_path, strerror(errno));
        }
    } else {
        in_path = "<stdin>";
    }

    if (out_path && strcmp(out_path, "-") != 0) {
        out_fp = fopen(out_path, "wb");
        if (!out_fp) {
            if (in_fp != stdin) {
                fclose(in_fp);
            }
            die("cannot open '%s': %s", out_path, strerror(errno));
        }
    }

    src = read_entire_stream(in_fp);
    if (in_fp != stdin) {
        fclose(in_fp);
    }

    tokenize(&lx, in_path, src);
    prog = parse_program(in_path, &lx);
    emit_program(out_fp, &prog);

    if (out_fp != stdout) {
        if (fclose(out_fp) != 0) {
            die("error writing '%s': %s", out_path, strerror(errno));
        }
    }

    free_program(&prog);
    free_lexer(&lx);
    free(src);
    return 0;
}
