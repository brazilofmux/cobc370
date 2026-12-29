/* cobc -- a COBOL cross-compiler for MVS 3.8j, slice 0.
 *
 * Reads fixed-format COBOL on the Mac and emits S/370 assembler source, which
 * is assembled and link-edited on the guest. The compiler never runs on MVS.
 *
 * Accepts, so far: the divisions, and a PROCEDURE DIVISION containing
 * DISPLAY of a nonnumeric literal and STOP RUN. Anything else is a diagnostic
 * naming the limit rather than silence.
 *
 * Nothing in SYS1.COBLIB is ever referenced. The runtime is ours: COBDISP and
 * COBTERM are emitted as a COBRT CSECT alongside the program, and they reach
 * the operating system directly through the QSAM macros (OPEN/PUT/CLOSE), the
 * same access-method path IKFCBL00 itself uses for file I/O. SYS1.MACLIB is
 * used for those macros, which is the OS interface, not IBM's COBOL runtime.
 *
 * Runtime calling convention -- ours, but deliberately the OS one, so that
 * COBOL CALL can use it unchanged later:
 *   R1  -> parameter list, high-order bit set on the last entry
 *   R13 -> caller's save area;  R14 return;  R15 entry / return code
 *   COBDISP parameter list:  A(text), A(halfword length)
 *
 *   cc -O2 -o cobc370 cobc370.c
 *   ./cobc370 prog.cbl -o prog.asm
 */
#include <setjmp.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include "picture.h"

/* -DMVS370: the compiler itself runs on MVS 3.8j (docs/PORT-PLAN.md).
 * Files are DD statements there, not paths, and the host is EBCDIC. */
#ifdef MVS370
#ifndef HOST_EBCDIC
#define HOST_EBCDIC
#endif
/* POSIX's, not ISO C's, and not libc370's -- COPY REPLACING wants its
 * operands matched without regard to case. */
#define strncasecmp cobc_strncasecmp
static int cobc_strncasecmp(const char *a, const char *b, size_t n)
{
    for (; n; a++, b++, n--) {
        int d = toupper((unsigned char)*a) - toupper((unsigned char)*b);
        if (d) return d;
        if (!*a) break;
    }
    return 0;
}
#endif

#define MAXLINE 256
/* 1 NUC 1,2 puts a nonnumeric literal at 1 through 120 characters, so a token
 * has to be able to hold one -- with room for the terminator and for a word
 * that runs long enough to be worth diagnosing rather than silently cutting. */
#define MAXTOK  132

/* ---- source reader: fixed format ------------------------------------- */
/* cols 1-6 sequence, 7 indicator, 8-72 code, 73-80 sequence. A '*' or '/'
 * in column 7 makes the line a comment. */

typedef struct {
    FILE *fp;
    char  buf[MAXLINE];
    char *p;            /* cursor within the current line's code area */
    int   line;
    int   cont;         /* this line carries a hyphen in the indicator area */
    const char *name;
    /* COPY ... REPLACING: the copybook with the replacing done, read from
     * here instead of from fp. */
    struct CopyLine *mem;
    int   nmem, imem, last_line;
} Src;

/* A line of library text, columns 8 to 72. */
typedef struct CopyLine { char *text; int line, cont, debug; } CopyLine;

/* COPY nests: the source being read, and the sources it was copied into. The
 * copybook is found on the -I directories, then beside the program. */
#define MAXCOPY 4
static Src copy_stack[MAXCOPY];
static int copy_depth;
static const char *copy_dirs[16];
static int ncopy_dirs;
#ifndef MVS370
static char src_dir[512];               /* a path notion; MVS has DDs instead */
#endif

static void die(const char *msg);
static void limit(const char *msg);

/* Statement text -- MOVE and DISPLAY literals, GO TO DEPENDING names, the
 * pending DC lines -- lives in one append-only pool rather than in per-slot
 * buffers sized for the worst case. The worst case made the statement table
 * alone 7.9MB of BSS, which an MVS 3.8j region cannot hold; the pool holds
 * what the program actually says. */
#define MAXPOOL (1u << 20)
static char strpool[MAXPOOL];
static unsigned npool;

static const char *pool_str(const char *s, int len)
{
    if (npool + (unsigned)len + 1 > MAXPOOL) die("literal pool exhausted");
    char *p = strpool + npool;
    memcpy(p, s, (size_t)len);
    p[len] = 0;
    npool += (unsigned)len + 1;
    return p;
}

/* ---- COPY REPLACING (X-3) ----------------------------------------------
 * The library text and each operand before a BY are taken as text-words, and
 * an operand matches a run of whole text-words, whatever the spacing and the
 * line ends between them. A separator comma or semicolon counts as a space,
 * except to an operand that is nothing else. What a match puts in is not
 * looked at again. */
#define MAXREP 16
enum { TW_WORD, TW_SEP, TW_LIT, TW_PIC };
typedef struct {
    char *text;             /* a literal without its quotation marks */
    int   kind, glued;      /* glued: no space before it */
    int   l1, c1, l2, c2;   /* from, and to just past */
} TextWord;
typedef struct { TextWord *w; int n, cap; } TextWords;
typedef struct { TextWords from; const char *to; } CopyPair;

static void *copy_alloc(void *p, size_t n)
{
    p = realloc(p, n ? n : 1);
    if (!p) limit("not enough storage for COPY REPLACING");
    return p;
}

static int copy_break(char c) { return !c || strchr(" ()'\":<>=", c) != NULL; }

/* The text-words of n lines. */
static void text_words(const CopyLine *ln, int n, TextWords *out)
{
    int l = 0, c = 0, pic = 0, glued = 0;
    out->w = NULL; out->n = out->cap = 0;
    while (l < n) {
        const char *t = ln[l].text;
        if (!t[c]) { l++; c = 0; glued = 0; continue; }
        if (t[c] == ' ') { c++; glued = 0; continue; }
        TextWord w; memset(&w, 0, sizeof w);
        w.l1 = l; w.c1 = c; w.glued = glued; w.kind = TW_WORD;
        size_t cap = 64, k = 0;
        char *b = copy_alloc(NULL, cap);
        char q = t[c];
#define PUTW(ch) do { if (k + 2 > cap) b = copy_alloc(b, cap *= 2); b[k++] = (ch); } while (0)
        if (q == '\'' || q == '"') {
            w.kind = TW_LIT; c++;
            for (;;) {
                t = ln[l].text;
                if (!t[c]) {                    /* continued, or never closed */
                    if (l + 1 >= n || !ln[l + 1].cont) break;
                    l++; t = ln[l].text; c = 0;
                    while (t[c] == ' ') c++;
                    if (t[c] == '\'' || t[c] == '"') c++;
                    continue;
                }
                if (t[c] == q && t[c + 1] == q) { PUTW(q); c += 2; continue; }
                if (t[c] == q) { c++; break; }
                PUTW(t[c]); c++;
            }
        } else if ((q == ',' || q == ';') && (t[c + 1] == ' ' || !t[c + 1])) {
            w.kind = TW_SEP; PUTW(q); c++;
        } else if (pic == 1 && strncasecmp(t + c, "IS ", 3)) {
            /* A PICTURE character-string is one, parentheses and all. */
            w.kind = TW_PIC;
            while (t[c] && t[c] != ' ' && !(strchr(".,;", t[c]) && (t[c + 1] == ' ' || !t[c + 1]))) { PUTW(t[c]); c++; }
            if (!k) { PUTW(t[c]); c++; w.kind = TW_WORD; }
            pic = 0;
        } else if (strchr("():<>=.,;", q)) {
            PUTW(q); c++;
            if (q == '.' && isdigit((unsigned char)t[c]))
                while (isalnum((unsigned char)t[c]) || t[c] == '-') { PUTW(t[c]); c++; }
        } else {
            for (;;) {
                t = ln[l].text;
                if (!t[c] && l + 1 < n && ln[l + 1].cont) {     /* the word goes on */
                    l++; c = 0;
                    while (ln[l].text[c] == ' ') c++;
                    continue;
                }
                if (copy_break(t[c])) break;
                if (strchr(".,;", t[c]) && !(k && isdigit((unsigned char)b[k - 1]) && isdigit((unsigned char)t[c + 1]))) break;
                PUTW(t[c]); c++;
            }
        }
        b[k] = 0;
        if (w.kind == TW_WORD) {
            if (!strcasecmp(b, "PIC") || !strcasecmp(b, "PICTURE")) pic = 1;
            else if (strcasecmp(b, "IS")) pic = 0;
        }
#undef PUTW
        w.text = b; w.l2 = l; w.c2 = c;
        if (out->n == out->cap) {
            out->cap = out->cap ? out->cap * 2 : 32;
            out->w = copy_alloc(out->w, (size_t)out->cap * sizeof *out->w);
        }
        out->w[out->n++] = w;
        glued = 1;
    }
}

/* If the operand matches the library text from word i, the word after the
 * match; else 0. */
static int copy_match(const TextWords *lib, int i, const TextWords *op)
{
    int j = i, k = 0, only_sep = 1;
    for (int m = 0; m < op->n; m++) if (op->w[m].kind != TW_SEP) only_sep = 0;
    if (only_sep) return lib->w[i].kind == TW_SEP && !strcmp(lib->w[i].text, op->w[0].text) ? i + 1 : 0;
    if (lib->w[i].kind == TW_SEP) return 0;
    for (;;) {
        while (k < op->n && op->w[k].kind == TW_SEP) k++;
        if (k == op->n) return j;
        while (j < lib->n && lib->w[j].kind == TW_SEP) j++;
        if (j == lib->n) return 0;
        const TextWord *a = &lib->w[j], *b = &op->w[k];
        if ((a->kind == TW_LIT) != (b->kind == TW_LIT)) return 0;
        if (a->kind == TW_LIT) { if (strcmp(a->text, b->text)) return 0; k++; }
        else if (!strcasecmp(a->text, b->text)) k++;
        else if (a->kind == TW_PIC && b->kind == TW_WORD) {
            /* ==X(5)==, with no PIC before it to say what it is. */
            const char *t = a->text;
            int m = k;
            for (; m < op->n && *t && (m == k || op->w[m].glued); m++) {
                size_t len = strlen(op->w[m].text);
                if (strncasecmp(t, op->w[m].text, len)) return 0;
                t += len;
            }
            if (*t) return 0;
            k = m;
        } else return 0;
        j++;
    }
}

static struct { char *b; size_t n, cap; int line, cont; Src *s; int cap_mem; } cout;

static void cout_add(const char *t, size_t n)
{
    if (cout.n + n + 1 > cout.cap) cout.b = copy_alloc(cout.b, cout.cap = (cout.n + n + 1) * 2);
    memcpy(cout.b + cout.n, t, n);
    cout.n += n; cout.b[cout.n] = 0;
}

/* The line built, as one line or, past what the reader holds, several, broken
 * at spaces outside literals. */
static void cout_flush(int line, int cont)
{
    enum { ROOM = MAXLINE - 16 };
    char *t = cout.b;
    int first = 1;
    if (!cout.n) cout_add("", 0);
    t = cout.b;
    for (;;) {
        size_t n = strlen(t), cut = n;
        size_t room = first ? ROOM : ROOM - 4;
        if (n > room) {
            char q = 0;
            cut = 0;
            for (size_t i = 0; i < room; i++) {
                if (q) { if (t[i] == q) q = 0; }
                else if (t[i] == '\'' || t[i] == '"') q = t[i];
                else if (t[i] == ' ') cut = i;
            }
            if (!cut || strspn(t, " ") >= cut) die("COPY REPLACING made a line that cannot be broken");
        }
        Src *s = cout.s;
        if (s->nmem == cout.cap_mem) {
            cout.cap_mem = cout.cap_mem ? cout.cap_mem * 2 : 64;
            s->mem = copy_alloc(s->mem, (size_t)cout.cap_mem * sizeof *s->mem);
        }
        CopyLine *o = &s->mem[s->nmem++];
        o->text = copy_alloc(NULL, cut + 5);
        snprintf(o->text, cut + 5, "%s%.*s", first ? "" : "    ", (int)cut, t);
        o->line = cout.line; o->cont = first && cout.cont;
        if (cut == n) break;
        t += cut; while (*t == ' ') t++;
        first = 0;
        if (!*t) break;
    }
    cout.n = 0; cout.b[0] = 0; cout.line = line; cout.cont = cont;
}

/* Read the copybook at s->fp and leave it in s->mem with the pairs applied.
 * A debugging line takes part in the matching as if it had no D (X-4), and
 * what is left of it is then the comment it is without DEBUGGING MODE. */
static void copy_replace(Src *s, CopyPair *rep, int nrep)
{
    CopyLine *ln = NULL;
    int n = 0, cap = 0, line = 0;
    char buf[MAXLINE];
    while (fgets(buf, sizeof buf, s->fp)) {
        line++;
        size_t k = strlen(buf);
        while (k && (buf[k-1] == '\n' || buf[k-1] == '\r')) buf[--k] = 0;
        if (k < 8 || buf[6] == '*' || buf[6] == '/') continue;
        if (k > 72) { buf[72] = 0; k = 72; }
        int cont = buf[6] == '-';
        if (cont && n) {
            /* A literal still open runs to column 72; a word ends at its last
             * character. */
            char q = 0, *t = ln[n - 1].text;
            size_t e = strlen(t);
            for (size_t i = 0; i < e; i++) {
                if (q) { if (t[i] == q) q = 0; }
                else if (t[i] == '\'' || t[i] == '"') q = t[i];
            }
            if (q) { t = ln[n - 1].text = copy_alloc(t, 66); while (e < 65) t[e++] = ' '; t[e] = 0; }
            else while (e && t[e - 1] == ' ') t[--e] = 0;
        }
        if (n == cap) { cap = cap ? cap * 2 : 64; ln = copy_alloc(ln, (size_t)cap * sizeof *ln); }
        ln[n].text = copy_alloc(NULL, k - 7 + 1);
        strcpy(ln[n].text, buf + 7);
        ln[n].line = line; ln[n].cont = cont;
        ln[n].debug = buf[6] == 'D' || buf[6] == 'd';
        n++;
    }
    s->last_line = line;
    s->mem = copy_alloc(NULL, 1); s->nmem = s->imem = 0;
    if (!n) return;

    TextWords lib;
    text_words(ln, n, &lib);
    cout.n = 0; cout.s = s; cout.cap_mem = 0;
    cout.line = ln[0].line; cout.cont = ln[0].cont;
    cout_add("", 0);
    int l = 0, c = 0;                           /* copied up to here */
    for (int i = 0; i <= lib.n; ) {
        int e = 0, k = 0, tl, tc;
        if (i < lib.n) {
            for (k = 0; k < nrep && !e; k++) e = copy_match(&lib, i, &rep[k].from);
            if (!e) { i++; continue; }
            tl = lib.w[i].l1; tc = lib.w[i].c1;
        } else { tl = n - 1; tc = (int)strlen(ln[n - 1].text); }
        for (; l < tl; l++, c = 0) {
            if (!ln[l].debug) cout_add(ln[l].text + c, strlen(ln[l].text + c));
            cout_flush(ln[l + 1].line, ln[l + 1].cont);
        }
        if (tc > c && !ln[l].debug) cout_add(ln[l].text + c, (size_t)(tc - c));
        c = tc;
        if (i == lib.n) break;
        if (!ln[l].debug) {
            if (lib.w[i].kind == TW_SEP) cout_add(" ", 1);  /* it was one itself */
            cout_add(rep[k - 1].to, strlen(rep[k - 1].to));
        }
        l = lib.w[e - 1].l2; c = lib.w[e - 1].c2;
        i = e;
    }
    cout_flush(0, 0);
    for (int i = 0; i < lib.n; i++) free(lib.w[i].text);
    free(lib.w);
    for (int i = 0; i < n; i++) free(ln[i].text);
    free(ln);
}

static void copy_close(Src *s)
{
    for (int i = 0; i < s->nmem; i++) free(s->mem[i].text);
    free(s->mem);
    fclose(s->fp);
}

static int card_no;              /* lines read from any file: IBM's card numbers */

/* Set while the Identification Division's comment-entries are read. A
 * comment-entry is "any combination of characters" on one or more lines
 * (II-2), so a line with area A blank belongs to the entry before it and
 * is not tokenized: a quotation mark or the word DATA in it means nothing.
 * A division header is the exception, for a program that writes one in
 * area B. */
static int comment_entries;

static int division_header(const char *p)
{
    static const char *const d[] = { "ENVIRONMENT", "DATA", "PROCEDURE", 0 };
    while (*p == ' ') p++;
    for (int i = 0; d[i]; i++) {
        size_t n = strlen(d[i]);
        if (strncasecmp(p, d[i], n) || p[n] != ' ') continue;
        const char *q = p + n;
        while (*q == ' ') q++;
        if (!strncasecmp(q, "DIVISION", 8)) return 1;
    }
    return 0;
}

/* The next line into s->buf, cut at column 72 unless a COPY REPLACING made it. */
static int src_line(Src *s)
{
    if (s->mem) {
        int at = s->imem < s->nmem ? s->mem[s->imem].line : s->last_line;
        if (at > s->line) { card_no += at - s->line; s->line = at; }
        if (s->imem == s->nmem) return 0;
        const CopyLine *m = &s->mem[s->imem++];
        snprintf(s->buf, sizeof s->buf, "      %c%s", m->cont ? '-' : ' ', m->text);
        return 1;
    }
    if (!fgets(s->buf, sizeof s->buf, s->fp)) return 0;
    s->line++;
    card_no++;
    size_t n = strlen(s->buf);
    while (n && (s->buf[n-1] == '\n' || s->buf[n-1] == '\r')) s->buf[--n] = 0;
    if (n > 72) s->buf[72] = 0;
    return 1;
}

static int src_fill(Src *s)
{
    for (;;) {
        if (!src_line(s)) return 0;
        size_t n = strlen(s->buf);
        if (n < 7) continue;                       /* blank or short: skip */
        /* A D in the indicator area is a debugging line. Debug is the null
         * level here, so those lines are comments -- I-106, without
         * WITH DEBUGGING MODE. */
        if (s->buf[6] == '*' || s->buf[6] == '/' || s->buf[6] == 'D' || s->buf[6] == 'd') continue;
        s->cont = (s->buf[6] == '-');
        s->p = s->buf + 7;                         /* code starts col 8 */
        int blank = 1;
        for (char *q = s->p; *q; q++) if (!isspace((unsigned char)*q)) blank = 0;
        if (blank) continue;
        if (comment_entries && !strncmp(s->p, "    ", 4) && !division_header(s->p))
            continue;
        /* EJECT and SKIP1/2/3 are listing control: IBM's compiler takes them
         * anywhere a card can go and they affect only the page the listing
         * prints on, which this compiler does not produce. Consumed here
         * rather than in the parsers, because a word the parsers do not know
         * means something different in each of them -- in the DATA DIVISION
         * it read as an entry with no level number, in the PROCEDURE DIVISION
         * as an unimplemented verb. Reported by Ed Liss on H390-MVS. */
        {
            char *q = s->p, w[8]; int wi = 0;
            while (*q == ' ') q++;
            while (wi < 7 && isalnum((unsigned char)*q)) w[wi++] = (char)toupper((unsigned char)*q++);
            w[wi] = 0;
            while (*q == ' ') q++;
            if (*q == '.') q++;
            while (*q == ' ') q++;
            if (!*q && (!strcmp(w, "EJECT") || !strcmp(w, "SKIP1") ||
                        !strcmp(w, "SKIP2") || !strcmp(w, "SKIP3")))
                continue;
        }
        return 1;
    }
}

/* ---- tokenizer -------------------------------------------------------- */
/* COBOL words, and '.' as a distinct token. Case-insensitive; folded up. */

typedef struct {
    char text[MAXTOK];
    int  len;           /* significant for literals */
    int  literal;       /* nonzero if this token was a quoted literal */
    int  line;
    int  col;           /* 1-based column of its first character */
    int  card;          /* IBM's card number: every line read, copybooks too */
    int  eof;
} Tok;

static Src src;
static Tok tok;

/* Parentheses are separators in the PROCEDURE DIVISION, but part of the word
 * in a PICTURE -- S9(7)V99 has to survive as one token. So the word scanner
 * only breaks on them once the procedure division has started. */
static int lex_parens;

/* A PICTURE character-string is one word even when it contains a period --
 * PIC 9(2).99 must survive whole. The scanner cannot tell that from the
 * characters alone: a ')' before a decimal point is legal in a picture and
 * nowhere else. So the parser says when a picture is coming. */
static int lex_picture;

/* SPECIAL-NAMES clauses that change how every PICTURE and numeric literal is
 * read. CURRENCY SIGN names the character that stands where '$' stands in the
 * standard's own examples; DECIMAL-POINT IS COMMA exchanges the roles of the
 * period and the comma in pictures and in numeric literals. Both are Nucleus
 * level 1. */
static char currency_sym = '$';
static int  decimal_is_comma;

/* Host character to EBCDIC (CP037), for the one byte a CURRENCY SIGN puts in
 * an ED pattern. Printable ASCII only; the standard forbids everything else.
 * A build on MVS itself reads EBCDIC source, so there the translation is the
 * identity -- see docs/PORT-PLAN.md. */
static unsigned char host_ebcdic(char c)
{
#ifdef HOST_EBCDIC
    return (unsigned char)c;
#else
    static const unsigned char t[95] = {
        0x40,0x5A,0x7F,0x7B,0x5B,0x6C,0x50,0x7D,0x4D,0x5D,0x5C,0x4E,0x6B,0x60,0x4B,0x61,
        0xF0,0xF1,0xF2,0xF3,0xF4,0xF5,0xF6,0xF7,0xF8,0xF9,0x7A,0x5E,0x4C,0x7E,0x6E,0x6F,
        0x7C,0xC1,0xC2,0xC3,0xC4,0xC5,0xC6,0xC7,0xC8,0xC9,0xD1,0xD2,0xD3,0xD4,0xD5,0xD6,
        0xD7,0xD8,0xD9,0xE2,0xE3,0xE4,0xE5,0xE6,0xE7,0xE8,0xE9,0xBA,0xE0,0xBB,0xB0,0x6D,
        0x79,0x81,0x82,0x83,0x84,0x85,0x86,0x87,0x88,0x89,0x91,0x92,0x93,0x94,0x95,0x96,
        0x97,0x98,0x99,0xA2,0xA3,0xA4,0xA5,0xA6,0xA7,0xA8,0xA9,0xC0,0x4F,0xD0,0xA1 };
    unsigned char u = (unsigned char)c;
    return (u >= 0x20 && u <= 0x7E) ? t[u - 0x20] : 0x40;
#endif
}

/* And back: an ED pattern's insertion byte as the host character, for an
 * alphanumeric-edited image built at compile time. */
static char host_from_ebcdic(unsigned char e)
{
#ifdef HOST_EBCDIC
    return (char)e;
#else
    for (int c = 0x20; c <= 0x7E; c++) if (host_ebcdic((char)c) == e) return (char)c;
    return ' ';
#endif
}

/* Move a nonnumeric literal onto its continuation line, or return 0 if the
 * next line is not one. I-106, 5.8.2.2: a hyphen in the indicator area, area A
 * blank, and -- because the literal has no closing quotation mark yet -- the
 * first nonblank character in area B must be a quotation mark, with the
 * literal resuming at the character after it. */
static int lit_continue(Src *s)
{
    if (!src_line(s)) return 0;
    size_t n = strlen(s->buf);
    if (n < 12 || s->buf[6] != '-') return 0;
    for (size_t k = 7; k < 11 && k < n; k++)
        if (s->buf[k] != ' ') return 0;            /* area A must be blank */
    char *q = s->buf + 11;                         /* area B starts at col 12 */
    while (*q == ' ') q++;
    if (*q != '"' && *q != '\'') return 0;
    s->cont = 1;
    s->p = q + 1;
    return 1;
}

/* The line is exhausted in the middle of a word or a numeric literal. If the
 * next line is a continuation line -- hyphen in the indicator area, area A
 * blank -- the word goes on from the first nonblank character in area B, with
 * nothing between (I-106, 5.8.2.2). Otherwise the word ends here, and the line
 * just read is left ready for the scanner exactly as src_fill would leave it:
 * this is level 2 of the Nucleus, where level 1 continues only nonnumeric
 * literals. */
static int word_continue(Src *s)
{
    if (!src_fill(s)) return 0;
    if (!s->cont) return 0;
    for (int k = 7; k < 11 && s->buf[k]; k++)
        if (s->buf[k] != ' ') return 0;            /* area A must be blank */
    s->p = s->buf + 11;
    while (*s->p == ' ') s->p++;
    return 1;
}

/* An error while a sentence or a data entry is being parsed is reported and
 * parsing goes on at the next period, so a program with several mistakes
 * gets them all in one compile, the way FCOBOL's listing has them (John
 * Pratt asked). The statement or entry that failed is dropped; what
 * follows may complain about a name it would have declared, which is the
 * price every compiler pays. Nothing is generated once anything failed.
 * Outside those two loops -- the other divisions, resolution, code
 * generation -- an error is still the end. */
/* Error recovery jumps back to the loop that reads entries or sentences.
 * On Win64 MinGW's longjmp unwinds the stack through the system's
 * exception tables (RtlUnwind), and that failed now and then with a
 * segmentation fault from die() back to parse_data_division -- 11 runs in
 * 50 of one test on CI, each stopping after the first message. GCC's
 * builtin pair restores the stack and frame pointers itself, with no
 * unwinding; the compiler keeps nothing in registers across it. */
#if defined(_WIN32) && defined(__GNUC__)
typedef void *recover_buf[5];
#define RECOVER_SET(b)  __builtin_setjmp(b)
#define RECOVER_JUMP(b) __builtin_longjmp((b), 1)
#else
typedef jmp_buf recover_buf;
#define RECOVER_SET(b)  setjmp(b)
#define RECOVER_JUMP(b) longjmp((b), 1)
#endif
static recover_buf recover_jb;
static int recovering, nerrors;
#define MAXERRORS 30

/* The return code is the worst severity reported, on IKFCBL00's scale
 * (measured on TK5): 4 for a W-level message, the program as written; 8
 * for a C-level one, where the compiler made something of a doubtful
 * entry -- generated, but COBUCLG's COND=(5,LT,COB) does not link it; 12
 * for an E-level error, nothing generated; 16 for a D-level one, no
 * compile at all: a table of the compiler's own is full, the source or
 * the output is not to be had, or the compiler fails inside. */
#define RC_WARN  4
#define RC_COND  8
#define RC_ERROR 12
#define RC_TERM  16
static int max_rc;

/* While code is generated the parse is over and tok is at the end of the
 * source; an error there belongs to the statement being generated. */
static int gen_line;
static int cur_line(void) { return gen_line ? gen_line : tok.line ? tok.line : src.line; }

static void diag_at(int rc, const char *what, int line, const char *msg)
{
    fprintf(stderr, "%s:%d: %s: %s\n", src.name, line, what, msg);
    if (max_rc < rc) max_rc = rc;
}
static void warn(const char *msg) { diag_at(RC_WARN, "warning", cur_line(), msg); }
static void warn_at(int line, const char *msg) { diag_at(RC_WARN, "warning", line, msg); }
static void caution_at(int line, const char *msg) { diag_at(RC_COND, "caution", line, msg); }

static void die(const char *msg)
{
    fprintf(stderr, "%s:%d: %s\n", src.name, cur_line(), msg);
    if (!strncmp(msg, "internal:", 9)) exit(RC_TERM);
    if (recovering) {
        nerrors++;
        if (nerrors < MAXERRORS) RECOVER_JUMP(recover_jb);
        fprintf(stderr, "%s: too many errors\n", src.name);
    }
    exit(RC_ERROR);
}

/* An error that needs no recovery, the parse being in step: counted, and
 * the compile goes on. */
static void error_at(int line, const char *msg)
{
    fprintf(stderr, "%s:%d: %s\n", src.name, line, msg);
    nerrors++;
}

/* An error found after the parse has moved on from the line it is about. */
static void die_at(int line, const char *msg)
{
    tok.line = line;
    die(msg);
}

/* A table of the compiler's own is full: not the program's fault, and no
 * recovery, since what follows would be missing what did not fit. */
static void limit(const char *msg)
{
    fprintf(stderr, "%s:%d: %s: a limit of this compiler\n", src.name, cur_line(), msg);
    exit(RC_TERM);
}

static int is(const char *w);
static void next(void);
static int is_numeric_literal(const char *t);

/* After an error: past the rest of the sentence or entry. */
static void skip_to_period(void)
{
    while (!tok.eof && !is(".")) next();
    if (is(".")) next();
}

/* COBOL lets a comma or semicolon stand in for a space between operands --
 * OPEN INPUT A, B and DISPLAY X, Y both appear in the corpus. It is a separator
 * only when a space follows it, which is exactly what keeps the commas inside
 * PIC ZZZ,ZZ9.99 and PIC ---,---,--9 part of the picture. */
static int sep_punct(const char *p)
{
    if (*p != ',' && *p != ';') return 0;
    return p[1] == 0 || isspace((unsigned char)p[1]);
}

/* IBM's floating-point literal, mantissa E exponent -- 1.5E+00, -2.5E-03 --
 * which IKFCBL00 requires for a non-integer VALUE on COMP-1/COMP-2 and takes
 * in expressions. It is rewritten here as the plain decimal it denotes, so
 * nothing downstream has to know: 1.0E+03 is 1000, 5.0E-01 is 0.5. */
static void float_lit_normalize(char *t, int *len)
{
    const char *p = t; int neg = 0;
    if (*p == '+' || *p == '-') { neg = (*p == '-'); p++; }
    const char *e = strchr(p, 'E');
    if (!e || e == p) return;
    for (const char *q = p; q < e; q++) if (!isdigit((unsigned char)*q) && *q != '.') return;
    const char *x = e + 1; int eneg = 0;
    if (*x == '+' || *x == '-') { eneg = (*x == '-'); x++; }
    if (!*x) return;
    for (const char *q = x; *q; q++) if (!isdigit((unsigned char)*q)) return;
    int ex = atoi(x); if (eneg) ex = -ex;
    char digs[MAXTOK]; int nd = 0, scale = 0, seen_dot = 0;
    for (const char *q = p; q < e; q++) {
        if (*q == '.') { seen_dot = 1; continue; }
        digs[nd++] = *q; if (seen_dot) scale++;
    }
    digs[nd] = 0;
    if (nd == 0) return;
    scale -= ex;                                   /* the point moves ex places right */
    char out[MAXTOK * 2]; int o = 0;
    if (neg) out[o++] = '-';
    if (scale <= 0) {
        memcpy(out + o, digs, (size_t)nd); o += nd;
        for (int k = 0; k < -scale; k++) out[o++] = '0';
    } else if (scale >= nd) {
        out[o++] = '0'; out[o++] = '.';
        for (int k = 0; k < scale - nd; k++) out[o++] = '0';
        memcpy(out + o, digs, (size_t)nd); o += nd;
    } else {
        memcpy(out + o, digs, (size_t)(nd - scale)); o += nd - scale;
        out[o++] = '.';
        memcpy(out + o, digs + nd - scale, (size_t)scale); o += scale;
    }
    out[o] = 0;
    if (o >= MAXTOK) die("a floating-point literal too long once written out");
    memcpy(t, out, (size_t)o + 1); *len = o;
}

static void scan_token(void);
static void copy_statement(void);

/* The scanner the parser sees: the raw one, with COPY taken out. A COPY
 * statement is read and its copybook opened here, and the first token the
 * parser gets after COPY is the first token of the copybook. */
static int copy_opened;   /* the token next() just gave began a copybook */

static int after_period;   /* the token before this one was a period */

static void next(void)
{
    after_period = !tok.literal && !strcmp(tok.text, ".");
    scan_token();
    copy_opened = 0;
    while (!tok.eof && !tok.literal && !lex_picture && !strcmp(tok.text, "COPY")) {
        copy_statement();
        scan_token();
        copy_opened = 1;
    }
    /* A numeric literal has at most 18 digits (I-4.2.3.2), as an item does;
     * a longer one used to go through, its high-order digits dropped. */
    if (!tok.eof && !tok.literal && !lex_picture && is_numeric_literal(tok.text)) {
        int nd = 0;
        for (const char *p = tok.text; *p; p++) if (isdigit((unsigned char)*p)) nd++;
        if (nd > 18) error_at(tok.line, "a numeric literal has at most 18 digits");
    }
    /* A nonnumeric literal has at most 120 characters (I-4.2.3.2). The token
     * holds a little more, so that a long one is reported rather than cut. */
    if (!tok.eof && tok.literal && tok.len > 120)
        error_at(tok.line, "nonnumeric literal too long -- the standard's limit is "
                 "120 characters");
}

static void scan_token(void)
{
    tok.eof = 0;
    for (;;) {
        if (!src.p || !*src.p) {
            if (!src_fill(&src)) {
                if (copy_depth > 0) {
                    /* end of a copybook: back to the source it was copied into */
                    copy_close(&src);
                    src = copy_stack[--copy_depth];
                    continue;
                }
                tok.eof = 1; tok.text[0]=0; return;
            }
            /* A hyphen joins the first nonblank in area B to the last nonblank
             * of the line before it, with no space between. Reaching here means
             * the previous token already ended, so this is a word or a numeric
             * literal being continued -- level 2 of the Nucleus, where level 1
             * allows only a nonnumeric literal to be broken across lines. */
            if (src.cont)
                die("continuation of a word or a numeric literal is not "
                    "implemented; only a nonnumeric literal may be continued");
        }
        while (*src.p && (isspace((unsigned char)*src.p) || sep_punct(src.p))) src.p++;
        if (*src.p) break;
    }
    tok.line = src.line;
    tok.col = (int)(src.p - src.buf) + 1;
    tok.card = card_no;
    tok.literal = 0;
    /* A period immediately followed by a digit begins a numeric literal:
     * "the decimal point must not be the rightmost character" is the only
     * placement rule, so .1 is legal. A period used as a separator is always
     * followed by a space, so the two cannot be confused. */
    if (*src.p == '.' && (decimal_is_comma || !isdigit((unsigned char)src.p[1]))) {
        src.p++; strcpy(tok.text, "."); tok.len = 1; return;
    }
    if (*src.p == '(' || *src.p == ')') {
        tok.text[0] = *src.p++; tok.text[1] = 0; tok.len = 1; return;
    }
    if (*src.p == '\'' || *src.p == '"') {
        /* Nonnumeric literal. A doubled quote is one quote character; a period
           inside a literal does not end the sentence. */
        char q = *src.p++;
        int i = 0;
        for (;;) {
            if (!*src.p) {
                /* "All spaces at the end of the continued line are considered
                 * part of the literal" -- the line runs to margin R whether or
                 * not the file carries the blanks, so pad to column 72 before
                 * moving on. */
                int col = (int)(src.p - src.buf);
                while (col++ < 72) {
                    if (i >= MAXTOK - 1)
                        die("nonnumeric literal too long -- the standard's "
                            "limit is 120 characters");
                    tok.text[i++] = ' ';
                }
                if (!lit_continue(&src))
                    die("unterminated literal: a continuation line needs a "
                        "hyphen in column 7, a blank area A, and a quotation "
                        "mark as the first nonblank character in area B");
                continue;
            }
            if (*src.p == q) {
                if (*(src.p + 1) == q) { src.p += 2; }
                else { src.p++; break; }
            } else { src.p++; }
            if (i >= MAXTOK - 1)
                die("nonnumeric literal too long -- the standard's limit is "
                    "120 characters");
            tok.text[i++] = *(src.p - 1);
        }
        tok.text[i] = 0; tok.len = i; tok.literal = 1;
        return;
    }
    int i = 0;
    for (;;) {
        if (!*src.p || isspace((unsigned char)*src.p)) {
            /* The word ends -- unless nothing but blanks remain on the line
             * and the next line continues it. */
            const char *q = src.p;
            while (*q && isspace((unsigned char)*q)) q++;
            if (*q || i == 0 || !word_continue(&src)) break;
            continue;
        }
        if (sep_punct(src.p)) break;
        if (lex_parens && !lex_picture && (*src.p == '(' || *src.p == ')')) break;
        if (*src.p == '.') {
            /* A period is a decimal point only when it sits between digits;
               otherwise it ends the sentence. Inside a PICTURE the rule is the
               standard's own: the period is a separator only when a space
               follows it, so PIC 9(2).99 and PIC -.9(18) stay one word. */
            if (lex_picture) {
                char nx = *(src.p + 1);
                if (!nx || isspace((unsigned char)nx)) break;
            } else if (decimal_is_comma
                       || !(isdigit((unsigned char)*(src.p + 1))
                            && (i == 0 || isdigit((unsigned char)tok.text[i-1])
                                || (i == 1 && (tok.text[0] == '+' || tok.text[0] == '-')))))
                break;   /* a decimal point: leading, as in .1 or -.5, or between digits */
        }
        if (decimal_is_comma && !lex_picture && *src.p == ','
            && isdigit((unsigned char)*(src.p + 1))
            && i > 0 && isdigit((unsigned char)tok.text[i-1])) {
            /* DECIMAL-POINT IS COMMA: a comma between digits is the decimal
             * point. It is stored as the period so that nothing downstream
             * has to know -- every place that scales a literal looks for '.'.
             * A comma followed by a space is still a separator, and never
             * reaches here. */
            tok.text[i++] = '.';
            src.p++;
            continue;
        }
        if (i >= MAXTOK - 1) die("word too long");
        tok.text[i++] = (char)toupper((unsigned char)*src.p);
        src.p++;
    }
    tok.text[i] = 0; tok.len = i;
    float_lit_normalize(tok.text, &tok.len);
}

/* A keyword or operator is never quoted: '-' is a literal, not a minus, and
 * IF C = '-' followed by a statement must not read on as an expression. */
static int is(const char *w) { return !tok.literal && strcmp(tok.text, w) == 0; }

/* The words that end a list of names inside a data description. */
static int is_data_clause(void)
{
    static const char *w[] = {
        "PIC", "PICTURE", "VALUE", "REDEFINES", "OCCURS", "USAGE", "COMP",
        "COMP-3", "COMPUTATIONAL", "COMPUTATIONAL-3", "DISPLAY", "INDEX",
        "SYNC", "SYNCHRONIZED", "JUST", "JUSTIFIED", "SIGN", "BLANK",
        "ASCENDING", "DESCENDING", "INDEXED", "DEPENDING", "TIMES", "KEY",
        "RENAMES", "IS", 0
    };
    for (int i = 0; w[i]; i++) if (is(w[i])) return 1;
    return 0;
}

/* pic_analyse with the SPECIAL-NAMES substitutions applied on the way in and
 * undone on the way out. The picture module itself knows only the standard's
 * own spellings: '$' for the currency symbol, '.' for the decimal point and ','
 * for the insertion comma. A program that says otherwise has its picture
 * rewritten into those spellings here, and the ED pattern that comes back has
 * the bytes exchanged again -- so the printed result carries the program's
 * character and the arithmetic is unaffected. */
static int analyse_picture(const char *pic, PicInfo *pi)
{
    char p[PIC_MAXITEM * 4];
    snprintf(p, sizeof p, "%s", pic);
    for (char *q = p; *q; q++) {
        char c = (char)toupper((unsigned char)*q);
        if (currency_sym != '$' && c == currency_sym) *q = '$';
        else if (decimal_is_comma && *q == '.') *q = ',';
        else if (decimal_is_comma && *q == ',') *q = '.';
    }
    int rc = pic_analyse(p, pi);
    if (rc < 0) return rc;
    for (int k = 0; k < pi->masklen; k++) {
        unsigned char m = pi->mask[k];
        if (m == 0x5B && currency_sym != '$') pi->mask[k] = host_ebcdic(currency_sym);
        else if (decimal_is_comma && m == 0x4B) pi->mask[k] = 0x6B;
        else if (decimal_is_comma && m == 0x6B) pi->mask[k] = 0x4B;
    }
    return 0;
}

/* Step past PIC / PICTURE [IS] and leave the character-string in tok. */
static void next_pic(void)
{
    lex_picture = 1;
    next();
    if (is("IS")) next();
    lex_picture = 0;
}

static void expect(const char *w)
{
    if (!is(w)) {
        char m[128];
        snprintf(m, sizeof m, "expected %s, found '%s'", w, tok.text[0] ? tok.text : "end of file");
        die(m);
    }
    next();
}

/* ---- emitter ---------------------------------------------------------- */
/* Assembler F source: name in col 1, operation col 10, operands col 16. */

static FILE *out;

/* ---- code blocks -------------------------------------------------------
 * Procedure code is addressed a block at a time: R12 is the base of the
 * block the program is in, and every paragraph starts a block with BALR, so
 * it is right whether control falls in or branches in. A paragraph too long
 * for one base is split at a sentence boundary. Constants, work areas and
 * the out-of-line routines are one region after the code, based on R11 and
 * R10, which never change. So a program's code has no size limit; a block
 * has 4K and the constants 8K.
 *
 * Deciding where to split needs to know how big the code is before the
 * assembler does, so asm_line keeps an estimate: machine instructions by
 * format, exactly, and macros at a generous guess. It errs large, which
 * only means a block ends a little early. */
static int  in_code;            /* estimating: inside the statement code */
static long est_pc;             /* bytes of code so far, as estimated */

static int op_len(const char *op, const char *operand)
{
    static const char *rr[] = { "BALR", "BCR", "BR", "LR", "LTR", "SR", "AR", "CR", "BCTR",
        "MR", "DR", "SPM", "SVC", "NR", "OR", "XR", "LCR", "LPR", "LNR", "SLR", "ALR",
        "CLR", "MVCL", "CLCL", "BASR", "NOPR",
        "LDR", "LER", "ADR", "SDR", "MDR", "DDR", "CDR", "LTDR", "LCDR", "LPDR", "LNDR",
        "AWR", "SWR", "AER", "SER", "MER", "DER", "CER", "LTER", "LCER", "HDR", 0 };
    static const char *ss[] = { "MVC", "CLC", "ZAP", "AP", "SP", "MP", "DP", "CP", "PACK",
        "UNPK", "ED", "EDMK", "TR", "TRT", "MVO", "NC", "OC", "XC", "MVN", "MVZ", "SRP", 0 };
    static const char *rx[] = { "L", "LA", "ST", "STH", "LH", "A", "S", "M", "D", "C", "CH",
        "AH", "SH", "MH", "N", "O", "X", "IC", "STC", "STM", "LM", "B", "BE", "BNE", "BH",
        "BL", "BNH", "BNL", "BZ", "BNZ", "BM", "BNM", "BO", "BNO", "BP", "BNP", "BAL", "BAS",
        "BC", "BCT", "EX", "CL", "CLI", "MVI", "TM", "NI", "OI", "XI", "SLL", "SRL", "SLA",
        "SRA", "SLDL", "SRDL", "SLDA", "SRDA", "CVB", "CVD", "STCM", "ICM", "CLM", "AL",
        "SL", "NOP", "BXH", "BXLE",
        "LD", "LE", "STD", "STE", "AD", "SD", "MD", "DD", "CD", "AW", "SW", "AE", "SE",
        "ME", "DE", "CE", "AU", "SU", 0 };
    for (int i = 0; rr[i]; i++) if (!strcmp(op, rr[i])) return 2;
    for (int i = 0; ss[i]; i++) if (!strcmp(op, ss[i])) return 6;
    for (int i = 0; rx[i]; i++) if (!strcmp(op, rx[i])) return 4;
    if (!strcmp(op, "EQU") || !strcmp(op, "USING") || !strcmp(op, "DROP")) return 0;
    if (!strcmp(op, "DS") || !strcmp(op, "DC")) {
        /* Inside the code only DS 0H appears; anything else is a surprise
         * worth over-counting. */
        if (operand && operand[0] == '0') return 3;
        return 64;
    }
    /* The I/O macros, as SYS1.MACLIB expands them (18, 10 + 4 a data set,
     * 40 + 8 an operand, 50), with a margin. */
    int commas = 0;
    for (const char *p = operand ? operand : ""; *p; p++) commas += *p == ',';
    if (!strcmp(op, "GET") || !strcmp(op, "PUT") || !strcmp(op, "PUTX") || !strcmp(op, "POINT")
        || !strcmp(op, "ERASE") || !strcmp(op, "ENDREQ")) return 24;
    if (!strcmp(op, "OPEN") || !strcmp(op, "CLOSE")) return 16 + 4 * (commas + 1);
    if (!strcmp(op, "SHOWCB")) return 64;
    if (!strcmp(op, "MODCB")) return 56 + 8 * (commas + 1);
    return 160;                 /* another macro: LINK, WTO, SPIE, ... */
}

/* The bytes a DC or DS defines, near enough: duplication, type, explicit
 * length, quoted constant or address list. Alignment padding is ignored;
 * the caller allows for it. For the constants region's size (#36). */
static long dcds_len(const char *o)
{
    long total = 0;
    while (*o) {
        long dup = 1;
        if (isdigit((unsigned char)*o)) dup = strtol(o, (char **)&o, 10);
        char t = (char)toupper((unsigned char)*o); if (*o) o++;
        long len = -1;
        if (*o == 'L' && isdigit((unsigned char)o[1])) { o++; len = strtol(o, (char **)&o, 10); }
        long unit = 4;
        if (*o == '\'') {
            o++; long n = 0; int sign = (*o == '-' || *o == '+');
            while (*o) {
                if (*o == '\'' && o[1] == '\'') { o += 2; n++; continue; }
                if (*o == '\'') break;
                o++; n++;
            }
            if (*o == '\'') o++;
            switch (t) {
            case 'C': unit = n; break;
            case 'X': unit = (n + 1) / 2; break;
            case 'P': unit = (n - sign) / 2 + 1; break;
            case 'Z': unit = n - sign; break;
            case 'H': unit = 2; break;
            case 'F': unit = 4; break;
            case 'D': unit = 8; break;
            default:  unit = n; break;
            }
        } else if (*o == '(') {
            int depth = 0; long items = 1;
            do {
                if (*o == '(') depth++;
                else if (*o == ')') depth--;
                else if (*o == ',' && depth == 1) items++;
                o++;
            } while (*o && depth > 0);
            unit = (len >= 0 ? len : 4) * items;
            len = -1;
        } else {
            unit = (t == 'F') ? 4 : (t == 'H') ? 2 : (t == 'D') ? 8 : (t == 'X' || t == 'C') ? 1 : 4;
        }
        if (len >= 0) unit = len;
        total += dup * unit;
        if (*o == ',') o++; else break;
    }
    return total;
}

static int  in_con;             /* estimating: inside the constants region */
static long est_con;            /* its bytes so far */

/* Leave room for alignment, which the individual estimates omit. */
static long constants_size(long bytes)
{
    return bytes + bytes / 20 + 256;
}

/* A program may have the name of a label the compiler makes -- T0001, FEX --
 * and so may one it calls. The label is then written with # for its first
 * letter. Every label with a digit is taken for one; those without are here,
 * since a name like TIME or DEC is also an operation or a keyword. */
static const char *const plain_labels[] = {
    "ACCBUF", "ACCCARD", "ACCDCB", "ACCEOFF", "ACCLEN", "ACCMAX", "ACCOPEN",
    "ACCPARM", "ADTB", "ADTPK", "ADTVD", "ADTX", "ADTZ", "ADVCHAN",
    "ADVCHOF", "ADVCODE", "ADVCSP", "ADVISP", "ADVONE", "ADVPAGE",
    "ADVSKIP", "ADVSKIPI", "ADVSKIPW", "ADVSPI", "ADVTHREE", "ADVWSP",
    "AREA", "BADADD", "CANFIND", "CANX", "CLSALF", "CLSNUM", "CLSSGN",
    "COBACC", "COBADT", "COBADV", "COBAMVC", "COBBEG", "COBCANC", "COBCON",
    "COBDATE", "COBDCAL", "COBDISP", "COBDMVC", "COBFDS", "COBFPK",
    "COBFPW", "COBMVL", "COBNOP", "COBPKF", "COBRT", "COBSPIE", "COBSTR", "COBTERM",
    "COBUNS", "COBUPSI", "COBWRL", "COBWS", "COBWTO", "COBWTOR", "DCAERR",
    "DCFIND", "DCTAB", "DONE", "DSPAPP", "DSPBUF", "DSPEND", "DSPFIL",
    "DSPMVC", "DSPOUT", "DSPPRM", "DSPRTN", "DSPSV", "DTDW", "DTMON",
    "DTPACK", "DTZONE", "DVAREA", "DWK", "DYNNAME", "DYNPARM", "EDSRC",
    "EDWK", "EXCUR", "EXIT", "EXLEN", "EXPARM", "FDSAFPK", "FDSP", "FDSQ",
    "FDSRET", "FDSV", "FDSW", "FDSZERO", "FDSZMVC", "FDSZS", "FEX", "FEXI",
    "FEXMAX", "FEXMIN", "FEXOVF", "FEXW", "FEXZERO", "FLN", "FLND",
    "FLNHALF", "FLNI", "FLNW", "FPKA", "FPKB", "FPKBIAS", "FPKD", "FPKHALF",
    "FPKINT", "FPKMAG", "FPKNEG", "FPKOVF", "FPKPOW", "FPKRET", "FPKSGN",
    "FPKZERO", "FPTEN", "FPWBIG", "FPWERR", "FPWOK", "FPWONE", "FPWONEW",
    "FPWREAL", "FPWRET", "FPWW", "FPWY", "FPWZ", "FSTK", "HEX", "HEXTAB",
    "HVALS", "INSFLG", "INSNXT", "INSOPA", "INSOPB", "INSRHI", "INSRLO",
    "INSTLY", "ISDCB", "ISFLG", "ISYNAD", "LVALS", "MRGBST", "MRGNXT",
    "MRGRET", "MRGRSV", "MRGRT", "MSGBAD", "MSGNO", "MSGOK", "MVLLEN",
    "MVLMVC", "MVLPAD", "MVLPARM", "MVLX", "NOOPEN", "NOPDD",
    "NOPEND", "NOPWTO", "NTWK", "OUTDCB",
    "PROCON", "PROSUB", "QTMP", "QVALS", "RBUF", "REC", "RSUPPR", "RTBLNK",
    "RTDCB", "RTEJCT", "RTGT", "RTLINE", "RTMAX", "RTOPEN", "RTUPSI",
    "RWONE", "SAVE", "SAVEAREA", "SEGCUR", "SPCS", "SPIEADR", "SPIEARMD",
    "SPIEBEG", "SPIECODE", "SPIEDONE", "SPIEDW", "SPIEFND", "SPIEHEX",
    "SPIEHEXT", "SPIELINE", "SPIELOOP", "SPIELTB", "SPIENUM", "SPIEOFF",
    "SPIEREGS", "SPIETAB", "SPIEWTO", "SRTBAS", "SRTHAVE", "SRTREC",
    "SRTRES", "SRTSAVE", "SRTYLD", "STRBAD", "STRCLC", "STRDONE", "STROVF",
    "STRRET", "STRX", "SZFLG", "TRCFLG", "TRID", "TRWK", "UNSBAD", "UNSCLC",
    "UNSEND", "UNSMVC", "UNSNUM", "UNSPAD", "UNSX", "UNSZ", "UNSZER",
    "UPSIB", "UPSIMIN", "UPSITAG", "UPSX", "VACC", "VADT", "VADV", "VCANC",
    "VDATE", "VDCAL", "VDISP", "VFDS", "VFPK", "VFPW", "VMVL", "VNOP", "VPKF",
    "VSFB", "VSFOUR", "VSTR", "VTERM", "VUNS", "VUPSI", "VWRL", "VWTO",
    "VWTOR", "WTOLEN", "WTOLST", "WTOMAX", "WTOMVC", "WTOPARM", "WTORECB",
    "WTORMAX", "WTORMVC", "WTORRPL", "WTOTXT", "ZWK", 0
};
static char (*taken_names)[9];
static int ntaken;

static void take_name(const char *name)
{
    int digit = 0, known = 0;
    for (const char *p = name; *p; p++) if (isdigit((unsigned char)*p)) digit = 1;
    for (int i = 0; plain_labels[i] && !known; i++) known = !strcmp(plain_labels[i], name);
    if (!digit && !known) return;
    for (int i = 0; i < ntaken; i++) if (!strcmp(taken_names[i], name)) return;
    taken_names = realloc(taken_names, (size_t)(ntaken + 1) * sizeof *taken_names);
    if (!taken_names) limit("not enough storage for the names of programs");
    snprintf(taken_names[ntaken++], sizeof *taken_names, "%s", name);
}

static int name_char(char c) { return isalnum((unsigned char)c) || c == '$' || c == '#' || c == '@'; }

static void put_card(char *b)
{
    for (int k = 0; k < ntaken && b[0] != '*'; k++) {
        const char *name = taken_names[k];
        size_t n = strlen(name);
        char *op = b;
        while (*op && *op != ' ') op++;
        while (*op == ' ') op++;
        if (op - b >= 15) op = NULL;            /* a continuation card has none */
        if (op && !strncmp(op, "CSECT", 5)) continue;
        char quote = 0;
        char *rand = op ? op : b;               /* the operands; a comment is after them */
        while (op && *rand && *rand != ' ') rand++;
        while (*rand == ' ') rand++;
        for (char *p = b; *p; p++) {
            if (p > rand && *p == ' ' && !quote) break;
            if (*p == '\'' && !(p > b + 1 && p[-1] == 'L' && !name_char(p[-2]))) { quote = !quote; continue; }
            if (quote || strncmp(p, name, n) || name_char(p[n]) || (p > b && name_char(p[-1]))) continue;
            if (p == op) continue;
            if (p > b + 1 && p[-1] == '(' && p[-2] == 'V' && p[n] == ')') continue;     /* the program */
            *p = '#';
        }
    }
    fprintf(out, "%s\n", b);
}

static void asm_line(const char *name, const char *op, const char *operand,
                     const char *comment)
{
    if (in_code && op && *op) est_pc += op_len(op, operand);
    if (in_con && op && *op) {
        if (!strcmp(op, "DC") || !strcmp(op, "DS")) est_con += dcds_len(operand ? operand : "");
        else est_con += op_len(op, operand);
    }
    char b[128];
    memset(b, ' ', sizeof b);
    size_t n;
    if (name && *name) {
        n = strlen(name);
        if (n > 8) die("internal: assembler label longer than 8 characters");
        memcpy(b + 0, name, n);
    }
    size_t opl = 0;
    if (op && *op) { opl = strlen(op); memcpy(b + 9, op, opl); }
    /* Operands start in column 16, but an opcode longer than six characters
     * (GETMAIN, FREEDBUF) would otherwise have its tail overwritten -- leave
     * it one blank instead. */
    int ostart = 15;
    if (9 + (int)opl + 1 > ostart) ostart = 9 + (int)opl + 1;
    if (operand && *operand) {
        n = strlen(operand);
        /* A statement must end by column 71 -- column 72 is the continuation
         * indicator. Truncating an operand here once produced a DC that
         * assembled cleanly and held the wrong bytes, so this is fatal. */
        if (ostart + (int)n > 71)
            die("internal: assembler operand runs past column 71");
        memcpy(b + ostart, operand, n);
    }
    int end = ostart + (operand ? (int)strlen(operand) : 0);
    if (end < 15) end = 15;
    if (comment && *comment) {
        /* Column 72 is the continuation indicator: a statement must stop at
           column 71 or the assembler reads the next line as a continuation
           and reports IFO026. Truncate the comment rather than the code. */
        int c = end + 2; if (c < 35) c = 35;
        int room = 71 - c;
        if (room > 0) {
            int n2 = (int)strlen(comment);
            if (n2 > room) n2 = room;
            memcpy(b + c, comment, (size_t)n2);
            end = c + n2;
        }
    }
    if (end > 71) end = 71;
    b[end] = 0;
    for (int i = end - 1; i >= 0 && b[i] == ' '; i--) b[i] = 0;
    put_card(b);
}

/* The comment card has a leading *, leaving 70 columns before continuation. */
static void asm_comment(const char *text) { fprintf(out, "*%.70s\n", text); }

/* A line written as assembler source: label, opcode, operand, comment, split
 * on blanks (the operand carries no blanks). A line beginning with * is a
 * comment. For code kept as text, such as the floating-point runtime. */
static void asm_raw(const char *line)
{
    if (line[0] == '*') {
        asm_comment(line + 1); return;
    }
    char label[16] = "", op[16] = "", operand[96] = "";
    const char *p = line;
    int i = 0;
    while (*p && *p != ' ' && i < 15) label[i++] = *p++;
    label[i] = 0;
    while (*p == ' ') p++;
    i = 0; while (*p && *p != ' ' && i < 15) op[i++] = *p++;
    op[i] = 0;
    while (*p == ' ') p++;
    int q = 0;
    i = 0;
    while (*p && (q || *p != ' ') && i < 95) { if (*p == '\'') q = !q; operand[i++] = *p++; }
    operand[i] = 0;
    while (*p == ' ') p++;
    asm_line(label, op, operand, p);
}

/* A quote or an ampersand has to be doubled inside an assembler character
 * constant, so how much room a literal needs is not its length. */
static int escaped_len(const char *v)
{
    int n = 0;
    for (const char *q = v; *q; q++) n += (*q == '\'' || *q == '&') ? 2 : 1;
    return n;
}

/* Emit a character constant as one or more adjacent DC statements. A statement
 * must end by column 71, and a nonnumeric literal may be 120 characters, so a
 * long one will not fit on a line. Adjacent DCs occupy contiguous storage, so
 * the field is identical either way -- and the declared length of the last
 * chunk carries any blank padding the value does not fill. */
static void emit_split_dc(const char *label, const char *value, int total,
                          const char *cmt)
{
    enum { ROOM = 48 };                 /* escaped characters per statement; the
                                         * operand has 71-15 columns and CLnnn''
                                         * takes up to 7 of them */
    const char *q = value;
    int left = total;
    int first = 1;
    while (*q && left > 0) {
        char op[96]; int j = 0, taken = 0, used = 0;
        char body[64]; int bj = 0;
        while (*q && taken < left && used < ROOM) {
            int w = (*q == '\'' || *q == '&') ? 2 : 1;
            if (used + w > ROOM) break;
            if (w == 2) body[bj++] = *q;
            body[bj++] = *q++;
            used += w; taken++;
        }
        body[bj] = 0;
        j = snprintf(op, sizeof op, "CL%d'%s'", taken, body);
        (void)j;
        asm_line(first ? label : "", "DC", op, first ? cmt : "");
        first = 0;
        left -= taken;
    }
    if (left > 0) {                     /* the value stopped short of the field */
        char op[32];
        snprintf(op, sizeof op, "CL%d' '", left);
        asm_line(first ? label : "", "DC", op, first ? cmt : "");
    }
}

/* ---- parser ----------------------------------------------------------- */

static char progid[9];
static int uses_switches;   /* a SPECIAL-NAMES switch condition is tested */

/* ---- data model ------------------------------------------------------- */
/* Elementary items only, so far. Storage sits inside the program CSECT and is
 * reached off base register 12, which caps WORKING-STORAGE at one 4K
 * displacement. That is exactly the limit ANS COBOL solves with BL cells, and
 * it is the next structural thing this compiler will need. */

enum { U_DISPLAY, U_COMP, U_COMP3, U_COMP1, U_COMP2 };
#define IS_FLOAT(sy) ((sy)->usage == U_COMP1 || (sy)->usage == U_COMP2)

typedef struct {
    char name[31];
    char label[9];    /* assembler labels are 8 characters; COBOL names are 30 */
    int  level;
    int  is_group;    /* has subordinates, so no PICTURE of its own */
    int  is_alpha;    /* PIC X */
    int  usage;
    int  digits;      /* total digit positions */
    int  scale;       /* digits to the right of V */
    int  is_signed;
    int  bytes;
    int  offset;
    int  has_value;
    char value[MAXTOK]; /* the VALUE literal; numerics already scaled */
    int  dline;       /* the line of its data description entry */
    int  dd_entry;    /* made by a Data Division entry, not the Report Writer */
    int  in_gvalue;   /* under a group that carries VALUE: laid down by it */
    int  edited;      /* needs an ED pattern */
    int  floating;    /* floating insertion -> EDMK */
    int  masklen;
    char sign_char;   /* a fixed sign at sign_pos */
    char flt_char;    /* the floating symbol, if any */
    char fillch;      /* ' ' or '*' */
    int  cur_pos;     /* a fixed currency symbol's position, -1 if none */
    int  no_nine;     /* no '9': zero shows no digit */
    int  sign_pos, first_sel, need_lead_start;
    unsigned char mask[PIC_MAXMASK];
    int  occurs;      /* OCCURS count, 0 when not a table */
    int  elem;        /* size of one element */
    int  occ_parent;  /* the innermost table this item sits inside, -1 if none */
    int  occ_chain[3];/* every enclosing OCCURS, outermost first */
    int  occ_depth;   /* how many -- and how many subscripts a reference needs */
    int  alias;       /* REDEFINES: shares storage, so emit a label not a DC */
    int  just;        /* JUSTIFIED RIGHT: an alphanumeric receiver right-aligns */
    int  bwz;         /* BLANK WHEN ZERO: a zero value is stored as spaces, II-14 */
    int  sgn_lead;    /* SIGN IS LEADING; the default is trailing */
    int  sgn_sep;     /* SIGN IS ... SEPARATE CHARACTER: its own position */
    int  is_alphabetic; /* PIC A: the category ALPHABETIC, narrower than is_alpha */
    int  is_index;    /* an index-name, or an item with USAGE IS INDEX */
    int  fd_file;     /* an 01 under an FD: which file's record area, else -1 */
    int  redef_from;  /* REDEFINES: cursor to resume at when this item closes */
    int  redef_cap;   /* REDEFINES: one past the last byte it may occupy */
    int  is_88;       /* condition name: no storage, tests its parent */
    int  is_switch;   /* SPECIAL-NAMES condition name: tests a UPSI bit */
    int  sw_bit;      /* which switch, 0 through 7, leftmost first */
    int  sw_on;       /* 1 for ON STATUS, 0 for OFF STATUS */
    int  parent;
    int  gparent;     /* enclosing group, -1 at 01/77 -- for OF/IN qualification */
    int  sync;        /* SYNCHRONIZED: alignment is promised, so it is checked */
    int  index_sym;   /* INDEXED BY item for this OCCURS table, -1 if none */
    int  index_of;    /* an index-name: its table's symbol + 1 */
    int  askey_sym;   /* the first KEY field, -1 if none */
    int  keys[8], keydesc[8], nkeys;  /* ASCENDING/DESCENDING KEY series, in order */
    int  odo_dep;     /* OCCURS ... DEPENDING ON: the count item, -1 if fixed */
    int  odo_min;     /* the lower bound of the OCCURS */
    int  odo_tab;     /* a group: the DEPENDING ON table inside it, 0 if none (sym 0 cannot be one) */
    int  linkage;     /* declared in the LINKAGE SECTION: storage belongs to the caller */
    int  link_area;   /* which linkage 01 it sits in, so it gets the right base */
    char cvalue[MAXTOK];
    int  cvalue_len, cvalue_str;
    char chi[MAXTOK];   /* VALUE ... THRU: the upper bound, when has_hi */
    int  chi_len, has_hi;
    int  c88_next;      /* the next value of a VALUE series: a hidden 88, or -1 */
    int  value_zero;    /* the VALUE was the figurative ZERO, not a numeric literal */
} Sym;

/* The big tables hold pointers. Their entries are allocated a block at a
 * time and never move, because the parser keeps a pointer to one entry while
 * it makes another; and a small program does not pay for a large one's. */
#define BLOCKFUL 128
static void grow_table(void **tab, int n, size_t size, const char *what)
{
    if (tab[n]) return;
    char *blk = calloc(BLOCKFUL, size);
    if (!blk) limit(what);
    for (int k = 0; k < BLOCKFUL; k++) tab[n + k] = blk + k * size;
}

#define MAXSYM 16384                        /* a multiple of BLOCKFUL */
static Sym *syms[MAXSYM];
static int display_converts(const Sym *sy);
static int nsym, wslen;

/* Room for syms[nsym], before it is filled in. */
static void reserve_sym(void)
{
    if (nsym >= MAXSYM) limit("too many data items");
    grow_table((void **)syms, nsym, sizeof(Sym), "not enough storage for the data items");
}

/* The innermost REDEFINES still open on the group stack, or -1. A redefinition
 * inside a redefining group is bounded by the inner one; when that closes, the
 * outer bound comes back. */
static int enclosing_cap(const int *stack, int sp)
{
    for (int k = sp - 1; k >= 0; k--)
        if (syms[stack[k]]->redef_cap >= 0) return syms[stack[k]]->redef_cap;
    return -1;
}

/* Close the innermost open group: its size is what the cursor walked over. */
static void close_group(int *cursor, const int *stack, int *sp)
{
    Sym *g = syms[stack[--*sp]];
    g->elem = *cursor - g->offset;
    if (g->occurs > 0) { g->bytes = g->elem * g->occurs; *cursor = g->offset + g->bytes; }
    else g->bytes = g->elem;
    /* A group REDEFINES stays open across all of its subordinates, and this is
     * where it ends. What follows belongs after the item that was redefined --
     * not after however far into it the redefinition happened to reach. */
    if (g->redef_from > *cursor) *cursor = g->redef_from;
}

/* ---- expressions ------------------------------------------------------
 * A small AST, evaluated onto a stack of packed work areas. Scales are
 * tracked at compile time; see gen_expr for the intermediate-result rules,
 * which are where this will diverge from GnuCOBOL's unbounded intermediates
 * if it diverges anywhere.
 */
enum { N_SYM, N_LIT, N_STR, N_ADD, N_SUB, N_MUL, N_DIV, N_NEG, N_POW, N_TRUNC };

typedef struct Node {
    int kind;
    int sym;
    char lit[MAXTOK];   /* N_LIT: scaled digits.  N_STR: the text */
    int litscale;
    int litlen;         /* N_STR */
    int fig;            /* N_STR: a figurative constant; for FIG_ALL, lit is the unit */
    struct Node *sub;   /* subscript list on an N_SYM reference */
    struct Node *next;  /* the next subscript of a multi-dimensional reference */
    struct Node *l, *r;
} Node;

/* Conditions. Relations compare two expressions; AND/OR short-circuit. */
enum { REL_EQ, REL_LT, REL_GT, REL_NE, REL_NGT, REL_NLT };
enum { C_REL, C_AND, C_OR, C_NOT, C_CLASS, C_SWITCH };
enum { FIG_NONE = 0, FIG_SPACE = 1, FIG_ZERO = 2, FIG_HIGH = 3, FIG_LOW = 4,
       FIG_QUOTE = 5, FIG_ALL = 6 };

typedef struct Cond {
    int kind, op;
    Node *l, *r;
    struct Cond *cl, *cr;
    int  cls_sym;       /* C_CLASS: the item under test */
    Node *cls_sub;
    int  cls_alpha;     /* 1 for ALPHABETIC, 0 for NUMERIC */
    int  cls_not;       /* the NOT was written before the class name */
    int  sw_bit, sw_on; /* C_SWITCH: which UPSI bit, and which way round */
} Cond;

#define MAXCOND 32768                /* for the whole program, like MAXSTMT */
#define CONDS_PER_BLOCK 128
static Cond *cond_blocks[MAXCOND / CONDS_PER_BLOCK];
static int ncond;

static Cond *cnode(int kind)
{
    if (ncond >= MAXCOND) limit("too many conditions in the program");
    /* Condition trees keep their child pointers while new nodes are parsed. */
    int block = ncond / CONDS_PER_BLOCK;
    if (!cond_blocks[block]) {
        cond_blocks[block] = calloc(CONDS_PER_BLOCK, sizeof *cond_blocks[block]);
        if (!cond_blocks[block]) limit("not enough storage for conditions");
    }
    Cond *c = &cond_blocks[block][ncond % CONDS_PER_BLOCK];
    ncond++;
    memset(c, 0, sizeof *c);
    c->kind = kind;
    return c;
}

#define MAXNODE 32768
#define NODES_PER_BLOCK 128
static Node *node_blocks[MAXNODE / NODES_PER_BLOCK];
static int nnode;

static Node *node(int kind)
{
    if (nnode >= MAXNODE) limit("too many expression nodes in the program");
    /* Parents and operands retain pointers while a new node is allocated. */
    int block = nnode / NODES_PER_BLOCK;
    if (!node_blocks[block]) {
        node_blocks[block] = calloc(NODES_PER_BLOCK, sizeof *node_blocks[block]);
        if (!node_blocks[block]) limit("not enough storage for expression nodes");
    }
    Node *n = &node_blocks[block][nnode % NODES_PER_BLOCK];
    nnode++;
    memset(n, 0, sizeof *n);
    n->kind = kind;
    return n;
}

enum { ST_DISPLAY_LIT, ST_DISPLAY_ID, ST_MOVE, ST_ADD, ST_SUB, ST_COMPUTE,
       ST_PARA, ST_PERFORM, ST_STOP, ST_EXIT, ST_INSPECT, ST_ALTER, ST_ACCEPT,
       ST_LABEL, ST_BRANCH, ST_IFTEST,
       ST_OPEN, ST_READ, ST_WRITE, ST_CLOSE, ST_GOTO, ST_GODEP, ST_STRING, ST_UNSTRING, ST_CANCEL, ST_EXITPGM,
       ST_INITIATE, ST_GENERATE, ST_TERMINATE, ST_SUPPRESS, ST_CALL, ST_SEARCH,
       ST_REWRITE, ST_DELETE, ST_START,
       ST_SORT, ST_RELEASE, ST_RETURN, ST_SRTEND, ST_MERGE,
       ST_EXHIBIT, ST_TRANSFORM, ST_ONTEST, ST_TRACE };

/* DISPLAY operands, CALL arguments, GO TO DEPENDING names and SORT keys.
 * Most statements have none, so they live in a side table the statement
 * points into rather than an array it embeds; a statement's are contiguous.
 * DISPLAY once split its operands eight to a statement, and so eight to a
 * line -- a DISPLAY of nine items printed two lines where IBM prints one. */
typedef struct { int sym; const char *lit; int litlen; Node *sub; int part_off, part_len; } Dop;

typedef struct {
    int  op;
    int  dst, src;          /* symbol indices, -1 when unused */
    const char *lit;        /* MOVE literal source, in the pool */
    int  litlen;
    int  imm;               /* source is a numeric literal */
    int  fig;               /* source is a figurative constant: FIG_SPACE/FIG_ZERO */
    const char *immdigits;  /* that literal, scaled to an integer */
    int  immscale;
    Node *expr;             /* COMPUTE */
    int  rounded;
    int  size_err;          /* ON SIZE ERROR governs this statement */
    int  sop_first, sop_n;  /* STRING: sending items; UNSTRING: receivers */
    int  sdl_first, sdl_n;  /* UNSTRING: delimiters */
    int  ptr_sym, tally_sym; /* WITH POINTER, TALLYING IN: -1 when absent */
    Node *ptr_sub, *tally_sub;
    int  ovf;               /* ON OVERFLOW present; lab2 is the continue label */
    int  size_first, size_last; /* first and last of the series it governs */
    const char *para;       /* ST_PARA name, or PERFORM's first paragraph */
    const char *thru;       /* PERFORM ... THRU */
    Cond *cond;             /* ST_IFTEST */
    int  lab1, lab2;        /* ST_READ: the AT END and continue labels */
    int  read_next;         /* ST_READ: READ NEXT on an ACCESS IS DYNAMIC file */
    int  altkey;            /* READ/START KEY IS: 0 the prime key, k the k-th alternate */
    int  rec;               /* WRITE/REWRITE: the record named, of an FD's several */
    int  adv;               /* WRITE ADVANCING: -2 none, -1 PAGE, else lines */
    int  adv_before;        /* the phrase was BEFORE, so the advance is held */
    int  adv_sym; Node *adv_sub;  /* ADVANCING identifier LINES, -1 if not */
    int  eop;               /* WRITE ... AT END-OF-PAGE; lab2 continues */
    int  close_opt;         /* CLOSE: 0 plain, 1 NO REWIND (LEAVE), 2 REEL/UNIT (FEOV) */
    int  had_atend;         /* ST_READ: the statement carried AT END itself */
    int  had_invalid;       /* the statement carried INVALID KEY itself */
    int  ins_first, ins_n;  /* ST_INSPECT: its slice of the operation table */
    int  line;              /* the source line, for the program-check table */
    int  blk;               /* 1: a code block may begin before it; 2: one begins after this label */
    int  lab3;              /* ST_SEARCH: the end label */
    struct Cond *cond2;     /* ST_SEARCH: the same operands compared with < */
    Node *dsub, *ssub;      /* subscripts on dst and src */
    int  vary_sym;          /* PERFORM ... VARYING identifier, -1 if none */
    Node *vary_from, *vary_by, *times_expr;
    int  vary2_sym, vary3_sym;  /* PERFORM ... VARYING ... AFTER: two more levels */
    Node *vary2_from, *vary2_by, *vary3_from, *vary3_by;
    Cond *acond2, *acond3;
    int  ndop;              /* DISPLAY operands */
    Dop *dop;               /* its slice of the operand side table */
    int  upon_console;      /* DISPLAY UPON CONSOLE: a WTO rather than SYSOUT */
    int  varying;     /* DISPLAY: the line is put together at run time */
    int  serial;            /* ST_SEARCH: a serial SEARCH rather than SEARCH ALL */
    struct Cond *whens[8]; int when_lab[8]; int nwhen;   /* serial SEARCH: WHEN series */
    int  acc_from;          /* ACCEPT FROM: 0 SYSIN, 1 DATE, 2 DAY, 3 TIME, 4 CONSOLE */
    int  tod_refresh;       /* the COBOL statement this begins names TIME-OF-DAY */
    int  new_sentence;      /* the first statement of a sentence: a block may start here */
    int  segno;             /* ALTER: the segment-number of the section it is in */
    int  ix;                /* its place in stmts[] */
    int  ins_unsign;        /* INSPECT, not EXAMINE: a signed item is its digits */
    int  local_cells;       /* a CALL whose parameter list is beside it */
    int  frz_first, frz_n;  /* operands copied before it: see freeze_operand */
} Stmt;

/* Files. One DCB each, emitted into the program CSECT. QSAM move mode: the
 * 01 record under the FD is a real area and GET/PUT move into and out of it. */
typedef struct {
    char name[31];
    char label[9];     /* DCB label */
    char ddname[9];
    int  rec_sym;      /* the 01 record beneath the FD */
    int  reclen;
    int  opened_input; /* which OPEN modes appear, so MACRF can be set */
    int  opened_output;
    int  opened_io;    /* OPEN I-O: retrieval and update through one RPL */
    int  has_write;    /* a WRITE names this file, so an insert RPL is needed */
    int  has_start;    /* a START names it, so the RPL needs a search argument */
    int  opened_extend;/* OPEN EXTEND: append to what is already there */
    int  update;       /* a plain sequential file opened I-O: QSAM update mode */
    int  report;       /* the RD this FD carries, or -1 */
    int  print;        /* a WRITE ... ADVANCING names it: ASA control, RECFM=A */
    char pbuf[9];      /* that file's print buffer: control byte + the record */
    int  isam;         /* 0 none, 1 QISAM sequential, 2 BISAM random */
    int  key_sym, nominal_sym;
    int  rrn_via_cell; /* the RELATIVE KEY is not a fullword, so convert it */
    int  reads;        /* VSAM: a READ or START somewhere */
    int  keepkey;      /* VSAM KSDS, sequential I-O with a REWRITE: the last key READ is kept */
    int  posn;         /* VSAM DYNAMIC I-O: READ NEXT's place kept across keyed updates */
    int  reclens;      /* VSAM: records of more than one length, so each request says its own */
    int  blk_records;  /* BLOCK CONTAINS n RECORDS, 0 when unblocked */
    int  blk_chars;    /* BLOCK CONTAINS n CHARACTERS: the block size outright */
    int  blk_zero;     /* BLOCK CONTAINS 0: the block size from the DD or the label */
    int  varrec;       /* variable-length records: RECFM=V, a 4-byte RDW ahead of the record */
    int  recmode;      /* RECORDING MODE: 0 to infer, else 'F', 'V', 'U', 'S' */
    int  rec_min, rec_max;  /* RECORD CONTAINS m TO n; 0 when not given */
    int  rdw_sym;      /* the hidden RDW cell just before the record area */
    int  linage, footing, top, bottom;  /* LINAGE clause; linage 0 when absent */
    int  lin_sym[4];   /* the same given by data items: symbol + 1, 0 for an integer */
    int  lc_sym;       /* the LINAGE-COUNTER item, -1 if none */
    int  optional;     /* SELECT OPTIONAL: the DD may be absent */
    int  reserve;      /* RESERVE n AREAS: BUFNO, 0 for the default */
    int  cylofl;       /* APPLY CYL-OVERFLOW OF n TRACKS: ISAM CYLOFL, 0 for none */
    int  reversed;     /* OPEN INPUT ... REVERSED: RDBACK */
    /* VSAM. The ANS COBOL system-name says which access method is meant:
     * UT-S-x is QSAM, DA-I-x is ISAM, and a bare name -- or AS-x -- is VSAM.
     * ORGANIZATION then picks the cluster type. */
    int  vsam;         /* 1 when the ASSIGN name says VSAM */
    int  org;          /* 0 sequential/ESDS, 1 indexed/KSDS, 2 relative/RRDS */
    int  access;       /* 0 sequential, 1 random, 2 dynamic */
    int  status_sym;   /* FILE STATUS field, -1 if none */
    /* ALTERNATE RECORD KEY, VI-5: each is a VSAM alternate index reached
     * through a path, with its own ACB and RPL. The ddname of the path is
     * IBM's convention -- the first five characters of the base ddname and
     * a two-digit number. */
    int  nalt;
    int  alt_sym[4], alt_dup[4];
    char alt_dd[4][9];
    int  same_rec;     /* SAME RECORD AREA group, 0 when in none */
    int  sort;         /* an SD: records go to and from the sort, never a DCB */
} File;

#define MAXFILE 64
static File files[MAXFILE];
static int nfile;
/* RECORD KEY and NOMINAL KEY name items declared later, so hold the names and
 * resolve once the data division has been read. */
#define MAXQUAL 10
typedef struct { char name[31], q[MAXQUAL][31]; int nq, line; } LinName;
static LinName *linname[MAXFILE][4];        /* LINAGE's data-names, resolved after the data division */
static char keyname[MAXFILE][31], nomname[MAXFILE][31], statname[MAXFILE][31];
static char altname[MAXFILE][4][31]; static int altdup[MAXFILE][4];

static int file_index(const char *n)
{
    for (int i = 0; i < nfile; i++) if (!strcmp(files[i].name, n)) return i;
    return -1;
}

/* ---- Report Writer -----------------------------------------------------
 * The standard's Report Writer Control System, generated per report. Each
 * report carries a state block: LINE-COUNTER and PAGE-COUNTER as real data
 * items (so SOURCE and the Procedure Division can name them), a pending
 * carriage-control byte, whether a body group has been presented on the
 * current page, and whether the first GENERATE has happened. Each report
 * group compiles to a renderer that carries exactly the presentation rules
 * its row of the tables in VIII 2.5.5 names -- the row is fixed by the
 * group's TYPE and the shape of its LINE sequence, both known here.
 *
 * Each COLUMN entry becomes an ordinary hidden data item with its own
 * PICTURE, so SOURCE placement reuses the whole existing MOVE path, editing
 * included. Building a line is then: move the sources, then MVC each field
 * into the print buffer at its column, then hand the buffer to COBWRL, which
 * positions the paper and writes.
 *
 * Implemented so far: PAGE HEADING and DETAIL groups, the PAGE clause with
 * all five phrases. Not yet: the other five TYPEs, NEXT GROUP, LINE NEXT
 * PAGE, CONTROL, SUM, GROUP INDICATE, USE BEFORE REPORTING, SUPPRESS.
 */
enum { RG_REPORT_HEADING, RG_PAGE_HEADING, RG_CONTROL_HEADING, RG_DETAIL,
       RG_CONTROL_FOOTING, RG_PAGE_FOOTING, RG_REPORT_FOOTING };
enum { NG_NONE, NG_ABS, NG_REL, NG_PAGE };         /* the NEXT GROUP clause */

typedef struct { int column, sym, src; Node *sub; char lit[MAXTOK + 1]; int litlen;
                 char pend_name[31], pend_qual[31];            /* src -2: resolved at the section's end */
                 int gind;
                 int fig; } RField;   /* VALUE HIGH-VALUE/LOW-VALUE: FIG_HIGH/FIG_LOW;
                                          FIG_ZERO: zero moved to a numeric field */                            /* GROUP INDICATE */
typedef struct { int absolute, n, next_page, first_fld, nfld,
                 at;     /* its line of the page, when an absolute LINE fixes it */ } RLine;
typedef struct { char name[31]; int report, type, first_line, nline, ng_kind, ng_n, ctl_level, name_sym;
                 int has_gind; } RGroup;                         /* a GROUP INDICATE item: RGI cell */
#define MAXCTL 9                                    /* FINAL and eight data-names */
typedef struct {
    char name[31];
    int  file;
    int  has_page;                      /* a PAGE clause was given */
    int  page_limit, heading, first_detail, last_detail, footing;
    int  lc_sym, pc_sym;                /* LINE-COUNTER, PAGE-COUNTER */
    int  rh_group, ph_group, pf_group, rf_group;   /* the singleton groups, or -1 */
    int  nctl, ctl_final;               /* the control hierarchy: levels 1 (major) to nctl */
    int  ctl_sym[MAXCTL + 1];           /* the control data item at each level; -1 at FINAL */
    int  ctl_clone[MAXCTL + 1];         /* its saved copy: the prior values of 2.21.4(13) */
    int  ch_group[MAXCTL + 1], cf_group[MAXCTL + 1];   /* CONTROL HEADING/FOOTING per level */
    char lbl_brk[9];                    /* the level of the current control break */
    char lbl_ctl[9];                    /* pending carriage control byte */
    char lbl_body[9];                   /* a body group is on this page */
    char lbl_gen[9];                    /* the first GENERATE has happened */
    char lbl_rh[9], lbl_pf[9];          /* the RH / the PF is on this page */
    char lbl_sng[9];                    /* saved next group integer, VIII 2.5.5.5 */
    char lbl_phy[9];                    /* the line the paper is really at */
    char lbl_adv[9], lbl_advs[9];       /* page-advance routine, its return */
    char lbl_ejc[9], lbl_ejcs[9];       /* the eject alone, its return */
    int  has_code; char code[3];        /* the CODE clause, VIII 2.7 */
    char lbl_blank[9];                  /* this report's blank line, with its CODE */
} Report;

/* A sum counter, VIII 2.20: a signed packed item sized by the PICTURE of
 * the entry that carries the SUM clause. Its operands are subtotalled on
 * GENERATE (all of them, or only for the DETAIL groups named by UPON),
 * crossfooted or rolled forward when a CONTROL FOOTING is processed, and it
 * is reset when its own footing's level, or the RESET level, is processed.
 * Operands and UPON names may refer to entries later in the section, so
 * they are kept as text until the section ends. */
#define MAXSUM 64
#define MAXSUMOP 8
#define MAXUPON 16
typedef struct {
    int  sym;                       /* the counter itself */
    int  group;                     /* the CONTROL FOOTING group it is defined in */
    int  nops;
    int  op_sym[MAXSUMOP];          /* an operand, once resolved */
    char op_name[MAXSUMOP][31];     /* its name until then */
    char op_qual[MAXSUMOP][31];     /* OF/IN qualifier, one level, or empty */
    Node *op_sub[MAXSUMOP];
    int  op_u0[MAXSUMOP], op_nu[MAXSUMOP];  /* the UPON names of its own SUM clause */
    int  nupon;                     /* of all the entry's SUM clauses together */
    char upon_name[MAXUPON][31];
    int  upon_group[MAXUPON];
    int  reset_level;               /* 0: at its own footing's level */
    int  line;
} RSum;
static RSum rsums[MAXSUM]; static int nrsum;

/* A word that begins a clause of a report group entry, so ends the list of
 * names before it: the clauses may be written in any order (VIII 2.5.3(2)). */
static int is_report_clause(void)
{
    static const char *const w[] = { "TYPE", "LINE", "NEXT", "COLUMN", "PIC", "PICTURE", "SOURCE", "VALUE",
        "SUM", "GROUP", "USAGE", "DISPLAY", "JUSTIFIED", "JUST", "BLANK" };
    for (size_t i = 0; i < sizeof w / sizeof w[0]; i++) if (is(w[i])) return 1;
    return 0;
}

/* An unsigned integer of a report clause: three significant digits at the
 * most (VIII 2.14.3(1), 2.15.3(2), 2.16.3(2)). */
static int report_int(const char *what, int min)
{
    char m[120];
    int v = 0, ok = !tok.literal && isdigit((unsigned char)tok.text[0]);
    for (const char *p = tok.text; ok && *p; p++) {
        if (!isdigit((unsigned char)*p)) ok = 0;
        else if (v < 1000) v = v * 10 + (*p - '0');
    }
    if (!ok || v < min || v > 999) {
        snprintf(m, sizeof m, "%s wants an integer from %d to 999", what, min);
        die(m);
    }
    next();
    return v;
}

static int rg_is_body(int type)
{
    return type == RG_CONTROL_HEADING || type == RG_DETAIL || type == RG_CONTROL_FOOTING;
}

#define MAXREPORT 4
#define MAXRGROUP 32
#define MAXRLINE  128
#define MAXRFIELD 512
static Report reports[MAXREPORT]; static int nreport;
static RGroup rgroups[MAXRGROUP]; static int nrgroup;
static RLine  rlines[MAXRLINE];   static int nrline;
static RField rfields[MAXRFIELD]; static int nrfield;

static int report_index(const char *n)
{
    for (int i = 0; i < nreport; i++) if (!strcmp(reports[i].name, n)) return i;
    return -1;
}
static int rgroup_index(const char *n)
{
    for (int i = 0; i < nrgroup; i++) if (!strcmp(rgroups[i].name, n)) return i;
    return -1;
}

/* INSPECT. Each operation scans the item for a string -- one character at
 * level 1, any length at level 2 -- and tallies or replaces it; CHARACTERS
 * takes every position. BEFORE and AFTER INITIAL bound the scan at the first
 * occurrence of another string, on each operation separately. An operand is
 * an interned constant (a literal or figurative) or a symbol; the length is
 * fixed at compile time either way. */
enum { INS_T_ALL, INS_T_LEAD, INS_T_CHARS,
       INS_R_ALL, INS_R_LEAD, INS_R_FIRST, INS_R_CHARS };
typedef struct {
    int  kind;
    int  tally;         /* INS_T_*: the counter */
    struct Node *tsub;  /* and its subscripts */
    int  c_sym;  char c_lab[12];  int c_len;    /* the string compared */
    int  by_sym; char by_lab[12]; int by_len;   /* the replacement */
    int  bf_sym; char bf_lab[12]; int bf_len;   /* BEFORE/AFTER INITIAL, bf_len 0 = none */
    int  bf_after;
} InsOp;
#define MAXINSOP 64
static InsOp insops[MAXINSOP];
static int ninsop;

/* A signed DISPLAY number in an INSPECT is taken as though it had been moved
 * to an unsigned item of its length (II-69): a separate sign is no part of
 * it, and an overpunched one leaves the digit. */
static int ins_signed(const Sym *sy)
{
    return sy->is_signed && sy->usage == U_DISPLAY && !sy->is_alpha && !sy->is_group && !sy->edited;
}
static int ins_length(const Sym *sy)
{
    return ins_signed(sy) && sy->sgn_sep ? sy->digits : sy->bytes;
}

/* Paragraphs, resolved after parsing so a PERFORM may name one that has not
 * been seen yet. */
typedef struct {
    char name[31];
    int is_range_end, is_section;
    int altered;        /* an ALTER names it, so its GO TO is compiled indirect */
    int alter_to;       /* the target that GO TO had when the program was written */
    int segno;          /* the segment-number of its section, 0 when none */
    int card;           /* the card its name is on, for READY TRACE */
} Para;

/* A declarative section and what calls it. General rule 1 on IV-32: the
 * procedure runs after the standard error routine, or on AT END when the
 * statement carried no AT END phrase. */
#define MAXDECL 16
typedef struct {
    int  sect;          /* the section's index in paras[] */
    int  nfiles;        /* files named, or 0 when a mode was named instead */
    int  file[8];
    int  mode;          /* 0 none, 1 INPUT, 2 OUTPUT, 3 I-O, 4 EXTEND */
    int  group;         /* USE BEFORE REPORTING: the report group, else -1 */
} Decl;
static Decl decls[MAXDECL];
static int ndecl;
static int decl_end_para = -1;   /* first procedure after END DECLARATIVES */
#define MAXPARA 4096
static Para paras[MAXPARA];
static int npara;

/* The last procedure in the section that opens at i. A PERFORM of a section
 * runs through everything up to the next section header, so this is where its
 * range ends. */
static int section_end(int i);

/* The procedure a reference means, "P" or "P OF S", for a statement in
 * section `from` (-1 for none); -1 when there is none, -2 when more than one
 * section has it. A paragraph's name is unique within its section only, and
 * a reference from that section needs no qualifier (I-88, rule 4). */
static int para_find(const char *ref, int from)
{
    char n[31];
    const char *of = strstr(ref, " OF ");
    int len = of ? (int)(of - ref) : (int)strlen(ref), sect = -1, hit = -1;
    snprintf(n, sizeof n, "%.*s", len, ref);
    for (int i = 0; i < npara; i++) {
        if (paras[i].is_section) sect = i;
        if (strcmp(paras[i].name, n)) continue;
        if (of) {
            if (!paras[i].is_section && sect >= 0 && !strcmp(paras[sect].name, of + 4)) return i;
            continue;
        }
        if (paras[i].is_section || sect == from) return i;
        hit = hit == -1 ? i : -2;
    }
    return hit;
}

/* The same, for the statement being resolved; an error when it fails. */
static int ref_sect, ref_line;
static int para_index(const char *ref, const char *what)
{
    int i = para_find(ref, ref_sect);
    if (i >= 0) return i;
    char m[200];
    if (i == -1) snprintf(m, sizeof m, "%s names an unknown procedure '%s'", what, ref);
    else snprintf(m, sizeof m, "%s names '%s', which is in more than one section: write %s OF section-name", what, ref, ref);
    die_at(ref_line, m);
    return -1;
}

#define MAXSTMT 49152                       /* a multiple of BLOCKFUL */
static Stmt *stmts[MAXSTMT];

#define MAXDOP 8192
static Dop dops[MAXDOP];
static int ndops;

/* Claim the next side-table slot for st's operand list. Statements parse one
 * at a time and append their operands consecutively, so a statement's slice
 * is contiguous from wherever its first operand landed. */
static void dop_add(Stmt *st)
{
    if (ndops >= MAXDOP) limit("too many DISPLAY, CALL or DEPENDING operands");
    if (!st->ndop) st->dop = &dops[ndops];
    ndops++;
}

/* Operands of STRING and UNSTRING, in a side table the statement indexes --
 * a literal or figurative is an interned constant, an identifier is a symbol
 * and subscript whose address is stored into the parameter block at run
 * time. For a STRING sending item the delimiter rides alongside; for an
 * UNSTRING receiver, its DELIMITER IN and COUNT IN items do. */
typedef struct {
    int  sym; Node *sub; char lab[12]; int len;   /* the operand itself */
    int  dsym; Node *dsub; char dlab[12]; int dlen; int dsize; /* STRING: DELIMITED BY; dsize = SIZE */
    int  all;                                     /* UNSTRING delimiter: ALL */
    int  insym; Node *insub;                      /* UNSTRING: DELIMITER IN */
    int  cntsym; Node *cntsub;                    /* UNSTRING: COUNT IN */
} SOp;
#define MAXSOP 2048
static SOp sops[MAXSOP];
static int nsops;
static const char *intern_str(const char *text, int len, int pad);
static int fig_code(const char *w);

/* The reserved words of COBOL-74, I-109 and I-110, less FILLER, which
 * stands where a data-name may. A user-defined word must not be one of
 * them (I-4.2.2.1); check_user_word is called wherever a program names
 * something. */
static const char *const reserved74[] = {
    "ACCEPT", "ACCESS", "ADD", "ADVANCING", "AFTER", "ALL", "ALPHABETIC",
    "ALSO", "ALTER", "ALTERNATE", "AND", "ARE", "AREA", "AREAS", "ASCENDING",
    "ASSIGN", "AT", "AUTHOR", "BEFORE", "BLANK", "BLOCK", "BOTTOM", "BY",
    "CALL", "CANCEL", "CD", "CF", "CH", "CHARACTER", "CHARACTERS",
    "CLOCK-UNITS", "CLOSE", "COBOL", "CODE", "CODE-SET", "COLLATING",
    "COLUMN", "COMMA", "COMMUNICATION", "COMP", "COMPUTATIONAL", "COMPUTE",
    "CONFIGURATION", "CONTAINS", "CONTROL", "CONTROLS", "COPY", "CORR",
    "CORRESPONDING", "COUNT", "CURRENCY", "DATA", "DATE", "DATE-COMPILED",
    "DATE-WRITTEN", "DAY", "DE", "DEBUG-CONTENTS", "DEBUG-ITEM", "DEBUG-LINE",
    "DEBUG-NAME", "DEBUG-SUB-1", "DEBUG-SUB-2", "DEBUG-SUB-3", "DEBUGGING",
    "DECIMAL-POINT", "DECLARATIVES", "DELETE", "DELIMITED", "DELIMITER",
    "DEPENDING", "DESCENDING", "DESTINATION", "DETAIL", "DISABLE", "DISPLAY",
    "DIVIDE", "DIVISION", "DOWN", "DUPLICATES", "DYNAMIC", "EGI", "ELSE",
    "EMI", "ENABLE", "END", "END-OF-PAGE", "ENTER", "ENVIRONMENT", "EOP",
    "EQUAL", "ERROR", "ESI", "EVERY", "EXCEPTION", "EXIT", "EXTEND", "FD",
    "FILE", "FILE-CONTROL", "FINAL", "FIRST", "FOOTING", "FOR", "FROM",
    "GENERATE", "GIVING", "GO", "GREATER", "GROUP", "HEADING", "HIGH-VALUE",
    "HIGH-VALUES", "I-O", "I-O-CONTROL", "IDENTIFICATION", "IF", "IN",
    "INDEX", "INDEXED", "INDICATE", "INITIAL", "INITIATE", "INPUT",
    "INPUT-OUTPUT", "INSPECT", "INSTALLATION", "INTO", "INVALID", "IS",
    "JUST", "JUSTIFIED", "KEY", "LABEL", "LAST", "LEADING", "LEFT", "LENGTH",
    "LESS", "LIMIT", "LIMITS", "LINAGE", "LINAGE-COUNTER", "LINE",
    "LINE-COUNTER", "LINES", "LINKAGE", "LOCK", "LOW-VALUE", "LOW-VALUES",
    "MEMORY", "MERGE", "MESSAGE", "MODE", "MODULES", "MOVE", "MULTIPLE",
    "MULTIPLY", "NATIVE", "NEGATIVE", "NEXT", "NO", "NOT", "NUMBER",
    "NUMERIC", "OBJECT-COMPUTER", "OCCURS", "OF", "OFF", "OMITTED", "ON",
    "OPEN", "OPTIONAL", "OR", "ORGANIZATION", "OUTPUT", "OVERFLOW", "PAGE",
    "PAGE-COUNTER", "PERFORM", "PF", "PH", "PIC", "PICTURE", "PLUS",
    "POINTER", "POSITION", "POSITIVE", "PRINTING", "PROCEDURE", "PROCEDURES",
    "PROCEED", "PROGRAM", "PROGRAM-ID", "QUEUE", "QUOTE", "QUOTES", "RANDOM",
    "RD", "READ", "RECEIVE", "RECORD", "RECORDS", "REDEFINES", "REEL",
    "REFERENCES", "RELATIVE", "RELEASE", "REMAINDER", "REMOVAL", "RENAMES",
    "REPLACING", "REPORT", "REPORTING", "REPORTS", "RERUN", "RESERVE",
    "RESET", "RETURN", "REVERSED", "REWIND", "REWRITE", "RF", "RH", "RIGHT",
    "ROUNDED", "RUN", "SAME", "SD", "SEARCH", "SECTION", "SECURITY",
    "SEGMENT", "SEGMENT-LIMIT", "SELECT", "SEND", "SENTENCE", "SEPARATE",
    "SEQUENCE", "SEQUENTIAL", "SET", "SIGN", "SIZE", "SORT", "SORT-MERGE",
    "SOURCE", "SOURCE-COMPUTER", "SPACE", "SPACES", "SPECIAL-NAMES",
    "STANDARD", "STANDARD-1", "START", "STATUS", "STOP", "STRING",
    "SUB-QUEUE-1", "SUB-QUEUE-2", "SUB-QUEUE-3", "SUBTRACT", "SUM",
    "SUPPRESS", "SYMBOLIC", "SYNC", "SYNCHRONIZED", "TABLE", "TALLYING",
    "TAPE", "TERMINAL", "TERMINATE", "TEXT", "THAN", "THROUGH", "THRU",
    "TIME", "TIMES", "TO", "TOP", "TRAILING", "TYPE", "UNIT", "UNSTRING",
    "UNTIL", "UP", "UPON", "USAGE", "USE", "USING", "VALUE", "VALUES",
    "VARYING", "WHEN", "WITH", "WORDS", "WORKING-STORAGE", "WRITE", "ZERO",
    "ZEROES", "ZEROS",
};
/* A plain scan, not bsearch: the tables are in ASCII order, and on MVS the
 * strings are EBCDIC, where digits and the hyphen sort after the letters. */
static int in_words(const char *w, const char *const *tab, size_t n)
{
    for (size_t i = 0; i < n; i++) if (!strcmp(w, tab[i])) return 1;
    return 0;
}
static int is_reserved74(const char *w)
{
    return in_words(w, reserved74, sizeof reserved74 / sizeof reserved74[0]);
}
/* IKFCBL00's own reserved words for the IBM language this compiler takes
 * (chapter 1 of the manual): its verbs, phrases and special registers. A
 * program naming a data item TALLY would shadow the register EXAMINE sets;
 * IKFCBL00 refuses them all, and so does this. */
static const char *const reserved_ibm[] = {
    "APPLY", "CHANGED", "COMP-1", "COMP-2", "COMP-3", "COMPUTATIONAL-1", "COMPUTATIONAL-2", "COMPUTATIONAL-3",
    "CURRENT-DATE", "EJECT", "EXAMINE", "EXHIBIT", "GOBACK", "ID", "NAMED", "NOMINAL",
    "NOTE", "OTHERWISE", "READY", "REMARKS", "RETURN-CODE", "SKIP1", "SKIP2", "SKIP3",
    "SORT-FILE-SIZE", "SORT-RETURN", "TALLY", "TIME-OF-DAY", "TRACE", "TRACK-AREA", "TRANSFORM",
};
static void check_user_word(const char *w, const char *what)
{
    char m[200];
    if (is_reserved74(w))
        snprintf(m, sizeof m, "%s, a reserved word of COBOL-74, cannot be %s", w, what);
    else if (in_words(w, reserved_ibm, sizeof reserved_ibm / sizeof reserved_ibm[0]))
        snprintf(m, sizeof m, "%s, a reserved word of IKFCBL00's, cannot be %s", w, what);
    else return;
    error_at(cur_line(), m);
}
static const char *const_ref(const char *digits, char *out, size_t on);
static int use_hvals, use_lvals, use_qvals, use_spcs;
static int nstmt;

/* Each LINKAGE SECTION 01 is a separate area: the caller owns the storage and
 * passes its address, so offsets restart at 0 and it gets a DSECT of its own
 * plus a cell holding whatever address arrived in the parameter list. */
/* INDEXED BY names a new data item, but it appears inside an OCCURS clause on
 * a group whose subordinates are still to come -- creating it there would put
 * it inside the table's own storage. So they are recorded and appended to
 * WORKING-STORAGE once the data division is finished. */
#define MAXIDX 16
static struct { char name[31], key[31]; int table, desc; } pend_idx[MAXIDX];
/* DEPENDING ON names, resolved once the data division is complete: the count
 * item is commonly declared after the table. */
static struct { char name[31]; int table; } pend_odo[MAXIDX];
static int npend_odo;
static int npend_idx;

#define MAXLINK 64
static int nlinkarea;
static int link_root[MAXLINK];      /* the 01 sym for each area */
static int using_parm[MAXLINK];     /* PROCEDURE DIVISION USING, in order */
static int nusing;
static int is_subprogram;

static int lookup(const char *n)
{
    for (int i = 0; i < nsym; i++) if (!strcmp(syms[i]->name, n)) return i;
    return -1;
}

static void make_curdate(int *cursor);

/* CURRENT-DATE is a special register, not something the program declares: an
 * 8-character MM/DD/YY filled from the system clock. It is only created when
 * the source actually mentions it, so programs that do not pay nothing. */
static int uses_curdate;
static int curdate_sym = -1;
static void make_retcode(int *cursor);
static void make_tally(int *cursor);
/* RETURN-CODE is IBM's other special register: a halfword the program moves
 * to, which the epilogue hands back in R15 so it becomes the step's condition
 * code. Created on first use, like CURRENT-DATE. */
static int retcode_sym = -1;
static int tally_sym = -1;
/* TIME-OF-DAY, IBM's HHMMSS register. Unlike CURRENT-DATE it is refreshed at
 * every statement that names it, as IKFCBL00 does: a program timing itself
 * gets the time it asked for, not the time it started. */
static int tod_sym = -1;
static int tod_hit;             /* the statement being parsed named it */
static void make_tod(int *cursor);
/* The sort's special registers, IBM's: SORT-RETURN receives the sort's return
 * code when a SORT ends -- IKFCBL00 ignores a value the program stores there
 * (measured) -- and SORT-FILE-SIZE, when positive, becomes the SIZE=E
 * estimate on the SORT control statement. */
static int sortret_sym = -1, sortsize_sym = -1;
static void make_sortregs(int *cursor);
static int use_sort;

/* MERGE. The system sort on MVS 3.8 merges only when JCL starts it -- "a
 * merge operation can only be initiated by control statements in the
 * Operating System input stream" -- so a program cannot LINK to it for one.
 * The compiler does the merge itself: the USING files are opened and read
 * by code it writes, a compare routine picks the lowest current record by
 * the keys, with ties to the file named first (the 1974 standard's rule),
 * the winner goes into the SD's record and that file is read again. RETURN
 * in the output procedure calls that step instead of yielding to a sort;
 * GIVING is the same loop the compiler writes for SORT. */
#define MAXMERGE 16
#define MAXMRGIN 16
typedef struct {
    int sd, n, f[MAXMRGIN], lab_rd[MAXMRGIN], lab_step, lab_go, sti;
    const Stmt *out;                /* the PERFORM of OUTPUT PROCEDURE, for the RELEASE check */
} Merge;
static Merge merges[MAXMERGE];
static int nmerge, use_merge;

/* Segmentation (XII). An independent segment -- segment-number 50 to 99 --
 * is in its initial state whenever control reaches it from another
 * segment, and the only state a program can see is an altered GO TO. So
 * when some independent segment holds an altered paragraph, SEGCUR holds
 * the segment control is in: every paragraph sets it, a PERFORM's return
 * puts back the performer's, and a paragraph of such a segment entered
 * from elsewhere first puts that segment's altered GO TOs back as written.
 * Measured on IKFCBL00 with a real overlay link (seglimit). */
static int cur_segno, use_segs, gen_segno, in_declaratives;
/* In a USE BEFORE REPORTING procedure: the last USE seen names a group. */
static int in_reporting(void) { return in_declaratives && ndecl > 0 && decls[ndecl-1].group >= 0; }

/* IBM's debugging and extension statements from ANS COBOL (IKFCBL00), each
 * measured there: EXHIBIT, TRANSFORM, ON, READY/RESET TRACE and NOTE. */
static int use_exhibit, use_trace, use_transform, use_dspapp;

/* NOTRUNC (#45). IKFCBL00's default on this system: an arithmetic result
 * stored into a COMP item keeps its full binary value -- 9999 + 1 in a
 * S9(4) COMP is 10000, 30000 + 30000 wraps to -5536 -- where the PICTURE
 * would drop the high digits. MOVE still truncates to the receiving
 * PICTURE, as IBM's does (a literal MOVE past the PICTURE is the one place
 * IBM wraps instead; that is its compile-time accident, warned about, and
 * not copied). ON SIZE ERROR still tests the PICTURE, as IBM's does.
 * store_arith says which kind of store gen_store_op is doing. */
static int store_arith, use_ntwk;

/* COBOL-85's new verbs and its scope terminators, named when one is
 * met where COBOL-74 has nothing: an undeclared name, or a sentence
 * that does not start with a verb. Each was an ordinary user-defined
 * word in 1974, and a program that declares one still compiles -- this
 * is consulted only after the name has failed to resolve. */
static const char *cobol85_word(const char *n)
{
    static const char *const w[] = {
        "EVALUATE", "INITIALIZE", "CONTINUE", "END-IF", "END-PERFORM",
        "END-EVALUATE", "END-READ", "END-WRITE", "END-REWRITE",
        "END-DELETE", "END-START", "END-RETURN", "END-SEARCH",
        "END-COMPUTE", "END-ADD", "END-SUBTRACT", "END-MULTIPLY",
        "END-DIVIDE", "END-STRING", "END-UNSTRING", "END-CALL", 0 };
    for (int i = 0; w[i]; i++)
        if (!strcmp(n, w[i])) return w[i];
    return 0;
}

static void die85(const char *n)
{
    char m[160];
    snprintf(m, sizeof m, "'%s' is COBOL-85, not COBOL-74; this compiler "
             "takes the 1974 standard", n);
    die(m);
}

/* A name that failed to resolve but is plainly COBOL-85's: a reference
 * modification read as one word (X (2:3) scans 2:3), or a NOT that would
 * begin NOT ON SIZE ERROR, NOT AT END or NOT INVALID KEY. */
static void not_found_85(const char *n)
{
    if (strchr(n, ':'))
        die("reference modification, item (start:length), is COBOL-85, not COBOL-74");
    if (!strcmp(n, "NOT"))
        die("NOT ON SIZE ERROR, NOT AT END and NOT INVALID KEY are COBOL-85, "
            "not COBOL-74");
}

static int need_sym(const char *n)
{
    int i = lookup(n);
    if (i < 0) {
        char m[96];
        if (cobol85_word(n)) die85(n);
        not_found_85(n);
        snprintf(m, sizeof m, "undeclared identifier '%s'", n);
        die(m);
    }
    return i;
}

/* ---- qualification with OF / IN ---------------------------------------
 * COBOL allows the same data name in different groups; a reference then has to
 * name enough enclosing groups to be unique. The corpus does this constantly
 * without ever qualifying anything -- every DYNALOAD control block carries its
 * own WS-MODULE-NAME and WS-MODULE-ADDR, and only the 01 group is ever passed
 * to CALL. So duplicates are legal at declaration and ambiguity is an error
 * only where a name is actually USED. */

static int has_ancestor(int i, const char *q)
{
    for (int p = syms[i]->gparent; p >= 0; p = syms[p]->gparent)
        if (!strcmp(syms[p]->name, q)) return 1;
    if (!strcmp(syms[i]->name, "LINAGE-COUNTER"))
        for (int f = 0; f < nfile; f++)
            if (files[f].linage && files[f].lc_sym == i && !strcmp(files[f].name, q)) return 1;
    return 0;
}

/* As resolve_sym, but -1 for a name not yet declared: the Report Section
 * may name a sum counter before its entry. Ambiguity still dies. */
static int resolve_sym_quiet(const char *name, char q[][31], int nq)
{
    int found = -1, count = 0;
    for (int i = 0; i < nsym; i++) {
        if (strcmp(syms[i]->name, name)) continue;
        int ok = 1;
        for (int k = 0; k < nq; k++) if (!has_ancestor(i, q[k])) { ok = 0; break; }
        if (!ok) continue;
        if (count++ == 0) found = i;
    }
    if (count > 1) {
        char m[160];
        snprintf(m, sizeof m, "'%s' is ambiguous -- %d items share that name; "
                 "qualify it with OF or IN", name, count);
        die(m);
    }
    if (found < 0 && !nq && !strcmp(name, "CURRENT-DATE")) {
        int cur = wslen;
        make_curdate(&cur);
        return curdate_sym;
    }
    if (found < 0 && !nq && !strcmp(name, "RETURN-CODE")) {
        int cur = wslen;
        make_retcode(&cur);
        return retcode_sym;
    }
    if (found < 0 && !nq && !strcmp(name, "TALLY")) {
        int cur = wslen;
        make_tally(&cur);
        return tally_sym;
    }
    if (found < 0 && !nq && (!strcmp(name, "SORT-RETURN") || !strcmp(name, "SORT-FILE-SIZE"))) {
        int cur = wslen;
        make_sortregs(&cur);
        return !strcmp(name, "SORT-RETURN") ? sortret_sym : sortsize_sym;
    }
    if (found < 0 && !nq && !strcmp(name, "TIME-OF-DAY")) {
        int cur = wslen;
        make_tod(&cur);
        tod_hit = 1;
        return tod_sym;
    }
    return found;
}

/* Qualifiers may skip levels: B OF D is valid for A > B under C > D. */
static int resolve_sym(const char *name, char q[][31], int nq)
{
    int found = -1, count = 0;
    for (int i = 0; i < nsym; i++) {
        if (strcmp(syms[i]->name, name)) continue;
        int ok = 1;
        for (int k = 0; k < nq; k++) if (!has_ancestor(i, q[k])) { ok = 0; break; }
        if (!ok) continue;
        if (count++ == 0) found = i;
    }
    char m[160];
    if (count == 0) {
        if (!nq && !strcmp(name, "CURRENT-DATE")) {
            /* A special register, created on first use so a mention in COPY
             * text still finds it. Storage is claimed at the end of WS. */
            int cur = wslen;
            make_curdate(&cur);
            return curdate_sym;
        }
        if (!nq && !strcmp(name, "RETURN-CODE")) {
            int cur = wslen;
            make_retcode(&cur);
            return retcode_sym;
        }
        if (!nq && !strcmp(name, "TALLY")) {
            int cur = wslen;
            make_tally(&cur);
            return tally_sym;
        }
        if (!nq && (!strcmp(name, "SORT-RETURN") || !strcmp(name, "SORT-FILE-SIZE"))) {
            int cur = wslen;
            make_sortregs(&cur);
            return !strcmp(name, "SORT-RETURN") ? sortret_sym : sortsize_sym;
        }
        if (!nq && !strcmp(name, "TIME-OF-DAY")) {
            int cur = wslen;
            make_tod(&cur);
            tod_hit = 1;
            return tod_sym;
        }
        if (!nq && cobol85_word(name)) die85(name);
        if (!nq) not_found_85(name);
        if (nq) snprintf(m, sizeof m, "no '%s' is inside '%s'", name, q[0]);
        else    snprintf(m, sizeof m, "undeclared identifier '%s'", name);
        die(m);
    }
    if (count > 1) {
        snprintf(m, sizeof m, "'%s' is ambiguous -- %d items share that name; "
                 "qualify it with OF or IN", name, count);
        die(m);
    }
    return found;
}

static void expect(const char *w);

/* Reads any OF/IN chain that follows a name already consumed. */
static int consume_quals(char q[][31])
{
    int nq = 0;
    while (is("OF") || is("IN")) {
        next();
        if (nq >= MAXQUAL) limit("too many levels of qualification");
        if (strlen(tok.text) > 30) die("data name too long");
        strcpy(q[nq++], tok.text);
        next();
    }
    return nq;
}

/* Consumes  name [OF group]...  and resolves it. */
static int consume_sym(void)
{
    char name[31], q[MAXQUAL][31];
    if (strlen(tok.text) > 30) die("data name too long");
    strcpy(name, tok.text);
    next();
    int nq = consume_quals(q);
    return resolve_sym(name, q, nq);
}

/* Open text-name from the copy directories: as given, then with the usual
 * suffixes; under a library subdirectory when OF/IN names one. */
/* -MMD: the copybooks a compile actually opened, for a build tool's
 * incremental rebuilds -- found by the real -I search, so a tool need not
 * second-guess it (mvslovers' mbt, #46). */
#define MAXDEPS 256
static char *dep_files[MAXDEPS];
static int ndeps;

static void dep_note(const char *path)
{
    for (int i = 0; i < ndeps; i++) if (!strcmp(dep_files[i], path)) return;
    if (ndeps < MAXDEPS) dep_files[ndeps++] = strdup(path);
}

static FILE *copy_open(const char *name, const char *lib, char *path, size_t pn)
{
#ifdef MVS370
    /* The text-name is a member of the SYSLIB concatenation; COPY ... OF
     * library-name reads the library-name as a DD, which is what it meant
     * on this system all along. A member name is at most 8 characters. */
    if (strlen(name) > 8) die("a copybook member name is at most 8 characters here");
    if (lib && *lib && strlen(lib) > 8) die("a copy library DD name is at most 8 characters");
    snprintf(path, pn, "dd:%s(%s)", (lib && *lib) ? lib : "SYSLIB", name);
    return fopen(path, "r");
#else
    static const char *sfx[] = { "", ".cpy", ".CPY", ".cob", ".COB", ".cbl", ".txt", NULL };
    const char *dirs[20]; int nd = 0;
    for (int i = 0; i < ncopy_dirs; i++) dirs[nd++] = copy_dirs[i];
    if (src_dir[0]) dirs[nd++] = src_dir;
    dirs[nd++] = ".";
    /* The text-name as written is upper case by the time it gets here, and
     * so is a library-name; copybooks on a host are as often lower case.
     * Try both: a case-insensitive filesystem (macOS) found either, and a
     * case-sensitive one (Linux, where a build tool's CI runs) found only
     * the upper-case name (#46). */
    char lname[64], llib[64];
    snprintf(lname, sizeof lname, "%s", name);
    for (char *q = lname; *q; q++) *q = (char)tolower((unsigned char)*q);
    snprintf(llib, sizeof llib, "%s", lib ? lib : "");
    for (char *q = llib; *q; q++) *q = (char)tolower((unsigned char)*q);
    for (int d = 0; d < nd; d++)
        for (int c = 0; c < 2; c++)
            for (int k = 0; sfx[k]; k++) {
                const char *nm = c ? lname : name, *lb = c ? llib : lib;
                if (c && !strcmp(lname, name) && !strcmp(llib, lib ? lib : "")) break;
                if (lb && *lb) snprintf(path, pn, "%s/%s/%s%s", dirs[d], lb, nm, sfx[k]);
                else snprintf(path, pn, "%s/%s%s", dirs[d], nm, sfx[k]);
                FILE *fp = fopen(path, "r");
                if (fp) return fp;
            }
    return NULL;
#endif
}

/* To the next character of the statement, on this line or a later one. */
static void copy_skip(const char *none)
{
    for (;;) {
        while (src.p && (*src.p == ' ' || ((*src.p == ',' || *src.p == ';') && (!src.p[1] || src.p[1] == ' ')))) src.p++;
        if (src.p && *src.p) return;
        if (!src_fill(&src)) die(none);
    }
}

/* A REPLACING operand, from the source as written. Pseudo-text is everything
 * between == and ==, on one line or several; else it is a literal, a word, or
 * an identifier with its qualifiers and subscripts. */
static const char *copy_operand(void)
{
    size_t cap = 128, n = 0;
    char *out = copy_alloc(NULL, cap);
#define PUTO(ch) do { if (n + 2 > cap) out = copy_alloc(out, cap *= 2); out[n++] = (ch); } while (0)
    copy_skip("COPY REPLACING ends inside the statement");
    if (src.p[0] == '=' && src.p[1] == '=') {
        char q = 0;
        src.p += 2;
        for (;;) {
            if (!*src.p) {
                int col = (int)(src.p - src.buf);
                if (!src_fill(&src)) die("COPY REPLACING: pseudo-text is not closed");
                if (src.cont) {
                    if (q) for (; col < 72; col++) PUTO(' ');
                    else while (n && out[n - 1] == ' ') n--;
                    while (*src.p == ' ') src.p++;
                    if (q && (*src.p == '\'' || *src.p == '"')) src.p++;
                } else { q = 0; PUTO(' '); }
                continue;
            }
            if (q) { if (*src.p == q) q = 0; }
            else if (*src.p == '\'' || *src.p == '"') q = *src.p;
            else if (src.p[0] == '=' && src.p[1] == '=') { src.p += 2; break; }
            PUTO(*src.p); src.p++;
        }
        while (n && out[n - 1] == ' ') n--;
        out[n] = 0;
        size_t lead = strspn(out, " ");
        return out + lead;
    }
    for (;;) {
        scan_token();
        if (tok.literal) {
            PUTO('\'');
            for (int k = 0; k < tok.len; k++) { if (tok.text[k] == '\'') PUTO('\''); PUTO(tok.text[k]); }
            PUTO('\'');
            break;
        }
        for (const char *t = tok.text; *t; t++) PUTO(*t);
        if (is("OF") || is("IN")) { PUTO(' '); continue; }
        copy_skip("COPY has no period");
        if (*src.p == '(') {                    /* its subscripts */
            PUTO(' ');
            for (;;) {
                if (!*src.p) { if (!src_fill(&src)) die("COPY has no period"); PUTO(' '); continue; }
                PUTO(*src.p);
                if (*src.p++ == ')') break;
            }
            break;
        }
        if ((!strncasecmp(src.p, "OF", 2) || !strncasecmp(src.p, "IN", 2)) && (src.p[2] == ' ' || !src.p[2])) { PUTO(' '); continue; }
        break;
    }
#undef PUTO
    out[n] = 0;
    return out;
}

static void copy_statement(void)
{
    /* COPY text-name [OF/IN library-name] [REPLACING a BY b ...] . */
    char name[64], lib[64] = "";
    scan_token();
    if (tok.eof || tok.literal) die("COPY needs a text-name");
    snprintf(name, sizeof name, "%s", tok.text);
    scan_token();
    if (is("OF") || is("IN")) {
        scan_token();
        snprintf(lib, sizeof lib, "%s", tok.text);
        scan_token();
    }
    Src cb; memset(&cb, 0, sizeof cb);
    CopyPair rep[MAXREP];
    int nrep = 0;
    if (is("REPLACING")) {
        for (;;) {
            if (nrep >= MAXREP) limit("too many COPY REPLACING pairs");
            CopyLine one;
            one.text = (char *)copy_operand(); one.line = one.cont = 0;
            text_words(&one, 1, &rep[nrep].from);
            if (!rep[nrep].from.n) die("COPY REPLACING: the text to replace is empty (X-2)");
            scan_token();
            if (!is("BY")) die("COPY REPLACING wants  operand BY operand");
            rep[nrep++].to = copy_operand();
            copy_skip("COPY has no period");
            if (*src.p == '.') break;           /* or another pair */
        }
        if (*src.p != '.') die("COPY has no period");
        src.p++;
    } else {
        if (!is(".")) die("COPY has no period");
    }
    if (copy_depth >= MAXCOPY) limit("COPY nests too deeply");
    char path[600];
    FILE *fp = copy_open(name, lib, path, sizeof path);
    if (!fp) {
        char m[200];
        snprintf(m, sizeof m, "COPY %s: no copybook found on the -I directories or beside the program", name);
        die(m);
    }
    dep_note(path);
    copy_stack[copy_depth++] = src;
    cb.fp = fp; cb.p = NULL; cb.line = 0;
    cb.name = strdup(path);
    if (nrep) copy_replace(&cb, rep, nrep);
    src = cb;
}

/* An external name -- PROGRAM-ID, CALL 'literal', CANCEL 'literal' -- as
 * IKFCBL00 makes one, measured on TK5 by linking its object: the first 8
 * characters, each hyphen a zero, and a leading digit a letter, 1 to 9 as
 * A to I and 0 as J. PAY-ROLL is PAY0ROLL, PAYROLLPROG is PAYROLLP and
 * 1ABC is AABC, in the program and in every call of it alike. */
static const char *ext_name(const char *in, int len, const char *what)
{
    static char out[9];
    char m[120];
    if (len < 1) { snprintf(m, sizeof m, "%s is empty", what); die(m); }
    int n = len < 8 ? len : 8;
    for (int i = 0; i < n; i++) {
        char c = in[i];
        if (c == '-') c = '0';
        if (i == 0 && isdigit((unsigned char)c)) c = c == '0' ? 'J' : (char)('A' + c - '1');
        if (!isalnum((unsigned char)c) && c != '$' && c != '#' && c != '@') {
            snprintf(m, sizeof m, "%s: '%c' cannot be in a program name", what, in[i]);
            die(m);
        }
        out[i] = c;
    }
    out[n] = 0;
    return out;
}

static void parse_program_id(void)
{
    /* IBM writes IDENTIFICATION DIVISION and also accepts ID DIVISION;
     * a great deal of real source uses the short form. */
    if (is("ID")) next(); else expect("IDENTIFICATION");
    expect("DIVISION"); expect(".");
    expect("PROGRAM-ID"); expect(".");
    if (!tok.text[0] || is(".")) die("PROGRAM-ID has no name");
    strcpy(progid, ext_name(tok.text, tok.literal ? tok.len : (int)strlen(tok.text),
                            "PROGRAM-ID"));
    static const char *const routines[] = { "COBRT", "COBADV", "COBCANC", "COBDATE", "COBDCAL", "COBDISP", "COBNOP",
        "COBFDS", "COBFPK", "COBFPW", "COBPKF", "COBSTR", "COBTERM", "COBUNS", 0 };
    for (int i = 0; routines[i]; i++)
        if (!strcmp(progid, routines[i])) die("PROGRAM-ID is the name of one of this compiler's run-time routines; choose another");
    next();
    expect(".");
    /* The optional paragraphs, each a comment-entry: the rest of its own
     * line and every line after it with area A blank. REMARKS is IBM's. */
    comment_entries = 1;
    while (!tok.eof && !is("ENVIRONMENT") && !is("DATA") && !is("PROCEDURE")) {
        if (!(is("AUTHOR") || is("INSTALLATION") || is("DATE-WRITTEN")
              || is("DATE-COMPILED") || is("SECURITY") || is("REMARKS"))) {
            /* Another word in area A. IKFCBL00 takes it as more of the
             * comment-entry before it, with IKF1087I-W, and so does this --
             * unless the line looks like a division header, misspelled:
             * reading a whole division as comment would hide it. */
            char m[200];
            if (src.p && strstr(src.p, "DIVISION")) {
                snprintf(m, sizeof m, "'%s' is not a division; the divisions are "
                         "IDENTIFICATION, ENVIRONMENT, DATA and PROCEDURE", tok.text);
                comment_entries = 0;
                die(m);
            }
            snprintf(m, sizeof m, "'%s' is not a paragraph of the IDENTIFICATION "
                     "DIVISION; the line is taken as comment", tok.text);
            warn(m);
        }
        src.p = NULL;                 /* the rest of the line is the entry */
        next();
    }
    comment_entries = 0;
}


/* SPECIAL-NAMES. The 1974 standard says only "implementor-name IS mnemonic-name
 * [ON STATUS IS condition-name] [OFF STATUS IS condition-name]" and leaves the
 * implementor-names themselves open.
 *
 * IKFCBL00 -- asked directly -- accepts SYSIN/SYSIPT, SYSOUT/SYSLST,
 * SYSPUNCH/SYSPCH, CONSOLE, C01 through C12, CSP and S01/S02, and rejects
 * UPSI-n and SWITCH-n outright: OS/360 ANS COBOL has no external switches at
 * all. So the switch spellings here are a deliberate extension past the
 * compiler this one replaces, taken from the IBM systems that do have them,
 * and both are accepted for the sake of source that came from either.
 *
 * The eight bits live in one byte, leftmost digit first, exactly as the UPSI
 * string in a PARM is written. */
/* Mnemonic-names from SPECIAL-NAMES, with the implementor-name each stands
 * for. What DISPLAY UPON and ACCEPT FROM look up. */
static struct { char name[31]; char dev[9]; } mnems[16];
static int nmnem;

/* Alphabet-names (II-8): alphabet-name IS STANDARD-1, NATIVE, an
 * implementor-name or literals. Only the native one, EBCDIC, has a
 * meaning here; the rest are remembered so that a use of one is refused
 * rather than ignored. */
static struct { char name[31]; int native; } alphas[16];
static int nalpha;
static char prog_coll[31];        /* PROGRAM COLLATING SEQUENCE IS ... */
static int  prog_coll_line;

static void need_native(const char *a, int line, const char *what)
{
    for (int i = 0; i < nalpha; i++)
        if (!strcmp(alphas[i].name, a)) {
            if (alphas[i].native) return;
            char m[200];
            snprintf(m, sizeof m, "%s names alphabet %s, which is not the native "
                     "EBCDIC one; only the native collating sequence and code "
                     "set are implemented", what, a);
            die_at(line, m);
        }
    char m[120];
    snprintf(m, sizeof m, "%s names %s, which is not an alphabet-name in "
             "SPECIAL-NAMES", what, a);
    die_at(line, m);
}
static const char *mnem_dev(const char *nm)
{
    for (int i = 0; i < nmnem; i++) if (!strcmp(mnems[i].name, nm)) return mnems[i].dev;
    return NULL;
}

/* The device of DISPLAY UPON or ACCEPT FROM. 1974 wants a mnemonic-name;
 * IKFCBL00 takes the implementor-name itself as well, UPON CONSOLE with no
 * SPECIAL-NAMES entry (measured on TK5), and so does this. */
static const char *io_dev(const char *nm)
{
    static const char *direct[] = { "CONSOLE", "SYSIN", "SYSIPT", "SYSOUT", "SYSLST", 0 };
    const char *dev = mnem_dev(nm);
    if (dev) return dev;
    for (int i = 0; direct[i]; i++) if (!strcmp(nm, direct[i])) return direct[i];
    return NULL;
}

static void parse_special_names(void)
{
    while (!tok.eof && !is("INPUT-OUTPUT") && !is("DATA") && !is("PROCEDURE")) {
        if (is(".")) { next(); continue; }
        if (is("CURRENCY")) {
            next();
            if (is("SIGN")) next();
            if (is("IS")) next();
            if (!tok.literal || tok.len != 1)
                die("CURRENCY SIGN IS takes a one-character nonnumeric literal");
            char c = (char)toupper((unsigned char)tok.text[0]);
            /* II-8: not a digit, not A B C D P R S V X Z, not space, and not
             * any of the editing and punctuation characters. */
            if (isdigit((unsigned char)c) || strchr("ABCDPRSVXZ +-,.*/;()\"'=", c))
                die("that character cannot be a CURRENCY SIGN: it already means "
                    "something in a PICTURE");
            currency_sym = c;
            next();
            continue;
        }
        if (is("DECIMAL-POINT")) {
            next();
            if (is("IS")) next();
            expect("COMMA");
            decimal_is_comma = 1;
            continue;
        }
        char nm[31];
        snprintf(nm, sizeof nm, "%s", tok.text);
        int bit = -1;
        if ((!strncmp(nm, "UPSI-", 5) || !strncmp(nm, "SWITCH-", 7))) {
            const char *d = strrchr(nm, '-') + 1;
            if (d[0] >= '0' && d[0] <= '7' && !d[1]) bit = d[0] - '0';
            else die("a switch is UPSI-0 through UPSI-7, or SWITCH-0 through "
                     "SWITCH-7");
        }
        next();
        if (is("IS")) next();
        if (bit < 0 && !is(".") && !tok.eof &&
            (tok.literal || is("STANDARD-1") || is("NATIVE") || is("EBCDIC")
             || isdigit((unsigned char)tok.text[0]))) {
            /* An alphabet-name clause: the name comes first, then what it is. */
            if (nalpha >= 16) limit("too many alphabet-names");
            check_user_word(nm, "an alphabet-name");
            snprintf(alphas[nalpha].name, sizeof alphas[0].name, "%s", nm);
            alphas[nalpha].native = !tok.literal && (is("NATIVE") || is("EBCDIC"));
            nalpha++;
            next();
            while (!tok.eof && (tok.literal || isdigit((unsigned char)tok.text[0])
                                || is("THRU") || is("THROUGH") || is("ALSO")))
                next();
            continue;
        }
        if (bit < 0) {
            /* A device or channel name and its mnemonic, remembered for
             * DISPLAY UPON and ACCEPT FROM. */
            if (nmnem >= 16 && !tok.eof && !is(".")) limit("more than 16 mnemonic-names");
            if (!tok.eof && !is(".")) {
                check_user_word(tok.text, "a mnemonic-name");
                snprintf(mnems[nmnem].name, sizeof mnems[nmnem].name, "%s", tok.text);
                snprintf(mnems[nmnem].dev, sizeof mnems[nmnem].dev, "%.8s", nm);
                nmnem++;
            }
            if (!tok.eof && !is(".")) next();
            /* The next clause may follow in the same sentence: SYSOUT IS
             * PRINTER SYSIN IS CARDS. -- so nothing is skipped here. */
            continue;
        }
        /* The mnemonic-name, which II-8 lets a switch go without when it
         * has a condition-name: UPSI-1 ON STATUS IS RERUN. */
        if (!tok.eof && !is(".") && !is("ON") && !is("OFF")) next();
        while (is("ON") || is("OFF")) {
            int on = is("ON");
            next();
            if (is("STATUS")) next();
            if (is("IS")) next();
            reserve_sym();
            Sym *cn = syms[nsym];
            memset(cn, 0, sizeof *cn);
            cn->level = 88; cn->is_switch = 1; uses_switches = 1;
            cn->sw_bit = bit; cn->sw_on = on;
            cn->occ_parent = cn->gparent = cn->index_sym = cn->askey_sym = -1;
            cn->fd_file = cn->redef_from = cn->redef_cap = -1;
            cn->parent = -1;
            snprintf(cn->label, sizeof cn->label, "C%04d", nsym);
            snprintf(cn->name, sizeof cn->name, "%s", tok.text);
            if (lookup(cn->name) >= 0) die("duplicate condition name");
            nsym++;
            next();
        }
    }
}

/* ---- PICTURE ----------------------------------------------------------- */
/* Numeric pictures only: optional S, then 9s and one V, with (n) repetition.
 * Editing characters are a later slice and are rejected by name here. */


/* A numeric literal, rescaled to an integer at the given scale. */
/* A numeric VALUE that does not fit its PICTURE is IKFCBL00's IKF2129I-C,
 * which sets the item to zero. Here the digits beyond the PICTURE are
 * dropped, as a MOVE would drop them; either way the program did not say
 * what it meant, so it is a caution. A PICTURE with P is left alone. */
static int value_line;
static void value_fits(const char *lit, int digits, int scale)
{
    int inum = 0, frac = 0, seen_dot = 0;
    if (scale < 0 || scale > digits) return;
    for (const char *p = lit; *p; p++) {
        if (*p == '.') { seen_dot = 1; continue; }
        if (!isdigit((unsigned char)*p)) continue;
        if (seen_dot) frac++;
        else if (*p != '0' || inum) inum++;     /* leading zeros are no digits */
    }
    if (frac > scale)
        caution_at(value_line, "the VALUE has more decimal places than its PICTURE; "
                   "the extra digits are dropped");
    if (inum > digits - scale)
        caution_at(value_line, "the VALUE has more integer digits than its PICTURE; "
                   "the high-order digits are dropped");
}

static void scale_literal(const char *lit, int scale, char *out, size_t outsz)
{
    char digits[40]; int nd = 0, seen_dot = 0, frac = 0, neg = 0;
    const char *p = lit;
    if (*p == '+') p++; else if (*p == '-') { neg = 1; p++; }
    for (; *p; p++) {
        if (*p == '.') { if (seen_dot) die("two decimal points in a literal"); seen_dot = 1; continue; }
        if (!isdigit((unsigned char)*p)) die("malformed numeric literal");
        if (nd < (int)sizeof digits - 1) digits[nd++] = *p;
        if (seen_dot) frac++;
    }
    digits[nd] = 0;
    while (frac > scale) { if (nd) digits[--nd] = 0; frac--; }     /* truncate */
    while (frac < scale) { if (nd < (int)sizeof digits - 1) { digits[nd++] = '0'; digits[nd] = 0; } frac++; }
    if (nd == 0) { digits[0] = '0'; digits[1] = 0; }
    snprintf(out, outsz, "%s%s", neg ? "-" : "", digits);
}

/* A validated integer literal's value. */
static long long ll_digits(const char *s)
{
    long long v = 0; int neg = 0;
    if (*s == '-') { neg = 1; s++; } else if (*s == '+') s++;
    for (; *s; s++) v = v * 10 + (*s - '0');
    return neg ? -v : v;
}

/* A numeric literal scaled to an integer, in the pool. */
static const char *pool_scaled(const char *lit, int scale)
{
    char buf[40];
    scale_literal(lit, scale, buf, sizeof buf);
    return pool_str(buf, (int)strlen(buf));
}

static int is_numeric_literal(const char *t)
{
    const char *p = t;
    if (*p == '+' || *p == '-') p++;
    if (!*p) return 0;
    int dot = 0, digits = 0;
    for (; *p; p++) {
        if (*p == '.') { if (dot) return 0; dot = 1; continue; }
        if (!isdigit((unsigned char)*p)) return 0;
        digits++;
    }
    return digits > 0;      /* "." alone is the sentence terminator, not a number */
}

/* ---- DATA DIVISION ----------------------------------------------------- */

static Node *opt_subscript(void);
static void need_subs(const Sym *sy, const Node *sub);
static int var_len(const Sym *y);
static int chars_cat(const Sym *y);
static int consume_quals(char q[][31]);

/* At a word that begins a clause of an FD or SD. */
static int fd_clause(void)
{
    static const char *const w[] = { "LABEL", "BLOCK", "RECORD", "DATA", "VALUE", "CODE-SET", "RECORDING",
                                     "LINAGE", "REPORT", "REPORTS", "EXTERNAL", "GLOBAL" };
    if (tok.literal) return 0;
    for (size_t k = 0; k < sizeof w / sizeof w[0]; k++) if (is(w[k])) return 1;
    return 0;
}

/* One of LINAGE's four values: the integer, or 1 and the data-name kept for
 * later, since the item is usually in Working-Storage. */
static int linage_value(int fi, int k)
{
    if (is_numeric_literal(tok.text)) {
        for (const char *p = tok.text; *p; p++)
            if (!isdigit((unsigned char)*p)) die("LINAGE, FOOTING, TOP and BOTTOM take an unsigned integer -- IV-15");
        int v = atoi(tok.text);
        if (strlen(tok.text) > 5 || v > 32767) die("LINAGE: at most 32767 lines");
        next();
        return v;
    }
    check_user_word(tok.text, "a data-name");
    LinName *ln = calloc(1, sizeof *ln);
    if (!ln) limit("out of memory");
    snprintf(ln->name, sizeof ln->name, "%s", tok.text);
    ln->line = tok.line;
    next();
    ln->nq = consume_quals(ln->q);
    linname[fi][k] = ln;
    return 1;
}

/* LINE-COUNTER and PAGE-COUNTER for a report: unsigned binary items able to
 * hold 999999 (VIII 1.2), under a hidden group named for the report so that
 * PAGE-COUNTER OF report-name resolves the usual way. Only the RWCS may set
 * LINE-COUNTER; PAGE-COUNTER the program may alter. */
static int make_counter(const char *name, int gparent)
{
    reserve_sym();
    Sym *sy = syms[nsym];
    memset(sy, 0, sizeof *sy);
    snprintf(sy->name, sizeof sy->name, "%s", name);
    snprintf(sy->label, sizeof sy->label, "D%04d", nsym);
    sy->level = 2; sy->gparent = gparent; sy->occ_parent = -1; sy->fd_file = -1;
    sy->usage = U_COMP; sy->digits = 6;
    sy->bytes = sy->elem = 4;
    sy->offset = wslen; wslen += 4;
    return nsym++;
}

/* The saved copy of a control data item: the same description at another
 * address, so a SOURCE in a CONTROL FOOTING can read the prior value
 * through the ordinary MOVE path. Unnameable from COBOL. */
static int make_control_clone(int src)
{
    reserve_sym();
    const Sym *o = syms[src];
    if (o->bytes > 256) die("a control data item may be at most 256 bytes here");
    Sym *c = syms[nsym];
    *c = *o;
    snprintf(c->name, sizeof c->name, "*PRIOR");
    snprintf(c->label, sizeof c->label, "D%04d", nsym);
    c->level = 1; c->gparent = -1; c->parent = -1;
    c->occurs = 0; c->occ_parent = -1; c->occ_depth = 0;
    c->alias = 0; c->linkage = 0; c->fd_file = -1; c->has_value = 0;
    c->index_sym = -1; c->askey_sym = -1; c->nkeys = 0;
    c->odo_dep = -1; c->odo_tab = 0; c->is_88 = 0;
    c->offset = wslen; wslen += c->bytes;
    return nsym++;
}

/* The level of a control name in a report's hierarchy, or 0. */
static int control_level(const Report *rp, int sym, int final)
{
    for (int k = 1; k <= rp->nctl; k++)
        if (final ? rp->ctl_sym[k] < 0 : rp->ctl_sym[k] == sym) return k;
    return 0;
}

/* REPORT SECTION. Structure is recognised by the clauses rather than by fixed
 * level numbers, which is what the standard actually means. */
static void parse_report_section(void)
{
    /* Static, since they are set after RECOVER_SET and read after a jump. */
    static int cur_report, cur_group, cur_line, level, dropping;
    cur_report = cur_group = cur_line = -1; level = dropping = 0;
    int errors0 = nerrors;
    recover_buf outer;                  /* the data division's own, for the checks at the end */
    memcpy(&outer, &recover_jb, sizeof outer);
    /* SOURCE identifiers may be subscripted, so parentheses are tokens here;
     * PICTURE strings are scanned by next_pic and do not notice. */
    int saved_parens = lex_parens;
    lex_parens = 1;

    while (!tok.eof && !is("PROCEDURE") && !is("WORKING-STORAGE")) {
        if (RECOVER_SET(recover_jb)) {
            /* The entry that failed is dropped, and reading goes on with the
             * next; a group's 01 takes the entries under it along. */
            if (level == 1) dropping = 1;
            if (!(after_period && (isdigit((unsigned char)tok.text[0]) || is("RD") || is("PROCEDURE")
                                   || is("WORKING-STORAGE"))))
                skip_to_period();
            continue;
        }
        if (is("RD")) {
            level = dropping = 0;
            next();
            cur_report = report_index(tok.text);
            if (cur_report < 0)
                die("RD names a report that no FD declared with REPORT IS");
            cur_group = cur_line = -1;
            next();
            Report *rp = &reports[cur_report];
            {
                reserve_sym();
                Sym *g = syms[nsym];
                memset(g, 0, sizeof *g);
                snprintf(g->name, sizeof g->name, "%s", rp->name);
                snprintf(g->label, sizeof g->label, "D%04d", nsym);
                g->level = 1; g->is_group = 1; g->gparent = -1; g->occ_parent = -1; g->fd_file = -1;
                wslen = (wslen + 3) & ~3;             /* fullword counters */
                g->offset = wslen; g->bytes = g->elem = 8;
                int gi = nsym++;
                rp->lc_sym = make_counter("LINE-COUNTER", gi);
                rp->pc_sym = make_counter("PAGE-COUNTER", gi);
            }
            while (!tok.eof && !is(".")) {
                if (is("PAGE")) {
                    next();
                    if (is("LIMIT") || is("LIMITS")) next();
                    if (is("IS") || is("ARE")) next();
                    rp->has_page = 1;
                    rp->page_limit = report_int("PAGE LIMIT", 1);
                    if (is("LINE") || is("LINES")) next();
                } else if (is("HEADING")) { next(); rp->heading = report_int("HEADING", 1); }
                else if (is("FIRST")) { next(); expect("DETAIL"); rp->first_detail = report_int("FIRST DETAIL", 1); }
                else if (is("LAST"))  { next(); expect("DETAIL"); rp->last_detail  = report_int("LAST DETAIL", 1); }
                else if (is("FOOTING")) { next(); rp->footing = report_int("FOOTING", 1); }
                else if (is("CONTROL") || is("CONTROLS")) {
                    /* VIII 2.10: FINAL, if given, is the highest level;
                     * then data-name-1 the major control down to the last,
                     * the minor. Each gets a saved copy for break sensing
                     * and for the prior values of 2.21.4(13). */
                    next(); if (is("IS") || is("ARE")) next();
                    if (rp->nctl) die("one CONTROL clause per RD");
                    if (is("FINAL")) { next(); rp->ctl_final = 1; rp->nctl = 1; rp->ctl_sym[1] = -1; }
                    while (!tok.eof && !is(".") && !is("PAGE") && !is("HEADING") && !is("FIRST")
                           && !is("LAST") && !is("FOOTING") && !is("CODE")) {
                        if (rp->nctl >= MAXCTL) limit("too many levels in the CONTROL clause");
                        int cs = consume_sym();
                        const Sym *cy = syms[cs];
                        if (cy->occ_parent >= 0 || cy->occurs > 0)
                            die("a control data item may not be subscripted -- VIII 2.10.3(1)");
                        if (var_len(cy)) die("a control data item may not be of variable size -- VIII 2.10.3(3)");
                        for (int k = 1; k <= rp->nctl; k++)
                            if (rp->ctl_sym[k] == cs) die("each CONTROL data-name must be a different item -- VIII 2.10.3(2)");
                        rp->nctl++;
                        rp->ctl_sym[rp->nctl] = cs;
                        rp->ctl_clone[rp->nctl] = make_control_clone(cs);
                    }
                    if (rp->nctl == 0 || (rp->ctl_final && rp->nctl == 1 && 0))
                        die("the CONTROL clause needs FINAL or a data-name");
                }
                else if (is("CODE")) {
                    /* VIII 2.7: a two-character literal in the first two
                     * character positions of every record of the report,
                     * not counted in the print line but in the record. */
                    next();
                    if (!tok.literal || tok.len != 2) die("CODE takes a two-character nonnumeric literal -- VIII 2.7.3(1)");
                    rp->has_code = 1; memcpy(rp->code, tok.text, 2); rp->code[2] = 0;
                    next();
                }
                else die("this RD clause is not implemented yet");
            }
            expect(".");
            if (rp->has_page) {
                /* The implicit values of VIII 2.16.4(2). */
                if (!rp->heading) rp->heading = 1;
                if (!rp->first_detail) rp->first_detail = rp->heading;
                if (!rp->last_detail && !rp->footing) rp->last_detail = rp->footing = rp->page_limit;
                else if (!rp->last_detail) rp->last_detail = rp->footing;
                else if (!rp->footing) rp->footing = rp->last_detail;
                if (rp->first_detail < rp->heading || rp->last_detail < rp->first_detail
                    || rp->footing < rp->last_detail || rp->page_limit < rp->footing)
                    die("the PAGE clause's phrases must not decrease: HEADING, FIRST DETAIL, "
                        "LAST DETAIL, FOOTING, then the page limit -- VIII 2.16.3");
            } else if (rp->heading || rp->first_detail || rp->last_detail || rp->footing)
                die("HEADING, FIRST DETAIL, LAST DETAIL and FOOTING belong to the PAGE clause");
            continue;
        }

        if (!isdigit((unsigned char)tok.text[0]))
            die("expected a level number or RD in the REPORT SECTION");
        level = atoi(tok.text);
        if (level == 1) dropping = 0;
        else if (dropping) { skip_to_period(); continue; }
        next();
        if (cur_report < 0) die("a report group entry outside any RD");
        Report *rp = &reports[cur_report];

        /* One entry: an optional data-name, then clauses in any order
         * (VIII 2.5.3(2)). What the entry creates follows from the clauses
         * it has -- a TYPE makes a group, a LINE makes a print line, a
         * COLUMN (or PICTURE) makes a printable item -- and an entry may
         * do more than one of those. */
        char nm[31] = "";
        int has_type = 0, ty = -1, ctl_level = 0;
        int has_line = 0, l_abs = 0, l_n = 0, l_np = 0;
        int ng_kind = NG_NONE, ng_n = 0;
        int has_col = 0, column = 0, src = -1; Node *sub = NULL;
        char pic[64] = "", lit[MAXTOK]; int litlen = -1, vfig = FIG_NONE;
        char src_pend[31] = "", src_pendq[31] = "";
        int has_sum = 0; RSum sm; memset(&sm, 0, sizeof sm);
        int gind = 0, just = 0, bwz = 0;
        if (!is_report_clause() && !is(".")) {
            snprintf(nm, sizeof nm, "%s", tok.text);
            next();
        }
        while (!tok.eof && !is(".")) {
            if (is("TYPE")) {
                next(); if (is("IS")) next();
                has_type = 1;
                if (is("DETAIL") || is("DE")) { ty = RG_DETAIL; next(); }
                else if (is("PH")) { ty = RG_PAGE_HEADING; next(); }
                else if (is("PF")) { ty = RG_PAGE_FOOTING; next(); }
                else if (is("RH")) { ty = RG_REPORT_HEADING; next(); }
                else if (is("RF")) { ty = RG_REPORT_FOOTING; next(); }
                else if (is("PAGE")) { next(); if (is("HEADING")) ty = RG_PAGE_HEADING; else if (is("FOOTING")) ty = RG_PAGE_FOOTING; else die("TYPE PAGE must be PAGE HEADING or PAGE FOOTING"); next(); }
                else if (is("REPORT")) { next(); if (is("HEADING")) ty = RG_REPORT_HEADING; else if (is("FOOTING")) ty = RG_REPORT_FOOTING; else die("TYPE REPORT must be REPORT HEADING or REPORT FOOTING"); next(); }
                else if (is("CONTROL") || is("CH") || is("CF")) {
                    if (is("CH")) { ty = RG_CONTROL_HEADING; next(); }
                    else if (is("CF")) { ty = RG_CONTROL_FOOTING; next(); }
                    else {
                        next();
                        if (is("HEADING")) ty = RG_CONTROL_HEADING;
                        else if (is("FOOTING")) ty = RG_CONTROL_FOOTING;
                        else die("TYPE CONTROL must be CONTROL HEADING or CONTROL FOOTING");
                        next();
                    }
                    if (!rp->nctl) die("a CONTROL HEADING or FOOTING needs a CONTROL clause in the RD -- VIII 2.21.3(4)");
                    if (is("FINAL")) { next(); ctl_level = control_level(rp, -1, 1); }
                    else ctl_level = control_level(rp, consume_sym(), 0);
                    if (!ctl_level) die("the control named on a CONTROL HEADING or FOOTING must be in the CONTROL clause -- VIII 2.21.3(4)");
                }
                else die("unknown report group TYPE");
            } else if (is("LINE")) {
                next(); if (is("NUMBER")) next(); if (is("IS")) next();
                if (has_line) die("an entry may carry one LINE clause -- VIII 2.5.3(9)");
                has_line = 1;
                if (is("PLUS")) { next(); l_abs = 0; }
                else l_abs = 1;
                l_n = report_int("LINE", l_abs);
                if (is("ON")) next();
                if (is("NEXT")) {
                    /* LINE n NEXT PAGE -- or the NEXT GROUP clause that may
                     * follow a LINE clause on the same entry. */
                    next();
                    if (is("PAGE")) { next(); l_np = 1; if (!l_abs) die("NEXT PAGE goes with an absolute LINE number"); }
                    else if (is("GROUP")) goto next_group;
                    else die("expected NEXT PAGE or NEXT GROUP");
                }
            } else if (is("NEXT")) {
                next();
            next_group:
                expect("GROUP"); if (is("IS")) next();
                if (is("NEXT")) { next(); expect("PAGE"); ng_kind = NG_PAGE; }
                else if (is("PLUS")) { next(); ng_kind = NG_REL; ng_n = report_int("NEXT GROUP PLUS", 0); }
                else { ng_kind = NG_ABS; ng_n = report_int("NEXT GROUP", 1); }
            } else if (is("COLUMN")) {
                next(); if (is("NUMBER")) next(); if (is("IS")) next();
                has_col = 1; column = report_int("COLUMN", 1);
            } else if (is("PIC") || is("PICTURE")) {
                next_pic();
                snprintf(pic, sizeof pic, "%s", tok.text); next();
            } else if (is("SOURCE")) {
                /* The identifier may be a sum counter whose entry is still
                 * to come (VIII 2.19.3(1)c): then it is resolved when the
                 * section ends. */
                next(); if (is("IS")) next();
                char sn[31], q[MAXQUAL][31];
                if (strlen(tok.text) > 30) die("data name too long");
                strcpy(sn, tok.text); next();
                int nq = consume_quals(q);
                src = resolve_sym_quiet(sn, q, nq);
                if (src >= 0) sub = opt_subscript();
                else {
                    if (nq > 1) die("one level of qualification on a forward SOURCE reference");
                    src = -2; strcpy(src_pend, sn); strcpy(src_pendq, nq ? q[0] : "");
                }
            } else if (is("VALUE")) {
                next(); if (is("IS")) next();
                /* A figurative constant may stand wherever a literal may
                 * (1974, I-4.2.4.2); it fills the item, once its PICTURE
                 * gives the size. */
                if (!tok.literal && is("ALL")) {
                    next();
                    if (!tok.literal || tok.len < 1) die("ALL takes a nonnumeric literal");
                    vfig = FIG_ALL;
                } else if (!tok.literal && fig_code(tok.text) != FIG_NONE) {
                    vfig = fig_code(tok.text);
                    lit[0] = 0; litlen = 0; next();
                } else if (!tok.literal)
                    die("a report VALUE must be a nonnumeric literal or a figurative constant");
                if (vfig == FIG_NONE || vfig == FIG_ALL) {
                    memcpy(lit, tok.text, (size_t)tok.len + 1);
                    litlen = tok.len; next();
                }
            } else if (is("SUM")) {
                /* SUM identifier ... [UPON detail ...] [RESET ON control]. An
                 * operand may be a counter defined further down, so names
                 * are kept and resolved when the section ends. */
                next();
                has_sum = 1;
                int op0 = sm.nops, u0 = sm.nupon;
                while (!tok.eof && !is(".") && !is("UPON") && !is("RESET") && !is_report_clause()) {
                    if (sm.nops >= MAXSUMOP) limit("too many SUM operands");
                    if (strlen(tok.text) > 30) die("data name too long");
                    strcpy(sm.op_name[sm.nops], tok.text); next();
                    if (is("OF") || is("IN")) {
                        next();
                        if (strlen(tok.text) > 30) die("data name too long");
                        strcpy(sm.op_qual[sm.nops], tok.text); next();
                    }
                    if (is("(")) {
                        char q[MAXQUAL][31]; int nq = 0;
                        if (sm.op_qual[sm.nops][0]) { strcpy(q[0], sm.op_qual[sm.nops]); nq = 1; }
                        sm.op_sym[sm.nops] = resolve_sym(sm.op_name[sm.nops], q, nq);
                        sm.op_sub[sm.nops] = opt_subscript();
                    }
                    sm.nops++;
                }
                if (sm.nops == op0) die("SUM needs an identifier to add");
                if (is("UPON")) {
                    next();
                    while (!tok.eof && !is(".") && !is("RESET") && !is_report_clause()) {
                        if (sm.nupon >= MAXUPON) limit("too many UPON names");
                        if (strlen(tok.text) > 30) die("data name too long");
                        strcpy(sm.upon_name[sm.nupon++], tok.text); next();
                        if (is("OF") || is("IN")) {
                            next();
                            if (strcmp(tok.text, rp->name))
                                die("an UPON name may be qualified by its report's name only -- VIII 2.20.3(2)");
                            next();
                        }
                    }
                    if (sm.nupon == u0) die("UPON needs the name of a DETAIL group");
                }
                /* An entry may have several SUM clauses for its one counter
                 * (VIII 2.20.4(3)); an UPON is for its own clause's operands. */
                for (int k = op0; k < sm.nops; k++) { sm.op_u0[k] = u0; sm.op_nu[k] = sm.nupon - u0; }
                if (is("RESET")) {
                    next(); if (is("ON")) next();
                    if (is("FINAL")) { next(); sm.reset_level = control_level(rp, -1, 1); }
                    else sm.reset_level = control_level(rp, consume_sym(), 0);
                    if (!sm.reset_level) die("RESET ON must name a control of this report -- VIII 2.20.3(4)");
                }
            } else if (is("GROUP")) {
                next(); if (is("INDICATE")) next();
                gind = 1;
            } else if (is("JUSTIFIED") || is("JUST")) {
                next(); if (is("RIGHT")) next();
                just = 1;
            } else if (is("BLANK")) {
                next(); if (is("WHEN")) next();
                if (!is("ZERO") && !is("ZEROS") && !is("ZEROES")) die("expected ZERO after BLANK WHEN");
                next();
                bwz = 1;
            } else if (is("USAGE") || is("DISPLAY")) {
                if (is("USAGE")) { next(); if (is("IS")) next(); }
                expect("DISPLAY");
            } else die("this report entry clause is not implemented yet");
        }
        expect(".");

        if (has_type) {
            if (nrgroup >= MAXRGROUP) limit("too many report groups");
            switch (ty) {
            case RG_PAGE_HEADING: case RG_PAGE_FOOTING:
                if (!rp->has_page) die("PAGE HEADING and PAGE FOOTING groups need a PAGE clause in the RD -- VIII 2.21.3(3)");
                break;
            default: break;
            }
            int *slot = ty == RG_REPORT_HEADING ? &rp->rh_group : ty == RG_PAGE_HEADING ? &rp->ph_group
                      : ty == RG_PAGE_FOOTING ? &rp->pf_group : ty == RG_REPORT_FOOTING ? &rp->rf_group
                      : ty == RG_CONTROL_HEADING ? &rp->ch_group[ctl_level]
                      : ty == RG_CONTROL_FOOTING ? &rp->cf_group[ctl_level] : NULL;
            if (slot) {
                if (*slot >= 0) die("a report may have only one group of that TYPE for that control -- VIII 2.21.3(2),(4)");
                *slot = nrgroup;
            }
            if (ng_kind != NG_NONE) {
                if (ty == RG_PAGE_HEADING || ty == RG_REPORT_FOOTING)
                    die("NEXT GROUP may not appear on a PAGE HEADING or REPORT FOOTING group -- VIII 2.15.3(5)");
                if (ty == RG_PAGE_FOOTING && ng_kind == NG_PAGE)
                    die("NEXT GROUP NEXT PAGE may not appear on a PAGE FOOTING group -- VIII 2.15.3(4)");
                if (!rp->has_page && ng_kind != NG_REL)
                    die("without a PAGE clause only NEXT GROUP PLUS may be used -- VIII 2.15.3(3)");
            }
            RGroup *g = &rgroups[nrgroup];
            memset(g, 0, sizeof *g);
            snprintf(g->name, sizeof g->name, "%s", nm);
            g->report = cur_report; g->type = ty;
            if (nm[0]) {
                /* A named group is a qualifier for its sum counters:
                 * TOTAL OF DEPT-FOOT. A hidden group of no size does that. */
                reserve_sym();
                Sym *gs = syms[nsym];
                memset(gs, 0, sizeof *gs);
                snprintf(gs->name, sizeof gs->name, "%s", nm);
                snprintf(gs->label, sizeof gs->label, "D%04d", nsym);
                gs->level = 2; gs->is_group = 1; gs->gparent = rp->lc_sym >= 0 ? syms[rp->lc_sym]->gparent : -1;
                gs->occ_parent = -1; gs->offset = wslen; gs->fd_file = -1;
                g->name_sym = nsym++;
            } else g->name_sym = -1;
            g->first_line = nrline;
            g->ng_kind = ng_kind; g->ng_n = ng_n; g->ctl_level = ctl_level;
            cur_group = nrgroup++; cur_line = -1;
        } else if (ng_kind != NG_NONE)
            die("the NEXT GROUP clause belongs on the report group entry -- VIII 2.5.2, Format 1");

        if (has_line) {
            if (cur_group < 0) die("a LINE outside any report group");
            if (nrline >= MAXRLINE) limit("too many report lines");
            RGroup *g = &rgroups[cur_group];
            if (!rp->has_page && l_abs)
                die("without a PAGE clause only LINE PLUS may be used -- VIII 2.14.3(5)");
            if (l_np) {
                if (g->nline > 0) die("NEXT PAGE may appear only in a group's first LINE clause -- VIII 2.14.3(6)");
                if (!rg_is_body(g->type) && g->type != RG_REPORT_FOOTING)
                    die("LINE ... NEXT PAGE is for body groups and the REPORT FOOTING -- VIII 2.14.3(6)");
            }
            if (g->type == RG_PAGE_FOOTING && g->nline == 0 && !l_abs)
                die("the first LINE of a PAGE FOOTING must be absolute -- VIII 2.14.3(8)");
            if (g->nline > 0) {
                const RLine *prev = &rlines[nrline - 1];
                if (l_abs && !prev->absolute)
                    die("absolute LINE clauses must precede relative ones in a group -- VIII 2.14.3(3)");
                if (l_abs && prev->absolute && l_n <= prev->n)
                    die("absolute LINE numbers in a group must ascend -- VIII 2.14.3(4)");
            }
            RLine *l = &rlines[nrline];
            memset(l, 0, sizeof *l);
            l->absolute = l_abs; l->n = l_n; l->next_page = l_np;
            l->first_fld = nrfield;
            l->at = l_abs ? l_n : g->nline > 0 && rlines[nrline - 1].at ? rlines[nrline - 1].at + l_n : 0;
            if (l->at) {
                /* The part of the page the group's TYPE may use, VIII
                 * 2.16.3(8). IKFCBL00 refuses it too (IKF1119I-E), except for
                 * two that it prints, a REPORT FOOTING too high on the page
                 * and a relative line too low: those are warnings. */
                int lo = rp->first_detail, hi = rp->last_detail;
                switch (g->type) {
                case RG_REPORT_HEADING:
                    lo = rp->heading; hi = g->ng_kind == NG_PAGE ? rp->page_limit : rp->first_detail - 1; break;
                case RG_PAGE_HEADING:    lo = rp->heading; hi = rp->first_detail - 1; break;
                case RG_CONTROL_FOOTING: hi = rp->footing; break;
                case RG_PAGE_FOOTING:    lo = rp->footing + 1; hi = rp->page_limit; break;
                case RG_REPORT_FOOTING:
                    lo = rlines[g->first_line].next_page || l_np ? rp->heading : rp->footing + 1;
                    hi = rp->page_limit; break;
                default: break;
                }
                if (l->at < lo || l->at > hi) {
                    char m[160];
                    if (lo > hi) snprintf(m, sizeof m, "the PAGE clause leaves this TYPE of group no lines -- VIII 2.16.3(8)");
                    else snprintf(m, sizeof m, "line %d is outside the lines the PAGE clause gives this TYPE of group, "
                                  "%d to %d -- VIII 2.16.3(8)", l->at, lo, hi);
                    if (l->at < rp->heading || l->at > rp->page_limit || (l_abs && g->type != RG_REPORT_FOOTING)) die(m);
                    warn_at(tok.line, m);
                }
            }
            cur_line = nrline++;
            g->nline++;
        }

        if (has_sum) {
            /* The sum counter: sized by the PICTURE, signed, packed; named
             * by the entry's data-name under the group or the report, so it
             * qualifies as TOTAL OF DEPT-FOOT or TOTAL OF report-name. */
            if (cur_group < 0 || rgroups[cur_group].type != RG_CONTROL_FOOTING)
                die("a SUM clause may appear only in a CONTROL FOOTING group -- VIII 2.20.3(3)");
            if (!pic[0]) die("a SUM entry needs a PICTURE");
            if (src != -1 || litlen >= 0) die("a SUM entry takes neither SOURCE nor VALUE");
            if (nrsum >= MAXSUM) limit("too many sum counters");
            reserve_sym();
            PicInfo pi;
            if (analyse_picture(pic, &pi) < 0) die(pi.err);
            if (pi.is_alpha || pi.digits == 0) die("a SUM entry's PICTURE must be numeric");
            Sym *cs = syms[nsym];
            memset(cs, 0, sizeof *cs);
            snprintf(cs->name, sizeof cs->name, "%s", nm[0] ? nm : "*SUM");
            snprintf(cs->label, sizeof cs->label, "D%04d", nsym);
            cs->level = 3; cs->occ_parent = -1; cs->fd_file = -1;
            cs->gparent = rgroups[cur_group].name_sym >= 0 ? rgroups[cur_group].name_sym
                        : (rp->lc_sym >= 0 ? syms[rp->lc_sym]->gparent : -1);
            cs->usage = U_COMP3; cs->digits = pi.digits; cs->scale = pi.scale; cs->is_signed = 1;
            cs->bytes = cs->elem = pi.digits / 2 + 1;
            cs->offset = wslen; wslen += cs->bytes;
            sm.sym = nsym++;
            sm.group = cur_group; sm.line = tok.line;
            rsums[nrsum++] = sm;
            if (!has_col) continue;                  /* a counter that does not print */
            src = sm.sym;                            /* the counter is the printable item's source */
            nm[0] = 0;
        }
        if (has_col || pic[0] || src != -1 || litlen >= 0) {
            if (!has_col) die("a PICTURE without COLUMN or SUM has nothing to do -- VIII 2.5.3(10)");
            if (cur_line < 0) die("a COLUMN outside any LINE -- VIII 2.5.3(10c)");
            if (nrfield >= MAXRFIELD) limit("too many report fields");
            if (!pic[0]) die("a COLUMN entry needs a PICTURE");
            if (src == -1 && litlen < 0) die("a COLUMN entry needs a SOURCE or a VALUE");
            if (src != -1 && litlen >= 0) die("a COLUMN entry takes SOURCE or VALUE, not both");
            RField *fl = &rfields[nrfield];
            memset(fl, 0, sizeof *fl);
            fl->column = column; fl->src = src; fl->sub = sub;
            strcpy(fl->pend_name, src_pend); strcpy(fl->pend_qual, src_pendq);
            if (gind) {
                if (rgroups[cur_group].type != RG_DETAIL)
                    die("GROUP INDICATE may appear only in a DETAIL group -- VIII 2.12.3(1)");
                fl->gind = 1; rgroups[cur_group].has_gind = 1;
            }
            if (litlen >= 0) { memcpy(fl->lit, lit, (size_t)litlen + 1); fl->litlen = litlen; }
            /* The field becomes an ordinary hidden item, so SOURCE placement
               reuses the existing MOVE path, editing and all. */
            reserve_sym();
            Sym *sy = syms[nsym];
            memset(sy, 0, sizeof *sy);
            snprintf(sy->label, sizeof sy->label, "D%04d", nsym);
            snprintf(sy->name, sizeof sy->name, "RPT%d", nrfield);
            sy->level = 49; sy->occ_parent = -1; sy->fd_file = -1;
            PicInfo pi;
            if (analyse_picture(pic, &pi) < 0) die(pi.err);
            sy->digits = pi.digits; sy->scale = pi.scale;
            sy->is_signed = pi.is_signed; sy->is_alpha = pi.is_alpha;
            sy->is_alphabetic = pi.is_alphabetic;
            sy->edited = pi.edited; sy->floating = pi.floating;
            sy->masklen = pi.masklen; sy->sign_char = pi.sign_char;
            sy->sign_pos = pi.sign_pos; sy->first_sel = pi.first_sel;
            sy->flt_char = pi.flt_char; sy->cur_pos = pi.cur_pos;
            sy->no_nine = pi.no_nine; sy->fillch = pi.fillch;
            sy->need_lead_start = pi.need_lead_start;
            memcpy(sy->mask, pi.mask, sizeof sy->mask);
            sy->bytes = pi.bytes;
            sy->elem = sy->bytes;
            /* In a numeric or numeric-edited field the VALUE is moved, as
             * IKFCBL00 does it (measured): ZERO is the number, edited by the
             * PICTURE -- ZZ9 prints "  0", S999 "00{" -- and SPACE, which
             * cannot go to a numeric field, is zero with a caution
             * (IKF4044I-C). It is moved when the line is printed. */
            if (!pi.is_alpha && (vfig == FIG_ZERO || vfig == FIG_SPACE)) {
                if (vfig == FIG_SPACE)
                    caution_at(tok.line, "SPACE cannot be moved to a numeric field; zero is "
                               "used instead");
                vfig = FIG_ZERO;
                fl->fig = FIG_ZERO;
            } else if (vfig != FIG_NONE) {
                if (sy->bytes > MAXTOK) die("a figurative VALUE item wider than a line");
                for (int k = 0; k < sy->bytes; k++)
                    fl->lit[k] = vfig == FIG_ALL   ? lit[k % litlen]
                               : vfig == FIG_SPACE ? ' '
                               : vfig == FIG_ZERO  ? '0'
                               : vfig == FIG_QUOTE ? '\'' : ' ';
                fl->lit[sy->bytes] = 0;
                fl->litlen = sy->bytes;
                /* A byte that is not a character is set by MVI, not
                 * written into a C'...' constant. */
                if (vfig == FIG_HIGH || vfig == FIG_LOW) fl->fig = vfig;
            }
            if (just) { if (!pi.is_alpha) die("JUSTIFIED needs an alphabetic or alphanumeric item"); sy->just = 1; }
            if (bwz)  { if (pi.is_alpha) die("BLANK WHEN ZERO needs a numeric or numeric edited item"); sy->bwz = 1; }
            sy->offset = wslen; wslen += sy->bytes;
            /* Past the line's end it would be stored past the print buffer. */
            if (column + sy->bytes - 1 > 132) die("the item runs past column 132, the end of the print line");
            /* VIII 2.9.3(2). IKFCBL00 says nothing of either (measured): an
             * overlap loses characters; the order alone does no harm. */
            int later = 0;
            for (int k = rlines[cur_line].first_fld; k < nrfield; k++) {
                int c = rfields[k].column, e = c + syms[rfields[k].sym]->bytes - 1;
                if (column <= e && c <= column + sy->bytes - 1)
                    die("the item overlaps another on the line -- VIII 2.9.3(2)");
                if (c > column) later = 1;
            }
            if (later) warn_at(tok.line, "a line's items should be in ascending COLUMN order -- VIII 2.9.3(2)");
            fl->sym = nsym++;
            rlines[cur_line].nfld++;
            nrfield++;
        } else if (!has_type && !has_line)
            die("a report entry with nothing in it");
    }
    memcpy(&recover_jb, &outer, sizeof outer);
    if (nerrors > errors0) { lex_parens = saved_parens; return; }   /* what is missing may be what was dropped */
    for (int k = 0; k < nrgroup; k++)
        if (rgroups[k].ng_kind != NG_NONE && rgroups[k].nline == 0)
            die("a NEXT GROUP clause needs a LINE clause in its group -- VIII 2.15.3(1)");
    lex_parens = saved_parens;
    for (int i = 0; i < nrfield; i++) {
        if (rfields[i].src != -2) continue;
        char q[MAXQUAL][31]; int nq = 0;
        if (rfields[i].pend_qual[0]) { strcpy(q[0], rfields[i].pend_qual); nq = 1; }
        rfields[i].src = resolve_sym(rfields[i].pend_name, q, nq);
    }
    for (int i = 0; i < nrsum; i++) {
        RSum *sm = &rsums[i];
        const Report *rp = &reports[rgroups[sm->group].report];
        for (int k = 0; k < sm->nops; k++) {
            if (sm->op_sub[k]) continue;             /* resolved with its subscript */
            char q[MAXQUAL][31]; int nq = 0;
            if (sm->op_qual[k][0]) { strcpy(q[0], sm->op_qual[k]); nq = 1; }
            sm->op_sym[k] = resolve_sym(sm->op_name[k], q, nq);
            const Sym *o = syms[sm->op_sym[k]];
            if (o->is_alpha || o->is_group) die("a SUM operand must be numeric -- VIII 2.20.3(1)");
            int j; for (j = 0; j < nrsum; j++) if (rsums[j].sym == sm->op_sym[k]) break;
            if (j < nrsum) {
                if (sm->op_nu[k]) die("with UPON, a SUM operand may not be a sum counter -- VIII 2.20.3(1)");
                if (rgroups[rsums[j].group].report != rgroups[sm->group].report
                    || rgroups[rsums[j].group].ctl_level < rgroups[sm->group].ctl_level)
                    die("a sum counter operand must be in the same or a lower-level CONTROL FOOTING -- VIII 2.20.3(1)");
            }
        }
        for (int k = 0; k < sm->nupon; k++) {
            int gi = rgroup_index(sm->upon_name[k]);
            if (gi < 0 || rgroups[gi].type != RG_DETAIL || rgroups[gi].report != rgroups[sm->group].report)
                die("UPON must name a DETAIL group of the same report -- VIII 2.20.3(2)");
            sm->upon_group[k] = gi;
        }
        if (sm->reset_level && sm->reset_level > rgroups[sm->group].ctl_level)
            die("RESET ON may not name a lower-level control than the footing's own -- VIII 2.20.3(4)");
        (void)rp;
    }
    for (int r = 0; r < nreport; r++) {
        int body = 0;
        for (int k = 0; k < nrgroup; k++)
            if (rgroups[k].report == r && rg_is_body(rgroups[k].type)) body = 1;
        if (reports[r].lc_sym >= 0 && !body)
            die("a report needs at least one body group -- VIII 2.21.3(7)");
    }
}

/* CURRENT-DATE lives at the head of WORKING-STORAGE. Declaring it as an
 * ordinary symbol rather than special-casing the resolver means it addresses,
 * moves and compares like anything else, and its PICTURE goes through
 * pic_analyse so there is no second path to keep in step. */
static void make_curdate(int *cursor)
{
    if (curdate_sym >= 0) return;
    reserve_sym();
    uses_curdate = 1;
    Sym *sy = syms[nsym];
    memset(sy, 0, sizeof *sy);
    snprintf(sy->name, sizeof sy->name, "CURRENT-DATE");
    sy->gparent = sy->occ_parent = -1;
    sy->fd_file = sy->index_sym = sy->askey_sym = sy->odo_dep = -1;
    sy->redef_from = sy->redef_cap = -1;
    snprintf(sy->label, sizeof sy->label, "D%04d", nsym);
    PicInfo pi;
    if (pic_analyse("X(8)", &pi) < 0) die(pi.err);
    sy->is_alpha = pi.is_alpha;
    sy->bytes = pi.bytes;
    sy->elem  = sy->bytes;
    sy->usage = U_DISPLAY;
    sy->level = 1;
    sy->offset = *cursor;
    *cursor += sy->bytes;
    if (*cursor > wslen) wslen = *cursor;
    curdate_sym = nsym;
    nsym++;
}

/* A binary special register, declared as an ordinary symbol for the same
 * reason CURRENT-DATE is: MOVE, arithmetic, comparison and DISPLAY all reach
 * it by the existing paths. */
static void make_binreg(int *symvar, const char *name, const char *pic, int is_signed,
                        int bytes, int *cursor)
{
    if (*symvar >= 0) return;
    reserve_sym();
    Sym *sy = syms[nsym];
    memset(sy, 0, sizeof *sy);
    snprintf(sy->name, sizeof sy->name, "%s", name);
    snprintf(sy->label, sizeof sy->label, "D%04d", nsym);
    /* Not a record of file 0, not in a table: a first use in the REPORT
     * SECTION once made file 0 variable-length (#34). */
    sy->gparent = sy->occ_parent = -1;
    sy->fd_file = sy->index_sym = sy->askey_sym = sy->odo_dep = -1;
    sy->redef_from = sy->redef_cap = -1;
    PicInfo pi;
    if (pic_analyse(pic, &pi) < 0) die(pi.err);
    sy->digits = pi.digits;
    sy->scale = pi.scale;
    sy->is_signed = is_signed;
    sy->usage = U_COMP;
    sy->bytes = bytes;
    sy->elem = sy->bytes;
    sy->level = 1;
    while (*cursor % bytes) (*cursor)++;   /* on its halfword or fullword */
    sy->offset = *cursor;
    *cursor += sy->bytes;
    if (*cursor > wslen) wslen = *cursor;
    *symvar = nsym;
    nsym++;
}

/* RETURN-CODE, PIC S9(4) COMP -- a halfword, which is what IBM's register is
 * and what R15 can carry. Reported missing by Ed Liss on H390-MVS. */
static void make_retcode(int *cursor)
{
    make_binreg(&retcode_sym, "RETURN-CODE", "S9(4)", 1, 2, cursor);
}

/* TALLY, the counter EXAMINE leaves its count in: IBM's five-digit binary
 * register, which a program may also move to and from, add to and display. */
static void make_tally(int *cursor)
{
    make_binreg(&tally_sym, "TALLY", "9(5)", 0, 4, cursor);
}

static void make_sortregs(int *cursor)
{
    make_binreg(&sortret_sym, "SORT-RETURN", "S9(4)", 1, 2, cursor);
    make_binreg(&sortsize_sym, "SORT-FILE-SIZE", "S9(8)", 1, 4, cursor);
}

/* TIME-OF-DAY: six unsigned DISPLAY digits, HHMMSS. */
static void make_tod(int *cursor)
{
    if (tod_sym >= 0) return;
    reserve_sym();
    Sym *sy = syms[nsym];
    memset(sy, 0, sizeof *sy);
    snprintf(sy->name, sizeof sy->name, "TIME-OF-DAY");
    snprintf(sy->label, sizeof sy->label, "D%04d", nsym);
    PicInfo pi;
    if (pic_analyse("9(6)", &pi) < 0) die(pi.err);
    sy->digits = pi.digits;
    sy->usage = U_DISPLAY;
    sy->bytes = sy->elem = 6;
    sy->level = 1;
    sy->gparent = sy->occ_parent = -1;
    sy->fd_file = -1; sy->index_sym = sy->askey_sym = sy->odo_dep = -1;
    sy->redef_from = sy->redef_cap = -1;
    sy->offset = *cursor;
    *cursor += sy->bytes;
    if (*cursor > wslen) wslen = *cursor;
    tod_sym = nsym;
    nsym++;
}

/* One literal of a level-88 VALUE, into a condition name's value slots. */
static void read_88_literal(char *buf, int *len, int *isstr)
{
    *isstr = 0; *len = 0;
    if (is("ZERO") || is("ZEROS") || is("ZEROES")) { strcpy(buf, "0"); next(); return; }
    if (is("SPACE") || is("SPACES")) { *isstr = 1; strcpy(buf, " "); *len = 1; next(); return; }
    if (is("LOW-VALUE") || is("LOW-VALUES"))   { *isstr = 1; buf[0] = 0; *len = 1; buf[0] = 0; next(); return; }
    if (is("HIGH-VALUE") || is("HIGH-VALUES")) { *isstr = 1; buf[0] = (char)0xFF; buf[1] = 0; *len = 1; next(); return; }
    if (tok.literal) { *isstr = 1; memcpy(buf, tok.text, (size_t)tok.len + 1); *len = tok.len; next(); return; }
    if (is_numeric_literal(tok.text)) { snprintf(buf, MAXTOK, "%s", tok.text); next(); return; }
    die("level 88 VALUE must be a literal");
}

#define ALPHABETIC_RECEIVER \
    "a numeric item, a numeric literal or ZERO may not be moved to an alphabetic item (II-75)"

/* An item a RENAMES names, qualified or not: one of its own record (II-29),
 * though another record has the name too. */
static int renamed_item(int rec01)
{
    char name[31], q[MAXQUAL][31];
    int found = -1;
    if (strlen(tok.text) > 30) die("data name too long");
    strcpy(name, tok.text);
    next();
    int nq = consume_quals(q);
    for (int i = rec01; i < nsym; i++) {
        int ok = !strcmp(syms[i]->name, name);
        for (int k = 0; ok && k < nq; k++) ok = has_ancestor(i, q[k]);
        if (!ok) continue;
        if (found >= 0) die("RENAMES: the record has more than one item of that name; qualify it");
        found = i;
    }
    if (found < 0) die("RENAMES names an item that is not in its record");
    return found;
}

/* An item made SYNCHRONIZED by the clause on itself or on the group at by must
 * be on its boundary -- 2 bytes for COMP to four digits, 4 for more and for
 * COMP-1, 8 for COMP-2 -- counted from its 01, which is on a doubleword. In a
 * table it must be there in every occurrence, so each table around it must
 * have occurrences of a multiple of the boundary: IKFCBL00 puts slack bytes
 * at the end of an occurrence for that (measured), and here it is refused. */
static void check_sync(int i, int by)
{
    const Sym *y = syms[i];
    char m[200], what[80];
    int need = y->elem, r = 0;
    if (y->usage != U_COMP && !IS_FLOAT(y)) return;
    for (int k = i; k >= 0; k--)
        if (syms[k]->level == 1 || syms[k]->level == 77) { r = y->offset - syms[k]->offset; break; }
    if (i == by) snprintf(what, sizeof what, "%s is SYNCHRONIZED but", y->name);
    else snprintf(what, sizeof what, "%s is SYNCHRONIZED but %s", syms[by]->name, y->name);
    if (r % need && y->redef_from >= 0) {
        /* Where the redefined item starts is where it must be; IKFCBL00
         * leaves it there too, with IKF2201I-C. */
        snprintf(m, sizeof m, "%s is not on its boundary; it stays where the item it redefines is", what);
        caution_at(y->dline, m);
        return;
    }
    if (r % need) {
        snprintf(m, sizeof m, "%s would need %d byte%s of padding before it to reach its boundary, "
                 "which this compiler does not insert", what, need - r % need, need - r % need == 1 ? "" : "s");
        error_at(y->dline, m);
        return;
    }
    for (int d = 0; d < y->occ_depth; d++) {
        const Sym *t = syms[y->occ_chain[d]];
        if (t->elem % need == 0) continue;
        snprintf(m, sizeof m, "%s would need %d byte%s of padding at the end of each occurrence of %s to be on "
                 "its boundary in all of them, which this compiler does not insert", what,
                 need - t->elem % need, need - t->elem % need == 1 ? "" : "s", t->name);
        error_at(y->dline, m);
        return;
    }
}

static void parse_data_division(void)
{
    if (!is("DATA")) return;
    next(); expect("DIVISION"); expect(".");
    int in_linkage = 0, first_sym = nsym;
    if (is("PROCEDURE")) return;                   /* an empty division */
    if (is("COMMUNICATION"))
        die("the COMMUNICATION SECTION is the Communication module, which "
            "COBC370 has at its null level: not implemented");
    if (is("FILE")) { next(); expect("SECTION"); expect("."); }
    else if (is("WORKING-STORAGE")) { next(); expect("SECTION"); expect("."); }
    else if (is("LINKAGE")) { next(); expect("SECTION"); expect("."); in_linkage = 1; }
    else if (!is("REPORT")) {
        char m[160];
        snprintf(m, sizeof m, "expected FILE, WORKING-STORAGE, LINKAGE or REPORT "
                 "SECTION after DATA DIVISION, found '%s'", tok.text);
        die(m);
    }
    int cur_file = -1;

    /* Open groups, innermost last. A group's size is not known until an item
     * at the same or a lower level closes it. */
    int stack[50], sp = 0;
    int redef_limit = -1;
    int cursor = 0;
    /* CURRENT-DATE is created on first use, so a mention only in COPY text
     * still finds it, and a comment does not pay for the register. */
    while (!tok.eof && !is("PROCEDURE")) {
        if (RECOVER_SET(recover_jb)) {
            /* An entry's checks run once its period has gone by, with the
             * next entry's level number in hand: then there is nothing to
             * skip. */
            if (!(after_period && (isdigit((unsigned char)tok.text[0]) || is("FD") || is("SD")
                  || is("WORKING-STORAGE") || is("LINKAGE") || is("FILE") || is("REPORT")
                  || is("RD") || is("PROCEDURE"))))
                skip_to_period();
            continue;
        }
        recovering = 1;
        if (is("COMMUNICATION"))
            die("the COMMUNICATION SECTION is the Communication module, which "
                "COBC370 has at its null level: not implemented");
        if (is("LINKAGE")) {
            next(); expect("SECTION"); expect(".");
            while (sp > 0) {
                Sym *g = syms[stack[--sp]];
                g->elem = cursor - g->offset;
                if (g->occurs > 0) { g->bytes = g->elem * g->occurs; cursor = g->offset + g->bytes; }
                else g->bytes = g->elem;
            }
            if (!in_linkage && cursor > wslen) wslen = cursor;
            in_linkage = 1;
            cursor = 0;
            cur_file = -1;      /* a linkage 01 is not another record of the last FD (#34) */
            continue;
        }
        if (is("WORKING-STORAGE")) {
            /* II-19: FILE, WORKING-STORAGE, LINKAGE, in that order;
             * IKFCBL00 refuses this one too (IKF1041I-E). */
            next(); expect("SECTION"); expect(".");
            if (in_linkage) die("the WORKING-STORAGE SECTION comes before the LINKAGE SECTION");
            while (sp > 0) {
                Sym *g = syms[stack[--sp]];
                g->elem = cursor - g->offset;
                if (g->occurs > 0) { g->bytes = g->elem * g->occurs; cursor = g->offset + g->bytes; }
                else g->bytes = g->elem;
            }
            if (cursor > wslen) wslen = cursor;
            cur_file = -1;
            continue;
        }

        if (is("REPORT")) {
            next(); expect("SECTION"); expect(".");
            while (sp > 0) {
                Sym *g = syms[stack[--sp]];
                g->elem = cursor - g->offset;
                if (g->occurs > 0) { g->bytes = g->elem * g->occurs; cursor = g->offset + g->bytes; }
                else g->bytes = g->elem;
            }
            if (cursor > wslen) wslen = cursor;
            parse_report_section();
            cursor = wslen;
            cur_file = -1;
            continue;
        }
        if (is("FD") || is("SD")) {
            /* An SD is an FD for the sort: the same record descriptions, one
             * area they all describe, and no data set of its own. */
            int is_sd = is("SD");
            next();
            while (sp > 0) {
                Sym *g = syms[stack[--sp]];
                g->elem = cursor - g->offset;
                if (g->occurs > 0) { g->bytes = g->elem * g->occurs; cursor = g->offset + g->bytes; }
                else g->bytes = g->elem;
            }
            if (cursor > wslen) wslen = cursor;
            cur_file = file_index(tok.text);
            if (cur_file < 0) die(is_sd ? "SD names a file that was not named in a SELECT"
                                        : "FD names a file that was not named in a SELECT");
            files[cur_file].sort = is_sd;
            next();
            /* The FD clauses describe what the DD statement and the label
             * already carry, so accept and ignore them -- except REPORT IS,
             * which says this file carries a report and therefore has no
             * record description of its own. */
            while (!tok.eof && !is(".")) {
                if (is("REPORT") || is("REPORTS")) {
                    next(); if (is("IS") || is("ARE")) next();
                    while (!tok.eof && !is(".") && !is("LABEL") && !is("BLOCK") && !is("RECORD")
                           && !is("DATA") && !is("VALUE") && !is("CODE-SET") && !is("RECORDING")
                           && !is("LINAGE")) {
                        if (nreport >= MAXREPORT) limit("too many reports");
                        Report *rp = &reports[nreport];
                        memset(rp, 0, sizeof *rp);
                        snprintf(rp->name, sizeof rp->name, "%s", tok.text);
                        snprintf(rp->lbl_ctl,  sizeof rp->lbl_ctl,  "RCTL%03d",  nreport);
                        snprintf(rp->lbl_body, sizeof rp->lbl_body, "RBODY%03d", nreport);
                        snprintf(rp->lbl_gen,  sizeof rp->lbl_gen,  "RFGEN%03d", nreport);
                        snprintf(rp->lbl_adv,  sizeof rp->lbl_adv,  "RADV%03d",  nreport);
                        snprintf(rp->lbl_advs, sizeof rp->lbl_advs, "RADVS%03d", nreport);
                        snprintf(rp->lbl_ejc,  sizeof rp->lbl_ejc,  "REJC%03d",  nreport);
                        snprintf(rp->lbl_ejcs, sizeof rp->lbl_ejcs, "REJCS%03d", nreport);
                        snprintf(rp->lbl_rh,   sizeof rp->lbl_rh,   "RRH%03d",   nreport);
                        snprintf(rp->lbl_pf,   sizeof rp->lbl_pf,   "RPF%03d",   nreport);
                        snprintf(rp->lbl_sng,  sizeof rp->lbl_sng,  "RSNG%03d",  nreport);
                        snprintf(rp->lbl_phy,  sizeof rp->lbl_phy,  "RPHY%03d",  nreport);
                        snprintf(rp->lbl_brk,  sizeof rp->lbl_brk,  "RBRK%03d",  nreport);
                        snprintf(rp->lbl_blank, sizeof rp->lbl_blank, "RBLK%03d", nreport);
                        for (int k = 0; k <= MAXCTL; k++) { rp->ctl_sym[k] = rp->ctl_clone[k] = -1; rp->ch_group[k] = rp->cf_group[k] = -1; }
                        rp->file = cur_file;
                        rp->lc_sym = rp->pc_sym = -1;
                        rp->rh_group = rp->ph_group = rp->pf_group = rp->rf_group = -1;
                        files[cur_file].report = nreport;    /* the last one; any marks the file */
                        nreport++;
                        next();
                    }
                    continue;
                }
                if (is("LINAGE")) {
                    /* LINAGE n LINES [WITH FOOTING AT f] [LINES AT TOP t]
                     * [LINES AT BOTTOM b], IV-15: a logical page the runtime
                     * keeps a line count for. Each is an integer or a data
                     * item, read at OPEN and again at each new page. */
                    File *lf = &files[cur_file];
                    next(); if (is("IS")) next();
                    lf->linage = linage_value(cur_file, 0);
                    if (is("LINES")) next();
                    for (;;) {
                        if (is("WITH")) next();
                        if (is("FOOTING")) {
                            next(); if (is("AT")) next();
                            lf->footing = linage_value(cur_file, 1);
                            continue;
                        }
                        if (is("LINES")) next();
                        if (is("AT")) next();
                        if (!is("TOP") && !is("BOTTOM")) break;
                        int bot = is("BOTTOM");
                        next();
                        *(bot ? &lf->bottom : &lf->top) = linage_value(cur_file, 2 + bot);
                    }
                    if (!linname[cur_file][0] && lf->linage < 1) die("LINAGE must be at least 1 line -- IV-15");
                    if (!linname[cur_file][0] && !linname[cur_file][1] && lf->footing > lf->linage)
                        die("FOOTING must not exceed LINAGE -- IV-15");
                    files[cur_file].print = 1;
                    snprintf(files[cur_file].pbuf, sizeof files[cur_file].pbuf, "FP%03d", cur_file);
                    continue;
                }
                if (is("CODE-SET")) {
                    /* IV-12: the file's character code. Only the native one
                     * is written and read here, so any other is refused
                     * rather than ignored. */
                    next(); if (is("IS")) next();
                    need_native(tok.text, tok.line, "CODE-SET");
                    next();
                    continue;
                }
                if (is("BLOCK")) {
                    /* Ignorable for QSAM and for reading ISAM, where OPEN takes
                     * everything from the label -- but an ISAM file opened
                     * OUTPUT is being *created*, so there is no label yet and
                     * the DCB has to carry BLKSIZE itself. */
                    next(); if (is("CONTAINS")) next();
                    if (!is_numeric_literal(tok.text))
                        die("BLOCK CONTAINS wants a number");
                    int nrec = atoi(tok.text); next();
                    if (is("TO")) {            /* n TO m RECORDS: m is the size */
                        next();
                        if (!is_numeric_literal(tok.text)) die("BLOCK CONTAINS n TO m");
                        nrec = atoi(tok.text); next();
                    }
                    if (nrec == 0) {
                        /* BLOCK CONTAINS 0: the block size is the DD's or the
                         * label's business -- the DCB leaves it zero. */
                        if (is("RECORDS") || is("CHARACTERS")) next();
                        files[cur_file].blk_zero = 1;
                        continue;
                    }
                    /* General rule 3 on IV-11: CHARACTERS states the physical
                     * record size outright, in character positions. RECORDS
                     * states how many logical records it holds. Rule 1 says the
                     * clause may be omitted when a block is one record, which
                     * is what a missing clause means here. */
                    if (is("CHARACTERS")) {
                        next();
                        files[cur_file].blk_chars = nrec;
                        continue;
                    }
                    if (is("RECORDS")) next();
                    files[cur_file].blk_records = nrec;
                    continue;
                }
                if (is("RECORD")) {
                    /* RECORD CONTAINS n [TO m] CHARACTERS, IV-16: a range says
                     * the records vary in length. The record descriptions say
                     * how long each is; the clause is documentation and, with
                     * TO, the mark of a variable-length file. The RECORD of
                     * DATA RECORD IS is not this clause. */
                    next();
                    if (is("IS")) next();
                    if (is("VARYING")) die("RECORD IS VARYING is a COBOL-85 clause; in COBOL-74 the record "
                                           "descriptions, or RECORD CONTAINS m TO n, say how the lengths vary");
                    if (is("CONTAINS")) next();
                    if (!is_numeric_literal(tok.text)) die("RECORD CONTAINS m TO n");
                    files[cur_file].rec_min = files[cur_file].rec_max = atoi(tok.text); next();
                    if (is("TO")) {
                        next();
                        if (!is_numeric_literal(tok.text)) die("RECORD CONTAINS m TO n");
                        files[cur_file].rec_max = atoi(tok.text); next();
                    }
                    if (is("CHARACTERS")) next();
                    continue;
                }
                if (is("RECORDING")) {
                    /* RECORDING MODE IS F, V, U or S: IBM's spelling of the
                     * record format, overriding what the descriptions imply. */
                    next(); if (is("MODE")) next(); if (is("IS")) next();
                    if (is("F") || is("V") || is("U") || is("S")) files[cur_file].recmode = tok.text[0];
                    else die("RECORDING MODE must be F, V, U or S");
                    next();
                    continue;
                }
                /* What the DD statement and the label carry: read, and nothing
                 * done with it. */
                if (is("LABEL") || is("VALUE") || is("DATA")) {
                    int data = is("DATA"), n = 0;
                    if (is("VALUE")) { next(); expect("OF"); }
                    else {
                        next();
                        if (!is("RECORD") && !is("RECORDS")) die("LABEL RECORDS or DATA RECORDS");
                        next();
                    }
                    while (!tok.eof && !is(".") && !fd_clause()) { next(); n++; }
                    if (!n) die(data ? "DATA RECORDS names the file's records" : "the clause has nothing after it");
                    continue;
                }
                {
                    char m[160];
                    snprintf(m, sizeof m, is("EXTERNAL") || is("GLOBAL") ? "%s is a COBOL-85 clause"
                             : "'%s' is not a clause of an FD or SD", tok.text);
                    die(m);
                }
            }
            expect(".");
            /* The record descriptor word for a variable-length record sits
             * in the four bytes before the record area, where QSAM expects
             * it in move mode. Every file gets the cell; only a variable
             * one uses it. */
            {
                reserve_sym();
                /* 01 items start on a doubleword; the RDW takes the four
                 * bytes before the one the record will get. */
                if (cursor > wslen) wslen = cursor;
                cursor = ((wslen + 4 + 7) & ~7) - 4;
                Sym *rw = syms[nsym];
                memset(rw, 0, sizeof *rw);
                snprintf(rw->name, sizeof rw->name, "*RDW");
                snprintf(rw->label, sizeof rw->label, "D%04d", nsym);
                rw->level = 1; rw->is_alpha = 1; rw->gparent = -1; rw->occ_parent = -1;
                rw->fd_file = -1; rw->index_sym = rw->askey_sym = -1; rw->odo_dep = -1;
                rw->redef_from = rw->redef_cap = -1;
                rw->bytes = rw->elem = 4; rw->offset = cursor;
                cursor += 4;
                if (cursor > wslen) wslen = cursor;
                files[cur_file].rdw_sym = nsym++;
            }
            continue;
        }
        if (!isdigit((unsigned char)tok.text[0]))
            die("expected a level number, FD, or a section header");
        int level = atoi(tok.text);
        if (level != 66 && level != 77 && level != 88 && (level < 1 || level > 49))
            die("level number out of range (01-49, 66, 77, or 88)");
        next();
        if (level == 66) {
            /* 66 name RENAMES d1 [THRU d2], II-29: another name for a range of
             * the record's storage, from d1's first byte to d2's last. With
             * THRU, or when d1 is a group, the new item is a group; alone
             * and elementary, it takes d1's description. It is an alias, so
             * it defines no bytes -- the emitter gives it an EQU. */
            reserve_sym();
            /* The 66 names storage the record has finished laying out, so
             * every group below the 01 closes first: a group still open has
             * no length yet, and a RENAMES THRU it came out empty (#34). */
            while (sp > 1) close_group(&cursor, stack, &sp);
            Sym *rn = syms[nsym];
            char nm[31]; snprintf(nm, sizeof nm, "%s", tok.text);
            check_user_word(nm, "a data-name");
            int rec01 = nsym - 1;
            while (rec01 >= 0 && syms[rec01]->level != 1) rec01--;
            if (rec01 < 0) die("RENAMES needs a record before it");
            for (int k = rec01; k < nsym; k++)
                if (!strcmp(syms[k]->name, nm)) die("duplicate data name in the same record");
            next();
            expect("RENAMES");
            int d1 = renamed_item(rec01);
            int d2 = d1;
            if (is("THRU") || is("THROUGH")) {
                next();
                d2 = renamed_item(rec01);
            }
            if (syms[d1]->level == 1 || syms[d1]->level == 77 || syms[d1]->is_88 ||
                syms[d2]->level == 1 || syms[d2]->level == 77 || syms[d2]->is_88)
                die("RENAMES may not name a level 01, 77 or 88 item -- II-29");
            if (syms[d1]->occurs || syms[d2]->occurs || syms[d1]->occ_parent >= 0 || syms[d2]->occ_parent >= 0)
                die("RENAMES may not name a table or anything inside one -- II-29");
            int end = syms[d2]->offset + syms[d2]->bytes;
            if (d2 != d1 && end <= syms[d1]->offset)
                die("RENAMES ... THRU must run forward through the record");
            if (d2 == d1) *rn = *syms[d1];             /* d1's own description */
            else { memset(rn, 0, sizeof *rn); rn->is_group = 1; rn->usage = U_DISPLAY; }
            snprintf(rn->name, sizeof rn->name, "%s", nm);
            snprintf(rn->label, sizeof rn->label, "D%04d", nsym);
            rn->level = 66; rn->alias = 1; rn->has_value = 0;
            rn->offset = syms[d1]->offset; rn->bytes = rn->elem = end - syms[d1]->offset;
            rn->occurs = 0; rn->occ_depth = 0; rn->occ_parent = -1;
            rn->parent = rn->index_sym = rn->askey_sym = -1;
            rn->gparent = rec01;            /* its one qualifier, II-29 */
            rn->fd_file = syms[d1]->fd_file; rn->redef_from = rn->redef_cap = -1;
            rn->linkage = syms[d1]->linkage; rn->link_area = syms[d1]->link_area;
            expect(".");
            nsym++;
            continue;
        }

        if (level == 88) {
            /* A condition name: no storage, it tests the item it follows. */
            if (nsym == 0) die("level 88 must follow a data item");
            reserve_sym();
            Sym *cn = syms[nsym];
            memset(cn, 0, sizeof *cn);
            cn->level = 88; cn->is_88 = 1;
            snprintf(cn->label, sizeof cn->label, "C%04d", nsym);
            check_user_word(tok.text, "a condition-name");
            snprintf(cn->name, sizeof cn->name, "%s", tok.text);
            /* The item it tests is the one before it, past any 88s of a
             * VALUE series. That may be a group -- a condition-name on a
             * group is legal, and compares it as alphanumeric (#34); an 88
             * written directly under a group used to skip past the group to
             * whatever elementary item preceded it. */
            int p = nsym - 1;
            while (p >= 0 && syms[p]->is_88) p--;
            if (p < 0) die("level 88 must follow a data item");
            cn->parent = p;
            cn->gparent = p;            /* FLAG OF item, the same as a data-name */
            for (int k = 0; k < nsym; k++)
                if (!strcmp(syms[k]->name, cn->name) && syms[k]->gparent == cn->gparent)
                    die("duplicate data name in the same group");
            cn->c88_next = -1;
            next();
            /* II-12: VALUE IS or VALUES ARE. */
            if (is("VALUES")) next(); else expect("VALUE");
            if (is("IS")) next();
            if (is("ARE")) next();
            /* VALUE literal-1 [THRU literal-2] [, literal-3 [THRU literal-4]] ...
             * Level 1 takes one literal; the range and the series are level
             * 2. Each further value is a hidden condition name chained from
             * the first, so the test is an OR over the chain and nothing
             * else has to know how many there were. */
            int first = nsym, prev = -1;
            for (;;) {
                if (nsym != first) reserve_sym();
                Sym *e = syms[nsym];
                if (nsym != first) {
                    memset(e, 0, sizeof *e);
                    e->level = 88; e->is_88 = 1; e->parent = p; e->gparent = p; e->c88_next = -1;
                    snprintf(e->label, sizeof e->label, "C%04d", nsym);
                    snprintf(e->name, sizeof e->name, "*88-%d", nsym); /* unnameable */
                    syms[prev]->c88_next = nsym;
                }
                read_88_literal(e->cvalue, &e->cvalue_len, &e->cvalue_str);
                if (is("THRU") || is("THROUGH")) {
                    next();
                    int hs;
                    read_88_literal(e->chi, &e->chi_len, &hs);
                    if (hs != e->cvalue_str)
                        die("VALUE ... THRU needs both literals of the same class");
                    e->has_hi = 1;
                }
                prev = nsym++;
                if (is(".")) break;
            }
            expect(".");
            continue;
        }

        while (sp > 0 && syms[stack[sp-1]]->level >= level) close_group(&cursor, stack, &sp);
        redef_limit = enclosing_cap(stack, sp);
        int fd_from = -1;
        if (level == 1 || level == 77) {
            while (sp > 0) close_group(&cursor, stack, &sp);
            redef_limit = -1;                      /* a new 01 area starts clean */
            if (in_linkage) {
                cursor = 0;                 /* the caller owns this storage */
            } else {
                /* A group at 01 never ran through the elementary path that
                   advances wslen, so record its extent before starting the next
                   01 -- otherwise the next item is laid down on top of it.
                   01 items start on a doubleword, exactly as IKFCBL00 places
                   them: interiors stay tight, so a control block handed to an
                   assembler routine has the layout that routine was written
                   for, and COMP items land aligned in the common case. */
                if (cursor > wslen) wslen = cursor;
                wslen = (wslen + 7) & ~7;
                cursor = wslen;
            }
            /* An FD may describe its record more than one way. They are not
             * separate areas: every 01 under the FD describes the same buffer,
             * implicitly redefining the first, and the record length is the
             * longest of them. */
            if (level == 1 && cur_file >= 0 && files[cur_file].rec_sym >= 0) {
                fd_from = cursor;
                cursor = syms[files[cur_file].rec_sym]->offset;
            } else if (level == 1 && cur_file >= 0 && files[cur_file].same_rec) {
                /* SAME RECORD AREA: the first record of a file whose partner
                 * already has one goes on top of the partner's, the way a
                 * file's later records go on top of its first. */
                for (int k = 0; k < nfile; k++)
                    if (k != cur_file && files[k].same_rec == files[cur_file].same_rec
                        && files[k].rec_sym >= 0) {
                        if (files[k].varrec || files[cur_file].varrec)
                            die("SAME RECORD AREA for variable-length files is not implemented yet");
                        fd_from = cursor;
                        cursor = syms[files[k].rec_sym]->offset;
                        /* The area is the first file's record; a longer one
                         * laid over it would run into whatever came after
                         * (#34). Its length is not known until the record
                         * closes, so the cap is checked there. */
                        redef_limit = syms[files[k].rec_sym]->offset + syms[files[k].rec_sym]->bytes;
                        break;
                    }
            }
        }

        reserve_sym();
        Sym *sy = syms[nsym];
        memset(sy, 0, sizeof *sy);
        snprintf(sy->label, sizeof sy->label, "D%04d", nsym);
        sy->occ_parent = -1;
        sy->index_sym = sy->askey_sym = -1;
        sy->odo_dep = -1; sy->odo_tab = 0;
        sy->redef_from = sy->redef_cap = -1;
        sy->fd_file = -1;
        for (int k = sp - 1; k >= 0; k--)
            if (syms[stack[k]]->occurs > 0) { sy->occ_parent = stack[k]; break; }
        /* The chain runs the other way: a reference names its subscripts
         * outermost first, and the address is the sum of one term per level. */
        for (int k = 0; k < sp; k++)
            if (syms[stack[k]]->occurs > 0) {
                if (sy->occ_depth >= 3)
                    die("COBOL-74 subscripts and indexes to three levels; COBOL-85 raised that to seven, and this compiler targets the earlier standard");
                sy->occ_chain[sy->occ_depth++] = stack[k];
            }
        /* Anything under a REDEFINES shares that storage as well. */
        for (int k = sp - 1; k >= 0; k--)
            if (syms[stack[k]]->alias) { sy->alias = 1; break; }
        sy->gparent = sp ? stack[sp-1] : -1;
        sy->linkage = in_linkage;
        if (in_linkage) {
            if (sp == 0) {                  /* a new 01: a new area */
                if (nlinkarea >= MAXLINK) limit("too many LINKAGE SECTION items");
                sy->link_area = nlinkarea;
                link_root[nlinkarea++] = nsym;
            } else sy->link_area = syms[stack[0]]->link_area;
        }
        sy->level = level;
        sy->dline = tok.line;
        sy->dd_entry = 1;
        if (strlen(tok.text) > 30) die("data name too long");
        if (!tok.literal && (is("PIC") || is("PICTURE") || is("VALUE") || is("USAGE") ||
                             is("OCCURS") || is("REDEFINES") || is("COMP") || is("COMP-3") ||
                             is("COMPUTATIONAL") || is("DISPLAY") || is("SYNC") || is("JUSTIFIED")))
        {
            char m[240];
            snprintf(m, sizeof m, "a data description entry needs a data-name or FILLER "
                     "after its level number in COBOL-74, and %s, a reserved word, cannot "
                     "be one (COBOL-85 lets the name be left out)", tok.text);
            die(m);
        }
        if (strcmp(tok.text, "FILLER")) check_user_word(tok.text, "a data-name");
        if (!strcmp(tok.text, "FILLER")) snprintf(sy->name, sizeof sy->name, "FILL%04d", nsym);
        else {
            strcpy(sy->name, tok.text);
            /* Legal in a different group; only a clash inside the SAME group is
             * an error, because no qualification could ever separate those. */
            for (int k = 0; k < nsym; k++)
                if (!strcmp(syms[k]->name, sy->name) && syms[k]->gparent == sy->gparent)
                    die("duplicate data name in the same group");
        }
        next();
        /* IBM's  01 NAME COPY MEMBER.  -- the COPY stands for the rest of
         * the entry, and the member's first entry header gives way to the
         * source's: its level and name are dropped, its clauses and every
         * entry after it kept. IKFCBL00 does exactly this; a member that
         * opens with clauses rather than a level number is plain text. */
        if (copy_opened && !tok.literal && is_numeric_literal(tok.text)
            && !strchr(tok.text, '.')) {
            next();                         /* the member's level number */
            if (!tok.eof && !is(".")) next();   /* and its data-name */
        }

        char pic[64] = "";
        int item_redef = (fd_from >= 0);  /* REDEFINES, or an FD's later record */
        if (fd_from >= 0) { sy->alias = 1; sy->redef_from = fd_from; }
        sy->usage = U_DISPLAY;
        int saw_usage = 0, saw_sign = 0;
        while (!tok.eof && !is(".")) {
            if (is("PIC") || is("PICTURE")) {
                next_pic();
                if (strlen(tok.text) >= sizeof pic) die("PICTURE too long");
                strcpy(pic, tok.text); next();
            } else if (is("OCCURS")) {
                next();
                if (level == 1 || level == 77)
                    die("OCCURS is not allowed at level 01 or 77 (the OCCURS clause's syntax rules; IKFCBL00's IKF2043I) -- put the table under a group");
                if (!is_numeric_literal(tok.text) || strchr(tok.text, '.'))
                    die("OCCURS needs a whole-number literal");
                sy->occurs = atoi(tok.text);
                if (sy->occurs < 1) die("OCCURS count must be positive");
                next();
                sy->odo_dep = -1;
                if (is("TO")) {
                    /* OCCURS integer-1 TO integer-2 TIMES DEPENDING ON name,
                     * III-2. Storage is laid out for integer-2; the count item
                     * says how many occurrences exist at any moment, and with
                     * that the size of every group containing the table. */
                    next();
                    if (!is_numeric_literal(tok.text) || strchr(tok.text, '.'))
                        die("OCCURS ... TO needs a whole-number literal");
                    sy->odo_min = sy->occurs;
                    sy->occurs = atoi(tok.text);
                    if (sy->occurs < sy->odo_min) die("OCCURS ... TO must not go backwards");
                    next();
                    if (is("TIMES")) next();
                    if (!is("DEPENDING")) die("OCCURS ... TO needs DEPENDING ON");
                    next(); if (is("ON")) next();
                    if (npend_odo >= MAXIDX) limit("too many DEPENDING ON tables");
                    snprintf(pend_odo[npend_odo].name, sizeof pend_odo[0].name, "%s", tok.text);
                    pend_odo[npend_odo].table = nsym;
                    npend_odo++;
                    sy->odo_dep = -2;                /* resolved later */
                    if (cur_file >= 0) die("OCCURS DEPENDING ON in a file record means variable-length records, which are not implemented; it is supported in WORKING-STORAGE and LINKAGE");
                    next();
                } else if (is("TIMES")) next();
                if (is("DEPENDING")) die("OCCURS ... DEPENDING ON needs the integer-1 TO integer-2 form -- III-2");
                for (;;) {
                    if (is("ASCENDING") || is("DESCENDING")) {
                        /* A series of key names under one word, and any
                         * number of the clauses: the keys are ranked in the
                         * order written. */
                        int desc = is("DESCENDING");
                        next(); if (is("KEY")) next(); if (is("IS")) next();
                        do {
                            if (npend_idx >= MAXIDX) limit("too many indexed tables");
                            snprintf(pend_idx[npend_idx].key,
                                     sizeof pend_idx[0].key, "%s", tok.text);
                            pend_idx[npend_idx].table = nsym;
                            pend_idx[npend_idx].desc = desc;
                            npend_idx++;
                            next();
                        } while (!tok.eof && !is(".") && !is_data_clause());
                        continue;
                    }
                    if (is("INDEXED")) {
                        next(); if (is("BY")) next();
                        /* A series: INDEXED BY IA, IB names two indexes for
                         * one table, and the scanner has already dropped the
                         * comma. Keep taking names until a clause word turns
                         * up. */
                        do {
                            if (npend_idx >= MAXIDX) limit("too many indexed tables");
                            check_user_word(tok.text, "an index-name");
                            snprintf(pend_idx[npend_idx].name,
                                     sizeof pend_idx[0].name, "%s", tok.text);
                            pend_idx[npend_idx].table = nsym;
                            npend_idx++;
                            next();
                        } while (!tok.eof && !is(".") && !is_data_clause());
                        continue;
                    }
                    break;
                }
            } else if (is("REDEFINES")) {
                /* The redefining item is laid down on top of the redefined one:
                 * point the cursor at it so this item and everything
                 * subordinate to it takes the same offsets. II-27: the
                 * redefined name is a preceding item at this level, so an
                 * unqualified name takes the nearest earlier one in this
                 * group -- not the first KIND in the whole program. */
                next();
                char rnm[31], rq[MAXQUAL][31];
                if (strlen(tok.text) > 30) die("data name too long");
                snprintf(rnm, sizeof rnm, "%s", tok.text);
                next();
                int rnq = consume_quals(rq);
                int t = -1;
                if (rnq) t = resolve_sym(rnm, rq, rnq);
                else {
                    for (int k = nsym - 1; k >= 0; k--)
                        if (!strcmp(syms[k]->name, rnm) && syms[k]->level == level
                            && syms[k]->gparent == sy->gparent) { t = k; break; }
                    if (t < 0) t = resolve_sym(rnm, rq, 0);
                }
                if (syms[t]->level != level)
                    die("REDEFINES must name an item at the same level");
                /* II-28, general rule 3: the redefinition follows the area it
                 * redefines, with no entry between that defines new
                 * character positions. IKFCBL00 makes this a caution
                 * (IKF2154I-C) and leaves the layout to guesswork; it is an
                 * error here. Another redefinition of the same area may come
                 * between. */
                for (int k = nsym - 1; k > t; k--) {
                    if (syms[k]->is_88 || syms[k]->is_switch || syms[k]->level > level) continue;
                    if (syms[k]->level == level && syms[k]->alias) continue;
                    char m[200];
                    snprintf(m, sizeof m, "%s comes between %s and the REDEFINES of it; "
                             "a REDEFINES must follow the item it redefines",
                             syms[k]->name, syms[t]->name);
                    die(m);
                }
                /* II-27, syntax rule 5. IKFCBL00 warns (IKF2123I-W) and
                 * redefines the whole table, which is what happens here. */
                if (syms[t]->occurs > 0) {
                    char m[160];
                    snprintf(m, sizeof m, "%s has OCCURS, which the item a REDEFINES "
                             "names may not have; the whole table is redefined", syms[t]->name);
                    warn(m);
                }
                sy->alias = 1;
                item_redef = 1;
                /* The state belongs to the item, not to the parse: a group
                 * REDEFINES stays open across all of its subordinates, and
                 * redefinitions nest. */
                sy->redef_from = cursor;
                cursor = syms[t]->offset;
                sy->redef_cap = syms[t]->offset + syms[t]->bytes;
                redef_limit = sy->redef_cap;
            } else if (is("JUST") || is("JUSTIFIED")) {
                /* JUSTIFIED RIGHT, II-16: on the way in the data is aligned at
                 * the right of the receiver and space filled on the left, and
                 * a sender that is too long loses its LEFT-hand characters
                 * rather than its right. Only an alphabetic or alphanumeric
                 * receiver may carry it. */
                next(); if (is("RIGHT")) next();
                sy->just = 1;
            } else if (is("BLANK")) {
                /* BLANK WHEN ZERO, II-14: when the value stored is zero the
                 * item is filled with spaces. Numeric or numeric edited,
                 * USAGE DISPLAY only (syntax rule 1). */
                next(); if (is("WHEN")) next();
                if (!is("ZERO") && !is("ZEROS") && !is("ZEROES")) die("expected ZERO after BLANK WHEN");
                next();
                sy->bwz = 1;
            } else if (is("SIGN") || is("LEADING") || is("TRAILING")) {
                /* [SIGN IS] {LEADING|TRAILING} [SEPARATE CHARACTER], II-31.
                 * Without SEPARATE the sign is an overpunch on the leading or
                 * trailing digit and the S costs nothing; with it the sign is
                 * its own character position, '+' or '-', and the S is counted
                 * in the size. Trailing overpunch is what this compiler does
                 * when no clause is given, which is the implementor's choice
                 * general rule 2 leaves open. */
                if (is("SIGN")) { next(); if (is("IS")) next(); }
                saw_sign = 1;
                if (is("LEADING")) { sy->sgn_lead = 1; next(); }
                else if (is("TRAILING")) next();
                else die("SIGN IS needs LEADING or TRAILING");
                if (is("SEPARATE")) { sy->sgn_sep = 1; next(); if (is("CHARACTER")) next(); }
            } else if (is("SYNC") || is("SYNCHRONIZED")) {
                /* Accepted, then verified. This compiler lays items out with no
                 * padding, so SYNC is a no-op exactly when every binary item
                 * under the group already sits on its natural boundary. Where
                 * that is not so the layout would silently differ from what the
                 * clause asks for, which is refused rather than guessed at. */
                sy->sync = 1;
                next();
                if (is("LEFT") || is("RIGHT")) next();
            } else if (is("USAGE")) { next(); if (is("IS")) next(); saw_usage = 1; }
            else if (is("COMP") || is("COMPUTATIONAL")) { sy->usage = U_COMP; saw_usage = 1; next(); }
            else if (is("COMP-3") || is("COMPUTATIONAL-3")) { sy->usage = U_COMP3; saw_usage = 1; next(); }
            else if (is("COMP-1") || is("COMPUTATIONAL-1")) { sy->usage = U_COMP1; saw_usage = 1; next(); }
            else if (is("COMP-2") || is("COMPUTATIONAL-2")) { sy->usage = U_COMP2; saw_usage = 1; next(); }
            else if (is("INDEX")) {
                /* An index data item holds a value corresponding to an
                 * occurrence number, in a form the implementor chooses. This
                 * compiler keeps the occurrence number itself, exactly as an
                 * index-name does, so SET between the two is a plain move.
                 * It has no PICTURE -- the standard forbids one. */
                sy->usage = U_COMP; sy->is_index = 1; saw_usage = 1; next();
            }
            else if (is("DISPLAY")) { sy->usage = U_DISPLAY; saw_usage = 1; next(); }
            else if (is("VALUE")) {
                value_line = tok.line;
                next(); if (is("IS")) next();
                int all = is("ALL") && !tok.literal;
                if (all) next();          /* redundant before a figurative constant (I-81) */
                if (is("ZERO") || is("ZEROS") || is("ZEROES")) { strcpy(sy->value, "0"); sy->has_value = 1; sy->value_zero = 1; next(); }
                else if (is("SPACE") || is("SPACES")) { sy->has_value = 2; next(); }
                else if (is("LOW-VALUE")  || is("LOW-VALUES"))  { sy->has_value = 4; next(); }
                else if (is("HIGH-VALUE") || is("HIGH-VALUES")) { sy->has_value = 5; next(); }
                else if (is("QUOTE")      || is("QUOTES"))      { sy->has_value = 6; next(); }
                else if (all) {
                    /* ALL literal, level 2: the unit is kept and repeated to
                     * the item's width when the storage is laid down. */
                    if (!tok.literal) die("VALUE ALL must be followed by a nonnumeric literal or a figurative constant");
                    sy->has_value = 7;
                    snprintf(sy->value, sizeof sy->value, "%s", tok.text);
                    next();
                }
                else if (tok.literal) {
                    sy->has_value = 3;
                    snprintf(sy->value, sizeof sy->value, "%s", tok.text);
                    next();
                } else if (is_numeric_literal(tok.text)) {
                    sy->has_value = 1;
                    snprintf(sy->value, sizeof sy->value, "%s", tok.text);
                    next();
                } else die("VALUE must be a numeric or nonnumeric literal");
            } else {
                char m[160];
                /* OS/VS COBOL's binary spelling, refused by IKFCBL00 too
                 * (IKF1037I-E); COMP is the binary usage here. */
                if (is("COMP-4") || is("COMPUTATIONAL-4"))
                    snprintf(m, sizeof m, "%s is OS/VS COBOL's, not IKFCBL00's "
                             "or COBOL-74's; COMP is binary", tok.text);
                else
                    snprintf(m, sizeof m, "clause '%s' is not implemented yet", tok.text);
                die(m);
            }
        }
        expect(".");

        /* VALUE means nothing in the FILE or LINKAGE SECTION, whose storage
         * is the record area or the caller's: II-29 allows it there only in
         * a condition-name entry. IKFCBL00 takes it as comment, with
         * IKF2125I-W, and so does this. */
        if (sy->has_value && (in_linkage || cur_file >= 0)) {
            warn_at(value_line, "VALUE in the FILE or LINKAGE SECTION is taken as "
                    "comment; only a condition-name's VALUE means something there");
            sy->has_value = 0; sy->value_zero = 0;
        }
        if (sy->has_value) {
            /* II-29: not in an entry with REDEFINES or under one (IKFCBL00's
             * IKF2119I-E), and not under a group that has VALUE itself. */
            if (item_redef || sy->alias)
                die_at(value_line, "VALUE is not allowed in an entry with REDEFINES, "
                       "or in one under it");
            for (int k = 0; k < sp; k++)
                if (syms[stack[k]]->has_value)
                    die_at(value_line, "VALUE is not allowed under a group that has "
                           "VALUE itself");
        }
        for (int k = 0; k < sp; k++)
            if (syms[stack[k]]->has_value) {
                /* II-29: the group's VALUE is laid down as characters, so
                 * nothing under it may be other than DISPLAY, JUSTIFIED or
                 * SYNCHRONIZED. */
                if ((saw_usage && sy->usage != U_DISPLAY) || sy->is_index || sy->just || sy->sync)
                    die_at(sy->dline, "under a group with VALUE, an item may not have USAGE other "
                        "than DISPLAY, JUSTIFIED or SYNCHRONIZED");
                sy->in_gvalue = 1;
            }

        /* USAGE and SIGN on a group apply to every elementary item that does
         * not carry its own -- II-17, II-31. Walk enclosing groups, inner
         * first, so a nested USAGE wins. */
        if (!saw_usage || !saw_sign) {
            for (int k = sp - 1; k >= 0; k--) {
                const Sym *g = syms[stack[k]];
                if (!saw_usage && (g->usage != U_DISPLAY || g->is_index)) {
                    sy->usage = g->usage;
                    sy->is_index = g->is_index;
                    saw_usage = 1;
                }
                if (!saw_sign && (g->sgn_lead || g->sgn_sep)) {
                    sy->sgn_lead = g->sgn_lead;
                    sy->sgn_sep = g->sgn_sep;
                    saw_sign = 1;
                }
            }
        }

        int under = atoi(tok.text);           /* the next entry's level */
        if (!pic[0] && sy->is_index && !(under > level && under < 50 && level < 50)) {
            /* USAGE IS INDEX carries no PICTURE but is elementary all the
             * same: a signed fullword holding an occurrence number. */
            if (sy->has_value) die_at(value_line, "VALUE is not allowed on a USAGE INDEX item");
            sy->digits = 9; sy->scale = 0; sy->is_signed = 1;
            sy->bytes = 4;
            sy->elem = sy->bytes;
            if (sy->occurs > 0) { sy->occ_parent = nsym;
            if (sy->occ_depth >= 3) die_at(sy->dline, "COBOL-74 subscripts and indexes to three levels; COBOL-85 raised that to seven, and this compiler targets the earlier standard");
            sy->occ_chain[sy->occ_depth++] = nsym; sy->bytes = sy->elem * sy->occurs; }
            sy->offset = cursor;
            cursor += sy->bytes;
            if (!in_linkage && (level == 1 || level == 77) && cursor > wslen) wslen = cursor;
            nsym++;
            continue;
        }
        if (!pic[0] && !IS_FLOAT(sy)) {
            /* No PICTURE: this is a group, and the items that follow are its
             * subordinates. Its size is filled in when it closes. A COMP-1 or
             * COMP-2 item has no PICTURE either and is elementary. */
            sy->is_group = 1;
            /* A group that itself carries OCCURS is the innermost table of a
             * reference to it, so it goes on the end of its own chain. Its
             * element size is not known until it closes, which is fine: the
             * chain stores the symbol, and the size is read at codegen. */
            if (sy->occurs > 0) {
                sy->occ_parent = nsym;
                if (sy->occ_depth >= 3) die_at(sy->dline, "COBOL-74 subscripts and indexes to three levels; COBOL-85 raised that to seven, and this compiler targets the earlier standard");
                sy->occ_chain[sy->occ_depth++] = nsym;
            }
            sy->offset = cursor;
            if (sy->has_value) {
                /* II-29: a group's VALUE is a nonnumeric literal or a
                 * figurative constant, laid down over the whole group as
                 * characters, whatever is under it. */
                if (sy->has_value == 1 && !sy->value_zero)
                    die_at(value_line, "VALUE on a group item must be a nonnumeric "
                           "literal or a figurative constant");
                if (sy->occurs > 0 || sy->occ_parent >= 0)
                    die_at(value_line, "VALUE is not allowed on an item with OCCURS, or on one under it (the VALUE clause's syntax rules; IKFCBL00's IKF2149I) -- set the table in the Procedure Division");
                if (sy->usage != U_DISPLAY || sy->is_index || sy->sync || sy->just)
                    die_at(value_line, "a group with VALUE must be USAGE DISPLAY");
                if (sy->value_zero) { sy->has_value = 7; strcpy(sy->value, "0"); }
            }
            if (sp >= 50) limit("group nesting too deep");
            if (cur_file >= 0 && level == 1) {
                sy->fd_file = cur_file;
                if (files[cur_file].rec_sym < 0) files[cur_file].rec_sym = nsym;
            }
            stack[sp++] = nsym;
            nsym++;
            if (level == 1 || level == 77) { /* wslen advances when it closes */ }
            continue;
        }

        if (IS_FLOAT(sy)) {
            /* IBM's hexadecimal floating point (#40): COMP-1 is the short
             * form, 4 bytes, about 7 digits; COMP-2 the long, 8 bytes, about
             * 17. No PICTURE, as IKFCBL00 has it; VALUE is a numeric literal,
             * the floating form (1.5E+00) included. The digit counts are what
             * DISPLAY shows and what IBM's does. */
            if (pic[0]) die_at(sy->dline, "a COMP-1 or COMP-2 item takes no PICTURE");
            if (sy->sgn_lead || sy->sgn_sep || sy->just || sy->bwz)
                die_at(sy->dline, "SIGN, JUSTIFIED and BLANK WHEN ZERO do not apply to a floating-point item");
            if (sy->has_value && sy->has_value != 1)
                die_at(value_line, "VALUE on a floating-point item must be a numeric literal");
            if (sy->has_value && (sy->occurs > 0 || sy->occ_parent >= 0))
                die_at(value_line, "VALUE is not allowed on an item with OCCURS, or on one under it (the VALUE clause's syntax rules; IKFCBL00's IKF2149I) -- set the table in the Procedure Division");
            sy->digits = sy->usage == U_COMP2 ? 17 : 8;
            sy->scale = 0; sy->is_signed = 1;
            sy->bytes = sy->usage == U_COMP2 ? 8 : 4;
        } else {
            /* COBOL-74's VALUE clause may not appear in an entry with OCCURS
             * or in one subordinate to it (only COBOL-85 allows that), and
             * IKFCBL00 refuses both (IKF2149I). This compiler once laid the
             * value into the first occurrence only, so every other one held
             * whatever the storage did -- a table that worked when storage
             * happened to be zero (#34). Condition-names are the exception
             * and never reach here. */
            if (sy->has_value && (sy->occurs > 0 || sy->occ_parent >= 0))
                die_at(value_line, "VALUE is not allowed on an item with OCCURS, or on one under it (the VALUE clause's syntax rules; IKFCBL00's IKF2149I) -- set the table in the Procedure Division");
            PicInfo pi;
            if (analyse_picture(pic, &pi) < 0) die_at(sy->dline, pi.err);
            sy->digits = pi.digits; sy->scale = pi.scale;
            sy->is_signed = pi.is_signed; sy->is_alpha = pi.is_alpha;
            sy->is_alphabetic = pi.is_alphabetic;
            sy->edited = pi.edited; sy->floating = pi.floating;
            sy->masklen = pi.masklen;
            sy->sign_char = pi.sign_char;
            sy->sign_pos = pi.sign_pos;
            sy->first_sel = pi.first_sel;
            sy->flt_char = pi.flt_char; sy->cur_pos = pi.cur_pos;
            sy->no_nine = pi.no_nine; sy->fillch = pi.fillch;
            sy->need_lead_start = pi.need_lead_start;
            memcpy(sy->mask, pi.mask, sizeof sy->mask);
            if (pi.is_alpha) {
                /* The figurative ZERO is the character 0 in every position of
                 * an alphanumeric item, which is ALL '0'. A numeric literal
                 * there is still refused. */
                if (sy->has_value == 1 && sy->value_zero) { sy->has_value = 7; strcpy(sy->value, "0"); }
                if (sy->has_value == 1)
                    die_at(value_line, "a numeric literal cannot be the VALUE of an "
                           "alphanumeric item; write it as a nonnumeric literal");
                sy->bytes = pi.bytes;
                /* IKFCBL00's IKF2126I-C: truncated to the PICTURE. */
                if (sy->has_value == 3 && (int)strlen(sy->value) > pi.bytes)
                    caution_at(value_line, "the VALUE literal is longer than the item; "
                               "it is cut to the PICTURE's length");
            } else {
                if (sy->has_value == 2 && !pi.edited)
                    die_at(value_line, "VALUE SPACES is alphanumeric; a numeric item takes ZERO");
                if (sy->has_value == 3 && !pi.edited)
                    die_at(value_line, "a nonnumeric literal cannot be the VALUE of a "
                           "numeric item; write it as a numeric literal");
                if (sy->has_value >= 4)
                    die_at(value_line, "VALUE LOW-VALUES, HIGH-VALUES and QUOTES are only "
                        "implemented on PIC X items");
                if (sy->has_value == 1) {
                    value_fits(sy->value, pi.digits, pi.scale);
                    char scaled[34];
                    scale_literal(sy->value, sy->scale, scaled, sizeof scaled);
                    strcpy(sy->value, scaled);
                }
                if (sy->just && !pi.is_alpha)
                    die_at(sy->dline, "JUSTIFIED applies only to an alphabetic or "
                        "alphanumeric item -- syntax rule 1 on II-16");
                if (pi.edited) {
                    if (sy->usage != U_DISPLAY)
                        die_at(sy->dline, "an edited PICTURE must be USAGE DISPLAY");
                    /* II-29: a numeric-edited item's VALUE is nonnumeric,
                     * the characters as they are to stand. */
                    if (sy->has_value == 1)
                        die_at(value_line, "the VALUE of a numeric-edited item is a "
                               "nonnumeric literal, the characters as they are to stand");
                    if (sy->has_value >= 4)
                        die_at(value_line, "VALUE LOW-VALUES, HIGH-VALUES and QUOTES "
                               "are only implemented on PIC X items");
                    if (sy->has_value == 3 && (int)strlen(sy->value) > pi.bytes)
                        caution_at(value_line, "the VALUE literal is longer than the item; "
                                   "it is cut to the PICTURE's length");
                    sy->bytes = pi.bytes;
                } else switch (sy->usage) {
                case U_DISPLAY:
                    if ((sy->sgn_lead || sy->sgn_sep) && !pi.is_signed)
                        die_at(sy->dline, "a SIGN clause needs an S in the PICTURE -- syntax "
                            "rule 1 on II-31");
                    if (pi.digits > 18)
                        die_at(sy->dline, "18 digits is the standard's ceiling");
                    if (pi.digits > 16 && (sy->sgn_lead || sy->sgn_sep))
                        die_at(sy->dline, "a SIGN clause on an item of more than 16 digits is "
                            "not implemented: the conversion is already split");
                    /* P occupies no character position -- II-21. pi.bytes is
                     * the stored width; pi.digits counts P as well. */
                    sy->bytes = pi.bytes + (sy->sgn_sep ? 1 : 0);
                    break;
                case U_COMP3:
                    if (sy->sgn_lead || sy->sgn_sep)
                        die_at(sy->dline, "the SIGN clause applies only to USAGE DISPLAY -- "
                            "syntax rule 2 on II-31");
                    sy->bytes = pi.bytes / 2 + 1; break;
                case U_COMP:
                    if (pi.digits <= 4)      sy->bytes = 2;
                    else if (pi.digits <= 9) sy->bytes = 4;
                    else die_at(sy->dline, "COMP wider than 9 digits needs doubleword "
                             "arithmetic, which S/370 does not have and this "
                             "compiler does not emulate");
                    break;
                }
            }
            if (sy->bwz && sy->usage != U_DISPLAY)
                die_at(sy->dline, "BLANK WHEN ZERO applies only to USAGE DISPLAY -- syntax "
                    "rule 1 on II-14");
        }
        sy->elem = sy->bytes;
        if (sy->occurs > 0) {
            sy->occ_parent = nsym;
            if (sy->occ_depth >= 3) die_at(sy->dline, "COBOL-74 subscripts and indexes to three levels; COBOL-85 raised that to seven, and this compiler targets the earlier standard");
            sy->occ_chain[sy->occ_depth++] = nsym;          /* an elementary table is its own */
            sy->bytes = sy->elem * sy->occurs;
        }
        sy->offset = cursor;
        cursor += sy->bytes;
        if (item_redef) {
            /* Only the item that carries REDEFINES resumes the cursor. A group
             * redefinition's SUBORDINATES must keep walking forward through the
             * aliased area -- resuming there would drop every field after the
             * first on top of the end of the redefined item. A group resumes
             * when it closes, in the pop below.
             *
             * An elementary redefinition may also be shorter than what it
             * covers, and the item after it still follows the ORIGINAL. */
            /* II-28, general rule 2: below 01 a redefinition is the same
             * size as the area. A longer one is IKFCBL00's IKF2118I-W, and
             * as there the items after it follow the longer. */
            if (level != 1 && sy->redef_cap >= 0 && cursor > sy->redef_cap)
                warn_at(sy->dline, "this REDEFINES is longer than the item it redefines; "
                        "what follows it comes after the longer");
            if (sy->redef_from > cursor) cursor = sy->redef_from;
            redef_limit = enclosing_cap(stack, sp);
        }
        if (redef_limit >= 0 && cursor > redef_limit)
            die("a REDEFINES may not be longer than the item it redefines");
        if (!in_linkage && (level == 1 || level == 77) && cursor > wslen) wslen = cursor;
        if (cur_file >= 0 && level == 1) {
            sy->fd_file = cur_file;
            if (files[cur_file].rec_sym < 0) files[cur_file].rec_sym = nsym;
        }
        nsym++;
    }
    while (sp > 0) {
        close_group(&cursor, stack, &sp);
    }
    if (cursor > wslen) wslen = cursor;

    /* SYNCHRONIZED is a promise about alignment; check it holds. */
    for (int i = 0; i < nsym; i++) {
        if (!syms[i]->sync) continue;
        if (!syms[i]->is_group) { check_sync(i, i); continue; }
        for (int k = i + 1; k < nsym && syms[k]->level > syms[i]->level; k++)
            if (!syms[k]->is_group && !syms[k]->is_88) check_sync(k, i);
    }

    recovering = 0;                 /* past the entries: an error here is the end */
    /* DEPENDING ON: find the count item, and mark every group that contains
     * the table so its size is known to be a run-time quantity. Rule 5 on
     * III-2 puts the table last in its record, so nothing after it moves. */
    for (int k = 0; k < npend_odo; k++) {
        int t = pend_odo[k].table;
        int dep = lookup(pend_odo[k].name);
        if (dep < 0) die("DEPENDING ON names an item that was not declared");
        if (syms[dep]->is_alpha || syms[dep]->is_group || syms[dep]->scale)
            die("DEPENDING ON needs an integer item");
        syms[t]->odo_dep = dep;
        for (int g = syms[t]->gparent; g >= 0; g = syms[g]->gparent) {
            if (syms[g]->odo_tab > 0) die("a group may contain only one OCCURS DEPENDING ON table");
            syms[g]->odo_tab = t;
        }
        /* the table must be the last thing in its record */
        int lvl = syms[t]->level;
        for (int j = t + 1; j < nsym && syms[j]->level > lvl; j++) ;
        int rec = t; while (syms[rec]->gparent >= 0) rec = syms[rec]->gparent;
        int endrec = rec + 1;
        while (endrec < nsym && syms[endrec]->level > syms[rec]->level && syms[endrec]->level != 77) endrec++;
        for (int j = t + 1; j < endrec; j++)
            if (syms[j]->level <= lvl && !syms[j]->is_88)
                die("an OCCURS DEPENDING ON table must be the last item in its record -- rule 5 on III-2");
    }

    /* LINAGE-COUNTER: one hidden COMP halfword per LINAGE file, starting at 1.
     * With more than one, a program says LINAGE-COUNTER OF file-name; the
     * file is no symbol, so has_ancestor knows it. */
    {
        for (int i = 0; i < nfile; i++) {
            if (!files[i].linage) continue;
            reserve_sym();
            Sym *lc = syms[nsym];
            memset(lc, 0, sizeof *lc);
            lc->level = 77;
            lc->occ_parent = lc->index_sym = lc->askey_sym = lc->gparent = lc->parent = -1;
            lc->odo_dep = -1; lc->fd_file = lc->redef_from = lc->redef_cap = -1;
            snprintf(lc->label, sizeof lc->label, "D%04d", nsym);
            snprintf(lc->name, sizeof lc->name, "LINAGE-COUNTER");
            lc->usage = U_COMP; lc->digits = 4; lc->bytes = lc->elem = 2;
            wslen = (wslen + 7) & ~7;
            lc->offset = wslen; wslen += 2;
            lc->has_value = 1; strcpy(lc->value, "1");
            files[i].lc_sym = nsym;
            nsym++;
        }
    }

    /* Index items, appended after everything the program declared. COBOL says
     * an index holds a displacement; this one holds the occurrence number,
     * which is what the subscript machinery already expects and is
     * indistinguishable from outside since nothing else may touch it. */
    for (int k = 0; k < npend_idx; k++) {
        if (!pend_idx[k].name[0]) {
            /* a KEY entry: no index item, just the key on the table */
            int ks = lookup(pend_idx[k].key);
            if (ks < 0) die("ASCENDING/DESCENDING KEY names an item that was not declared");
            Sym *tb = syms[pend_idx[k].table];
            if (tb->nkeys >= 8) limit("too many KEY items on one table");
            if (tb->askey_sym < 0) tb->askey_sym = ks;
            tb->keys[tb->nkeys] = ks; tb->keydesc[tb->nkeys] = pend_idx[k].desc; tb->nkeys++;
            continue;
        }
        reserve_sym();
        Sym *ix = syms[nsym];
        memset(ix, 0, sizeof *ix);
        ix->level = 77;
        ix->occ_parent = ix->index_sym = ix->askey_sym = ix->gparent = -1;
        snprintf(ix->label, sizeof ix->label, "D%04d", nsym);
        snprintf(ix->name, sizeof ix->name, "%s", pend_idx[k].name);
        if (lookup(ix->name) >= 0) die("INDEXED BY name is already declared");
        /* A signed fullword holding the occurrence number -- the same shape
         * as USAGE IS INDEX. It was a halfword until 2026-09-07, which capped
         * a table at 32767 entries and, worse, did so silently: past that the
         * bound compare never succeeded and a serial SEARCH took AT END. */
        ix->usage = U_COMP; ix->digits = 9; ix->is_signed = 1; ix->is_index = 1;
        ix->bytes = ix->elem = 4;
        wslen = (wslen + 7) & ~7;
        ix->offset = wslen; wslen += 4;
        ix->has_value = 1; strcpy(ix->value, "0");
        ix->index_of = pend_idx[k].table + 1;
        if (syms[pend_idx[k].table]->index_sym < 0)
            syms[pend_idx[k].table]->index_sym = nsym;   /* the first one wins */
        nsym++;
    }

    for (int i = 0; i < nfile; i++) {
        if (files[i].report >= 0) {
            if (files[i].vsam) {
                char m[200];
                snprintf(m, sizeof m, "a report is written to a sequential file, and ASSIGN gives %s "
                         "to VSAM: write ASSIGN TO UT-S-ddname", files[i].name);
                die(m);
            }
            /* ASA byte, the CODE when any report on the file has one (all
             * must then, 2.7.3(2)), and 132 columns. */
            int code = 0, plain = 0;
            for (int r = 0; r < nreport; r++)
                if (reports[r].file == i) { if (reports[r].has_code) code = 1; else plain = 1; }
            if (code && plain) die("CODE must be given for all the reports of a file or none -- VIII 2.7.3(2)");
            files[i].reclen = code ? 135 : 133;
            continue;
        }
        if (files[i].rec_sym < 0) die("an FD has no record description");
        files[i].reclen = 0;
        int minrec = 0;
        for (int k = 0; k < nsym; k++)
            if (syms[k]->fd_file == i) {
                if (syms[k]->bytes > files[i].reclen) files[i].reclen = syms[k]->bytes;
                if (syms[k]->level == 1 && (!minrec || syms[k]->bytes < minrec)) minrec = syms[k]->bytes;
            }
        /* Variable-length records, as IBM's compilers decide it: RECORDING
         * MODE V says so; RECORD CONTAINS m TO n says so; record descriptions
         * of different lengths say so unless RECORDING MODE F. */
        if (files[i].recmode == 'U' || files[i].recmode == 'S')
            die("RECORDING MODE U and S are not implemented -- undefined-length and spanned records");
        if (files[i].vsam && files[i].org != 2) {
            files[i].reclens = minrec != files[i].reclen;
            for (int k = 0; k < nsym; k++)
                if (syms[k]->fd_file == i && syms[k]->level == 1 && var_len(syms[k])) files[i].reclens = 1;
        }
        if (files[i].vsam || files[i].isam || files[i].sort) files[i].varrec = 0;   /* their records carry no RDW */
        else if (files[i].recmode == 'V') files[i].varrec = 1;
        else if (files[i].recmode == 'F') files[i].varrec = 0;
        else if (files[i].rec_max > files[i].rec_min || minrec != files[i].reclen) files[i].varrec = 1;
        if (files[i].varrec && files[i].rec_max > files[i].reclen) files[i].reclen = files[i].rec_max;
        if (files[i].recmode == 'V' && (files[i].vsam || files[i].isam))
            die("RECORDING MODE V is for sequential (QSAM) files; VSAM and ISAM records carry no RDW");
        if (keyname[i][0]) files[i].key_sym = need_sym(keyname[i]);
        for (int k = 0; k < files[i].nalt; k++) {
            files[i].alt_sym[k] = need_sym(altname[i][k]);
            files[i].alt_dup[k] = altdup[i][k];
        }
        if (nomname[i][0]) files[i].nominal_sym = need_sym(nomname[i]);
        for (int k = 0; k < 4; k++) if (linname[i][k]) {
            LinName *ln = linname[i][k];
            int y = resolve_sym(ln->name, ln->q, ln->nq);
            const Sym *ys = syms[y];
            if (chars_cat(ys) || IS_FLOAT(ys) || ys->is_index || ys->scale || ys->is_signed || ys->occ_depth)
                die_at(ln->line, "LINAGE, FOOTING, TOP and BOTTOM take an unsigned integer item, "
                       "not in a table -- IV-15");
            files[i].lin_sym[k] = y + 1;
        }
        if (statname[i][0]) {
            files[i].status_sym = need_sym(statname[i]);
            const Sym *st = syms[files[i].status_sym];
            if (!(st->is_alpha || st->is_group) || st->bytes != 2)
                die("FILE STATUS must be a two-character alphanumeric item");
        }
        if (files[i].isam == 2 && files[i].nominal_sym < 0)
            die("ACCESS IS RANDOM needs a NOMINAL KEY");
        if (files[i].nalt && !files[i].vsam)
            die("ALTERNATE RECORD KEY is for VSAM files: ISAM has no alternate index");
        if (files[i].vsam) {
            /* What is not implemented is refused by name, so the gap is
             * obvious rather than mysterious. */
            if (files[i].access == 2 && files[i].org == 1 && files[i].key_sym < 0)
                die("ACCESS IS DYNAMIC needs a RECORD KEY");
            if (files[i].org == 2) {
                /* An RRDS is addressed by record number. VSAM wants that as a
                 * fullword binary, which is what a COBOL RELATIVE KEY declared
                 * PIC 9(8) COMP already is -- so the search argument can point
                 * straight at the program's own field, with no conversion and
                 * nothing to keep in step. */
                if (files[i].key_sym < 0 &&
                    (files[i].access != 0 || files[i].has_start))
                    die("a VSAM RRDS needs a RELATIVE KEY to be read by number");
                if (files[i].key_sym >= 0) {
                    /* The standard asks only for an unsigned integer item. A
                     * fullword COMP is what VSAM's search argument already is,
                     * so that one is used in place; anything else is converted
                     * through the compiler's own cell around each request. */
                    const Sym *k = syms[files[i].key_sym];
                    if (k->is_alpha || k->is_group || k->scale)
                        die("RELATIVE KEY must be an elementary integer item");
                    files[i].rrn_via_cell = !(k->usage == U_COMP && k->bytes == 4);
                }
            }
            if (files[i].org == 1 && files[i].key_sym < 0)
                die("a VSAM KSDS needs a RECORD KEY");
            if (files[i].linage) {
                char m[200];
                snprintf(m, sizeof m, "LINAGE is for a printed file, and ASSIGN gives %s to VSAM: "
                         "write ASSIGN TO UT-S-ddname", files[i].name);
                die(m);
            }
            if (files[i].nalt) {
                if (files[i].org != 1) die("ALTERNATE RECORD KEY needs ORGANIZATION INDEXED -- VI-5");
                const Sym *rec = syms[files[i].rec_sym];
                for (int k = 0; k < files[i].nalt; k++) {
                    const Sym *a = syms[files[i].alt_sym[k]];
                    if (a->offset < rec->offset || a->offset + a->bytes > rec->offset + rec->bytes)
                        die("an ALTERNATE RECORD KEY must be a data item within the record -- VI-6");
                    if (files[i].alt_sym[k] == files[i].key_sym)
                        die("an ALTERNATE RECORD KEY may not be the RECORD KEY");
                    snprintf(files[i].alt_dd[k], sizeof files[i].alt_dd[k], "%.5s%02d", files[i].ddname, k + 1);
                    if (!strcmp(files[i].alt_dd[k], files[i].ddname))
                        die("the path ddname (first five characters of the base ddname plus 01, 02, ...) "
                            "would equal the base ddname; give the base a different ASSIGN name");
                }
            }
            if (files[i].org == 0) {
                /* An entry-sequenced dataset has no key: records are found by
                 * where they are, not by what is in them. So the clauses that
                 * name a key have nothing to name, and the access modes that
                 * use one have nothing to use. */
                if (files[i].key_sym >= 0)
                    die("a VSAM ESDS has no key, so no RECORD KEY");
                /* VSAMIOS refuses DYNAMIC for an ESDS too, and for the same
                 * reason: there is no key to read one by. */
                if (files[i].access != 0)
                    die("a VSAM ESDS can only be ACCESS IS SEQUENTIAL");
                if (files[i].has_start)
                    die("START needs a key, which a VSAM ESDS does not have");
            }
        }
    }
    /* WORKING-STORAGE is its own CSECT reached through one base locator per
     * 4096 bytes, so its size costs base reloads, not addressability. This
     * guard was 64K, which was a guess: what actually broke past it was a
     * DS length modifier over 65535 and two LA instructions carrying a count
     * in a 12-bit displacement, all fixed. 1.9MB is verified on the guest.
     * The real ceiling is the job's REGION, which the compiler cannot know;
     * 16MB is where a 24-bit CSECT ends. */
    if (wslen > 16 * 1024 * 1024)
        die("WORKING-STORAGE beyond 16M cannot be addressed in 24 bits; note "
            "that the job's REGION will run out well before this");
    /* An entry with no PICTURE is a group, and a group has something under
     * it. One that has nothing was taken for a group of no bytes. II-19
     * wants a PICTURE on every elementary item but an index or floating-
     * point one; IKFCBL00 assumes PIC 9 (IKF2151I-C), which only hides the
     * mistake, so here it is an error. */
    for (int k = first_sym; k < nsym; k++)      /* USAGE INDEX on a group is its items' */
        if (syms[k]->is_group && syms[k]->is_index) { syms[k]->is_index = 0; syms[k]->usage = U_DISPLAY; }
    for (int k = first_sym; k < nsym && !nerrors; k++) {
        /* After another error the entry that failed is missing, and its
         * group may look empty when it is not: say nothing then. */
        const Sym *g = syms[k];
        if (!g->dd_entry || !g->is_group || g->level == 66) continue;
        int j = k + 1;
        while (j < nsym && (syms[j]->is_88 || syms[j]->is_switch)) j++;
        if (j < nsym && syms[j]->dd_entry && syms[j]->level > g->level
            && syms[j]->level != 66 && syms[j]->level != 77) continue;
        char m[160];
        snprintf(m, sizeof m, "%s has no PICTURE and nothing under it: an "
                 "elementary item needs a PICTURE", g->name);
        error_at(g->dline, m);
    }
}

/* SELECT f ASSIGN TO UT-S-DDNAME.  The ddname is the part after the last
 * hyphen of the ANS COBOL system-name. */
static void parse_environment(void)
{
    if (!is("ENVIRONMENT")) return;
    next(); expect("DIVISION"); expect(".");
    while (!tok.eof && !is("DATA") && !is("PROCEDURE")) {
        if (is("CONFIGURATION")) {
            next(); expect("SECTION"); expect(".");
            while (!tok.eof && !is("INPUT-OUTPUT") && !is("DATA") && !is("PROCEDURE")) {
                if (is("SEGMENT-LIMIT")) {
                    /* OBJECT-COMPUTER ... SEGMENT-LIMIT IS n (XII-6). It
                     * says which segments below 50 are permanent and which
                     * fixed overlayable, and a fixed overlayable segment
                     * behaves as if it were never overlaid -- measured on
                     * IKFCBL00 with a real overlay link, an ALTER in one
                     * survives. Everything here is resident, so the value
                     * changes nothing but must be 1 to 49; IKFCBL00 refuses
                     * 0, 50 and 99 (IKF1004I-E, then IKF1148I-W). */
                    next();
                    if (is("IS")) next();
                    int n = 0, ok = !tok.literal && tok.len > 0 && tok.len <= 2;
                    for (int k = 0; ok && k < tok.len; k++) {
                        if (!isdigit((unsigned char)tok.text[k])) ok = 0;
                        else n = n * 10 + (tok.text[k] - '0');
                    }
                    if (!ok || n < 1 || n > 49)
                        die("SEGMENT-LIMIT must be an integer from 1 to 49");
                    next();
                    continue;
                }
                if (is("COLLATING")) {
                    /* OBJECT-COMPUTER's PROGRAM COLLATING SEQUENCE IS
                     * alphabet-name; checked once SPECIAL-NAMES is read. */
                    next(); if (is("SEQUENCE")) next(); if (is("IS")) next();
                    snprintf(prog_coll, sizeof prog_coll, "%s", tok.text);
                    prog_coll_line = tok.line;
                    next();
                    continue;
                }
                if (!is("SPECIAL-NAMES")) { next(); continue; }
                next(); expect(".");
                parse_special_names();
            }
            if (prog_coll[0])
                need_native(prog_coll, prog_coll_line, "PROGRAM COLLATING SEQUENCE");
            continue;
        }
        if (is("INPUT-OUTPUT")) {
            next(); expect("SECTION"); expect(".");
            if (is("FILE-CONTROL")) { next(); expect("."); }
            while (is("SELECT")) {
                next();
                if (nfile >= MAXFILE) limit("too many files");
                File *f = &files[nfile];
                memset(f, 0, sizeof *f);
                if (is("OPTIONAL")) { f->optional = 1; next(); }   /* SELECT OPTIONAL name */
                check_user_word(tok.text, "a file-name");
                snprintf(f->name, sizeof f->name, "%s", tok.text);
                if (file_index(f->name) >= 0) die("duplicate file name");
                snprintf(f->label, sizeof f->label, "FD%03d", nfile);
                f->rec_sym = -1;
                f->report = -1;
                f->key_sym = f->nominal_sym = f->status_sym = -1;
                next();
                f->lc_sym = -1;
                int indexed = 0, relkey = 0;     /* judged once ASSIGN is known */
                while (!tok.eof && !is(".")) {
                    if (is("ASSIGN")) {
                        /* Syntax rule 1: only SELECT has to come first; the
                         * clauses after it may appear in any order, so ASSIGN
                         * can turn up after ACCESS or ORGANIZATION.
                         *
                         * A traditional system-name leads with a device class:
                         * UT-S-x, DA-I-x, UR-S-x. VSAM has no device to name,
                         * so it is written bare or as AS-x. That is how one
                         * INDEXED file is told from another. */
                        next(); if (is("TO")) next();
                        const char *dash = strrchr(tok.text, '-');
                        const char *dd = dash ? dash + 1 : tok.text;
                        if (strlen(dd) > 8) die("ddname longer than 8 characters");
                        snprintf(f->ddname, sizeof f->ddname, "%s", dd);
                        if (!dash) f->vsam = 1;
                        else if (!strncmp(tok.text, "AS-", 3)) f->vsam = 1;
                        next();
                        continue;
                    }
                    if (is("RESERVE")) {
                        /* RESERVE integer AREA(S): the buffer count, which is
                         * BUFNO on the DCB. RESERVE NO ALTERNATE AREA(S) is the
                         * older spelling of the default. */
                        next();
                        if (is_numeric_literal(tok.text)) { f->reserve = atoi(tok.text); next(); }
                        while (!tok.eof && !is(".") && !is("ACCESS") &&
                               !is("ORGANIZATION") && !is("FILE") && !is("RECORD")) next();
                        continue;
                    }
                    if (is("ACCESS")) { next(); if (is("IS")) next();
                        if (is("MODE")) next(); if (is("IS")) next();
                        if (is("SEQUENTIAL")) { f->access = 0; next(); continue; }
                        if (is("RANDOM"))     { f->access = 1; next(); continue; }
                        if (is("DYNAMIC"))    { f->access = 2; next(); continue; }
                        die("ACCESS must be SEQUENTIAL, RANDOM or DYNAMIC"); }
                    if (is("ORGANIZATION")) { next(); if (is("IS")) next();
                        if (is("INDEXED")) {
                            f->org = 1; indexed = 1;
                            next(); continue;
                        }
                        if (is("RELATIVE")) {
                            f->org = 2; next();
                            continue;
                        }
                        if (!is("SEQUENTIAL")) die("ORGANIZATION must be SEQUENTIAL, INDEXED or RELATIVE");
                        f->org = 0; next(); continue; }
                    if (is("FILE")) {
                        next(); expect("STATUS"); if (is("IS")) next();
                        snprintf(statname[nfile], sizeof statname[0], "%s", tok.text);
                        next(); continue;
                    }
                    /* RELATIVE KEY names the record number, which is the
                     * search argument for an RRDS exactly as RECORD KEY is for
                     * a KSDS. It is kept in the same place. */
                    if (is("RELATIVE")) {
                        next(); if (is("KEY")) next(); if (is("IS")) next();
                        relkey = 1;
                        snprintf(keyname[nfile], sizeof keyname[0], "%s", tok.text);
                        next(); continue;
                    }
                    if (is("ALTERNATE")) {
                        /* ALTERNATE RECORD KEY IS x [WITH DUPLICATES] --
                         * resolved later, like RECORD KEY. */
                        next(); if (is("RECORD")) next(); if (is("KEY")) next(); if (is("IS")) next();
                        if (f->nalt >= 4) die("at most four ALTERNATE RECORD KEYs are supported");
                        snprintf(altname[nfile][f->nalt], 31, "%s", tok.text); next();
                        if (is("WITH")) { next(); expect("DUPLICATES"); altdup[nfile][f->nalt] = 1; }
                        else if (is("DUPLICATES")) { next(); altdup[nfile][f->nalt] = 1; }
                        f->nalt++;
                        continue;
                    }
                    if (is("RECORD")) {      /* RECORD KEY IS x -- resolved later */
                        next();
                        if (is("DELIMITER"))
                            die("RECORD DELIMITER is a COBOL-85 clause; this "
                                "compiler targets COBOL-74");
                        if (is("KEY")) next(); if (is("IS")) next();
                        /* RECORD KEY is written the same way for ISAM and for
                         * a VSAM KSDS, so it cannot be what marks a file as
                         * ISAM -- only the absence of a VSAM assign name can. */
                        indexed = 1;
                        snprintf(keyname[nfile], sizeof keyname[0], "%s", tok.text);
                        next(); continue; }
                    if (is("NOMINAL")) {
                        next(); expect("KEY"); if (is("IS")) next();
                        f->isam = 2;
                        snprintf(nomname[nfile], sizeof nomname[0], "%s", tok.text);
                        next(); continue; }
                    die("this SELECT clause is not implemented yet");
                }
                expect(".");
                if (!f->ddname[0]) die("SELECT needs an ASSIGN clause");
                if (f->org == 2 && !f->vsam) die("ORGANIZATION RELATIVE needs a VSAM file");
                if (relkey && f->org != 2) die("RELATIVE KEY needs ORGANIZATION RELATIVE");
                if (f->isam && f->vsam) die("NOMINAL KEY is an ISAM clause; VSAM uses RECORD KEY");
                if (indexed && !f->vsam && !f->isam) f->isam = 1;
                nfile++;
            }
            continue;
        }
        if (is("I-O-CONTROL")) {
            /* SAME RECORD AREA FOR f1 f2 ... is the one I-O-CONTROL entry with
             * a meaning here: the files' records are one area, so a record
             * read through one is there to be seen through the other. SAME
             * AREA (buffers) and RERUN are accepted and change nothing; with
             * one volume and QSAM's own buffers there is nothing to share. */
            next(); expect(".");
            int ngroup = 0;
            while (!tok.eof && !is("DATA") && !is("PROCEDURE")) {
                if (is("APPLY")) {
                    /* IBM's APPLY CYL-OVERFLOW OF n TRACKS ON file: the ISAM
                     * load reserves n tracks of every cylinder for records
                     * added after the load (CYLOFL, OPTCD=Y). Without it, or
                     * an independent overflow area, a file loaded here takes
                     * no additions at all -- BISAM says invalid request.
                     * APPLY CORE-INDEX and the rest are accepted and ignored. */
                    next();
                    int n = 0, cyl = 0;
                    if (is("CYL-OVERFLOW")) {
                        cyl = 1; next(); if (is("OF")) next();
                        if (!isdigit((unsigned char)tok.text[0])) die("APPLY CYL-OVERFLOW OF needs a number of tracks");
                        n = atoi(tok.text); next();
                        if (is("TRACKS")) next();
                        if (n < 1 || n > 99) die("APPLY CYL-OVERFLOW: 1 to 99 tracks");
                    }
                    while (!tok.eof && !is("ON") && !is(".")) next();
                    if (is("ON")) next();
                    while (!tok.eof && !is(".")) {
                        int fi = file_index(tok.text);
                        if (fi < 0) die("APPLY ... ON names something that is not a file");
                        if (cyl) files[fi].cylofl = n;
                        next();
                    }
                    if (is(".")) next();
                    continue;
                }
                if (!is("SAME")) { next(); continue; }
                next();
                int rec = 0;
                if (is("RECORD")) { rec = 1; next(); }
                else if (is("SORT") || is("SORT-MERGE")) next();
                if (is("AREA")) next();
                if (is("FOR")) next();
                ngroup++;
                while (!tok.eof && !is(".") && !is("SAME") && !is("RERUN") && !is("MULTIPLE")) {
                    int fi = file_index(tok.text);
                    if (fi < 0) die("SAME AREA names something that is not a file");
                    if (rec) {
                        if (files[fi].same_rec) die("a file may be in only one SAME RECORD AREA");
                        files[fi].same_rec = ngroup;
                    }
                    next();
                }
                if (is(".")) next();
            }
            continue;
        }
        next();
    }
}


/* ---- expression parser -------------------------------------------------
 * COBOL requires spaces around the arithmetic operators, which is what makes
 * WS-TOTAL one word and A - B three. Parentheses are separators and tokenize
 * on their own.
 */
static Node *parse_expr(void);

static Node *parse_primary(void)
{
    if (is("(")) { next(); Node *n = parse_expr(); expect(")"); return n; }
    if (is("ALL") && !tok.literal) {
        next();
        if (!tok.literal) die("ALL must be followed by a nonnumeric literal");
        Node *n = node(N_STR);
        memcpy(n->lit, tok.text, (size_t)tok.len + 1);
        n->litlen = tok.len; n->fig = 6 /* FIG_ALL */;
        next();
        return n;
    }
    if (!tok.literal) {
        int fg = fig_code(tok.text);
        if (fg >= 3) {                     /* HIGH-VALUE, LOW-VALUE, QUOTE */
            Node *n = node(N_STR);
            n->lit[0] = 0; n->litlen = 0; n->fig = fg;
            next();
            return n;
        }
    }
    /* The quotes decide, not the characters between them. '24' is an
     * alphanumeric literal and 24 is a numeric one, and COBOL draws no other
     * distinction -- which matters most for FILE STATUS, whose values are
     * two-character alphanumeric and all look like numbers. */
    if (tok.literal) {
        Node *n = node(N_STR);
        memcpy(n->lit, tok.text, (size_t)tok.len + 1);
        n->litlen = tok.len;
        next();
        return n;
    }
    if (is_numeric_literal(tok.text)) {
        Node *n = node(N_LIT);
        const char *dot = strchr(tok.text, '.');
        n->litscale = dot ? (int)strlen(dot + 1) : 0;
        scale_literal(tok.text, n->litscale, n->lit, sizeof n->lit);
        next();
        return n;
    }
    if (is("ZERO") || is("ZEROS") || is("ZEROES")) {
        /* A numeric zero, and marked as the figurative: against an
         * alphanumeric item it is the character 0 throughout (#33). */
        Node *n = node(N_LIT); strcpy(n->lit, "0"); n->litscale = 0; n->fig = FIG_ZERO; next(); return n;
    }
    if (is("SPACE") || is("SPACES")) {
        Node *n = node(N_STR); strcpy(n->lit, " "); n->litlen = 1; next(); return n;
    }
    if (!tok.text[0]) die("expression ended unexpectedly");
    Node *n = node(N_SYM);
    n->sym = consume_sym();
    n->sub = opt_subscript();
    return n;
}

static Node *parse_unary(void)
{
    if (is("-")) { next(); Node *n = node(N_NEG); n->l = parse_unary(); return n; }
    if (is("+")) { next(); return parse_unary(); }
    return parse_primary();
}

/* A nonnumeric literal in an arithmetic expression: COMPUTE A = A + '1',
 * PERFORM P '3' TIMES. The expression parser takes strings for the sake of
 * conditions, so the arithmetic verbs check for one here (#39). */
static int expr_has_str(const Node *n)
{
    if (!n) return 0;
    if (n->kind == N_STR) return 1;
    return expr_has_str(n->l) || expr_has_str(n->r);
}
static void need_numeric(const Node *n);
static Node *parse_arith_expr(void)
{
    Node *n = parse_expr();
    need_numeric(n);
    if (expr_has_str(n)) die("a nonnumeric literal cannot be an arithmetic operand");
    return n;
}

/* Exponentiation binds tighter than multiplication and associates to the
 * right, and a unary sign binds tighter still: -A ** 2 is (-A) ** 2. II-40. */
static Node *parse_power(void)
{
    Node *l = parse_unary();
    if (!is("**")) return l;
    next();
    Node *r = parse_power();
    if (l->kind == N_LIT && r->kind == N_LIT && l->litscale == 0 && r->litscale == 0) {
        /* Both integer literals: fold it here. 2 ** 3 ** 2 is 2 ** 9, and the
         * generator would otherwise see an exponent that is an expression. */
        /* Not atoll: that is C99's, and PDPCLIB does not owe us one. The
         * operands are validated integer literals of at most 18 digits. */
        /* In decimal digits, with int arithmetic. The module cc370 builds
         * gets negative 64-bit arithmetic wrong -- on TK5, -1 ** 1 was
         * "over eighteen digits" -- and its runtime has no 64-bit divide,
         * so the fold uses neither: the base's magnitude as digits, the
         * sign put back at the end. */
        int neg = l->lit[0] == '-';
        const char *bs = l->lit + (neg || l->lit[0] == '+');
        while (bs[1] && *bs == '0') bs++;
        if (r->lit[0] == '-') die("a negative exponent is not implemented -- it has no exact decimal value");
        long long e = ll_digits(r->lit);
        int bd[20], nb = 0;                        /* the base, least significant digit first */
        for (const char *q = bs + strlen(bs); q > bs; ) bd[nb++] = *--q - '0';
        int vd[20] = {1}, nv = 1;                 /* the running product */
        int odd = (int)(e & 1);
        if (nb == 1 && bd[0] <= 1) {              /* 0 or 1: the loop would run e times */
            if (bd[0] == 0 && e > 0) vd[0] = 0;
            e = 0;
        }
        for (long long k = 0; k < e; k++) {
            int pd[40] = {0};
            for (int i = 0; i < nv; i++)
                for (int j = 0; j < nb; j++) pd[i + j] += vd[i] * bd[j];
            int np = 0;
            for (int i = 0; i < nv + nb; i++) {
                pd[i + 1] += pd[i] / 10; pd[i] %= 10;
                if (pd[i]) np = i + 1;
            }
            if (np > 18) die("a literal ** literal exceeds eighteen digits");
            memcpy(vd, pd, sizeof vd); nv = np ? np : 1;
        }
        Node *n = node(N_LIT);
        char *o = n->lit;
        if (neg && odd && !(nv == 1 && vd[0] == 0)) *o++ = '-';
        for (int i = nv - 1; i >= 0; i--) *o++ = (char)('0' + vd[i]);
        *o = 0;
        n->litscale = 0;
        return n;
    }
    Node *n = node(N_POW); n->l = l; n->r = r;
    return n;
}

static Node *parse_term(void)
{
    Node *l = parse_power();
    for (;;) {
        if (is("*")) { next(); Node *n = node(N_MUL); n->l = l; n->r = parse_power(); l = n; }
        else if (is("/")) { next(); Node *n = node(N_DIV); n->l = l; n->r = parse_power(); l = n; }
        else return l;
    }
}

static Node *parse_expr(void)
{
    Node *l = parse_term();
    for (;;) {
        if (is("+")) { next(); Node *n = node(N_ADD); n->l = l; n->r = parse_term(); l = n; }
        else if (is("-")) { next(); Node *n = node(N_SUB); n->l = l; n->r = parse_term(); l = n; }
        else return l;
    }
}

/* Figurative constants. SPACE and ZERO are level 1; HIGH-VALUE, LOW-VALUE,
 * QUOTE and ALL literal are level 2, and each stands for a string of its
 * character as long as the item it meets. A MOVE sets the first byte (or the
 * first copy of an ALL unit) and lets an overlapping MVC carry it across the
 * rest; a comparison reads against a 256-byte run of the character, or for
 * ALL against the unit repeated to the item's length. QUOTE is the
 * apostrophe, X'7D': that is what IBM's compilers mean by it and what every
 * literal in this compiler's world is delimited with. */
static int fig_code(const char *w)
{
    if (!strcmp(w, "SPACE")  || !strcmp(w, "SPACES"))  return FIG_SPACE;
    if (!strcmp(w, "ZERO")   || !strcmp(w, "ZEROS") ||
        !strcmp(w, "ZEROES"))                          return FIG_ZERO;
    if (!strcmp(w, "LOW-VALUE")  || !strcmp(w, "LOW-VALUES"))  return FIG_LOW;
    if (!strcmp(w, "HIGH-VALUE") || !strcmp(w, "HIGH-VALUES")) return FIG_HIGH;
    if (!strcmp(w, "QUOTE")      || !strcmp(w, "QUOTES"))      return FIG_QUOTE;
    return FIG_NONE;
}

/* The byte a one-character figurative stands for, as assembler self-defining
 * text. Hex for the three that are not printable in a C'' constant. */
static const char *fig_byte(int fig)
{
    switch (fig) {
    case FIG_SPACE: return "C' '";
    case FIG_ZERO:  return "C'0'";
    case FIG_HIGH:  return "X'FF'";
    case FIG_LOW:   return "X'00'";
    case FIG_QUOTE: return "X'7D'";
    }
    return "C' '";
}
static const char *fig_name(int fig)
{
    switch (fig) {
    case FIG_SPACE: return "SPACES";   case FIG_ZERO:  return "ZEROS";
    case FIG_HIGH:  return "HIGH-VALUES"; case FIG_LOW: return "LOW-VALUES";
    case FIG_QUOTE: return "QUOTES";   case FIG_ALL:   return "ALL literal";
    }
    return "";
}
/* The 256-byte run a comparison reads against; emitted only when used. */
static const char *fig_run(int fig)
{
    switch (fig) {
    case FIG_HIGH:  use_hvals = 1; return "HVALS";
    case FIG_LOW:   use_lvals = 1; return "LVALS";
    case FIG_QUOTE: use_qvals = 1; return "QVALS";
    }
    return NULL;
}

static Stmt *new_stmt(int op)
{
    if (nstmt >= MAXSTMT) limit("too many statements");
    grow_table((void **)stmts, nstmt, sizeof(Stmt), "not enough storage for the statements");
    Stmt *st = stmts[nstmt];
    memset(st, 0, sizeof *st);
    st->ix = nstmt++;
    st->op = op; st->dst = st->src = -1; st->vary_sym = -1; st->rec = -1; st->adv = -2;
    st->para = st->thru = st->immdigits = "";
    st->line = tok.line;
    return st;
}

/* COBOL-74 has no END-IF: a period ends the whole sentence, unwinding every
 * open IF. at_period carries that up through the nested statement lists. */
static int at_period;
static int nlabel;
static int next_sentence_lab;   /* NEXT SENTENCE: branch here when the period lands */

static void parse_stmt_list(int allow_else);

/* True when the current token begins a new statement. DISPLAY takes a list of
 * operands with no separator, so without this it happily swallows the verb of
 * the statement that follows it -- two consecutive DISPLAYs inside an INVALID
 * KEY clause is exactly the shape that exposed it. */
static int starts_statement(void)
{
    static const char *verbs[] = {
        "MOVE", "ADD", "SUBTRACT", "MULTIPLY", "DIVIDE", "COMPUTE", "IF",
        "ELSE", "OTHERWISE", "DISPLAY", "PERFORM", "EXIT", "STOP", "GO", "GOBACK",
        "READ", "WRITE", "OPEN", "CLOSE", "INITIATE", "GENERATE",
        "TERMINATE", "SET", "ACCEPT", "NEXT", "WHEN", "SEARCH", "CALL",
        "REWRITE", "DELETE", "START", "ENTER", "ALTER", "INSPECT", "EXAMINE",
        "SORT", "RELEASE", "RETURN", "MERGE",
        "NOTE", "EXHIBIT", "TRANSFORM", "READY", "RESET",
        "STRING", "UNSTRING", "CANCEL", "SUPPRESS", 0
    };
    if (tok.literal) return 0;             /* a quoted literal is an operand */
    for (int i = 0; verbs[i]; i++) if (is(verbs[i])) return 1;
    return 0;
}

/* ---- conditions -------------------------------------------------------- */

static Cond *parse_cond(void);

static int relop(int *op)
{
    int neg = 0;
    if (is("IS")) next();
    if (is("NOT")) { neg = 1; next(); }
    if (is(">=") || is("<=") || is("<>"))
        die(">=, <= and <> are COBOL-85, not COBOL-74; write NOT <, NOT > or NOT =");
    if (is("=") || is("EQUAL") || is("EQUALS")) {
        next(); if (is("TO")) next();
        *op = neg ? REL_NE : REL_EQ; return 1;
    }
    if (is(">") || is("GREATER")) {
        next(); if (is("THAN")) next();
        if (is("OR") || is("="))
            die("GREATER THAN OR EQUAL TO is COBOL-85, not COBOL-74; write NOT LESS THAN");
        *op = neg ? REL_NGT : REL_GT; return 1;
    }
    if (is("<") || is("LESS")) {
        next(); if (is("THAN")) next();
        if (is("OR") || is("="))
            die("LESS THAN OR EQUAL TO is COBOL-85, not COBOL-74; write NOT GREATER THAN");
        *op = neg ? REL_NLT : REL_LT; return 1;
    }
    /* Sign conditions. IS [NOT] POSITIVE / NEGATIVE / ZERO compare against an
     * implicit zero, so there is no right operand to parse -- return 2 and let
     * the caller supply it. */
    if (is("POSITIVE")) { next(); *op = neg ? REL_NGT : REL_GT; return 2; }
    if (is("NEGATIVE")) { next(); *op = neg ? REL_NLT : REL_LT; return 2; }
    if (is("ZERO") || is("ZEROS") || is("ZEROES"))
                        { next(); *op = neg ? REL_NE  : REL_EQ; return 2; }
    /* Class conditions are not relations: there is no right operand and the
     * test is on the item's characters, so the caller builds a C_CLASS. 3 says
     * "a class condition follows, and the NOT is part of it". */
    if (is("NUMERIC") || is("ALPHABETIC")) {
        *op = is("ALPHABETIC");
        next();
        return neg ? 4 : 3;
    }
    if (neg) die("NOT must be followed by a relational operator");
    return 0;
}

static Node *opt_subscript(void);

/* GIVING turns an arithmetic verb into an assignment, so it is built as an
 * expression tree and handed to the COMPUTE path -- which already does the
 * scaling, the packed arithmetic and the store. Only the forms the corpus uses
 * are accepted: no REMAINDER, and ROUNDED only where COMPUTE already takes it.
 */
/* An item that is characters and not a number: alphanumeric, a group, numeric
 * edited -- and a numeric PICTURE with BLANK WHEN ZERO, whose category is
 * numeric edited (II-14, general rule 2), as it is to IKFCBL00. */
static int chars_cat(const Sym *y)
{
    return y->is_alpha || y->is_group || y->edited || y->bwz;
}
/* An operand of arithmetic must be numeric (II-51); so must one of a sign
 * condition or of PERFORM's TIMES and VARYING. IKF4019I-E, IKF4026I-E. */
static void need_numeric(const Node *n)
{
    char m[120];
    if (!n || n->kind != N_SYM || !chars_cat(syms[n->sym])) return;
    snprintf(m, sizeof m, "%s is not a numeric item, and cannot be an arithmetic operand", syms[n->sym]->name);
    die(m);
}
static Node *operand_node(const char *save, char q[][31], int nq, Node *sub)
{
    Node *n;
    if (is_numeric_literal(save)) {
        n = node(N_LIT);
        const char *dot = strchr(save, '.');
        n->litscale = dot ? (int)strlen(dot + 1) : 0;
        scale_literal(save, n->litscale, n->lit, sizeof n->lit);
        return n;
    }
    n = node(N_SYM);
    n->sym = resolve_sym(save, q, nq);
    n->sub = sub;
    return n;
}

static Node *binop(int kind, Node *l, Node *r)
{
    need_numeric(l); need_numeric(r);
    Node *t = node(kind); t->l = l; t->r = r; return t;
}

/* dst [ROUNDED] for the GIVING target, then the expression. */
/* A literal zero as an expression node, for SUBTRACT a b GIVING c. */
static Node *node_zero(void)
{
    Node *z = node(N_LIT);
    z->litscale = 0;
    scale_literal("0", 0, z->lit, sizeof z->lit);
    return z;
}

/* One INSPECT operand: a nonnumeric literal, a one-character figurative, or
 * an alphanumeric item. */
static void freeze_item(Stmt *st, Node *n);
/* The item, or if it is subscripted the copy of it made before st. */
static int ins_item(Stmt *st, int sym, Node *sub)
{
    if (!sub) return sym;
    if (syms[sym]->edited) die("a subscripted edited item as an INSPECT operand is not implemented: MOVE it to an item first");
    Node *x = node(N_SYM);
    x->sym = sym; x->sub = sub;
    freeze_item(st, x);
    return x->sym;
}

static void ins_operand(Stmt *st, int *sym, char *lab, int *len)
{
    *sym = -1; lab[0] = 0;
    if (tok.literal) {
        if (tok.len < 1) die("an INSPECT operand cannot be empty");
        snprintf(lab, 12, "%s", intern_str(tok.text, tok.len, tok.len));
        *len = tok.len; next();
        return;
    }
    int fg = fig_code(tok.text);
    if (fg == FIG_SPACE) { snprintf(lab, 12, "%s", intern_str(" ", 1, 1)); *len = 1; next(); return; }
    if (fg == FIG_ZERO)  { snprintf(lab, 12, "%s", intern_str("0", 1, 1)); *len = 1; next(); return; }
    if (fg == FIG_HIGH)  { use_hvals = 1; strcpy(lab, "HVALS"); *len = 1; next(); return; }
    if (fg == FIG_LOW)   { use_lvals = 1; strcpy(lab, "LVALS"); *len = 1; next(); return; }
    if (fg == FIG_QUOTE) { use_qvals = 1; strcpy(lab, "QVALS"); *len = 1; next(); return; }
    int i = consume_sym();
    if (var_len(syms[i])) die("an INSPECT operand whose length depends on an OCCURS DEPENDING ON count is not implemented");
    if (!(syms[i]->is_alpha || syms[i]->is_group) && syms[i]->usage != U_DISPLAY)
        die("an INSPECT operand must be a DISPLAY item");
    i = ins_item(st, i, opt_subscript());
    *sym = i; *len = ins_length(syms[i]);
}

/* An EXAMINE operand: one character -- a nonnumeric literal, a figurative
 * constant, or a one-digit numeric literal, which stands for that digit. */
static void examine_operand(Stmt *st, int *sym, char *lab, int *len)
{
    if (!tok.literal && is_numeric_literal(tok.text) && strlen(tok.text) == 1) {
        *sym = -1;
        snprintf(lab, 12, "%s", intern_str(tok.text, 1, 1));
        *len = 1; next();
        return;
    }
    ins_operand(st, sym, lab, len);
    if (*len != 1) die("an EXAMINE operand is a single character");
}

static void giving_target(Stmt *st)
{
    st->dst = consume_sym();
    st->dsub = opt_subscript();
    if (syms[st->dst]->is_alpha || syms[st->dst]->is_group)
        die("the result of arithmetic goes to a numeric or numeric edited item");
    if (is("ROUNDED")) { st->rounded = 1; next(); }
}

static void eat_period(void);
/* CORRESPONDING (II-51). Two items correspond when they have the same name
 * and the same qualifiers up to, but not including, the two groups named in
 * the statement; neither is FILLER; and for MOVE at least one is elementary,
 * for ADD and SUBTRACT both are elementary numeric. An item that is a
 * REDEFINES, a table, or an index is left out together with everything
 * beneath it. Pairs come back in the order of the sending group. */
static int corr_skip(const Sym *y)
{
    /* Its own REDEFINES, not one on the group named or above it: those are
     * allowed (II-51), and so is an FD's second record. */
    return y->is_88 || y->level == 66 || y->redef_from >= 0 || y->occurs > 0 || y->is_index
        || (!strncmp(y->name, "FILL", 4) && isdigit((unsigned char)y->name[4]));
}
/* The names from g (exclusive) down to i, outermost first. */
static int corr_path(int i, int g, const char **out, int max)
{
    const char *tmp[32]; int n = 0;
    for (int k = i; k >= 0 && k != g; k = syms[k]->gparent) {
        if (n >= 32) limit("CORRESPONDING: nesting too deep");
        tmp[n++] = syms[k]->name;
    }
    if (n > max) limit("CORRESPONDING: nesting too deep");
    for (int k = 0; k < n; k++) out[k] = tmp[n - 1 - k];
    return n;
}
static int corr_pairs(int g1, int g2, int arith, int *xs, int *ys, int max)
{
    int n = 0;
    int l1 = syms[g1]->level, l2 = syms[g2]->level;
    int skip = 0;                       /* level of an excluded item, or 0 */
    for (int i = g1 + 1; i < nsym && syms[i]->level > l1 && syms[i]->level != 77; i++) {
        const Sym *x = syms[i];
        if (skip && x->level > skip) continue;
        skip = 0;
        if (corr_skip(x)) { if (x->is_group) skip = x->level; continue; }
        const char *px[32]; int npx = corr_path(i, g1, px, 32);
        int skip2 = 0;
        for (int j = g2 + 1; j < nsym && syms[j]->level > l2 && syms[j]->level != 77; j++) {
            const Sym *y = syms[j];
            if (skip2 && y->level > skip2) continue;
            skip2 = 0;
            if (corr_skip(y)) { if (y->is_group) skip2 = y->level; continue; }
            const char *py[32]; int npy = corr_path(j, g2, py, 32);
            if (npx != npy) continue;
            int same = 1;
            for (int k = 0; k < npx && same; k++) if (strcmp(px[k], py[k])) same = 0;
            if (!same) continue;
            if (arith) { if (chars_cat(x) || chars_cat(y)) continue; }
            else if (x->is_group && y->is_group) continue;
            if (n >= max) limit("CORRESPONDING: too many pairs");
            xs[n] = i; ys[n] = j; n++;
            break;
        }
    }
    return n;
}

/* One operand of STRING or UNSTRING: an identifier, a nonnumeric literal, or a
 * one-character figurative constant. A literal becomes an interned constant
 * of exactly its own length; a figurative becomes the first byte of the run
 * a comparison would use. */
static void parse_sop(SOp *o, int is_delim)
{
    o->sym = -1; o->sub = NULL;
    if (tok.literal) {
        snprintf(o->lab, sizeof o->lab, "%s", intern_str(tok.text, tok.len, tok.len));
        o->len = tok.len;
        next();
        return;
    }
    int fg = fig_code(tok.text);
    if (fg == FIG_SPACE) { snprintf(o->lab, sizeof o->lab, "%s", intern_str(" ", 1, 1)); o->len = 1; next(); return; }
    if (fg == FIG_ZERO)  { snprintf(o->lab, sizeof o->lab, "%s", intern_str("0", 1, 1)); o->len = 1; next(); return; }
    if (fg == FIG_HIGH)  { use_hvals = 1; strcpy(o->lab, "HVALS"); o->len = 1; next(); return; }
    if (fg == FIG_LOW)   { use_lvals = 1; strcpy(o->lab, "LVALS"); o->len = 1; next(); return; }
    if (fg == FIG_QUOTE) { use_qvals = 1; strcpy(o->lab, "QVALS"); o->len = 1; next(); return; }
    if (is("ALL")) die("ALL literal as a STRING or UNSTRING operand is not implemented");
    if (is_numeric_literal(tok.text)) die("STRING and UNSTRING operands are nonnumeric; a numeric literal is not");
    o->sym = consume_sym(); o->sub = opt_subscript();
    /* USAGE DISPLAY, and if numeric an integer (the STRING and UNSTRING
     * syntax rules): its characters are what is sent, as they stand. */
    const Sym *y = syms[o->sym];
    int ok = y->is_alpha || y->is_group;
    if (!ok && y->usage == U_DISPLAY && !y->is_88 && !y->is_index && y->scale == 0
        && !is_delim) ok = 1;
    if (!ok)
        die(is_delim ? "a delimiter must be an alphanumeric item"
                     : "a STRING sending item must be USAGE DISPLAY, and an integer if numeric");
}

/* Every arithmetic statement ends the same way: perhaps more receivers, then
 * perhaps ON SIZE ERROR. Level 2 allows a series of results on all of them. */
static int at_arith_end(void)
{
    return tok.eof || is(".") || is("ON") || is("SIZE") || is("GIVING")
        || is("REMAINDER") || is("TO") || is("FROM") || starts_statement();
}

static Node *mk_add(Node *r, Node *x) { return binop(N_ADD, r, x); }
static Node *mk_sub(Node *r, Node *x) { return binop(N_SUB, r, x); }
static Node *mk_mul(Node *r, Node *x) { return binop(N_MUL, r, x); }
static Node *mk_div(Node *r, Node *x) { return binop(N_DIV, r, x); }

/* Several results of one statement. II-51: the arithmetic is done once, into a
 * temporary, and that is combined with each receiver in turn; II-74 says the
 * same of a MOVE. Here each receiver's statement evaluates the expression, so
 * an operand that storing an earlier receiver can change -- the item, or a
 * subscript of it -- is copied first, and the copy used throughout. */
typedef struct { Node from; int to; } Frozen;
static Frozen *frozen;
static int nfrozen, frozen_cap;
static int *frzsyms, nfrzsyms, frzsyms_cap;

static void storage_range(const Sym *y, long *from, long *to)
{
    if (y->occurs || y->occ_parent >= 0)        /* any occurrence: the whole record */
        while (y->gparent >= 0) y = syms[y->gparent];
    *from = y->offset;
    *to = (long)y->offset + (y->occurs ? (long)y->elem * y->occurs : y->bytes);
}

static int may_overlap(const Sym *a, const Sym *b)
{
    long af, at, bf, bt;
    if (a == b) return 1;
    if (a->linkage != b->linkage) return 0;
    /* A caller may pass one item twice. */
    if (a->linkage && a->link_area != b->link_area) return 1;
    storage_range(a, &af, &at); storage_range(b, &bf, &bt);
    return af < bt && bf < at;
}

/* Does storing into y change what n refers to? */
static int refers_to(const Node *n, const Sym *y)
{
    for (; n; n = n->next) {
        if (n->kind == N_SYM && may_overlap(syms[n->sym], y)) return 1;
        if (refers_to(n->sub, y) || refers_to(n->l, y) || refers_to(n->r, y)) return 1;
    }
    return 0;
}

/* Copy the item n names before st, and make n name the copy. */
static void freeze_item(Stmt *st, Node *n)
{
    const Sym *y = syms[n->sym];
    int to = -1, len = n->sub ? y->elem : y->bytes;
    for (int k = 0; k < nfrzsyms && to < 0; k++) {
        const Sym *t = syms[frzsyms[k]];
        int busy = 0;
        for (int j = st->frz_first; j < st->frz_first + st->frz_n; j++) if (frozen[j].to == frzsyms[k]) busy = 1;
        if (!busy && t->bytes == len && t->usage == y->usage && t->digits == y->digits && t->scale == y->scale
            && t->is_signed == y->is_signed && t->sgn_lead == y->sgn_lead && t->sgn_sep == y->sgn_sep
            && t->is_alpha == y->is_alpha && t->is_group == y->is_group && t->is_index == y->is_index
            && !t->edited && !y->edited && t->bwz == y->bwz && t->is_alphabetic == y->is_alphabetic) to = frzsyms[k];
    }
    if (to < 0) {
        reserve_sym();
        y = syms[n->sym];
        Sym *t = syms[nsym];
        *t = *y;
        snprintf(t->name, sizeof t->name, "*TEMP");
        snprintf(t->label, sizeof t->label, "D%04d", nsym);
        t->level = 77; t->alias = 0; t->has_value = 0; t->just = 0; t->sync = 0;
        t->offset = (wslen + 7) & ~7; t->bytes = t->elem = len;
        wslen = t->offset + len;
        t->occurs = 0; t->occ_depth = 0; t->occ_parent = -1;
        t->parent = t->gparent = t->index_sym = t->askey_sym = t->odo_dep = -1;
        t->fd_file = t->redef_from = t->redef_cap = -1;
        t->linkage = 0; t->link_area = 0;
        if (nfrzsyms == frzsyms_cap) {
            frzsyms_cap = frzsyms_cap ? frzsyms_cap * 2 : 16;
            frzsyms = realloc(frzsyms, (size_t)frzsyms_cap * sizeof *frzsyms);
            if (!frzsyms) limit("not enough storage for the temporaries");
        }
        frzsyms[nfrzsyms++] = to = nsym++;
    }
    if (nfrozen == frozen_cap) {
        frozen_cap = frozen_cap ? frozen_cap * 2 : 16;
        frozen = realloc(frozen, (size_t)frozen_cap * sizeof *frozen);
        if (!frozen) limit("not enough storage for the temporaries");
    }
    if (!st->frz_n) st->frz_first = nfrozen;
    frozen[nfrozen].from = *n; frozen[nfrozen].to = to;
    nfrozen++; st->frz_n++;
    n->sym = to; n->sub = NULL;
}

static void freeze_operand(int first, int last, Node *n)
{
    if (!n) return;
    if (n->kind != N_SYM) {
        freeze_operand(first, last, n->l);
        freeze_operand(first, last, n->r);
        return;
    }
    int hit = 0;
    for (int i = first; i < last && !hit; i++) hit = refers_to(n, syms[stmts[i]->dst]);
    if (hit) freeze_item(stmts[first], n);
}

/* Keep a subscript as it is before st, when st stores in y, which is or is
 * part of it. */
static void freeze_subs(Stmt *st, Node *sub, int y)
{
    if (y < 0) return;
    for (Node *q = sub; q; q = q->next) {
        Node *nx = q->next;
        q->next = NULL;
        if (q->kind == N_SYM && refers_to(q, syms[y])) freeze_item(st, q);
        q->next = nx;
    }
}

/* The statements from first on store one sender in several receivers: keep it
 * as it is now if an earlier one may change it or its subscript. */
static void set_sender(int first)
{
    if (nstmt - first < 2 || stmts[first]->src < 0) return;
    Node *x = node(N_SYM);
    int from = x->sym = stmts[first]->src;
    x->sub = stmts[first]->ssub;
    freeze_operand(first, nstmt - 1, x);
    if (x->sym != from)
        for (int i = first; i < nstmt; i++) { stmts[i]->src = x->sym; stmts[i]->ssub = NULL; }
}

/* st names the first receiver already. Make it a COMPUTE of mk(receiver, x)
 * -- or of x itself when mk is null, the GIVING case -- and do the same for
 * each further receiver in the series. The source expression is shared by
 * every statement, which is sound because generation only reads it. */
static void arith_series(Stmt *st, Node *(*mk)(Node *, Node *), Node *x)
{
    for (Stmt *cur = st; ; ) {
        Node *recv = node(N_SYM); recv->sym = cur->dst; recv->sub = cur->dsub;
        cur->op = ST_COMPUTE; cur->src = -1; cur->imm = 0;
        cur->expr = mk ? mk(recv, x) : x;
        if (at_arith_end()) break;
        cur = new_stmt(ST_COMPUTE);
        giving_target(cur);
    }
    freeze_operand(st->ix, nstmt - 1, x);
}

/* ON SIZE ERROR for the statements from stmts[first] to the last one made.
 * Each receiver whose result will not fit is left unchanged and sets a flag;
 * the last statement of the series tests the flag and either skips the
 * imperative statements or falls into them. II-51, general rule 6. */
static void parse_size_error(int first)
{
    if (is("ON")) next();
    if (!is("SIZE")) { eat_period(); return; }
    next(); expect("ERROR");
    int cont = ++nlabel;
    for (int i = first; i < nstmt; i++) { stmts[i]->size_err = 1; stmts[i]->lab2 = cont; }
    stmts[first]->size_first = 1;
    stmts[nstmt - 1]->size_last = 1;
    parse_stmt_list(1);
    new_stmt(ST_LABEL)->dst = cont;
}

/* SUBTRACT x FROM literal GIVING c: x is what is subtracted. ADD x TO literal
 * GIVING c the same. 0 if it is not a literal that comes next. */
static int from_literal(Stmt *st, int sub, Node *x)
{
    if (tok.literal || !is_numeric_literal(tok.text)) return 0;
    Node *lit = operand_node(tok.text, NULL, 0, NULL);
    next();
    if (!is("GIVING")) die(sub ? "SUBTRACT ... FROM a literal needs GIVING" : "ADD ... TO a literal needs GIVING");
    next();
    giving_target(st);
    int first = st->ix;
    arith_series(st, NULL, binop(sub ? N_SUB : N_ADD, lit, x));
    parse_size_error(first);
    return 1;
}

/* Abbreviated combined relation conditions, II-47. In a sequence of relations
 * joined by AND or OR, a relation may leave out its subject, or its subject
 * and its operator, and take them from the nearest complete relation before
 * it: IF A = 1 OR 2 OR 3, IF A > 1 AND < 100, IF A = B OR C. The last complete
 * relation is remembered here and forgotten when a new condition starts. */
static Node *abbr_subj;
static int   abbr_op;
static int   cond_depth;

static int at_relop(void)
{
    return is("IS") || is("=") || is("EQUAL") || is("EQUALS") || is(">")
        || is("GREATER") || is("<") || is("LESS");
}

/* The condition a level-88 name stands for: its value, or its range, ORed
 * with the rest of its VALUE series. */
/* The condition a condition-name stands for: its parent compared with its
 * value(s). A subscript on the condition-name is the parent's, and every
 * comparison in a VALUE series carries it (#33). */
static Cond *cond_of_88(int ci, Node *sub)
{
    const Sym *cn = syms[ci];
    Cond *c;
    Node *p = node(N_SYM); p->sym = cn->parent; p->sub = sub;
    Node *v;
    if (cn->cvalue_str) {
        v = node(N_STR);
        memcpy(v->lit, cn->cvalue, (size_t)cn->cvalue_len + 1);
        v->litlen = cn->cvalue_len;
        if (cn->cvalue_len == 1 && (unsigned char)cn->cvalue[0] == 0xFF) v->fig = FIG_HIGH;
        if (cn->cvalue_len == 1 && cn->cvalue[0] == 0) v->fig = FIG_LOW;
    } else if (chars_cat(syms[cn->parent])) {
        /* 88 x VALUE ZERO on a PIC X item: the character 0 throughout;
         * another numeric literal, its digits as characters (#33). */
        v = node(N_STR);
        if (!strcmp(cn->cvalue, "0")) { v->fig = FIG_ALL; strcpy(v->lit, "0"); v->litlen = 1; }
        else { snprintf(v->lit, sizeof v->lit, "%s", cn->cvalue); v->litlen = (int)strlen(v->lit); }
    } else {
        v = node(N_LIT);
        scale_literal(cn->cvalue, syms[cn->parent]->scale, v->lit, sizeof v->lit);
        v->litscale = syms[cn->parent]->scale;
    }
    if (!cn->has_hi) {
        c = cnode(C_REL); c->op = REL_EQ; c->l = p; c->r = v;
    } else {
        Node *h;
        if (cn->cvalue_str) {
            h = node(N_STR);
            memcpy(h->lit, cn->chi, (size_t)cn->chi_len + 1);
            h->litlen = cn->chi_len;
            if (cn->chi_len == 1 && (unsigned char)cn->chi[0] == 0xFF) h->fig = FIG_HIGH;
        } else {
            h = node(N_LIT);
            scale_literal(cn->chi, syms[cn->parent]->scale, h->lit, sizeof h->lit);
            h->litscale = syms[cn->parent]->scale;
        }
        Cond *lo = cnode(C_REL); lo->op = REL_NLT; lo->l = p; lo->r = v;
        Cond *hi = cnode(C_REL); hi->op = REL_NGT; hi->l = p; hi->r = h;
        c = cnode(C_AND); c->cl = lo; c->cr = hi;
    }
    if (cn->c88_next >= 0) {
        Cond *o = cnode(C_OR); o->cl = c; o->cr = cond_of_88(cn->c88_next, sub);
        c = o;
    }
    return c;
}

static Cond *parse_relation(void)
{
    if (is("(")) { next(); Cond *c = parse_cond(); expect(")"); return c; }
    if (abbr_subj && at_relop()) {
        /* Subject omitted: IF A > 1 AND < 100. */
        int op;
        if (relop(&op) != 1) die("an abbreviated relation needs a relational operator");
        Cond *c = cnode(C_REL);
        c->op = op; c->l = abbr_subj; c->r = parse_expr();
        abbr_op = op;
        return c;
    }
    Node *l = parse_expr();
    int op;
    int rk = relop(&op);
    if (rk == 3 || rk == 4) {
        /* II-43: the operand's usage must be DISPLAY, and NUMERIC may not be
         * asked of an alphabetic item. */
        if (l->kind != N_SYM)
            die("a class condition tests an identifier, not an expression");
        const Sym *sy = syms[l->sym];
        if (sy->usage != U_DISPLAY)
            die("a class condition needs a USAGE DISPLAY item -- II-43");
        if (!op && sy->is_alphabetic)
            die("IS NUMERIC may not be asked of an item whose category is "
                "alphabetic -- II-43");
        Cond *c = cnode(C_CLASS);
        c->cls_sym = l->sym; c->cls_sub = l->sub;
        c->cls_alpha = op; c->cls_not = (rk == 4);
        return c;
    }
    if (rk == 2) {                       /* sign condition: compare with zero */
        Cond *c = cnode(C_REL);
        need_numeric(l);
        Node *z = node(N_LIT);
        z->litscale = 0;
        scale_literal("0", 0, z->lit, sizeof z->lit);
        c->op = op; c->l = l; c->r = z;
        return c;
    }
    if (!rk) {
        /* No operator: a condition name, either a level 88 or a switch. */
        if (l->kind == N_SYM && syms[l->sym]->is_switch) {
            Cond *c = cnode(C_SWITCH);
            c->sw_bit = syms[l->sym]->sw_bit;
            c->sw_on  = syms[l->sym]->sw_on;
            return c;
        }
        if (l->kind == N_SYM && syms[l->sym]->is_88)
            return cond_of_88(l->sym, l->sub);
        if (abbr_subj) {
            /* Subject and operator omitted: IF A = 1 OR 2, IF A = B OR C. */
            Cond *c = cnode(C_REL);
            c->op = abbr_op; c->l = abbr_subj; c->r = l;
            return c;
        }
        die("expected a relational operator, or a condition name");
    }
    Cond *c = cnode(C_REL);
    c->op = op; c->l = l; c->r = parse_expr();
    abbr_subj = l; abbr_op = op;
    return c;
}

static Cond *parse_not(void)
{
    if (is("NOT")) { next(); Cond *c = cnode(C_NOT); c->cl = parse_not(); return c; }
    return parse_relation();
}

static Cond *parse_and(void)
{
    Cond *l = parse_not();
    while (is("AND")) { next(); Cond *c = cnode(C_AND); c->cl = l; c->cr = parse_not(); l = c; }
    return l;
}

static Cond *parse_cond(void)
{
    if (cond_depth++ == 0) abbr_subj = NULL;   /* a fresh condition */
    Cond *l = parse_and();
    while (is("OR")) { next(); Cond *c = cnode(C_OR); c->cl = l; c->cr = parse_and(); l = c; }
    cond_depth--;
    return l;
}

/* ---- statements -------------------------------------------------------- */

static void eat_period(void)
{
    if (!is(".")) return;
    next();
    at_period = 1;
    if (next_sentence_lab) {
        new_stmt(ST_LABEL)->dst = next_sentence_lab;
        next_sentence_lab = 0;
    }
}

/* A subscript directly after an identifier, or NULL. */
/* The subscripts on a reference, as a list. A comma between them has already
 * been dropped by the scanner -- a comma followed by a space is a separator --
 * so ENTRY (A, B) and ENTRY (A B) arrive here identically. */
static Node *opt_subscript(void)
{
    if (!is("(")) return NULL;
    next();
    Node *head = NULL, **tail = &head;
    int n = 0;
    while (!tok.eof && !is(")")) {
        if (++n > 3) die("COBOL-74 allows at most three subscripts on a reference");
        *tail = parse_expr();
        tail = &(*tail)->next;
    }
    expect(")");
    if (!head) die("a subscript list may not be empty");
    return head;
}

static void parse_one_statement_body(void);
static void parse_stmt_list(int allow_else);
static void eat_period(void);

/* ---- SORT -----------------------------------------------------------------
 * SORT is a LINK to the system sort with the control statements in the
 * parameter list, the way IKFCBL00's ILBOSRT0 does it, and records passing
 * through E15 and E35 exits that live in this program. The exits are
 * coroutines with the program: E15 resumes the input procedure, and RELEASE
 * hands a record back with return code 12 (insert); E35 resumes the output
 * procedure with a record, and RETURN hands back 4 (taken) to ask for the
 * next. A procedure's end hands back 8 (no more). USING and GIVING are the
 * same machinery with a procedure compiled here: OPEN, READ and RELEASE, or
 * RETURN and WRITE, and CLOSE -- so every file organisation and record format
 * the compiler reads or writes works for them too.
 *
 * The statement becomes: ST_SORT (the LINK); the input part at lab1 ending in
 * ST_SRTEND 15; the output part at lab2 ending in ST_SRTEND 35. The parts are
 * reached only through the exits, by address, so statement_order puts them
 * after the sentence, where they can take as many code blocks as they need. */
/* A procedure-name as a statement refers to it: P, or P OF (IN) S. */
static const char *proc_ref(void)
{
    char n[80];
    if (tok.eof || tok.literal || is(".")) die("a paragraph-name or section-name is expected here");
    int l = snprintf(n, sizeof n, "%s", tok.text);
    next();
    if (is("OF") || is("IN")) { next(); l += snprintf(n + l, sizeof n - l, " OF %s", tok.text); next(); }
    return pool_str(n, l);
}

static void sort_perform(void)
{
    /* INPUT/OUTPUT PROCEDURE IS section [THRU section]: a PERFORM of it. */
    if (is("IS")) next();
    Stmt *p = new_stmt(ST_PERFORM);
    p->para = proc_ref();
    if (is("THRU") || is("THROUGH")) { next(); p->thru = proc_ref(); }
    else p->thru = p->para;
    p->vary2_sym = p->vary3_sym = -1;
}

static void sort_using(int sd, int f)
{
    File *uf = &files[f];
    if (uf->sort) die("SORT ... USING names a sort file");
    if (uf->rec_sym < 0) die("SORT ... USING: the file has no record description");
    uf->opened_input = 1;
    Stmt *o = new_stmt(ST_OPEN); o->dst = f; o->src = 1; o->blk = 1;
    int ltop = ++nlabel, ldone = ++nlabel;
    new_stmt(ST_LABEL)->dst = ltop;
    Stmt *r = new_stmt(ST_READ);
    r->dst = f; r->lab1 = ++nlabel; r->lab2 = ++nlabel; r->had_atend = 1;
    new_stmt(ST_BRANCH)->dst = ldone;
    new_stmt(ST_LABEL)->dst = r->lab2;
    Stmt *m = new_stmt(ST_MOVE); m->dst = files[sd].rec_sym; m->src = uf->rec_sym;
    new_stmt(ST_RELEASE)->dst = sd;
    new_stmt(ST_BRANCH)->dst = ltop;
    new_stmt(ST_LABEL)->dst = ldone;
    new_stmt(ST_CLOSE)->dst = f;
}

static void sort_giving(int sd, int f)
{
    File *gf = &files[f];
    if (gf->sort) die("SORT ... GIVING names a sort file");
    if (gf->rec_sym < 0) die("SORT ... GIVING: the file has no record description");
    gf->opened_output = 1; gf->has_write = 1;
    Stmt *o = new_stmt(ST_OPEN); o->dst = f; o->src = 2; o->blk = 1;
    int ltop = ++nlabel, ldone = ++nlabel;
    new_stmt(ST_LABEL)->dst = ltop;
    Stmt *r = new_stmt(ST_RETURN);
    r->dst = sd; r->lab1 = ++nlabel; r->lab2 = ++nlabel; r->had_atend = 1;
    new_stmt(ST_BRANCH)->dst = ldone;
    new_stmt(ST_LABEL)->dst = r->lab2;
    Stmt *m = new_stmt(ST_MOVE); m->dst = gf->rec_sym; m->src = files[sd].rec_sym;
    Stmt *w = new_stmt(ST_WRITE); w->dst = f; w->rec = gf->rec_sym; w->adv_sym = -1;
    new_stmt(ST_BRANCH)->dst = ltop;
    new_stmt(ST_LABEL)->dst = ldone;
    new_stmt(ST_CLOSE)->dst = f;
}

/* The 01 an item sits in. */
static int record_of(int k)
{
    while (syms[k]->gparent >= 0) k = syms[k]->gparent;
    return k;
}

/* The KEY phrases of SORT and MERGE, onto the statement's operand list:
 * the item, and litlen 1 for DESCENDING. */
static void parse_sort_keys(int sd, int sti, const char *verb)
{
    char m[128];
    while (is("ON") || is("ASCENDING") || is("DESCENDING")) {
        if (is("ON")) next();
        int desc = is("DESCENDING");
        if (!desc && !is("ASCENDING")) {
            snprintf(m, sizeof m, "%s wants ASCENDING or DESCENDING KEY", verb); die(m);
        }
        next();
        if (is("KEY")) next();
        while (!tok.eof && !is(".") && !is("ON") && !is("ASCENDING") && !is("DESCENDING")
               && !is("INPUT") && !is("USING") && !is("OUTPUT") && !is("GIVING")
               && !is("COLLATING") && !is("WITH") && !is("DUPLICATES")) {
            int k = consume_sym();
            const Sym *ks = syms[k];
            if (ks->fd_file != sd && syms[record_of(k)]->fd_file != sd) {
                snprintf(m, sizeof m, "a %s key must be an item in the sort file's record", verb); die(m);
            }
            if (ks->occ_depth) { snprintf(m, sizeof m, "a %s key may not be in a table -- it has one position", verb); die(m); }
            if (ks->is_88) { snprintf(m, sizeof m, "a %s key is a data item, not a condition-name", verb); die(m); }
            if (ks->is_index) { snprintf(m, sizeof m, "a %s key may not be an index item", verb); die(m); }
            if (IS_FLOAT(ks)) { snprintf(m, sizeof m, "a %s key may not be COMP-1 or COMP-2", verb); die(m); }
            if (ks->usage == U_DISPLAY && !ks->is_alpha && !ks->is_group && !ks->edited
                && (ks->sgn_lead || ks->sgn_sep)) {
                snprintf(m, sizeof m, "a %s key with SIGN LEADING or SEPARATE is not implemented yet", verb); die(m);
            }
            Stmt *s2 = stmts[sti];
            dop_add(s2);
            s2->dop[s2->ndop].sym = k;
            s2->dop[s2->ndop].litlen = desc;
            s2->dop[s2->ndop].lit = "";
            s2->ndop++;
        }
    }
    if (!stmts[sti]->ndop) { snprintf(m, sizeof m, "%s needs at least one KEY", verb); die(m); }
}

static void parse_sort(void)
{
    next();
    int sd = file_index(tok.text);
    if (sd < 0 || !files[sd].sort) die("SORT names something that is not an SD file");
    next();
    use_sort = 1;
    { int cur = wslen; make_sortregs(&cur); }
    Stmt *st = new_stmt(ST_SORT);
    st->dst = sd;
    int sti = st->ix;
    parse_sort_keys(sd, sti, "SORT");
    if (is("WITH") || is("DUPLICATES")) die("WITH DUPLICATES IN ORDER is COBOL-85, not COBOL-74");
    if (is("COLLATING")) die("SORT ... COLLATING SEQUENCE is not implemented yet");
    int lin = ++nlabel, lout = ++nlabel;
    stmts[sti]->lab1 = lin; stmts[sti]->lab2 = lout;
    { Stmt *l = new_stmt(ST_LABEL); l->dst = lin; l->blk = 2; }
    if (is("INPUT")) { next(); expect("PROCEDURE"); sort_perform(); }
    else if (is("USING")) {
        next();
        int any = 0;
        while (!tok.eof && !is(".") && !is("OUTPUT") && !is("GIVING")) {
            int f = file_index(tok.text);
            if (f < 0) die("SORT ... USING names something that is not a file");
            next();
            sort_using(sd, f);
            any = 1;
        }
        if (!any) die("SORT ... USING needs a file");
    } else die("SORT wants INPUT PROCEDURE or USING");
    Stmt *e = new_stmt(ST_SRTEND); e->src = 15; e->dst = lout;
    new_stmt(ST_LABEL)->dst = lout;
    if (is("OUTPUT")) { next(); expect("PROCEDURE"); sort_perform(); }
    else if (is("GIVING")) {
        next();
        int f = file_index(tok.text);
        if (f < 0) die("SORT ... GIVING names something that is not a file");
        next();
        sort_giving(sd, f);
        if (!is(".") && !starts_statement() && file_index(tok.text) >= 0)
            die("SORT ... GIVING takes one file in COBOL-74");
    } else die("SORT wants OUTPUT PROCEDURE or GIVING");
    new_stmt(ST_SRTEND)->src = 35;
    stmts[sti]->lab3 = nstmt;       /* the parts end here */
    eat_period();
}

/* MERGE sd ON ASCENDING/DESCENDING KEY ... USING f1 f2 ... {OUTPUT PROCEDURE
 * | GIVING f}. The statement becomes: ST_MERGE 6, a call of all the rest, which
 * statement_order puts after the sentence: ST_MERGE 0 (the setup); an OPEN of each
 * USING file and a first READ of each through ST_MERGE 1; the output part,
 * a PERFORM or the GIVING loop; a CLOSE of each file and ST_MERGE 5, back to
 * the program; then each file's READ block, entered with a return address in
 * MRGRET (its AT END marks the file done, ST_MERGE 3; both ends return
 * through ST_MERGE 2), and the step routine, ST_MERGE 4, which RETURN calls
 * through MRGNXT while the merge runs. */
static void parse_merge(void)
{
    next();
    int sd = file_index(tok.text);
    if (sd < 0 || !files[sd].sort) die("MERGE names something that is not an SD file");
    next();
    if (nmerge >= MAXMERGE) limit("too many MERGE statements");
    use_sort = 1; use_merge = 1;
    { int cur = wslen; make_sortregs(&cur); }
    Merge *mg = &merges[nmerge];
    memset(mg, 0, sizeof *mg);
    mg->sd = sd;
    Stmt *call = new_stmt(ST_MERGE); call->dst = nmerge; call->imm = 6;
    int calli = call->ix;
    Stmt *st = new_stmt(ST_MERGE);
    st->dst = nmerge; st->imm = 0; st->src = sd;
    int sti = st->ix;
    mg->sti = sti;
    parse_sort_keys(sd, sti, "MERGE");
    if (is("WITH") || is("DUPLICATES")) die("WITH DUPLICATES IN ORDER is COBOL-85, not COBOL-74");
    if (is("COLLATING")) die("MERGE ... COLLATING SEQUENCE is not implemented yet");
    if (is("INPUT")) die("MERGE has no INPUT PROCEDURE: its input is the USING files, already in order");
    if (!is("USING")) die("MERGE wants USING");
    next();
    const Sym *rec = syms[files[sd].rec_sym];
    for (int k = 0; k < stmts[sti]->ndop; k++) {
        const Sym *ks = syms[stmts[sti]->dop[k].sym];
        if (ks->usage == U_DISPLAY && !ks->is_alpha && !ks->is_group && !ks->edited && ks->bytes > 16)
            die("a MERGE key of more than 16 DISPLAY digits is not implemented");
    }
    while (!tok.eof && !is(".") && !is("OUTPUT") && !is("GIVING")) {
        int f = file_index(tok.text);
        if (f < 0) die("MERGE ... USING names something that is not a file");
        if (files[f].sort) die("MERGE ... USING names a sort file");
        if (files[f].rec_sym < 0) die("MERGE ... USING: the file has no record description");
        if (mg->n >= MAXMRGIN) die("MERGE ... USING takes at most 16 files");
        for (int j = 0; j < mg->n; j++) if (mg->f[j] == f) die("MERGE ... USING names a file twice");
        for (int k = 0; k < stmts[sti]->ndop; k++) {
            const Sym *ks = syms[stmts[sti]->dop[k].sym];
            if (ks->offset - rec->offset + ks->bytes > files[f].reclen)
                die("a MERGE key lies past the end of a USING file's record");
        }
        mg->f[mg->n++] = f;
        next();
    }
    if (mg->n < 2) die("MERGE ... USING needs at least two files");
    mg->lab_step = ++nlabel;
    for (int i = 0; i < mg->n; i++) mg->lab_rd[i] = ++nlabel;
    for (int i = 0; i < mg->n; i++) {
        files[mg->f[i]].opened_input = 1;
        Stmt *o = new_stmt(ST_OPEN); o->dst = mg->f[i]; o->src = 1; o->blk = 1;
    }
    for (int i = 0; i < mg->n; i++) {
        Stmt *c = new_stmt(ST_MERGE); c->dst = nmerge; c->imm = 1; c->src = i; c->lab1 = ++nlabel; c->blk = 1;
    }
    if (is("OUTPUT")) {
        next(); expect("PROCEDURE");
        int p0 = nstmt;
        sort_perform();
        mg->out = stmts[p0];
    } else if (is("GIVING")) {
        next();
        int f = file_index(tok.text);
        if (f < 0) die("MERGE ... GIVING names something that is not a file");
        next();
        sort_giving(sd, f);
        if (!is(".") && !starts_statement() && file_index(tok.text) >= 0)
            die("MERGE ... GIVING takes one file in COBOL-74");
    } else die("MERGE wants OUTPUT PROCEDURE or GIVING");
    for (int i = 0; i < mg->n; i++) { Stmt *c = new_stmt(ST_CLOSE); c->dst = mg->f[i]; c->blk = 1; }
    { Stmt *e = new_stmt(ST_MERGE); e->dst = nmerge; e->imm = 5; }
    for (int i = 0; i < mg->n; i++) {
        { Stmt *l = new_stmt(ST_LABEL); l->dst = mg->lab_rd[i]; l->blk = 2; }
        Stmt *r = new_stmt(ST_READ);
        r->dst = mg->f[i]; r->lab1 = ++nlabel; r->lab2 = ++nlabel; r->had_atend = 1;
        Stmt *d = new_stmt(ST_MERGE); d->dst = nmerge; d->imm = 3; d->src = i;
        Stmt *b1 = new_stmt(ST_MERGE); b1->dst = nmerge; b1->imm = 2;
        new_stmt(ST_LABEL)->dst = r->lab2;
        Stmt *b2 = new_stmt(ST_MERGE); b2->dst = nmerge; b2->imm = 2;
    }
    { Stmt *s4 = new_stmt(ST_MERGE); s4->dst = nmerge; s4->imm = 4; }
    stmts[calli]->lab3 = nstmt;     /* the rest ends here */
    nmerge++;
    eat_period();
}

/* A statement that names TIME-OF-DAY gets the register refreshed just before
 * its code: the flag goes on the first generated statement of the COBOL one.
 * Statements nested inside it (an IF's branches) mark themselves. */
static void parse_one_statement(void)
{
    int start = nstmt, saved = tod_hit;
    tod_hit = 0;
    parse_one_statement_body();
    if (tod_hit && start < nstmt) stmts[start]->tod_refresh = 1;
    tod_hit = saved;
}


/* ---- IBM extensions: NOTE, EXHIBIT, TRANSFORM, ON, READY/RESET TRACE ----
 * All five are IBM ANS COBOL (IKFCBL00) statements, not COBOL-74; each was
 * measured on TK5 before it was written, and tests/ibmext holds IBM's output. */

/* NOTE is commentary read from the raw text, not the tokenizer: a comment
 * may hold an apostrophe that would start a literal. As the first sentence
 * of a paragraph it makes the whole paragraph commentary, up to the next
 * procedure-name in area A (IKFCBL00 compiles nothing of it); anywhere else
 * it runs to the end of its sentence. The paragraph's own name stays, so
 * READY TRACE still reports it, as IBM's does. */
static void note_skip(int whole_paragraph)
{
    if (whole_paragraph) {
        if (src.p) src.p += strlen(src.p);
        for (;;) {
            if (!src_fill(&src)) break;
            size_t n = strlen(src.buf);
            int a = 0;
            for (size_t i = 7; i < 11 && i < n; i++)
                if (!isspace((unsigned char)src.buf[i])) a = 1;
            if (a) break;
            src.p += strlen(src.p);
        }
    } else {
        for (;;) {
            if (!src.p || !*src.p) { if (!src_fill(&src)) break; continue; }
            char c = *src.p++;
            if (c == '.' && (*src.p == 0 || isspace((unsigned char)*src.p))) break;
        }
    }
    next();
    at_period = 1;
}

/* The text EXHIBIT NAMED prints for an operand: its name, a qualifier as
 * /name (IBM prints V OF G as V/G), and its subscripts in parentheses. */
static void exhibit_name(const char *name, char q[][31], int nq, Node *sub, char *out, size_t on)
{
    int k = snprintf(out, on, "%s", name);
    for (int i = 0; i < nq; i++) k += snprintf(out + k, on - k, "/%s", q[i]);
    if (sub) {
        k += snprintf(out + k, on - k, "(");
        for (Node *n = sub; n; n = n->next) {
            if (n->kind == N_SYM) k += snprintf(out + k, on - k, "%s", syms[n->sym]->name);
            else if (n->kind == N_LIT) k += snprintf(out + k, on - k, "%s", n->lit);
            else die("EXHIBIT NAMED of a subscript that is not a name or an integer is not implemented");
            if (n->next) k += snprintf(out + k, on - k, ",");
        }
        snprintf(out + k, on - k, ")");
    }
}

static int exhibit_width(int sym, Node *sub)
{
    const Sym *sy = syms[sym];
    if (display_converts(sy)) return sy->digits + (IS_FLOAT(sy) ? 6 : 0);
    return sub ? sy->elem : sy->bytes;
}

static void parse_exhibit(void)
{
    next();
    int mode = 0;                        /* 1 NAMED, 2 CHANGED */
    if (is("CHANGED")) { mode |= 2; next(); }
    if (is("NAMED")) { mode |= 1; next(); }
    /* Neither: IKFCBL00 warns (IKF4061I-W) and prints the values, all of
     * them, every time -- measured. */
    Stmt *st = new_stmt(ST_EXHIBIT);
    st->src = mode;
    int width = 0;
    while (!tok.eof && !is(".") && !(st->ndop > 0 && starts_statement())) {
        dop_add(st);
        Dop *d = &st->dop[st->ndop];
        if (tok.literal) {
            d->sym = -1; d->lit = pool_str(tok.text, tok.len); d->litlen = tok.len;
            width += tok.len + 1;
            next();
        } else {
            char name[31], q[MAXQUAL][31], txt[120];
            if (strlen(tok.text) > 30) die("data name too long");
            strcpy(name, tok.text);
            next();
            int nq = consume_quals(q);
            d->sym = resolve_sym(name, q, nq);
            d->sub = opt_subscript();
            const Sym *sy = syms[d->sym];
            if (sy->is_88) die("EXHIBIT of a condition name is meaningless");
            if (sy->is_index) die("EXHIBIT of an index item is not implemented");
            need_subs(sy, d->sub);
            if (display_converts(sy) && sy->occ_depth && !d->sub) die("EXHIBIT of a COMP table item needs its subscripts");
            exhibit_name(name, q, nq, d->sub, txt, sizeof txt);
            d->lit = pool_str(txt, (int)strlen(txt));
            d->litlen = (int)strlen(txt);
            d->part_off = 0;
            d->part_len = exhibit_width(d->sym, d->sub);
            width += d->part_len + 1 + ((mode & 1) ? d->litlen + 3 : 0);
        }
        st->ndop++;
    }
    if (!st->ndop) die("EXHIBIT with no operands");
    if (width > 121) die("EXHIBIT of more than 120 characters on one line is not implemented");
    use_exhibit = 1;
    eat_period();
}

/* TRANSFORM identifier FROM x TO y: every character of the item that appears
 * in x becomes the character in the same place in y, or y's one character
 * when it has only one. A character named twice in x takes the later
 * mapping (measured: 'ABA' TO 'XYZ' maps A to Z). */
static void transform_operand(Dop *d)
{
    int fg = tok.literal ? FIG_NONE : fig_code(tok.text);
    d->sub = NULL;
    if (tok.literal) {
        d->sym = -1; d->lit = pool_str(tok.text, tok.len); d->litlen = tok.len; d->part_off = 0;
        next();
    } else if (fg != FIG_NONE && fg != FIG_ALL) {
        d->sym = -1; d->lit = ""; d->litlen = 1; d->part_off = fg;
        next();
    } else {
        d->sym = consume_sym();
        d->sub = opt_subscript();
        const Sym *sy = syms[d->sym];
        if (sy->usage != U_DISPLAY) die("TRANSFORM operands must be DISPLAY items or literals");
        d->litlen = d->sub ? sy->elem : sy->bytes;
        d->part_off = 0;
    }
}

/* An item in a table is referred to with a subscript for each OCCURS above
 * it; IKFCBL00 refuses it without (IKF4076I). Most references meet the
 * check where their address is generated; these are the ones that do not. */
static void need_subs(const Sym *sy, const Node *sub)
{
    if (sub || !sy->occ_depth) return;
    char m[128];
    snprintf(m, sizeof m, "%s needs %d subscript%s", sy->name, sy->occ_depth,
             sy->occ_depth == 1 ? "" : "s");
    die(m);
}

static void parse_transform(void)
{
    next();
    Stmt *st = new_stmt(ST_TRANSFORM);
    st->dst = consume_sym();
    st->dsub = opt_subscript();
    const Sym *t = syms[st->dst];
    need_subs(t, st->dsub);
    if (t->usage != U_DISPLAY || t->is_88) die("TRANSFORM needs a DISPLAY item");
    if (is("CHARACTERS")) next();
    expect("FROM");
    dop_add(st); transform_operand(&st->dop[0]); st->ndop = 1;
    expect("TO");
    dop_add(st); transform_operand(&st->dop[1]); st->ndop = 2;
    int nf = st->dop[0].litlen, nt = st->dop[1].litlen;
    if (nf < 1 || nf > 256) die("TRANSFORM: FROM must be 1 to 256 characters");
    if (nt != nf && nt != 1)
        die("TRANSFORM: TO must be as long as FROM, or a single character");
    use_transform = 1;
    eat_period();
}

/* ON integer-1 [AND EVERY integer-2] [UNTIL integer-3] statements
 * [ELSE|OTHERWISE statements]. A count per statement; measured rule: the
 * first time is integer-1 whatever UNTIL says, then every integer-2 while the
 * count is below integer-3; UNTIL without EVERY means every time; neither
 * means once. The integers are literals (IKF4064I-E for an identifier). */
static int on_integer(void)
{
    if (tok.literal || !is_numeric_literal(tok.text)) die("ON needs a positive integer literal");
    int v = 0;
    for (int k = 0; k < tok.len; k++) {
        if (!isdigit((unsigned char)tok.text[k])) die("ON needs a positive integer literal");
        v = v * 10 + (tok.text[k] - '0');
        if (v > 99999999) die("ON: the integer is too large");
    }
    if (v < 1) die("ON needs a positive integer literal");
    next();
    return v;
}

static void parse_on(void)
{
    next();
    Stmt *t = new_stmt(ST_ONTEST);
    int ti = t->ix;
    int i1 = on_integer(), ev = 0, un = 0;
    if (is("AND")) { next(); expect("EVERY"); ev = on_integer(); }
    if (is("UNTIL")) { next(); un = on_integer(); if (!ev) ev = 1; }
    int lelse = ++nlabel;
    stmts[ti]->lab1 = i1; stmts[ti]->lab2 = ev; stmts[ti]->lab3 = un; stmts[ti]->dst = lelse;
    parse_stmt_list(1);
    if (is("ELSE") || is("OTHERWISE")) {
        next();
        int lend = ++nlabel;
        new_stmt(ST_BRANCH)->dst = lend;
        new_stmt(ST_LABEL)->dst = lelse;
        parse_stmt_list(1);
        new_stmt(ST_LABEL)->dst = lend;
    } else new_stmt(ST_LABEL)->dst = lelse;
}

static void parse_one_statement_body(void)
{
    if (is("DISPLAY")) {
        next();
        int first = nstmt;
        Stmt *st = new_stmt(ST_DISPLAY_LIT);
        int line = 0;                       /* characters on the line so far */
        /* COBOL concatenates the operands into one line -- and at level 2
         * the line may be longer than the device's, so what does not fit in
         * 120 characters continues on the next line: an operand is cut where
         * the line ends, and each further line is a further statement. */
        while (!tok.eof && !is(".") && !is("UPON") && !(st->ndop > 0 && starts_statement())) {
            int sym = -1; Node *sub = NULL; int n;
            char lit[MAXTOK]; int islit = tok.literal;
            /* A numeric literal shows as written, less a leading +, and a
             * figurative constant as its one character; ALL literal shows
             * the literal once. IKFCBL00 does each of these, measured. */
            int fg = islit ? FIG_NONE : fig_code(tok.text);
            if (!islit && is("ALL")) {
                next();
                if (!tok.literal) die("ALL in DISPLAY takes a nonnumeric literal");
                islit = 1;
            }
            if (!islit && fg != FIG_NONE) {
                if (fg == FIG_HIGH || fg == FIG_LOW)
                    die("DISPLAY of HIGH-VALUE or LOW-VALUE is not implemented");
                lit[0] = fg == FIG_SPACE ? ' ' : fg == FIG_ZERO ? '0' : '\'';
                lit[1] = 0; n = 1; islit = 1; next();
                goto have_lit;
            }
            if (!islit && is_numeric_literal(tok.text)) {
                const char *t = tok.text + (tok.text[0] == '+');
                n = (int)strlen(t); memcpy(lit, t, (size_t)n + 1); islit = 1; next();
                goto have_lit;
            }
            if (islit) { memcpy(lit, tok.text, (size_t)tok.len + 1); n = tok.len; next(); }
            else {
                sym = consume_sym();
                if (syms[sym]->is_88) die("DISPLAY of a condition name is meaningless");
                if (is("(")) { /* subscripts are read below */ }
                else need_subs(syms[sym], NULL);
                /* A group and a signed DISPLAY item are both just bytes as far
                 * as DISPLAY is concerned. A signed item shows its last digit
                 * overpunched -- 12345 in a PIC S9(5) prints as 1234E -- which
                 * is what IKFCBL00 does and what the oracle confirms. COMP and
                 * COMP-3 are converted: one digit per PICTURE position, no
                 * decimal point, a negative sign overpunched on the last digit
                 * and a positive one shown as a plain digit -- IKFCBL00 again. */
                sub = opt_subscript();
                if (display_converts(syms[sym])) {
                    if (syms[sym]->is_index) die("an index-name or index data item may not be DISPLAYed; SET a numeric "
                                                     "item from it and DISPLAY that");
                    if (syms[sym]->occ_depth && !sub) die("DISPLAY of a COMP table item needs its subscripts");
                    n = syms[sym]->digits + (IS_FLOAT(syms[sym]) ? 6 : 0);   /* sign . digits E sign dd */
                } else n = sub ? syms[sym]->elem : syms[sym]->bytes;
            }
        have_lit:
            if (sym >= 0 && !sub && !st->varying && var_len(syms[sym])) st->varying = use_dspapp = 1;
            if (st->varying) {
                /* How long the line is is known only at run time, so from
                 * here on it is put together there, operand by operand. */
                dop_add(st);
                st->dop[st->ndop].sym = sym; st->dop[st->ndop].sub = sub;
                st->dop[st->ndop].litlen = 0;
                if (islit) { st->dop[st->ndop].lit = pool_str(lit, n); st->dop[st->ndop].litlen = n; }
                st->dop[st->ndop].part_off = 0; st->dop[st->ndop].part_len = n;
                st->ndop++;
                continue;
            }
            for (int off = 0; off < n; ) {
                if (line >= 120) { st = new_stmt(ST_DISPLAY_LIT); line = 0; }
                int take = n - off < 120 - line ? n - off : 120 - line;
                dop_add(st);
                if (islit) {
                    st->dop[st->ndop].lit = pool_str(lit + off, take);
                    st->dop[st->ndop].litlen = take;
                    st->dop[st->ndop].sym = -1;
                } else {
                    st->dop[st->ndop].sym = sym; st->dop[st->ndop].sub = sub;
                    st->dop[st->ndop].litlen = 0;
                    st->dop[st->ndop].part_off = off; st->dop[st->ndop].part_len = take;
                }
                st->ndop++;
                off += take; line += take;
            }
        }
        if (!st->ndop) die("DISPLAY with no operands");
        if (is("UPON")) {
            next();
            const char *dev = io_dev(tok.text);
            if (!dev) die("DISPLAY UPON needs CONSOLE, SYSOUT or a mnemonic-name from SPECIAL-NAMES");
            int console = !strcmp(dev, "CONSOLE");
            if (!console && strcmp(dev, "SYSOUT") && strcmp(dev, "SYSLST"))
                die("DISPLAY UPON: the mnemonic must stand for SYSOUT, SYSLST or CONSOLE");
            for (int k = first; k < nstmt; k++) stmts[k]->upon_console = console;
            next();
        }
        eat_period();
        return;
    }

    if (is("NOTE")) {
        note_skip(nstmt > 0 && stmts[nstmt - 1]->op == ST_PARA);
        return;
    }
    if (is("EXHIBIT")) { parse_exhibit(); return; }
    if (is("TRANSFORM")) { parse_transform(); return; }
    if (is("ON")) { parse_on(); return; }
    if (is("READY") || is("RESET")) {
        int on = is("READY");
        next();
        expect("TRACE");
        new_stmt(ST_TRACE)->src = on;
        use_trace = 1;
        eat_period();
        return;
    }
    if (is("IF")) {
        next();
        Cond *c = parse_cond();
        if (is("THEN")) next();
        int lelse = ++nlabel;
        Stmt *t = new_stmt(ST_IFTEST); t->cond = c; t->dst = lelse;
        parse_stmt_list(1);
        if (is("ELSE") || is("OTHERWISE")) {   /* OTHERWISE: IBM's, IKFCBL00 takes it */
            next();
            int lend = ++nlabel;
            new_stmt(ST_BRANCH)->dst = lend;
            new_stmt(ST_LABEL)->dst = lelse;
            parse_stmt_list(1);
            new_stmt(ST_LABEL)->dst = lend;
        } else {
            new_stmt(ST_LABEL)->dst = lelse;
        }
        return;
    }

    if (is("MOVE") ) {
        next();
        if (is("CORRESPONDING") || is("CORR")) {
            next();
            int g1 = consume_sym(); Node *s1 = opt_subscript();
            expect("TO");
            int g2 = consume_sym(); Node *s2 = opt_subscript();
            if (!syms[g1]->is_group || !syms[g2]->is_group)
                die("MOVE CORRESPONDING needs two group items");
            int xs[128], ys[128];
            int n = corr_pairs(g1, g2, 0, xs, ys, 128);
            if (n == 0) { warn("MOVE CORRESPONDING: no item of the two groups corresponds, so nothing is moved"); eat_period(); return; }
            for (int k = 0; k < n; k++) {
                Stmt *m = new_stmt(ST_MOVE);
                m->src = xs[k]; m->ssub = s1;
                m->dst = ys[k]; m->dsub = s2;
                m->imm = 0; m->fig = 0;
            }
            eat_period();
            return;
        }
        Stmt *st = new_stmt(ST_MOVE);
        char save[MAXTOK]; int savelit = tok.literal, savelen = tok.len;
        memcpy(save, tok.text, (size_t)tok.len + 1);
        next();
        int all = 0; char unit[MAXTOK]; int unitlen = 0;
        if (!savelit && !strcmp(save, "ALL")) {
            if (!tok.literal) die("MOVE ALL must be followed by a nonnumeric literal");
            all = 1; unitlen = tok.len;
            memcpy(unit, tok.text, (size_t)tok.len + 1);
            next();
        }
        char squal[MAXQUAL][31]; int snq = (savelit || all) ? 0 : consume_quals(squal);
        Node *ssub = opt_subscript();
        expect("TO");
        /* One source, any number of receiving fields. The scaling of a numeric
         * literal depends on the item it lands in, so the source is classified
         * once per destination rather than once per statement. */
        for (Stmt *m = st; ; m = new_stmt(ST_MOVE)) {
            m->dst = consume_sym();
            m->dsub = opt_subscript();
            m->ssub = ssub;
            if (all) {
                const Sym *d = syms[m->dst];
                if (!(d->is_alpha || d->is_group))
                    die("MOVE ALL literal to a numeric item is not implemented");
                if (d->edited && d->is_alpha) {
                    /* Edited, so the characters go round the insertions: a
                     * literal as long as the item will do. */
                    char al[MAXTOK]; int k;
                    for (k = 0; k < d->masklen && k < MAXTOK - 1; k++) al[k] = unit[k % unitlen];
                    m->imm = 2; m->lit = pool_str(al, k); m->litlen = m->immscale = k;
                    goto placed;
                }
                m->fig = FIG_ALL;
                m->lit = pool_str(unit, unitlen);
                m->litlen = unitlen;
            } else if (savelit) {
                m->imm = 2;                       /* nonnumeric literal */
                m->lit = pool_str(save, savelen);
                m->litlen = savelen;
                m->immscale = savelen;
            } else if (is_numeric_literal(save)) {
                const Sym *rd = syms[m->dst];
                if (rd->is_group || rd->is_alpha) {
                    /* Its digits as characters, from the left and space
                     * filled: no sign, no point (II-75, rule 4a). It went
                     * through the numeric store before, which filled a longer
                     * item with zeros on the left. */
                    if (!rd->is_group && strchr(save, '.'))
                        die("MOVE of a non-integer literal to an alphanumeric item is "
                            "not allowed -- rule 3c on II-75");
                    if (!rd->is_group && rd->is_alphabetic) die(ALPHABETIC_RECEIVER);
                    char dg[MAXTOK]; int k = 0;
                    for (const char *q = save; *q; q++) if (isdigit((unsigned char)*q)) dg[k++] = *q;
                    dg[k] = 0;
                    m->imm = 2; m->lit = pool_str(dg, k); m->litlen = m->immscale = k;
                    goto placed;
                }
                int ls = syms[m->dst]->scale;
                if (IS_FLOAT(syms[m->dst])) { const char *dot = strchr(save, '.'); ls = dot ? (int)strlen(dot + 1) : 0; }
                m->imm = 1; m->immscale = ls;
                m->immdigits = pool_scaled(save, ls);
            } else {
                int fg = fig_code(save);
                const Sym *d = syms[m->dst];
                if (fg == FIG_ZERO && !(d->is_alpha || d->is_group)) {
                    /* ZERO into a numeric item is simply MOVE 0, so let the
                     * existing numeric path scale and store it. */
                    m->imm = 1; m->immscale = d->scale;
                    m->immdigits = pool_scaled("0", d->scale);
                } else if (fg != FIG_NONE) {
                    if (!(d->is_alpha || d->is_group))
                        die("only ZERO may be moved to a numeric item; SPACE, "
                            "HIGH-VALUE, LOW-VALUE and QUOTE are alphanumeric");
                    if (fg == FIG_ZERO && d->is_alphabetic && !d->is_group) die(ALPHABETIC_RECEIVER);
                    m->fig = fg;
                } else m->src = resolve_sym(save, squal, snq);
            }
        placed:
            if (tok.eof || is(".") || starts_statement()) break;
        }
        /* II-74: MOVE a (b) TO b, c (b) sends the a (b) of before. */
        if (nstmt > st->ix && st->src >= 0 && !var_len(syms[st->src])) set_sender(st->ix);
        eat_period();
        return;
    }

    if (is("ADD") || is("SUBTRACT")) {
        int sub = is("SUBTRACT");
        next();
        if (is("CORRESPONDING") || is("CORR")) {
            next();
            int g1 = consume_sym(); Node *s1 = opt_subscript();
            expect(sub ? "FROM" : "TO");
            int g2 = consume_sym(); Node *s2 = opt_subscript();
            if (!syms[g1]->is_group || !syms[g2]->is_group)
                die("ADD/SUBTRACT CORRESPONDING needs two group items");
            int rounded = 0;
            if (is("ROUNDED")) { rounded = 1; next(); }
            int xs[128], ys[128];
            int n = corr_pairs(g1, g2, 1, xs, ys, 128);
            if (n == 0) die("ADD/SUBTRACT CORRESPONDING: no elementary numeric item of the two groups corresponds");
            int first = nstmt;
            for (int k = 0; k < n; k++) {
                Stmt *m = new_stmt(ST_COMPUTE);
                m->src = -1; m->dst = ys[k]; m->dsub = s2; m->rounded = rounded;
                Node *r = node(N_SYM); r->sym = ys[k]; r->sub = s2;
                Node *x = node(N_SYM); x->sym = xs[k]; x->sub = s1;
                m->expr = binop(sub ? N_SUB : N_ADD, r, x);
            }
            parse_size_error(first);
            return;
        }
        Stmt *st = new_stmt(sub ? ST_SUB : ST_ADD);
        if (tok.literal) die("a nonnumeric literal cannot be an arithmetic operand");
        char save[MAXTOK];
        memcpy(save, tok.text, (size_t)tok.len + 1);
        next();
        char squal2[MAXQUAL][31];
        int snq2 = is_numeric_literal(save) ? 0 : consume_quals(squal2);
        Node *ssub2 = opt_subscript();
        if (!is(sub ? "FROM" : "TO")) {
            /* A series of sources. 1 NUC 1,2 has "identifier/literal series"
             * on both statements, so ADD a b TO c and SUBTRACT a b FROM c are
             * level 1 and not just the GIVING forms. Summing them and then
             * applying the sum is exactly what general rule 3 on II-51 says:
             * the operands are added together first. */
            Node *e = operand_node(save, squal2, snq2, ssub2);
            while (!tok.eof && !is("GIVING") && !is("TO") && !is("FROM") && !is("."))
                e = binop(N_ADD, e, parse_arith_expr());
            int first = st->ix;
            if (is("GIVING")) {
                next();
                giving_target(st);
                arith_series(st, NULL, sub ? binop(N_SUB, node_zero(), e) : e);
                parse_size_error(first);
                return;
            }
            expect(sub ? "FROM" : "TO");
            if (from_literal(st, sub, e)) return;
            /* The receiver is also an operand: c = c +/- (a + b). */
            giving_target(st);
            Node *lhs = node(N_SYM);
            lhs->sym = st->dst; lhs->sub = st->dsub;
            if (is("GIVING")) {
                /* SUBTRACT a b FROM c GIVING d. */
                next();
                Node *rhs = binop(sub ? N_SUB : N_ADD, lhs, e);
                st->dsub = NULL;
                giving_target(st);
                arith_series(st, NULL, rhs);
            } else arith_series(st, sub ? mk_sub : mk_add, e);
            parse_size_error(first);
            return;
        }
        expect(sub ? "FROM" : "TO");
        if (!tok.literal && is_numeric_literal(tok.text)) {
            from_literal(st, sub, operand_node(save, squal2, snq2, ssub2));
            return;
        }
        st->dst = consume_sym();
        st->dsub = opt_subscript();
        st->ssub = ssub2;
        { Node recv; memset(&recv, 0, sizeof recv); recv.kind = N_SYM; recv.sym = st->dst; need_numeric(&recv); }
        if (is("GIVING")) {
            /* ADD a TO b GIVING c  /  SUBTRACT a FROM b GIVING c: what was
             * parsed as the destination is really the second operand, and the
             * true destination follows GIVING. */
            next();
            Node *lhs = node(N_SYM);
            lhs->sym = st->dst; lhs->sub = st->dsub;
            Node *rhs = operand_node(save, squal2, snq2, ssub2);
            st->dsub = NULL;
            giving_target(st);
            int first = st->ix;
            arith_series(st, NULL, sub ? binop(N_SUB, lhs, rhs) : binop(N_ADD, lhs, rhs));
            parse_size_error(first);
            return;
        }
        if (is("ROUNDED")) { st->rounded = 1; next(); }
        if (!at_arith_end() || is("ON") || is("SIZE") || st->rounded) {
            /* A series of receivers, ROUNDED, or ON SIZE ERROR: all of these
             * go through COMPUTE, which is where that machinery lives. The
             * plain single ADD keeps its shorter path below. */
            int first = st->ix;
            arith_series(st, sub ? mk_sub : mk_add, operand_node(save, squal2, snq2, ssub2));
            parse_size_error(first);
            return;
        }
        if (is_numeric_literal(save)) {
            const char *dot = strchr(save, '.');
            st->imm = 1;
            st->immscale = dot ? (int)strlen(dot + 1) : 0;
            st->immdigits = pool_scaled(save, st->immscale);
        } else {
            Node *x = operand_node(save, squal2, snq2, ssub2);
            need_numeric(x);
            st->src = x->sym;
        }
        eat_period();
        return;
    }

    if (is("STRING") || is("UNSTRING")) {
        int un = is("UNSTRING");
        next();
        Stmt *st = new_stmt(un ? ST_UNSTRING : ST_STRING);
        st->ptr_sym = st->tally_sym = -1;
        st->sop_first = nsops; st->sdl_first = nsops;
        if (!un) {
            /* STRING item ... DELIMITED BY x ... INTO recv [WITH POINTER p]
             * [ON OVERFLOW ...]. Several items may share one DELIMITED BY;
             * each item records its own. */
            int grp = nsops;
            while (!is("INTO")) {
                if (tok.eof || is(".")) die("STRING needs INTO");
                if (is("DELIMITED")) {
                    next(); if (is("BY")) next();
                    SOp d; memset(&d, 0, sizeof d); d.sym = -1;
                    if (is("SIZE")) { d.dsize = 1; next(); }
                    else parse_sop(&d, 1);
                    for (int k = grp; k < nsops; k++) {
                        sops[k].dsym = d.sym; sops[k].dsub = d.sub;
                        memcpy(sops[k].dlab, d.lab, sizeof d.lab);
                        sops[k].dlen = d.len; sops[k].dsize = d.dsize;
                    }
                    grp = nsops;
                    continue;
                }
                if (nsops >= MAXSOP) limit("too many STRING/UNSTRING operands");
                SOp *o = &sops[nsops++];
                memset(o, 0, sizeof *o); o->sym = o->dsym = o->insym = o->cntsym = -1;
                parse_sop(o, 0);
                o->dsize = -1;                     /* no DELIMITED BY yet */
            }
            st->sop_n = nsops - st->sop_first;
            if (st->sop_n == 0) die("STRING has nothing to send");
            for (int k = st->sop_first; k < nsops; k++)
                if (sops[k].dsize < 0) die("every STRING sending item needs a DELIMITED BY phrase");
            next();
            st->dst = consume_sym(); st->dsub = opt_subscript();
            if (!(syms[st->dst]->is_alpha || syms[st->dst]->is_group))
                die("STRING INTO needs an alphanumeric item");
        } else {
            /* UNSTRING send [DELIMITED BY [ALL] d [OR [ALL] d]...]
             * INTO recv [DELIMITER IN x] [COUNT IN y] ... [WITH POINTER p]
             * [TALLYING IN t] [ON OVERFLOW ...]. */
            st->src = consume_sym(); st->ssub = opt_subscript();
            if (!(syms[st->src]->is_alpha || syms[st->src]->is_group))
                die("UNSTRING needs an alphanumeric sending item");
            if (is("DELIMITED")) {
                next(); if (is("BY")) next();
                for (;;) {
                    if (nsops >= MAXSOP) limit("too many STRING/UNSTRING operands");
                    SOp *d = &sops[nsops++];
                    memset(d, 0, sizeof *d); d->sym = d->dsym = d->insym = d->cntsym = -1;
                    if (is("ALL")) { d->all = 1; next(); }
                    parse_sop(d, 1);
                    if (!is("OR")) break;
                    next();
                }
            }
            st->sdl_n = nsops - st->sdl_first;
            expect("INTO");
            st->sop_first = nsops;
            while (!tok.eof && !is(".") && !is("WITH") && !is("POINTER") && !is("TALLYING")
                   && !is("ON") && !is("OVERFLOW") && !starts_statement()) {
                if (nsops >= MAXSOP) limit("too many STRING/UNSTRING operands");
                SOp *o = &sops[nsops++];
                memset(o, 0, sizeof *o); o->sym = o->dsym = o->insym = o->cntsym = -1;
                o->sym = consume_sym(); o->sub = opt_subscript();
                {   /* II-91: alphanumeric, or numeric DISPLAY without P */
                    const Sym *y = syms[o->sym];
                    if (y->edited || y->bwz) die("an UNSTRING receiver may not be an edited item");
                    if (!(y->is_alpha || y->is_group) && (y->usage != U_DISPLAY || y->scale < 0 || y->scale > y->digits))
                        die("a numeric UNSTRING receiver must be USAGE DISPLAY, with no P in its PICTURE");
                }
                if (is("DELIMITER")) {
                    next(); if (is("IN")) next();
                    o->insym = consume_sym(); o->insub = opt_subscript();
                    if (!(syms[o->insym]->is_alpha || syms[o->insym]->is_group))
                        die("DELIMITER IN needs an alphanumeric item");
                    if (syms[o->insym]->just || syms[o->insym]->edited)
                        die("DELIMITER IN a JUSTIFIED or edited item is not implemented");
                }
                if (is("COUNT")) {
                    next(); if (is("IN")) next();
                    /* The COUNT IN cell's label is SCnnnn plus a letter picked
                     * by receiver position, so a receiver past the 26th has no
                     * label to give it -- and an EBCDIC build caps at the 9th,
                     * where the alphabet's contiguity ends. */
                    if (nsops - st->sop_first > 26)
                        limit("COUNT IN on an UNSTRING receiver past the 26th is not implemented");
                    o->cntsym = consume_sym(); o->cntsub = opt_subscript();
                    if (syms[o->cntsym]->is_alpha || syms[o->cntsym]->is_group || syms[o->cntsym]->scale)
                        die("COUNT IN needs an integer item");
                }
            }
            st->sop_n = nsops - st->sop_first;
            if (st->sop_n == 0) die("UNSTRING INTO names no receiver");
        }
        if (is("WITH")) next();
        if (is("POINTER")) {
            next();
            st->ptr_sym = consume_sym(); st->ptr_sub = opt_subscript();
            if (syms[st->ptr_sym]->is_alpha || syms[st->ptr_sym]->is_group || syms[st->ptr_sym]->scale)
                die("WITH POINTER needs an integer item");
        }
        if (un && is("TALLYING")) {
            next(); if (is("IN")) next();
            st->tally_sym = consume_sym(); st->tally_sub = opt_subscript();
            if (syms[st->tally_sym]->is_alpha || syms[st->tally_sym]->is_group || syms[st->tally_sym]->scale)
                die("TALLYING IN needs an integer item");
        }
        /* II-93, rule 19: POINTER and TALLYING are found once, at the start;
         * a receiver, DELIMITER IN or COUNT IN just before it is stored. So
         * when one of those stored items subscripts another, the receivers are
         * done one at a time. STRING's POINTER is found once too. */
        if (!un) freeze_subs(st, st->ptr_sub, st->dst);
        else for (int k = st->sop_first; k < nsops; k++) {
            const int to[3] = { sops[k].sym, sops[k].insym, sops[k].cntsym };
            for (int t = 0; t < 3; t++) {
                if (to[t] < 0) continue;
                freeze_subs(st, st->ptr_sub, to[t]);
                freeze_subs(st, st->tally_sub, to[t]);
                for (int j = st->sop_first; j < nsops; j++)
                    if (refers_to(sops[j].sub, syms[to[t]]) || refers_to(sops[j].insub, syms[to[t]])
                        || refers_to(sops[j].cntsub, syms[to[t]])) st->serial = 1;
            }
        }
        if (un) freeze_subs(st, st->tally_sub, st->ptr_sym);
        if (st->serial && nsops - st->sop_first > 26)
            limit("more than 26 UNSTRING receivers, one of which subscripts another");
        if (is("ON")) next();
        if (is("OVERFLOW")) {
            next();
            st->ovf = 1; st->lab2 = ++nlabel;
            parse_stmt_list(1);
            new_stmt(ST_LABEL)->dst = st->lab2;
        } else eat_period();
        return;
    }

    if (is("SET")) {
        /* SET is table handling's own assignment. Because an index here holds
         * the occurrence number rather than a displacement, every valid
         * combination in the chart on III-12 is an integer move or an integer
         * add -- so this builds MOVE, ADD and SUBTRACT statements rather than
         * a codegen path of its own. */
        next();
        int recv[16], nrecv = 0;
        Node *rsub[16];
        while (!tok.eof && !is("TO") && !is("UP") && !is("DOWN")) {
            if (nrecv >= 16) limit("too many receivers in one SET");
            recv[nrecv] = consume_sym();
            rsub[nrecv] = opt_subscript();
            nrecv++;
        }
        if (nrecv == 0) die("SET needs at least one receiving item");
        if (is("UP") || is("DOWN")) {
            int down = is("DOWN");
            next(); expect("BY");
            for (int k = 0; k < nrecv; k++)
                if (!syms[recv[k]]->is_index)
                    die("SET ... UP BY and DOWN BY may only change an index-name");
            char save[MAXTOK];
            memcpy(save, tok.text, (size_t)tok.len + 1);
            int lit = is_numeric_literal(save);
            int ssym = -1;
            if (lit) next(); else ssym = consume_sym();
            Node *ssub = lit ? NULL : opt_subscript();
            int first = nstmt;
            if (!lit && (syms[ssym]->is_index || syms[ssym]->scale))
                die("SET ... BY needs an elementary integer item");
            for (int k = 0; k < nrecv; k++) {
                Stmt *m = new_stmt(down ? ST_SUB : ST_ADD);
                m->dst = recv[k]; m->dsub = rsub[k]; m->ssub = ssub;
                if (lit) {
                    m->imm = 1; m->immscale = 0;
                    m->immdigits = pool_scaled(save, 0);
                } else m->src = ssym;
            }
            set_sender(first);
            eat_period();
            return;
        }
        expect("TO");
        char save[MAXTOK];
        memcpy(save, tok.text, (size_t)tok.len + 1);
        int lit = is_numeric_literal(save);
        if (lit && (strchr(save, '.') || save[0] == '-' || atol(save) < 1))
            die("SET ... TO a literal takes a positive integer, an occurrence number");
        int ssym = -1;
        if (lit) next(); else ssym = consume_sym();
        Node *ssub = lit ? NULL : opt_subscript();
        int first = nstmt;
        /* The validity chart on III-12. An index-name receives anything; an
         * integer item receives only an index-name; an index data item
         * receives only an index. */
        for (int k = 0; k < nrecv; k++) {
            const Sym *r = syms[recv[k]];
            int src_is_index = !lit && syms[ssym]->is_index;
            if (r->is_index) continue;                 /* receives anything */
            if (!src_is_index)
                die("SET may only put an index-name into an item that is not "
                    "itself an index -- see the chart on III-12");
            if (r->is_alpha || r->is_group || r->scale)
                die("SET ... TO an item that is not an index needs an "
                    "elementary integer");
        }
        for (int k = 0; k < nrecv; k++) {
            Stmt *m = new_stmt(ST_MOVE);
            m->dst = recv[k]; m->dsub = rsub[k]; m->ssub = ssub;
            if (lit) {
                m->imm = 1; m->immscale = 0;
                m->immdigits = pool_scaled(save, 0);
            } else m->src = ssym;
        }
        set_sender(first);
        eat_period();
        return;
    }

    if (is("MULTIPLY") || is("DIVIDE")) {
        int div = is("DIVIDE");
        next();
        Node *a = parse_arith_expr();
        int into = 0;
        if (div) {
            if (is("INTO")) { into = 1; next(); }
            else if (is("BY")) next();
            else die("DIVIDE wants INTO or BY");
        } else expect("BY");
        Node *b = parse_arith_expr();
        Stmt *st = new_stmt(ST_COMPUTE);
        int first = st->ix;
        /* DIVIDE a INTO b  is  b / a;  DIVIDE a BY b  is  a / b. */
        Node *quot = div ? (into ? binop(N_DIV, b, a) : binop(N_DIV, a, b))
                         : binop(N_MUL, a, b);
        if (is("GIVING")) {
            next();
            giving_target(st);
            int qscale = syms[st->dst]->scale;
            arith_series(st, NULL, quot);
            if (is("REMAINDER")) {
                if (!div) die("REMAINDER belongs to DIVIDE");
                next();
                /* II-62: the remainder is the dividend less the product of the
                 * divisor and the quotient AS STORED -- truncated to the
                 * quotient item's scale, not rounded, whatever ROUNDED said.
                 * That is a second division, which is the honest price of not
                 * keeping a hidden copy of the quotient. */
                Stmt *r = new_stmt(ST_COMPUTE);
                r->src = -1;
                r->dst = consume_sym(); r->dsub = opt_subscript();
                Node *tq = node(N_TRUNC); tq->l = quot; tq->litscale = qscale;
                Node *dividend = into ? b : a, *divisor = into ? a : b;
                r->expr = binop(N_SUB, dividend, binop(N_MUL, tq, divisor));
                freeze_operand(first, nstmt - 1, quot);
            }
            parse_size_error(first);
            return;
        }
        if (is("REMAINDER")) die("REMAINDER needs GIVING");
        /* No GIVING: the second operand is the receiver, and there may be a
         * series of them. MULTIPLY a BY b is b = b * a; DIVIDE a INTO b is
         * b = b / a. DIVIDE a BY b has no meaning without GIVING. */
        if (div && !into) die("DIVIDE a BY b needs GIVING; DIVIDE a INTO b does not");
        if (b->kind != N_SYM)
            die(div ? "DIVIDE ... INTO needs an identifier to divide into"
                    : "MULTIPLY ... BY needs an identifier to multiply");
        st->dst = b->sym; st->dsub = b->sub;
        if (is("ROUNDED")) { st->rounded = 1; next(); }
        arith_series(st, div ? mk_div : mk_mul, a);
        parse_size_error(first);
        return;
    }

    if (is("COMPUTE")) {
        next();
        Stmt *st = new_stmt(ST_COMPUTE);
        int first = st->ix;
        giving_target(st);
        while (!is("=") && !is("EQUAL")) {
            if (tok.eof || is(".")) die("COMPUTE has no =");
            giving_target(new_stmt(ST_COMPUTE));
        }
        if (is("EQUAL")) { next(); if (is("TO")) next(); } else expect("=");
        Node *e = parse_arith_expr();
        for (int i = first; i < nstmt; i++) stmts[i]->expr = e;
        freeze_operand(first, nstmt - 1, e);
        parse_size_error(first);
        return;
    }

    if (is("PERFORM")) {
        next();
        /* These are reserved in COBOL-74 and cannot name a paragraph:
         * here they begin COBOL-85's inline PERFORM. */
        if (is("VARYING") || is("UNTIL") || is("WITH") || is("TEST"))
            die("an inline PERFORM, statements ended by END-PERFORM, is "
                "COBOL-85, not COBOL-74; PERFORM names a paragraph or section");
        Stmt *st = new_stmt(ST_PERFORM);
        st->para = proc_ref();
        if (is("THRU") || is("THROUGH")) {
            next(); st->thru = proc_ref();
        } else st->thru = st->para;

        st->vary2_sym = st->vary3_sym = -1;
        if (is("VARYING")) {
            next();
            st->vary_sym = consume_sym();
            if (chars_cat(syms[st->vary_sym]))
                die("PERFORM VARYING needs a numeric identifier");
            expect("FROM"); st->vary_from = parse_arith_expr();
            expect("BY");   st->vary_by = parse_arith_expr();
            expect("UNTIL"); st->cond = parse_cond();
            /* AFTER: up to two more levels, each with its own FROM, BY and
             * UNTIL, nested inside the one before it. II-83. */
            for (int lv = 2; is("AFTER"); lv++) {
                if (lv > 3) die("PERFORM VARYING takes at most two AFTER phrases");
                next();
                int vs = consume_sym();
                if (chars_cat(syms[vs]))
                    die("PERFORM VARYING ... AFTER needs a numeric identifier");
                expect("FROM"); Node *fr = parse_arith_expr();
                expect("BY");   Node *by = parse_arith_expr();
                expect("UNTIL"); Cond *c = parse_cond();
                if (lv == 2) { st->vary2_sym = vs; st->vary2_from = fr; st->vary2_by = by; st->acond2 = c; }
                else         { st->vary3_sym = vs; st->vary3_from = fr; st->vary3_by = by; st->acond3 = c; }
            }
        }
        else if (is("UNTIL")) { next(); st->cond = parse_cond(); }
        else if (!is(".") && (is_numeric_literal(tok.text) || lookup(tok.text) >= 0)) {
            /* the n TIMES form; guarded so a following statement's verb is
               never mistaken for a repeat count */
            st->times_expr = parse_arith_expr();
            expect("TIMES");
        }
        eat_period();
        return;
    }

    if (is("GO")) {
        next();
        if (is("TO")) next();
        Stmt *st = new_stmt(ST_GOTO);
        if (is(".")) {
            /* GO TO with no procedure-name (II-65): legal only as the single
             * sentence of a paragraph some ALTER names, whose branch cell
             * then supplies the target. Until an ALTER runs the target is
             * undefined; the cell starts out zero, so an early GO TO takes a
             * program check that names its own line rather than going
             * somewhere plausible. */
            st->para = "";
            eat_period();
            return;
        }
        st->para = proc_ref();
        if (is("DEPENDING") || (!is(".") && !starts_statement())) {
            /* GO TO procedure-name series DEPENDING ON identifier: the value 1
             * selects the first name, 2 the second, and a value outside the
             * series falls through. The names ride in the DISPLAY operand
             * slots, which nothing else in a GO TO uses. */
            st->op = ST_GODEP;
            st->ndop = 0;
            dop_add(st);
            st->dop[st->ndop++].lit = pool_str(st->para, (int)strlen(st->para));
            while (!is("DEPENDING")) {
                if (tok.eof || is(".")) die("GO TO names several procedures but has no DEPENDING ON");
                dop_add(st);
                st->dop[st->ndop++].lit = proc_ref();
            }
            next();
            if (is("ON")) next();
            st->src = consume_sym();
            st->ssub = opt_subscript();
            const Sym *v = syms[st->src];
            if (v->is_alpha || v->is_group || v->scale != 0)
                die("GO TO ... DEPENDING ON needs an elementary numeric integer");
        }
        eat_period();
        return;
    }

    if (is("OPEN")) {
        next();
        while (is("INPUT") || is("OUTPUT") || is("I-O") || is("EXTEND")) {
            int mode = is("INPUT") ? 1 : is("OUTPUT") ? 2 : is("I-O") ? 3 : 4;
            next();
            int any = 0;
            while (!tok.eof && !is(".") && !is("INPUT") && !is("OUTPUT")
                   && !is("I-O") && !is("EXTEND")) {
                int fi = file_index(tok.text);
                if (fi < 0) die("OPEN names something that is not a file");
                if (mode == 4 && files[fi].isam)
                    die("OPEN EXTEND on an ISAM file is not implemented");
                if (mode == 4 && files[fi].org)
                    die("OPEN EXTEND is for ORGANIZATION SEQUENTIAL in COBOL-74; open an INDEXED or RELATIVE file I-O to add records");
                if (mode == 3 && !files[fi].vsam && files[fi].isam)
                    die("OPEN I-O on an ISAM file is not implemented");
                if (mode == 1) files[fi].opened_input = 1;
                else if (mode == 2) files[fi].opened_output = 1;
                else if (mode == 3) files[fi].opened_io = 1;
                else { files[fi].opened_extend = 1; if (!files[fi].vsam) files[fi].opened_output = 1; }
                Stmt *st = new_stmt(ST_OPEN); st->dst = fi; st->src = mode;
                any = 1; next();
                if (is("REVERSED")) {
                    if (mode != 1) die("REVERSED goes with OPEN INPUT");
                    files[fi].reversed = 1; next();
                }
                if (is("WITH")) next();
                if (is("NO")) { next(); expect("REWIND"); }
            }
            if (!any) die("OPEN with no file named");
        }
        eat_period();
        return;
    }

    if (is("CLOSE")) {
        next();
        int any = 0;
        while (!tok.eof && !is(".") && !starts_statement()) {
            int fi = file_index(tok.text);
            if (fi < 0) die("CLOSE names something that is not a file");
            Stmt *cs = new_stmt(ST_CLOSE); cs->dst = fi;
            any = 1; next();
            /* CLOSE REEL/UNIT is a forced end of volume (FEOV); WITH NO REWIND
             * leaves the tape where it is (CLOSE LEAVE); WITH LOCK and FOR
             * REMOVAL close as usual -- there is no operator here to tell. */
            while (is("REEL") || is("UNIT") || is("WITH") || is("NO") ||
                   is("REWIND") || is("LOCK") || is("FOR") || is("REMOVAL")) {
                if (is("REEL") || is("UNIT")) cs->close_opt = 2;
                if (is("REWIND")) cs->close_opt = 1;
                next();
            }
        }
        if (!any) die("CLOSE with no file named");
        eat_period();
        return;
    }

    if (is("READ")) {
        next();
        int fi = file_index(tok.text);
        if (fi < 0) die("READ names something that is not a file");
        next();
        /* READ f NEXT is the sequential half of ACCESS IS DYNAMIC. Plain
         * READ on the same file is the keyed half, which is why one carries
         * AT END and the other INVALID KEY. */
        int rnext = 0;
        if (is("NEXT")) { rnext = 1; next(); }
        if (is("RECORD")) next();
        /* NEXT is in the relative and indexed READ, optional in sequential
         * access and required for a sequential read in dynamic (VI-24,
         * VII-29); the sequential I-O READ has no NEXT, which is COBOL-85. */
        if (rnext && files[fi].org == 0)
            die("READ ... NEXT on a sequential file is COBOL-85; COBOL-74's sequential "
                "READ has no NEXT");
        if (rnext && files[fi].access == 0) rnext = 0;   /* sequential anyway */
        if (rnext && files[fi].access != 2)
            die("READ NEXT needs ACCESS IS SEQUENTIAL or DYNAMIC");
        Stmt *st = new_stmt(ST_READ);
        st->dst = fi;
        st->read_next = rnext;
        if (is("INTO")) {
            /* READ f INTO x is READ f followed by MOVE record TO x, and the
             * move happens only when a record was actually read -- never on
             * the AT END path. */
            next();
            st->src = consume_sym();
        }
        if (is("KEY")) {
            /* KEY IS: which key the record is fetched by, and the key of
             * reference from then on (VI-24). */
            next(); if (is("IS")) next();
            int k = consume_sym();
            File *rf = &files[fi];
            if (rnext) die("READ NEXT takes no KEY phrase");
            if (rf->access == 0) die("READ ... KEY IS needs ACCESS RANDOM or DYNAMIC");
            if (k == rf->key_sym) st->altkey = 0;
            else {
                int a; for (a = 0; a < rf->nalt; a++) if (rf->alt_sym[a] == k) break;
                if (a == rf->nalt) die("READ ... KEY IS must name the RECORD KEY or an ALTERNATE RECORD KEY");
                st->altkey = a + 1;
            }
        }
        st->lab1 = ++nlabel;                 /* AT END */
        st->lab2 = ++nlabel;                 /* continue */
        if (is("INVALID")) {
            st->had_invalid = 1;
            next(); if (is("KEY")) next();
            parse_stmt_list(1);
        } else if (is("AT") || is("END")) {
            if (is("AT")) next();
            expect("END");
            st->had_atend = 1;
            parse_stmt_list(1);
        } else {
            /* No phrase at all. The sentence still has to be closed, and the
             * AT END condition is then the I-O system's business: a USE
             * procedure, if the file has one. */
            eat_period();
        }
        new_stmt(ST_LABEL)->dst = st->lab2;
        return;
    }

    if (is("WRITE")) {
        next();
        int i = consume_sym();
        int fi = syms[i]->fd_file;
        if (fi < 0) die("WRITE names something that is not a file's record");
        files[fi].has_write = 1;
        Stmt *st = new_stmt(ST_WRITE);
        st->dst = fi; st->rec = i; st->adv_sym = -1;
        if (is("FROM")) {
            /* WRITE r FROM x is MOVE x TO r followed by WRITE r. */
            next();
            st->src = consume_sym();
            st->ssub = opt_subscript();
        }
        if (is("BEFORE") || is("AFTER")) {
            int after = is("AFTER");
            next();
            if (is("ADVANCING")) next();
            if (is("PAGE")) { next(); st->adv = -1; }
            else if (tok.literal) die("ADVANCING takes an integer, an identifier or a mnemonic-name, not a nonnumeric literal");
            else if (is_numeric_literal(tok.text)) {
                st->adv = atoi(tok.text);
                if (st->adv < 0 || st->adv > 60)
                    die("ADVANCING takes 0 to 60 lines");
                next();
                if (is("LINE") || is("LINES")) next();
            } else if (mnem_dev(tok.text)) {
                /* A mnemonic-name for a channel: C01 through C12 skip to that
                 * channel, CSP suppresses spacing. Encoded as 1000 + channel,
                 * 1013 for CSP; the runtime turns those into the ASA code. */
                const char *dev = mnem_dev(tok.text);
                if (!strcmp(dev, "CSP")) st->adv = 1013;
                else if (dev[0] == 'C' && isdigit((unsigned char)dev[1]) && isdigit((unsigned char)dev[2]) && !dev[3]
                         && atoi(dev + 1) >= 1 && atoi(dev + 1) <= 12) st->adv = 1000 + atoi(dev + 1);
                else die("ADVANCING mnemonic-name must stand for C01 through C12 or CSP");
                next();
            } else {
                /* ADVANCING identifier LINES: the count is read at run time,
                 * which the runtime was already built for. */
                st->adv_sym = consume_sym(); st->adv_sub = opt_subscript();
                if (syms[st->adv_sym]->is_alpha || syms[st->adv_sym]->is_group || syms[st->adv_sym]->scale)
                    die("ADVANCING needs an integer item");
                st->adv = 0;
                if (is("LINE") || is("LINES")) next();
            }
            /* The runtime takes the count, or -1 for PAGE, negated when the
             * phrase was BEFORE -- which is what tells it to hold the advance
             * over rather than apply it. */
            st->adv_before = !after;
            files[fi].print = 1;
            snprintf(files[fi].pbuf, sizeof files[fi].pbuf, "FP%03d", fi);
        }
        if (is("AT") || is("END-OF-PAGE") || is("EOP")) {
            if (is("AT")) next();
            if (!is("END-OF-PAGE") && !is("EOP")) die("WRITE ... AT needs END-OF-PAGE");
            next();
            if (!files[fi].linage) die("END-OF-PAGE needs a file with a LINAGE clause -- IV-34");
            st->eop = 1; st->lab2 = ++nlabel;
            parse_stmt_list(1);
            new_stmt(ST_LABEL)->dst = st->lab2;
            return;
        }
        st->lab1 = ++nlabel;                 /* INVALID KEY */
        st->lab2 = ++nlabel;                 /* continue */
        if (is("INVALID")) {
            if (!files[fi].isam && !files[fi].vsam)
                die("INVALID KEY on WRITE needs an INDEXED file");
            st->had_invalid = 1;
            next(); if (is("KEY")) next();
            parse_stmt_list(1);
        } else {
            eat_period();
        }
        new_stmt(ST_LABEL)->dst = st->lab2;
        return;
    }

    /* REWRITE r [FROM x] [INVALID KEY ...] -- put back the record the last
     * READ is holding. DELETE f [RECORD] [INVALID KEY ...] -- erase it. Both
     * name what COBOL says they name: REWRITE a record, DELETE a file. */
    if (is("REWRITE")) {
        next();
        int i = consume_sym();
        int fi = syms[i]->fd_file;
        if (fi < 0) die("REWRITE names something that is not a file's record");
        if (files[fi].isam) die("REWRITE on an ISAM file is not implemented");
        Stmt *st = new_stmt(ST_REWRITE);
        st->dst = fi; st->rec = i;
        if (is("FROM")) { next(); st->src = consume_sym(); }
        st->lab1 = ++nlabel;                 /* INVALID KEY */
        st->lab2 = ++nlabel;                 /* continue */
        if (is("INVALID")) {
            st->had_invalid = 1;
            /* A sequential REWRITE has no key to be invalid, and the standard
             * gives it no INVALID KEY phrase. Refusing it is kinder than
             * generating a branch that can never be taken. */
            if (!files[fi].vsam)
                die("INVALID KEY has no meaning on a sequential REWRITE");
            next(); if (is("KEY")) next(); parse_stmt_list(1);
        }
        else eat_period();
        new_stmt(ST_LABEL)->dst = st->lab2;
        return;
    }

    if (is("DELETE")) {
        next();
        int fi = file_index(tok.text);
        if (fi < 0) die("DELETE names something that is not a file");
        if (!files[fi].vsam) die("DELETE is implemented for VSAM files only");
        next();
        if (is("RECORD")) next();
        Stmt *st = new_stmt(ST_DELETE);
        st->dst = fi;
        st->lab1 = ++nlabel;
        st->lab2 = ++nlabel;
        if (is("INVALID")) { st->had_invalid = 1; next(); if (is("KEY")) next(); parse_stmt_list(1); }
        else eat_period();
        new_stmt(ST_LABEL)->dst = st->lab2;
        return;
    }

    /* START f [KEY IS {EQUAL TO | NOT LESS THAN | GREATER THAN} k]
     *          [INVALID KEY ...]
     * Positions the file so the next sequential READ returns the record the
     * key phrase describes. The key named must be the RECORD KEY: that is
     * where the RPL's search argument already points, so there is nothing to
     * move and nothing to choose. */
    if (is("START")) {
        next();
        int fi = file_index(tok.text);
        if (fi < 0) die("START names something that is not a file");
        if (!files[fi].vsam) die("START is implemented for VSAM files only");
        next();
        files[fi].has_start = 1;
        Stmt *st = new_stmt(ST_START);
        st->dst = fi;
        st->src = 0;                         /* 0 KEQ, 1 KGE, 2 greater than */
        if (is("KEY")) {
            next(); if (is("IS")) next();
            if (is("=") || is("EQUAL")) {
                st->src = 0; next(); if (is("TO")) next();
            } else if (is(">") || is("GREATER")) {
                next(); if (is("THAN")) next();
                if (is("OR") || is("="))
                    die("START KEY IS GREATER THAN OR EQUAL TO is COBOL-85, not COBOL-74; "
                        "write NOT LESS THAN");
                st->src = 2;
            } else if (is(">=")) {
                die("START KEY IS >= is COBOL-85, not COBOL-74; write NOT <");
            } else if (is("NOT")) {
                next();
                if (!is("<") && !is("LESS")) die("START KEY IS NOT what?");
                next(); if (is("THAN")) next();
                st->src = 1;
            } else die("START KEY IS what?");
            int k = consume_sym();
            if (k == files[fi].key_sym) st->altkey = 0;
            else {
                /* An ALTERNATE RECORD KEY positions through its path and
                 * becomes the key of reference (VI-30). */
                int a; for (a = 0; a < files[fi].nalt; a++) if (files[fi].alt_sym[a] == k) break;
                if (a < files[fi].nalt) st->altkey = a + 1;
                else {
                    /* Or an alphanumeric item at the start of one: a generic
                     * key, compared over its own length (VI-30). */
                    const Sym *y = syms[k];
                    for (a = files[fi].org == 1 ? -1 : files[fi].nalt; a < files[fi].nalt; a++) {
                        const Sym *key = syms[a < 0 ? files[fi].key_sym : files[fi].alt_sym[a]];
                        if (y->offset == key->offset && y->bytes < key->bytes && !y->linkage) break;
                    }
                    if (a == files[fi].nalt || !(y->is_alpha || y->is_group))
                        die("START must name a RECORD KEY of the file, or an alphanumeric item that is the first part of one");
                    st->altkey = a + 1;
                    st->rec = k;
                }
            }
        }
        st->lab1 = ++nlabel;                 /* INVALID KEY */
        st->lab2 = ++nlabel;                 /* continue */
        if (is("INVALID")) { st->had_invalid = 1; next(); if (is("KEY")) next(); parse_stmt_list(1); }
        else eat_period();
        new_stmt(ST_LABEL)->dst = st->lab2;
        return;
    }

    if ((is("INITIATE") || is("TERMINATE") || is("GENERATE")) && in_reporting())
        die("GENERATE, INITIATE and TERMINATE may not appear in a USE BEFORE REPORTING procedure -- VIII 3.5.3(2)");
    if (is("INITIATE") || is("TERMINATE")) {
        int init = is("INITIATE");
        next();
        int n = 0;
        while (!tok.eof && !is(".") && !starts_statement()) {
            int r = report_index(tok.text);
            if (r < 0) die("INITIATE/TERMINATE names something that is not a report");
            new_stmt(init ? ST_INITIATE : ST_TERMINATE)->dst = r;
            next(); n++;
        }
        if (!n) die("INITIATE/TERMINATE needs a report-name");
        eat_period();
        return;
    }

    if (is("SUPPRESS")) {
        /* SUPPRESS PRINTING, VIII 3.3: inside a USE BEFORE REPORTING
         * procedure, the group about to be produced is not. */
        next(); if (is("PRINTING")) next();
        if (!in_reporting()) die("SUPPRESS may appear only in a USE BEFORE REPORTING procedure -- VIII 3.3.3(1)");
        new_stmt(ST_SUPPRESS);
        eat_period();
        return;
    }

    if (is("GENERATE")) {
        next();
        int r = report_index(tok.text);
        if (r >= 0) {
            /* GENERATE report-name: summary processing, VIII 3.1.3(2). */
            const Report *rp = &reports[r];
            int ndet = 0, nbody = 0;
            for (int k = 0; k < nrgroup; k++) {
                if (rgroups[k].report != r) continue;
                if (rgroups[k].type == RG_DETAIL) ndet++;
                if (rg_is_body(rgroups[k].type)) nbody++;
            }
            if (!rp->nctl) die("GENERATE report-name needs a CONTROL clause in the RD -- VIII 3.1.3(2)");
            if (ndet > 1) die("GENERATE report-name allows at most one DETAIL group -- VIII 3.1.3(2)");
            if (!nbody) die("GENERATE report-name needs at least one body group -- VIII 3.1.3(2)");
            Stmt *st = new_stmt(ST_GENERATE);
            st->dst = r; st->rec = 1;
            next();
            eat_period();
            return;
        }
        int g = rgroup_index(tok.text);
        if (g < 0) die("GENERATE names something that is not a report group or a report");
        if (rgroups[g].type != RG_DETAIL)
            die("GENERATE must name a DETAIL group -- VIII 3.1.3(1)");
        new_stmt(ST_GENERATE)->dst = g;
        next();
        if (is("OF") || is("IN")) {          /* qualified by the report-name */
            next();
            if (report_index(tok.text) != rgroups[g].report) die("GENERATE: the qualifier must be the group's report");
            next();
        }
        eat_period();
        return;
    }

    if (is("SEARCH")) {
        next();
        if (!is("ALL")) {
            /* Serial SEARCH (III-7): from the index's current value up to the
             * last occurrence, the WHEN conditions are tried in order at
             * each; the first true one runs its statements and ends the
             * search, none true steps the index (and the VARYING item) and
             * goes round, and stepping past the table is AT END. */
            int t = consume_sym();
            const Sym *tb = syms[t];
            if (tb->occurs < 1) die("SEARCH names something that is not a table");
            if (tb->index_sym < 0) die("SEARCH needs the table to have INDEXED BY");
            Stmt *st = new_stmt(ST_SEARCH);
            st->serial = 1;
            st->dst  = t;
            st->vary_sym = -1;
            st->lab1 = ++nlabel;             /* AT END */
            st->lab3 = ++nlabel;             /* past the whole statement */
            if (is("VARYING")) {
                next();
                st->vary_sym = consume_sym();
                if (syms[st->vary_sym]->is_alpha || syms[st->vary_sym]->is_group || syms[st->vary_sym]->scale)
                    die("SEARCH VARYING needs an index-name or an integer item");
                /* III-9: an index-name of this table is the one that searches;
                 * anything else is stepped beside the table's first. */
                if (syms[st->vary_sym]->index_of == t + 1) { st->src = st->vary_sym; st->vary_sym = -1; }
            }
            int have_atend = 0;
            if (is("AT") || is("END")) {
                if (is("AT")) next();
                expect("END");
                have_atend = 1;
            }
            new_stmt(ST_LABEL)->dst = st->lab1;
            if (have_atend) parse_stmt_list(1);
            new_stmt(ST_BRANCH)->dst = st->lab3;
            if (!is("WHEN")) die("SEARCH needs at least one WHEN");
            while (is("WHEN")) {
                next();
                if (st->nwhen >= 8) limit("too many WHEN phrases on one SEARCH");
                st->whens[st->nwhen] = parse_cond();
                st->when_lab[st->nwhen] = ++nlabel;
                new_stmt(ST_LABEL)->dst = st->when_lab[st->nwhen];
                st->nwhen++;
                parse_stmt_list(1);
                new_stmt(ST_BRANCH)->dst = st->lab3;
            }
            new_stmt(ST_LABEL)->dst = st->lab3;
            eat_period();
            return;
        }
        next();
        int t = consume_sym();
        const Sym *tb = syms[t];
        if (tb->occurs < 1) die("SEARCH ALL names something that is not a table");
        if (tb->index_sym < 0) die("SEARCH ALL needs the table to have INDEXED BY");
        if (tb->nkeys < 1) die("SEARCH ALL needs the table to have an ASCENDING or DESCENDING KEY");
        Stmt *st = new_stmt(ST_SEARCH);
        st->dst  = t;
        st->lab1 = ++nlabel;             /* AT END */
        st->lab2 = ++nlabel;             /* the WHEN body */
        st->lab3 = ++nlabel;             /* past the whole statement */
        st->src  = ++nlabel;             /* where "mid sorts before the target" lands */
        int have_atend = 0;
        if (is("AT") || is("END")) {
            if (is("AT")) next();
            expect("END");
            have_atend = 1;
        }
        /* The statement list order in the source is AT END first, then WHEN,
         * but both are reached by a branch out of the search loop. */
        new_stmt(ST_LABEL)->dst = st->lab1;
        if (have_atend) parse_stmt_list(1);
        new_stmt(ST_BRANCH)->dst = st->lab3;
        expect("WHEN");
        /* WHEN key-1 (index) = value-1 [AND key-2 (index) = value-2]...: the
         * keys named must be the table's, in order from the first. The binary
         * search needs "does the middle element sort before the target": for
         * one key that is key < value (or > for DESCENDING); for several it
         * is the first key deciding, or equal there and the next deciding. */
        Cond *c = parse_cond();
        Cond *eqs[8]; int neq = 0;
        for (Cond *w = c; ; w = w->cl) {
            Cond *leaf = (w->kind == C_AND) ? w->cr : w;
            if (leaf->kind != C_REL || leaf->op != REL_EQ)
                die("SEARCH ALL wants a WHEN of key (index) = value, joined by AND");
            if (neq >= 8) limit("too many keys in a SEARCH ALL WHEN");
            eqs[neq++] = leaf;
            if (w->kind != C_AND) break;
        }
        /* they were collected right to left */
        for (int a = 0, z = neq - 1; a < z; a++, z--) { Cond *x = eqs[a]; eqs[a] = eqs[z]; eqs[z] = x; }
        /* Each test names a KEY, the keys may come in any order, and a key
         * tested brings every key declared before it (the SEARCH rules). Put
         * them in key order for the comparison below. */
        Cond *byk[8] = {0};
        for (int k = 0; k < neq; k++) {
            Node *l = eqs[k]->l;
            int ki = -1;
            if (l->kind == N_SYM)
                for (int j = 0; j < tb->nkeys; j++) if (tb->keys[j] == l->sym) ki = j;
            if (ki < 0) {
                char m[160];
                snprintf(m, sizeof m, "SEARCH ALL: the WHEN may test only the table's KEY "
                         "items, each as key (index) = value%s%s%s",
                         l->kind == N_SYM ? "; " : "", l->kind == N_SYM ? syms[l->sym]->name : "",
                         l->kind == N_SYM ? " is not one" : "");
                die(m);
            }
            if (byk[ki]) die("SEARCH ALL: the WHEN tests the same key twice");
            byk[ki] = eqs[k];
        }
        for (int k = 0; k < neq; k++) {
            if (!byk[k]) {
                char m[160];
                snprintf(m, sizeof m, "SEARCH ALL: a WHEN that tests a key must test the keys "
                         "declared before it too, and %s is not tested", syms[tb->keys[k]]->name);
                die(m);
            }
            eqs[k] = byk[k];
        }
        st->cond = c;
        /* before = LESS1 or (EQ1 and (LESS2 or (EQ2 and ...))) */
        Cond *before = NULL;
        for (int k = neq - 1; k >= 0; k--) {
            Cond *less = cnode(C_REL);
            less->op = tb->keydesc[k] ? REL_GT : REL_LT;
            less->l = eqs[k]->l; less->r = eqs[k]->r;
            if (!before) before = less;
            else {
                Cond *eq = cnode(C_REL); eq->op = REL_EQ; eq->l = eqs[k]->l; eq->r = eqs[k]->r;
                Cond *and_ = cnode(C_AND); and_->cl = eq; and_->cr = before;
                Cond *or_ = cnode(C_OR); or_->cl = less; or_->cr = and_;
                before = or_;
            }
        }
        st->cond2 = before;
        new_stmt(ST_LABEL)->dst = st->lab2;
        parse_stmt_list(1);
        new_stmt(ST_LABEL)->dst = st->lab3;
        eat_period();
        return;
    }

    if (is("CANCEL")) {
        /* CANCEL identifier / 'literal' (XII-7): the program is released, and
         * the next CALL of it finds it in its initial state. A program not
         * loaded is left alone. */
        next();
        while (!tok.eof && !is(".") && !starts_statement()) {
            Stmt *st = new_stmt(ST_CANCEL);
            st->src = -1;
            if (tok.literal) {
                const char *x = ext_name(tok.text, tok.len, "CANCEL");
                st->para = pool_str(x, (int)strlen(x));
                next();
            } else {
                st->src = consume_sym();
                if (!syms[st->src]->is_alpha || syms[st->src]->bytes > 8)
                    die("CANCEL identifier needs an alphanumeric item of at most 8 characters");
                st->para = "";
            }
        }
        eat_period();
        return;
    }

    if (is("CALL")) {
        /* ANS COBOL has only CALL 'literal', which the linkage editor resolves
         * -- there is no CALL identifier and so nothing to decide at compile
         * time. Dynamic loading is what the corpus's DYNALOAD routine provides
         * at run time, and DYNALOAD is itself reached by an ordinary static
         * call like any other subroutine.
         *
         * Every CALL leaves the callee's R15 in RETURN-CODE, as IKFCBL00's
         * do, so the register exists in any program that calls: a program
         * that never names it still ends with its last callee's return code
         * as the step's condition code (measured: a CALL returning 4, then
         * STOP RUN, is COND CODE 0004). A loop PERFORMed UNTIL RETURN-CODE
         * NOT = 0 around a CALL depends on it, and ran forever without. */
        { int cur = wslen; make_retcode(&cur); }
        next();
        Stmt *st = new_stmt(ST_CALL);
        st->src = -1;
        if (tok.literal) {
            const char *x = ext_name(tok.text, tok.len, "CALL");
            st->para = pool_str(x, (int)strlen(x));
            next();
        } else {
            /* CALL identifier, 2 IPC 0,2: the name is read at run time and the
             * program loaded by name -- what the DYNALOAD idiom did by hand.
             * IBM's ANS COBOL had no such thing; the standard does. */
            st->src = consume_sym();
            if (!syms[st->src]->is_alpha || syms[st->src]->bytes > 8)
                die("CALL identifier needs an alphanumeric item of at most 8 characters");
            st->para = "";
        }
        if (is("USING")) {
            next();
            while (!tok.eof && !is(".") && !starts_statement() && !is("ON") && !is("OVERFLOW")
                   && !is("RETURNING") && !is("GIVING")) {
                if (st->ndop >= 64) limit("more than 64 CALL arguments");
                if (!tok.literal && (is("BY") || is("REFERENCE") || is("CONTENT") || is("VALUE")))
                    die("BY REFERENCE, BY CONTENT and BY VALUE in CALL ... USING are COBOL-85, "
                        "not COBOL-74; a COBOL-74 CALL passes every operand by reference");
                if (tok.literal || isdigit((unsigned char)tok.text[0]))
                    die("CALL ... USING passes data items, not literals: move the "
                        "literal to an item and pass that");
                dop_add(st);
                st->dop[st->ndop].sym = consume_sym();
                st->dop[st->ndop].sub = opt_subscript();
                st->dop[st->ndop].litlen = 0;
                st->ndop++;
            }
        }
        if (!tok.literal && (is("RETURNING") || is("GIVING") || is("EXCEPTION")))
            die("CALL ... RETURNING and ON EXCEPTION are not COBOL-74; ON OVERFLOW is");
        if (is("ON") || is("OVERFLOW")) {
            /* XII-5, general rule 4: when the called program cannot be
             * brought into memory, nothing is called and the imperative
             * statement runs. Only a CALL identifier loads at run time; a
             * CALL literal is linked in, so its overflow cannot happen. */
            if (is("ON")) next();
            if (is("EXCEPTION"))
                die("CALL ... ON EXCEPTION is not COBOL-74; ON OVERFLOW is");
            expect("OVERFLOW");
            st->had_atend = 1;
            st->lab1 = ++nlabel;
            st->lab2 = ++nlabel;
            parse_stmt_list(1);
            new_stmt(ST_LABEL)->dst = st->lab2;
            return;
        }
        eat_period();
        return;
    }

    if (is("ACCEPT")) {
        /* Format 1 at level 1: one transfer from the implementor's device,
         * which here is SYSIN. The FROM phrase -- both the mnemonic-name and
         * DATE/DAY/TIME -- is level 2. */
        next();
        Stmt *st = new_stmt(ST_ACCEPT);
        st->dst = consume_sym();
        st->dsub = opt_subscript();
        if (is("FROM")) {
            /* Level 2: a mnemonic-name, or DATE (YYMMDD), DAY (YYDDD) or
             * TIME (HHMMSSth), each moved to the item under the MOVE rules. */
            next();
            if (is("DATE")) st->acc_from = 1;
            else if (is("DAY")) st->acc_from = 2;
            else if (is("TIME")) st->acc_from = 3;
            else {
                const char *dev = io_dev(tok.text);
                if (!dev) die("ACCEPT FROM needs DATE, DAY, TIME, CONSOLE, SYSIN or a mnemonic-name from SPECIAL-NAMES");
                if (!strcmp(dev, "CONSOLE")) st->acc_from = 4;
                else if (strcmp(dev, "SYSIN") && strcmp(dev, "SYSIPT"))
                    die("ACCEPT FROM: the mnemonic must stand for SYSIN, SYSIPT or CONSOLE");
            }
            next();
        }
        eat_period();
        return;
    }

    if (is("ALTER")) {
        /* ALTER para-1 TO [PROCEED TO] para-2, ... II-57. Syntax rule 1: the
         * altered paragraph holds a single sentence that is a GO TO without
         * DEPENDING, which is what lets the branch be compiled indirect. */
        next();
        do {
            Stmt *st = new_stmt(ST_ALTER);
            st->segno = cur_segno;
            st->para = proc_ref();
            expect("TO");
            if (is("PROCEED")) { next(); expect("TO"); }
            st->thru = proc_ref();
        } while (!tok.eof && !is(".") && !starts_statement());
        eat_period();
        return;
    }

    if (is("INSPECT")) {
        /* INSPECT id TALLYING ... [REPLACING ...] / INSPECT id REPLACING ...
         * At level 1 the compared and replacing operands are single character
         * items, which is what makes every clause a byte test. */
        next();
        Stmt *st = new_stmt(ST_INSPECT);
        st->dst = consume_sym();
        st->dsub = opt_subscript();
        if (syms[st->dst]->usage != U_DISPLAY)
            die("INSPECT needs a USAGE DISPLAY item");
        st->ins_unsign = 1;
        st->ins_first = ninsop;
        int any = 0;
        while (is("TALLYING") || is("REPLACING")) {
            int repl = is("REPLACING");
            next();
            while (!tok.eof && !is(".") && !is("TALLYING") && !is("REPLACING")
                   && !starts_statement()) {
                if (ninsop >= MAXINSOP) limit("too many INSPECT clauses");
                InsOp *o = &insops[ninsop];
                memset(o, 0, sizeof *o);
                o->c_sym = o->by_sym = o->bf_sym = -1;
                int tally = -1;
                /* After ALL, LEADING or FIRST a series of operands may follow
                 * under the same word -- REPLACING ALL 'A' BY 'B' 'C' BY 'D',
                 * TALLYING C FOR ALL 'A' 'B' -- so a bare operand here takes
                 * the kind (and counter) of the operation before it. For
                 * TALLYING an identifier followed by FOR is a new counter and
                 * anything else is such an operand. */
                int cont = 0, taken = -1; Node *takensub = NULL;
                if (!repl) {
                    if (tok.literal || fig_code(tok.text) != FIG_NONE) cont = 1;
                    else {
                        taken = consume_sym();
                        takensub = opt_subscript();
                        if (is("FOR")) {
                            next();
                            o->tsub = takensub;
                            tally = taken; taken = -1;
                            if (syms[tally]->scale || syms[tally]->is_alpha || syms[tally]->is_group)
                                die("the TALLYING counter must be an elementary integer");
                        } else cont = 2;         /* an operand of the series */
                    }
                } else if (!is("CHARACTERS") && !is("ALL") && !is("LEADING") && !is("FIRST"))
                    cont = 1;
                if (cont) {
                    if (ninsop == st->ins_first || insops[ninsop-1].kind == INS_T_CHARS
                        || insops[ninsop-1].kind == INS_R_CHARS)
                        die("INSPECT wants ALL, LEADING, CHARACTERS or -- when replacing -- FIRST");
                    o->kind = insops[ninsop-1].kind;
                    if (!repl) { tally = insops[ninsop-1].tally; o->tsub = insops[ninsop-1].tsub; }
                    if (cont == 2) {
                        if (!(syms[taken]->is_alpha || syms[taken]->is_group) && syms[taken]->usage != U_DISPLAY)
                            die("an INSPECT operand must be a DISPLAY item");
                        taken = ins_item(st, taken, takensub);
                        o->c_sym = taken; o->c_len = ins_length(syms[taken]);
                    } else ins_operand(st, &o->c_sym, o->c_lab, &o->c_len);
                } else if (is("CHARACTERS")) {
                    next();
                    o->kind = repl ? INS_R_CHARS : INS_T_CHARS;
                } else {
                    if (is("ALL"))          { next(); o->kind = repl ? INS_R_ALL   : INS_T_ALL; }
                    else if (is("LEADING")) { next(); o->kind = repl ? INS_R_LEAD  : INS_T_LEAD; }
                    else if (is("FIRST") && repl) { next(); o->kind = INS_R_FIRST; }
                    else die("INSPECT wants ALL, LEADING, CHARACTERS"
                             " or -- when replacing -- FIRST");
                    ins_operand(st, &o->c_sym, o->c_lab, &o->c_len);
                }
                if (repl) {
                    expect("BY");
                    ins_operand(st, &o->by_sym, o->by_lab, &o->by_len);
                    if (o->kind == INS_R_CHARS) {
                        if (o->by_len != 1) die("CHARACTERS BY takes a single character");
                    } else if (o->by_len != o->c_len)
                        die("the replacing string must be the same length as the one it replaces -- II-70");
                }
                if (is("BEFORE") || is("AFTER")) {
                    o->bf_after = is("AFTER");
                    next();
                    if (is("INITIAL")) next();
                    ins_operand(st, &o->bf_sym, o->bf_lab, &o->bf_len);
                    if (is("BEFORE") || is("AFTER"))
                        die("BEFORE and AFTER together in one INSPECT phrase are "
                            "COBOL-85; COBOL-74 takes one of them");
                }
                o->tally = tally;
                ninsop++; any = 1;
            }
        }
        if (!any && is("CONVERTING"))
            die("INSPECT ... CONVERTING is COBOL-85, not COBOL-74; IBM's TRANSFORM "
                "does the same here");
        if (!any) die("INSPECT needs a TALLYING or REPLACING phrase");
        st->ins_n = ninsop - st->ins_first;
        /* The counters are found once, before the scan adds to any. */
        for (int k = st->ins_first; k < ninsop; k++)
            for (int j = st->ins_first; j < ninsop; j++)
                freeze_subs(st, insops[k].tsub, insops[j].tally);
        eat_period();
        return;
    }

    if (is("EXAMINE")) {
        /* EXAMINE, IBM's verb from before INSPECT, lowered onto INSPECT's
         * operations. What each form does was measured on IKFCBL00:
         *   TALLYING ALL|LEADING x          counts into TALLY, reset first
         *   TALLYING UNTIL FIRST x          counts every character before x,
         *                                   all of them when there is no x
         *   ... REPLACING BY y              replaces exactly what was counted
         *   REPLACING ALL|LEADING|FIRST x BY y
         *   REPLACING UNTIL FIRST x BY y    every character before x
         * Operands are single characters, and matching is on bytes: the last
         * digit of a signed item carries its sign and matches no digit. */
        next();
        int target = consume_sym();
        Node *tsub = opt_subscript();
        if (syms[target]->usage != U_DISPLAY)
            die("EXAMINE needs a USAGE DISPLAY item");
        int tallying = is("TALLYING");
        if (!tallying && !is("REPLACING")) die("EXAMINE wants TALLYING or REPLACING");
        next();
        if (tallying) {
            /* TALLY starts from zero; INSPECT only ever adds to its counter. */
            int cur = wslen;
            make_tally(&cur);
            Stmt *z = new_stmt(ST_MOVE);
            z->dst = tally_sym;
            z->imm = 1; z->immscale = 0; z->immdigits = pool_scaled("0", 0);
        }
        Stmt *st = new_stmt(ST_INSPECT);
        st->dst = target;
        st->dsub = tsub;
        st->ins_first = ninsop;
        int kind;                           /* 0 ALL, 1 LEADING, 2 FIRST, 3 UNTIL FIRST */
        if (is("ALL")) kind = 0;
        else if (is("LEADING")) kind = 1;
        else if (is("FIRST") && !tallying) kind = 2;
        else if (is("UNTIL")) { next(); if (!is("FIRST")) die("EXAMINE wants UNTIL FIRST"); kind = 3; }
        else die(tallying ? "EXAMINE TALLYING wants ALL, LEADING or UNTIL FIRST"
                          : "EXAMINE REPLACING wants ALL, LEADING, FIRST or UNTIL FIRST");
        next();
        char xlab[12], ylab[12] = ""; int xlen, ylen = 0, xs, ys = -1;
        examine_operand(st, &xs, xlab, &xlen);
        int repl = !tallying;
        if (tallying && is("REPLACING")) { next(); expect("BY"); examine_operand(st, &ys, ylab, &ylen); repl = 1; }
        else if (!tallying) { expect("BY"); examine_operand(st, &ys, ylab, &ylen); }
        if (tallying) {
            if (ninsop >= MAXINSOP) limit("too many INSPECT clauses");
            InsOp *o = &insops[ninsop++];
            memset(o, 0, sizeof *o);
            o->c_sym = o->by_sym = o->bf_sym = -1;
            o->tally = tally_sym;
            if (kind == 3) {
                o->kind = INS_T_CHARS;
                o->bf_sym = xs; snprintf(o->bf_lab, sizeof o->bf_lab, "%s", xlab); o->bf_len = xlen;
            } else {
                o->kind = kind ? INS_T_LEAD : INS_T_ALL;
                o->c_sym = xs; snprintf(o->c_lab, sizeof o->c_lab, "%s", xlab); o->c_len = xlen;
            }
        }
        if (repl) {
            if (ninsop >= MAXINSOP) limit("too many INSPECT clauses");
            InsOp *o = &insops[ninsop++];
            memset(o, 0, sizeof *o);
            o->c_sym = o->by_sym = o->bf_sym = -1;
            o->tally = -1;
            o->by_sym = ys; snprintf(o->by_lab, sizeof o->by_lab, "%s", ylab); o->by_len = ylen;
            if (kind == 3) {
                o->kind = INS_R_CHARS;
                o->bf_sym = xs; snprintf(o->bf_lab, sizeof o->bf_lab, "%s", xlab); o->bf_len = xlen;
            } else {
                o->kind = kind == 0 ? INS_R_ALL : kind == 1 ? INS_R_LEAD : INS_R_FIRST;
                o->c_sym = xs; snprintf(o->c_lab, sizeof o->c_lab, "%s", xlab); o->c_len = xlen;
            }
        }
        st->ins_n = ninsop - st->ins_first;
        eat_period();
        return;
    }

    if (is("SORT")) {
        parse_sort();
        return;
    }
    if (is("MERGE")) {
        parse_merge();
        return;
    }

    if (is("RELEASE")) {
        /* RELEASE record [FROM identifier]: FROM is a MOVE first, as WRITE
         * FROM is. The record goes to the sort from the SD's area. */
        next();
        int r = consume_sym();
        int fi = syms[r]->fd_file;
        if (fi < 0 || !files[fi].sort) die("RELEASE names something that is not a sort file's record");
        if (is("FROM")) {
            next();
            Stmt *m = new_stmt(ST_MOVE);
            m->src = consume_sym(); m->ssub = opt_subscript();
            m->dst = r;
        }
        new_stmt(ST_RELEASE)->dst = fi;
        eat_period();
        return;
    }

    if (is("RETURN")) {
        /* RETURN sort-file [RECORD] [INTO identifier] AT END ..., the READ
         * of the sort's output. Same shape as READ: the AT END statements
         * follow, and the label after them is where a record continues. */
        next();
        int fi = file_index(tok.text);
        if (fi < 0 || !files[fi].sort) die("RETURN names something that is not a sort file");
        next();
        if (is("RECORD")) next();
        Stmt *st = new_stmt(ST_RETURN);
        st->dst = fi;
        if (is("INTO")) { next(); st->src = consume_sym(); st->ssub = opt_subscript(); }
        st->lab1 = ++nlabel;
        st->lab2 = ++nlabel;
        if (is("AT")) next();
        expect("END");
        st->had_atend = 1;
        parse_stmt_list(1);
        new_stmt(ST_LABEL)->dst = st->lab2;
        return;
    }

    if (is("ENTER")) {
        /* ENTER language-name [routine-name]. II-63 -- it exists to let a
         * program change language mid-stream, and there is no other language
         * here to change to, so it is accepted and does nothing. That is what
         * "full capabilities for the ENTER statement" amounts to when the
         * implementor offers one language. */
        next();
        while (!tok.eof && !is(".")) next();
        eat_period();
        return;
    }

    if (is("NEXT")) {
        /* II-66: skip to the period that ends this sentence. The label is
         * planted when that period is eaten, so a NEXT SENTENCE inside IF
         * lands after the ELSE as well. */
        next();
        expect("SENTENCE");
        if (!next_sentence_lab) next_sentence_lab = ++nlabel;
        new_stmt(ST_BRANCH)->dst = next_sentence_lab;
        eat_period();
        return;
    }

    if (is("GOBACK")) {                 /* what the corpus uses, not STOP RUN */
        next();
        Stmt *st = new_stmt(ST_STOP); st->src = 1;   /* back to the caller */
        eat_period();
        return;
    }

    if (is("STOP")) {
        next();
        if (!is("RUN")) {
            /* STOP literal (II-82): the literal goes to the operator, and
             * the program goes on when the operator answers. IKFCBL00 does
             * it with a WTOR, IKF000A, answered with an empty reply,
             * measured on TK5; so does this. */
            int numeric = !tok.literal && is_numeric_literal(tok.text);
            if (!tok.literal && !numeric)
                die("STOP takes RUN or a literal; a figurative constant is not implemented");
            if (tok.literal && tok.len > 120) die("a STOP literal is at most 120 characters");
            Stmt *st = new_stmt(ST_STOP); st->src = 2;
            st->para = pool_str(tok.text, tok.literal ? tok.len : (int)strlen(tok.text));
            next();
            eat_period();
            return;
        }
        next();
        Stmt *st = new_stmt(ST_STOP); st->src = 0;   /* the run unit ends */
        eat_period();
        return;
    }

    if (is("EXIT")) {
        next();
        if (is("PROGRAM")) {
            /* EXIT PROGRAM (XII-6): in a called program, return to the
             * caller; in a main program, nothing at all. Which one this is
             * cannot be known here beyond a PROCEDURE DIVISION USING, so a
             * called program without parameters gets the no-op -- and
             * GOBACK, which always returns, is the way out for it. */
            next();
            new_stmt(ST_EXITPGM);
            eat_period();
            return;
        }
        new_stmt(ST_EXIT);
        eat_period();
        return;
    }

    if (tok.text[0] && !tok.literal) {
        char nm[31];
        int nmcard = tok.card;
        snprintf(nm, sizeof nm, "%s", tok.text);
        next();
        int a_section = 0;
        if (is("SECTION")) {
            next();
            /* A segment-number. Every section stays resident; what a program
             * can observe of segmentation -- an independent segment (50 to 99)
             * back in its initial state, its altered GO TOs as written -- is
             * done through SEGCUR (see use_segs). */
            cur_segno = 0;
            if (!is(".")) {
                if (tok.literal || !is_numeric_literal(tok.text))
                    die("a SECTION header takes only an optional segment-number");
                int v = 0;
                for (int k = 0; k < tok.len; k++) {
                    if (!isdigit((unsigned char)tok.text[k])) die("a segment-number is an integer from 0 to 99");
                    v = v * 10 + (tok.text[k] - '0');
                    if (v > 99) die("a segment-number is an integer from 0 to 99");
                }
                if (v >= 50 && in_declaratives) {
                    /* IX-4, syntax rule 3. IKFCBL00 warns and takes 0
                     * (IKF1131I-W), and so does this compiler. */
                    warn("a declarative section's segment-number must be below 50; 0 is assumed");
                    v = 0;
                }
                cur_segno = v;
                next();
            }
            a_section = 1;
        }
        if (is(".")) {
            next(); at_period = 1;
            /* A section's name is unique; a paragraph's, within its section. */
            int sect = -1, dup = 0;
            for (int k = 0; k < npara; k++) if (paras[k].is_section) sect = k;
            for (int k = 0; k < npara; k++)
                if (!strcmp(paras[k].name, nm) && (a_section || paras[k].is_section || k > sect)) dup = 1;
            if (dup)
                die(a_section ? "duplicate section name" : "duplicate paragraph name");
            if (npara >= MAXPARA) limit("too many paragraphs");
            check_user_word(nm, a_section ? "a section-name" : "a paragraph-name");
            snprintf(paras[npara].name, sizeof paras[npara].name, "%s", nm);
            paras[npara].is_range_end = 0;
            paras[npara].is_section = a_section;
            paras[npara].segno = cur_segno;
            paras[npara].card = nmcard;
            Stmt *st = new_stmt(ST_PARA);
            st->para = pool_str(nm, (int)strlen(nm));
            st->dst = npara++;
            return;
        }
        if (cobol85_word(nm)) die85(nm);
        if (!strcmp(nm, "END"))   /* reserved in 1974; begins no sentence */
            die("END PROGRAM is COBOL-85, not COBOL-74; a program ends "
                "with its last line");
        char m[160];
        snprintf(m, sizeof m, "'%s' is not a verb this compiler knows, and a sentence must begin with one", nm);
        die(m);
    }
    die("unexpected token in PROCEDURE DIVISION");
}

/* One sentence, from the top level: its first statement is marked, since a
 * code block may begin there and nowhere inside it. */
static void parse_sentence(void)
{
    int s0 = nstmt;
    if (RECOVER_SET(recover_jb) == 0) {
        recovering = 1;
        at_period = 0;
        parse_stmt_list(0);
        if (s0 < nstmt) stmts[s0]->new_sentence = 1;
    } else {
        nstmt = s0;                 /* the sentence that failed is dropped */
        if (!at_period) skip_to_period();   /* unless the error came after its period */
    }
    recovering = 0;
}

static void parse_stmt_list(int allow_else)
{
    while (!tok.eof && !at_period) {
        if (allow_else && (is("ELSE") || is("OTHERWISE"))) return;
        /* WHEN ends a SEARCH's AT END clause. Nothing else begins with it, so
         * stopping here unconditionally is safe. */
        if (is("WHEN")) return;
        parse_one_statement();
    }
}

static void parse_procedure(void)
{
    lex_parens = 1;
    expect("PROCEDURE"); expect("DIVISION");
    if (is("USING")) {
        next();
        is_subprogram = 1;
        while (!is(".")) {
            if (nusing >= MAXLINK) limit("too many USING parameters");
            int i = consume_sym();
            if (!syms[i]->linkage)
                die("PROCEDURE DIVISION USING names an item that is not in the "
                    "LINKAGE SECTION");
            if (syms[i]->level != 1 && syms[i]->level != 77)
                die("PROCEDURE DIVISION USING needs a level 01 or 77 item");
            using_parm[nusing++] = i;
        }
    }
    expect(".");
    if (is("DECLARATIVES")) {
        next(); expect(".");
        in_declaratives = 1;
        while (!tok.eof && !is("END")) {
            /* Each declarative is a section whose header is followed at once
             * by USE -- syntax rule 1 -- so USE has to be recognised before
             * the statement parser sees it. */
            if (!is("USE")) { parse_sentence(); continue; }
            next();
            if (ndecl >= MAXDECL) limit("too many declarative sections");
            if (is("BEFORE")) {
                /* USE BEFORE REPORTING identifier, VIII 3.5: run just before
                 * the named report group is produced. */
                next(); expect("REPORTING");
                Decl *d = &decls[ndecl];
                memset(d, 0, sizeof *d);
                if (npara == 0 || !paras[npara-1].is_section)
                    die("USE must follow a section header in the declaratives");
                d->sect = npara - 1;
                d->group = rgroup_index(tok.text);
                if (d->group < 0) die("USE BEFORE REPORTING must name a report group");
                for (int k = 0; k < ndecl; k++)
                    if (decls[k].group == d->group) die("a report group may appear in only one USE statement -- VIII 3.5.3(2)");
                next();
                expect(".");
                ndecl++;
                continue;
            }
            if (is("AFTER")) next();
            if (is("STANDARD")) next();
            if (is("EXCEPTION") || is("ERROR")) next();
            else die("USE ... EXCEPTION or ERROR PROCEDURE, or USE BEFORE REPORTING, "
                     "are the forms this compiler implements");
            if (is("PROCEDURE")) next();
            if (is("ON")) next();
            Decl *d = &decls[ndecl];
            memset(d, 0, sizeof *d);
            d->group = -1;
            if (npara == 0 || !paras[npara-1].is_section)
                die("USE must follow a section header in the declaratives");
            d->sect = npara - 1;
            while (!tok.eof && !is(".")) {
                if      (is("INPUT"))  { d->mode = 1; next(); }
                else if (is("OUTPUT")) { d->mode = 2; next(); }
                else if (is("I-O"))    { d->mode = 3; next(); }
                else if (is("EXTEND")) { d->mode = 4; next(); }
                else {
                    int fi = file_index(tok.text);
                    if (fi < 0) die("USE ... ON names something that is not a file");
                    if (d->nfiles >= 8) limit("too many files in one USE");
                    d->file[d->nfiles++] = fi;
                    next();
                }
            }
            expect(".");
            ndecl++;
        }
        expect("END"); expect("DECLARATIVES"); expect(".");
        in_declaratives = 0;
        decl_end_para = npara;
    }
    int stopped = 0, sentences = 0;
    while (!tok.eof) { parse_sentence(); sentences++; }
    /* IKFCBL00's IKF1043I-W: the last sentence is taken as ended. */
    if (sentences && !at_period && !nerrors)
        warn("the last sentence has no period; one is assumed");
    for (int i = 0; i < nstmt; i++)
        if (stmts[i]->op == ST_STOP || (is_subprogram && stmts[i]->op == ST_EXITPGM))
            stopped = 1;
    (void)stopped;   /* no STOP RUN is fine: falling off the end is one (#39) */
    ref_sect = -1;
    for (int i = 0; i < nstmt; i++) {
        if (stmts[i]->op == ST_PARA && paras[stmts[i]->dst].is_section) ref_sect = stmts[i]->dst;
        ref_line = stmts[i]->line;
        if (stmts[i]->op == ST_ALTER) {
            int a = para_index(stmts[i]->para, "ALTER"), b = para_index(stmts[i]->thru, "ALTER ... TO");
            if (paras[a].segno >= 50 && paras[a].segno != stmts[i]->segno) {
                /* II-58, general rule 2; IKFCBL00 refuses it too (IKF4098I-E). */
                char m[200];
                snprintf(m, sizeof m, "ALTER of '%s', a GO TO in independent segment %d, from "
                         "segment %d: an independent segment's GO TO may be altered only "
                         "from its own segment", paras[a].name, paras[a].segno, stmts[i]->segno);
                die_at(stmts[i]->line, m);
            }
            paras[a].altered = 1;
            stmts[i]->dst = a; stmts[i]->src = b;
            continue;
        }
        if (stmts[i]->op == ST_GOTO) {
            if (!stmts[i]->para[0]) { stmts[i]->dst = -1; continue; }   /* bare: an ALTER supplies it */
            stmts[i]->dst = para_index(stmts[i]->para, "GO TO");
            continue;
        }
        if (stmts[i]->op == ST_GODEP) {
            for (int k = 0; k < stmts[i]->ndop; k++)
                stmts[i]->dop[k].sym = para_index(stmts[i]->dop[k].lit, "GO TO ... DEPENDING");
            continue;
        }
        if (stmts[i]->op != ST_PERFORM) continue;
        int a = para_index(stmts[i]->para, "PERFORM"), b = para_index(stmts[i]->thru, "PERFORM THRU");
        /* b may stand before a: control may get there by GO TO (II-79). */
        /* Naming a section means all of it. Without THRU the range end is the
         * same name, so this one line covers PERFORM SECT and
         * PERFORM PARA THRU SECT alike. */
        if (paras[b].is_section) b = section_end(b);
        stmts[i]->dst = a; stmts[i]->src = b;
        paras[b].is_range_end = 1;
    }
    /* A merge takes no records from the program: RELEASE in its output
     * procedure has nowhere to go. */
    for (int m = 0; m < nmerge; m++) {
        if (!merges[m].out) continue;
        int a = merges[m].out->dst, b = merges[m].out->src;
        int cur = -1;
        for (int i = 0; i < nstmt; i++) {
            if (stmts[i]->op == ST_PARA) cur = stmts[i]->dst;
            else if (stmts[i]->op == ST_RELEASE && cur >= a && cur <= b)
                die("RELEASE in a MERGE's output procedure: a merge takes no records from the program");
        }
    }
    /* Syntax rule 1 on II-57: an altered paragraph holds a single sentence that
     * is a GO TO without DEPENDING. Finding that GO TO is also how its original
     * target is learnt, which is what the branch cell starts out holding. */
    for (int a = 0; a < npara; a++) {
        if (!paras[a].altered) continue;
        int found = -1;
        for (int i = 0; i < nstmt; i++) {
            if (stmts[i]->op != ST_PARA || stmts[i]->dst != a) continue;
            for (int j = i + 1; j < nstmt; j++) {
                if (stmts[j]->op == ST_LABEL) continue;   /* not a sentence */
                if (stmts[j]->op == ST_GOTO) {
                    /* A bare GO TO has no target of its own: the cell starts
                     * out zero and the first ALTER fills it. */
                    found = stmts[j]->para[0] ? stmts[j]->dst : -2;
                } else found = -1;
                break;
            }
            break;
        }
        if (found == -2) { paras[a].alter_to = -1; continue; }
        if (found < 0) {
            char m[128];
            snprintf(m, sizeof m, "ALTER names '%s', which must hold a single "
                     "sentence that is a GO TO -- syntax rule 1 on II-57",
                     paras[a].name);
            die(m);
        }
        paras[a].alter_to = found;
    }

    for (int a = 0; a < npara; a++)
        if (paras[a].altered && paras[a].segno >= 50) use_segs = 1;

    /* A bare GO TO is legal only inside a paragraph some ALTER names. */
    {
        int cur = -1;
        for (int i = 0; i < nstmt; i++) {
            if (stmts[i]->op == ST_PARA) cur = stmts[i]->dst;
            if (stmts[i]->op == ST_GOTO && !stmts[i]->para[0] && (cur < 0 || !paras[cur].altered))
                die("GO TO without a procedure-name is allowed only in a paragraph that an ALTER names -- II-65");
        }
    }

    /* A USE procedure is entered and returned from exactly as a PERFORM range
     * is -- general rule 2 on IV-32 -- so its last paragraph needs the same
     * return through the range's exit cell. */
    for (int d = 0; d < ndecl; d++)
        paras[section_end(decls[d].sect)].is_range_end = 1;
}

/* Which declarative section covers this file, or -1. A file named outright
 * wins over one matched by open mode. */
static int decl_for(int fi)
{
    for (int d = 0; d < ndecl; d++)
        for (int k = 0; k < decls[d].nfiles; k++)
            if (decls[d].file[k] == fi) return d;
    for (int d = 0; d < ndecl; d++) {
        if (decls[d].nfiles || !decls[d].mode) continue;
        const File *f = &files[fi];
        if ((decls[d].mode == 1 && f->opened_input)  ||
            (decls[d].mode == 2 && f->opened_output) ||
            (decls[d].mode == 3 && f->opened_io)     ||
            (decls[d].mode == 4 && f->opened_extend)) return d;
    }
    return -1;
}

static int section_end(int i)
{
    int j = i;
    for (int k = i + 1; k < npara; k++) {
        if (paras[k].is_section) break;
        j = k;
    }
    return j;
}

/* ---- base locator cells -------------------------------------------------
 * WORKING-STORAGE and the file records live in their own CSECT, COBWS, cut
 * into 4096-byte chunks. Each chunk has a BL cell in the program CSECT
 * holding its address; a data base register is loaded from the cell and a
 * USING makes the chunk's symbols resolvable. This is the same idea the DMAP
 * showed IKFCBL00 using with its BL=1 cells, and it is what decouples the
 * size of WORKING-STORAGE from code addressability.
 *
 * A field may straddle a chunk boundary: only its first byte has to be within
 * 4095 of the base.
 *
 * The USING state has to match what the registers actually hold at run time,
 * so it is dropped at every label and after every PERFORM -- anywhere control
 * can arrive from somewhere that left different chunks loaded.
 */
/* A DS length modifier is at most 65535, but the duplication factor is not, so
 * a reservation wider than that is written as a count of one-byte fields. The
 * two forms reserve the same bytes; only the assembler's limit differs. A
 * 4,000-entry table put "DS XL239940" in front of IFOX00, which took IFO199 on
 * the length and then reported six addressability errors on the items that had
 * silently moved. */
#define DSMAX 65535
static const char *ds_len(char *buf, size_t n, char type, int len)
{
    if (len <= DSMAX) snprintf(buf, n, "%cL%d", type, len);
    else              snprintf(buf, n, "%d%c", len, type);
    return buf;
}

#define CHUNK 4096
/* Two data bases, not three. R10 became a third CODE base when GL042's program
 * CSECT reached 9272 bytes and overran the 8192 that two code bases cover --
 * SAVEAREA sat past the end and every reference to it failed IFO209. No work
 * register was free to take the job, so the cheapest correct trade was to give
 * one back from the data side: a program with more than 8K of WORKING-STORAGE
 * now reloads its data bases more often, which costs instructions, not
 * correctness. */
#define NBASE 2
static const int base_reg[NBASE] = { 8, 9 };
static int base_chunk[NBASE] = { -9999, -9999 };
static int base_displacement[NBASE];
static int base_next;
/* How many of them are in use. WORKING-STORAGE that fits one chunk, with no
 * LINKAGE SECTION, needs one base -- which is nearly every program -- and
 * then R9 serves the constants region as a third base, 12K of it (#36). */
static int nbase_live = NBASE;
static long con_limit = 8192;

static void reset_bases(void)
{
    char b[64]; int j = 0, any = 0;
    b[0] = 0;
    for (int i = 0; i < nbase_live; i++) {
        if (base_chunk[i] == -9999) continue;
        j += snprintf(b + j, sizeof b - j, "%s%d", any ? "," : "", base_reg[i]);
        any = 1;
        base_chunk[i] = -9999;
    }
    if (any) asm_line("", "DROP", b, "");
    base_next = 0;
}

/* Areas are numbered: 0.. are WORKING-STORAGE chunks, and -(n+1) is LINKAGE
 * area n, whose base cell holds an address the caller supplied rather than one
 * of our own. The displacement identifies a 4K window inside that parameter. */
#define LINK_AREA(n) (-((n) + 1))

static void need_base(int area, int displacement)
{
    char b[64];
    for (int i = 0; i < nbase_live; i++)
        if (base_chunk[i] == area && base_displacement[i] == displacement) return;
    int slot = base_next % nbase_live;
    base_next++;
    if (base_chunk[slot] != -9999) {
        snprintf(b, sizeof b, "%d", base_reg[slot]);
        asm_line("", "DROP", b, "");
    }
    if (area < 0) {
        int a = -area - 1;
        snprintf(b, sizeof b, "%d,PBL%04d", base_reg[slot], a);
        asm_line("", "L", b, "parameter address");
        /* Advance from the caller's pointer without another scratch register
         * or changing the condition code. An LA displacement is at most 4095. */
        for (int remaining = displacement; remaining > 0; ) {
            int step = remaining < CHUNK ? remaining : CHUNK - 1;
            snprintf(b, sizeof b, "%d,%d(,%d)", base_reg[slot], step, base_reg[slot]);
            asm_line("", "LA", b, "advance within caller's storage");
            remaining -= step;
        }
        if (displacement)
            snprintf(b, sizeof b, "LS%04d+%d,%d", a, displacement, base_reg[slot]);
        else
            snprintf(b, sizeof b, "LS%04d,%d", a, base_reg[slot]);
        asm_line("", "USING", b, "");
    } else {
        snprintf(b, sizeof b, "%d,BL%04d", base_reg[slot], area);
        asm_line("", "L", b, "base locator");
        snprintf(b, sizeof b, "WSC%04d,%d", area, base_reg[slot]);
        asm_line("", "USING", b, "");
    }
    base_chunk[slot] = area;
    base_displacement[slot] = displacement;
}

static void need_sym_base(const Sym *sy)
{
    if (sy->linkage) need_base(LINK_AREA(sy->link_area), sy->offset / CHUNK * CHUNK);
    else             need_base(sy->offset / CHUNK, 0);
}

/* ED patterns, emitted as hex constants. */
static struct { char label[16]; unsigned char b[PIC_MAXMASK]; int len; } mconsts[64];
static int nmconst;

static const char *intern_mask(const unsigned char *pat, int len)
{
    for (int i = 0; i < nmconst; i++)
        if (mconsts[i].len == len && !memcmp(mconsts[i].b, pat, (size_t)len))
            return mconsts[i].label;
    if (nmconst >= 64) limit("too many ED patterns");
    snprintf(mconsts[nmconst].label, sizeof mconsts[nmconst].label, "M%04d", nmconst + 1);
    memcpy(mconsts[nmconst].b, pat, (size_t)len);
    mconsts[nmconst].len = len;
    return mconsts[nmconst++].label;
}

/* Halfword constants, for the element-size multiply. */
#define MAXHCONST 256
static struct { char label[16]; int v; } hconsts[MAXHCONST];
static int nhconst;

static const char *intern_half(int v)
{
    /* A halfword holds -32768..32767. Past that the assembler takes IFO203,
     * truncates, and carries on at RC=4 -- so the program assembles and is
     * quietly wrong. An OCCURS of 40000 became -25536 and every serial SEARCH
     * took AT END at once. Refuse instead. */
    if (v < -32768 || v > 32767)
        die("a table or element this large needs a fullword constant, which "
            "this path does not emit yet");
    for (int i = 0; i < nhconst; i++) if (hconsts[i].v == v) return hconsts[i].label;
    if (nhconst >= MAXHCONST) limit("too many halfword constants");
    snprintf(hconsts[nhconst].label, sizeof hconsts[nhconst].label, "H%04d", nhconst + 1);
    hconsts[nhconst].v = v;
    return hconsts[nhconst++].label;
}

/* Fullword constants: binary literals too wide for AH. */
#define MAXFCONST 1024
static struct { char label[16]; long v; } fconsts[MAXFCONST];
static int nfconst;

static const char *intern_full(long v)
{
    for (int i = 0; i < nfconst; i++) if (fconsts[i].v == v) return fconsts[i].label;
    if (nfconst >= MAXFCONST) limit("too many fullword constants");
    snprintf(fconsts[nfconst].label, sizeof fconsts[nfconst].label,
             nfconst < 999 ? "FC%03d" : "FC%04d", nfconst + 1);
    fconsts[nfconst].v = v;
    return fconsts[nfconst++].label;
}

/* A numeric literal as the binary integer a COMP item of the given scale
 * holds: the digits shifted to that scale. 0 when the literal has more
 * decimal places than the item (the general path truncates those) or the
 * value does not fit a fullword. */
static int binary_lit_value(const char *digits, int litscale, int scale, long *out)
{
    if (litscale > scale) return 0;
    const char *p = digits; int neg = 0;
    if (*p == '-') { neg = 1; p++; } else if (*p == '+') p++;
    long v = 0;
    for (; *p; p++) {
        if (!isdigit((unsigned char)*p)) return 0;
        if (v > 214748364L) return 0;
        v = v * 10 + (*p - '0');
    }
    for (int k = 0; k < scale - litscale; k++) {
        if (v > 214748364L) return 0;
        v *= 10;
    }
    if (v > 2147483647L) return 0;
    *out = neg ? -v : v;
    return 1;
}

static void gen_comp_load_r(const Sym *sy, Node *sub, int reg, const char *comment);

/* Leave (subscript - 1) in reg, as a binary integer. */
static void gen_subscript(Node *sub, int reg)
{
    char b[96];
    if (sub->sub) die("a subscript may not itself be subscripted");
    if (sub->kind == N_LIT) {
        long v = atol(sub->lit);
        if (v < 1) die("a subscript literal must be 1 or more");
        /* LA carries the value in a 12-bit displacement, so it can only
         * reach 4095. A literal subscript past that -- a table of more than
         * 4096 elements -- has to come from a constant instead. */
        if (v - 1 <= 4095) {
            snprintf(b, sizeof b, "%d,%ld", reg, v - 1);
            asm_line("", "LA", b, "subscript-1");
        } else {
            snprintf(b, sizeof b, "%d,%s", reg, intern_full((int)(v - 1)));
            asm_line("", "L", b, "subscript-1");
        }
        return;
    }
    if (sub->kind == N_ADD || sub->kind == N_SUB) {
        /* Relative indexing, index-name + or - integer (III-6): the index
         * holds an occurrence number, so the integer is added to it. */
        Node *l = sub->l, *r = sub->r;
        if (!(l && l->kind == N_SYM && !l->sub && syms[l->sym]->is_index))
            die("J + 1 as a subscript is COBOL-85; COBOL-74 allows + or - only after an "
                "index-name");
        if (!r || r->kind != N_LIT || r->litscale != 0 || r->lit[0] == '-')
            die("relative indexing takes an unsigned integer literal: index-name + 1");
        long k = atol(r->lit);
        gen_subscript(l, reg);
        if (k == 0) return;
        if (sub->kind == N_ADD && k <= 4095 && reg) {          /* LA 0,1(,0) is 1 */
            snprintf(b, sizeof b, "%d,%ld(,%d)", reg, k, reg);
            asm_line("", "LA", b, "relative index");
        } else {
            snprintf(b, sizeof b, "%d,%s", reg, intern_full((int)k));
            asm_line("", sub->kind == N_ADD ? "A" : "S", b, "relative index");
        }
        return;
    }
    if (sub->kind != N_SYM) die("a subscript must be a literal or a data name");
    const Sym *sy = syms[sub->sym];
    if (sy->scale != 0 || sy->is_alpha || sy->is_group)
        die("a subscript must be an integer data item");
    need_sym_base(sy);
    switch (sy->usage) {
    case U_COMP:
        gen_comp_load_r(sy, NULL, reg, "subscript");
        break;
    case U_DISPLAY:
        /* Without a sign that has its own place; PACK drops the zone a
         * leading overpunch is in. */
        snprintf(b, sizeof b, "DWK(8),%s%s(%d)", sy->label, sy->sgn_sep && sy->sgn_lead ? "+1" : "",
                 sy->bytes - (sy->sgn_sep ? 1 : 0));
        asm_line("", "PACK", b, "subscript");
        snprintf(b, sizeof b, "%d,DWK", reg);
        asm_line("", "CVB", b, "");
        break;
    default:
        snprintf(b, sizeof b, "DWK(8),%s(%d)", sy->label, sy->bytes);
        asm_line("", "ZAP", b, "subscript");
        snprintf(b, sizeof b, "%d,DWK", reg);
        asm_line("", "CVB", b, "");
        break;
    }
    snprintf(b, sizeof b, "%d,0", reg);
    asm_line("", "BCTR", b, "subscript-1");
}

/* Operand text for a field.
 *
 * The form depends on the instruction, which is the part that bites:
 *   FR_SS_LEN    SS operand carrying a length -- both operands of ZAP, PACK,
 *                UNPK, AP, CP; the FIRST operand of MVC and CLC
 *   FR_SS_NOLEN  the SECOND operand of MVC and CLC. SS-a format has one
 *                length only, and writing D(5) there means "base register 5",
 *                not "length 5" -- which assembles cleanly and then branches
 *                into hyperspace.
 *   FR_RX        RX operand: L, LH, ST, STH
 *
 * A subscripted reference cannot use an index register, because SS format has
 * none, so the element address is computed into reg instead. */
enum { FR_SS_LEN, FR_SS_NOLEN, FR_RX };

static void field_ref_m(const Sym *sy, Node *sub, int mode, int len, int reg,
                        char *out, size_t outn)
{
    char b[96];
    if (!sub) {
        if (sy->occ_depth > 0) {
            char m[128];
            snprintf(m, sizeof m, "%s needs %d subscript%s", sy->name, sy->occ_depth,
                     sy->occ_depth == 1 ? "" : "s");
            die(m);
        }
        need_sym_base(sy);
        if (mode == FR_SS_LEN) snprintf(out, outn, "%s(%d)", sy->label, len);
        else                   snprintf(out, outn, "%s", sy->label);
        return;
    }
    if (sy->occ_depth == 0)
        die("subscript on an item that is not inside an OCCURS table");
    int given = 0;
    for (Node *q = sub; q; q = q->next) given++;
    if (given != sy->occ_depth) {
        char m[128];
        snprintf(m, sizeof m, "%s needs %d subscript%s, not %d",
                 sy->name, sy->occ_depth, sy->occ_depth == 1 ? "" : "s", given);
        die(m);
    }
    /* address = label + sum over levels of (subscript - 1) * element size,
     * outermost level first. One term goes straight into reg; the rest are
     * built in R0 and added, which is free because nothing else is live
     * between the two instructions. */
    int lvl = 0;
    for (Node *q = sub; q; q = q->next, lvl++) {
        int r = (lvl == 0) ? reg : 0;
        gen_subscript(q, r);
        int elem = syms[sy->occ_chain[lvl]]->elem;
        if (elem != 1) {
            snprintf(b, sizeof b, "%d,%s", r, intern_half(elem));
            asm_line("", "MH", b, "times element size");
        }
        if (lvl > 0) {
            snprintf(b, sizeof b, "%d,0", reg);
            asm_line("", "AR", b, "add this dimension");
        }
    }
    need_sym_base(sy);
    snprintf(b, sizeof b, "%d,%s(%d)", reg, sy->label, reg);
    asm_line("", "LA", b, "element address");
    switch (mode) {
    case FR_SS_LEN:   snprintf(out, outn, "0(%d,%d)", len, reg); break;
    case FR_SS_NOLEN: snprintf(out, outn, "0(%d)", reg);         break;
    default:          snprintf(out, outn, "0(,%d)", reg);        break;
    }
}

static void field_ref(const Sym *sy, Node *sub, int len, int reg, char *out, size_t outn)
{
    field_ref_m(sy, sub, len ? FR_SS_LEN : FR_RX, len, reg, out, outn);
}

/* ---- arithmetic ---------------------------------------------------------
 * Everything is computed in packed decimal, which is what COBOL semantics
 * want and what S/370 does in hardware. Binary (COMP) operands are converted
 * in and out with CVD/CVB; zoned (DISPLAY) with PACK/UNPK. Scale alignment is
 * SRP, whose shift count is the low six bits of the second operand address
 * read as a signed value, so a right shift of k is encoded as 64-k.
 */

/* Labels generated during code emission, past the ones the parser handed out. */
static int genlabel;

/* Translate-and-test tables for the class conditions, emitted only when used. */
enum { CLS_DIGIT, CLS_ALPHA, CLS_SIGN, CLS_N };
static int class_used[CLS_N];
static void need_class_table(int which) { class_used[which] = 1; }
static void gen_load(const Sym *sy, Node *sub, const char *wk);
static void gen_store(const Sym *sy, Node *sub, const char *wk);
static void gen_store_op(const Sym *sy, Node *sub, const char *op);

/* VSAM addresses an RRDS by a fullword record number. A RELATIVE KEY that is
 * already one is used in place; any other elementary integer -- which is all
 * the standard asks for -- is converted through the file's own cell before a
 * request that reads the number, and back after one that sets it. */
static void rrn_cell_sym(const File *f, Sym *out)
{
    memset(out, 0, sizeof *out);
    out->usage = U_COMP; out->digits = 9; out->bytes = out->elem = 4;
    out->occ_parent = out->gparent = out->index_sym = out->askey_sym = -1;
    out->fd_file = out->redef_from = out->redef_cap = -1;
    snprintf(out->label, sizeof out->label, "%sK", f->label);
    snprintf(out->name, sizeof out->name, "RRN");
}
static void gen_rrn_to_cell(const File *f)
{
    if (!f->rrn_via_cell || f->key_sym < 0) return;
    Sym cell; rrn_cell_sym(f, &cell);
    asm_comment("  the RELATIVE KEY into VSAM's search argument");
    gen_load(syms[f->key_sym], NULL, "PWK1");
    gen_store(&cell, NULL, "PWK1");
}
static void gen_rrn_from_cell(const File *f)
{
    if (!f->rrn_via_cell || f->key_sym < 0) return;
    Sym cell; rrn_cell_sym(f, &cell);
    asm_comment("  and the number VSAM used back into the RELATIVE KEY");
    gen_load(&cell, NULL, "PWK1");
    gen_store(syms[f->key_sym], NULL, "PWK1");
}
static const char *intern_const(const char *digits);

/* A zoned item whose sign is not a trailing overpunch is copied to ZWK first
 * and taken apart there, so the same code serves a subscripted reference. */
static void gen_sign_load(const Sym *sy, Node *sub, const char *wk)
{
    char b[128], f[64];
    int n = sy->digits;
    /* MVC carries one length, on its first operand -- so the source must come
     * back without one. */
    field_ref_m(sy, sub, FR_SS_NOLEN, sy->elem, 7, f, sizeof f);
    snprintf(b, sizeof b, "ZWK(%d),%s", sy->elem, f);
    asm_line("", "MVC", b, "the item, sign and all");
    if (!sy->sgn_sep) {
        /* Leading overpunch: give the trailing digit the leading zone, make
         * the leading digit plain, and PACK as usual. MVZ moves zones only. */
        snprintf(b, sizeof b, "ZWK+%d(1),ZWK", n - 1);
        asm_line("", "MVZ", b, "the sign moves to where PACK looks for it");
        asm_line("", "OI", "ZWK,X'F0'", "the leading digit is a digit again");
        snprintf(b, sizeof b, "%s(16),ZWK(%d)", wk, n);
        asm_line("", "PACK", b, "zoned -> packed");
        return;
    }
    /* SEPARATE: the digits pack on their own and the sign character decides. */
    snprintf(b, sizeof b, "%s(16),ZWK+%d(%d)", wk, sy->sgn_lead ? 1 : 0, n);
    asm_line("", "PACK", b, "the digits, without the sign character");
    snprintf(b, sizeof b, "ZWK+%d,C'-'", sy->sgn_lead ? 0 : n);
    asm_line("", "CLI", b, "negative?");
    int lab = ++genlabel;
    char l[16]; snprintf(l, sizeof l, "L%04d", lab);
    asm_line("", "BNE", l, "");
    snprintf(b, sizeof b, "%s+15,X'F0'", wk);
    asm_line("", "NI", b, "clear the sign nibble");
    snprintf(b, sizeof b, "%s+15,X'0D'", wk);
    asm_line("", "OI", b, "and make it negative");
    asm_line(l, "DS", "0H", "");
}

/* The reverse: build the zoned form in ZWK, sign where the clause asks for it,
 * then move the whole item into place. */
static void gen_sign_store(const Sym *sy, Node *sub, const char *wk)
{
    char b[128], f[64];
    int n = sy->digits;
    if (!sy->sgn_sep) {
        snprintf(b, sizeof b, "ZWK(%d),%s(16)", n, wk);
        asm_line("", "UNPK", b, "packed -> zoned");
        snprintf(b, sizeof b, "ZWK(1),ZWK+%d", n - 1);
        asm_line("", "MVZ", b, "the sign moves to the leading digit");
        snprintf(b, sizeof b, "ZWK+%d,X'F0'", n - 1);
        asm_line("", "OI", b, "the trailing digit is a digit again");
    } else {
        snprintf(b, sizeof b, "ZWK+%d(%d),%s(16)", sy->sgn_lead ? 1 : 0, n, wk);
        asm_line("", "UNPK", b, "packed -> zoned");
        snprintf(b, sizeof b, "ZWK+%d,X'F0'", (sy->sgn_lead ? 1 : 0) + n - 1);
        asm_line("", "OI", b, "no overpunch: the sign has its own position");
        { char kr[32]; snprintf(b, sizeof b, "%s(16),%s", wk, const_ref("0", kr, sizeof kr)); }
        asm_line("", "CP", b, "negative?");
        int lneg = ++genlabel, ldone = ++genlabel;
        char ln[16], ld[16];
        snprintf(ln, sizeof ln, "L%04d", lneg);
        snprintf(ld, sizeof ld, "L%04d", ldone);
        asm_line("", "BM", ln, "");
        snprintf(b, sizeof b, "ZWK+%d,C'+'", sy->sgn_lead ? 0 : n);
        asm_line("", "MVI", b, "");
        asm_line("", "B", ld, "");
        asm_line(ln, "DS", "0H", "");
        snprintf(b, sizeof b, "ZWK+%d,C'-'", sy->sgn_lead ? 0 : n);
        asm_line("", "MVI", b, "");
        asm_line(ld, "DS", "0H", "");
    }
    field_ref(sy, sub, sy->elem, 6, f, sizeof f);
    snprintf(b, sizeof b, "%s,ZWK", f);
    asm_line("", "MVC", b, "the item, sign and all");
    (void)n;
}

/* PACK and UNPK hold each operand length in four bits, so 16 bytes is the
 * widest zoned field either can convert -- and the standard's ceiling is 18
 * digits. The extra one or two leading digits are converted separately and
 * moved into the packed field's free nibbles.
 *
 * With n digits and k = n - 16 left over, PACK of the low 16 digits lands
 * 17 nibbles right-justified in the 10-byte area, so nibbles 0, 1 and 2 are
 * free; the leading digits belong at nibbles 3-k .. 2. MVZ moves a high
 * nibble on its own, which is what makes the second one land without
 * disturbing the digit beside it. */
static void gen_wide_load(const Sym *sy, Node *sub, const char *wk)
{
    char b[128], f[64];
    int k = sy->digits - 16;
    field_ref_m(sy, sub, FR_SS_NOLEN, sy->elem, 7, f, sizeof f);
    snprintf(b, sizeof b, "ZWK(%d),%s", sy->elem, f);
    asm_line("", "MVC", b, "the whole zoned item");
    /* The packed value has to end where a 16-byte field's sign lives, so the
     * 10 bytes go at the RIGHT of the work area and the six in front are
     * cleared. Within those ten, PACK leaves nibbles 0, 1 and 2 free. */
    snprintf(b, sizeof b, "%s(6),%s", wk, wk);
    asm_line("", "XC", b, "the high half of the work area is zero");
    snprintf(b, sizeof b, "%s+6(10),ZWK+%d(16)", wk, k);
    asm_line("", "PACK", b, "the low 16 digits, with the sign");
    snprintf(b, sizeof b, "DWK(2),ZWK(%d)", k);
    asm_line("", "PACK", b, "and the leading digits on their own");
    if (k == 2) {
        snprintf(b, sizeof b, "%s+6(1),DWK", wk);
        asm_line("", "MVC", b, "digit 1 into the free byte");
    }
    snprintf(b, sizeof b, "%s+7(1),DWK+1", wk);
    asm_line("", "MVZ", b, "and the next one into the free nibble");
}

/* The reverse. UNPK of the low 16 digits fills all but the leading ones;
 * those come out of the packed field's top byte separately. */
static void gen_wide_store(const Sym *sy, Node *sub, const char *wk)
{
    char b[128], f[64];
    int k = sy->digits - 16;
    snprintf(b, sizeof b, "ZWK+%d(16),%s+7(9)", k, wk);
    asm_line("", "UNPK", b, "the low 16 digits, sign and all");
    snprintf(b, sizeof b, "DWK(3),%s+6(2)", wk);
    asm_line("", "UNPK", b, "the leading digits");
    snprintf(b, sizeof b, "ZWK(%d),DWK+%d", k, 3 - k);
    asm_line("", "MVC", b, "into the front of the item");
    asm_line("", "OI", "ZWK,X'F0'", "as plain digits");
    if (k == 2) asm_line("", "OI", "ZWK+1,X'F0'", "");
    if (!sy->is_signed) {
        snprintf(b, sizeof b, "ZWK+%d,X'F0'", sy->digits - 1);
        asm_line("", "OI", b, "unsigned: force an F zone");
    }
    field_ref(sy, sub, sy->elem, 6, f, sizeof f);
    snprintf(b, sizeof b, "%s,ZWK", f);
    asm_line("", "MVC", b, "the whole zoned item");
}

/* LH/L/STH/ST need the field on a halfword or fullword. Interiors are packed
 * with no slack, so a COMP after a PIC X sits at offset 1 and those RX
 * instructions take a specification exception. MVC through DWK, which is
 * aligned, is the byte-oriented way to the same register. */
static int comp_rx_aligned(const Sym *sy)
{
    return sy->elem > 0 && sy->offset % sy->elem == 0;
}

static void gen_comp_load_r(const Sym *sy, Node *sub, int reg, const char *comment)
{
    char b[96], f[64];
    if (comp_rx_aligned(sy)) {
        field_ref(sy, sub, 0, 7, f, sizeof f);
        snprintf(b, sizeof b, "%d,%s", reg, f);
        asm_line("", sy->elem == 2 ? "LH" : "L", b, comment);
    } else {
        field_ref_m(sy, sub, FR_SS_NOLEN, sy->elem, 7, f, sizeof f);
        snprintf(b, sizeof b, "DWK(%d),%s", sy->elem, f);
        asm_line("", "MVC", b, "COMP, not on its boundary");
        snprintf(b, sizeof b, "%d,DWK", reg);
        asm_line("", sy->elem == 2 ? "LH" : "L", b, comment);
    }
}

static void gen_comp_store_r(const Sym *sy, Node *sub, int reg)
{
    char b[96], f[64];
    if (!sy->is_signed) {
        /* An unsigned receiver stores the absolute value, as the DISPLAY and
         * COMP-3 stores do with their F zone (#28). */
        snprintf(b, sizeof b, "%d,%d", reg, reg);
        asm_line("", "LPR", b, "unsigned: the magnitude");
    }
    if (comp_rx_aligned(sy)) {
        field_ref(sy, sub, 0, 6, f, sizeof f);
        snprintf(b, sizeof b, "%d,%s", reg, f);
        asm_line("", sy->elem == 2 ? "STH" : "ST", b, "");
    } else {
        /* A subscript conversion can overwrite DWK. Compute the address
         * while the result is still in the register. */
        field_ref_m(sy, sub, FR_SS_LEN, sy->elem, 6, f, sizeof f);
        snprintf(b, sizeof b, "%d,DWK", reg);
        asm_line("", sy->elem == 2 ? "STH" : "ST", b, "");
        snprintf(b, sizeof b, "%s,DWK", f);
        asm_line("", "MVC", b, "COMP, not on its boundary");
    }
}

static void gen_load(const Sym *sy, Node *sub, const char *wk)
{
    char b[128], f[64];
    if (IS_FLOAT(sy)) die("a floating-point item cannot be used here (as a subscript, a count, a key, or in a statement that has no floating-point form)");
    switch (sy->usage) {
    case U_DISPLAY:
        if (sy->digits > 16) { gen_wide_load(sy, sub, wk); break; }
        if (sy->sgn_lead || sy->sgn_sep) { gen_sign_load(sy, sub, wk); break; }
        field_ref(sy, sub, sy->elem, 7, f, sizeof f);
        snprintf(b, sizeof b, "%s(16),%s", wk, f);
        asm_line("", "PACK", b, "zoned -> packed");
        break;
    case U_COMP3:
        field_ref(sy, sub, sy->elem, 7, f, sizeof f);
        snprintf(b, sizeof b, "%s(16),%s", wk, f);
        asm_line("", "ZAP", b, "");
        break;
    case U_COMP:
        gen_comp_load_r(sy, sub, 2, "");
        asm_line("", "CVD", "2,DWK", "binary -> packed");
        snprintf(b, sizeof b, "%s(16),DWK(8)", wk);
        asm_line("", "ZAP", b, "");
        break;
    }
}

/* DISPLAY shows a COMP or COMP-3 item converted, as IKFCBL00 does. */
static int display_converts(const Sym *sy)
{
    return !sy->is_alpha && !sy->is_group && !sy->edited && sy->usage != U_DISPLAY;
}

/* Its digits, zoned, into ZWK: one per PICTURE position, the low-order ones
 * of the value. A negative sign stays overpunched on the last; anything
 * else gets an F zone, so a positive value prints as plain digits. UNPK
 * writes at most 16 bytes, so an 18-digit COMP-3 takes a second one for the
 * high-order digits, shifted a nibble right by MVO to sit before a sign. */
static void gen_fload_sym(const Sym *sy, Node *sub);
static int use_float;
/* A number into a register. LA reaches 4095; above that the number is
 * built from its 4K multiple and the rest, still without a literal, since a
 * paragraph's code block cannot count on reaching the literal pool. A MOVE
 * of a 4096-byte item assembled to IFO208 before this (Harry E, H390-MVS). */
static void load_int(int reg, long n, const char *cmt)
{
    char b[64];
    if (n < 0 || n >= 16L * 1024 * 1024) die("internal: a length beyond 24 bits");
    if (n <= 4095) {
        snprintf(b, sizeof b, "%d,%ld", reg, n); asm_line("", "LA", b, cmt);
        return;
    }
    snprintf(b, sizeof b, "%d,%ld", reg, n >> 12); asm_line("", "LA", b, cmt);
    snprintf(b, sizeof b, "%d,12", reg);            asm_line("", "SLL", b, "4K multiples");
    if (n & 0xFFF) { snprintf(b, sizeof b, "%d,%ld(,%d)", reg, n & 0xFFF, reg); asm_line("", "LA", b, "and the rest"); }
}

static void gen_display_digits(const Sym *sy, Node *sub)
{
    char b[96], lk[16];
    int d = sy->digits;
    if (IS_FLOAT(sy)) {
        /* As IKFCBL00 shows it: a sign or a blank, the point, 17 digits
         * (8 for COMP-1), E, the exponent's sign or a blank, two digits. */
        gen_fload_sym(sy, sub);
        asm_line("", "LA", "1,ZWK", "");
        snprintf(b, sizeof b, "0,%d", d); asm_line("", "LA", b, "the digits");
        asm_line("", "L", "15,VFDS", "");
        asm_line("", "BALR", "14,15", "floating point as DISPLAY shows it");
        return;
    }
    gen_load(sy, sub, "PWK1");
    if (d <= 15) {
        snprintf(b, sizeof b, "ZWK(%d),PWK1(16)", d);
        asm_line("", "UNPK", b, "DISPLAY: the digits, zoned");
    } else {
        snprintf(b, sizeof b, "ZWK+%d(15),PWK1+8(8)", d - 15);
        asm_line("", "UNPK", b, "DISPLAY: the low fifteen digits, zoned");
        asm_line("", "MVI", "PWK2+8,X'0F'", "a sign for the high digits");
        asm_line("", "MVO", "PWK2(9),PWK1(8)", "the high digits, a nibble right");
        snprintf(b, sizeof b, "ZWK(%d),PWK2(9)", d - 15);
        asm_line("", "UNPK", b, "and zoned in front");
    }
    snprintf(lk, sizeof lk, "L%04d", ++genlabel);
    snprintf(b, sizeof b, "ZWK+%d,X'10'", d - 1);
    asm_line("", "TM", b, "a D (or B) zone is negative");
    asm_line("", "BO", lk, "keep it overpunched");
    snprintf(b, sizeof b, "ZWK+%d,X'F0'", d - 1);
    asm_line("", "OI", b, "otherwise a plain digit");
    asm_line(lk, "DS", "0H", "");
}

static void gen_load_imm(const char *digits, const char *wk)
{
    char b[96], kr[48];
    snprintf(b, sizeof b, "%s(16),%s", wk, const_ref(digits, kr, sizeof kr));
    asm_line("", "ZAP", b, "literal");
}

static void gen_rescale(const char *wk, int from, int to)
{
    if (from == to) return;
    char b[96];
    int d = to - from;
    snprintf(b, sizeof b, "%s(16),%d,0", wk, d > 0 ? d : 64 + d);
    asm_line("", "SRP", b, d > 0 ? "align scale (left)" : "align scale (right)");
}

/* Store into an edited field.
 *
 * The pattern's digit selectors consume nibbles from the packed source, so the
 * selector count has to match the digits available. A packed field of n bytes
 * holds 2n-1 digits, so an even digit count leaves exactly one spare leading
 * nibble -- a zero that would eat a selector and shift the result right. One
 * extra selector is inserted for it, and the field takes the tail of the
 * result. IKFCBL00 always allowed two extra; computing it exactly is 0 or 1.
 */
/* Program-check reporting. A program that fails on bad packed data abends
 * S0C7 and says nothing about where -- true of ANS COBOL as well, which was
 * measured rather than assumed. A label per statement plus a table mapping
 * those labels to source lines lets a SPIE exit turn the interrupt address
 * into something a programmer can act on. */
#define MAXLINETAB 24576
static int *linetab;            /* one for each statement, so none is left out */
static int nlinetab, linetab_wide;  /* wide: a line number passes a halfword */
static int gen_lines = 1;      /* -s turns it off */


static int gen_edited_labels;

/* Set a file's FILE STATUS from R15 after a VSAM request.
 *
 * R15 says only that a request failed. Why it failed is in the RPL feedback
 * byte, and which feedback codes can occur depends on the request -- a GET can
 * reach end of data, a PUT cannot; a PUT can find a duplicate key, a GET
 * cannot. So each kind of request brings its own table of the codes it can
 * raise and the FILE STATUS each one means. Both halves of that mapping are
 * fixed, VSAM's by the access method and COBOL's by the standard; neither is
 * this compiler's to choose.
 *
 * Nothing is emitted when the program declared no FILE STATUS, which is legal
 * -- the AT END and INVALID KEY branches still work, the reason for taking one
 * just cannot be inspected afterwards.
 */
typedef struct { int fdbk; const char *status; const char *why; } VsFbk;

/* A request that cannot fail in any way worth telling apart: OPEN, CLOSE. */
static const VsFbk vs_simple[] = {{0, NULL, NULL}};

/* Sequential retrieval. Feedback 4 is end of data, which COBOL calls AT END. */
static const VsFbk vs_read[] = {
    { 4, "10", "end of data" },
    {0, NULL, NULL}
};

/* Storing a record. Feedback 8 is a key already present, 12 a key not greater
 * than the last one written, and 28 a cluster with no room left to extend
 * into. COBOL calls those 22, 21 and 24, and all three are INVALID KEY. */
static const VsFbk vs_write[] = {
    {  8, "22", "duplicate key" },
    { 12, "21", "key out of sequence" },
    { 28, "24", "cluster is full" },
    {0, NULL, NULL}
};

/* Rewriting or erasing the record a GET is holding. Feedback 8 is an attempt
 * to change the prime key, which COBOL folds into 21 along with the other
 * sequence violations; 16 is no such record; 28 is a cluster with no room to
 * put the longer record back. */
static const VsFbk vs_upd[] = {
    {  8, "21", "prime key changed" },
    { 96, "21", "prime key changed since the READ" },
    { 16, "23", "no such record" },
    { 28, "24", "cluster is full" },
    {0, NULL, NULL}
};

/* Retrieving one record by key. Feedback 16 is no record with that key, which
 * COBOL calls INVALID KEY rather than AT END -- a direct read has no end to
 * reach. */
static const VsFbk vs_read_dir[] = {
    { 16, "23", "no such record" },
    {0, NULL, NULL}
};

/* A file needs two RPLs when it is opened I-O and the program also inserts.
 * Retrieval, rewrite and erase all want OPTCD=UPD so the record is held;
 * an insert is by definition not an update and wants NUP. VSAMIOS flips the
 * option with MODCB around each insert and flips it back. A compiler knows
 * which verb it is generating, so it can assemble both control blocks and
 * pick -- no runtime call, and no window in which a failed MODCB leaves the
 * RPL set wrong. */
/* Positioning. Feedback 16 is no record with that key; 4 is no record at or
 * after it, which is the same answer to the same question when the key phrase
 * was NOT LESS THAN. COBOL calls both INVALID KEY, status 23. */
static const VsFbk vs_start[] = {
    {  4, "23", "nothing at or after the key" },
    { 16, "23", "no such record" },
    {0, NULL, NULL}
};

/* An indexed file opened OUTPUT for RANDOM or DYNAMIC access takes its records
 * in any order (VI-34, rule 13), but a cluster being loaded only in ascending
 * order. The load goes on while they ascend; the first that does not has the
 * cluster closed and opened again for direct inserts, and is written then. The
 * byte <label>G says how far that is: 1 opened OUTPUT, 2 a record is in, 0
 * anything else. Not with alternate keys: VSAM would then maintain alternate
 * indexes that BLDINDEX has not built yet. */
static int any_order_load(const File *f)
{
    return f->vsam && f->org == 1 && f->access != 0 && f->opened_output && f->has_write && !f->nalt;
}

static const char *rpl_name(const File *f, int inserting, char *buf, size_t n)
{
    snprintf(buf, n, "%s%c", f->label,
             (inserting && f->opened_io) ? 'N' : 'R');
    return buf;
}

/* With alternate keys the RPL a sequential request or an update goes through
 * is the key of reference's, chosen at run time: the cell <label>X holds its
 * address, and the request names RPL=(1) after loading it. */
static const char *rpl_ref(const File *f, char *buf, size_t n)
{
    if (f->nalt) { snprintf(buf, n, "(1)"); return buf; }
    return rpl_name(f, 0, buf, n);
}
static void rpl_load(const File *f, const char *rn)
{
    char b[64];
    if (strcmp(rn, "(1)")) return;
    snprintf(b, sizeof b, "1,%sX", f->label);
    asm_line("", "L", b, "the key of reference's RPL");
}
/* ENDREQ against an RPL that has never carried a request goes through a
 * placeholder VSAM has not set up yet, and ends in an operation exception
 * inside VSAM. So each RPL has a flag in the fullword before it: set after
 * every request, cleared by ENDREQ, tested before one. */
static void rpl_mark(const File *f, const char *rn)
{
    char b[64];
    if (!f->vsam) return;
    if (!strcmp(rn, "(1)")) {
        snprintf(b, sizeof b, "1,%sX", f->label); asm_line("", "L", b, "");
        asm_line("", "SH", "1,VSFOUR", "");
        asm_line("", "MVI", "0(1),X'01'", "the RPL has carried a request");
    } else {
        snprintf(b, sizeof b, "%sA,X'01'", rn);
        asm_line("", "MVI", b, "the RPL has carried a request");
    }
}
/* ENDREQ a statically named RPL, if it has carried a request. */
static void rpl_endreq(const char *rn, const char *why)
{
    char b[64], ls[16];
    snprintf(ls, sizeof ls, "L%04d", ++genlabel);
    snprintf(b, sizeof b, "%sA,X'00'", rn);
    asm_line("", "CLI", b, "ever used?");
    asm_line("", "BE", ls, "");
    snprintf(b, sizeof b, "RPL=%s", rn);
    asm_line("", "ENDREQ", b, why);
    snprintf(b, sizeof b, "%sA,X'00'", rn);
    asm_line("", "MVI", b, "");
    asm_line(ls, "DS", "0H", "");
}
/* ENDREQ the RPL whose address is in R2, if it has carried a request. */
static void rpl_endreq_reg(const char *why)
{
    char ls[16];
    snprintf(ls, sizeof ls, "L%04d", ++genlabel);
    asm_line("", "LR", "3,2", "");
    asm_line("", "SH", "3,VSFOUR", "its flag");
    asm_line("", "CLI", "0(3),X'00'", "ever used?");
    asm_line("", "BE", ls, "");
    asm_line("", "ENDREQ", "RPL=(2)", why);
    asm_line("", "MVI", "0(3),X'00'", "");
    asm_line(ls, "DS", "0H", "");
}

static void rpl_set_ref(const File *f, const char *rn)
{
    char b[64], ls[16];
    if (!f->nalt) return;
    /* The paths are open only for INPUT, where nothing is held, so the old
     * reference simply lapses. */
    (void)ls;
    snprintf(b, sizeof b, "1,%s", rn);  asm_line("", "LA", b, "");
    snprintf(b, sizeof b, "1,%sX", f->label); asm_line("", "ST", b, "the key of reference");
}

static void gen_vsam_status(const File *f, const char *rpl, const VsFbk *tab);

/* The USE procedure that applies to the statement being generated, or -1:
 * set per statement, and only when the statement carries no AT END or
 * INVALID KEY of its own -- a phrase takes the error, a USE takes what no
 * phrase does (V-30, VI-32). */
static int gen_use_decl = -1;
static int *gen_use_nret;
static void gen_call_range(int a, int b, int *nret);

static void gen_use_call(void)
{
    if (gen_use_decl < 0) return;
    asm_comment("  no phrase for this: the USE procedure");
    gen_call_range(decls[gen_use_decl].sect, section_end(decls[gen_use_decl].sect), gen_use_nret);
}

/* Set around a request that may succeed with a duplicate alternate key --
 * VI-3, status key 2, rule 2: a READ whose next record in the key of
 * reference has the same key value, or a WRITE or REWRITE that made a
 * duplicate. VSAM reports it as feedback 8 on a successful request. */
static int vs_dupcheck;

static void gen_file_status(const File *f, const char *code)
{
    if (f->status_sym < 0) return;
    char b[128], fd[64];
    const Sym *st = syms[f->status_sym];
    need_sym_base(st);
    field_ref(st, NULL, 2, 6, fd, sizeof fd);
    snprintf(b, sizeof b, "%s,=C'%s'", fd, code);
    asm_line("", "MVC", b, "FILE STATUS");
}

/* The QISAM load DCB says why a PUT failed in DCBEXCD2 (DCB+81): X'80' is
 * a sequence check, X'40' a duplicate -- status 21 and 22 on the VI-3
 * table; anything else is 30. The status item's base is established before
 * the first branch so every path finds it loaded. */
static void gen_isam_wr_status(const File *f)
{
    if (f->status_sym < 0) { gen_use_call(); return; }
    need_sym_base(syms[f->status_sym]);
    char b[128], l21[16], l22[16], lend[16];
    snprintf(l21,  sizeof l21,  "L%04d", ++genlabel);
    snprintf(l22,  sizeof l22,  "L%04d", ++genlabel);
    snprintf(lend, sizeof lend, "L%04d", ++genlabel);
    snprintf(b, sizeof b, "%s+81,X'80'", f->label);
    asm_line("", "TM", b, "DCBEXCD2: sequence check?");
    asm_line("", "BO", l21, "");
    snprintf(b, sizeof b, "%s+81,X'40'", f->label);
    asm_line("", "TM", b, "a duplicate?");
    asm_line("", "BO", l22, "");
    gen_file_status(f, "30");
    asm_line("", "B", lend, "");
    asm_line(l21, "DS", "0H", "");
    gen_file_status(f, "21");
    asm_line("", "B", lend, "");
    asm_line(l22, "DS", "0H", "");
    gen_file_status(f, "22");
    asm_line(lend, "DS", "0H", "");
    gen_use_call();
}

/* A failed BISAM READ: the DECB's first exception byte (DECB+24) has X'80'
 * for record not found -- status 23; anything else is 30. */
static void gen_isam_rd_status(const File *f, int fno)
{
    if (f->status_sym < 0) return;
    need_sym_base(syms[f->status_sym]);
    char b[128], l23[16], lend[16];
    snprintf(l23,  sizeof l23,  "L%04d", ++genlabel);
    snprintf(lend, sizeof lend, "L%04d", ++genlabel);
    snprintf(b, sizeof b, "DB%03d+24,X'80'", fno);
    asm_line("", "TM", b, "DECB exception: record not found?");
    asm_line("", "BO", l23, "");
    gen_file_status(f, "30");
    asm_line("", "B", lend, "");
    asm_line(l23, "DS", "0H", "");
    gen_file_status(f, "23");
    asm_line(lend, "DS", "0H", "");
}

static void gen_vsam_status(const File *f, const char *rpl, const VsFbk *tab)
{
    char b[128], fd[64];
    int has_st = f->status_sym >= 0;
    if (!has_st && gen_use_decl < 0) return;
    const Sym *st = has_st ? syms[f->status_sym] : NULL;
    int lok = ++gen_edited_labels, ldone = ++gen_edited_labels;
    char aok[16], adone[16];
    snprintf(aok,   sizeof aok,   "G%04d", lok);
    snprintf(adone, sizeof adone, "G%04d", ldone);

    /* Setting the status is a store through a base register, and every label
     * below is a branch target, so the base tracker has to be told to forget
     * what it believes is loaded at each one. That is the whole of the S0C4
     * slice 1 cost: a base loaded on one path only, then used on both. */
    #define VS_SET(code, why) do {                                          \
        if (has_st) {                                                       \
            need_sym_base(st);                                              \
            field_ref(st, NULL, 2, 6, fd, sizeof fd);                       \
            snprintf(b, sizeof b, "%s,=C'%s'", fd, (code));                 \
            asm_line("", "MVC", b, (why));                                  \
        }                                                                   \
    } while (0)

    asm_line("", "LTR", "15,15", "VSAM request succeeded?");
    asm_line("", "BZ", aok, "");

    int ncase = 0;
    while (tab[ncase].status) ncase++;
    if (ncase > 8) limit("too many VSAM feedback cases");
    if (ncase) {
        /* R15 alone does not say why, so ask the RPL. */
        rpl_load(f, rpl);
        snprintf(b, sizeof b, "RPL=%s,FIELDS=FDBK,AREA=VSFB,LENGTH=4", rpl);
        asm_line("", "SHOWCB", b, "why did it fail?");
    }
    char acase[8][16];
    for (int i = 0; i < ncase; i++) {
        snprintf(acase[i], sizeof acase[i], "G%04d", ++gen_edited_labels);
        snprintf(b, sizeof b, "VSFB+3,X'%02X'", tab[i].fdbk);
        asm_line("", "CLI", b, tab[i].why);
        asm_line("", "BE", acase[i], "");
    }
    char afail[16]; snprintf(afail, sizeof afail, "G%04d", ++gen_edited_labels);
    if (getenv("COBC370_VSDEBUG")) {
        if (!ncase) {
            if (rpl) { rpl_load(f, rpl); snprintf(b, sizeof b, "RPL=%s,FIELDS=FDBK,AREA=VSFB,LENGTH=4", rpl); asm_line("", "SHOWCB", b, "DEBUG feedback"); }
            else { snprintf(b, sizeof b, "ACB=%s,FIELDS=ERROR,AREA=VSFB,LENGTH=4", f->label); asm_line("", "SHOWCB", b, "DEBUG ACB error"); }
        }
        asm_line("", "UNPK", "DWK(3),VSFB+3(2)", "DEBUG: feedback as hex");
        asm_line("", "TR", "DWK(2),SPIEHEX-240", "");
        need_sym_base(st); field_ref(st, NULL, 2, 6, fd, sizeof fd);
        snprintf(b, sizeof b, "%s,DWK", fd); asm_line("", "MVC", b, "DEBUG");
    } else
    VS_SET("30", "permanent error");
    asm_line("", "B", afail, "");
    for (int i = 0; i < ncase; i++) {
        asm_line(acase[i], "DS", "0H", "");
        reset_bases();          /* arrived by branch: nothing is loaded */
        VS_SET(tab[i].status, tab[i].why);
        asm_line("", "B", afail, "");
    }
    asm_line(aok, "DS", "0H", "");
    reset_bases();
    VS_SET("00", "");
    if (vs_dupcheck && rpl) {
        char ldup[16]; snprintf(ldup, sizeof ldup, "G%04d", ++gen_edited_labels);
        rpl_load(f, rpl);
        snprintf(b, sizeof b, "RPL=%s,FIELDS=FDBK,AREA=VSFB,LENGTH=4", rpl);
        asm_line("", "SHOWCB", b, "a duplicate alternate key?");
        asm_line("", "CLI", "VSFB+3,X'08'", "");
        asm_line("", "BNE", ldup, "");
        VS_SET("02", "successful, duplicate alternate key");
        asm_line(ldup, "DS", "0H", "");
        reset_bases();
    }
    asm_line("", "B", adone, "");
    /* Failed, status set. The string that failed still holds whatever
     * position and exclusive control it had, and a failed insert into the
     * upgrade set leaves the sphere waiting for it to be released: ENDREQ
     * first, then the USE procedure, when one applies and the statement had
     * no phrase of its own to take this. */
    asm_line(afail, "DS", "0H", "");
    reset_bases();
    if (rpl && f->vsam) {
        if (!strcmp(rpl, "(1)")) {
            snprintf(b, sizeof b, "2,%sX", f->label); asm_line("", "L", b, "");
            rpl_endreq_reg("the failed request is over");
        } else rpl_endreq(rpl, "the failed request is over");
    }
    gen_use_call();
    asm_line(adone, "DS", "0H", "");
    reset_bases();
    #undef VS_SET
}

static void gen_store_edited(const Sym *sy, Node *sub, const char *wk)
{
    char b[160], f[64];
    /* One element: bytes is the whole table when the item itself OCCURS. */
    int width = sy->elem ? sy->elem : sy->bytes;
    int n = sy->digits / 2 + 1;
    int spare = (2 * n - 1) - sy->digits;          /* 0 or 1 from parity */
    if (sy->need_lead_start && spare == 0) { n++; spare = (2 * n - 1) - sy->digits; }
    int patlen = 1 + spare + width;
    if (patlen > PIC_MAXMASK) die("edited field too wide for the ED work area");

    unsigned char pat[PIC_MAXMASK];
    pat[0] = sy->mask[0];
    for (int i = 0; i < spare; i++) pat[1 + i] = 0x20;
    /* The last spare selector turns significance on when the field's own first
       digit position must always print. */
    if (sy->need_lead_start) pat[spare] = 0x21;
    memcpy(pat + 1 + spare, sy->mask + 1, (size_t)width);

    snprintf(b, sizeof b, "EDSRC(%d),%s(16)", n, wk);
    asm_line("", "ZAP", b, "source, sized to the selector count");
    /* The ZAP kept 2n-1 digits; the spare selector(s) must see zeros, not
     * the high-order digits of a value wider than the picture, or they
     * would turn significance on early -- 10005 into ZZZ9 printed 0005
     * where COBOL truncates to 5 (#30). */
    if (spare == 1) asm_line("", "NI", "EDSRC,X'0F'", "truncate to the picture: the spare digit is zero");
    else if (spare == 2) asm_line("", "MVI", "EDSRC,X'00'", "truncate to the picture: the spare digits are zero");
    snprintf(b, sizeof b, "EDWK(%d),%s", patlen, intern_mask(pat, patlen));
    asm_line("", "MVC", b, "load the ED pattern");

    char lz[16] = "", ld[16] = "";
    if (sy->no_nine) {
        /* No '9' anywhere: a zero value shows no digit, no floating symbol
         * and no point -- all fill (#30). Tested here, since a starter
         * before the point (ZZ.ZZ) would otherwise print .00, and EDMK's
         * fallback would print the symbol of ++++ or $$$$. */
        snprintf(lz, sizeof lz, "G%04d", ++gen_edited_labels);
        snprintf(ld, sizeof ld, "G%04d", ++gen_edited_labels);
        snprintf(b, sizeof b, "EDSRC(%d),%s+15(1)", n, intern_const("0"));
        asm_line("", "CP", b, "zero: nothing to show");
        asm_line("", "BE", lz, "");
    }

    if (sy->floating) {
        /* EDMK reports where the first significant digit landed, and the
           floating symbol goes one byte to its left. EDMK loads R1 only when
           it meets a nonzero digit with significance still off; a value whose
           first nonzero digit falls at or after the starter never does, so
           the fallback is one byte past the starter, where printing begins
           when EDMK stays silent (-1.98 in ---,---,--9.99). */
        int fallback = sy->first_sel + spare;
        for (int i = 0; i < patlen; i++)
            if (pat[i] == 0x21) { fallback = i + 1; break; }
        snprintf(b, sizeof b, "1,EDWK+%d", fallback);
        asm_line("", "LA", b, "where printing starts if EDMK stays silent");
        snprintf(b, sizeof b, "EDWK(%d),EDSRC", patlen);
        asm_line("", "EDMK", b, "");
        asm_line("", "BCTR", "1,0", "one left of the first significant digit");
        if (sy->flt_char == '$') {
            /* A floating currency symbol is not a sign: it goes in whatever
             * the value. Written as hex so that the CURRENCY SIGN character
             * never has to survive the assembler's quoting rules. */
            snprintf(b, sizeof b, "0(1),X'%02X'", host_ebcdic(currency_sym));
            asm_line("", "MVI", b, "the floating currency symbol");
        } else {
            int l1 = ++gen_edited_labels, l2 = ++gen_edited_labels;
            char la[16], lb[16];
            snprintf(la, sizeof la, "G%04d", l1);
            snprintf(lb, sizeof lb, "G%04d", l2);
            asm_line("", "BNM", la, "not negative?");
            asm_line("", "MVI", "0(1),C'-'", "");
            if (sy->flt_char == '+') {
                asm_line("", "B", lb, "");
                asm_line(la, "MVI", "0(1),C'+'", "");
                asm_line(lb, "DS", "0H", "");
            } else {
                asm_line(la, "DS", "0H", "");
            }
        }
    } else {
        snprintf(b, sizeof b, "EDWK(%d),EDSRC", patlen);
        asm_line("", "ED", b, "");
    }
    /* A fixed sign, after a floating symbol or not: '-' or space, '+' or
     * '-'. The space matters with '*' fill, where ED had left an asterisk
     * (#30: **9.99- printed **5.00* for a positive value). */
    if (sy->sign_pos >= 0) {
        int l1 = ++gen_edited_labels, l2 = ++gen_edited_labels;
        char la[16], lb[16], pos[24];
        snprintf(la, sizeof la, "G%04d", l1);
        snprintf(lb, sizeof lb, "G%04d", l2);
        snprintf(pos, sizeof pos, "EDWK+%d", sy->sign_pos + spare);
        asm_line("", "BNM", la, "not negative?");
        snprintf(b, sizeof b, "%s,C'-'", pos); asm_line("", "MVI", b, "");
        asm_line("", "B", lb, "");
        snprintf(b, sizeof b, "%s,C'%c'", pos, sy->sign_char == '+' ? '+' : ' ');
        asm_line(la, "MVI", b, "");
        asm_line(lb, "DS", "0H", "");
    }
    /* A fixed currency symbol, whatever the value (#30). */
    if (sy->cur_pos >= 0) {
        snprintf(b, sizeof b, "EDWK+%d,X'%02X'", sy->cur_pos + spare, host_ebcdic(currency_sym));
        asm_line("", "MVI", b, "the fixed currency symbol");
    }
    if (sy->no_nine) {
        asm_line("", "B", ld, "");
        asm_line(lz, "DS", "0H", "zero: all fill");
        if (sy->fillch == '*') {
            char stars[PIC_MAXMASK];
            memset(stars, '*', (size_t)width); stars[width] = 0;
            /* The decimal point is not fill: IKFCBL00 prints **.** for zero. */
            unsigned char point = host_ebcdic(decimal_is_comma ? ',' : '.');
            for (int i = 0; i < width; i++)
                if (sy->mask[1 + i] == point) stars[i] = decimal_is_comma ? ',' : '.';
            snprintf(b, sizeof b, "EDWK+%d(%d),%s", 1 + spare, width, intern_str(stars, width, width));
            asm_line("", "MVC", b, "asterisks throughout");
        } else {
            use_spcs = 1;
            snprintf(b, sizeof b, "EDWK+%d(%d),SPCS", 1 + spare, width);
            asm_line("", "MVC", b, "");
        }
        asm_line(ld, "DS", "0H", "");
    }

    field_ref_m(sy, sub, FR_SS_LEN, width, 6, f, sizeof f);
    snprintf(b, sizeof b, "%s,EDWK+%d", f, 1 + spare);
    asm_line("", "MVC", b, "the edited result");
}

static void gen_store(const Sym *sy, Node *sub, const char *wk)
{
    char op[32];
    snprintf(op, sizeof op, "%s(16)", wk);
    gen_store_op(sy, sub, op);
}

/* BLANK WHEN ZERO, II-14: after the store, a zero value becomes spaces. The
 * test is on the packed value being stored, which is still in op. */
static void gen_blank_when_zero(const Sym *sy, Node *sub, const char *op)
{
    char b[128], f[64], lz[16];
    snprintf(lz, sizeof lz, "L%04d", ++genlabel);
    snprintf(b, sizeof b, "%s,%s+15(1)", op, intern_const("0"));
    asm_line("", "CP", b, "BLANK WHEN ZERO: is it zero?");
    asm_line("", "BNE", lz, "");
    field_ref(sy, sub, sy->elem, 6, f, sizeof f);
    snprintf(b, sizeof b, "%s,%s", f, intern_str(" ", 1, sy->elem));
    asm_line("", "MVC", b, "then spaces");
    asm_line(lz, "DS", "0H", "");
}

/* The store can cross a data-base window, since its displacement names
 * the first byte. For a separate sign fixup, use that same start address. */
static void gen_unsigned_sign(const Sym *sy, Node *sub, const char *mask, const char *why)
{
    char b[96];
    int last = sy->elem - 1;
    int crosses_base = !sub && sy->offset % CHUNK + last >= CHUNK;
    if (crosses_base) {
        snprintf(b, sizeof b, "6,%s", sy->label);
        asm_line("", "LA", b, "start of the field crossing a base window");
    }
    if (sub || crosses_base) snprintf(b, sizeof b, "%d(6),%s", last, mask);
    else                     snprintf(b, sizeof b, "%s+%d,%s", sy->label, last, mask);
    asm_line("", "OI", b, why);
}

/* A packed item of an even number of digits has a spare half byte at the
 * front. A longer value stored there left a digit in it, one more than the
 * PICTURE has: 99999 moved to S9(2) COMP-3 is 99, not 999. The item has just
 * been addressed, through R6 if it is subscripted. */
static void gen_even_digits(const Sym *sy, Node *sub)
{
    char b[96];
    if (sy->digits % 2) return;
    snprintf(b, sizeof b, "%s,X'0F'", sub ? "0(6)" : sy->label);
    asm_line("", "NI", b, "an even number of digits");
}

/* Store from any packed operand -- the tail of a work area, sized to the
 * value, as the expression code leaves it. The editing, wide and SIGN-clause
 * stores read a whole 16-byte area, so they get one. */
static void gen_store_op(const Sym *sy, Node *sub, const char *op)
{
    char b[128], f[64];
    if (IS_FLOAT(sy)) die("internal: a floating-point receiver reached the packed store");
    if (sy->edited || (sy->usage == U_DISPLAY && (sy->digits > 16 || sy->sgn_lead || sy->sgn_sep))) {
        if (strcmp(op, "PWK1(16)")) {
            snprintf(b, sizeof b, "PWK1(16),%s", op);
            asm_line("", "ZAP", b, "");
        }
        if (sy->edited) gen_store_edited(sy, sub, "PWK1");
        else if (sy->digits > 16) gen_wide_store(sy, sub, "PWK1");
        else gen_sign_store(sy, sub, "PWK1");
        if (sy->bwz) gen_blank_when_zero(sy, sub, "PWK1(16)");
        return;
    }
    if (sy->bwz) {
        /* For a non-edited item the spaces ARE the stored value, so skip the
         * UNPK/ZAP/ST when the packed source is zero. Edited items overlay
         * the picture after the store; blanking those stays after it. */
        char lz[16], ls[16];
        snprintf(lz, sizeof lz, "L%04d", ++genlabel);
        snprintf(ls, sizeof ls, "L%04d", ++genlabel);
        snprintf(b, sizeof b, "%s,%s+15(1)", op, intern_const("0"));
        asm_line("", "CP", b, "BLANK WHEN ZERO: is it zero?");
        asm_line("", "BNE", ls, "");
        field_ref(sy, sub, sy->elem, 6, f, sizeof f);
        snprintf(b, sizeof b, "%s,%s", f, intern_str(" ", 1, sy->elem));
        asm_line("", "MVC", b, "then spaces");
        asm_line("", "B", lz, "");
        asm_line(ls, "DS", "0H", "");
        switch (sy->usage) {
        case U_DISPLAY:
            field_ref(sy, sub, sy->elem, 6, f, sizeof f);
            snprintf(b, sizeof b, "%s,%s", f, op);
            asm_line("", "UNPK", b, "packed -> zoned");
            if (!sy->is_signed) {
                gen_unsigned_sign(sy, sub, "X'F0'", "unsigned: force an F zone");
            }
            break;
        case U_COMP3:
            field_ref(sy, sub, sy->elem, 6, f, sizeof f);
            snprintf(b, sizeof b, "%s,%s", f, op);
            asm_line("", "ZAP", b, "");
            break;
        default:
            die("BLANK WHEN ZERO applies only to USAGE DISPLAY");
        }
        asm_line(lz, "DS", "0H", "");
        return;
    }
    switch (sy->usage) {
    case U_DISPLAY:
        field_ref(sy, sub, sy->elem, 6, f, sizeof f);
        snprintf(b, sizeof b, "%s,%s", f, op);
        asm_line("", "UNPK", b, "packed -> zoned");
        if (!sy->is_signed) {
            gen_unsigned_sign(sy, sub, "X'F0'", "unsigned: force an F zone");
        }
        break;
    case U_COMP3:
        field_ref(sy, sub, sy->elem, 6, f, sizeof f);
        snprintf(b, sizeof b, "%s,%s", f, op);
        asm_line("", "ZAP", b, "");
        gen_even_digits(sy, sub);
        if (!sy->is_signed) {
            /* ZAP leaves a C sign; an unsigned packed item carries F, which
               matters the moment the field is compared byte-wise -- an ISAM
               key, for instance. */
            gen_unsigned_sign(sy, sub, "X'0F'", "unsigned: force an F sign");
        }
        break;
    case U_COMP:
        if (store_arith) {
            /* NOTRUNC: the value as the halfword or fullword holds it. CVB
             * takes at most 31 bits, so a result that might be larger is
             * first reduced modulo 2**32 into the signed range, which is what
             * IBM's binary arithmetic leaves (2E9 + 2E9 is -294967296). STH
             * then keeps the low halfword, as IBM's does. */
            const char *lp = strrchr(op, '(');
            int olen = lp ? atoi(lp + 1) : 16;
            if (2 * olen - 1 <= 9) {
                snprintf(b, sizeof b, "DWK(8),%s", op);
                asm_line("", "ZAP", b, "");
            } else {
                char k32[48], kmax[48], kmin[48], l1[16], l2[16];
                use_ntwk = 1;
                const_ref("4294967296", k32, sizeof k32);
                const_ref("2147483647", kmax, sizeof kmax);
                const_ref("-2147483648", kmin, sizeof kmin);
                snprintf(l1, sizeof l1, "L%04d", ++genlabel);
                snprintf(l2, sizeof l2, "L%04d", ++genlabel);
                snprintf(b, sizeof b, "NTWK(16),%s", op); asm_line("", "ZAP", b, "NOTRUNC: modulo 2**32");
                snprintf(b, sizeof b, "NTWK(16),%s", k32); asm_line("", "DP", b, "");
                snprintf(b, sizeof b, "DWK(8),NTWK+%d(%d)", 16 - 6, 6); asm_line("", "ZAP", b, "the remainder");
                snprintf(b, sizeof b, "DWK(8),%s", kmax); asm_line("", "CP", b, "");
                asm_line("", "BNH", l1, "");
                snprintf(b, sizeof b, "DWK(8),%s", k32); asm_line("", "SP", b, "into the signed range");
                asm_line(l1, "DS", "0H", "");
                snprintf(b, sizeof b, "DWK(8),%s", kmin); asm_line("", "CP", b, "");
                asm_line("", "BNL", l2, "");
                snprintf(b, sizeof b, "DWK(8),%s", k32); asm_line("", "AP", b, "");
                asm_line(l2, "DS", "0H", "");
                reset_bases();
            }
            asm_line("", "CVB", "2,DWK", "packed -> binary");
            gen_comp_store_r(sy, sub, 2);
            break;
        }
        snprintf(b, sizeof b, "DWK(8),%s", op);
        asm_line("", "ZAP", b, "");
        if (sy->digits < 15) {
            /* Truncate to the item's digits, on the left, as COBOL says: a
             * shift up that drops the high-order digits (decimal overflow is
             * masked) and back down. Without it a 10-digit value into a
             * 9-digit COMP item reached CVB as 10 digits and took a
             * fixed-point-divide exception (#28). */
            snprintf(b, sizeof b, "DWK(8),%d,0", 15 - sy->digits);
            asm_line("", "SRP", b, "drop the digits past the picture");
            snprintf(b, sizeof b, "DWK(8),%d,0", 64 - (15 - sy->digits));
            asm_line("", "SRP", b, "");
        }
        asm_line("", "CVB", "2,DWK", "packed -> binary");
        gen_comp_store_r(sy, sub, 2);
        break;
    }
}

/* Packed constants, interned so a value used twice is emitted once. Every
 * reference names a tail of a notional 16-byte field -- K+15(1) for a small
 * value, K+off(len) in general -- so a constant is emitted only as long as
 * its longest reference, with its label EQU'd back to where the 16 bytes
 * would have started. They were PL16 each, 256 of them; a program with more
 * values than that ran out, and the 4K they took was a third of what the
 * constants region has. */
#define MAXKCONST 2048
static struct { char label[16]; char digits[34]; int len; } consts[MAXKCONST];
static int nconst;

static const char *intern_const_len(const char *digits, int len)
{
    for (int i = 0; i < nconst; i++)
        if (!strcmp(consts[i].digits, digits)) {
            if (len > consts[i].len) consts[i].len = len;
            return consts[i].label;
        }
    if (nconst >= MAXKCONST) limit("too many numeric constants");
    snprintf(consts[nconst].label, sizeof consts[nconst].label, "K%04d", nconst + 1);
    snprintf(consts[nconst].digits, sizeof consts[nconst].digits, "%s", digits);
    consts[nconst].len = len;
    return consts[nconst++].label;
}

static const char *intern_const(const char *digits) { return intern_const_len(digits, 1); }

/* A reference to the constant: the shortest packed field that holds it. */
static const char *const_ref(const char *digits, char *out, size_t on)
{
    const char *p = digits;
    if (*p == '-' || *p == '+') p++;
    while (p[1] && *p == '0') p++;
    int len = (int)strlen(p) / 2 + 1;
    if (len > 16) len = 16;
    snprintf(out, on, "%s+%d(%d)", intern_const_len(digits, len), 16 - len, len);
    return out;
}

/* Nonnumeric constants, padded to the length the comparison or move needs. */
#define MAXSCONST 257
#define MAXSCONSTS 2048
static struct { char label[16]; const char *text; int len; } sconsts[MAXSCONSTS];
static int nsconst;

/* Right-justify a digit string in WIDTH, zero filled. COBOL truncates on the
 * left, so an over-long value keeps its low-order digits. */
static void zero_pad(const char *v, int width, char *out, size_t n)
{
    int len = (int)strlen(v);
    if ((size_t)width + 1 > n) die("internal: VALUE too wide to pad");
    if (len >= width) { snprintf(out, n, "%s", v + (len - width)); return; }
    memset(out, '0', (size_t)(width - len));
    memcpy(out + (width - len), v, (size_t)len + 1);
}

static const char *intern_str(const char *text, int len, int pad)
{
    char buf[MAXSCONST];
    int n = len > pad ? len : pad;
    if (n >= MAXSCONST) die("literal too long");
    for (int i = 0; i < n; i++) buf[i] = i < len ? text[i] : ' ';
    buf[n] = 0;
    for (int i = 0; i < nsconst; i++)
        if (sconsts[i].len == n && !memcmp(sconsts[i].text, buf, (size_t)n))
            return sconsts[i].label;
    if (nsconst >= MAXSCONSTS) limit("too many nonnumeric constants");
    snprintf(sconsts[nsconst].label, sizeof sconsts[nsconst].label, "S%04d", nsconst + 1);
    sconsts[nsconst].text = pool_str(buf, n);
    sconsts[nsconst].len = n;
    return sconsts[nsconst++].label;
}

/* The tail of a 16-byte work area: its last len bytes, as an SS operand. A
 * packed value is right-aligned, so the tail that holds its digits is the
 * whole value, and every instruction that touches it costs by that length. */
static int use_work;
static void tail_op(const char *area, int len, char *out, size_t on)
{
    use_work = 1;
    if (len >= 16) snprintf(out, on, "%s(16)", area);
    else snprintf(out, on, "%s+%d(%d)", area, 16 - len, len);
}

static void gen_rescale_t(const char *wk, int len, int from, int to, int round)
{
    if (from == to) return;
    char b[96], t[32];
    int d = to - from;
    tail_op(wk, len, t, sizeof t);
    snprintf(b, sizeof b, "%s,%d,%d", t, d > 0 ? d : 64 + d,
             (d < 0 && round) ? 5 : 0);
    asm_line("", "SRP", b,
             d > 0 ? "align scale (left)"
                   : (round ? "align scale (right, ROUNDED)" : "align scale (right)"));
}

/* Evaluate n into WK<d>; returns the scale of the value left there.
 *
 * Intermediate-result rules. Addition and subtraction carry the wider scale;
 * multiplication carries the sum of the scales, exactly. Division is the one
 * the standard leaves to the implementation, and the one where GnuCOBOL's
 * unbounded intermediates can disagree with fixed-point: we carry the
 * destination's scale plus four guard digits, capped at twelve.
 */
#define DIVGUARD 4
#define DIVSCALEMAX 12

/* Constants a statement wants placed in the data area: parameter blocks for
 * STRING and UNSTRING. Collected while the code is generated and emitted with
 * the work areas, where the permanent base covers them. */
static struct { const char *lab, *op, *opd, *cmt; } pend_dc[MAXSOP * 4];
static int npend_dc;
static int use_str, use_uns, use_inspect, max_insops, use_wto, use_wtor, use_adt, use_mvl, use_devtype, use_dcal, use_nop;
static void pend(const char *lab, const char *op, const char *opd, const char *cmt)
{
    if (npend_dc >= MAXSOP * 4) limit("too many STRING/UNSTRING blocks");
    pend_dc[npend_dc].lab = pool_str(lab, (int)strlen(lab));
    pend_dc[npend_dc].op  = pool_str(op,  (int)strlen(op));
    pend_dc[npend_dc].opd = pool_str(opd, (int)strlen(opd));
    pend_dc[npend_dc].cmt = pool_str(cmt, (int)strlen(cmt));
    npend_dc++;
}

/* The address of an operand into a parameter block slot -- at run time for an
 * identifier, whose subscript or base locator only exists then. */
static int var_len(const Sym *y);
static int chars_cat(const Sym *y);
static void gen_var_len(const Sym *y, int reg);
/* An item whose length depends on a count: its length now, to a halfword. */
static void gen_len_cell(const Sym *y, Node *sub, const char *cell)
{
    char b[64];
    if (!var_len(y) || sub) return;
    gen_var_len(y, 2);
    snprintf(b, sizeof b, "2,%s", cell);
    asm_line("", "STH", b, "its length now");
}
static void sop_addr(const SOp *o, int use_delim, const char *slot)
{
    char b[128], f[64];
    int sy = use_delim ? o->dsym : o->sym;
    Node *sb = use_delim ? o->dsub : o->sub;
    if (sy < 0) return;                      /* a constant: assembled in */
    const Sym *y = syms[sy];
    int n = sb ? y->elem : y->bytes;
    field_ref_m(y, sb, FR_RX, n, 6, f, sizeof f);
    snprintf(b, sizeof b, "1,%s", f);
    asm_line("", "LA", b, y->name);
    snprintf(b, sizeof b, "1,%s", slot);
    asm_line("", "ST", b, "");
    /* Its length is after its address, but a STRING delimiter's before it. */
    snprintf(b, sizeof b, "%s%s", slot, use_delim ? "-2" : "+4");
    gen_len_cell(y, sb, b);
}
static int sop_len(const SOp *o, int use_delim)
{
    int sy = use_delim ? o->dsym : o->sym;
    if (sy < 0) return use_delim ? o->dlen : o->len;
    Node *sb = use_delim ? o->dsub : o->sub;
    return sb ? syms[sy]->elem : syms[sy]->bytes;
}
/* An integer item to a fullword cell, and back. */
static void cell_in(int sy, Node *sb, const char *cell)
{
    char b[64];
    need_sym_base(syms[sy]);
    gen_load(syms[sy], sb, "PWK1");
    asm_line("", "ZAP", "DWK(8),PWK1(16)", "");
    asm_line("", "CVB", "2,DWK", "");
    snprintf(b, sizeof b, "2,%s", cell); asm_line("", "ST", b, syms[sy]->name);
}
static void cell_out(int sy, Node *sb, const char *cell)
{
    char b[64];
    snprintf(b, sizeof b, "2,%s", cell); asm_line("", "L", b, "");
    asm_line("", "CVD", "2,DWK", "");
    asm_line("", "ZAP", "PWK1(16),DWK(8)", "");
    need_sym_base(syms[sy]);
    gen_store(syms[sy], sb, "PWK1");
}

/* While a statement under ON SIZE ERROR is being generated: where a detected
 * error branches to, past the store. Empty otherwise. */
static char gen_size_skip[16];
static int  use_szflg;

/* ---- expressions ----
 *
 * Every value in an expression lives in the tail of one of the work areas
 * WK0..WK5, sized to the digits it can have. The sizes come from expr_shape,
 * which walks the tree with the rules the generator uses: an item has its
 * picture's digits (a binary item, what its word can hold); a sum or
 * difference one digit more than its wider operand, at the wider scale; a
 * product the digits of both; a quotient the digits of the dividend once it
 * is shifted for the quotient's scale. Those are bounds, not values, and
 * they are all the correctness needs: an operation on a tail long enough
 * for its result is exact whatever sits above the tail.
 *
 * A caller that will shift the result left asks for a longer tail, `want`,
 * so the growth never needs a copy. A COMP-3 item, or a literal, on the
 * right of an operator is taken straight from the data when the instruction
 * can address it there: AP, SP, MP and DP all take a second operand in
 * storage, so the load, and the work area it went into, are gone.
 *
 * This replaced fixed 16-byte areas everywhere -- a seven-digit product
 * spent an MP of 16 by 8, and every ZAP, AP and SRP ran the full width. */

static int pk_bytes(int digits)
{
    int b = digits / 2 + 1;
    return b > 16 ? 16 : b;
}

static int lit_digits(const char *lit)
{
    const char *p = lit;
    if (*p == '-' || *p == '+') p++;
    while (p[1] && *p == '0') p++;
    return (int)strlen(p);
}

/* A numeric literal as a packed operand at the given scale: the tail of its
 * interned constant, exactly the bytes its digits need. 0 if the literal has
 * more decimal places than the scale, or needs more than maxlen bytes. */
static int lit_operand(const char *digits, int litscale, int scale, int maxlen,
                       char *out, size_t on, int *len)
{
    if (litscale > scale) return 0;
    char d[48]; int n = 0, neg = 0;
    const char *p = digits;
    if (*p == '-') { neg = 1; p++; } else if (*p == '+') p++;
    while (p[1] && *p == '0') p++;
    if (neg) d[n++] = '-';
    while (*p) { if (n >= (int)sizeof d - 2) return 0; d[n++] = *p++; }
    for (int k = 0; k < scale - litscale; k++) { if (n >= (int)sizeof d - 2) return 0; d[n++] = '0'; }
    d[n] = 0;
    int l = pk_bytes(lit_digits(d));
    if (l > maxlen) return 0;
    snprintf(out, on, "%s+%d(%d)", intern_const_len(d, l), 16 - l, l);
    if (len) *len = l;
    return 1;
}

/* Items the loaders and stores handle as a whole 16-byte area. */
static int leaf_full16(const Sym *y)
{
    return y->usage == U_DISPLAY && (y->digits > 16 || y->sgn_lead || y->sgn_sep);
}

static void expr_shape(Node *n, int tgtscale, int *scale, int *prec)
{
    int sl, pl, sr, pr;
    switch (n->kind) {
    case N_SYM: {
        const Sym *y = syms[n->sym];
        *scale = y->scale;
        *prec = y->usage == U_COMP ? (y->elem == 2 ? 5 : 10) : y->digits;
        break;
    }
    case N_LIT:
        *scale = n->litscale; *prec = lit_digits(n->lit);
        break;
    case N_NEG:
        expr_shape(n->l, tgtscale, scale, prec);
        break;
    case N_ADD: case N_SUB:
        expr_shape(n->l, tgtscale, &sl, &pl);
        expr_shape(n->r, tgtscale, &sr, &pr);
        *scale = sl > sr ? sl : sr;
        pl += *scale - sl; pr += *scale - sr;
        *prec = (pl > pr ? pl : pr) + 1;
        break;
    case N_MUL:
        expr_shape(n->l, tgtscale, &sl, &pl);
        expr_shape(n->r, tgtscale, &sr, &pr);
        *scale = sl + sr; *prec = pl + pr;
        break;
    case N_DIV: {
        expr_shape(n->l, tgtscale, &sl, &pl);
        expr_shape(n->r, tgtscale, &sr, &pr);
        int sq = tgtscale + DIVGUARD;
        if (sq > DIVSCALEMAX) sq = DIVSCALEMAX;
        int sh = sq + sr - sl;
        *scale = sq; *prec = pl + (sh > 0 ? sh : 0);
        break;
    }
    case N_TRUNC: {
        /* The quotient as stored in its own item: shaped at that item's
         * scale, not the remainder's (#29). */
        expr_shape(n->l, n->litscale, &sl, &pl);
        int sh = n->litscale - sl;
        *scale = n->litscale; *prec = pl + sh;
        if (*prec < 1) *prec = 1;
        break;
    }
    case N_POW:
        expr_shape(n->l, tgtscale, &sl, &pl);
        *scale = n->r->kind == N_LIT ? sl * atoi(n->r->lit) : 0;
        *prec = 31;
        break;
    default:
        *scale = 0; *prec = 31;
        break;
    }
    if (*prec > 31) *prec = 31;
}

/* An item into the tail of a work area, len bytes of it. */
static void gen_load_t(const Sym *sy, Node *sub, const char *wk, int len)
{
    char b[128], f[64], t[32];
    if (leaf_full16(sy)) { gen_load(sy, sub, wk); return; }
    tail_op(wk, len, t, sizeof t);
    switch (sy->usage) {
    case U_DISPLAY:
        field_ref(sy, sub, sy->elem, 7, f, sizeof f);
        snprintf(b, sizeof b, "%s,%s", t, f);
        asm_line("", "PACK", b, "zoned -> packed");
        break;
    case U_COMP3:
        field_ref(sy, sub, sy->elem, 7, f, sizeof f);
        snprintf(b, sizeof b, "%s,%s", t, f);
        asm_line("", "ZAP", b, "");
        break;
    case U_COMP:
        gen_comp_load_r(sy, sub, 2, "");
        asm_line("", "CVD", "2,DWK", "binary -> packed");
        snprintf(b, sizeof b, "%s,DWK(8)", t);
        asm_line("", "ZAP", b, "");
        break;
    }
}

/* An operand the instruction can take straight from the program's data: a
 * COMP-3 item, or a literal, at the scale asked for (any scale when anyscale
 * is set -- a multiplier or divisor brings its own). */
/* Would direct_operand take this COMP-3 item, and how long is it? Decided
 * without emitting anything: its address goes into R7, and the left operand
 * may use R7 for its own subscripts, so the address is emitted only once
 * the left operand's code is out (#26). */
static int direct_sym_len(const Node *r, int maxlen)
{
    if (r->kind != N_SYM) return 0;
    const Sym *y = syms[r->sym];
    if (y->usage != U_COMP3 || y->is_group || y->elem > maxlen) return 0;
    return y->elem;
}

static int direct_operand(Node *r, int scale, int anyscale, int maxlen,
                          char *out, size_t on, int *len)
{
    if (r->kind == N_SYM) {
        const Sym *y = syms[r->sym];
        if (y->usage != U_COMP3 || y->is_group || y->elem > maxlen) return 0;
        if (!anyscale && y->scale != scale) return 0;
        need_sym_base(y);
        field_ref(y, r->sub, y->elem, 7, out, on);
        *len = y->elem;
        return 1;
    }
    if (r->kind == N_LIT)
        return lit_operand(r->lit, r->litscale, anyscale ? r->litscale : scale,
                           maxlen, out, on, len);
    return 0;
}

/* Generate the expression into the tail of WKd, at least want bytes long.
 * Returns the tail's length. */
static int use_work;   /* an expression was evaluated: the WKn work areas are needed */
static int gen_expr(Node *n, int d, int tgtscale, int want)
{
    char b[128], wk[8], wk2[8], t[32], t2[32], op[64];
    use_work = 1;
    if (d >= 5) limit("expression nests too deeply for the work-area stack");
    snprintf(wk,  sizeof wk,  "WK%d", d);
    snprintf(wk2, sizeof wk2, "WK%d", d + 1);
    int scale, prec, oplen = 0;
    expr_shape(n, tgtscale, &scale, &prec);
    int L = pk_bytes(prec);
    if (L < want) L = want;

    switch (n->kind) {
    case N_SYM:
        if (leaf_full16(syms[n->sym])) L = 16;
        gen_load_t(syms[n->sym], n->sub, wk, L);
        return L;

    case N_LIT:
        lit_operand(n->lit, n->litscale, n->litscale, 16, op, sizeof op, &oplen);
        tail_op(wk, L, t, sizeof t);
        snprintf(b, sizeof b, "%s,%s", t, op);
        asm_line("", "ZAP", b, "literal");
        return L;

    case N_NEG: {
        int Lc = gen_expr(n->l, d + 1, tgtscale, 1);
        tail_op(wk, L, t, sizeof t);
        tail_op(wk2, Lc, t2, sizeof t2);
        snprintf(b, sizeof b, "%s,%s+15(1)", t, intern_const("0"));
        asm_line("", "ZAP", b, "unary minus");
        snprintf(b, sizeof b, "%s,%s", t, t2);
        asm_line("", "SP", b, "");
        return L;
    }

    case N_ADD: case N_SUB: {
        int sl, pl, sr, pr;
        expr_shape(n->l, tgtscale, &sl, &pl);
        expr_shape(n->r, tgtscale, &sr, &pr);
        int ws = sl > sr ? sl : sr;
        gen_expr(n->l, d, tgtscale, L);
        gen_rescale_t(wk, L, sl, ws, 0);
        if (!direct_operand(n->r, ws, 0, 16, op, sizeof op, &oplen)) {
            int Lr = gen_expr(n->r, d + 1, tgtscale, pk_bytes(pr + ws - sr));
            gen_rescale_t(wk2, Lr, sr, ws, 0);
            tail_op(wk2, Lr, op, sizeof op);
        }
        tail_op(wk, L, t, sizeof t);
        snprintf(b, sizeof b, "%s,%s", t, op);
        asm_line("", n->kind == N_ADD ? "AP" : "SP", b, "");
        return L;
    }

    case N_MUL: {
        int sl, pl, sr, pr;
        expr_shape(n->l, tgtscale, &sl, &pl);
        expr_shape(n->r, tgtscale, &sr, &pr);
        /* MP: the multiplier at most 8 bytes, the multiplicand with at least
         * that many high-order zero bytes -- so the area is the multiplicand's
         * bytes plus the multiplier's. */
        /* A literal operand emits nothing here; a COMP-3 item is only sized
         * here and addressed after the left operand's code (#26). */
        int dsym = direct_sym_len(n->r, 8);
        int direct = dsym ? 1 : direct_operand(n->r, sr, 1, 8, op, sizeof op, &oplen);
        if (dsym) oplen = dsym;
        int L2 = direct ? oplen : pk_bytes(pr);
        /* MP's second operand is at most 8 bytes. A 16-18 digit right
         * operand used to be truncated to its low 15 digits. Put the
         * wider one on the left when the other fits, otherwise refuse. */
        int swap = 0;
        if (L2 > 8) {
            int Ll = pk_bytes(pl);
            if (Ll <= 8) swap = 1;
            else die("a multiplier of more than 15 digits is not implemented");
        }
        if (swap) {
            int L1 = pk_bytes(pr) + pk_bytes(pl);
            if (L1 > 16) L1 = 16;
            if (L < L1) L = L1;
            gen_expr(n->r, d, tgtscale, L);
            if (!direct_operand(n->l, sl, 1, 8, op, sizeof op, &oplen)) {
                gen_expr(n->l, d + 1, tgtscale, 1);
                tail_op(wk2, pk_bytes(pl) > 8 ? 8 : pk_bytes(pl), op, sizeof op);
            }
            tail_op(wk, L, t, sizeof t);
            snprintf(b, sizeof b, "%s,%s", t, op);
            asm_line("", "MP", b, "scale becomes the sum of the scales");
            return L;
        }
        if (L2 > 8) L2 = 8;
        int L1 = pk_bytes(pl) + L2;
        if (L1 > 16) L1 = 16;
        if (L < L1) L = L1;
        gen_expr(n->l, d, tgtscale, L);
        if (dsym) direct_operand(n->r, sr, 1, 8, op, sizeof op, &oplen);
        else if (!direct) {
            gen_expr(n->r, d + 1, tgtscale, 1);
            tail_op(wk2, L2, op, sizeof op);
        }
        tail_op(wk, L, t, sizeof t);
        snprintf(b, sizeof b, "%s,%s", t, op);
        asm_line("", "MP", b, "scale becomes the sum of the scales");
        return L;
    }

    case N_DIV: {
        int sl, pl, sr, pr;
        expr_shape(n->l, tgtscale, &sl, &pl);
        expr_shape(n->r, tgtscale, &sr, &pr);
        int sq = tgtscale + DIVGUARD;
        if (sq > DIVSCALEMAX) sq = DIVSCALEMAX;
        /* DP: the divisor at most 8 bytes; the quotient takes the bytes the
         * divisor leaves, so the area is the shifted dividend's bytes plus
         * the divisor's. */
        int dsym = direct_sym_len(n->r, 8);
        int direct = dsym ? 1 : direct_operand(n->r, sr, 1, 8, op, sizeof op, &oplen);
        if (dsym) oplen = dsym;
        int L2 = direct ? oplen : pk_bytes(pr);
        if (L2 > 8)
            die("a divisor of more than 15 digits is not implemented");
        int L1 = pk_bytes(prec) + L2;
        if (L1 > 16) L1 = 16;
        gen_expr(n->l, d, tgtscale, L1);
        if (dsym) direct_operand(n->r, sr, 1, 8, op, sizeof op, &oplen);
        else if (!direct) {
            gen_expr(n->r, d + 1, tgtscale, 1);
            tail_op(wk2, L2, op, sizeof op);
        }
        if (gen_size_skip[0]) {
            /* Under ON SIZE ERROR a zero divisor is a size error rather than a
             * decimal-divide exception: flag it and leave the receiver alone.
             * Without the phrase the DP takes its S0CB, as the standard
             * leaves it undefined and IKFCBL00 does the same. */
            char lg[16]; snprintf(lg, sizeof lg, "L%04d", ++genlabel);
            snprintf(b, sizeof b, "%s,%s+15(1)", op, intern_const("0"));
            asm_line("", "CP", b, "dividing by zero?");
            asm_line("", "BNE", lg, "");
            asm_line("", "MVI", "SZFLG,X'01'", "size error");
            asm_line("", "B", gen_size_skip, "");
            asm_line(lg, "DS", "0H", "");
        }
        /* Quotient at scale sq needs the dividend pre-shifted by sq+sr-sl. */
        gen_rescale_t(wk, L1, sl, sq + sr, 0);
        tail_op(wk, L1, t, sizeof t);
        snprintf(b, sizeof b, "%s,%s", t, op);
        asm_line("", "DP", b, "quotient, then the remainder");
        int Lq = L1 - L2;
        snprintf(b, sizeof b, "QTMP(%d),%s+%d(%d)", Lq, wk, 16 - L1, Lq);
        asm_line("", "ZAP", b, "the quotient on its own");
        if (L < Lq) L = Lq;
        tail_op(wk, L, t, sizeof t);
        snprintf(b, sizeof b, "%s,QTMP(%d)", t, Lq);
        asm_line("", "ZAP", b, "drop the remainder");
        return L;
    }

    case N_TRUNC: {
        int sl, pl;
        expr_shape(n->l, n->litscale, &sl, &pl);
        if (n->litscale > sl) gen_expr(n->l, d, n->litscale, L);
        else L = gen_expr(n->l, d, n->litscale, want);
        gen_rescale_t(wk, L, sl, n->litscale, 0);
        return L;
    }

    case N_POW: {
        /* Exponentiation in packed decimal is repeated multiplication, and
         * the result's scale is the base's times the exponent -- which has to
         * be known here. So a literal exponent is unrolled, for any base, and
         * an identifier exponent runs a loop, for an integer base only. A
         * negative or fractional exponent has no exact packed-decimal answer
         * and is refused. Whole 16-byte areas throughout. */
        Node *r = n->r;
        if (r->kind == N_LIT) {
            if (r->litscale != 0) die("a fractional exponent is not implemented -- it has no exact decimal value");
            int e = atoi(r->lit);
            if (e < 0) die("a negative exponent is not implemented -- it has no exact decimal value");
            int sl, pl;
            expr_shape(n->l, tgtscale, &sl, &pl);
            gen_expr(n->l, d, tgtscale, 16);
            if (sl * e > 30) die("the result of ** would carry more than thirty decimal places");
            if (e == 0) {
                { char kr[32]; snprintf(b, sizeof b, "%s(16),%s", wk, const_ref("1", kr, sizeof kr)); }
                asm_line("", "ZAP", b, "anything to the zero is one");
                return 16;
            }
            if (e > 1) {
                /* The multiplier only as long as the base needs: MP wants as
                 * many leading zero bytes in the product as the multiplier
                 * is long, so an 8-byte multiplier capped the running
                 * product at 15 digits and 1.05 ** 9 took a data exception
                 * on the ninth multiply (#27). With the base's own length
                 * the product may fill the rest of the 16 bytes. */
                int lb = pk_bytes(pl); if (lb > 8) lb = 8;
                snprintf(b, sizeof b, "MULT8(8),%s(16)", wk);
                asm_line("", "ZAP", b, "the base");
                for (int k = 1; k < e; k++) {
                    snprintf(b, sizeof b, "%s(16),MULT8+%d(%d)", wk, 8 - lb, lb);
                    asm_line("", "MP", b, k == 1 ? "** unrolled" : "");
                }
            }
            return 16;
        }
        if (r->kind == N_NEG) die("a negative exponent is not implemented -- it has no exact decimal value");
        if (r->kind != N_SYM || syms[r->sym]->scale != 0 || syms[r->sym]->is_alpha || syms[r->sym]->is_group)
            die("the exponent of ** must be an integer literal or an integer identifier");
        if (d + 2 >= 5) limit("expression nests too deeply for the work-area stack");
        int sl, pl;
        expr_shape(n->l, tgtscale, &sl, &pl);
        if (sl != 0) die("** with an identifier exponent needs an integer base; the result's scale would not be known");
        gen_expr(n->l, d + 1, tgtscale, 16);
        char wk3[8]; snprintf(wk3, sizeof wk3, "WK%d", d + 2);
        gen_expr(r, d + 2, 0, 16);
        snprintf(b, sizeof b, "DWK(8),%s(16)", wk3);
        asm_line("", "ZAP", b, "");
        asm_line("", "CVB", "3,DWK", "the exponent");
        { char kr[32]; snprintf(b, sizeof b, "%s(16),%s", wk, const_ref("1", kr, sizeof kr)); }
        asm_line("", "ZAP", b, "start from one");
        char lp[16], le[16];
        snprintf(lp, sizeof lp, "L%04d", ++genlabel);
        snprintf(le, sizeof le, "L%04d", ++genlabel);
        asm_line("", "LTR", "3,3", "");
        asm_line("", "BNP", le, "exponent of zero: one");
        int lb = pk_bytes(pl); if (lb > 8) lb = 8;
        snprintf(b, sizeof b, "MULT8(8),%s(16)", wk2);
        asm_line(lp, "ZAP", b, "the base");
        snprintf(b, sizeof b, "%s(16),MULT8+%d(%d)", wk, 8 - lb, lb);
        asm_line("", "MP", b, "the multiplier as long as the base (#27)");
        snprintf(b, sizeof b, "3,%s", lp);
        asm_line("", "BCT", b, "once per exponent");
        asm_line(le, "DS", "0H", "");
        return 16;
    }
    }
    die("internal: bad expression node");
    return 0;
}

/* ---- hexadecimal floating point (#40) --------------------------------------
 * COMP-1 and COMP-2 are IBM's, not the standard's. An expression with a
 * floating-point operand, or a floating-point receiver, is evaluated in
 * floating point throughout -- the rule IBM's later compilers state, and the
 * one that makes a calculator's 15 / 10 come out 1.5; IKFCBL00 does the
 * fixed-point part in fixed point at the receiver's zero decimals and gets 1.
 * FPR0 carries the result; intermediate values wait in FSTK, one doubleword
 * per nesting level. Conversion between packed and floating, the power, and
 * DISPLAY's text are runtime routines: COBPKF, COBFPK, COBFPW, COBFDS. */
static int expr_has_float(const Node *n)
{
    if (!n) return 0;
    if (n->kind == N_SYM) return IS_FLOAT(syms[n->sym]);
    return expr_has_float(n->l) || expr_has_float(n->r);
}

/* A literal's scaled digits as the assembler's D-constant text: 15 at scale 1
 * is 1.5, -225 at scale 2 is -2.25, 5 at scale 1 is 0.5. */
static void float_lit_text(const char *lit, int scale, char *out, size_t on)
{
    const char *d = lit; int neg = 0;
    if (*d == '-') { neg = 1; d++; } else if (*d == '+') d++;
    int nd = (int)strlen(d);
    char buf[64]; int o = 0;
    if (neg) buf[o++] = '-';
    if (scale <= 0) { memcpy(buf + o, d, (size_t)nd); o += nd; }
    else if (scale >= nd) {
        buf[o++] = '0'; buf[o++] = '.';
        for (int k = 0; k < scale - nd; k++) buf[o++] = '0';
        memcpy(buf + o, d, (size_t)nd); o += nd;
    } else {
        memcpy(buf + o, d, (size_t)(nd - scale)); o += nd - scale;
        buf[o++] = '.';
        memcpy(buf + o, d + nd - scale, (size_t)scale); o += scale;
    }
    buf[o] = 0;
    snprintf(out, on, "%s", buf);
}

/* FPR0 <- a floating-point item. A short one is loaded into the high half
 * and the low half cleared first, so the long arithmetic sees its value. */
static void gen_fload_sym(const Sym *sy, Node *sub)
{
    char b[128], f[64];
    use_float = 1;
    need_sym_base(sy);
    field_ref_m(sy, sub, FR_RX, sy->elem, 6, f, sizeof f);
    if (sy->usage == U_COMP2) { snprintf(b, sizeof b, "0,%s", f); asm_line("", "LD", b, sy->name); }
    else { asm_line("", "SDR", "0,0", ""); snprintf(b, sizeof b, "0,%s", f); asm_line("", "LE", b, sy->name); }
}

/* item <- FPR0. */
static void gen_fstore_sym(const Sym *sy, Node *sub)
{
    char b[128], f[64];
    use_float = 1;
    need_sym_base(sy);
    field_ref_m(sy, sub, FR_RX, sy->elem, 6, f, sizeof f);
    snprintf(b, sizeof b, "0,%s", f);
    asm_line("", sy->usage == U_COMP2 ? "STD" : "STE", b, sy->name);
}

/* FPR0 <- the packed value in wk, at scale. */
static void gen_pkf(const char *wk, int scale)
{
    char b[64];
    use_float = 1;
    snprintf(b, sizeof b, "1,%s", wk); asm_line("", "LA", b, "");
    snprintf(b, sizeof b, "0,%d", scale); asm_line("", "LA", b, "its scale");
    asm_line("", "L", "15,VPKF", "");
    asm_line("", "BALR", "14,15", "packed -> floating");
}

/* wk (16 bytes packed, at scale) <- FPR0: nearest, an exact half toward
 * zero, as IKFCBL00's conversion does (measured: 2.5 gives 2, 2.50001
 * gives 3, 0.995 gives 0.99). R15 is 4 when the scaled magnitude has more
 * than 18 digits; that is a size error where one is being watched for. */
static void gen_fpk(const char *wk, int scale)
{
    char b[64];
    use_float = 1;
    snprintf(b, sizeof b, "1,%s", wk); asm_line("", "LA", b, "");
    snprintf(b, sizeof b, "0,%d", scale); asm_line("", "LA", b, "the receiver's scale");
    asm_line("", "L", "15,VFPK", "");
    asm_line("", "BALR", "14,15", "floating -> packed");
    if (gen_size_skip[0]) {
        asm_line("", "LTR", "15,15", "too big for eighteen digits?");
        asm_line("", "BZ", "*+12", "");
        asm_line("", "MVI", "SZFLG,X'01'", "size error");
        asm_line("", "B", gen_size_skip, "");
    }
}

static void gen_fexpr(Node *n, int d)
{
    char b[128], t[48];
    if (d >= 7) limit("expression nests too deeply for the floating-point work-area stack");
    use_float = 1;
    switch (n->kind) {
    case N_SYM: {
        const Sym *sy = syms[n->sym];
        if (IS_FLOAT(sy)) { gen_fload_sym(sy, n->sub); return; }
        if (chars_cat(sy)) die("an arithmetic operand must be numeric");
        gen_load(sy, n->sub, "PWK1");
        gen_pkf("PWK1", sy->scale);
        return;
    }
    case N_LIT:
        float_lit_text(n->lit, n->litscale, t, sizeof t);
        snprintf(b, sizeof b, "0,=D'%s'", t);
        asm_line("", "LD", b, "literal");
        return;
    case N_NEG:
        gen_fexpr(n->l, d);
        asm_line("", "LCDR", "0,0", "");
        return;
    case N_ADD: case N_SUB: case N_MUL: case N_DIV: case N_POW:
        gen_fexpr(n->l, d);
        snprintf(b, sizeof b, "0,FSTK+%d", 8 * d); asm_line("", "STD", b, "the left operand waits");
        gen_fexpr(n->r, d + 1);
        asm_line("", "LDR", "2,0", "");
        snprintf(b, sizeof b, "0,FSTK+%d", 8 * d); asm_line("", "LD", b, "");
        if (n->kind == N_ADD) asm_line("", "ADR", "0,2", "");
        else if (n->kind == N_SUB) asm_line("", "SDR", "0,2", "");
        else if (n->kind == N_MUL) asm_line("", "MDR", "0,2", "");
        else if (n->kind == N_DIV) {
            if (gen_size_skip[0]) {
                asm_line("", "LTDR", "2,2", "division by zero?");
                asm_line("", "BNZ", "*+12", "");
                asm_line("", "MVI", "SZFLG,X'01'", "size error");
                asm_line("", "B", gen_size_skip, "");
            }
            asm_line("", "DDR", "0,2", "");
        } else {
            asm_line("", "L", "15,VFPW", "");
            asm_line("", "BALR", "14,15", "x ** y");
            if (gen_size_skip[0]) {
                asm_line("", "LTR", "15,15", "a negative base to a fraction, or zero to a negative?");
                asm_line("", "BZ", "*+12", "");
                asm_line("", "MVI", "SZFLG,X'01'", "size error");
                asm_line("", "B", gen_size_skip, "");
            }
        }
        return;
    case N_TRUNC:
        die("DIVIDE ... REMAINDER has no floating-point form");
    default:
        die("internal: bad floating-point expression node");
    }
}

/* MOVE with a floating-point item on either side. */
static void gen_move_float(const Sym *d, Node *dsub, const Sym *sv, Node *ssub)
{
    if (sv->is_alpha || sv->is_group || sv->edited || d->is_alpha || d->is_group)
        die("a floating-point item moves only to or from a numeric item");
    if (IS_FLOAT(sv)) gen_fload_sym(sv, ssub);
    else { gen_load(sv, ssub, "PWK1"); gen_pkf("PWK1", sv->scale); }
    if (IS_FLOAT(d)) gen_fstore_sym(d, dsub);
    else { gen_fpk("PWK1", d->scale); gen_store(d, dsub, "PWK1"); }
}

/* An item whose length is only known at run time: a group containing an
 * OCCURS DEPENDING ON table, or that table itself. */
static int var_len(const Sym *y) { return y->odo_tab > 0 || (y->occurs > 0 && y->odo_dep >= 0); }

/* DISPLAY of a line whose length is known only at run time: each operand is
 * handed to DSPAPP, R2 its address and R3 its length, which writes a line
 * whenever 120 characters are full and more come. */
static void gen_display_varying(const Stmt *st)
{
    char b[96], f[64];
    if (st->upon_console) use_wto = 1;
    asm_line("", "L", st->upon_console ? "15,VWTO" : "15,VDISP", "");
    asm_line("", "ST", "15,DSPRTN", "what writes the line");
    asm_line("", "XC", "DSPFIL(2),DSPFIL", "nothing on it yet");
    for (int k = 0; k < st->ndop; k++) {
        const Dop *d = &st->dop[k];
        if (d->sym < 0) {
            snprintf(b, sizeof b, "2,%s", intern_str(d->lit, d->litlen, d->litlen));
            load_int(3, d->litlen, "");
        } else {
            const Sym *sy = syms[d->sym];
            if (display_converts(sy)) {
                need_sym_base(sy);
                gen_display_digits(sy, d->sub);
                snprintf(b, sizeof b, "2,ZWK");
                load_int(3, d->part_len, "");
            } else {
                if (var_len(sy) && !d->sub) gen_var_len(sy, 3);
                else load_int(3, d->part_len, "");
                need_sym_base(sy);
                field_ref_m(sy, d->sub, FR_RX, 0, 6, f, sizeof f);
                snprintf(b, sizeof b, "2,%s", f);
            }
        }
        asm_line("", "LA", b, d->sym < 0 ? "" : syms[d->sym]->name);
        asm_line("", "BAL", "14,DSPAPP", "");
    }
    asm_line("", "BAL", "14,DSPEND", "");
}
static void emit_display_append(void)
{
    asm_comment(" a DISPLAY line put together at run time");
    asm_line("DSPAPP", "ST", "14,DSPSV", "");
    asm_line("DSPA10", "LTR", "3,3", "more of this operand?");
    asm_line("", "BNP", "DSPA90", "");
    asm_line("", "LH", "4,DSPFIL", "");
    asm_line("", "LA", "5,120", "");
    asm_line("", "SR", "5,4", "room on the line");
    asm_line("", "BP", "DSPA20", "");
    asm_line("", "BAL", "14,DSPOUT", "none: write it");
    asm_line("", "B", "DSPA10", "");
    asm_line("DSPA20", "CR", "5,3", "");
    asm_line("", "BNH", "*+6", "");
    asm_line("", "LR", "5,3", "");
    asm_line("", "LA", "1,DSPBUF(4)", "");
    asm_line("", "AR", "4,5", "");
    asm_line("", "STH", "4,DSPFIL", "");
    asm_line("", "SR", "3,5", "");
    asm_line("", "BCTR", "5,0", "");
    asm_line("", "EX", "5,DSPMVC", "");
    asm_line("", "LA", "2,1(5,2)", "");
    asm_line("", "B", "DSPA10", "");
    asm_line("DSPA90", "L", "14,DSPSV", "");
    asm_line("", "BR", "14", "");
    asm_line("DSPEND", "LH", "4,DSPFIL", "");
    asm_line("", "LTR", "4,4", "");
    asm_line("", "BP", "DSPOUT", "");
    asm_line("", "MVI", "DSPBUF,C' '", "nothing at all: a blank line");
    asm_line("", "MVI", "DSPFIL+1,1", "");
    asm_line("DSPOUT", "ST", "14,DSPSV2", "");
    asm_line("", "LA", "1,DSPPRM", "");
    asm_line("", "L", "15,DSPRTN", "");
    asm_line("", "BALR", "14,15", "");
    asm_line("", "XC", "DSPFIL(2),DSPFIL", "");
    asm_line("", "L", "14,DSPSV2", "");
    asm_line("", "BR", "14", "");
    asm_line("DSPMVC", "MVC", "0(0,1),0(2)", "executed");
    asm_line("DSPSV", "DS", "F", "");
    asm_line("DSPSV2", "DS", "F", "");
    asm_line("DSPRTN", "DS", "A", "COBDSP, or COBWTO");
    asm_line("DSPPRM", "DC", "A(DSPBUF),X'80',AL3(DSPFIL)", "");
    asm_line("DSPFIL", "DS", "H", "characters on the line");
}

/* Load the current length of such an item into a register: the fixed part
 * plus the count times the element. */
static void gen_var_len(const Sym *y, int reg)
{
    char b[96];
    const Sym *t = y->odo_tab > 0 ? syms[y->odo_tab] : y;
    const Sym *dep = syms[t->odo_dep];
    int fixed = y->bytes - t->bytes;
    need_sym_base(dep);
    gen_load(dep, NULL, "PWK2");
    asm_line("", "ZAP", "DWK(8),PWK2(16)", "");
    snprintf(b, sizeof b, "%d,DWK", reg);
    asm_line("", "CVB", b, "DEPENDING ON count");
    snprintf(b, sizeof b, "%d,%s", reg, intern_half(t->elem));
    asm_line("", "MH", b, "times the element");
    if (fixed) { snprintf(b, sizeof b, "%d,%d(%d)", reg, fixed, reg); asm_line("", "LA", b, "plus the fixed part"); }
}

/* The RDW of a variable-length record about to be written: the length of
 * the record description named (IV-33) plus the RDW's own four -- and when
 * that description has OCCURS DEPENDING ON, its length as of now, not its
 * longest (#38): the file was fixed-length in disguise. */
static void gen_write_rdw(const File *f, const Sym *wrec)
{
    char b[96];
    const Sym *rw = syms[f->rdw_sym];
    if (var_len(wrec)) {
        gen_var_len(wrec, 1);
        asm_line("", "LA", "1,4(,1)", "plus the RDW");
        need_sym_base(rw);
        snprintf(b, sizeof b, "1,%s", rw->label);
        asm_line("", "STH", b, "RDW: the length of this record, as it is now");
    } else {
        need_sym_base(rw);
        snprintf(b, sizeof b, "%s(2),%s", rw->label, intern_half(wrec->bytes + 4));
        asm_line("", "MVC", b, "RDW: the length of this record");
    }
    snprintf(b, sizeof b, "%s+2(2),%s+2", rw->label, rw->label);
    asm_line("", "XC", b, "");
}

/* A numeric literal as a packed operand of exactly the bytes it needs, at
 * the scale asked for. The interned constants are 16-byte packed fields with
 * the value right-aligned, so the operand is the constant's tail. Returns 0
 * when the literal's scale is finer than wanted -- padding zeros is exact,
 * dropping digits is not. */
static int packed_lit_operand(const char *digits, int litscale, int scale, char *out, size_t on)
{
    if (litscale > scale) return 0;
    char d[48]; int n = (int)strlen(digits);
    if (n + (scale - litscale) >= (int)sizeof d - 1) return 0;
    memcpy(d, digits, (size_t)n);
    for (int k = 0; k < scale - litscale; k++) d[n + k] = '0';
    n += scale - litscale; d[n] = 0;
    /* strip leading zeros but keep one digit */
    const char *p = d; while (p[1] && *p == '0') p++;
    int nd = (int)strlen(p);
    int len = nd / 2 + 1;
    if (len > 8) return 0;
    snprintf(out, on, "%s+%d(%d)", intern_const_len(d, len), 16 - len, len);
    return 1;
}

/* Fill a positive number of bytes at R1. The moving pointer lets the MVCs
 * propagate a seeded space across a receiver larger than one displacement. */
static void gen_space_fill_r1(int bytes)
{
    char b[64];
    int remaining = bytes - 1;
    asm_line("", "MVI", "0(1),C' '", "seed the space fill");
    if (remaining >= 256) {
        load_int(15, remaining / 256, "number of 256-byte pieces");
        char loop[16];
        snprintf(loop, sizeof loop, "L%04d", ++genlabel);
        asm_line(loop, "MVC", "1(256,1),0(1)", "propagate the space");
        asm_line("", "LA", "1,256(,1)", "next piece");
        snprintf(b, sizeof b, "15,%s", loop);
        asm_line("", "BCT", b, "");
        remaining %= 256;
    }
    if (remaining) {
        snprintf(b, sizeof b, "1(%d,1),0(1)", remaining);
        asm_line("", "MVC", b, "fill the last piece");
    }
}

/* A figurative constant or ALL literal into an item of run-time length. */
static void gen_fill_var(const Sym *d, int fig, const char *lit, int litlen)
{
    char b[128], f[64];
    int unit = fig == FIG_ALL && litlen > 1;
    gen_var_len(d, 2);
    need_sym_base(d);
    field_ref_m(d, NULL, FR_RX, 0, 6, f, sizeof f);
    snprintf(b, sizeof b, "14,%s", f); asm_line("", "LA", b, "the item");
    if (!unit) {
        if (fig == FIG_ALL) snprintf(b, sizeof b, "3,8,%s", intern_str(lit, 1, 1));
        else                snprintf(b, sizeof b, "3,8,=%s", fig_byte(fig));
        asm_line("", "LR", "15,2", "its length now");
        asm_line("", "SR", "3,3", "");
        asm_line("", "ICM", b, "the fill character");
        asm_line("", "MVCL", "14,2", "filled");
        return;
    }
    char lp[16], nx[16], dn[16], ut[64];
    snprintf(ut, sizeof ut, "15,%s", intern_str(lit, litlen, litlen));
    snprintf(lp, sizeof lp, "L%04d", ++genlabel); snprintf(nx, sizeof nx, "L%04d", ++genlabel); snprintf(dn, sizeof dn, "L%04d", ++genlabel);
    asm_line("", "LTR", "2,2", "");
    asm_line("", "BNP", dn, "");
    asm_line("", "LA", ut, "the unit");
    load_int(3, litlen, "");
    asm_line(lp, "MVC", "0(1,14),0(15)", "");
    asm_line("", "LA", "14,1(,14)", "");
    asm_line("", "LA", "15,1(,15)", "");
    snprintf(b, sizeof b, "3,%s", nx); asm_line("", "BCT", b, "");
    asm_line("", "LA", ut, "the unit again");
    load_int(3, litlen, "");
    snprintf(b, sizeof b, "2,%s", lp); asm_line(nx, "BCT", b, "");
    asm_line(dn, "DS", "0H", "");
}

/* Alphanumeric move: left justified, space filled, truncated on the right.
 * Groups move as bytes, which is why a group MOVE is alphanumeric whatever
 * its subordinates are. */
static void gen_move_alpha(const Sym *d, Node *dsub, const Sym *sv, Node *ssub)
{
    char b[160], fd[64], fs[64];
    int dn = dsub ? d->elem : d->bytes;
    int sn = ssub ? sv->elem : sv->bytes;
    int n = dn < sn ? dn : sn;
    if ((var_len(d) && !dsub) || (var_len(sv) && !ssub) || n > 256
        || (d->just && dn > 256)) {
        /* A length only known at run time, or one too long for an MVC: the
         * runtime moves it, however long, and space fills the rest. */
        if (d->edited && !sv->is_group) die("a MOVE to an edited item longer than 256 bytes, or of a run-time length, is not implemented");
        if (d->just) {
            /* The last characters at the right, spaces before them. */
            char ls[16], lm[16];
            snprintf(ls, sizeof ls, "L%04d", ++genlabel); snprintf(lm, sizeof lm, "L%04d", ++genlabel);
            if (var_len(sv) && !ssub) gen_var_len(sv, 3); else load_int(3, sn, "sender length");
            load_int(15, dn, "receiver length");
            need_sym_base(sv);
            field_ref_m(sv, ssub, FR_RX, sn, 7, fs, sizeof fs);
            snprintf(b, sizeof b, "2,%s", fs); asm_line("", "LA", b, "");
            need_sym_base(d);
            field_ref_m(d, dsub, FR_RX, dn, 6, fd, sizeof fd);
            snprintf(b, sizeof b, "14,%s", fd); asm_line("", "LA", b, "");
            asm_line("", "CR", "3,15", "");
            asm_line("", "BNH", ls, "");
            asm_line("", "AR", "2,3", "too long: its last characters");
            asm_line("", "SR", "2,15", "");
            asm_line("", "LR", "3,15", "");
            asm_line("", "B", lm, "");
            asm_line(ls, "LR", "4,14", "");
            asm_line("", "LR", "5,15", "");
            asm_line("", "SR", "5,3", "spaces at the left");
            asm_line("", "LA", "1,64", "");
            asm_line("", "SLL", "1,24", "a space to fill with, no sender");
            asm_line("", "MVCL", "4,0", "");
            asm_line("", "LR", "14,4", "");
            asm_line("", "LR", "15,3", "");
            asm_line(lm, "MVCL", "14,2", "JUSTIFIED RIGHT");
            reset_bases();
            return;
        }
        use_mvl = 1;
        if (var_len(d) && !dsub) gen_var_len(d, 2); else load_int(2, dn, "receiver length");
        asm_line("", "STH", "2,MVLLEN", "");
        if (var_len(sv) && !ssub) gen_var_len(sv, 2); else load_int(2, sn, "sender length");
        asm_line("", "STH", "2,MVLLEN+2", "");
        need_sym_base(d);
        field_ref_m(d, dsub, FR_RX, dn, 6, fd, sizeof fd);
        snprintf(b, sizeof b, "1,%s", fd); asm_line("", "LA", b, "");
        asm_line("", "ST", "1,MVLPARM", "");
        need_sym_base(sv);
        field_ref_m(sv, ssub, FR_RX, sn, 7, fs, sizeof fs);
        snprintf(b, sizeof b, "1,%s", fs); asm_line("", "LA", b, "");
        asm_line("", "ST", "1,MVLPARM+4", "");
        asm_line("", "LA", "1,MVLPARM", "");
        asm_line("", "L", "15,VMVL", "");
        asm_line("", "BALR", "14,15", "COBMVL: any length, space filled");
        reset_bases();
        return;
    }
    if (d->edited && d->is_alpha && !sv->is_group) {
        /* Alphanumeric edited: lay down the template, then fill each run of
         * data positions from the sending item. Both are known at compile
         * time, so this is a handful of MVCs and no run-time decisions. */
        char fs2[64];
        /* A direct item that runs past its 4K window is addressed through a
         * register too: label+n would be outside the USING. */
        int s7 = ssub || sv->offset % CHUNK + sn > CHUNK;
        int d6 = dsub || d->offset % CHUNK + dn > CHUNK;
        field_ref_m(sv, ssub, FR_RX, sn, 7, fs2, sizeof fs2);
        if (s7 && !ssub) { snprintf(b, sizeof b, "7,%s", fs2); asm_line("", "LA", b, "the sending item"); }
        /* The template: the insertion characters, and a space at every data
         * position, so the positions a short sender leaves are spaces and
         * not the mask's zeros (#31). */
        unsigned char tmpl[PIC_MAXMASK];
        for (int k = 0; k < d->masklen; k++) tmpl[k] = d->mask[k] ? d->mask[k] : 0x40;
        field_ref_m(d, dsub, FR_RX, dn, 6, fd, sizeof fd);
        if (d6 && !dsub) { snprintf(b, sizeof b, "6,%s", fd); asm_line("", "LA", b, "the receiving item"); }
        if (!s7) need_sym_base(sv);     /* finding the receiver may have evicted it */
        if (d6) snprintf(b, sizeof b, "0(%d,6),%s", d->masklen, intern_mask(tmpl, d->masklen));
        else    snprintf(b, sizeof b, "%s(%d),%s", d->label, d->masklen, intern_mask(tmpl, d->masklen));
        asm_line("", "MVC", b, "the insertion characters");
        int soff = 0, i = 0;
        while (i < d->masklen) {
            if (d->mask[i]) { i++; continue; }
            int run = 0;
            while (i + run < d->masklen && !d->mask[i + run]) run++;
            if (soff < sn) {
                int take = sn - soff < run ? sn - soff : run;
                if (d6)   snprintf(b, sizeof b, "%d(%d,6),", i, take);
                else      snprintf(b, sizeof b, "%s+%d(%d),", d->label, i, take);
                if (s7) snprintf(b + strlen(b), sizeof b - strlen(b), "%d(7)", soff);
                else snprintf(b + strlen(b), sizeof b - strlen(b), "%s+%d", sv->label, soff);
                asm_line("", "MVC", b, "a run of data positions");
                soff += take;
            }
            i += run;
        }
        (void)fs2;
        return;
    }
    if (d->just) {
        /* Right-aligned: the data lands at the end of the receiver, the pad
         * goes in front of it, and an over-long sender loses its left. */
        int doff = dn - n, soff = sn - n;
        field_ref_m(sv, ssub, FR_SS_NOLEN, n, 7, fs, sizeof fs);
        field_ref_m(d, dsub, FR_SS_NOLEN, n, 6, fd, sizeof fd);
        if (doff > 0) {
            if (dsub) snprintf(b, sizeof b, "0(6),C' '");
            else      snprintf(b, sizeof b, "%s,C' '", d->label);
            asm_line("", "MVI", b, "space fill on the left");
            if (doff > 1) {
                if (dsub) snprintf(b, sizeof b, "1(%d,6),0(6)", doff - 1);
                else snprintf(b, sizeof b, "%s+1(%d),%s", d->label, doff - 1, d->label);
                asm_line("", "MVC", b, "");
            }
        }
        if (dsub) snprintf(b, sizeof b, "%d(%d,6),", doff, n);
        else      snprintf(b, sizeof b, "%s+%d(%d),", d->label, doff, n);
        if (ssub) snprintf(b + strlen(b), sizeof b - strlen(b), "%d(7)", soff);
        else      snprintf(b + strlen(b), sizeof b - strlen(b), "%s+%d", sv->label, soff);
        asm_line("", "MVC", b, "JUSTIFIED: aligned right");
        return;
    }
    field_ref_m(sv, ssub, FR_SS_NOLEN, n, 7, fs, sizeof fs);
    field_ref(d, dsub, n, 6, fd, sizeof fd);
    /* Computing the receiver can replace the sender's USING. An indexed
     * operand has its own address register, so only a direct sender needs
     * its base restored before the MVC. */
    if (!ssub) need_sym_base(sv);
    snprintf(b, sizeof b, "%s,%s", fd, fs);
    asm_line("", "MVC", b, "alphanumeric move");
    if (dn > n) {
        int rest = dn - n;
        /* The MVI starts at n and the MVC receiver, if any, at n + 1.
         * A direct operand starting in the next base window needs a pointer. */
        int last_start = n + (rest > 1);
        int crosses_window = !dsub && d->offset % CHUNK + last_start >= CHUNK;
        if (rest > 257 || crosses_window) {
            if (dsub) snprintf(b, sizeof b, "1,%d(,6)", n);
            else      snprintf(b, sizeof b, "1,%s", d->label);
            asm_line("", "LA", b, "address for long space fill");
            if (!dsub) {
                snprintf(b, sizeof b, "1,%d(,1)", n);
                asm_line("", "LA", b, "skip the copied bytes");
            }
            gen_space_fill_r1(rest);
            return;
        }
        if (dsub) snprintf(b, sizeof b, "%d(6),C' '", n);
        else      snprintf(b, sizeof b, "%s+%d,C' '", d->label, n);
        asm_line("", "MVI", b, "space fill the remainder");
        if (rest > 1) {
            if (dsub) snprintf(b, sizeof b, "%d(%d,6),%d(6)", n + 1, rest - 1, n);
            else snprintf(b, sizeof b, "%s+%d(%d),%s+%d", d->label, n + 1, rest - 1, d->label, n);
            asm_line("", "MVC", b, "");
        }
    }
}

/* A continued statement: text padded so the continuation flag lands in
   column 72, and the continuation itself starting in column 16. */
/* A statement whose operand will not fit one card. Continuation cards carry the
 * operand in columns 16-71, with an X in column 72 of every card but the last.
 *
 * The operand must STOP by column 71: a character reaching column 72 is itself
 * read as the continuation indicator, which turns the following card into a
 * continuation of this one. That is how a DCB once swallowed the DCB defined
 * after it, leaving its label undefined -- so split at commas across as many
 * cards as it takes rather than assuming two will do. */
static void asm_cont_count(void) { if (in_con) est_con += 160; }

static void asm_cont(const char *first, const char *second)
{
    asm_cont_count();
    if (strlen(first) > 71) die("internal: continuation line too long");
    /* The operand lives at buffer indices 15..70, i.e. columns 16..71.
     * Index 71 is column 72 and must stay free for the continuation flag. */
    enum { WIDTH = 70 - 15 + 1 };
    char work[512];
    if (strlen(second) >= sizeof work) die("internal: operand too long");
    snprintf(work, sizeof work, "%s", second);

    char lines[8][WIDTH + 1];
    int nl = 0;
    lines[0][0] = 0;
    for (char *q = work; *q; ) {
        char *c = strchr(q, ',');
        size_t flen = c ? (size_t)(c - q) + 1 : strlen(q);
        if (flen > WIDTH) die("internal: continuation field will not fit a card");
        if (strlen(lines[nl]) + flen > WIDTH) {
            if (++nl >= 8) die("internal: too many continuation cards");
            lines[nl][0] = 0;
        }
        size_t at = strlen(lines[nl]);
        memcpy(lines[nl] + at, q, flen);
        lines[nl][at + flen] = 0;
        q += flen;
    }
    char b[128];
    memset(b, ' ', sizeof b);
    memcpy(b, first, strlen(first));
    b[71] = 'X'; b[72] = 0;
    put_card(b);
    for (int i = 0; i <= nl; i++) {
        size_t n = strlen(lines[i]);
        memset(b, ' ', sizeof b);
        memcpy(b + 15, lines[i], n);
        if (i < nl) { b[71] = 'X'; b[72] = 0; }
        else b[15 + n] = 0;
        put_card(b);
    }
}

/* COBSTR and COBUNS. Both take R1 -> a parameter block laid out by the code
 * generator (see ST_STRING and ST_UNSTRING), work in bytes, and return the
 * overflow condition in R15. They know nothing about pictures: POINTER,
 * TALLYING and COUNT are fullword cells the caller converts. */
static void emit_string_runtime(void)
{
    asm_comment("");
    asm_comment(" COBSTR -- STRING. R1 -> AL4(receiver), AL2(len), AL2(n),");
    asm_comment("   AL4(pointer cell or 0); then per item AL4(addr), AL2(len),");
    asm_comment("   AL2(delimiter len, 0 for SIZE), AL4(delimiter addr).");
    asm_comment(" Each item goes byte by byte until its delimiter matches or");
    asm_comment(" it runs out; the receiver filling up is the overflow, and");
    asm_comment(" a pointer outside 1..len is overflow with nothing moved.");
    asm_comment(" R15 = 0 done, 1 overflow. Other bytes of the receiver are");
    asm_comment(" not touched, which is the rule: STRING does not space-fill.");
    asm_line("COBSTR", "STM", "14,12,12(13)", "");
    asm_line("", "BALR", "12,0", "");
    asm_line("", "USING", "*,12", "");
    asm_line("", "ST", "13,RTSAVE8+4", "");
    asm_line("", "LA", "11,RTSAVE8", "");
    asm_line("", "ST", "11,8(13)", "");
    asm_line("", "LR", "13,11", "");
    asm_line("", "LR", "2,1", "the block");
    asm_line("", "L", "3,0(2)", "receiver");
    asm_line("", "LH", "5,4(2)", "its length");
    asm_line("", "LH", "7,6(2)", "items");
    asm_line("", "L", "4,8(2)", "pointer cell");
    asm_line("", "LTR", "4,4", "");
    asm_line("", "BZ", "STR010", "none: start at 1");
    asm_line("", "L", "4,0(4)", "");
    asm_line("", "B", "STR020", "");
    asm_line("STR010", "LA", "4,1", "");
    asm_line("STR020", "BCTR", "4,0", "position, from 0");
    asm_line("", "LTR", "4,4", "");
    asm_line("", "BM", "STRBAD", "pointer below 1");
    asm_line("", "CR", "4,5", "");
    asm_line("", "BNL", "STRBAD", "pointer past the end");
    asm_line("", "LA", "6,12(2)", "the first item");
    asm_line("STR100", "LTR", "7,7", "");
    asm_line("", "BZ", "STRDONE", "all items sent");
    asm_line("", "L", "8,0(6)", "item");
    asm_line("", "LH", "9,4(6)", "its length");
    asm_line("", "LH", "11,6(6)", "delimiter length");
    asm_line("", "L", "10,8(6)", "delimiter");
    asm_line("STR110", "LTR", "9,9", "");
    asm_line("", "BZ", "STR190", "item exhausted");
    asm_line("", "LTR", "11,11", "");
    asm_line("", "BZ", "STR120", "SIZE: no delimiter to look for");
    asm_line("", "CR", "9,11", "");
    asm_line("", "BL", "STR120", "too few left to hold the delimiter");
    asm_line("", "LR", "15,11", "");
    asm_line("", "BCTR", "15,0", "");
    asm_line("", "EX", "15,STRCLC", "delimiter here?");
    asm_line("", "BE", "STR190", "yes: the item ends");
    asm_line("STR120", "CR", "4,5", "");
    asm_line("", "BNL", "STROVF", "receiver full");
    asm_line("", "LA", "15,0(3,4)", "");
    asm_line("", "MVC", "0(1,15),0(8)", "one byte");
    asm_line("", "LA", "8,1(8)", "");
    asm_line("", "BCTR", "9,0", "");
    asm_line("", "LA", "4,1(4)", "");
    asm_line("", "B", "STR110", "");
    asm_line("STR190", "LA", "6,12(6)", "next item");
    asm_line("", "BCTR", "7,0", "");
    asm_line("", "B", "STR100", "");
    asm_line("STRDONE", "SR", "15,15", "");
    asm_line("", "B", "STRRET", "");
    asm_line("STROVF", "LA", "15,1", "overflow");
    asm_line("STRRET", "L", "14,8(2)", "pointer cell");
    asm_line("", "LTR", "14,14", "");
    asm_line("", "BZ", "STRX", "");
    asm_line("", "LA", "4,1(4)", "back to counting from 1");
    asm_line("", "ST", "4,0(14)", "");
    asm_line("", "B", "STRX", "");
    asm_line("STRBAD", "LA", "15,1", "pointer out of range: overflow, nothing moved");
    asm_line("STRX", "L", "13,4(13)", "");
    asm_line("", "ST", "15,16(13)", "R15 survives the LM through its own slot");
    asm_line("", "LM", "14,12,12(13)", "");
    asm_line("", "BR", "14", "");
    asm_line("STRCLC", "CLC", "0(0,8),0(10)", "executed with the delimiter length");
    asm_line("RTSAVE8", "DS", "18F", "");
    asm_comment("");
    asm_comment(" COBUNS -- UNSTRING. R1 -> AL4(sender), AL2(len), AL2(nd),");
    asm_comment("   AL4(pointer cell or 0), AL4(tally cell or 0), AL2(nr),");
    asm_comment("   AL2(0), AL4(0); then nd delimiters AL4(addr), AL2(len),");
    asm_comment("   AL2(ALL); then nr receivers AL4(addr), AL2(len),");
    asm_comment("   AL2(DELIMITER IN len), AL4(DELIMITER IN or 0),");
    asm_comment("   AL4(COUNT IN cell or 0), AL1(0 left, 1 JUSTIFIED, 2 numeric),");
    asm_comment("   AL1(where its digits start, how many are integers, how many),");
    asm_comment("   AL1(0 no sign, 1 overpunched, 2 separate), AL1(where), AL2(0).");
    asm_comment(" For each receiver the sender is scanned from the position");
    asm_comment(" for the first place any delimiter matches, delimiters tried");
    asm_comment(" in order; the bytes before it go to the receiver, left");
    asm_comment(" justified and space filled. No delimiters means a receiver");
    asm_comment(" takes its own length. Bytes left when the receivers are");
    asm_comment(" used up are the overflow. R15 = 0 done, 1 overflow.");
    asm_line("COBUNS", "STM", "14,12,12(13)", "");
    asm_line("", "BALR", "12,0", "");
    asm_line("", "USING", "*,12", "");
    asm_line("", "ST", "13,RTSAVE9+4", "");
    asm_line("", "LA", "11,RTSAVE9", "");
    asm_line("", "ST", "11,8(13)", "");
    asm_line("", "LR", "13,11", "");
    asm_line("", "LR", "2,1", "the block");
    asm_line("", "L", "3,0(2)", "sender");
    asm_line("", "LH", "5,4(2)", "its length");
    asm_line("", "LH", "10,6(2)", "delimiters");
    asm_line("", "L", "4,8(2)", "pointer cell");
    asm_line("", "LTR", "4,4", "");
    asm_line("", "BZ", "UNS010", "");
    asm_line("", "L", "4,0(4)", "");
    asm_line("", "B", "UNS020", "");
    asm_line("UNS010", "LA", "4,1", "");
    asm_line("UNS020", "BCTR", "4,0", "position, from 0");
    asm_line("", "LTR", "4,4", "");
    asm_line("", "BM", "UNSBAD", "");
    asm_line("", "CR", "4,5", "");
    asm_line("", "BNL", "UNSBAD", "pointer past the end");
    asm_line("", "LH", "7,16(2)", "receivers");
    asm_line("", "LR", "6,10", "");
    asm_line("", "SLL", "6,3", "eight bytes per delimiter");
    asm_line("", "LA", "6,24(6,2)", "the first receiver");
    asm_line("UNS100", "LTR", "7,7", "");
    asm_line("", "BZ", "UNSEND", "receivers used up");
    asm_line("", "CR", "4,5", "");
    asm_line("", "BNL", "UNSEND", "sender used up: the rest stay as they were");
    asm_line("", "LR", "8,4", "scan from the position");
    asm_line("", "SR", "9,9", "no delimiter matched yet");
    asm_line("", "LTR", "10,10", "");
    asm_line("", "BZ", "UNS140", "no delimiters: take the receiver's length");
    asm_line("UNS110", "CR", "8,5", "");
    asm_line("", "BNL", "UNS170", "end of the sender, no delimiter");
    asm_line("", "LA", "9,24(2)", "the first delimiter");
    asm_line("", "LR", "0,10", "");
    asm_line("UNS120", "L", "14,0(9)", "delimiter");
    asm_line("", "LH", "15,4(9)", "its length");
    asm_line("", "LR", "1,5", "");
    asm_line("", "SR", "1,8", "bytes left");
    asm_line("", "CR", "1,15", "");
    asm_line("", "BL", "UNS130", "not enough left for this one");
    asm_line("", "LA", "1,0(3,8)", "");
    asm_line("", "BCTR", "15,0", "");
    asm_line("", "EX", "15,UNSCLC", "matches here?");
    asm_line("", "BE", "UNS170", "yes, R9 says which");
    asm_line("UNS130", "LA", "9,8(9)", "next delimiter");
    asm_line("", "BCT", "0,UNS120", "");
    asm_line("", "SR", "9,9", "none matched at this byte");
    asm_line("", "LA", "8,1(8)", "");
    asm_line("", "B", "UNS110", "");
    asm_line("UNS140", "LH", "1,4(6)", "receiver length");
    asm_line("", "CLI", "20(6),2", "less a separate sign");
    asm_line("", "BNE", "UNS150", "");
    asm_line("", "BCTR", "1,0", "");
    asm_line("UNS150", "LA", "8,0(4,1)", "position plus that");
    asm_line("", "CR", "8,5", "");
    asm_line("", "BNH", "UNS170", "");
    asm_line("", "LR", "8,5", "but no further than the end");
    /* The bytes from 4 to 8 go to the receiver: space-fill it, then move. */
    asm_line("UNS170", "L", "14,0(6)", "receiver");
    asm_line("", "CLI", "16(6),2", "numeric?");
    asm_line("", "BE", "UNSNUM", "");
    asm_line("", "LH", "15,4(6)", "its length");
    asm_line("", "MVI", "0(14),C' '", "");
    asm_line("", "LR", "11,15", "");
    asm_line("", "BCTR", "11,0", "");
    asm_line("", "LTR", "11,11", "");
    asm_line("", "BZ", "UNS172", "a one-byte receiver is filled");
    asm_line("", "BCTR", "11,0", "");
    asm_line("", "EX", "11,UNSPAD", "space fill");
    asm_line("UNS172", "LR", "1,8", "");
    asm_line("", "SR", "1,4", "bytes to move");
    asm_line("", "L", "11,12(6)", "COUNT IN cell");
    asm_line("", "LTR", "11,11", "");
    asm_line("", "BZ", "UNS174", "");
    asm_line("", "ST", "1,0(11)", "the count, before truncation");
    asm_line("UNS174", "CR", "1,15", "");
    asm_line("", "BNH", "UNS176", "");
    asm_line("", "LR", "1,15", "truncated on the right");
    asm_line("UNS176", "LTR", "1,1", "");
    asm_line("", "BZ", "UNS180", "nothing to move");
    asm_line("", "CLI", "16(6),1", "JUSTIFIED?");
    asm_line("", "BE", "UNS178", "");
    asm_line("", "LA", "15,0(3,4)", "");
    asm_line("", "B", "UNS179", "");
    asm_line("UNS178", "SR", "15,1", "to the right end");
    asm_line("", "AR", "14,15", "");
    asm_line("", "LA", "15,0(3,8)", "from the right end");
    asm_line("", "SR", "15,1", "");
    asm_line("UNS179", "BCTR", "1,0", "");
    asm_line("", "EX", "1,UNSMVC", "the bytes");
    asm_line("", "B", "UNS180", "");
    /* A numeric receiver: the bytes are an integer, aligned at its point. */
    asm_line("UNSNUM", "LR", "1,8", "");
    asm_line("", "SR", "1,4", "bytes to move");
    asm_line("", "L", "11,12(6)", "COUNT IN cell");
    asm_line("", "LTR", "11,11", "");
    asm_line("", "BZ", "UNSN10", "");
    asm_line("", "ST", "1,0(11)", "");
    asm_line("UNSN10", "SR", "11,11", "");
    asm_line("", "IC", "11,17(6)", "where the digits start");
    asm_line("", "AR", "14,11", "");
    asm_line("", "IC", "11,19(6)", "how many");
    asm_line("", "BCTR", "11,0", "");
    asm_line("", "EX", "11,UNSZER", "zero fill");
    asm_line("", "IC", "11,18(6)", "integer places");
    asm_line("", "CR", "1,11", "");
    asm_line("", "BNH", "UNSN20", "");
    asm_line("", "LR", "1,11", "truncated on the left");
    asm_line("UNSN20", "LTR", "1,1", "");
    asm_line("", "BZ", "UNSN40", "nothing: zero");
    asm_line("", "SR", "11,1", "");
    asm_line("", "AR", "14,11", "");
    asm_line("", "LA", "15,0(3,8)", "");
    asm_line("", "SR", "15,1", "");
    asm_line("", "LR", "11,1", "");
    asm_line("", "BCTR", "11,0", "");
    asm_line("", "EX", "11,UNSMVC", "the digits");
    asm_line("UNSN30", "OI", "0(14),X'F0'", "digits alone");
    asm_line("", "LA", "14,1(14)", "");
    asm_line("", "BCT", "1,UNSN30", "");
    asm_line("UNSN40", "SR", "11,11", "");
    asm_line("", "IC", "11,21(6)", "where the sign is");
    asm_line("", "A", "11,0(6)", "");
    asm_line("", "CLI", "20(6),1", "");
    asm_line("", "BL", "UNS180", "none");
    asm_line("", "BE", "UNSN50", "");
    asm_line("", "MVI", "0(11),C'+'", "");
    asm_line("", "B", "UNS180", "");
    asm_line("UNSN50", "NI", "0(11),X'CF'", "plus, overpunched");
    /* DELIMITER IN: the delimiter that ended the receiver, or spaces. */
    asm_line("UNS180", "L", "14,8(6)", "DELIMITER IN");
    asm_line("", "LTR", "14,14", "");
    asm_line("", "BZ", "UNS186", "");
    asm_line("", "LH", "15,6(6)", "its length");
    asm_line("", "MVI", "0(14),C' '", "");
    asm_line("", "LR", "11,15", "");
    asm_line("", "BCTR", "11,0", "");
    asm_line("", "LTR", "11,11", "");
    asm_line("", "BZ", "UNS182", "");
    asm_line("", "BCTR", "11,0", "");
    asm_line("", "EX", "11,UNSPAD", "space fill");
    asm_line("UNS182", "LTR", "9,9", "");
    asm_line("", "BZ", "UNS186", "no delimiter: spaces");
    asm_line("", "LH", "1,4(9)", "delimiter length");
    asm_line("", "CR", "1,15", "");
    asm_line("", "BNH", "UNS184", "");
    asm_line("", "LR", "1,15", "");
    asm_line("UNS184", "BCTR", "1,0", "");
    asm_line("", "L", "15,0(9)", "");
    asm_line("", "EX", "1,UNSMVC", "the delimiter");
    /* Tally, then advance past the delimiter (and its repeats, for ALL). */
    asm_line("UNS186", "L", "14,12(2)", "TALLYING cell");
    asm_line("", "LTR", "14,14", "");
    asm_line("", "BZ", "UNS188", "");
    asm_line("", "L", "15,0(14)", "");
    asm_line("", "LA", "15,1(15)", "one more receiver acted on");
    asm_line("", "ST", "15,0(14)", "");
    asm_line("UNS188", "LTR", "9,9", "");
    asm_line("", "BZ", "UNS196", "no delimiter: position is where the scan stopped");
    asm_line("", "LH", "1,4(9)", "delimiter length");
    asm_line("", "LA", "4,0(1,8)", "past the delimiter");
    asm_line("", "LH", "0,6(9)", "ALL?");
    asm_line("", "LTR", "0,0", "");
    asm_line("", "BZ", "UNS198", "");
    asm_line("UNS190", "LR", "0,5", "");
    asm_line("", "SR", "0,4", "bytes left");
    asm_line("", "CR", "0,1", "");
    asm_line("", "BL", "UNS198", "not enough for another copy");
    asm_line("", "LA", "15,0(3,4)", "");
    asm_line("", "L", "14,0(9)", "");
    asm_line("", "LR", "11,1", "");
    asm_line("", "BCTR", "11,0", "");
    asm_line("", "EX", "11,UNSCLC2", "another copy of the delimiter?");
    asm_line("", "BNE", "UNS198", "");
    asm_line("", "LA", "4,0(1,4)", "skip it too");
    asm_line("", "B", "UNS190", "");
    asm_line("UNS196", "LR", "4,8", "");
    asm_line("UNS198", "LA", "6,24(6)", "next receiver");
    asm_line("", "BCTR", "7,0", "");
    asm_line("", "B", "UNS100", "");
    asm_line("UNSEND", "SR", "15,15", "");
    asm_line("", "CR", "4,5", "");
    asm_line("", "BNL", "UNS200", "");
    asm_line("", "LA", "15,1", "bytes left over: overflow");
    asm_line("UNS200", "L", "14,8(2)", "pointer cell");
    asm_line("", "LTR", "14,14", "");
    asm_line("", "BZ", "UNSX", "");
    asm_line("", "LA", "4,1(4)", "");
    asm_line("", "ST", "4,0(14)", "");
    asm_line("", "B", "UNSX", "");
    asm_line("UNSBAD", "LA", "15,1", "pointer out of range: overflow, nothing done");
    asm_line("UNSX", "L", "13,4(13)", "");
    asm_line("", "ST", "15,16(13)", "R15 survives the LM through its own slot");
    asm_line("", "LM", "14,12,12(13)", "");
    asm_line("", "BR", "14", "");
    asm_line("UNSCLC", "CLC", "0(0,1),0(14)", "executed with the delimiter length");
    asm_line("UNSCLC2", "CLC", "0(0,15),0(14)", "");
    asm_line("UNSMVC", "MVC", "0(0,14),0(15)", "executed with the byte count");
    asm_line("UNSPAD", "MVC", "1(0,14),0(14)", "executed: propagate the space");
    asm_line("UNSZER", "MVC", "0(0,14),UNSZ", "executed");
    asm_line("UNSZ", "DC", "18C'0'", "");
    asm_line("RTSAVE9", "DS", "18F", "");
}


/* ---- the floating-point runtime (#40) -------------------------------------
 * Four routines with the runtime's calling convention, and two internal ones
 * (FLN, FEX) they share. Every constant is a labeled DC after the code rather
 * than a literal: the CSECT's literal pool is past 4K from here. FPR0-6 and
 * R0-R11 are used freely; the callers keep nothing in them. */
static void emit_float_runtime(void)
{
    static const char *const R[] = {
    "* COBPKF -- packed decimal -> long hexadecimal float.",
    "*   R1 -> 16-byte packed value (to 18 digits), R0 = its scale. FPR0 = it.",
    "*   Split at nine digits so each half fits CVB, each half through the",
    "*   unnormalized-add conversion, joined, and divided by 10**scale.",
    "COBPKF   STM   14,12,12(13)",
    "         BALR  12,0",
    "         USING *,12",
    "         ST    13,RTSAVE20+4",
    "         LA    11,RTSAVE20",
    "         ST    11,8(13)",
    "         LR    13,11",
    "         LR    3,1                  the packed value",
    "         LR    4,0                  the scale",
    "         ZAP   FPKA(16),0(16,3)",
    "         SRP   FPKA(16),55,0        the high nine digits (shift right 9)",
    "         CVB   5,FPKA+8",
    "         ZAP   FPKB(16),FPKA(16)",
    "         SRP   FPKB(16),9,0         those times 10**9",
    "         ZAP   FPKA(16),0(16,3)",
    "         SP    FPKA(16),FPKB(16)    the low nine digits",
    "         CVB   6,FPKA+8",
    "         X     5,FPKSGN             the high half as a float",
    "         ST    5,FPKD+4",
    "         MVC   FPKD(4),FPKMAG",
    "         LD    0,FPKD",
    "         SD    0,FPKBIAS",
    "         MD    0,FPTEN+72           times 10**9",
    "         X     6,FPKSGN             the low half",
    "         ST    6,FPKD+4",
    "         MVC   FPKD(4),FPKMAG",
    "         LD    2,FPKD",
    "         SD    2,FPKBIAS",
    "         ADR   0,2",
    "         SLL   4,3",
    "         DD    0,FPTEN(4)           over 10**scale",
    "         L     13,4(13)",
    "         LM    14,12,12(13)",
    "         SR    15,15",
    "         BR    14",
    "* COBFPK -- long hexadecimal float -> packed decimal at a scale.",
    "*   FPR0 = value, R1 -> 16-byte result, R0 = scale. Nearest, an exact",
    "*   half toward zero, as IKFCBL00 converts. R15 = 4 (result zero) when",
    "*   the scaled magnitude has more than eighteen digits.",
    "COBFPK   STM   14,12,12(13)",
    "         BALR  12,0",
    "         USING *,12",
    "         ST    13,RTSAVE21+4",
    "         LA    11,RTSAVE21",
    "         ST    11,8(13)",
    "         LR    13,11",
    "         LR    3,1                  the result",
    "         LR    4,0                  the scale",
    "         SR    7,7                  the sign",
    "         LTDR  0,0",
    "         BNM   FPK10",
    "         LCDR  0,0",
    "         LA    7,1                  negative",
    "FPK10    SLL   4,3",
    "         MD    0,FPTEN(4)           times 10**scale",
    "         AD    0,FPKHALF            plus a half less one unit: half rounds toward zero",
    "         CD    0,FPTEN+144          10**18 or more?",
    "         BNL   FPKOVF",
    "         LDR   2,0",
    "         DD    2,FPTEN+72           over 10**9",
    "         AW    2,FPKINT             the integer part, unnormalized",
    "         STD   2,FPKD",
    "         L     5,FPKD+4             q = the high nine digits",
    "         ST    5,FPKD+4",
    "         MVC   FPKD(4),FPKMAG",
    "         LD    2,FPKD",
    "         SD    2,FPKINT             q as a float",
    "         MD    2,FPTEN+72",
    "         SDR   0,2                  r = value - q * 10**9",
    "         LTDR  0,0",
    "         BNM   FPK20",
    "         AD    0,FPTEN+72           r was negative: q one less",
    "         BCTR  5,0",
    "FPK20    CD    0,FPTEN+72",
    "         BL    FPK30",
    "         SD    0,FPTEN+72           r reached 10**9: q one more",
    "         LA    5,1(5)",
    "FPK30    AW    0,FPKINT",
    "         STD   0,FPKD",
    "         L     6,FPKD+4             r, the low nine digits",
    "         CVD   5,FPKD",
    "         ZAP   FPKA(16),FPKD(8)",
    "         SRP   FPKA(16),9,0         q * 10**9",
    "         CVD   6,FPKD",
    "         AP    FPKA(16),FPKD(8)     plus r",
    "         LTR   7,7",
    "         BZ    FPK40",
    "         MP    FPKA(16),FPKNEG      the sign back",
    "FPK40    MVC   0(16,3),FPKA",
    "         SR    15,15",
    "         B     FPKRET",
    "FPKOVF   ZAP   0(16,3),FPKZERO",
    "         LA    15,4",
    "FPKRET   L     13,4(13)",
    "         L     14,12(13)",
    "         LM    0,12,20(13)          R15 keeps the code",
    "         BR    14",
    "* COBFPW -- FPR0 = x, FPR2 = y: FPR0 = x ** y. An integral y multiplies",
    "*   so a negative x is right and 2 ** 10 is 1024 (IKFCBL00 gave 24);",
    "*   otherwise exp(y * ln x). R15 = 4 (result zero): a negative x to a",
    "*   fraction, zero to a negative y, or a result past the format. 0 ** 0",
    "*   is 1, as IKFCBL00 has it.",
    "COBFPW   STM   14,12,12(13)",
    "         BALR  12,0",
    "         USING *,12",
    "         ST    13,RTSAVE22+4",
    "         LA    11,RTSAVE22",
    "         ST    11,8(13)",
    "         LR    13,11",
    "         LTDR  2,2",
    "         BZ    FPWONE               y = 0: 1",
    "         LDR   4,2",
    "         SR    7,7",
    "         LTDR  4,4",
    "         BNM   FPW10",
    "         LCDR  4,4",
    "         LA    7,1                  a negative exponent",
    "FPW10    CD    4,FPWBIG             an integer the machine holds?",
    "         BH    FPWREAL",
    "         LDR   6,4",
    "         AW    6,FPKINT",
    "         STD   6,FPWW",
    "         L     5,FPWW+4             n = the integer part of |y|",
    "         ST    5,FPWW+4",
    "         MVC   FPWW(4),FPKMAG",
    "         LD    6,FPWW",
    "         SD    6,FPKINT             n as a float",
    "         CDR   6,4",
    "         BNE   FPWREAL              y has a fraction",
    "         LD    4,FPTEN               result = 1",
    "         LDR   6,0                  the running square",
    "FPW20    LTR   5,5",
    "         BZ    FPW40",
    "         LR    8,5",
    "         N     8,FPWONEW",
    "         BZ    FPW30",
    "         MDR   4,6",
    "FPW30    MDR   6,6",
    "         SRL   5,1",
    "         B     FPW20",
    "FPW40    LDR   0,4",
    "         LTR   7,7",
    "         BZ    FPWOK",
    "         LTDR  0,0",
    "         BZ    FPWERR               zero to a negative power",
    "         LD    2,FPTEN",
    "         DDR   2,0",
    "         LDR   0,2                  1 / x ** n",
    "         B     FPWOK",
    "FPWREAL  LTDR  0,0",
    "         BM    FPWERR               a negative base to a fraction",
    "         BZ    FPWZ",
    "         STD   2,FPWY",
    "         BAL   10,FLN               ln x",
    "         MD    0,FPWY               y * ln x",
    "         BAL   10,FEX",
    "         LTR   15,15",
    "         BNZ   FPWERR",
    "         B     FPWOK",
    "FPWZ     LTR   7,7",
    "         BNZ   FPWERR               zero to a negative power",
    "         SDR   0,0",
    "         B     FPWOK",
    "FPWONE   LD    0,FPTEN",
    "FPWOK    SR    15,15",
    "         B     FPWRET",
    "FPWERR   SDR   0,0",
    "         LA    15,4",
    "FPWRET   L     13,4(13)",
    "         L     14,12(13)",
    "         LM    0,12,20(13)",
    "         BR    14",
    "* COBFDS -- FPR0 as DISPLAY shows it. R1 -> the text, R0 = digits, 17/8.",
    "*   A sign or a blank, the point, the digits, E, the exponent's sign or",
    "*   a blank, two digits: .15000000000000000E 01 is 1.5. Zero gives E 00.",
    "COBFDS   STM   14,12,12(13)",
    "         BALR  12,0",
    "         USING *,12",
    "         ST    13,RTSAVE23+4",
    "         LA    11,RTSAVE23",
    "         ST    11,8(13)",
    "         LR    13,11",
    "         LR    3,1                  the text",
    "         LR    4,0                  the digits",
    "         MVI   0(3),C' '",
    "         MVI   1(3),C'.'",
    "         LTDR  0,0",
    "         BZ    FDSZERO",
    "         BNM   FDS10",
    "         MVI   0(3),C'-'",
    "         LCDR  0,0",
    "FDS10    STD   0,FDSV",
    "         BAL   10,FLN               ln v",
    "         DD    0,FLNL10             log10 v",
    "         SR    7,7",
    "         LTDR  0,0",
    "         BNM   FDS20",
    "         LCDR  0,0",
    "         LA    7,1",
    "FDS20    AW    0,FPKINT",
    "         STD   0,FDSW",
    "         L     5,FDSW+4             the integer part of |log10 v|",
    "         LTR   7,7",
    "         BZ    FDS30",
    "         LCR   5,5",
    "         BCTR  5,0                  floor for a negative",
    "FDS30    A     5,FPWONEW            d: v = .ddd * 10**d, give or take one",
    "         LR    6,4",
    "         SR    6,5                  k = digits - d: the power of ten to scale by",
    "         BAL   10,FP10              FPR4 = 10**k",
    "         LD    0,FDSV",
    "         MDR   0,4                  m = v * 10**k, wanted in [10**(digits-1), 10**digits)",
    "         LR    8,4",
    "         SLL   8,3",
    "FDS40    CD    0,FPTEN(8)           m >= 10**digits?",
    "         BL    FDS50",
    "         DD    0,FPTEN+8",
    "         A     5,FPWONEW            (not LA: d may be negative)",
    "         B     FDS40",
    "FDS50    CD    0,FPTEN-8(8)         m < 10**(digits-1)?",
    "         BNL   FDS60",
    "         MD    0,FPTEN+8",
    "         BCTR  5,0",
    "         B     FDS50",
    "FDS60    LA    1,FDSP",
    "         SR    0,0",
    "         L     15,FDSAFPK",
    "         BALR  14,15               the digits as an integer, rounded",
    "         LR    8,4",
    "         SLL   8,4",
    "         LA    9,FPKPOW(8)          10**digits, packed",
    "         CP    FDSP(16),0(16,9)     rounded up to it?",
    "         BL    FDS70",
    "         LA    9,FPKPOW-16(8)       10**(digits-1)",
    "         ZAP   FDSP(16),0(16,9)     then that, one power higher",
    "         LA    5,1(5)",
    "FDS70    C     4,FDS17",
    "         BNE   FDS80",
    "         UNPK  4(15,3),FDSP+8(8)     the low fifteen digits",
    "         OI    18(3),X'F0'",
    "         ZAP   FDSQ(16),FDSP(16)",
    "         SRP   FDSQ(16),49,0         right fifteen: the top two remain",
    "         UNPK  2(2,3),FDSQ+14(2)",
    "         OI    3(3),X'F0'",
    "         B     FDS90",
    "FDS80    UNPK  2(8,3),FDSP+11(5)",
    "         OI    9(3),X'F0'",
    "FDS90    LA    8,2(4,3)             where E goes",
    "         MVI   0(8),C'E'",
    "         MVI   1(8),C' '",
    "         LTR   5,5",
    "         BNM   FDS95",
    "         MVI   1(8),C'-'",
    "         LCR   5,5",
    "FDS95    CVD   5,FDSW",
    "         UNPK  2(2,8),FDSW+6(2)",
    "         OI    3(8),X'F0'",
    "         B     FDSRET",
    "FDSZERO  LR    8,4",
    "         BCTR  8,0",
    "         EX    8,FDSZMVC            the digits all zero",
    "         LA    8,2(4,3)",
    "         MVC   0(4,8),FDSE00",
    "FDSRET   L     13,4(13)",
    "         LM    14,12,12(13)",
    "         SR    15,15",
    "         BR    14",
    "FDSZMVC  MVC   2(0,3),FDSZS         executed",
    "* FLN -- FPR0 = x > 0: FPR0 = ln x. x = m * 2**k, m in [1/sqrt2, sqrt2),",
    "*   ln m = 2 atanh((m-1)/(m+1)) by its series, plus k ln 2. Back by R10.",
    "FLN      BALR  11,0",
    "         DROP  12                   the caller's base: not for the code below",
    "         USING *,11",
    "         STD   0,FLNW",
    "         SR    5,5",
    "         IC    5,FLNW               the characteristic",
    "         N     5,FLN7F",
    "         S     5,FLN64              e: x = m * 16**e",
    "         MVI   FLNW,X'40'",
    "         LD    0,FLNW               m in [1/16, 1)",
    "         SLL   5,2                  k = 4e",
    "FLN10    CD    0,FLNHALF",
    "         BNL   FLN20",
    "         ADR   0,0",
    "         BCTR  5,0",
    "         B     FLN10",
    "FLN20    CD    0,FLNRT2              below 1/sqrt 2: double once more",
    "         BNL   FLN30",
    "         ADR   0,0",
    "         BCTR  5,0",
    "FLN30    LDR   2,0",
    "         SD    2,FPTEN              m - 1",
    "         AD    0,FPTEN              m + 1",
    "         DDR   2,0                  t",
    "         LDR   4,2",
    "         MDR   4,4                  t squared",
    "         LDR   0,2                  the sum",
    "         LDR   6,2                  the term",
    "         LA    6,3",
    "FLN40    MDR   6,4",
    "         ST    6,FLND+4",
    "         MVC   FLND(4),FPKMAG",
    "         LD    2,FLND",
    "         SD    2,FPKINT             i as a float",
    "         STD   2,FLNI",
    "         LDR   2,6",
    "         DD    2,FLNI               t**i / i",
    "         ADR   0,2",
    "         LA    6,2(6)",
    "         C     6,FLN27",
    "         BL    FLN40",
    "         ADR   0,0                  2 * sum = ln m",
    "         X     5,FPKSGN             k as a float",
    "         ST    5,FLND+4",
    "         MVC   FLND(4),FPKMAG",
    "         LD    2,FLND",
    "         SD    2,FPKBIAS",
    "         MD    2,FLNLN2",
    "         ADR   0,2                  plus k ln 2",
    "         BR    10",
    "         DROP  11",
    "* FEX -- FPR0 = y: FPR0 = e**y. y = n ln2 + r, e**r by its series, by",
    "*   2**n built directly. R15 = 4 past the format's range. Back by R10.",
    "FEX      BALR  11,0",
    "         USING *,11",
    "         CD    0,FEXMAX",
    "         BH    FEXOVF",
    "         CD    0,FEXMIN",
    "         BL    FEXZERO",
    "         LDR   2,0",
    "         DD    2,FLNLN2             q = y / ln 2",
    "         SR    7,7",
    "         LTDR  2,2",
    "         BNM   FEX10",
    "         LCDR  2,2",
    "         LA    7,1",
    "FEX10    AD    2,FLNHALF",
    "         AW    2,FPKINT",
    "         STD   2,FEXW",
    "         L     5,FEXW+4             n = |q| rounded",
    "         LTR   7,7",
    "         BZ    FEX20",
    "         LCR   5,5",
    "FEX20    LR    6,5",
    "         X     6,FPKSGN",
    "         ST    6,FEXW+4",
    "         MVC   FEXW(4),FPKMAG",
    "         LD    2,FEXW",
    "         SD    2,FPKBIAS            n as a float",
    "         MD    2,FLNLN2",
    "         SDR   0,2                  r = y - n ln 2, |r| <= ln2 / 2",
    "         LDR   4,0",
    "         LD    0,FPTEN              the sum, 1",
    "         LD    6,FPTEN              the term, 1",
    "         LA    6,1",
    "FEX30    MDR   6,4",
    "         ST    6,FEXW+4",
    "         MVC   FEXW(4),FPKMAG",
    "         LD    2,FEXW",
    "         SD    2,FPKINT             i as a float",
    "         STD   2,FEXI",
    "         DD    6,FEXI               r**i / i!",
    "         ADR   0,6",
    "         LA    6,1(6)",
    "         C     6,FEX20C",
    "         BL    FEX30",
    "         LR    6,5",
    "         SRA   6,2                  q: n = 4q + rr",
    "         LR    8,6",
    "         SLL   8,2",
    "         LR    9,5",
    "         SR    9,8                  rr",
    "         LA    8,65(6)              the characteristic: 16**(q+1)",
    "         SLL   8,24",
    "         LA    1,1",
    "         SLL   1,0(9)               2**rr",
    "         SLL   1,20                 as the first hexadecimal digit",
    "         OR    8,1",
    "         ST    8,FEXW",
    "         XC    FEXW+4(4),FEXW+4",
    "         LD    2,FEXW               2**n",
    "         MDR   0,2",
    "         SR    15,15",
    "         BR    10",
    "FEXOVF   LA    15,4",
    "         SDR   0,0",
    "         BR    10",
    "FEXZERO  SR    15,15",
    "         SDR   0,0",
    "         BR    10",
    "         DROP  11",
    "* FP10 -- R6 = k: FPR4 = 10**k, from the table in steps of eighteen.",
    "FP10     BALR  11,0",
    "         USING *,11",
    "         LD    4,FPTEN",
    "FP1010   C     6,FP18",
    "         BL    FP1020",
    "         MD    4,FPTEN+144",
    "         S     6,FP18",
    "         B     FP1010",
    "FP1020   C     6,FP18M",
    "         BH    FP1030",
    "         DD    4,FPTEN+144",
    "         A     6,FP18",
    "         B     FP1020",
    "FP1030   LTR   6,6",
    "         BZ    FP1050",
    "         BM    FP1040",
    "         SLL   6,3",
    "         MD    4,FPTEN(6)",
    "         B     FP1050",
    "FP1040   LCR   6,6",
    "         SLL   6,3",
    "         DD    4,FPTEN(6)",
    "FP1050   BR    10",
    "         DROP  11",
    "         DS    0D",
    "FPTEN    DC    D'1',D'1E1',D'1E2',D'1E3'   powers of ten, 10**0 to 10**18",
    "         DC    D'1E4',D'1E5',D'1E6',D'1E7'",
    "         DC    D'1E8',D'1E9',D'1E10',D'1E11'",
    "         DC    D'1E12',D'1E13',D'1E14',D'1E15'",
    "         DC    D'1E16',D'1E17',D'1E18'",
    "FPKMAG   DC    X'4E000000'          the unnormalized characteristic",
    "FPKSGN   DC    X'80000000'",
    "         DS    0D",
    "FPKINT   DC    X'4E00000000000000'",
    "FPKBIAS  DC    X'4E00000080000000'",
    "FPKHALF  DC    X'407FFFFFFFFFFFFF'  a half less one unit",
    "FPKNEG   DC    P'-1'",
    "FPKZERO  DC    P'0'",
    "FPWBIG   DC    D'2147483647'",
    "FPWONEW  DC    F'1'",
    "FLNHALF  DC    D'0.5'",
    "FLNRT2   DC    D'0.70710678118654752'",
    "FLNLN2   DC    D'0.69314718055994531'",
    "FLNL10   DC    D'2.3025850929940457'",
    "FLN7F    DC    F'127'",
    "FLN64    DC    F'64'",
    "FLN27    DC    F'27'",
    "FEXMAX   DC    D'174.6'",
    "FEXMIN   DC    D'-180.2'",
    "FEX20C   DC    F'20'",
    "FP18     DC    F'18'",
    "FP18M    DC    F'-18'",
    "FDS17    DC    F'17'",
    "FDSAFPK  DC    A(COBFPK)",
    "FDSE00   DC    C'E 00'",
    "FDSZS    DC    17C'0'",
    "         DS    0D",
    "FPKPOW   DC    PL16'1',PL16'10',PL16'100'     10**0 to 10**17, packed",
    "         DC    PL16'1000',PL16'10000',PL16'100000'",
    "         DC    PL16'1000000',PL16'10000000'",
    "         DC    PL16'100000000',PL16'1000000000'",
    "         DC    PL16'10000000000',PL16'100000000000'",
    "         DC    PL16'1000000000000',PL16'10000000000000'",
    "         DC    PL16'100000000000000'",
    "         DC    PL16'1000000000000000'",
    "         DC    PL16'10000000000000000'",
    "         DC    PL16'100000000000000000'",
    "FPKA     DS    2D",
    "FPKB     DS    2D",
    "FPKD     DS    D",
    "FPWW     DS    D",
    "FPWY     DS    D",
    "FDSV     DS    D",
    "FDSW     DS    D",
    "FDSP     DS    2D",
    "FDSQ     DS    2D",
    "FLNW     DS    D",
    "FLND     DS    D",
    "FLNI     DS    D",
    "FEXW     DS    D",
    "FEXI     DS    D",
    "RTSAVE20 DS    18F",
    "RTSAVE21 DS    18F",
    "RTSAVE22 DS    18F",
    "RTSAVE23 DS    18F",
    };
    asm_comment("");
    asm_comment(" the floating-point routines: packed <-> long hex float, x ** y,");
    asm_comment(" and DISPLAY's text (#40)");
    for (size_t i = 0; i < sizeof R / sizeof R[0]; i++) asm_raw(R[i]);
}

static void emit_runtime(void)
{
    asm_comment("---------------------------------------------------------------");
    asm_comment(" COBRT -- our runtime. Nothing here is from SYS1.COBLIB.");
    asm_comment(" DISPLAY reaches SYSOUT through QSAM directly, which is the");
    asm_comment(" same access-method path IKFCBL00 uses for its own file I/O.");
    asm_comment(" Not reentrant: MVS 3.8j batch does not require it.");
    asm_comment("---------------------------------------------------------------");
    asm_line("COBRT", "CSECT", "", "");
    asm_line("", "ENTRY", "COBDISP,COBTERM,COBWRL,COBDATE,COBACC,COBUPSI", "");
    asm_line("", "ENTRY", "COBADV,COBSTR,COBUNS,COBWTO,COBWTOR,COBADT,COBMVL", "");
    asm_line("", "ENTRY", "COBDCAL,COBCANC,COBNOP", "");
    if (use_float) asm_line("", "ENTRY", "COBPKF,COBFPK,COBFPW,COBFDS", "");
    asm_comment("");
    asm_comment(" COBDISP -- write one line to SYSOUT.");
    asm_comment("   R1 -> A(text), A(halfword length).  Opens SYSOUT on demand.");
    asm_comment("");
    asm_line("COBDISP", "STM", "14,12,12(13)", "");
    asm_line("", "BALR", "12,0", "");
    asm_line("", "USING", "*,12", "");
    asm_line("", "ST", "13,RTSAVE1+4", "");
    asm_line("", "LA", "11,RTSAVE1", "");
    asm_line("", "ST", "11,8(13)", "");
    asm_line("", "LR", "13,11", "");
    asm_line("", "L", "2,0(0,1)", "A(text)");
    asm_line("", "L", "3,4(0,1)", "A(length)");
    asm_line("", "LH", "4,0(0,3)", "length");
    asm_line("", "CLI", "RTOPEN,X'01'", "already open?");
    asm_line("", "BE", "COBD010", "");
    asm_line("", "OPEN", "(RTDCB,OUTPUT)", "");
    asm_line("", "MVI", "RTOPEN,X'01'", "");
    asm_line("COBD010", "MVI", "RTLINE,C' '", "ASA: single space");
    asm_line("", "MVC", "RTLINE+1(120),RTLINE", "blank the text area");
    asm_line("", "LTR", "4,4", "");
    asm_line("", "BNP", "COBD020", "empty: emit a blank line");
    asm_line("", "CH", "4,RTMAX", "");
    asm_line("", "BNH", "COBD015", "");
    asm_line("", "LH", "4,RTMAX", "truncate at line width");
    asm_line("COBD015", "BCTR", "4,0", "EX wants length-1");
    asm_line("", "EX", "4,COBDMVC", "");
    asm_line("COBD020", "PUT", "RTDCB,RTLINE", "");
    asm_line("", "L", "13,4(13)", "");
    asm_line("", "LM", "14,12,12(13)", "");
    asm_line("", "SR", "15,15", "");
    asm_line("", "BR", "14", "");
    asm_line("COBDMVC", "MVC", "RTLINE+1(0),0(2)", "executed, never fallen into");
    asm_comment("");
    asm_comment(" COBADV -- write one line of a print file, IBM's way.");
    asm_comment("");
    asm_comment("   R1 -> A(dcb), A(what PUT is given: the record, or its RDW),");
    asm_comment("         A(the record), A(halfword request),");
    asm_comment("         A(LINAGE cells) or 0, A(LINAGE-COUNTER) or 0");
    asm_comment("");
    asm_comment(" The control character is the record's own first byte, a");
    asm_comment(" machine code, exactly as IKFCBL00 writes it (RECFM=FM):");
    asm_comment(" AFTER n is immediate spacing records -- 3 lines at a time,");
    asm_comment(" X'1B', then X'13' or X'0B' -- and the line with X'01',");
    asm_comment(" write without spacing; AFTER 0 is the no-op X'03' first.");
    asm_comment(" BEFORE n is the line with write-and-space, X'09' X'11'");
    asm_comment(" X'19', and immediate spacing for any more than three.");
    asm_comment(" A channel is skip-immediate (X'8B' for 1) after, or");
    asm_comment(" write-and-skip (X'89') before. Measured on TK5.");
    asm_comment("");
    asm_comment(" The request is the line count, 999 for PAGE, 1001-1012 a");
    asm_comment(" channel, 1013 CSP, negated when the phrase was BEFORE.");
    asm_comment(" A LINAGE file's page is counted in lines; its advances are");
    asm_comment(" immediate spacing too, before the line or after it.");
    asm_line("COBADV", "STM", "14,12,12(13)", "");
    asm_line("", "BALR", "12,0", "");
    asm_line("", "USING", "*,12", "");
    asm_line("", "ST", "13,RTSAVE7+4", "");
    asm_line("", "LA", "11,RTSAVE7", "");
    asm_line("", "ST", "11,8(13)", "");
    asm_line("", "LR", "13,11", "");
    asm_line("", "L", "2,0(0,1)", "A(dcb)");
    asm_line("", "L", "3,4(0,1)", "A(what PUT writes)");
    asm_line("", "L", "4,8(0,1)", "A(the record): its first byte is the code");
    asm_line("", "L", "6,12(0,1)", "A(request)");
    asm_line("", "L", "10,16(0,1)", "A(LINAGE cells), or 0");
    asm_line("", "L", "11,20(0,1)", "A(LINAGE-COUNTER), or 0");
    asm_line("", "LH", "8,0(0,6)", "the request");
    asm_line("", "LTR", "10,10", "a LINAGE file?");
    asm_line("", "BNZ", "ADV400", "");
    /* No LINAGE: IBM's codes, straight from the request. */
    asm_line("", "SR", "7,7", "R7: END-OF-PAGE, never, without LINAGE");
    asm_line("", "LTR", "8,8", "");
    asm_line("", "BM", "ADV100", "BEFORE");
    asm_line("", "CH", "8,ADVCSP", "");
    asm_line("", "BE", "ADV020", "CSP: no spacing");
    asm_line("", "CH", "8,ADVPAGE", "");
    asm_line("", "BL", "ADV010", "");
    asm_line("", "BAL", "14,ADVSKIPI", "AFTER a channel: skip first");
    asm_line("", "B", "ADV030", "");
    asm_line("ADV010", "LTR", "9,8", "AFTER n lines");
    asm_line("", "BZ", "ADV020", "");
    asm_line("", "BAL", "14,ADVSPI", "the spacing, immediate");
    asm_line("", "B", "ADV030", "");
    asm_line("ADV020", "MVI", "0(4),X'03'", "AFTER 0: a no-op first");
    asm_line("", "PUT", "(2),(3)", "");
    asm_line("ADV030", "MVI", "0(4),X'01'", "then write, no spacing");
    asm_line("", "PUT", "(2),(3)", "the line itself");
    asm_line("", "B", "ADV900", "");
    asm_line("ADV100", "LCR", "8,8", "BEFORE: a positive request");
    asm_line("", "CH", "8,ADVCSP", "");
    asm_line("", "BE", "ADV120", "CSP: write without spacing");
    asm_line("", "CH", "8,ADVPAGE", "");
    asm_line("", "BL", "ADV110", "");
    asm_line("", "LA", "9,ADVSKIPW", "BEFORE a channel: write and skip");
    asm_line("", "BAL", "14,ADVCHAN", "");
    asm_line("", "PUT", "(2),(3)", "");
    asm_line("", "B", "ADV900", "");
    asm_line("ADV110", "LTR", "9,8", "");
    asm_line("", "BNZ", "ADV130", "");
    asm_line("ADV120", "MVI", "0(4),X'01'", "BEFORE 0: write, no spacing");
    asm_line("", "PUT", "(2),(3)", "");
    asm_line("", "B", "ADV900", "");
    asm_line("ADV130", "CH", "9,ADVTHREE", "the line carries up to three");
    asm_line("", "BNH", "ADV140", "");
    asm_line("", "LH", "9,ADVTHREE", "");
    asm_line("ADV140", "IC", "0,ADVWSP(9)", "write and space 1, 2 or 3");
    asm_line("", "STC", "0,0(0,4)", "");
    asm_line("", "PUT", "(2),(3)", "the line itself");
    asm_line("", "SR", "8,9", "what is left beyond three");
    asm_line("", "LTR", "9,8", "");
    asm_line("", "BZ", "ADV900", "");
    asm_line("", "BAL", "14,ADVSPI", "the rest, immediate");
    asm_line("", "B", "ADV900", "");
    /* LINAGE. The cells at R10 are this page's LINAGE, FOOTING, TOP and
     * BOTTOM, the next page's four, and the top margin the first page still
     * has to have. AFTER advances and then writes; BEFORE writes and then
     * advances, in the same WRITE (rule 9 on IV-35). R7 is END-OF-PAGE: the
     * PUTs clobber R15, so it moves there only at the end. */
    asm_line("ADV400", "SR", "7,7", "no END-OF-PAGE yet");
    asm_line("", "LTR", "8,8", "BEFORE is the negative side");
    asm_line("", "BM", "ADV500", "");
    asm_line("", "BAL", "14,ADVLIN", "AFTER: advance");
    asm_line("", "MVI", "0(4),X'01'", "then the line: write, no spacing");
    asm_line("", "PUT", "(2),(3)", "");
    asm_line("", "B", "ADV900", "");
    asm_line("ADV500", "LH", "9,16(0,10)", "a first page's top margin");
    asm_line("", "XC", "16(2,10),16(10)", "");
    asm_line("", "LTR", "9,9", "");
    asm_line("", "BZ", "ADV510", "");
    asm_line("", "BAL", "14,ADVSPI", "");
    asm_line("ADV510", "MVI", "0(4),X'01'", "BEFORE: the line");
    asm_line("", "PUT", "(2),(3)", "");
    asm_line("", "LCR", "8,8", "back to a positive request");
    asm_line("", "CH", "8,ADVCSP", "BEFORE 0, or CSP?");
    asm_line("", "BE", "ADV900", "");
    asm_line("", "BAL", "14,ADVLIN", "then advance");
    asm_line("", "B", "ADV900", "");
    /* Advance R8 lines on the logical page. A skip of any kind goes to the
     * first line of the next page's body; a count that would run past the
     * body does the same, and is END-OF-PAGE, FOOTING or none; otherwise the
     * counter goes up by the count, and END-OF-PAGE is its reaching FOOTING
     * (rule 11 on IV-36). */
    asm_line("ADVLIN", "ST", "14,ADVR14L", "");
    asm_line("", "CH", "8,ADVPAGE", "a skip?");
    asm_line("", "BNL", "ADV560", "");
    asm_line("", "LH", "14,0(0,11)", "LINAGE-COUNTER");
    asm_line("", "AR", "14,8", "");
    asm_line("", "CH", "14,0(0,10)", "past the body?");
    asm_line("", "BH", "ADV555", "");
    asm_line("", "STH", "14,0(0,11)", "");
    asm_line("", "LH", "9,16(0,10)", "a first page's top margin");
    asm_line("", "AR", "9,8", "and the lines asked for");
    asm_line("", "LH", "0,2(0,10)", "FOOTING");
    asm_line("", "LTR", "0,0", "");
    asm_line("", "BZ", "ADV570", "none: no END-OF-PAGE short of the page");
    asm_line("", "CR", "14,0", "");
    asm_line("", "BL", "ADV570", "");
    asm_line("", "LA", "7,1", "END-OF-PAGE");
    asm_line("", "B", "ADV570", "");
    asm_line("ADV555", "LA", "7,1", "page overflow: END-OF-PAGE");
    asm_line("ADV560", "LH", "14,ADVONE", "");
    asm_line("", "STH", "14,0(0,11)", "counter back to 1");
    asm_line("", "MVC", "0(8,10),8(10)", "the next page's sizes");
    asm_line("", "LH", "8,ADVPAGE", "a new page");
    asm_line("", "BAL", "14,ADVSKIPI", "skip to it now");
    asm_line("", "LH", "9,4(0,10)", "then LINES AT TOP");
    asm_line("ADV570", "XC", "16(2,10),16(10)", "");
    asm_line("", "LTR", "9,9", "");
    asm_line("", "BNP", "ADV580", "");
    asm_line("", "BAL", "14,ADVSPI", "the spacing, immediate");
    asm_line("ADV580", "L", "14,ADVR14L", "");
    asm_line("", "BR", "14", "");
    asm_line("ADV900", "L", "13,4(13)", "");
    asm_line("", "ST", "7,16(13)", "END-OF-PAGE, into R15's slot for the LM");
    asm_line("", "LM", "14,12,12(13)", "");
    asm_line("", "BR", "14", "");
    /* Immediate spacing: R9 lines, three at a time and then the rest. R14
     * is the return; PUT is free to use R14 itself, so it is kept in ADVR14. */
    asm_line("ADVSPI", "ST", "14,ADVR14", "");
    asm_line("ADVSP1", "CH", "9,ADVTHREE", "");
    asm_line("", "BNH", "ADVSP2", "");
    asm_line("", "MVI", "0(4),X'1B'", "space 3 lines, immediate");
    asm_line("", "PUT", "(2),(3)", "");
    asm_line("", "SH", "9,ADVTHREE", "");
    asm_line("", "B", "ADVSP1", "");
    asm_line("ADVSP2", "IC", "0,ADVISP(9)", "space 1, 2 or 3, immediate");
    asm_line("", "STC", "0,0(0,4)", "");
    asm_line("", "PUT", "(2),(3)", "");
    asm_line("", "L", "14,ADVR14", "");
    asm_line("", "BR", "14", "");
    /* Skip immediate: R8 is 999 for a page, 1001-1012 for a channel. */
    asm_line("ADVSKIPI", "ST", "14,ADVR14", "");
    asm_line("", "LA", "9,ADVSKIP", "");
    asm_line("", "BAL", "14,ADVCHAN", "");
    asm_line("", "PUT", "(2),(3)", "");
    asm_line("", "L", "14,ADVR14", "");
    asm_line("", "BR", "14", "");
    /* The channel's code from the table at R9 into the record's first byte:
     * 999 is channel 1. */
    asm_line("ADVCHAN", "LR", "0,8", "");
    asm_line("", "CH", "0,ADVPAGE", "");
    asm_line("", "BNE", "ADVCH1", "");
    asm_line("", "LH", "0,ADVCHOF", "PAGE is channel 1");
    asm_line("ADVCH1", "SH", "0,ADVCHOF", "0 for channel 1");
    asm_line("", "AR", "9,0", "");
    asm_line("", "MVC", "0(1,4),0(9)", "");
    asm_line("", "BR", "14", "");
    asm_line("ADVSKIP", "DC", "X'8B939BA3ABB3BBC3CBD3DBE3'", "skip to channel 1-12, immediate");
    asm_line("ADVSKIPW", "DC", "X'899199A1A9B1B9C1C9D1D9E1'", "write, then skip to channel 1-12");
    asm_line("ADVWSP", "DC", "X'01091119'", "write, then space 0-3");
    asm_line("ADVISP", "DC", "X'030B131B'", "space 0-3, immediate");
    asm_line("ADVCHOF", "DC", "H'1001'", "");
    asm_line("ADVCSP", "DC", "H'1013'", "");
    asm_line("ADVONE", "DC", "H'1'", "");
    asm_line("ADVPAGE", "DC", "H'999'", "the page-skip request");
    asm_line("ADVTHREE", "DC", "H'3'", "");
    asm_line("ADVR14", "DS", "F", "");
    asm_line("ADVR14L", "DS", "F", "");
    asm_line("RTSAVE7", "DS", "18F", "");
    asm_comment("");
    asm_comment(" COBUPSI -- set the eight switches from the EXEC PARM.");
    asm_comment("");
    asm_comment(" PARM='/UPSI(10100000)' is the form IBM's later compilers");
    asm_comment(" take, and the one the runtime looks for: the literal UPSI");
    asm_comment(" anywhere in the parameter text, then the next eight 0 or 1");
    asm_comment(" characters, leftmost being UPSI-0. Anything else leaves all");
    asm_comment(" eight off, which is the documented default.");
    asm_line("COBUPSI", "STM", "14,12,12(13)", "");
    asm_line("", "BALR", "12,0", "");
    asm_line("", "USING", "*,12", "");
    asm_line("", "ST", "13,RTSAVE6+4", "");
    asm_line("", "LA", "11,RTSAVE6", "");
    asm_line("", "ST", "11,8(13)", "");
    asm_line("", "LR", "13,11", "");
    asm_line("", "L", "2,0(0,1)", "A(parameter text)");
    asm_line("", "LA", "2,0(0,2)", "drop the end-of-list bit");
    asm_line("", "XC", "RTUPSI,RTUPSI", "all off unless the PARM says otherwise");
    asm_line("", "LH", "3,0(0,2)", "its length");
    asm_line("", "LA", "4,2(0,2)", "the text itself");
    asm_line("", "CH", "3,UPSIMIN", "room for UPSI and eight digits?");
    asm_line("", "BL", "UPSX", "");
    asm_line("", "SH", "3,UPSIMIN", "");
    asm_line("", "LA", "3,1(3)", "positions worth trying");
    asm_line("UPS10", "CLC", "0(4,4),UPSITAG", "");
    asm_line("", "BE", "UPS15", "");
    asm_line("", "LA", "4,1(4)", "");
    asm_line("", "BCT", "3,UPS10", "");
    asm_line("", "B", "UPSX", "no UPSI in the parameter");
    asm_line("UPS15", "LA", "4,4(4)", "past the tag");
    asm_line("", "CLI", "0(4),C'0'", "");
    asm_line("", "BE", "UPS20", "");
    asm_line("", "CLI", "0(4),C'1'", "");
    asm_line("", "BE", "UPS20", "");
    asm_line("", "LA", "4,1(4)", "skip a ( or an =");
    asm_line("UPS20", "SR", "5,5", "the byte being built");
    asm_line("", "LA", "6,8", "eight of them");
    asm_line("UPS30", "SLL", "5,1", "");
    asm_line("", "CLI", "0(4),C'1'", "");
    asm_line("", "BNE", "UPS40", "");
    asm_line("", "LA", "5,1(5)", "");
    asm_line("UPS40", "LA", "4,1(4)", "");
    asm_line("", "BCT", "6,UPS30", "");
    asm_line("", "ST", "5,RTUPSI", "the byte, for the caller to store");
    /* The byte goes back in R15, and it has to be put in the caller's save
     * area *before* the LM: the LM restores R12 too, and R12 is the base this
     * routine's own constants are addressed through. Loading it afterwards
     * reads RTUPSI through the caller's R12. */
    asm_line("UPSX", "L", "13,4(13)", "");
    asm_line("", "L", "15,RTUPSI", "the byte, while R12 is still ours");
    asm_line("", "ST", "15,16(13)", "into the save area's R15 slot");
    asm_line("", "LM", "14,12,12(13)", "");
    asm_line("", "BR", "14", "");
    asm_comment("");
    asm_comment(" COBACC -- one transfer from SYSIN into the caller's item.");
    asm_comment("");
    asm_comment(" General rule 2 on II-53 leaves the size of a transfer to the");
    asm_comment(" implementor: here it is one 80-column record. A read past");
    asm_comment(" the last card leaves the item as it was, which is what");
    asm_comment(" IKFCBL00 does (measured on TK5): a program can MOVE a value");
    asm_comment(" to it first and test for that value after.");
    asm_comment("");
    asm_comment(" Parameter list: A(item), A(halfword length).");
    asm_line("COBACC", "STM", "14,12,12(13)", "");
    asm_line("", "BALR", "12,0", "");
    asm_line("", "USING", "*,12", "");
    asm_line("", "ST", "13,RTSAVE5+4", "");
    asm_line("", "LA", "11,RTSAVE5", "");
    asm_line("", "ST", "11,8(13)", "");
    asm_line("", "LR", "13,11", "");
    asm_line("", "L", "2,0(0,1)", "A(item)");
    asm_line("", "L", "3,4(0,1)", "A(length)");
    asm_line("", "LH", "4,0(0,3)", "length still to fill");
    /* Level 2 lifts the one-transfer rule: an item wider than a card is
     * filled from as many cards as it takes, eighty bytes at a time. */
    asm_line("COBA005", "LTR", "4,4", "");
    asm_line("", "BNP", "COBA040", "filled");
    asm_line("", "MVI", "ACCBUF,C' '", "");
    asm_line("", "MVC", "ACCBUF+1(255),ACCBUF", "blank the buffer");
    asm_line("", "CLI", "ACCEOFF,X'01'", "already at end of file?");
    asm_line("", "BE", "COBA040", "then the item is left alone");
    asm_line("", "CLI", "ACCOPEN,X'01'", "already open?");
    asm_line("", "BE", "COBA010", "");
    asm_line("", "OPEN", "(ACCDCB,INPUT)", "");
    asm_line("", "MVI", "ACCOPEN,X'01'", "");
    asm_line("COBA010", "LA", "1,COBA030", "");
    asm_line("", "STCM", "1,7,ACCDCB+33", "into DCBEODAD");
    asm_line("", "GET", "ACCDCB,ACCBUF", "one card");
    asm_line("", "B", "COBA020", "");
    asm_line("COBA030", "MVI", "ACCEOFF,X'01'", "end of file");
    asm_line("", "B", "COBA040", "the item is left alone");
    asm_line("COBA020", "LR", "5,4", "");
    asm_line("", "CH", "5,ACCCARD", "");
    asm_line("", "BNH", "COBA035", "");
    asm_line("", "LH", "5,ACCCARD", "one card's worth");
    asm_line("COBA035", "BCTR", "5,0", "EX wants length-1");
    asm_line("", "EX", "5,COBAMVC", "");
    asm_line("", "LA", "2,1(5,2)", "past what was stored");
    asm_line("", "LA", "5,1(5)", "");
    asm_line("", "SR", "4,5", "");
    asm_line("", "B", "COBA005", "");
    asm_line("COBA040", "L", "13,4(13)", "");
    asm_line("", "LM", "14,12,12(13)", "");
    asm_line("", "SR", "15,15", "");
    asm_line("", "BR", "14", "");
    asm_line("COBAMVC", "MVC", "0(0,2),ACCBUF", "patched by EX");
    asm_line("ACCCARD", "DC", "H'80'", "a card");
    asm_comment("");
    asm_comment(" COBTERM -- close SYSOUT if COBDISP ever opened it.");
    asm_comment("");
    asm_line("COBTERM", "STM", "14,12,12(13)", "");
    asm_line("", "BALR", "12,0", "");
    asm_line("", "USING", "*,12", "");
    asm_line("", "ST", "13,RTSAVE2+4", "");
    asm_line("", "LA", "11,RTSAVE2", "");
    asm_line("", "ST", "11,8(13)", "");
    asm_line("", "LR", "13,11", "");
    asm_line("", "CLI", "ACCOPEN,X'01'", "");
    asm_line("", "BNE", "COBT005", "");
    asm_line("", "CLOSE", "(ACCDCB)", "");
    asm_line("", "MVI", "ACCOPEN,X'00'", "");
    asm_line("COBT005", "CLI", "RTOPEN,X'01'", "");
    asm_line("", "BNE", "COBT010", "");
    asm_line("", "CLOSE", "(RTDCB)", "");
    asm_line("", "MVI", "RTOPEN,X'00'", "");
    asm_line("COBT010", "L", "13,4(13)", "");
    asm_line("", "LM", "14,12,12(13)", "");
    asm_line("", "SR", "15,15", "");
    asm_line("", "BR", "14", "");
    asm_comment("");
    asm_comment(" COBDATE -- fill an 8-byte field with MM/DD/YY.");
    asm_comment("   R1 -> the field.  TIME DEC hands back the date as packed");
    asm_comment("   00YYDDDF, which is Julian, so the day of year has to be");
    asm_comment("   walked into a month and a day.");
    asm_comment("");
    asm_line("COBDATE", "STM", "14,12,12(13)", "");
    asm_line("", "BALR", "12,0", "");
    asm_line("", "USING", "*,12", "");
    asm_line("", "ST", "13,RTSAVE4+4", "");
    asm_line("", "LA", "11,RTSAVE4", "");
    asm_line("", "ST", "11,8(13)", "");
    asm_line("", "LR", "13,11", "");
    asm_line("", "LR", "2,1", "the field, before TIME takes R1");
    asm_line("", "TIME", "DEC", "R0 = HHMMSSth, R1 = 00YYDDDF");
    asm_line("", "ST", "1,DTPACK", "");
    asm_line("", "UNPK", "DTZONE(7),DTPACK(4)", "'00YYDDD'");
    asm_line("", "OI", "DTZONE+6,X'F0'", "");
    asm_line("", "PACK", "DTDW(8),DTZONE+4(3)", "");
    asm_line("", "CVB", "3,DTDW", "day of the year");
    asm_line("", "PACK", "DTDW(8),DTZONE+2(2)", "");
    asm_line("", "CVB", "4,DTDW", "the year");
    asm_line("", "N", "4,DTF3", "zero if a leap year -- 1901-2099, so");
    asm_comment("                             mod 4 is the whole rule");
    asm_line("", "LA", "5,1", "month");
    asm_line("", "LA", "6,DTMON", "");
    asm_line("DT010", "SR", "7,7", "");
    asm_line("", "IC", "7,0(0,6)", "days in this month");
    asm_line("", "CH", "5,DTH2", "February?");
    asm_line("", "BNE", "DT020", "");
    asm_line("", "LTR", "4,4", "");
    asm_line("", "BNZ", "DT020", "");
    asm_line("", "LA", "7,1(0,7)", "29 this year");
    asm_line("DT020", "CR", "3,7", "");
    asm_line("", "BNH", "DT030", "the day falls in this month");
    asm_line("", "SR", "3,7", "");
    asm_line("", "LA", "5,1(0,5)", "");
    asm_line("", "LA", "6,1(0,6)", "");
    asm_line("", "B", "DT010", "");
    asm_line("DT030", "CVD", "5,DTDW", "");
    asm_line("", "UNPK", "0(2,2),DTDW+6(2)", "MM");
    asm_line("", "OI", "1(2),X'F0'", "");
    asm_line("", "MVI", "2(2),C'/'", "");
    asm_line("", "CVD", "3,DTDW", "");
    asm_line("", "UNPK", "3(2,2),DTDW+6(2)", "DD");
    asm_line("", "OI", "4(2),X'F0'", "");
    asm_line("", "MVI", "5(2),C'/'", "");
    asm_line("", "MVC", "6(2,2),DTZONE+2", "YY, already zoned");
    asm_line("", "L", "13,4(13)", "");
    asm_line("", "LM", "14,12,12(13)", "");
    asm_line("", "SR", "15,15", "");
    asm_line("", "BR", "14", "");
    asm_line("DTMON", "DC", "AL1(31,28,31,30,31,30,31,31,30,31,30,31)", "");
    asm_line("DTF3", "DC", "F'3'", "");
    asm_line("DTH2", "DC", "H'2'", "");
    asm_line("DTPACK", "DS", "F", "");
    asm_line("DTZONE", "DS", "CL8", "");
    asm_line("DTDW", "DS", "D", "");
    asm_line("RTSAVE4", "DS", "18F", "");
    asm_comment("");
    asm_comment(" COBWRL -- position the paper and write one report line.");
    asm_comment("   R1 -> A(dcb), A(physical line), A(target line), A(buffer),");
    asm_comment("         A(pending carriage control), A(LINE-COUNTER)");
    asm_comment(" The physical line is where the paper is; LINE-COUNTER is the");
    asm_comment(" standard's register, which NEXT GROUP moves without moving");
    asm_comment(" paper. Both end at the line printed. A pending eject rides on");
    asm_comment(" the line itself when the target is line 1; otherwise a blank");
    asm_comment(" line ejects first, so the spacing blanks land on the new page.");
    asm_comment("");
    asm_line("COBWRL", "STM", "14,12,12(13)", "");
    asm_line("", "BALR", "12,0", "");
    asm_line("", "USING", "*,12", "");
    asm_line("", "ST", "13,RTSAVE3+4", "");
    asm_line("", "LA", "11,RTSAVE3", "");
    asm_line("", "ST", "11,8(13)", "");
    asm_line("", "LR", "13,11", "");
    asm_line("", "L", "2,0(0,1)", "A(dcb)");
    asm_line("", "L", "3,4(0,1)", "A(physical line)");
    asm_line("", "L", "4,8(0,1)", "A(target line)");
    asm_line("", "L", "5,12(0,1)", "A(buffer)");
    asm_line("", "L", "9,16(0,1)", "A(pending control)");
    asm_line("", "L", "10,20(0,1)", "A(LINE-COUNTER)");
    asm_line("", "L", "11,24(0,1)", "A(this report's blank line)");
    asm_line("", "L", "6,0(0,3)", "the physical line");
    asm_line("", "L", "7,0(0,4)", "the target");
    asm_line("", "MVI", "0(5),C' '", "single space unless told otherwise");
    asm_line("", "CLI", "0(9),C'1'", "an eject pending?");
    asm_line("", "BNE", "COBW010", "");
    asm_line("", "MVI", "0(9),C' '", "once");
    asm_line("", "CH", "7,RWONE", "to line 1?");
    asm_line("", "BNE", "COBW005", "");
    asm_line("", "MVI", "0(5),C'1'", "the line itself ejects");
    asm_line("", "SR", "6,6", "");
    asm_line("", "B", "COBW020", "");
    asm_line("COBW005", "MVI", "0(11),C'1'", "the blank line ejects");
    asm_line("", "PUT", "(2),(11)", "a blank line at the top of a new page");
    asm_line("", "MVI", "0(11),C' '", "");
    asm_line("", "LA", "6,1", "");
    asm_line("COBW010", "CR", "7,6", "a target behind the paper?");
    asm_line("", "BH", "COBW012", "");
    asm_line("", "BL", "COBW011", "");
    asm_line("", "MVI", "0(5),C'+'", "LINE PLUS 0: over the line just printed");
    asm_line("", "B", "COBW020", "");
    asm_line("COBW011", "LA", "7,1(0,6)", "then the next line");
    asm_line("COBW012", "LA", "8,1(0,6)", "");
    asm_line("", "CR", "8,7", "already at the line before the target?");
    asm_line("", "BNL", "COBW020", "");
    asm_line("", "PUT", "(2),(11)", "skip a line");
    asm_line("", "LA", "6,1(0,6)", "");
    asm_line("", "B", "COBW012", "");
    asm_line("COBW020", "PUT", "(2),(5)", "");
    asm_line("", "ST", "7,0(0,3)", "the paper is at the line just printed");
    asm_line("", "ST", "7,0(0,10)", "and so is LINE-COUNTER");
    asm_line("", "L", "13,4(13)", "");
    asm_line("", "LM", "14,12,12(13)", "");
    asm_line("", "SR", "15,15", "");
    asm_line("", "BR", "14", "");
    asm_line("RWONE", "DC", "H'1'", "");
    asm_line("RTBLNK", "DC", "CL133' '", "a blank line, ASA single space");
    asm_line("RTSAVE3", "DS", "18F", "");
    asm_line("RTOPEN", "DC", "X'00'", "");
    asm_line("RTMAX", "DC", "H'120'", "");
    asm_line("RTLINE", "DC", "CL121' '", "ASA byte + 120 columns");
    asm_line("RTSAVE1", "DS", "18F", "");
    asm_line("RTSAVE2", "DS", "18F", "");
    asm_line("RTSAVE5", "DS", "18F", "");
    asm_line("RTSAVE6", "DS", "18F", "");
    asm_line("RTUPSI", "DS", "F", "");
    asm_line("UPSITAG", "DC", "C'UPSI'", "");
    asm_line("UPSIMIN", "DC", "H'12'", "UPSI, a bracket, eight digits");
    asm_line("ACCOPEN", "DC", "X'00'", "");
    asm_line("ACCEOFF", "DC", "X'00'", "");
    asm_line("ACCBUF", "DC", "CL256' '", "one card from SYSIN, blank padded");
    asm_line("ACCMAX", "DC", "H'256'", "");
    asm_cont("ACCDCB   DCB   DDNAME=SYSIN,DSORG=PS,MACRF=(GM),",
             "EODAD=0");
    asm_cont("RTDCB    DCB   DDNAME=SYSOUT,DSORG=PS,MACRF=(PM),RECFM=FBA,",
             "LRECL=121,BLKSIZE=121");
    /* The routines added for level 2 -- STRING and UNSTRING, the console
     * forms, DATE/DAY/TIME, the any-length move -- come after the shared
     * data rather than before it. Each has its own base register and its
     * own data, so nothing they add pushes RTDCB or the buffers out of
     * reach of the routines that were here first, which is what happened
     * once the CSECT passed 4K. */
    emit_string_runtime();
    if (use_float) emit_float_runtime();
    asm_comment("");
    asm_comment(" COBNOP -- a statement names a file that is not open. R1 -> its");
    asm_comment(" ddname. Says so on the console and in the job log, and ends.");
    asm_line("COBNOP", "BALR", "12,0", "");
    asm_line("", "USING", "*,12", "");
    asm_line("", "MVC", "NOPDD(8),0(1)", "");
    asm_line("", "WTO", "MF=(E,NOPWTO)", "");
    asm_line("", "ABEND", "35", "");
    asm_line("", "DROP", "12", "");
    asm_line("NOPWTO", "DC", "0F'0',AL2(NOPEND-NOPWTO),XL2'8000'", "");
    asm_line("", "DC", "C'COBC370: FILE IS NOT OPEN, DD '", "");
    asm_line("NOPDD", "DC", "CL8' '", "");
    asm_line("NOPEND", "DC", "AL2(0,32)", "descriptor and routing codes: 11");
    asm_comment("");
    asm_comment(" COBWTO -- DISPLAY UPON CONSOLE. R1 -> A(text), A(halfword length).");
    asm_comment(" The text goes into a WTO list whose length halfword is set");
    asm_comment(" from the parameter; MVS caps a line at what it will show.");
    asm_line("COBWTO", "STM", "14,12,12(13)", "");
    asm_line("", "BALR", "12,0", "");
    asm_line("", "USING", "*,12", "");
    asm_line("", "ST", "13,RTSAVE10+4", "");
    asm_line("", "LA", "11,RTSAVE10", "");
    asm_line("", "ST", "11,8(13)", "");
    asm_line("", "LR", "13,11", "");
    asm_line("", "L", "2,0(0,1)", "A(text)");
    asm_line("", "L", "3,4(0,1)", "A(length)");
    asm_line("", "LH", "4,0(0,3)", "");
    asm_line("", "CH", "4,WTOMAX", "");
    asm_line("", "BNH", "WTO010", "");
    asm_line("", "LH", "4,WTOMAX", "");
    asm_line("WTO010", "MVI", "WTOTXT,C' '", "");
    asm_line("", "MVC", "WTOTXT+1(119),WTOTXT", "");
    asm_line("", "LTR", "4,4", "");
    asm_line("", "BNP", "WTO020", "");
    asm_line("", "BCTR", "4,0", "");
    asm_line("", "EX", "4,WTOMVC", "");
    asm_line("", "LA", "4,1(4)", "");
    asm_line("WTO020", "LA", "4,4(4)", "plus the header");
    asm_line("", "STH", "4,WTOLST", "");
    asm_line("", "WTO", "MF=(E,WTOLST)", "");
    asm_line("", "L", "13,4(13)", "");
    asm_line("", "LM", "14,12,12(13)", "");
    asm_line("", "SR", "15,15", "");
    asm_line("", "BR", "14", "");
    asm_line("WTOMVC", "MVC", "WTOTXT(0),0(2)", "executed");
    asm_line("WTOMAX", "DC", "H'120'", "");
    asm_line("WTOLST", "DC", "AL2(124),AL2(0)", "length, MCS flags");
    asm_line("WTOTXT", "DC", "CL120' '", "");
    asm_line("RTSAVE10", "DS", "18F", "");
    asm_comment("");
    asm_comment(" COBWTOR -- ACCEPT FROM CONSOLE. R1 -> A(item), A(halfword length).");
    asm_comment(" A WTOR asks the operator, the task waits on its ECB, and the");
    asm_comment(" reply is moved to the item space padded. One line only.");
    asm_line("COBWTOR", "STM", "14,12,12(13)", "");
    asm_line("", "BALR", "12,0", "");
    asm_line("", "USING", "*,12", "");
    asm_line("", "ST", "13,RTSAVE11+4", "");
    asm_line("", "LA", "11,RTSAVE11", "");
    asm_line("", "ST", "11,8(13)", "");
    asm_line("", "LR", "13,11", "");
    asm_line("", "L", "2,0(0,1)", "A(item)");
    asm_line("", "L", "3,4(0,1)", "A(length)");
    asm_line("", "LH", "4,0(0,3)", "");
    asm_line("", "MVI", "WTORRPL,C' '", "");
    asm_line("", "MVC", "WTORRPL+1(119),WTORRPL", "");
    asm_line("", "XC", "WTORECB,WTORECB", "");
    asm_line("", "WTOR", "'COBC370: ACCEPT FROM CONSOLE',WTORRPL,120,WTORECB", "");
    asm_line("", "WAIT", "ECB=WTORECB", "");
    asm_line("", "LTR", "4,4", "");
    asm_line("", "BNP", "WTOR20", "");
    asm_line("", "CH", "4,WTORMAX", "");
    asm_line("", "BNH", "WTOR10", "");
    asm_line("", "LH", "4,WTORMAX", "");
    asm_line("WTOR10", "BCTR", "4,0", "");
    asm_line("", "EX", "4,WTORMVC", "");
    asm_line("WTOR20", "L", "13,4(13)", "");
    asm_line("", "LM", "14,12,12(13)", "");
    asm_line("", "SR", "15,15", "");
    asm_line("", "BR", "14", "");
    asm_line("WTORMVC", "MVC", "0(0,2),WTORRPL", "executed");
    asm_line("WTORMAX", "DC", "H'120'", "");
    asm_line("WTORECB", "DC", "F'0'", "");
    asm_line("WTORRPL", "DC", "CL120' '", "");
    asm_line("RTSAVE11", "DS", "18F", "");
    asm_comment("");
    asm_comment(" COBADT -- ACCEPT FROM DATE, DAY or TIME. R1 -> A(area), A(halfword");
    asm_comment(" kind: 1 DATE, 2 DAY, 3 TIME). Writes YYMMDD, YYDDD or HHMMSSth as");
    asm_comment(" zoned digits into the area. DATE borrows COBDATE's month walk.");
    asm_line("COBADT", "STM", "14,12,12(13)", "");
    asm_line("", "BALR", "12,0", "");
    asm_line("", "USING", "*,12", "");
    asm_line("", "ST", "13,RTSAVE12+4", "");
    asm_line("", "LA", "11,RTSAVE12", "");
    asm_line("", "ST", "11,8(13)", "");
    asm_line("", "LR", "13,11", "");
    asm_line("", "L", "2,0(0,1)", "the area");
    asm_line("", "L", "3,4(0,1)", "");
    asm_line("", "LH", "3,0(0,3)", "the kind");
    asm_line("", "CH", "3,ADTH3", "");
    asm_line("", "BE", "ADT300", "TIME");
    asm_line("", "TIME", "DEC", "R1 = 00YYDDDF");
    asm_line("", "ST", "1,ADTPK", "");
    asm_line("", "UNPK", "ADTZ(7),ADTPK(4)", "'00YYDDD'");
    asm_line("", "OI", "ADTZ+6,X'F0'", "");
    asm_line("", "CH", "3,ADTH2", "");
    asm_line("", "BE", "ADT200", "DAY");
    asm_line("", "LA", "1,ADTB", "DATE: MM/DD/YY first");
    asm_line("", "L", "15,ADTVD", "");
    asm_line("", "BALR", "14,15", "");
    asm_line("", "MVC", "0(2,2),ADTB+6", "YY");
    asm_line("", "MVC", "2(2,2),ADTB", "MM");
    asm_line("", "MVC", "4(2,2),ADTB+3", "DD");
    asm_line("", "B", "ADTX", "");
    asm_line("ADT200", "MVC", "0(5,2),ADTZ+2", "YYDDD");
    asm_line("", "B", "ADTX", "");
    asm_line("ADT300", "TIME", "DEC", "R0 = HHMMSSth");
    asm_line("", "ST", "0,ADTPK", "");
    asm_line("", "MVI", "ADTPK+4,X'0F'", "a sign nibble to unpack against");
    asm_line("", "UNPK", "ADTZ(9),ADTPK(5)", "'HHMMSSth0'");
    asm_line("", "MVC", "0(8,2),ADTZ", "");
    asm_line("ADTX", "L", "13,4(13)", "");
    asm_line("", "LM", "14,12,12(13)", "");
    asm_line("", "SR", "15,15", "");
    asm_line("", "BR", "14", "");
    asm_line("ADTVD", "DC", "A(COBDATE)", "");
    asm_line("ADTH2", "DC", "H'2'", "");
    asm_line("ADTH3", "DC", "H'3'", "");
    asm_line("ADTPK", "DS", "2F", "");
    asm_line("ADTZ", "DS", "CL9", "");
    asm_line("ADTB", "DS", "CL8", "");
    asm_line("RTSAVE12", "DS", "18F", "");
    asm_comment("");
    asm_comment(" COBDCAL -- CALL identifier. R1 -> A(8-byte name), A(parameter list).");
    asm_comment(" The task's own load list says what is loaded, so every program of");
    asm_comment(" the run unit, whatever load module it is in, calls the one copy");
    asm_comment(" of a program, until it is CANCELled. One not there is LOADed.");
    asm_comment(" The callee's return code comes back in R15. When the caller has");
    asm_comment(" ON OVERFLOW (byte 8 of the list is 1), the LOAD has an ERRET: a");
    asm_comment(" program that cannot be loaded sets byte 9 and nothing is called.");
    asm_line("COBDCAL", "STM", "14,12,12(13)", "");
    asm_line("", "BALR", "12,0", "");
    asm_line("", "USING", "*,12", "");
    asm_line("", "ST", "13,RTSAVE14+4", "");
    asm_line("", "LA", "11,RTSAVE14", "");
    asm_line("", "ST", "11,8(13)", "");
    asm_line("", "LR", "13,11", "");
    asm_line("", "LR", "7,1", "");
    asm_line("", "MVI", "9(7),X'00'", "loaded, until shown otherwise");
    asm_line("", "L", "2,0(0,1)", "the name");
    asm_line("", "L", "3,4(0,1)", "the parameter list");
    asm_line("", "BAL", "9,DCFIND", "is it loaded?");
    asm_line("", "B", "DCA030", "yes, at R15");
    asm_line("", "CLI", "8(7),X'01'", "ON OVERFLOW?");
    asm_line("", "BE", "DCA052", "");
    asm_line("", "LOAD", "EPLOC=(2)", "");
    asm_line("", "B", "DCA054", "");
    asm_line("DCA052", "LOAD", "EPLOC=(2),ERRET=DCAERR", "");
    asm_line("DCA054", "LR", "15,0", "the entry point");
    asm_line("DCA030", "LR", "1,3", "R1 -> the callee's parameters");
    asm_line("", "BALR", "14,15", "");
    asm_line("", "L", "13,4(13)", "");
    asm_line("", "ST", "15,16(13)", "the callee's return code survives the LM");
    asm_line("", "LM", "14,12,12(13)", "");
    asm_line("", "BR", "14", "");
    asm_line("DCAERR", "MVI", "9(7),X'01'", "not loaded: tell the caller");
    asm_line("", "L", "13,4(13)", "");
    asm_line("", "LM", "14,12,12(13)", "");
    asm_line("", "BR", "14", "");
    asm_comment(" Look for the name at R2 in the load list. Found: R15 is its entry");
    asm_comment(" point, back to R9. Not found: back to R9+4. Uses R4 and R5.");
    asm_line("DCFIND", "BALR", "10,0", "COBCANC comes here too: its own base");
    asm_line("", "USING", "*,10", "");
    asm_line("", "L", "4,16", "the CVT");
    asm_line("", "L", "4,0(0,4)", "");
    asm_line("", "L", "4,4(0,4)", "this task's TCB");
    asm_line("", "L", "4,36(0,4)", "TCBLLS: the load list");
    asm_line("DCF010", "LA", "4,0(0,4)", "");
    asm_line("", "LTR", "4,4", "");
    asm_line("", "BZ", "4(0,9)", "the end: not loaded");
    asm_line("", "L", "5,4(0,4)", "LLECDPT: its directory entry");
    asm_line("", "CLC", "8(8,5),0(2)", "CDNAME");
    asm_line("", "BE", "DCF020", "");
    asm_line("", "L", "4,0(0,4)", "LLECHN");
    asm_line("", "B", "DCF010", "");
    asm_line("DCF020", "L", "15,16(0,5)", "CDENTPT");
    asm_line("", "BR", "9", "");
    asm_line("", "DROP", "10", "");
    asm_line("RTSAVE14", "DS", "18F", "");
    asm_comment("");
    asm_comment(" COBCANC -- CANCEL. R1 -> A(8-byte name). A program the task has");
    asm_comment(" loaded is DELETEd; one it has not is left alone.");
    asm_line("COBCANC", "STM", "14,12,12(13)", "");
    asm_line("", "BALR", "12,0", "");
    asm_line("", "USING", "*,12", "");
    asm_line("", "ST", "13,RTSAVE15+4", "");
    asm_line("", "LA", "11,RTSAVE15", "");
    asm_line("", "ST", "11,8(13)", "");
    asm_line("", "LR", "13,11", "");
    asm_line("", "L", "2,0(0,1)", "the name");
    asm_line("", "L", "10,CANFIND", "");
    asm_line("", "BALR", "9,10", "is it loaded?");
    asm_line("", "B", "CAN020", "");
    asm_line("", "B", "CANX", "no");
    asm_line("CAN020", "DELETE", "EPLOC=(2)", "release it");
    asm_line("CANX", "L", "13,4(13)", "");
    asm_line("", "LM", "14,12,12(13)", "");
    asm_line("", "SR", "15,15", "");
    asm_line("", "BR", "14", "");
    asm_line("CANFIND", "DC", "A(DCFIND)", "");
    asm_line("RTSAVE15", "DS", "18F", "");
    asm_comment("");
    asm_comment(" COBMVL -- an alphanumeric move of any length. R1 -> A(receiver),");
    asm_comment("   A(sender), A(halfword receiver length, halfword sender length).");
    asm_comment(" The shorter of the two is moved in 256-byte pieces; a receiver");
    asm_comment(" longer than the sender is space filled after it. Serves a group");
    asm_comment(" whose length depends on an OCCURS DEPENDING ON count, and any");
    asm_comment(" move too long for one MVC.");
    asm_line("COBMVL", "STM", "14,12,12(13)", "");
    asm_line("", "BALR", "12,0", "");
    asm_line("", "USING", "*,12", "");
    asm_line("", "ST", "13,RTSAVE13+4", "");
    asm_line("", "LA", "11,RTSAVE13", "");
    asm_line("", "ST", "11,8(13)", "");
    asm_line("", "LR", "13,11", "");
    asm_line("", "L", "2,0(0,1)", "receiver");
    asm_line("", "L", "3,4(0,1)", "sender");
    asm_line("", "L", "4,8(0,1)", "");
    asm_line("", "LH", "5,0(0,4)", "receiver length");
    asm_line("", "LH", "6,2(0,4)", "sender length");
    asm_line("", "LR", "7,5", "");
    asm_line("", "CR", "7,6", "");
    asm_line("", "BNH", "MVL010", "");
    asm_line("", "LR", "7,6", "bytes to move: the shorter");
    asm_line("MVL010", "SR", "5,7", "bytes to fill afterwards");
    asm_line("MVL020", "LTR", "7,7", "");
    asm_line("", "BNP", "MVL040", "moved");
    asm_line("", "LR", "8,7", "");
    asm_line("", "CH", "8,MVL256", "");
    asm_line("", "BNH", "MVL030", "");
    asm_line("", "LH", "8,MVL256", "a piece");
    asm_line("MVL030", "BCTR", "8,0", "");
    asm_line("", "EX", "8,MVLMVC", "");
    asm_line("", "LA", "8,1(8)", "");
    asm_line("", "AR", "2,8", "");
    asm_line("", "AR", "3,8", "");
    asm_line("", "SR", "7,8", "");
    asm_line("", "B", "MVL020", "");
    asm_line("MVL040", "LTR", "5,5", "");
    asm_line("", "BNP", "MVLX", "nothing to fill");
    asm_line("", "MVI", "0(2),C' '", "");
    asm_line("", "BCTR", "5,0", "");
    asm_line("MVL050", "LTR", "5,5", "");
    asm_line("", "BNP", "MVLX", "");
    asm_line("", "LR", "8,5", "");
    asm_line("", "CH", "8,MVL256", "");
    asm_line("", "BNH", "MVL060", "");
    asm_line("", "LH", "8,MVL256", "");
    asm_line("MVL060", "BCTR", "8,0", "");
    asm_line("", "EX", "8,MVLPAD", "propagate the space");
    asm_line("", "LA", "8,1(8)", "");
    asm_line("", "AR", "2,8", "");
    asm_line("", "SR", "5,8", "");
    asm_line("", "B", "MVL050", "");
    asm_line("MVLX", "L", "13,4(13)", "");
    asm_line("", "LM", "14,12,12(13)", "");
    asm_line("", "SR", "15,15", "");
    asm_line("", "BR", "14", "");
    asm_line("MVLMVC", "MVC", "0(0,2),0(3)", "executed");
    asm_line("MVLPAD", "MVC", "1(0,2),0(2)", "executed");
    asm_line("MVL256", "DC", "H'256'", "");
    asm_line("RTSAVE13", "DS", "18F", "");
}

/* Enter a range of procedures and come back, which is what a PERFORM does and
 * what a USE procedure needs: park the return address in the range's exit
 * cell, branch to its first paragraph, and put the fall-through back
 * afterwards so the range still runs straight through when nobody performed
 * it. */
#define MAXBLOCK 8192
static int  cur_block = -1;     /* the block being emitted; -1 outside the code */
static int  nblock;
static int  local_procedure_cells;  /* a large procedure: cells beside the code */
static int  local_now;              /* and this sentence has room for them */
static long blk_start;          /* est_pc where it began */
static int  para_block[MAXPARA];/* the block a paragraph starts, -1 not yet */
static char used_pa[MAXPARA];   /* A(Pnnnn) cells wanted */
static char used_cb[MAXBLOCK];  /* A(Bnnnn) cells wanted after returning */
static char used_exit[MAXPARA];  /* shared pointers to local range exits */
static char shared_exit[MAXPARA];/* ranges whose exit cell stays in the constants region */
#define MAXSV 16384
static unsigned char used_sv[MAXSV]; /* SVnnnn: a PERFORM site's saved exit cell */

/* The inline address constants and save cells each occupy one fullword.
 * Include their worst-case alignment when deciding where a code block ends. */
static void emit_local_fullword(const char *label, const char *op, const char *value,
                                const char *comment)
{
    long before = est_pc;
    asm_line(label, op, value, comment);
    est_pc = before + 7;
}

/* A PERFORM (or a call of a USE range): the range's exit cell gets this
 * site's return address, and what it held before is kept in a cell of the
 * site's own and put back on return. That is IKFCBL00's mechanism too (its
 * VN and PSV cells), and it is what makes a common exit work -- PERFORM A
 * THRU C where B performs C: the inner PERFORM's return, then the outer's,
 * each restored in turn (#35). Restoring the fall-through address instead
 * lost the outer return. R14 is free between statements. */
/* Local range exits live at their paragraph ends, each PERFORM with its own
 * pointer nearby. A range performed from a crowded sentence keeps its cell in
 * the constants region: a pointer there would take the same fullword, and the
 * two loads more at every PERFORM could take the sentence past its 4K. */
static int exit_is_local(int range) { return local_procedure_cells && !shared_exit[range]; }

static void load_range_exit(int range, int site)
{
    char b[48];
    if (local_now && cur_block >= 0) {
        snprintf(b, sizeof b, "14,QV%04d", site);
    } else {
        snprintf(b, sizeof b, "14,XA%04d", range);
        used_exit[range] = 1;
    }
    asm_line("", "L", b, "the range exit cell address");
}

static void perform_enter(int range, int r)
{
    char b[48];
    if (r < 0 || r >= MAXSV) limit("too many PERFORM sites");
    if (local_now && cur_block >= 0) {
        char cell[16], resume[16];
        snprintf(cell, sizeof cell, "SV%04d", r);
        snprintf(resume, sizeof resume, "QS%04d", r);
        asm_line("", "B", resume, "skip the PERFORM site's exit cell");
        emit_local_fullword(cell, "DS", "F", "the PERFORM site's saved exit");
        if (exit_is_local(range)) {
            char ptr[16], addr[24];
            snprintf(ptr, sizeof ptr, "QV%04d", r);
            snprintf(addr, sizeof addr, "A(X%04d)", range);
            long before = est_pc;
            asm_line(ptr, "DC", addr, "pointer to the range's local exit");
            est_pc = before + 4;        /* contiguous with the last one */
        }
        asm_line(resume, "DS", "0H", "");
    } else used_sv[r] = 1;
    if (exit_is_local(range)) {
        load_range_exit(range, r);
        asm_line("", "L", "15,0(,14)", "what the exit cell holds");
        snprintf(b, sizeof b, "15,SV%04d", r);
    } else {
        snprintf(b, sizeof b, "14,X%04d", range);
        asm_line("", "L", b, "what the exit cell holds");
        snprintf(b, sizeof b, "14,SV%04d", r);
    }
    asm_line("", "ST", b, "kept for the return");
    snprintf(b, sizeof b, "15,R%04d", r);   asm_line("", "LA", b, "return here");
    if (exit_is_local(range)) snprintf(b, sizeof b, "15,0(,14)");
    else                       snprintf(b, sizeof b, "15,X%04d", range);
    asm_line("", "ST", b, "into the range's exit cell");
}

static void perform_return(int range, int r)
{
    char b[48];
    if (exit_is_local(range)) load_range_exit(range, r);
    snprintf(b, sizeof b, "15,SV%04d", r);  asm_line("", "L", b, "what the cell held before");
    if (exit_is_local(range)) snprintf(b, sizeof b, "15,0(,14)");
    else                       snprintf(b, sizeof b, "15,X%04d", range);
    asm_line("", "ST", b, "");
    if (use_segs) {
        snprintf(b, sizeof b, "SEGCUR,%d", gen_segno);
        asm_line("", "MVI", b, "back in the performer's segment");
    }
}

static void emit_range_end(int range)
{
    char x[16], f[16], b[24];
    snprintf(x, sizeof x, "X%04d", range);
    snprintf(f, sizeof f, "F%04d", range);
    asm_comment(" end of a PERFORM range: return through its cell");
    snprintf(b, sizeof b, "15,%s", x);
    asm_line("", "L", b, "");
    asm_line("", "BR", "15", "");
    if (exit_is_local(range)) {
        snprintf(b, sizeof b, "A(%s)", f);
        emit_local_fullword(x, "DC", b, "the range's local exit");
    }
    asm_line(f, "DS", "0H", "fall-through when not performed");
}

static int nblk_lit;            /* literals waiting for the block's end */
static long blk_lit_bytes;

static void start_block(const char *why)
{
    char lb[16], b[32];
    if (nblock >= MAXBLOCK) limit("too many code blocks");
    if (nblk_lit) die("internal: a code block began before the last one's literals");
    snprintf(lb, sizeof lb, "B%04d", nblock);
    asm_line("", "BALR", "12,0", why);
    asm_line(lb, "EQU", "*", "");
    snprintf(b, sizeof b, "%s,12", lb);
    asm_line("", "USING", b, "");
    cur_block = nblock++;
    blk_start = est_pc;
}

/* Large procedures can exceed the shared constants region with text alone, so
 * theirs is kept with the code: a block's literals, one copy of each, follow
 * the block's last instruction. How much room there is is known only there --
 * a sentence is never split, and one that all but fills a block must not be
 * pushed past the 4K by its own text -- so whatever does not fit goes to the
 * constants region after all, under the label it was given. */
#define MAXBLKLIT 1024
static struct { const char *text; int len; char label[16]; } blk_lit[MAXBLKLIT];
static struct { char label[16], str[16]; } *lit_alias;  /* QTnnnn that is Snnnn */
static int nlit_alias, cap_lit_alias;

static const char *procedure_literal(const char *text, int len, int pad)
{
    int n = len > pad ? len : pad;
    if (!local_procedure_cells || cur_block < 0 || !n || n >= MAXSCONST)
        return intern_str(text, len, pad);
    char buf[MAXSCONST];
    memcpy(buf, text, (size_t)len);
    memset(buf + len, ' ', (size_t)(n - len));
    buf[n] = 0;
    for (int i = 0; i < nblk_lit; i++)
        if (blk_lit[i].len == n && !memcmp(blk_lit[i].text, buf, (size_t)n))
            return blk_lit[i].label;
    if (nblk_lit >= MAXBLKLIT) return intern_str(text, len, pad);
    blk_lit[nblk_lit].text = pool_str(buf, n);
    blk_lit[nblk_lit].len = n;
    blk_lit_bytes += n;
    snprintf(blk_lit[nblk_lit].label, sizeof blk_lit[0].label, "QT%04d", ++genlabel);
    return blk_lit[nblk_lit++].label;
}

/* The end of a block: its literals. Called before the label the next block is
 * reached by, since the branch around them needs this block's base. */
static void end_block(int falls_through)
{
    if (!nblk_lit) return;
    char skip[16];
    int branched = 0;
    snprintf(skip, sizeof skip, "QE%04d", ++genlabel);
    for (int i = 0; i < nblk_lit; i++) {
        if (est_pc - blk_start + blk_lit[i].len + 8 > 4000) {
            if (nlit_alias == cap_lit_alias) {
                cap_lit_alias = cap_lit_alias ? 2 * cap_lit_alias : 256;
                lit_alias = realloc(lit_alias, (size_t)cap_lit_alias * sizeof *lit_alias);
                if (!lit_alias) limit("not enough storage for the literals");
            }
            snprintf(lit_alias[nlit_alias].label, sizeof lit_alias[0].label, "%s",
                     blk_lit[i].label);
            snprintf(lit_alias[nlit_alias++].str, sizeof lit_alias[0].str, "%s",
                     intern_str(blk_lit[i].text, blk_lit[i].len, blk_lit[i].len));
            continue;
        }
        if (falls_through && !branched) asm_line("", "B", skip, "around this block's literals");
        branched = 1;
        long before = est_pc;
        emit_split_dc(blk_lit[i].label, blk_lit[i].text, blk_lit[i].len, "this block's literal");
        est_pc = before + blk_lit[i].len;
    }
    if (branched) { asm_line(skip, "DS", "0H", ""); est_pc++; }
    nblk_lit = 0;
    blk_lit_bytes = 0;
}

/* Back into this block from somewhere else -- a PERFORM returning, a sort
 * exit resuming -- R12 is whatever the other code left, so reload it. Code
 * outside the blocks (the report renderers) has no block and never uses R12. */
static void reload_block(void)
{
    char b[32];
    if (cur_block < 0) return;
    if (local_now) {
        char local[16], cell[16], resume[16], value[24];
        int id = ++genlabel;
        snprintf(local, sizeof local, "QB%04d", id);
        snprintf(cell, sizeof cell, "QC%04d", id);
        snprintf(resume, sizeof resume, "QR%04d", id);
        /* The callee can leave an unrelated R12. First address the nearby
         * locator, then restore the original block base without changing CC. */
        asm_line("", "BALR", "12,0", "addressing the local block locator");
        asm_line(local, "EQU", "*", "");
        snprintf(b, sizeof b, "%s,12", local);
        asm_line("", "USING", b, "");
        snprintf(b, sizeof b, "12,%s", cell);
        asm_line("", "L", b, "this block's base again");
        snprintf(b, sizeof b, "B%04d,12", cur_block);
        asm_line("", "USING", b, "");
        asm_line("", "B", resume, "skip the local block locator");
        snprintf(value, sizeof value, "A(B%04d)", cur_block);
        emit_local_fullword(cell, "DC", value, "local block locator");
        asm_line(resume, "DS", "0H", "");
    } else {
        used_cb[cur_block] = 1;
        snprintf(b, sizeof b, "12,CB%04d", cur_block);
        asm_line("", "L", b, "this block's base again");
    }
}

/* A branch to a paragraph: direct when it is already behind us in this
 * block, through its address otherwise. */
static void branch_para(int p, const char *cmt)
{
    char b[32];
    if (cur_block >= 0 && para_block[p] == cur_block) {
        /* Its block's base, which is just past the BALR at the paragraph
         * label: R12 is already right, and the label itself sits two bytes
         * below the base, out of the USING's reach. */
        snprintf(b, sizeof b, "B%04d", para_block[p]);
        asm_line("", "B", b, cmt);
        return;
    }
    if (local_now && cur_block >= 0) {
        char cell[16], addr[24];
        snprintf(cell, sizeof cell, "QP%04d", ++genlabel);
        snprintf(b, sizeof b, "15,%s", cell);
        asm_line("", "L", b, cmt);
        asm_line("", "BR", "15", "");
        /* The unconditional branch skips the address placed after it. */
        snprintf(addr, sizeof addr, "A(P%04d)", p);
        emit_local_fullword(cell, "DC", addr, "local paragraph address");
        return;
    }
    used_pa[p] = 1;
    snprintf(b, sizeof b, "15,PA%04d", p);
    asm_line("", "L", b, cmt);
    asm_line("", "BR", "15", "");
}

/* After a CALL: the callee's R15 into RETURN-CODE. */
static void gen_call_retcode(void)
{
    char fr[96], b[128];
    const Sym *rc = syms[retcode_sym];
    need_sym_base(rc);
    field_ref_m(rc, NULL, FR_RX, 2, 6, fr, sizeof fr);
    snprintf(b, sizeof b, "15,%s", fr);
    asm_line("", "STH", b, "the callee's return code -> RETURN-CODE");
}

static void gen_call_range(int a, int b, int *nret)
{
    char r[16];
    snprintf(r,  sizeof r,  "R%04d", ++*nret);
    perform_enter(b, *nret);
    branch_para(a, "");
    asm_line(r, "DS", "0H", "");
    reload_block();
    reset_bases();
    perform_return(b, *nret);
}

/* Branch mnemonics after CP or CLC, by relation and by sense. */
static const char *br_true[]  = { "BE", "BL", "BH", "BNE", "BNH", "BNL" };
static const char *br_false[] = { "BNE", "BNL", "BNH", "BE", "BH", "BL" };


/* Can this numeric comparison be done as a byte compare? Only when both sides
 * are plain unsigned DISPLAY items of identical picture: same digit count,
 * same scale, and stored one digit per byte with no sign position, no P
 * scaling and no editing. Anything else -- a sign, COMP or COMP-3, a literal,
 * an expression, differing pictures -- takes the packed path. */
static int clc_operand(const Node *n)
{
    if (n->kind != N_SYM) return 0;
    const Sym *y = syms[n->sym];
    return !y->is_group && !y->is_alpha && !y->is_88 && !y->is_index
        && y->usage == U_DISPLAY && !y->is_signed && !y->edited
        && !y->sgn_lead && !y->sgn_sep
        && y->digits > 0 && y->elem == y->digits;
}

/* Can this numeric comparison be a CP on the operands themselves? The left
 * side a packed item; the right the same, at the same scale, or a literal no
 * finer than that scale. */
static int cp_comparable(const Node *l, const Node *r)
{
    if (l->kind != N_SYM) return 0;
    const Sym *a = syms[l->sym];
    if (a->usage != U_COMP3 || a->is_group || a->is_alpha || a->edited || var_len(a)) return 0;
    if (r->kind == N_SYM) {
        const Sym *b = syms[r->sym];
        return b->usage == U_COMP3 && !b->is_group && !b->is_alpha && !b->edited && !var_len(b)
            && b->scale == a->scale;
    }
    if (r->kind == N_LIT) { char t[64]; return packed_lit_operand(r->lit, r->litscale, a->scale, t, sizeof t); }
    return 0;
}

static int clc_comparable(const Node *l, const Node *r)
{
    if (!clc_operand(l) || !clc_operand(r)) return 0;
    const Sym *a = syms[l->sym], *b = syms[r->sym];
    /* Same digits and same scale means the two are aligned already; without
     * that the decimal points would have to be lined up first. */
    return a->digits == b->digits && a->scale == b->scale;
}

static int node_alpha(const Node *n)
{
    if (n->kind == N_STR) return 1;
    if (n->kind == N_SYM) return chars_cat(syms[n->sym]);
    return 0;
}

/* Compare the fields addressed by R2 and R4. CLCL's second length
 * carries the right-space padding byte above its 24-bit count. */
static void gen_long_char_compare(int left_length, int right_length, int repeat_right)
{
    load_int(3, left_length, "left length");
    load_int(5, right_length, "right length");
    if (repeat_right) asm_line("", "IC", "0,0(,4)", "the repeated figurative byte");
    else              asm_line("", "LA", "0,64", "EBCDIC space");
    asm_line("", "SLL", "0,24", "the pad byte above the length");
    asm_line("", "OR", "5,0", "pad the shorter item");
    asm_line("", "CLCL", "2,4", "long alphanumeric compare");
}

/* ANSI-74 II-42 compares an integer with text as if the integer
 * had been moved to a same-width alphanumeric field. A plain unsigned
 * DISPLAY integer already has those bytes. Other numeric representations
 * need a conversion before they can use this path. */
static int string_compare_field(const Node *field, const Node *other)
{
    return field->kind == N_SYM &&
        (node_alpha(field) || (node_alpha(other) && clc_operand(field)
                              && syms[field->sym]->scale == 0));
}

/* One operand or both of run-time length: CLCL, the shorter padded with
 * spaces (II-42). A figurative constant is a byte repeated, and an ALL
 * literal is written out to the item's longest and compared to its length. */
static void compare_varying(const Node *L, const Node *R, int n)
{
    char b[96], f[64];
    int rep = R->kind == N_STR && R->fig && (R->fig != FIG_ALL || R->litlen == 1);
    const char *lit = NULL;
    int rn = 0;
    if (R->kind == N_STR) {
        if (R->fig == FIG_ALL && R->litlen > 1) {
            char all[MAXTOK];
            if (n >= MAXTOK) die("ALL literal compared against an item wider than the token buffer");
            for (int k = 0; k < n; k++) all[k] = R->lit[k % R->litlen];
            all[n] = 0;
            lit = procedure_literal(all, n, n);
        } else if (R->fig == FIG_ALL) lit = procedure_literal(R->lit, 1, 1);
        else if (R->fig) lit = fig_run(R->fig);
        else { lit = procedure_literal(R->lit, R->litlen, R->litlen); rn = R->litlen; }
    } else if (!string_compare_field(R, L)) die("mixed alphanumeric and numeric comparison is not implemented yet");
    for (int k = 0; k < 2; k++) {
        const Node *x = k ? R : L;
        int reg = k ? 4 : 2;
        if (x->kind != N_SYM) {
            snprintf(b, sizeof b, "4,%s", lit); asm_line("", "LA", b, "the literal");
            if (rep) asm_line("", "SR", "5,5", "");
            else if (R->fig) asm_line("", "LR", "5,3", "as long as the item");
            else load_int(5, rn, "its length");
            continue;
        }
        const Sym *y = syms[x->sym];
        if (var_len(y) && !x->sub) gen_var_len(y, reg + 1);
        else load_int(reg + 1, x->sub ? y->elem : y->bytes, "its length");
        need_sym_base(y);
        field_ref_m(y, x->sub, FR_RX, 0, reg, f, sizeof f);
        snprintf(b, sizeof b, "%d,%s", reg, f); asm_line("", "LA", b, y->name);
    }
    if (rep) asm_line("", "IC", "0,0(,4)", "the repeated figurative byte");
    else     asm_line("", "LA", "0,64", "EBCDIC space");
    asm_line("", "SLL", "0,24", "the pad byte above the length");
    asm_line("", "OR", "5,0", "pad the shorter item");
    asm_line("", "CLCL", "2,4", "compared");
}

static void string_compare_addresses(const Sym *ls, Node *lsub, const Sym *rs, Node *rsub)
{
    char a[64], b[80];
    field_ref_m(ls, lsub, FR_RX, 0, 6, a, sizeof a);
    snprintf(b, sizeof b, "6,%s", a);
    asm_line("", "LA", b, "the left item");
    field_ref_m(rs, rsub, FR_RX, 0, 7, a, sizeof a);
    snprintf(b, sizeof b, "7,%s", a);
    asm_line("", "LA", b, "the right item");
}

static void emit_move(const Sym *d, Node *dsub, const Sym *sv, Node *ssub);

/* A signed DISPLAY integer, which II-42 lets be compared with text. */
static int signed_digits(const Node *n)
{
    if (n->kind != N_SYM || node_alpha(n)) return 0;
    const Sym *y = syms[n->sym];
    return !y->is_88 && !y->is_index && y->usage == U_DISPLAY && y->is_signed && y->scale == 0
        && y->digits > 0;
}

static void gen_cond(Cond *c, int label, int jump_if_true)
{
    char b[128], l[16];
    switch (c->kind) {
    case C_NOT:
        gen_cond(c->cl, label, !jump_if_true);
        return;
    /* A short-circuit edge can skip the right operand's base loads. At the
     * join neither predecessor's data bases can be assumed to be live. */
    case C_AND:
        if (!jump_if_true) { gen_cond(c->cl, label, 0); gen_cond(c->cr, label, 0); }
        else {
            int skip = ++genlabel;
            gen_cond(c->cl, skip, 0);
            gen_cond(c->cr, label, 1);
            snprintf(l, sizeof l, "L%04d", skip); asm_line(l, "DS", "0H", "");
            reset_bases();
        }
        return;
    case C_OR:
        if (jump_if_true) { gen_cond(c->cl, label, 1); gen_cond(c->cr, label, 1); }
        else {
            int skip = ++genlabel;
            gen_cond(c->cl, skip, 1);
            gen_cond(c->cr, label, 0);
            snprintf(l, sizeof l, "L%04d", skip); asm_line(l, "DS", "0H", "");
            reset_bases();
        }
        return;
    case C_SWITCH: {
        /* One byte holds all eight switches, leftmost digit first, so UPSI-0
         * is X'80'. TM sets the condition code from the selected bits: all
         * zero, or -- with one bit selected -- all one. */
        snprintf(b, sizeof b, "UPSIB,X'%02X'", 0x80 >> c->sw_bit);
        asm_line("", "TM", b, "the switch");
        snprintf(l, sizeof l, "L%04d", label);
        asm_line("", (jump_if_true == c->sw_on) ? "BO" : "BZ", l, "");
        return;
    }
    case C_CLASS: {
        /* TRT scans a field against a 256-byte table and stops at the first
         * byte whose function code is not zero, so a table of zeros for the
         * acceptable characters and X'FF' everywhere else makes the whole test
         * one instruction and a branch: CC=0 means every byte was acceptable.
         * TRT sets R1 and R2 when it stops; nothing is live in them here. */
        const Sym *sy = syms[c->cls_sym];
        int n = c->cls_sub ? sy->elem : sy->bytes;
        int want = jump_if_true ^ c->cls_not;   /* branch when the test holds */
        int fail = ++genlabel;
        char lf[16], f[64];
        snprintf(lf, sizeof lf, "L%04d", fail);
        snprintf(l, sizeof l, "L%04d", label);
        need_class_table(c->cls_alpha ? CLS_ALPHA : CLS_DIGIT);
        if (var_len(sy) && !c->cls_sub) {
            char ex[16];
            if (n > 256) die("a class test of an item over 256 bytes is not implemented");
            snprintf(ex, sizeof ex, "TT%04d", ++genlabel);
            snprintf(b, sizeof b, "0(0,6),%s", c->cls_alpha ? "CLSALF" : "CLSNUM");
            pend(ex, "TRT", b, "executed: a class test of a varying item");
            gen_var_len(sy, 3);
            asm_line("", "BCTR", "3,0", "");
            need_sym_base(sy);
            field_ref_m(sy, NULL, FR_RX, 0, 6, f, sizeof f);
            snprintf(b, sizeof b, "6,%s", f); asm_line("", "LA", b, "the item");
            snprintf(b, sizeof b, "3,%s", ex); asm_line("", "EX", b, "every byte in the class?");
            asm_line("", want ? "BZ" : "BNZ", l, "");
            asm_line(lf, "DS", "0H", "");
            reset_bases();
            return;
        }
        if (c->cls_alpha) {
            field_ref_m(sy, c->cls_sub, FR_SS_LEN, n, 6, f, sizeof f);
            snprintf(b, sizeof b, "%s,CLSALF", f);
            asm_line("", "TRT", b, "every byte A-Z or space?");
            asm_line("", want ? "BZ" : "BNZ", l, "");
            asm_line(lf, "DS", "0H", "");
            reset_bases();
            return;
        }
        /* NUMERIC. An unsigned item is digits throughout; a signed one carries
         * its sign in one character position, which is the leading or trailing
         * digit for an overpunch and a '+' or '-' of its own for SEPARATE. */
        int sep = sy->sgn_sep, lead = sy->sgn_lead;
        int digits_off = (sep && lead) ? 1 : 0;
        int nd = sep ? n - 1 : n;
        /* The item's address in R6, so a subscripted item takes the same
         * offsets as a plain one -- "0(6)+1(3)" is not an operand. */
        field_ref_m(sy, c->cls_sub, FR_RX, n, 6, f, sizeof f);
        snprintf(b, sizeof b, "6,%s", f); asm_line("", "LA", b, "the item");
        if (sy->is_signed && sep) {
            int sgn_off = lead ? 0 : n - 1;
            int ok = ++genlabel; char lo[16];
            snprintf(lo, sizeof lo, "L%04d", ok);
            snprintf(b, sizeof b, "%d(6),C'+'", sgn_off);
            asm_line("", "CLI", b, "a separate sign is + or -");
            asm_line("", "BE", lo, "");
            snprintf(b, sizeof b, "%d(6),C'-'", sgn_off);
            asm_line("", "CLI", b, "");
            asm_line("", "BNE", want ? lf : l, "");
            asm_line(lo, "DS", "0H", "");
            snprintf(b, sizeof b, "%d(%d,6),CLSNUM", digits_off, nd);
            asm_line("", "TRT", b, "every other byte a digit?");
            asm_line("", want ? "BZ" : "BNZ", l, "");
            asm_line(lf, "DS", "0H", "");
            reset_bases();
            return;
        }
        if (!sy->is_signed) {
            snprintf(b, sizeof b, "0(%d,6),CLSNUM", n);
            asm_line("", "TRT", b, "every byte a digit?");
            asm_line("", want ? "BZ" : "BNZ", l, "");
            asm_line(lf, "DS", "0H", "");
            reset_bases();
            return;
        }
        /* Signed overpunch: the sign digit takes a table of its own, since a
         * C or D zone on it is valid there and nowhere else. */
        need_class_table(CLS_SIGN);
        int sgn_off = lead ? 0 : n - 1;
        int rest_off = lead ? 1 : 0;
        snprintf(b, sizeof b, "%d(1,6),CLSSGN", sgn_off);
        asm_line("", "TRT", b, "a signed digit where the sign lives?");
        asm_line("", "BNZ", want ? lf : l, "");
        if (n > 1) {
            snprintf(b, sizeof b, "%d(%d,6),CLSNUM", rest_off, n - 1);
            asm_line("", "TRT", b, "and digits everywhere else?");
            asm_line("", want ? "BZ" : "BNZ", l, "");
        } else if (want) asm_line("", "B", l, "");
        asm_line(lf, "DS", "0H", "");
        reset_bases();
        return;
    }
    case C_REL: {
        /* The relation the branch at the end tests: c->op, unless the
         * alphanumeric path below turned the operands round. */
        int rop = c->op;
        if (expr_has_float(c->l) || expr_has_float(c->r)) {
            if (node_alpha(c->l) || node_alpha(c->r))
                die("a floating-point item compares only with a numeric item or literal");
            gen_fexpr(c->l, 0);
            asm_line("", "STD", "0,FSTK+56", "");
            gen_fexpr(c->r, 0);
            asm_line("", "LDR", "2,0", "");
            asm_line("", "LD", "0,FSTK+56", "");
            asm_line("", "CDR", "0,2", "floating-point compare");
            snprintf(l, sizeof l, "L%04d", label);
            asm_line("", jump_if_true ? br_true[c->op] : br_false[c->op], l, "");
            return;
        }
        if ((node_alpha(c->l) || node_alpha(c->r)) &&
            (signed_digits(c->l) || signed_digits(c->r))) {
            /* II-42: a signed integer against text is compared as if moved
             * to an alphanumeric item of its size, which drops the sign;
             * against a group, as if moved to a group, so its bytes as they
             * are. The item is described as that for the one comparison. */
            int left = signed_digits(c->l);
            Cond one = *c;
            Node as = left ? *c->l : *c->r;
            const Node *other = left ? c->r : c->l;
            Sym *it = syms[as.sym], keep = *it;
            if (other->kind == N_SYM && syms[other->sym]->is_group) {
                it->is_alpha = 1; it->is_signed = 0;
            } else {
                Sym tmp; memset(&tmp, 0, sizeof tmp);
                tmp.is_alpha = 1; tmp.bytes = tmp.elem = keep.digits;
                tmp.occ_parent = tmp.gparent = tmp.index_sym = tmp.askey_sym = tmp.odo_dep = -1;
                tmp.fd_file = tmp.redef_from = tmp.redef_cap = tmp.parent = -1;
                snprintf(tmp.label, sizeof tmp.label, "ZWK");
                snprintf(tmp.name, sizeof tmp.name, "%s", keep.name);
                emit_move(&tmp, NULL, it, as.sub);
                *it = tmp;
                as.sub = NULL;
            }
            if (left) one.l = &as; else one.r = &as;
            gen_cond(&one, label, jump_if_true);
            *it = keep;
            return;
        }
        if (node_alpha(c->l) || node_alpha(c->r)) {
            /* Alphanumeric: compare over the longer operand, the shorter one
               space padded, which is what COBOL specifies. */
            const Node *L = c->l, *R = c->r;
            /* The identifier goes on the left. A literal that was on the left
             * of < or > is now on the right, so the relation turns round
             * with it (#33): 'M' < X is X > 'M'. */
            static const int mirror[] = { REL_EQ, REL_GT, REL_LT, REL_NE, REL_NLT, REL_NGT };
            if (!string_compare_field(L, R))
                { const Node *t = L; L = R; R = t; rop = mirror[c->op]; }
            if (!string_compare_field(L, R))
                die("alphanumeric comparison needs an identifier on one side");
            const Sym *ls = syms[L->sym];
            int n = L->sub ? ls->elem : ls->bytes;
            char fl[64], fr[64];
            Node text;
            if (R->kind == N_LIT && R->fig == FIG_ZERO) {
                /* IF X = ZERO on an alphanumeric item: ALL '0' (II-42). */
                text = *R;
                text.kind = N_STR; text.fig = FIG_ALL; text.litlen = 1;
                R = &text;
            } else if (R->kind == N_LIT && R->fig == FIG_NONE && R->litscale == 0) {
                /* An integer literal compared with text (II-42)
                 * contributes its displayed digits, including leading zeros.
                 * A bare 0 is one digit; only figurative ZERO repeats.
                 * A sign is not moved: -001 is '001', on IKFCBL00 too. */
                text = *R;
                text.kind = N_STR; if (strchr("+-", text.lit[0])) memmove(text.lit, text.lit + 1, strlen(text.lit));
                text.litlen = (int)strlen(text.lit);
                R = &text;
            }
            if (R->kind == N_STR && !R->fig && R->litlen > n && !(var_len(ls) && !L->sub)) {
                /* A literal longer than the item: the item is space-padded to
                 * the literal's length. Compare the item's width, and only if
                 * that is equal compare spaces against the literal's tail. The
                 * condition code the branch below reads is then the whole
                 * comparison's. */
                const char *sl = procedure_literal(R->lit, R->litlen, R->litlen);
                char lx[16]; snprintf(lx, sizeof lx, "L%04d", ++genlabel);
                use_spcs = 1;
                field_ref(ls, L->sub, n, 6, fl, sizeof fl);
                snprintf(b, sizeof b, "%s,%s", fl, sl);
                asm_line("", "CLC", b, "the item's width");
                asm_line("", "BNE", lx, "");
                snprintf(b, sizeof b, "SPCS(%d),%s+%d", R->litlen - n, sl, n);
                asm_line("", "CLC", b, "spaces against the literal's tail");
                asm_line(lx, "DS", "0H", "");
                snprintf(l, sizeof l, "L%04d", label);
                asm_line("", jump_if_true ? br_true[rop] : br_false[rop], l, "");
                return;
            }
            if ((L->kind == N_SYM && var_len(syms[L->sym]) && !L->sub) ||
                (R->kind == N_SYM && var_len(syms[R->sym]) && !R->sub)) {
                compare_varying(L, R, n);
                snprintf(l, sizeof l, "L%04d", label);
                asm_line("", jump_if_true ? br_true[rop] : br_false[rop], l, "");
                return;
            }
            if (n > 256 && R->kind == N_STR && (R->fig != FIG_ALL || R->litlen == 1)) {
                /* Use the actual literal bytes and right-pad with spaces.
                 * A single-byte figurative value instead compares against
                 * a zero-length operand padded with that byte throughout. */
                int repeat = R->fig != FIG_NONE;
                const char *literal = NULL;
                if (repeat && R->fig != FIG_ALL) literal = fig_run(R->fig);
                else if (R->litlen) literal = procedure_literal(R->lit, R->litlen, R->litlen);
                if (repeat && !literal) die("unknown figurative value in comparison");
                field_ref_m(ls, L->sub, FR_RX, n, 2, fl, sizeof fl);
                snprintf(b, sizeof b, "2,%s", fl);
                asm_line("", "LA", b, "the left item");
                if (literal) {
                    snprintf(b, sizeof b, "4,%s", literal);
                    asm_line("", "LA", b, "the unpadded literal");
                } else {
                    asm_line("", "SR", "4,4", "no literal bytes");
                }
                gen_long_char_compare(n, repeat ? 0 : R->litlen, repeat);
                snprintf(l, sizeof l, "L%04d", label);
                asm_line("", jump_if_true ? br_true[rop] : br_false[rop], l, "");
                return;
            }
            if (R->kind == N_SYM && node_alpha(R)) {
                const Sym *rs = syms[R->sym];
                int rn = R->sub ? rs->elem : rs->bytes;
                if (n > 256 || rn > 256) {
                    /* CLCL compares by byte with right padding, like the
                     * CLC sequence below, but uses 24-bit operand lengths.
                     * Addresses and lengths go in pairs R2:R3 and R4:R5. */
                    field_ref_m(ls, L->sub, FR_RX, n, 2, fl, sizeof fl);
                    snprintf(b, sizeof b, "2,%s", fl);
                    asm_line("", "LA", b, "the left item");
                    field_ref_m(rs, R->sub, FR_RX, rn, 4, fr, sizeof fr);
                    snprintf(b, sizeof b, "4,%s", fr);
                    asm_line("", "LA", b, "the right item");
                    gen_long_char_compare(n, rn, 0);
                    snprintf(l, sizeof l, "L%04d", label);
                    asm_line("", jump_if_true ? br_true[rop] : br_false[rop], l, "");
                    return;
                }
            }
            if (string_compare_field(R, L)
                && (R->sub ? syms[R->sym]->elem : syms[R->sym]->bytes) != n) {
                /* Two items of different lengths: the shorter is space padded
                 * to the longer, II-42. Compare the common length; if equal,
                 * the longer one's tail against spaces -- on whichever side
                 * the longer one is, so the condition code reads the right
                 * way round. */
                const Sym *rs = syms[R->sym];
                int rn = R->sub ? rs->elem : rs->bytes;
                int mn = n < rn ? n : rn;
                char lx[16]; snprintf(lx, sizeof lx, "L%04d", ++genlabel);
                use_spcs = 1;
                string_compare_addresses(ls, L->sub, rs, R->sub);
                snprintf(b, sizeof b, "0(%d,6),0(7)", mn);
                asm_line("", "CLC", b, "the common length");
                asm_line("", "BNE", lx, "");
                if (n > rn) snprintf(b, sizeof b, "%d(%d,6),SPCS", mn, n - mn);
                else        snprintf(b, sizeof b, "SPCS(%d),%d(7)", rn - mn, mn);
                asm_line("", "CLC", b, "the longer one's tail against spaces");
                asm_line(lx, "DS", "0H", "");
                snprintf(l, sizeof l, "L%04d", label);
                asm_line("", jump_if_true ? br_true[rop] : br_false[rop], l, "");
                return;
            }
            if (R->kind == N_STR) {
                const char *sl;
                if (R->fig == FIG_ALL) {
                    /* The unit repeated to the item's length -- a constant
                     * built here, since the length is known. */
                    char rep[MAXTOK];
                    if (n >= MAXTOK) die("ALL literal compared against an item wider than the token buffer");
                    for (int k = 0; k < n; k++) rep[k] = R->lit[k % R->litlen];
                    rep[n] = 0;
                    sl = procedure_literal(rep, n, n);
                } else if (R->fig) {
                    sl = fig_run(R->fig);
                } else {
                    sl = procedure_literal(R->lit, R->litlen, n);
                }
                field_ref(ls, L->sub, n, 6, fl, sizeof fl);
                snprintf(b, sizeof b, "%s,%s", fl, sl);
            } else if (string_compare_field(R, L)) {
                const Sym *rs = syms[R->sym];
                int rn = R->sub ? rs->elem : rs->bytes;
                if (rn != n)
                    die("comparing alphanumeric items of different lengths is "
                        "not implemented yet");
                if (!node_alpha(L) || !node_alpha(R)) {
                    string_compare_addresses(ls, L->sub, rs, R->sub);
                    snprintf(b, sizeof b, "0(%d,6),0(7)", n);
                } else {
                    field_ref_m(rs, R->sub, FR_SS_NOLEN, n, 7, fr, sizeof fr);
                    field_ref(ls, L->sub, n, 6, fl, sizeof fl);
                    if (!R->sub) need_sym_base(rs);
                    snprintf(b, sizeof b, "%s,%s", fl, fr);
                }
            } else die("mixed alphanumeric and numeric comparison is not implemented yet");
            if (n > 256) die("CLC is limited to 256 bytes");
            asm_line("", "CLC", b, "alphanumeric compare");
        } else if (cp_comparable(c->l, c->r)) {
            /* Two packed items at one scale, or one against a literal at
             * that scale: CP on the fields themselves, whatever their
             * lengths. Nothing is moved to a work area first. */
            const Sym *ls = syms[c->l->sym];
            char fl[64], fr[64];
            need_sym_base(ls);
            field_ref_m(ls, c->l->sub, FR_SS_LEN, c->l->sub ? ls->elem : ls->bytes, 6, fl, sizeof fl);
            if (c->r->kind == N_SYM) {
                const Sym *rs = syms[c->r->sym];
                need_sym_base(rs);
                field_ref_m(rs, c->r->sub, FR_SS_LEN, c->r->sub ? rs->elem : rs->bytes, 7, fr, sizeof fr);
                if (!c->l->sub) need_sym_base(ls);
            } else packed_lit_operand(c->r->lit, c->r->litscale, ls->scale, fr, sizeof fr);
            snprintf(b, sizeof b, "%s,%s", fl, fr);
            asm_line("", "CP", b, "packed compare, in place");
        } else if (clc_comparable(c->l, c->r)) {
            /* Two unsigned DISPLAY items of the same picture are zoned F0
             * through F9, so a byte compare orders them exactly as a decimal
             * compare would -- one CLC instead of two PACKs and a CP, and the
             * PACKs were into a 16-byte work area whatever the field's real
             * width. IBM's own compilers do this, which is most of why they
             * are faster on comparison-heavy loops.
             *
             * The one behavioural difference: CP raises a data exception on a
             * field holding non-numeric bytes and CLC does not. Unsigned
             * DISPLAY receivers are stored with an F zone forced, so the only
             * way to get here with junk is to read it from a file -- where
             * IKFCBL00 is equally silent. */
            const Sym *ls = syms[c->l->sym], *rs = syms[c->r->sym];
            char fl[64], fr[64];
            field_ref(ls, c->l->sub, ls->elem, 6, fl, sizeof fl);
            field_ref_m(rs, c->r->sub, FR_SS_NOLEN, rs->elem, 7, fr, sizeof fr);
            if (!c->l->sub) need_sym_base(ls);
            snprintf(b, sizeof b, "%s,%s", fl, fr);
            asm_line("", "CLC", b, "unsigned zoned: a byte compare is exact");
        } else {
            int sl, pl, sr, pr;
            expr_shape(c->l, 0, &sl, &pl);
            expr_shape(c->r, 0, &sr, &pr);
            int ws = sl > sr ? sl : sr;
            int L0 = gen_expr(c->l, 0, 0, pk_bytes(pl + ws - sl));
            int L1 = gen_expr(c->r, 1, 0, pk_bytes(pr + ws - sr));
            gen_rescale_t("WK0", L0, sl, ws, 0);
            gen_rescale_t("WK1", L1, sr, ws, 0);
            char t0[32], t1[32];
            tail_op("WK0", L0, t0, sizeof t0);
            tail_op("WK1", L1, t1, sizeof t1);
            snprintf(b, sizeof b, "%s,%s", t0, t1);
            asm_line("", "CP", b, "numeric compare");
        }
        snprintf(l, sizeof l, "L%04d", label);
        asm_line("", jump_if_true ? br_true[rop] : br_false[rop], l, "");
        return;
    }
    }
}

/* One data item to another, numeric or alphanumeric. Factored out so report
 * SOURCE placement reuses it, editing included. */
static void emit_move(const Sym *d, Node *dsub, const Sym *sv, Node *ssub)
{
    if ((d->is_alpha || d->is_group) && (sv->is_alpha || sv->is_group)) {
        gen_move_alpha(d, dsub, sv, ssub);
        return;
    }
    if (d->is_group) {
        /* II-75, rule 5: a move to a group is of the bytes as they are, with
         * no conversion, whatever the sender's usage, sign or scale. */
        gen_move_alpha(d, dsub, sv, ssub);
        return;
    }
    if (d->is_alphabetic) die(ALPHABETIC_RECEIVER);
    if (IS_FLOAT(d) || IS_FLOAT(sv)) { gen_move_float(d, dsub, sv, ssub); return; }
    if ((sv->edited || sv->bwz) && !sv->is_alpha) {
        /* A numeric-edited sender is alphanumeric for a MOVE (II-74: its
         * category as a sending item), so it moves as characters, sign
         * character and all (#31). Into a numeric item it would have to be
         * de-edited, which COBOL-74 does not have. */
        if (d->is_alpha || d->is_group) { gen_move_alpha(d, dsub, sv, ssub); return; }
        die("MOVE of a numeric-edited item to a numeric item (de-editing) is not in COBOL-74");
    }
    if (d->is_alpha || d->is_group) {
        /* Numeric to alphanumeric. Rule 3c on II-75 allows it only for an
         * integer, and rule 4a says the receiving item is filled from the left
         * and space filled -- which is the ordinary alphanumeric move -- with
         * the operational sign NOT moved. */
        if (sv->scale != 0)
            die("MOVE of a non-integer numeric item to an alphanumeric item is "
                "not allowed -- rule 3c on II-75");
        if (sv->usage == U_DISPLAY && sv->sgn_sep) {
            /* SIGN SEPARATE: the digits without the sign character (#31).
             * Through ZWK, as an unsigned DISPLAY item of the digits. */
            char b[96], fr[64];
            field_ref_m(sv, ssub, FR_SS_NOLEN, sv->elem, 7, fr, sizeof fr);
            snprintf(b, sizeof b, "ZWK(%d),%s+%d", sv->digits, fr, sv->sgn_lead ? 1 : 0);
            asm_line("", "MVC", b, "the digits, not the sign character");
            Sym tmp; memset(&tmp, 0, sizeof tmp);
            tmp.usage = U_DISPLAY; tmp.digits = sv->digits; tmp.bytes = tmp.elem = sv->digits;
            tmp.occ_parent = tmp.gparent = tmp.index_sym = tmp.askey_sym = -1;
            tmp.fd_file = tmp.redef_from = tmp.redef_cap = -1; tmp.parent = -1;
            snprintf(tmp.label, sizeof tmp.label, "ZWK");
            snprintf(tmp.name, sizeof tmp.name, "%s", sv->name);
            gen_move_alpha(d, dsub, &tmp, NULL);
            return;
        }
        if (sv->usage == U_DISPLAY) {
            /* Already a string of digits. */
            gen_move_alpha(d, dsub, sv, ssub);
            if (sv->is_signed) {
                /* The byte that carries the sign as an overpunch -- the last,
                 * or the first under SIGN LEADING (#31) -- is moved as a
                 * character and then made a plain digit again, which is what
                 * "the operational sign will not be moved" means. Only if it
                 * was moved at all: a sender wider than the receiver is
                 * truncated on the right first. */
                int dn = dsub ? d->elem : d->bytes;
                int sn = ssub ? sv->elem : sv->bytes;
                int sb = sv->sgn_lead ? 0 : sn - 1;
                if (d->just) sb += dn - sn;     /* cut or filled on the left */
                if (sb >= 0 && sb < dn) {
                    char b[96];
                    if (d->just && dn > 256) {      /* moved by MVCL, registers used */
                        char f[64];
                        need_sym_base(d);
                        field_ref_m(d, dsub, FR_RX, dn, 6, f, sizeof f);
                        snprintf(b, sizeof b, "1,%s", f); asm_line("", "LA", b, "");
                        while (sb >= 4095) { asm_line("", "LA", "1,4095(,1)", ""); sb -= 4095; }
                        snprintf(b, sizeof b, "%d(1),X'F0'", sb);
                    } else if (dsub) snprintf(b, sizeof b, "%d(6),X'F0'", sb);
                    else      snprintf(b, sizeof b, "%s+%d,X'F0'", d->label, sb);
                    asm_line("", "OI", b, "the sign is not moved");
                }
            }
            return;
        }
        /* COMP or COMP-3: unpack into a zoned work area first, then move that.
         * ZWK is sized for the standard's widest numeric item. */
        {
            char b[96];
            int n = sv->digits;
            gen_load(sv, ssub, "PWK1");
            snprintf(b, sizeof b, "ZWK(%d),PWK1(16)", n);
            asm_line("", "UNPK", b, "packed -> zoned for an alphanumeric move");
            snprintf(b, sizeof b, "ZWK+%d,X'F0'", n - 1);
            asm_line("", "OI", b, "the sign is not moved");
            Sym tmp; memset(&tmp, 0, sizeof tmp);
            tmp.is_alpha = 1; tmp.bytes = tmp.elem = n;
            tmp.occ_parent = tmp.gparent = tmp.index_sym = tmp.askey_sym = -1;
            tmp.fd_file = tmp.redef_from = tmp.redef_cap = -1;
            snprintf(tmp.label, sizeof tmp.label, "ZWK");
            snprintf(tmp.name, sizeof tmp.name, "%s", sv->name);
            gen_move_alpha(d, dsub, &tmp, NULL);
            return;
        }
    }
    if (sv->is_group) {
        /* A group MOVE is alphanumeric whatever the receiver is (II-75):
         * the characters from the left, space filled or truncated on the
         * right, no conversion. IKFCBL00 does that for unsigned DISPLAY and
         * edited receivers and right-justifies into the others; the
         * standard has the one rule. */
        gen_move_alpha(d, dsub, sv, ssub);
        return;
    }
    if (sv->is_alpha) {
        /* II-75: the sender is taken as an unsigned integer. Its low-order
         * 18 characters go to ZWK as an unsigned DISPLAY item, and the rest
         * is the ordinary numeric MOVE. A character that is no digit counts
         * by its low four bits, as IKFCBL00's PACK has it: '1A2B' is 1122,
         * a space 0. One without a digit there, as '.', is a data exception
         * under either compiler. */
        char b[96], fs[64];
        int sn = ssub ? sv->elem : sv->bytes;
        int n = sn > 18 ? 18 : sn, skip = sn - n;
        if (sv->edited || sv->is_alphabetic)
            die("MOVE of an alphabetic or alphanumeric-edited item to a numeric "
                "one is not allowed, II-75");
        field_ref_m(sv, ssub, FR_RX, 0, 7, fs, sizeof fs);
        snprintf(b, sizeof b, "7,%s", fs);
        asm_line("", "LA", b, "the sending characters");
        while (skip > 4095) { asm_line("", "LA", "7,4095(,7)", ""); skip -= 4095; }
        snprintf(b, sizeof b, "ZWK(%d),%d(7)", n, skip);
        asm_line("", "MVC", b, "text taken as an unsigned integer");
        snprintf(b, sizeof b, "ZWK+%d,X'F0'", n - 1);
        asm_line("", "OI", b, "unsigned");
        Sym tmp; memset(&tmp, 0, sizeof tmp);
        tmp.usage = U_DISPLAY; tmp.digits = tmp.bytes = tmp.elem = n;
        tmp.occ_parent = tmp.gparent = tmp.index_sym = tmp.askey_sym = -1;
        tmp.fd_file = tmp.redef_from = tmp.redef_cap = -1; tmp.parent = -1;
        snprintf(tmp.label, sizeof tmp.label, "ZWK");
        snprintf(tmp.name, sizeof tmp.name, "%s", sv->name);
        emit_move(d, dsub, &tmp, NULL);
        return;
    }
    if (sv->usage == U_DISPLAY && d->usage == U_DISPLAY && sv->scale == d->scale
        && !d->edited && !sv->edited && !d->is_signed && !sv->is_signed && !d->bwz
        && !d->sgn_lead && !d->sgn_sep && !sv->sgn_lead && !sv->sgn_sep
        && d->bytes == d->digits && sv->bytes == sv->digits
        && !var_len(d) && !var_len(sv) && d->digits <= 18 && sv->digits <= 18) {
        /* Two unsigned zoned items at one scale: the digits are bytes, and a
         * numeric move at one scale is a copy aligned on the right -- leading
         * zeros into a wider receiver, the left end lost into a narrower one.
         * One or two MVCs where PACK, UNPK and OI were. */
        char bb[128], fd[64], fs[64];
        int dn = d->digits, sn = sv->digits;
        need_sym_base(d); need_sym_base(sv);
        if (dn == sn) {
            field_ref_m(sv, ssub, FR_SS_NOLEN, sn, 7, fs, sizeof fs);
            field_ref(d, dsub, dn, 6, fd, sizeof fd);
            /* Resolving an indexed receiver can evict the base of a direct
             * sender; an indexed sender already has its address in R7. */
            if (!ssub) need_sym_base(sv);
            snprintf(bb, sizeof bb, "%s,%s", fd, fs);
            asm_line("", "MVC", bb, "zoned to zoned, same picture");
        } else if (dn > sn) {
            char z[24]; memset(z, '0', (size_t)(dn - sn)); z[dn - sn] = 0;
            field_ref(d, dsub, dn - sn, 6, fd, sizeof fd);
            snprintf(bb, sizeof bb, "%s,%s", fd, procedure_literal(z, dn - sn, dn - sn));
            asm_line("", "MVC", bb, "leading zeros");
            field_ref_m(sv, ssub, FR_SS_NOLEN, sn, 7, fs, sizeof fs);
            /* Finding the sender's element can displace a direct receiver. */
            if (!dsub) need_sym_base(d);
            if (dsub) snprintf(bb, sizeof bb, "%d(%d,6),%s", dn - sn, sn, fs);
            else snprintf(bb, sizeof bb, "%s+%d(%d),%s", d->label, dn - sn, sn, fs);
            asm_line("", "MVC", bb, "then the digits");
        } else {
            field_ref_m(sv, ssub, FR_SS_NOLEN, sn, 7, fs, sizeof fs);
            field_ref(d, dsub, dn, 6, fd, sizeof fd);
            if (!ssub) need_sym_base(sv);
            if (ssub) snprintf(bb, sizeof bb, "%s,%d(7)", fd, sn - dn);
            else snprintf(bb, sizeof bb, "%s,%s+%d", fd, sv->label, sn - dn);
            asm_line("", "MVC", bb, "the low-order digits: truncated on the left");
        }
        return;
    }
    if (sv->usage == U_COMP && d->usage == U_COMP && sv->scale == d->scale
        && !d->edited && d->digits >= sv->digits) {
        /* Binary to binary at the same scale is a copy. The general path spends
         * CVD, a ZAP into a 16-byte work area, a ZAP back out and CVB -- six
         * instructions and two decimal operations to move a fullword.
         *
         * The result is identical, not merely close. A narrowing move goes CVB
         * into a register and STH, which keeps the low halfword; a direct L and
         * STH keeps the same low halfword. Neither path forces a sign on an
         * unsigned receiver or truncates to the declared digit count, so the
         * stored bytes agree in every case. Into fewer digits IBM's goes
         * through decimal and truncates to the receiving PICTURE (12340 into
         * a S9(3) COMP is 340, measured), so that case takes the general
         * path. */
        gen_comp_load_r(sv, ssub, 2, "");
        gen_comp_store_r(d, dsub, 2);
        return;
    }
    gen_load(sv, ssub, "PWK1");
    gen_rescale("PWK1", sv->scale, d->scale);
    /* PACK of an unsigned item leaves an F sign and UNPK would carry it into
     * a signed one, where every other store, and IKFCBL00's, has a C. */
    if (sv->usage == U_DISPLAY && !sv->is_signed && d->usage == U_DISPLAY
        && d->is_signed && !d->edited && !d->sgn_sep)
        asm_line("", "NI", "PWK1+15,X'FC'", "a plus sign, not unsigned");
    gen_store(d, dsub, "PWK1");
}

/* The report's counters, addressed: LINE-COUNTER or PAGE-COUNTER. */
static const char *rw_counter(const Report *rp, int page)
{
    const Sym *sy = syms[page ? rp->pc_sym : rp->lc_sym];
    need_sym_base(sy);
    return sy->label;
}

/* The item a SOURCE reads: in a CONTROL FOOTING or REPORT FOOTING, a control
 * data item is read from its saved copy -- the prior values of VIII
 * 2.21.4(13). Everything else reads the item itself. */
static int rw_source_sym(int gi, int src)
{
    const RGroup *g = &rgroups[gi];
    const Report *rp = &reports[g->report];
    if (g->type != RG_CONTROL_FOOTING && g->type != RG_REPORT_FOOTING) return src;
    for (int k = 1; k <= rp->nctl; k++)
        if (rp->ctl_sym[k] == src) return rp->ctl_clone[k];
    return src;
}

/* Build one print line of a group from its fields and hand it to COBWRL,
 * with the target line already in R2. A GROUP INDICATE item is placed only
 * while its group's indicate cell is set (VIII 2.12); the CODE, when there
 * is one, takes the two positions after the carriage control. */
static void emit_report_line(int gi, const RLine *l)
{
    char b[160], lg[16];
    const RGroup *g = &rgroups[gi];
    const Report *rp = &reports[g->report];
    int off = rp->has_code ? 3 : 1;             /* where column 1 is */
    asm_line("", "ST", "2,RTGT", "");
    /* VIII 2.4.5(6): as the line is presented, its own number. */
    snprintf(b, sizeof b, "2,%s", rw_counter(rp, 0)); asm_line("", "ST", b, "LINE-COUNTER");
    asm_line("", "MVI", "RBUF+1,C' '", "");
    asm_line("", "MVC", "RBUF+2(133),RBUF+1", "blank the line");
    if (rp->has_code) {
        snprintf(b, sizeof b, "RBUF+1(2),%s", intern_str(rp->code, 2, 2));
        asm_line("", "MVC", b, "the CODE");
    }
    for (int fi = l->first_fld; fi < l->first_fld + l->nfld; fi++) {
        RField *f = &rfields[fi];
        const Sym *fs = syms[f->sym];
        if (f->gind) {
            snprintf(lg, sizeof lg, "L%04d", ++genlabel);
            snprintf(b, sizeof b, "RGI%03d,X'00'", gi);
            asm_line("", "CLI", b, "GROUP INDICATE: the first time since a break or a page?");
            asm_line("", "BE", lg, "no: spaces");
        }
        if (f->src >= 0) {
            emit_move(fs, NULL, syms[rw_source_sym(gi, f->src)], f->sub);
            reset_bases();
            need_sym_base(fs);
            snprintf(b, sizeof b, "RBUF+%d(%d),%s", off + f->column - 1, fs->bytes, fs->label);
            asm_line("", "MVC", b, "COLUMN placement");
        } else if (f->fig == FIG_ZERO) {
            use_work = 1;
            asm_line("", "XC", "PWK1(16),PWK1", "VALUE ZERO, moved as a number");
            asm_line("", "MVI", "PWK1+15,X'0C'", "");
            gen_store_op(fs, NULL, "PWK1(16)");
            reset_bases();
            need_sym_base(fs);
            snprintf(b, sizeof b, "RBUF+%d(%d),%s", off + f->column - 1, fs->bytes, fs->label);
            asm_line("", "MVC", b, "COLUMN placement");
        } else if (f->fig) {
            snprintf(b, sizeof b, "RBUF+%d,X'%s'", off + f->column - 1,
                     f->fig == FIG_HIGH ? "FF" : "00");
            asm_line("", "MVI", b, "COLUMN HIGH-VALUE/LOW-VALUE");
            if (fs->bytes > 1) {
                snprintf(b, sizeof b, "RBUF+%d(%d),RBUF+%d", off + f->column, fs->bytes - 1,
                         off + f->column - 1);
                asm_line("", "MVC", b, "carried across the item");
            }
        } else {
            const char *sl = intern_str(f->lit, f->litlen, fs->bytes);
            snprintf(b, sizeof b, "RBUF+%d(%d),%s", off + f->column - 1, fs->bytes, sl);
            asm_line("", "MVC", b, "COLUMN literal");
        }
        if (f->gind) { asm_line(lg, "DS", "0H", ""); reset_bases(); }
    }
    snprintf(b, sizeof b, "1,RGP%03d", gi);
    asm_line("", "LA", b, "");
    asm_line("", "L", "15,VWRL", "");
    asm_line("", "BALR", "14,15", "");
    reset_bases();
}

/* Exchange the control items and their saved copies: a USE procedure for a
 * CONTROL or REPORT FOOTING sees the values from before the break, VIII
 * 2.21.4(13)a-b, and nothing else does. Undone in the other order, since
 * one control may be part of another. */
static void emit_swap_controls(const Report *rp, int undo)
{
    char b[160], fo[64], fc[64], go[64], gc[64];
    asm_comment(undo ? "  and their own values back" : "  the controls as they were before the break");
    for (int i = 1; i <= rp->nctl; i++) {
        int k = undo ? rp->nctl + 1 - i : i;
        if (rp->ctl_sym[k] < 0) continue;                       /* FINAL */
        const Sym *o = syms[rp->ctl_sym[k]], *c = syms[rp->ctl_clone[k]];
        need_sym_base(o); need_sym_base(c);
        field_ref_m(o, NULL, FR_SS_LEN, o->bytes, 6, fo, sizeof fo);
        field_ref_m(c, NULL, FR_SS_LEN, c->bytes, 6, fc, sizeof fc);
        field_ref_m(o, NULL, FR_SS_NOLEN, o->bytes, 7, go, sizeof go);
        field_ref_m(c, NULL, FR_SS_NOLEN, c->bytes, 7, gc, sizeof gc);
        snprintf(b, sizeof b, "%s,%s", fo, gc); asm_line("", "XC", b, o->name);
        snprintf(b, sizeof b, "%s,%s", fc, go); asm_line("", "XC", b, "");
        snprintf(b, sizeof b, "%s,%s", fo, gc); asm_line("", "XC", b, "");
    }
    reset_bases();
}

/* The USE BEFORE REPORTING procedure of a group, if it has one. */
static int emit_group_use(int gi)
{
    static int nret = 9000;     /* return labels R9001..., apart from the statement ones */
    const RGroup *g = &rgroups[gi];
    const Report *rp = &reports[g->report];
    for (int d = 0; d < ndecl; d++) {
        if (decls[d].group != gi) continue;
        int prior = rp->nctl && (g->type == RG_CONTROL_FOOTING || g->type == RG_REPORT_FOOTING);
        asm_comment(" USE BEFORE REPORTING");
        if (prior) emit_swap_controls(rp, 0);
        gen_call_range(decls[d].sect, section_end(decls[d].sect), &nret);
        if (prior) emit_swap_controls(rp, 1);
        return 1;
    }
    return 0;
}

/* Render one report group, by the presentation rules of VIII 2.5.5. The
 * group's TYPE and the shape of its LINE sequence pick a row of the tables,
 * and the renderer carries exactly that row's rules:
 *
 *   body groups (Table 3): a fit test -- 3a when the first LINE is
 *     absolute, 3b when relative, 3c when it says NEXT PAGE -- with the
 *     saved next group integer of 2.5.5.5 consulted on a fresh page; first
 *     print line by 4a or 4b; and a final LINE-COUNTER by 6a, 6b, 6c or 6f
 *     from the NEXT GROUP clause, 6d being what COBWRL leaves.
 *   PAGE HEADING (Table 2): an absolute first LINE where it says, a
 *     relative one after the REPORT HEADING if that is on the page, else at
 *     the integer plus HEADING minus one.
 *   REPORT HEADING (Table 1): like the PAGE HEADING's fresh-page case, then
 *     5a or 5b from its NEXT GROUP; NEXT PAGE is the caller's business.
 *   PAGE FOOTING (Table 4): at its absolute LINE, then 5a or 5b.
 *   REPORT FOOTING (Table 5): after the PAGE FOOTING when that is on the
 *     page, else from FOOTING; NEXT PAGE is the caller's business.
 * Later lines follow the previous one. COBWRL leaves LINE-COUNTER at each
 * line printed. */
static void emit_report_group(int gi)
{
    char b[160], lab[16], lfit[16], l2[16], l3[16];
    RGroup *g = &rgroups[gi];
    Report *rp = &reports[g->report];
    int body = rg_is_body(g->type);
    snprintf(lab, sizeof lab, "RG%03d", gi);
    snprintf(b, sizeof b, " report group %s", g->name);
    asm_comment(b);
    snprintf(b, sizeof b, "14,RGS%03d", gi);
    asm_line(lab, "ST", b, "save the return");
    reset_bases();
    /* USE BEFORE REPORTING, then SUPPRESS: VIII 2.21.4(9)a-b, (10)c-d,
     * (11)b-c. A suppressed group presents nothing, moves no paper and
     * leaves LINE-COUNTER alone; its footing's resets still follow. */
    char lsup[16]; lsup[0] = 0;
    if (emit_group_use(gi)) {
        snprintf(lsup, sizeof lsup, "L%04d", ++genlabel);
        asm_line("", "CLI", "RSUPPR,X'01'", "SUPPRESS PRINTING?");
        asm_line("", "BE", lsup, "");
    }
    if (g->nline == 0) {
        if (lsup[0]) asm_line(lsup, "DS", "0H", "");
        asm_line("", "MVI", "RSUPPR,X'00'", "");
        asm_line("", "L", b, ""); asm_line("", "BR", "14", "not printable");
        return;
    }
    const RLine *first = &rlines[g->first_line];
    if (g->type == RG_REPORT_FOOTING && first->next_page) {
        snprintf(b, sizeof b, "14,%s", rp->lbl_ejc);
        asm_line("", "BAL", b, "REPORT FOOTING on a page by itself"); reload_block();
        reset_bases();
    }
    int limit = g->type == RG_CONTROL_FOOTING ? rp->footing : rp->last_detail;
    int sum = 0;
    for (int k = g->first_line; k < g->first_line + g->nline; k++) sum += rlines[k].n;

    if (body && rp->has_page) {
        snprintf(lfit, sizeof lfit, "L%04d", ++genlabel);
        snprintf(l2, sizeof l2, "L%04d", ++genlabel);
        if (first->next_page) {
            /* 3c: a body group already on the page means a new one. */
            snprintf(b, sizeof b, "%s,X'00'", rp->lbl_body);
            asm_line("", "CLI", b, "a body group on this page yet?");
            asm_line("", "BE", l2, "");
            snprintf(b, sizeof b, "14,%s", rp->lbl_adv);
            asm_line("", "BAL", b, "page advance processing"); reload_block();
            reset_bases();
            asm_line(l2, "DS", "0H", "");
        } else if (first->absolute) {
            /* 3a: fits while LINE-COUNTER is below the first absolute line. */
            snprintf(b, sizeof b, "2,%s", rw_counter(rp, 0)); asm_line("", "L", b, "LINE-COUNTER");
            snprintf(b, sizeof b, "2,%s", intern_full(first->n));
            asm_line("", "C", b, "below the group's first line?");
            asm_line("", "BL", lfit, "fits");
            snprintf(b, sizeof b, "14,%s", rp->lbl_adv);
            asm_line("", "BAL", b, "page advance processing"); reload_block();
            reset_bases();
        } else {
            /* 3b: the first body group on a page is presented; after that the
             * trial sum LINE-COUNTER + all the LINE integers must not pass
             * the lower limit. */
            snprintf(b, sizeof b, "%s,X'00'", rp->lbl_body);
            asm_line("", "CLI", b, "a body group on this page yet?");
            asm_line("", "BE", l2, "");
            snprintf(b, sizeof b, "2,%s", rw_counter(rp, 0)); asm_line("", "L", b, "LINE-COUNTER");
            snprintf(b, sizeof b, "2,%s", intern_full(sum));
            asm_line("", "A", b, "plus every LINE integer");
            snprintf(b, sizeof b, "2,%s", intern_full(limit));
            asm_line("", "C", b, "against the lower limit");
            asm_line("", "BNH", lfit, "fits");
            snprintf(b, sizeof b, "14,%s", rp->lbl_adv);
            asm_line("", "BAL", b, "page advance processing"); reload_block();
            reset_bases();
            asm_line(l2, "DS", "0H", "");
        }
        /* A fresh page: was a NEXT GROUP integer saved when the last body
         * group of the previous page was presented (rule 6a)? Then it is the
         * LINE-COUNTER now, and the fit test is applied once more. */
        snprintf(b, sizeof b, "2,%s", rp->lbl_sng);
        asm_line("", "L", b, "the saved next group integer");
        asm_line("", "LTR", "2,2", "");
        asm_line("", "BZ", lfit, "none: the first group on a page fits");
        snprintf(b, sizeof b, "2,%s", rw_counter(rp, 0)); asm_line("", "ST", b, "into LINE-COUNTER");
        asm_line("", "SR", "3,3", "");
        snprintf(b, sizeof b, "3,%s", rp->lbl_sng); asm_line("", "ST", b, "and cleared");
        if (first->absolute) {
            snprintf(b, sizeof b, "2,%s", intern_full(first->n));
            asm_line("", "C", b, "below the group's first line?");
            asm_line("", "BL", lfit, "fits");
        } else {
            snprintf(b, sizeof b, "2,%d(2)", 1 + sum - first->n);
            asm_line("", "LA", b, "plus one, plus the later LINE integers");
            snprintf(b, sizeof b, "2,%s", intern_full(limit));
            asm_line("", "C", b, "against the lower limit");
            asm_line("", "BNH", lfit, "fits");
        }
        snprintf(b, sizeof b, "14,%s", rp->lbl_adv);
        asm_line("", "BAL", b, "page advance processing"); reload_block();
        reset_bases();
        asm_line(lfit, "DS", "0H", "");
    }

    for (int li = g->first_line; li < g->first_line + g->nline; li++) {
        RLine *l = &rlines[li];
        reset_bases();
        if (l->absolute) {
            snprintf(b, sizeof b, "2,%d", l->n);
            asm_line("", "LA", b, "LINE n");
        } else if (li != g->first_line || !rp->has_page) {
            snprintf(b, sizeof b, "2,%s", rw_counter(rp, 0)); asm_line("", "L", b, "LINE-COUNTER");
            /* R2, not R0: register 0 as a base or index contributes nothing,
               so LA 0,n(0) loads n rather than adding to it. */
            snprintf(b, sizeof b, "2,%d(2)", l->n);
            asm_line("", "LA", b, "LINE PLUS n");
        } else if (body) {
            /* Table 3 rule 4b, the relative first line of a body group. */
            snprintf(l2, sizeof l2, "L%04d", ++genlabel);
            snprintf(l3, sizeof l3, "L%04d", ++genlabel);
            snprintf(b, sizeof b, "2,%s", rw_counter(rp, 0)); asm_line("", "L", b, "LINE-COUNTER");
            snprintf(b, sizeof b, "%s,X'00'", rp->lbl_body);
            asm_line("", "CLI", b, "a body group on this page yet?");
            asm_line("", "BE", l2, "");
            snprintf(b, sizeof b, "2,%d(2)", l->n);
            asm_line("", "LA", b, "LINE PLUS n");
            asm_line("", "B", l3, "");
            asm_line(l2, "DS", "0H", "");
            snprintf(b, sizeof b, "2,%s", intern_full(rp->first_detail));
            asm_line("", "C", b, "the heading ran past FIRST DETAIL?");
            asm_line("", "BNL", "*+12", "");
            snprintf(b, sizeof b, "2,%d", rp->first_detail);
            asm_line("", "LA", b, "no: the first line is FIRST DETAIL");
            asm_line("", "B", l3, "");
            asm_line("", "LA", "2,1(2)", "yes: the line after it");
            asm_line(l3, "DS", "0H", "");
        } else if (g->type == RG_PAGE_HEADING || g->type == RG_REPORT_FOOTING) {
            /* Table 2 rule 3b / Table 5 rule 3b: after the REPORT HEADING or
             * the PAGE FOOTING when that is on this page, else from HEADING
             * or FOOTING. */
            int ph = g->type == RG_PAGE_HEADING;
            snprintf(l2, sizeof l2, "L%04d", ++genlabel);
            snprintf(l3, sizeof l3, "L%04d", ++genlabel);
            snprintf(b, sizeof b, "%s,X'00'", ph ? rp->lbl_rh : rp->lbl_pf);
            asm_line("", "CLI", b, ph ? "a REPORT HEADING on this page?" : "a PAGE FOOTING on this page?");
            asm_line("", "BE", l2, "");
            snprintf(b, sizeof b, "2,%s", rw_counter(rp, 0)); asm_line("", "L", b, "LINE-COUNTER");
            snprintf(b, sizeof b, "2,%d(2)", l->n);
            asm_line("", "LA", b, "LINE PLUS n after it");
            asm_line("", "B", l3, "");
            asm_line(l2, "DS", "0H", "");
            snprintf(b, sizeof b, "2,%d", l->n + (ph ? rp->heading - 1 : rp->footing));
            asm_line("", "LA", b, ph ? "LINE PLUS n from HEADING" : "LINE PLUS n from FOOTING");
            asm_line(l3, "DS", "0H", "");
        } else {
            /* Table 1 rule 3b: the REPORT HEADING from HEADING. */
            snprintf(b, sizeof b, "2,%d", l->n + rp->heading - 1);
            asm_line("", "LA", b, "LINE PLUS n from HEADING");
        }
        emit_report_line(gi, l);
    }

    /* The final LINE-COUNTER setting. A CONTROL FOOTING below the level of
     * the break keeps rule 6d -- its NEXT GROUP is ignored (2.15.4(3)). */
    char lng[16]; lng[0] = 0;
    if (g->type == RG_CONTROL_FOOTING && g->ng_kind != NG_NONE) {
        snprintf(lng, sizeof lng, "L%04d", ++genlabel);
        snprintf(b, sizeof b, "%s,%d", rp->lbl_brk, g->ctl_level);
        asm_line("", "CLI", b, "the break is at this level?");
        asm_line("", "BNE", lng, "no: NEXT GROUP does not apply");
    }
    if (body || g->type == RG_REPORT_HEADING || g->type == RG_PAGE_FOOTING) {
        switch (g->ng_kind) {
        case NG_ABS:
            if (body) {
                /* 6a: the integer if it is past the last line; else FOOTING,
                 * and the integer is saved for the next page. */
                snprintf(l2, sizeof l2, "L%04d", ++genlabel);
                snprintf(l3, sizeof l3, "L%04d", ++genlabel);
                snprintf(b, sizeof b, "2,%s", rw_counter(rp, 0)); asm_line("", "L", b, "the last line printed");
                snprintf(b, sizeof b, "2,%s", intern_full(g->ng_n));
                asm_line("", "C", b, "before NEXT GROUP's line?");
                asm_line("", "BNL", l2, "");
                snprintf(b, sizeof b, "2,%d", g->ng_n);
                asm_line("", "LA", b, "then that is LINE-COUNTER");
                asm_line("", "B", l3, "");
                asm_line(l2, "DS", "0H", "");
                snprintf(b, sizeof b, "3,%d", g->ng_n); asm_line("", "LA", b, "");
                snprintf(b, sizeof b, "3,%s", rp->lbl_sng); asm_line("", "ST", b, "saved for the next page");
                snprintf(b, sizeof b, "2,%d", rp->footing); asm_line("", "LA", b, "and LINE-COUNTER is FOOTING");
                asm_line(l3, "DS", "0H", "");
            } else {
                /* Table 1 / Table 4 rule 5a. */
                snprintf(b, sizeof b, "2,%d", g->ng_n); asm_line("", "LA", b, "NEXT GROUP's line");
            }
            snprintf(b, sizeof b, "2,%s", rw_counter(rp, 0)); asm_line("", "ST", b, "LINE-COUNTER");
            break;
        case NG_REL:
            snprintf(b, sizeof b, "2,%s", rw_counter(rp, 0)); asm_line("", "L", b, "the last line printed");
            snprintf(b, sizeof b, "2,%d(2)", g->ng_n); asm_line("", "LA", b, "plus NEXT GROUP's integer");
            if (body && rp->has_page) {
                /* 6b: but no further than FOOTING. */
                snprintf(l2, sizeof l2, "L%04d", ++genlabel);
                snprintf(b, sizeof b, "2,%s", intern_full(rp->footing));
                asm_line("", "C", b, "");
                asm_line("", "BL", l2, "");
                snprintf(b, sizeof b, "2,%d", rp->footing); asm_line("", "LA", b, "FOOTING at most");
                asm_line(l2, "DS", "0H", "");
            }
            snprintf(b, sizeof b, "2,%s", rw_counter(rp, 0)); asm_line("", "ST", b, "LINE-COUNTER");
            break;
        case NG_PAGE:
            if (body) {
                /* 6c: FOOTING, so the next body group starts a page. */
                snprintf(b, sizeof b, "2,%d", rp->footing); asm_line("", "LA", b, "NEXT GROUP NEXT PAGE: FOOTING");
                snprintf(b, sizeof b, "2,%s", rw_counter(rp, 0)); asm_line("", "ST", b, "LINE-COUNTER");
            }
            /* A REPORT HEADING's NEXT PAGE is done by the first GENERATE. */
            break;
        default: break;
        }
    }
    if (lng[0]) asm_line(lng, "DS", "0H", "");
    if (g->has_gind) {
        snprintf(b, sizeof b, "RGI%03d,X'00'", gi);
        asm_line("", "MVI", b, "GROUP INDICATE items shown; not again until a break or a page");
    }
    if (body) {
        snprintf(b, sizeof b, "%s,X'01'", rp->lbl_body);
        asm_line("", "MVI", b, "a body group is on this page");
    } else if (g->type == RG_REPORT_HEADING) {
        snprintf(b, sizeof b, "%s,X'01'", rp->lbl_rh);
        asm_line("", "MVI", b, "the REPORT HEADING is on this page");
    } else if (g->type == RG_PAGE_FOOTING) {
        snprintf(b, sizeof b, "%s,X'01'", rp->lbl_pf);
        asm_line("", "MVI", b, "the PAGE FOOTING is on this page");
    }
    if (lsup[0]) asm_line(lsup, "DS", "0H", "");
    asm_line("", "MVI", "RSUPPR,X'00'", "");
    snprintf(b, sizeof b, "14,RGS%03d", gi);
    asm_line("", "L", b, "");
    asm_line("", "BR", "14", "");
}

/* Set every GROUP INDICATE cell of a report: after INITIATE, a page advance
 * or a control break the next presentation of each DETAIL shows them. */
static void emit_set_indicate(int ri)
{
    char b[64];
    for (int k = 0; k < nrgroup; k++) {
        if (rgroups[k].report != ri || !rgroups[k].has_gind) continue;
        snprintf(b, sizeof b, "RGI%03d,X'01'", k);
        asm_line("", "MVI", b, "GROUP INDICATE items show next time");
    }
}

/* The eject alone: arm the carriage control, count the page, clear the
 * line counter and the page flags. */
static void emit_report_eject(int ri)
{
    char b[160];
    Report *rp = &reports[ri];
    snprintf(b, sizeof b, " eject, report %s", rp->name);
    asm_comment(b);
    snprintf(b, sizeof b, "14,%s", rp->lbl_ejcs);
    asm_line(rp->lbl_ejc, "ST", b, "");
    reset_bases();
    snprintf(b, sizeof b, "%s,C'1'", rp->lbl_ctl);
    asm_line("", "MVI", b, "eject before the next line");
    snprintf(b, sizeof b, "2,%s", rw_counter(rp, 1)); asm_line("", "L", b, "PAGE-COUNTER");
    asm_line("", "LA", "2,1(2)", "");
    snprintf(b, sizeof b, "2,%s", rw_counter(rp, 1)); asm_line("", "ST", b, "");
    asm_line("", "SR", "2,2", "");
    snprintf(b, sizeof b, "2,%s", rw_counter(rp, 0)); asm_line("", "ST", b, "LINE-COUNTER = 0");
    snprintf(b, sizeof b, "%s,X'00'", rp->lbl_body); asm_line("", "MVI", b, "no body group on the new page");
    snprintf(b, sizeof b, "%s,X'00'", rp->lbl_rh);   asm_line("", "MVI", b, "no REPORT HEADING on it");
    snprintf(b, sizeof b, "%s,X'00'", rp->lbl_pf);   asm_line("", "MVI", b, "no PAGE FOOTING on it");
    emit_set_indicate(ri);
    snprintf(b, sizeof b, "14,%s", rp->lbl_ejcs);
    asm_line("", "L", b, "");
    asm_line("", "BR", "14", "");
}

/* ADD one operand into a sum counter, under the rules of the ADD statement
 * (VIII 2.20.4(1)): at the wider scale, then truncated to the counter's. */
static void emit_sum_add(int dst, int src, Node *sub)
{
    const Sym *d = syms[dst], *o = syms[src];
    int ws = d->scale > o->scale ? d->scale : o->scale;
    need_sym_base(d); gen_load(d, NULL, "PWK1");
    gen_rescale("PWK1", d->scale, ws);
    need_sym_base(o); gen_load(o, sub, "PWK2");
    gen_rescale("PWK2", o->scale, ws);
    asm_line("", "AP", "PWK1(16),PWK2(16)", o->name);
    gen_rescale("PWK1", ws, d->scale);
    store_arith = 1;
    need_sym_base(d); gen_store(d, NULL, "PWK1");
    store_arith = 0;
    reset_bases();
}

static int sum_index_of(int sym)
{
    for (int j = 0; j < nrsum; j++) if (rsums[j].sym == sym) return j;
    return -1;
}

/* Subtotalling, VIII 2.20.4(8)c: on a GENERATE for report ri, every operand
 * that is not a sum counter is added into its counter -- for a clause with
 * UPON, only when the GENERATE names one of its DETAIL groups (gi), and as
 * many times as UPON names it (VIII 2.20.4(9)); for a
 * clause without, on any GENERATE data-name (gi >= 0) and, as though for the
 * one DETAIL group, on GENERATE report-name (gi < 0, VIII 2.21.4(11)). */
static void emit_subtotal(int ri, int gi)
{
    int any = 0;
    for (int i = 0; i < nrsum; i++) {
        const RSum *sm = &rsums[i];
        if (rgroups[sm->group].report != ri) continue;
        int named = gi;
        if (gi < 0) {
            /* GENERATE report-name with one DETAIL: as though it were named. */
            int ndet = 0, det = -1;
            for (int k = 0; k < nrgroup; k++) if (rgroups[k].report == ri && rgroups[k].type == RG_DETAIL) { ndet++; det = k; }
            if (ndet == 1) named = det;
        }
        for (int k = 0; k < sm->nops; k++) {
            if (sum_index_of(sm->op_sym[k]) >= 0) continue;
            int times = !sm->op_nu[k];
            for (int u = sm->op_u0[k]; u < sm->op_u0[k] + sm->op_nu[k]; u++)
                if (named >= 0 && sm->upon_group[u] == named) times++;
            while (times-- > 0) {
                if (!any) { asm_comment(" subtotalling"); any = 1; }
                emit_sum_add(sm->sym, sm->op_sym[k], sm->op_sub[k]);
            }
        }
    }
}

/* Crossfooting and rolling forward when CONTROL FOOTING gi is processed,
 * VIII 2.21.4(10)a and b: first each counter of the group takes the
 * counters of the same group it names, in definition order; then each
 * counter of the group is added into every higher-level counter that names
 * it. */
static void emit_crossfoot(int gi)
{
    int any = 0;
    for (int i = 0; i < nrsum; i++) {
        const RSum *sm = &rsums[i];
        if (sm->group != gi) continue;
        for (int k = 0; k < sm->nops; k++) {
            int j = sum_index_of(sm->op_sym[k]);
            if (j < 0 || rsums[j].group != gi) continue;
            if (!any) { asm_comment(" crossfooting"); any = 1; }
            emit_sum_add(sm->sym, sm->op_sym[k], NULL);
        }
    }
    any = 0;
    for (int i = 0; i < nrsum; i++) {
        if (rsums[i].group != gi) continue;
        for (int j = 0; j < nrsum; j++) {
            const RSum *hi = &rsums[j];
            if (rgroups[hi->group].report != rgroups[gi].report || hi->group == gi) continue;
            if (rgroups[hi->group].ctl_level >= rgroups[gi].ctl_level) continue;
            for (int k = 0; k < hi->nops; k++) {
                if (hi->op_sym[k] != rsums[i].sym) continue;
                if (!any) { asm_comment(" rolling forward"); any = 1; }
                emit_sum_add(hi->sym, rsums[i].sym, NULL);
            }
        }
    }
}

/* Reset the counters that go to zero when level k of report ri is processed,
 * VIII 2.20.4(11): those defined in the footing at that level without a
 * RESET phrase, and those anywhere whose RESET names that level. */
static void emit_sum_reset(int ri, int k)
{
    char b[160], f[64];
    int any = 0;
    for (int i = 0; i < nrsum; i++) {
        const RSum *sm = &rsums[i];
        if (rgroups[sm->group].report != ri) continue;
        int level = sm->reset_level ? sm->reset_level : rgroups[sm->group].ctl_level;
        if (level != k) continue;
        const Sym *c = syms[sm->sym];
        if (!any) { asm_comment(" sum counters reset at this level"); any = 1; }
        need_sym_base(c);
        field_ref(c, NULL, c->bytes, 6, f, sizeof f);
        snprintf(b, sizeof b, "%s,%s+15(1)", f, intern_const("0"));
        asm_line("", "ZAP", b, c->name);
    }
    if (any) reset_bases();
}

/* Save the control data items: the values the next GENERATE senses against,
 * and the prior values a CONTROL FOOTING reads. */
static void emit_save_controls(const Report *rp)
{
    char b[160], fd[64], fs[64];
    for (int k = 1; k <= rp->nctl; k++) {
        if (rp->ctl_sym[k] < 0) continue;
        const Sym *o = syms[rp->ctl_sym[k]], *c = syms[rp->ctl_clone[k]];
        need_sym_base(o); need_sym_base(c);
        field_ref_m(c, NULL, FR_SS_LEN, c->bytes, 6, fd, sizeof fd);
        field_ref_m(o, NULL, FR_SS_NOLEN, o->bytes, 7, fs, sizeof fs);
        snprintf(b, sizeof b, "%s,%s", fd, fs);
        asm_line("", "MVC", b, o->name);
    }
    reset_bases();
}

/* Sense a control break, VIII 2.10.4(3): each control data item against its
 * saved value, major to minor, by the relation-condition rules of its
 * category. The first difference is the break, at the highest level that
 * changed; FINAL never changes by comparison. Branches to lbrk with the
 * level in the report's break cell, or falls through with none. */
static void emit_sense_break(const Report *rp, const char *lbrk)
{
    char b[160], fl[64], fr[64], lk[16];
    for (int k = 1; k <= rp->nctl; k++) {
        if (rp->ctl_sym[k] < 0) continue;
        const Sym *o = syms[rp->ctl_sym[k]], *c = syms[rp->ctl_clone[k]];
        snprintf(lk, sizeof lk, "L%04d", ++genlabel);
        if (o->is_group || o->is_alpha) {
            need_sym_base(o); need_sym_base(c);
            field_ref_m(o, NULL, FR_SS_LEN, o->bytes, 6, fl, sizeof fl);
            field_ref_m(c, NULL, FR_SS_NOLEN, c->bytes, 7, fr, sizeof fr);
            snprintf(b, sizeof b, "%s,%s", fl, fr);
            asm_line("", "CLC", b, o->name);
        } else {
            need_sym_base(o); gen_load(o, NULL, "PWK1");
            need_sym_base(c); gen_load(c, NULL, "PWK2");
            asm_line("", "CP", "PWK1(16),PWK2(16)", o->name);
        }
        asm_line("", "BE", lk, "unchanged");
        snprintf(b, sizeof b, "%s,%d", rp->lbl_brk, k);
        asm_line("", "MVI", b, "a control break at this level");
        asm_line("", "B", lbrk, "");
        asm_line(lk, "DS", "0H", "");
        reset_bases();
    }
}

/* The CONTROL FOOTINGs from the minor level up to the break level, or the
 * CONTROL HEADINGs from the break level down to the minor: every group at
 * a level not more major than the break. */
static void emit_control_groups(const Report *rp, int footings)
{
    char b[160], ls[16];
    int ri = (int)(rp - reports);
    for (int i = 0; i < rp->nctl; i++) {
        int k = footings ? rp->nctl - i : i + 1;
        int gi = footings ? rp->cf_group[k] : rp->ch_group[k];
        int resets = 0;
        if (footings)
            for (int j = 0; j < nrsum; j++)
                if (rgroups[rsums[j].group].report == ri
                    && (rsums[j].reset_level ? rsums[j].reset_level : rgroups[rsums[j].group].ctl_level) == k)
                    resets = 1;
        if (gi < 0 && !resets) continue;
        snprintf(ls, sizeof ls, "L%04d", ++genlabel);
        snprintf(b, sizeof b, "%s,%d", rp->lbl_brk, k);
        asm_line("", "CLI", b, "the break is at least this major?");
        asm_line("", "BH", ls, "no: this level did not break");
        if (gi >= 0) {
            if (footings) emit_crossfoot(gi);
            snprintf(b, sizeof b, "14,RG%03d", gi);
            asm_line("", "BAL", b, footings ? "CONTROL FOOTING" : "CONTROL HEADING"); reload_block();
            reset_bases();
        }
        if (footings) emit_sum_reset(ri, k);
        asm_line(ls, "DS", "0H", "");
        reset_bases();
    }
}

/* Page advance processing for one report, VIII 2.21.4(12): the PAGE
 * FOOTING as the last group of the page, the eject, the PAGE HEADING as
 * the first group of the next. */
static void emit_report_advance(int ri)
{
    char b[160];
    Report *rp = &reports[ri];
    snprintf(b, sizeof b, " page advance, report %s", rp->name);
    asm_comment(b);
    snprintf(b, sizeof b, "14,%s", rp->lbl_advs);
    asm_line(rp->lbl_adv, "ST", b, "");
    reset_bases();
    if (rp->pf_group >= 0) {
        snprintf(b, sizeof b, "14,RG%03d", rp->pf_group);
        asm_line("", "BAL", b, "PAGE FOOTING"); reload_block();
    }
    snprintf(b, sizeof b, "14,%s", rp->lbl_ejc);
    asm_line("", "BAL", b, "the eject"); reload_block();
    if (rp->ph_group >= 0) {
        snprintf(b, sizeof b, "14,RG%03d", rp->ph_group);
        asm_line("", "BAL", b, "PAGE HEADING"); reload_block();
    }
    reset_bases();
    snprintf(b, sizeof b, "14,%s", rp->lbl_advs);
    asm_line("", "L", b, "");
    asm_line("", "BR", "14", "");
}

/* Set or step a PERFORM VARYING identifier from an expression. */
static void emit_set_from_expr(const Sym *d, Node *e, int add)
{
    char b[64], top[32];
    int rs, rp;
    if (IS_FLOAT(d) || expr_has_float(e)) {
        gen_fexpr(e, 0);
        if (add) {
            asm_line("", "STD", "0,FSTK+56", "");
            if (IS_FLOAT(d)) gen_fload_sym(d, NULL);
            else { gen_load(d, NULL, "PWK1"); gen_pkf("PWK1", d->scale); }
            asm_line("", "AD", "0,FSTK+56", "");
        }
        if (IS_FLOAT(d)) gen_fstore_sym(d, NULL);
        else { gen_fpk("PWK1", d->scale); gen_store(d, NULL, "PWK1"); }
        return;
    }
    expr_shape(e, d->scale, &rs, &rp);
    int L = gen_expr(e, 0, d->scale, d->scale > rs ? pk_bytes(rp + d->scale - rs) : 1);
    gen_rescale_t("WK0", L, rs, d->scale, 0);
    tail_op("WK0", L, top, sizeof top);
    if (add) {
        snprintf(b, sizeof b, "PWK2(16),%s", top);
        asm_line("", "ZAP", b, "");
        gen_load(d, NULL, "PWK1");
        asm_line("", "AP", "PWK1(16),PWK2(16)", "");
    } else {
        snprintf(b, sizeof b, "PWK1(16),%s", top);
        asm_line("", "ZAP", b, "");
    }
    store_arith = add;
    gen_store(d, NULL, "PWK1");
    store_arith = 0;
}

/* Checks that need to know how a file is USED, not just how it is declared.
 * The OPEN modes are recorded as the PROCEDURE DIVISION is read, so none of
 * this can live in parse_data_division -- where an earlier version of the
 * DYNAMIC/I-O check sat, testing a flag that was still zero. */
/* A keyed REWRITE or DELETE does not affect the current record pointer (VI-13,
 * VI-28), but VSAM has one position for the string they share with READ NEXT,
 * and loses it. So the key READ NEXT goes on from is kept here, and the next
 * READ NEXT after such an update goes back to it. */
static const Sym *posn_arg(const File *f, Sym *cell)
{
    if (f->org == 2 && f->rrn_via_cell) { rrn_cell_sym(f, cell); return cell; }
    return syms[f->key_sym];
}
static void posn_mvc(const File *f, const char *cell, int tocell)
{
    char b[128], g[64]; Sym c;
    const Sym *a = posn_arg(f, &c);
    need_sym_base(a);
    field_ref_m(a, NULL, FR_SS_NOLEN, a->bytes, 6, g, sizeof g);
    if (tocell) { snprintf(b, sizeof b, "%s%03d,%s", cell, (int)(f - files), g); asm_line("", "MVC", b, ""); return; }
    field_ref(a, NULL, a->bytes, 6, g, sizeof g);
    snprintf(b, sizeof b, "%s,%s%03d", g, cell, (int)(f - files)); asm_line("", "MVC", b, "");
}
/* LINAGE by data items: what they hold now is for the next page (IV-15,
 * rules 7 and 8). */
static void gen_linage_sizes(const File *f)
{
    static const char *const what[4] = { "LINAGE", "FOOTING", "LINES AT TOP", "LINES AT BOTTOM" };
    char b[64];
    for (int k = 0; k < 4; k++) {
        if (!f->lin_sym[k]) continue;
        gen_load(syms[f->lin_sym[k] - 1], NULL, "PWK1");
        asm_line("", "ZAP", "DWK(8),PWK1(16)", "");
        asm_line("", "CVB", "1,DWK", what[k]);
        snprintf(b, sizeof b, "1,%sG+%d", f->pbuf, 8 + 2 * k);
        asm_line("", "STH", b, "for the next page");
    }
}
static void posn_set(const File *f, const char *cell, int v, const char *cmt)
{
    char b[32];
    snprintf(b, sizeof b, "%s%03d,X'%02X'", cell, (int)(f - files), v);
    asm_line("", "MVI", b, cmt);
}
/* The place is the key in the search argument: at it, or after it. */
static void posn_here(const File *f, int after)
{
    if (!f->posn) return;
    asm_comment("  READ NEXT goes on from here");
    posn_mvc(f, "KY", 1);
    posn_set(f, "KM", after ? 2 : 0, "");
    posn_set(f, "KZ", 0, "");
    posn_set(f, "KS", 0, "");
}
/* A keyed update is about to move VSAM off READ NEXT's place. After OPEN or a
 * START that was not for an equal key the place is a record whose key nobody
 * has seen, and it stays that record even if one is written before it (VI-25,
 * rule 2a): the routine KPnnn reads its key first. */
static void posn_lost(const File *f)
{
    char b[32];
    if (!f->posn) return;
    snprintf(b, sizeof b, "14,KP%03d", (int)(f - files));
    asm_line("", "BAL", b, "which record START or OPEN found");
    posn_set(f, "KZ", 1, "READ NEXT's place is lost here");
    reset_bases();
}
static void emit_posn_routine(const File *f)
{
    char b[96], lb[16], lret[16], rn[10]; Sym c;
    int i = (int)(f - files), n = posn_arg(f, &c)->bytes;
    const char *rec = syms[f->rec_sym]->label;
    rpl_name(f, 0, rn, sizeof rn);
    snprintf(lret, sizeof lret, "KR%03d", i);
    asm_comment(" the key of the record READ NEXT is at, before an update loses it");
    snprintf(lb, sizeof lb, "KP%03d", i);
    snprintf(b, sizeof b, "KS%03d,X'00'", i);        asm_line(lb, "CLI", b, "a place found and not read?");
    asm_line("", "BCR", "8,14", "no: its key is known");
    snprintf(b, sizeof b, "KS%03d,X'00'", i);        asm_line("", "MVI", b, "");
    snprintf(b, sizeof b, "2,14,KV%03d", i);         asm_line("", "STM", b, "");
    for (int back = 0; back < 2; back++) {
        if (back) {
            snprintf(b, sizeof b, "RPL=%s,OPTCD=(SEQ,UPD)", rn); asm_line("", "MODCB", b, "");
            snprintf(b, sizeof b, "RPL=%s", rn);     asm_line("", "GET", b, "the record itself");
            asm_line("", "LR", "7,15", "");
            rpl_mark(f, rn);
            snprintf(b, sizeof b, "KY%03d(%d),0(6)", i, n); asm_line("", "MVC", b, "its key");
            if (f->org == 2) { snprintf(b, sizeof b, "0(%d,6),KT%03d", n, i); asm_line("", "MVC", b, ""); }
        }
        snprintf(b, sizeof b, "%d,KA%03d", back ? 4 : 2, i);   asm_line("", "L", b, "the copy");
        snprintf(b, sizeof b, "%d,KA%03d+4", back ? 2 : 4, i); asm_line("", "L", b, "the record area");
        snprintf(b, sizeof b, "3,KA%03d+12", i);     asm_line("", "L", b, "");
        asm_line("", "LR", "5,3", "");
        asm_line("", "MVCL", "2,4", back ? "the record area back" : "keep the record area");
        if (!back) {
            snprintf(b, sizeof b, "6,KA%03d+8", i);  asm_line("", "L", b, "the search argument");
            if (f->org == 2) { snprintf(b, sizeof b, "KT%03d(%d),0(6)", i, n); asm_line("", "MVC", b, ""); }
        }
    }
    snprintf(b, sizeof b, "KM%03d,X'00'", i);        asm_line("", "MVI", b, "READ NEXT is at it");
    asm_line("", "LTR", "7,7", "");
    asm_line("", "BZ", lret, "");
    snprintf(b, sizeof b, "KM%03d,X'03'", i);        asm_line("", "MVI", b, "there was none: AT END");
    snprintf(b, sizeof b, "2,14,KV%03d", i);         asm_line(lret, "LM", b, "");
    asm_line("", "BR", "14", "");
    snprintf(lb, sizeof lb, "KV%03d", i);            asm_line(lb, "DS", "13F", "");
    snprintf(lb, sizeof lb, "KA%03d", i);
    snprintf(b, sizeof b, "A(%sS,%s,%s,%d)", f->label, rec, posn_arg(f, &c)->label, f->reclen);
    asm_line(lb, "DC", b, "copy, record, argument, length");
}

/* OPEN INPUT of a cluster that has never held a record is refused by VSAM, or
 * done with nothing readable when the ACB is for output too. The ACB error is
 * 160 on MVS 3.8j -- measured: a cluster with records in it, of whatever
 * organization, does not give it -- and 110 on later systems.
 * To COBOL it is a file with no records: the byte <label>E says so, and READ
 * and START answer without asking VSAM. */
static int may_be_empty(const File *f) 
{
    return f->vsam && (f->opened_input || (f->org == 0 && f->opened_io));
}
static void gen_open_input_empty(const File *f)
{
    char b[128], lbad[16], lok[16], lset[16];
    snprintf(lbad, sizeof lbad, "L%04d", ++genlabel);
    snprintf(lset, sizeof lset, "L%04d", ++genlabel);
    snprintf(lok, sizeof lok, "L%04d", ++genlabel);
    asm_line("", "LTR", "15,15", "");
    asm_line("", "BNZ", lbad, "");
    if (f->opened_output || f->opened_io) {
        snprintf(b, sizeof b, "ACB=%s,OBJECT=DATA,FIELDS=ENDRBA,AREA=VSFB,LENGTH=4", f->label);
        asm_line("", "SHOWCB", b, "");
        asm_line("", "LTR", "15,15", "");
        asm_line("", "LA", "15,0", "the OPEN worked");
        asm_line("", "BNZ", lok, "");
        asm_line("", "ICM", "0,15,VSFB", "has it ever held a record?");
        asm_line("", "BZ", lset, "");
    }
    asm_line("", "B", lok, "");
    asm_line(lbad, "DS", "0H", "");
    snprintf(b, sizeof b, "ACB=%s,FIELDS=ERROR,AREA=VSFB,LENGTH=4", f->label);
    asm_line("", "SHOWCB", b, "");
    asm_line("", "LA", "15,8", "");
    asm_line("", "CLI", "VSFB+3,160", "only that it is empty?");
    asm_line("", "BE", lset, "");
    asm_line("", "CLI", "VSFB+3,110", "or as later VSAMs say it?");
    asm_line("", "BNE", lok, "no: the OPEN failed");
    asm_line(lset, "SR", "15,15", "");
    snprintf(b, sizeof b, "%sE,X'01'", f->label); asm_line("", "MVI", b, "a file with no records");
    asm_line(lok, "DS", "0H", "");
    reset_bases();
}
/* At the head of a READ or START: the answer when the file is empty. */
static void gen_if_empty(const File *f, const char *code, const char *out)
{
    char b[64], lgo[16];
    snprintf(lgo, sizeof lgo, "L%04d", ++genlabel);
    snprintf(b, sizeof b, "%sE,X'01'", f->label); asm_line("", "CLI", b, "a file with no records?");
    asm_line("", "BNE", lgo, "");
    gen_file_status(f, code);
    gen_use_call();
    asm_line("", "B", out, "");
    asm_line(lgo, "DS", "0H", "");
    reset_bases();
}

/* READ, WRITE, REWRITE, DELETE or START of a file that is not open: closed
 * already, or its OPEN failed. Going on would branch through a DCB or ACB that
 * is not filled in, to an 0C1 somewhere outside the program; COBNOP says which
 * file it is and ends the program. DCBOFLGS and ACBOFLGS are both at +48. */
static void gen_open_check(const File *f)
{
    char b[64], lok[16];
    snprintf(lok, sizeof lok, "L%04d", ++genlabel);
    if (may_be_empty(f)) {
        snprintf(b, sizeof b, "%sE,X'01'", f->label); asm_line("", "CLI", b, "open, with no records?");
        asm_line("", "BE", lok, "");
    }
    if (f->optional && !f->vsam) {
        snprintf(b, sizeof b, "%sA,X'01'", f->label); asm_line("", "CLI", b, "OPTIONAL, and absent?");
        asm_line("", "BE", lok, "");
    }
    snprintf(b, sizeof b, "%s+48,X'10'", f->label);
    asm_line("", "TM", b, "is the file open?");
    asm_line("", "BO", lok, "");
    snprintf(b, sizeof b, "1,=CL8'%s'", f->ddname);
    asm_line("", "LA", b, "");
    asm_line("", "L", "15,VNOP", "no: say so and end");
    asm_line("", "BALR", "14,15", "COBNOP");
    asm_line(lok, "DS", "0H", "");
    use_nop = 1;
}

/* OPEN I-O of a cluster that has never held a record: VSAM will only load it,
 * and refuses any request by key, though COBOL may WRITE to it or READ it by
 * key like any other file. So a record is loaded -- the record area as it is
 * -- and erased. R15 is 0 after an OPEN that worked, and still is. */
static void gen_open_empty(const File *f)
{
    char b[128], lok[16], rn[10], g[64]; Sym c;
    const Sym *a = posn_arg(f, &c);
    snprintf(lok, sizeof lok, "L%04d", ++genlabel);
    rpl_name(f, 0, rn, sizeof rn);
    asm_line("", "LTR", "15,15", "");
    asm_line("", "BNZ", lok, "");
    snprintf(b, sizeof b, "ACB=%s,OBJECT=DATA,FIELDS=ENDRBA,AREA=VSFB,LENGTH=4", f->label);
    asm_line("", "SHOWCB", b, "");
    asm_line("", "ICM", "0,15,VSFB", "has it ever held a record?");
    asm_line("", "BNZ", "*+6", "");
    asm_line("", "LTR", "15,15", "");
    asm_line("", "LA", "15,0", "the OPEN worked");
    asm_line("", "BNZ", lok, "");
    if (f->org == 2) {
        need_sym_base(a);
        field_ref_m(a, NULL, FR_RX, 4, 6, g, sizeof g);
        snprintf(b, sizeof b, "3,%s", g); asm_line("", "L", b, "VSAM will put a number there");
    }
    snprintf(b, sizeof b, "RPL=%s,OPTCD=(SEQ,NUP)", rn); asm_line("", "MODCB", b, "");
    snprintf(b, sizeof b, "RPL=%s", rn);                 asm_line("", "PUT", b, "load one record");
    snprintf(b, sizeof b, "(%s)", f->label);
    asm_line("", "CLOSE", b, ""); asm_line("", "OPEN", b, "");
    snprintf(b, sizeof b, "RPL=%s,OPTCD=(SEQ,UPD)", rn); asm_line("", "MODCB", b, "");
    snprintf(b, sizeof b, "RPL=%s", rn);
    asm_line("", "GET", b, ""); asm_line("", "ERASE", b, "and take it out");
    rpl_mark(f, rn);
    rpl_endreq(rn, "");
    if (f->access == 1) { snprintf(b, sizeof b, "RPL=%s,OPTCD=(DIR,UPD,KEQ)", rn); asm_line("", "MODCB", b, ""); }
    if (f->org == 2) { snprintf(b, sizeof b, "3,%s", g); asm_line("", "ST", b, "as it was"); }
    asm_line("", "SR", "15,15", "");
    asm_line(lok, "DS", "0H", "");
    reset_bases();
}

/* The length of the record about to be written: the one named, as it is now. */
static void gen_vsam_reclen(const File *f, const char *rpl, const Sym *rec)
{
    char b[64];
    if (!f->reclens) return;
    if (var_len(rec)) { gen_var_len(rec, 1); asm_line("", "LR", "2,1", ""); }
    else { snprintf(b, sizeof b, "2,%s", intern_half(rec->bytes)); asm_line("", "LH", b, ""); }
    snprintf(b, sizeof b, "RPL=%s,RECLEN=(2)", rpl);
    asm_line("", "MODCB", b, "this record's length");
    reset_bases();
}

static void resolve_file_use(void)
{
    for (int i = 0; i < nfile; i++) {
        File *f = &files[i];
        if (f->vsam) {
            for (int k = 0; k < nstmt; k++)
                if ((stmts[k]->op == ST_READ || stmts[k]->op == ST_START) && stmts[k]->dst == i) f->reads = 1;
            if (f->org == 1 && f->access == 0 && f->opened_io)
                for (int k = 0; k < nstmt; k++)
                    if (stmts[k]->op == ST_REWRITE && stmts[k]->dst == i) {
                        char lb[16], len[16];
                        f->keepkey = 1;
                        snprintf(lb, sizeof lb, "KL%03d", i);
                        snprintf(len, sizeof len, "CL%d", syms[f->key_sym]->bytes);
                        pend(lb, "DS", len, "the key of the record last READ");
                        break;
                    }
            if (f->access == 2 && f->opened_io) {
                int next = 0, upd = 0;
                for (int k = 0; k < nstmt; k++) {
                    if (stmts[k]->dst != i) continue;
                    if (stmts[k]->op == ST_READ && stmts[k]->read_next) next = 1;
                    if (stmts[k]->op == ST_REWRITE || stmts[k]->op == ST_DELETE || stmts[k]->op == ST_WRITE) upd = 1;
                }
                if (next && upd) {
                    char lb[16], len[16]; Sym cell;
                    f->posn = 1;
                    snprintf(len, sizeof len, "CL%d", posn_arg(f, &cell)->bytes);
                    snprintf(lb, sizeof lb, "KY%03d", i); pend(lb, "DS", len, "READ NEXT's place: the key,");
                    snprintf(lb, sizeof lb, "KT%03d", i); pend(lb, "DS", len, "");
                    snprintf(lb, sizeof lb, "KM%03d", i); pend(lb, "DC", "X'00'", "0 the next is at it, 2 after it, 3 none");
                    snprintf(lb, sizeof lb, "KZ%03d", i); pend(lb, "DC", "X'00'", "1: a keyed update has moved VSAM off it");
                    snprintf(lb, sizeof lb, "KS%03d", i); pend(lb, "DC", "X'00'", "1: START or OPEN found it, not yet read");
                }
            }
            if (f->nalt && f->opened_io)
                for (int k = 0; k < nstmt; k++)
                    if ((stmts[k]->op == ST_READ || stmts[k]->op == ST_START) && stmts[k]->dst == i && stmts[k]->altkey)
                        die("a file opened I-O cannot be read by an ALTERNATE RECORD KEY in this program: this "
                            "VSAM keeps a base and its paths from being open together while the base is open "
                            "for output. Update by the RECORD KEY here -- VSAM maintains the alternate indexes "
                            "-- and read by alternate keys in a program that opens the file INPUT");
            continue;
        }
        if (!f->opened_io || f->isam) continue;
        /* Updating a sequential file in place is QSAM's own update mode, not
         * BSAM: OPEN UPDAT, GET in locate mode, PUTX to write the block back.
         * BSAM would hand us raw blocks to deblock and rewrite by hand; QSAM
         * already does that, and blocked datasets and a short last block come
         * out right for free. */
        f->update = 1;
        if (f->opened_input || f->opened_output || f->opened_extend)
            die("a sequential file opened I-O cannot also be opened INPUT, "
                "OUTPUT or EXTEND -- update mode needs its own DCB");
        if (f->has_write)
            die("a sequential file opened I-O is read and rewritten, not "
                "written -- WRITE is for OUTPUT and EXTEND");
        if (f->reclen > 256)
            die("a record wider than 256 bytes needs a split MVC to be "
                "updated in place, which is not implemented");
    }
}

/* STOP RUN, or GOBACK for a subprogram: the epilogue. Also what falling
 * off the end of the last paragraph does (#39): before, control ran on into
 * the constants region. */
/* goback: GOBACK or EXIT PROGRAM in a program that may be called again,
 * which leaves the runtime's SYSOUT open for the caller. STOP RUN closes
 * it whatever the program is: one compiled with PROCEDURE DIVISION USING
 * may be the job step itself, taking the EXEC PARM that way, and its
 * output must be complete when it returns to MVS. A caller that carries on
 * after a subprogram's STOP RUN reopens SYSOUT on its next DISPLAY. */
/* STOP literal: a WTOR of the literal, and a WAIT for the answer. The
 * parameter list is laid down in the code with a branch around it -- the
 * text may be 120 characters and would not go through the macro's operand
 * -- and SVC 35 is what WTOR MF=E issues: reply length and address, the
 * ECB, then the message as WTO takes it. */
static int nstoplit;
static void gen_stop_literal(const char *text)
{
    char b[96], l[4][12], msg[140];
    int n = nstoplit++;
    snprintf(l[0], sizeof l[0], "STPL%04d", n);
    snprintf(l[1], sizeof l[1], "STPE%04d", n);
    snprintf(l[2], sizeof l[2], "STPR%04d", n);
    snprintf(l[3], sizeof l[3], "STPX%04d", n);
    if (strlen(text) + 13 <= 120) snprintf(msg, sizeof msg, "COBC370 STOP %s", text);
    else snprintf(msg, sizeof msg, "%s", text);
    int len = (int)strlen(msg);
    asm_comment(" STOP literal: to the operator, and wait for the reply");
    asm_line("", "B", l[3], "");
    asm_line("", "DS", "0F", "");
    snprintf(b, sizeof b, "AL1(8),AL3(%s)", l[2]);
    asm_line(l[0], "DC", b, "reply length and area");
    snprintf(b, sizeof b, "A(%s)", l[1]);
    asm_line("", "DC", b, "the ECB");
    snprintf(b, sizeof b, "AL2(%d),AL2(0)", len + 4);
    asm_line("", "DC", b, "message length, MCS flags");
    emit_split_dc("", msg, len, "");
    asm_line(l[1], "DC", "F'0'", "");
    asm_line(l[2], "DC", "CL8' '", "");
    snprintf(b, sizeof b, "%s,%s", l[1], l[1]);
    asm_line(l[3], "XC", b, "");
    snprintf(b, sizeof b, "1,%s", l[0]);
    asm_line("", "LA", b, "");
    asm_line("", "SVC", "35", "WTOR");
    snprintf(b, sizeof b, "ECB=%s", l[1]);
    asm_line("", "WAIT", b, "");
}

/* Branch to lab if this program is the main one (main 1) or was called (main
 * 0). Only the run can tell: a called program need not have a USING, and a main
 * program with one takes the PARM. The system starts a main program with R14 at
 * an SVC 3; no CALL returns to one. Uses R14. */
static void gen_br_main(int main, const char *lab)
{
    char no[16];
    asm_line("", "L", "14,4(13)", "the caller's save area");
    asm_line("", "L", "14,12(14)", "where this program returns to");
    snprintf(no, sizeof no, "L%04d", ++genlabel);
    asm_line("", "CLI", "0(14),X'0A'", "an SVC 3: the system started it");
    asm_line("", "BNE", main ? no : lab, "");
    asm_line("", "CLI", "1(14),X'03'", "");
    asm_line("", main ? "BE" : "BNE", lab, "");
    if (main) asm_line(no, "DS", "0H", "called by another program");
}

static void gen_stop_run(int has_display, int goback)
{
    asm_comment(goback ? " GOBACK" : " STOP RUN");
    if (has_display) {
        char lb[16];
        if (goback) { snprintf(lb, sizeof lb, "L%04d", ++genlabel); gen_br_main(0, lb); }
        asm_line("", "L", "15,VTERM", "close anything the runtime opened");
        asm_line("", "BALR", "14,15", "");
        if (goback) asm_line(lb, "DS", "0H", "");
    }
    /* RETURN-CODE, if the program ever named it, is the step's
     * condition code -- IBM passes it back in R15. It must be loaded
     * BEFORE the registers are restored, since the restore overwrites
     * R15's base and the halfword is addressed off it. */
    if (retcode_sym >= 0) {
        /* RETURN-CODE is the step's condition code, handed back in
         * R15. Two things constrain the order. The value is addressed
         * off a base locator, so it must be loaded while the bases
         * still hold -- that is, before the registers are restored.
         * And the usual LM 14,12,12(13) reloads R15 along with the
         * rest, which would discard it. So the restore is split: R14
         * and R0-R12 come back individually and R15 is left alone,
         * which is what IBM's own epilogue does. */
        char rf[96], rb[128];
        field_ref_m(syms[retcode_sym], NULL, FR_RX, 2, 6, rf, sizeof rf);
        snprintf(rb, sizeof rb, "15,%s", rf);
        asm_line("", "LH", rb, "RETURN-CODE -> the step's condition code");
    } else if (!goback)
        asm_line("", "SR", "15,15", "return code 0");
    if (!goback) {
        /* STOP RUN ends the run unit, from a called program as from the
         * main one (II-71; IKFCBL00 does the same, measured). EXIT is
         * what the main program's return would reach anyway -- the
         * system hands it an R14 that points at an SVC 3 -- and from a
         * called program it ends the program the system started, with
         * every CALL between. R15 is the condition code. */
        asm_line("", "SVC", "3", "EXIT: the run unit ends");
        return;
    }
    if (retcode_sym >= 0) {
        asm_line("", "L", "13,4(13)", "restore caller's save area");
        asm_line("", "L", "14,12(13)", "caller's return address");
        asm_line("", "LM", "0,12,20(13)", "caller's R0-R12; R15 keeps the code");
    } else {
        asm_line("", "L", "13,4(13)", "restore caller's save area");
        asm_line("", "LM", "14,12,12(13)", "restore caller's registers");
        asm_line("", "SR", "15,15", "return code 0");
    }
    asm_line("", "BR", "14", "return to caller");
}

/* What cells kept beside the code add to the sentence at stmts[i], at most.
 * A sentence cannot be split over two blocks, so one with a hundred PERFORMs
 * keeps its cells in the constants region: beside the code they could take
 * it past the 4K it otherwise fits. */
#define LOCAL_ROOM 512
/* The order the statements are written in: as parsed, but for the parts of a
 * SORT or MERGE. They go after the sentence the statement is in, branched
 * around (ORD_AROUND ... ORD_PAST), so that neither the statement nor an IF it
 * is nested in has to reach across them. */
#define ORD_AROUND (-1)
#define ORD_PAST   (-2)
static int *statement_order(int *count)
{
    int *o = malloc(((size_t)nstmt * 3 + 1) * sizeof *o), n = 0;
    int *late = malloc(((size_t)nstmt + 1) * sizeof *late), nlate = 0;
    if (!o || !late) limit("not enough storage for the statements");
    for (int i = 0; i <= nstmt; i++) {
        if (nlate && (i == nstmt || stmts[i]->new_sentence || stmts[i]->op == ST_PARA)) {
            o[n++] = ORD_AROUND;
            for (int k = 0; k < nlate; k++) o[n++] = late[k];
            o[n++] = ORD_PAST;
            nlate = 0;
        }
        if (i == nstmt) break;
        o[n++] = i;
        const Stmt *st = stmts[i];
        if (st->op == ST_SORT || (st->op == ST_MERGE && st->imm == 6))
            while (i + 1 < st->lab3) late[nlate++] = ++i;
    }
    free(late);
    *count = n;
    return o;
}

static long sentence_cells(int i, int calls)
{
    long n = 0;
    for (int k = i; k < nstmt; k++) {
        if (k > i && (stmts[k]->new_sentence || stmts[k]->op == ST_PARA)) break;
        if (stmts[k]->op == ST_LABEL) continue;
        /* A local range exit adds a pointer and one load on both the
         * entry and return paths. Budget these with the saved exit cell. */
        n += stmts[k]->op == ST_PERFORM ? 52 : 7;
        if (calls && stmts[k]->op == ST_CALL) n += 4 * stmts[k]->ndop + 15;
    }
    return n;
}

/* Where an INSPECT operand is: the item, past a leading separate sign, or a
 * copy without the overpunch. EXAMINE compares the bytes as they are, which
 * is what IKFCBL00's does. */
static void ins_operand_ref(int sym, int len, int unsign, char *g, size_t n)
{
    const Sym *sy = syms[sym];
    char b[128], ref[64], cell[16];
    need_sym_base(sy);
    field_ref_m(sy, NULL, FR_SS_NOLEN, len, 2, ref, sizeof ref);
    if (!unsign || !ins_signed(sy) || (sy->sgn_sep && !sy->sgn_lead)) {
        snprintf(g, n, "%s", ref);
        return;
    }
    snprintf(cell, sizeof cell, "ISG%04d", ++genlabel);
    snprintf(b, sizeof b, "CL%d", sy->bytes);
    pend(cell, "DS", b, "a signed INSPECT operand, as its digits");
    snprintf(b, sizeof b, "%s(%d),%s", cell, sy->bytes, ref);
    asm_line("", "MVC", b, "");
    if (sy->sgn_sep) { snprintf(g, n, "%s+1", cell); return; }
    snprintf(b, sizeof b, "%s+%d,X'F0'", cell, sy->sgn_lead ? 0 : sy->bytes - 1);
    asm_line("", "OI", b, "without its sign");
    snprintf(g, n, "%s", cell);
}

static void generate(void)
{
    char b[200], lab[24];
    int has_display = 0;
    long call_cells = 0;
    int procedure_steps = 0;
    resolve_file_use();
    for (int i = 0; i < nstmt; i++) {
        if (stmts[i]->op != ST_PARA && stmts[i]->op != ST_LABEL) procedure_steps++;
        if (stmts[i]->op == ST_DISPLAY_LIT || stmts[i]->op == ST_DISPLAY_ID || stmts[i]->tod_refresh
            || stmts[i]->op == ST_EXHIBIT || stmts[i]->op == ST_TRACE)
            has_display = 1;            /* TIME-OF-DAY needs the runtime's COBADT */
        if (stmts[i]->op == ST_CALL) {
            call_cells += 4 * (stmts[i]->ndop ? stmts[i]->ndop : 1);
            if (stmts[i]->src < 0) call_cells += 4;
        }
    }
    /* A program with at least one full page of CALL-specific cells can keep
     * them near their callers, freeing the shared constants bases. */
    int inline_call_cells = call_cells >= CHUNK, call_now = 0;
    /* At one potential fullword per statement, a large procedure could
     * spend two constants windows on branches and saved addresses. */
    local_procedure_cells = procedure_steps >= 2 * CHUNK / 4;

    asm_comment("---------------------------------------------------------------");
    {
        /* Always the base name. A comment may not reach column 72 and an
         * absolute path easily does -- but the better reason is that where
         * somebody keeps their source tree is not a property of the program,
         * and putting it here makes the generated code differ between two
         * checkouts of the same commit. */
        const char *sn = src.name, *slash = strrchr(sn, '/');
        if (slash) sn = slash + 1;
        snprintf(b, sizeof b, " Generated by cobc370 from %.40s", sn);
    }
    asm_comment(b);
    asm_comment(" Standard OS/360 entry linkage. SYS1.COBLIB is never referenced.");
    if (has_display || nreport)
        asm_comment(" DISPLAY and report output are served by our own COBRT runtime.");
    asm_comment("---------------------------------------------------------------");

    take_name(progid);
    for (int i = 0; i < nstmt; i++)
        if (stmts[i]->op == ST_CALL && stmts[i]->src < 0) take_name(stmts[i]->para);
    asm_line(progid, "CSECT", "", "");
    asm_line("", "STM", "14,12,12(13)", "save caller's registers");
    asm_line("", "BALR", "12,0", "first code base");
    /* BALR loads the address of the NEXT instruction, so the base label has to
       sit after it. Labelling the BALR itself puts every displacement two
       bytes out. */
    asm_line("COBBEG", "EQU", "*", "");
    asm_line("B0000", "EQU", "COBBEG", "the first code block");
    asm_line("", "USING", "COBBEG,12", "");
    cur_block = 0; nblock = 1; est_pc = 0; blk_start = 0; in_code = 1;
    for (int k = 0; k < MAXPARA; k++) para_block[k] = -1;
    memset(used_pa, 0, sizeof used_pa); memset(used_sv, 0, sizeof used_sv);
    memset(used_cb, 0, sizeof used_cb);
    memset(used_exit, 0, sizeof used_exit);
    for (int k = 0, crowded = 0; k < nstmt; k++) {
        if (k == 0 || stmts[k]->new_sentence || stmts[k]->op == ST_PARA)
            crowded = sentence_cells(k, inline_call_cells) > LOCAL_ROOM;
        if (crowded && stmts[k]->op == ST_PERFORM) shared_exit[stmts[k]->src] = 1;
    }
    /* The constants region, after all the code, on R11 and R10 for good. */
    asm_line("", "B", "PRO001", "");
    asm_line("PROCON", "DC", "A(COBCON)", "");
    asm_line("PRO001", "L", "11,PROCON", "the constants region");
    asm_line("", "LA", "10,2048(,11)", "and its second 4K");
    asm_line("", "LA", "10,2048(,10)", "");
    asm_line("", "USING", "COBCON,11", "");
    asm_line("", "USING", "COBCON+4096,10", "");
    {
        int nchunk = (wslen + CHUNK - 1) / CHUNK;
        if (nchunk <= 1 && nlinkarea == 0) {
            nbase_live = 1; con_limit = 12288;
            asm_line("", "LA", "9,2048(,10)", "and its third 4K: one data base is enough");
            asm_line("", "LA", "9,2048(,9)", "");
            asm_line("", "USING", "COBCON+8192,9", "");
        } else { nbase_live = NBASE; con_limit = 8192; }
    }
    asm_line("", "ST", "13,SAVEAREA+4", "backward chain to caller");
    asm_line("", "LA", "0,SAVEAREA", "");
    asm_line("", "ST", "0,8(13)", "forward chain from caller");
    asm_line("", "LR", "13,0", "our save area is now current");

    if (nusing) {
        /* OS/360 linkage: R1 points at a list of fullword addresses, one per
         * argument, and R1 has survived the entry sequence untouched. Each is
         * stashed in that parameter's base cell; from then on a LINKAGE item is
         * addressed exactly like WORKING-STORAGE, just off a different cell. */
        asm_comment(" PROCEDURE DIVISION USING: the caller's parameter list");
        for (int k = 0; k < nusing; k++) {
            char b2[64];
            snprintf(b2, sizeof b2, "0,%d(0,1)", k * 4);
            asm_line("", "L", b2, "");
            snprintf(b2, sizeof b2, "0,PBL%04d", syms[using_parm[k]]->link_area);
            asm_line("", "ST", b2, syms[using_parm[k]]->name);
        }
    }
    if (curdate_sym >= 0) {
        /* Filled once, on entry. ANS COBOL refreshes the register at every
         * reference; this does not, which for a batch report is arguably the
         * better answer -- every page carries the same date even if the run
         * crosses midnight. Worth knowing rather than assuming. */
        const Sym *cd = syms[curdate_sym];
        char fr[64];
        asm_comment(" CURRENT-DATE, from the system clock");
        need_sym_base(cd);
        field_ref_m(cd, NULL, FR_RX, cd->bytes, 6, fr, sizeof fr);
        snprintf(b, sizeof b, "1,%s", fr);
        asm_line("", "LA", b, "");
        asm_line("", "L", "15,VDATE", "");
        asm_line("", "BALR", "14,15", "");
        reset_bases();
    }
    if (uses_switches && !is_subprogram) {
        /* Before anything else touches R1: on entry to a main program it holds
         * the OS parameter list, which is where the UPSI string arrives. A
         * called program gets its caller's list instead, or nothing, so its
         * switches stay off -- there is nowhere for them to come from. */
        asm_line("", "CLI", "0(14),X'0A'", "R14 at an SVC 3: the system started it");
        asm_line("", "BNE", "PROSUB", "");
        asm_line("", "CLI", "1(14),X'03'", "");
        asm_line("", "BNE", "PROSUB", "called: it has no PARM");
        asm_line("", "L", "15,VUPSI", "");
        asm_line("", "BALR", "14,15", "read the PARM");
        asm_line("", "STC", "15,UPSIB", "the eight switches");
        asm_line("PROSUB", "DS", "0H", "");
    }
    /* The program mask. MVS dispatches a problem program with decimal overflow
     * enabled, so a ZAP of a value into a packed item too short for it took
     * an 0CA -- where COBOL, and IKFCBL00, truncate on the left. Clear the
     * whole mask: fixed-point overflow goes the same way, and the two
     * floating-point bits mean nothing here. */
    asm_line("", "SR", "0,0", "");
    asm_line("", "SPM", "0", "no overflow interrupts: high-order truncation");
    if (gen_lines) {
        /* Armed for every program interruption there is, and armed *here*:
         * the SPIE macro works through R1, which on entry to a subprogram is
         * the caller's parameter list. Arming before picking that up cost the
         * CALL roundtrip an S0C4 -- the linkage section had been filled from
         * whatever SPIE left behind. */
        /* Not codes 8, 10, 13 and 14: those are the maskable interruptions,
         * and naming them in a SPIE turns their program-mask bits ON. That is
         * how every packed result too wide for its item came to abend 0CA
         * instead of truncating -- the SPM above was being undone here. */
        /* Once per load module, not once per entry. The SPIE is an SVC, and
         * a subprogram entered a million times paid for it a million times:
         * the whole of a 30x gap against IBM on a CALL benchmark. The cost
         * of arming once is attribution -- after a callee has run, its exit
         * stays armed, so a later check in the caller is reported against
         * the callee's line table; the offset in the message is still true. */
        asm_line("", "CLI", "SPIEDONE,X'01'", "already armed?");
        asm_line("", "BE", "SPIEARMD", "the macro is several instructions: a label, not *+n");
        asm_line("", "SPIE", "COBSPIE,((1,7),9,(11,12),15)", "report program checks by line");
        asm_line("", "MVI", "SPIEDONE,X'01'", "");
        asm_line("SPIEARMD", "DS", "0H", "");
    }

    int ndlit = 0, cur_para = -1, nret = 0;
    gen_use_nret = &nret;
    genlabel = nlabel;
    linetab = calloc(nstmt + 1, sizeof *linetab);
    if (!linetab) limit("not enough storage for the line table");
    if (ndecl > 0 && decl_end_para >= 0) {
        /* Declaratives come first in the source and must not be fallen into --
         * syntax rule 3 on IV-32 keeps control from crossing either way. */
        asm_comment(" branch around the declaratives");
        branch_para(decl_end_para, "");
    }
    int norder, around = 0;
    int *order = statement_order(&norder);
    for (int oi = 0; oi < norder; oi++) {
        int i = order[oi];
        if (i == ORD_AROUND) {
            char cell[16], lab[16];
            around = ++genlabel;
            snprintf(cell, sizeof cell, "SX%04d", around);
            snprintf(lab, sizeof lab, "A(L%04d)", around);
            pend(cell, "DC", lab, "past the parts of a SORT or MERGE");
            snprintf(b, sizeof b, "15,%s", cell);
            asm_line("", "L", b, "past the parts of the SORT or MERGE");
            asm_line("", "BR", "15", "");
            reset_bases();
            continue;
        }
        if (i == ORD_PAST) {
            char lab[16];
            snprintf(lab, sizeof lab, "L%04d", around);
            end_block(1);
            asm_line(lab, "DS", "0H", "");
            start_block("the program goes on after a SORT or MERGE");
            reset_bases();
            continue;
        }
        Stmt *st = stmts[i];
        if (st->line > 0) gen_line = st->line;
        if (st->blk == 1 && est_pc - blk_start > 1200) {
            end_block(1);
            start_block("a new code block: a SORT or MERGE");
            reset_bases();
        }
        /* A block that has grown long ends at the next sentence: nothing
         * branches within a paragraph across a period, so the new block is
         * only ever fallen into. */
        if (st->new_sentence || st->op == ST_PARA) {
            int room = sentence_cells(i, inline_call_cells) <= LOCAL_ROOM;
            local_now = local_procedure_cells && room;
            call_now  = inline_call_cells && room;
        }
        if (st->new_sentence && st->op != ST_PARA
            && (est_pc - blk_start > (local_now || call_now ? 2048 - LOCAL_ROOM : 2048)
                /* or its literals have: they are to fit behind it */
                || (blk_lit_bytes && est_pc - blk_start + blk_lit_bytes > 3000))) {
            end_block(1);
            start_block("a new code block: the paragraph is long");
        }
        /* A sentence is never split, so one longer than the room a block
         * has left would run past what its base reaches -- an IF with a
         * hundred statements in its arms after a long stretch of code. The
         * estimate errs large, so this fires before the assembler would (#36). */
        if (cur_block >= 0 && est_pc - blk_start > 4000) {
            char m[160];
            snprintf(m, sizeof m, "the sentence at line %d, with what came before it in the "
                     "paragraph, is more code than one 4K block holds: split the "
                     "paragraph or the sentence", st->line);
            die(m);
        }
        /* Which USE procedure could take an error on this statement. */
        gen_use_decl = -1;
        switch (st->op) {
        case ST_READ: case ST_WRITE: case ST_REWRITE: case ST_DELETE: case ST_START:
            if (!st->had_atend && !st->had_invalid) gen_use_decl = decl_for(st->dst);
            break;
        case ST_OPEN: case ST_CLOSE:
            gen_use_decl = decl_for(st->dst);
            break;
        }
        /* One label per statement, so a program check can be reported as a
         * line number rather than an address. The label costs nothing in the
         * object; the table it feeds is emitted at the end and is what the
         * SPIE exit walks. */
        if (gen_lines && st->line > 0 &&
            st->op != ST_LABEL && st->op != ST_PARA) {
            char sl[16];
            snprintf(sl, sizeof sl, "T%04d", nlinetab);
            asm_line(sl, "DS", "0H", "");
            /* A label each, and as370 holds about 32,000 of all kinds. */
            if (nlinetab >= MAXLINETAB)
                limit("more than 24576 statements: compile with -s, which leaves out the table "
                      "of line numbers for a program check");
            linetab[nlinetab++] = st->line;
            if (st->line > 32767) linetab_wide = 1;
        }
        if (st->op == ST_PARA && cur_para >= 0 && paras[cur_para].is_range_end) {
            emit_range_end(cur_para);
            reset_bases();
        }
        for (int k = st->frz_first; k < st->frz_first + st->frz_n; k++) {
            /* As bytes, whatever they are. */
            Sym to = *syms[frozen[k].to], from = *syms[frozen[k].from.sym];
            asm_comment(" an operand this statement also stores into: its value now");
            to.is_alpha = from.is_alpha = 1; to.is_group = from.is_group = 0;
            to.edited = from.edited = to.just = from.just = 0;
            gen_move_alpha(&to, NULL, &from, frozen[k].from.sub);
        }
        if (st->tod_refresh) {
            /* COBADT's TIME is HHMMSSth into ZWK; the register is the first six. */
            const Sym *td = syms[tod_sym];
            char fr[64];
            use_adt = 1;
            asm_comment(" TIME-OF-DAY, from the clock");
            asm_line("", "LA", "1,ADTP3", "");
            asm_line("", "L", "15,VADT", "");
            asm_line("", "BALR", "14,15", "");
            need_sym_base(td);
            field_ref_m(td, NULL, FR_SS_NOLEN, 6, 6, fr, sizeof fr);
            snprintf(b, sizeof b, "%s(6),ZWK", fr);
            asm_line("", "MVC", b, "HHMMSS");
            reset_bases();
        }
        switch (st->op) {
        case ST_PARA: {
            reset_bases();
            char p[16];
            snprintf(p, sizeof p, "P%04d", st->dst);
            snprintf(b, sizeof b, " %s.", st->para);
            asm_comment(b);
            end_block(1);
            asm_line(p, "DS", "0H", "");
            start_block("this paragraph's code base");
            para_block[st->dst] = cur_block;
            cur_para = st->dst;
            gen_segno = paras[st->dst].segno;
            if (use_segs) {
                int sg = gen_segno, any = 0;
                for (int k = 0; k < npara; k++)
                    if (paras[k].altered && paras[k].segno == sg && sg >= 50) any = 1;
                char sk[16];
                if (any) {
                    snprintf(sk, sizeof sk, "L%04d", ++genlabel);
                    snprintf(b, sizeof b, "SEGCUR,%d", sg); asm_line("", "CLI", b, "from another segment?");
                    asm_line("", "BE", sk, "");
                    for (int k = 0; k < npara; k++) {
                        if (!paras[k].altered || paras[k].segno != sg) continue;
                        snprintf(b, sizeof b, "AL%04d(4),AI%04d", k, k);
                        asm_line("", "MVC", b, "independent: its GO TO as written");
                    }
                    asm_line(sk, "DS", "0H", "");
                }
                snprintf(b, sizeof b, "SEGCUR,%d", sg); asm_line("", "MVI", b, "the segment control is in");
            }
            if (use_trace) {
                /* READY TRACE: each procedure-name reached prints its card
                 * number, alone on a line, as IKFCBL00's does. */
                char sk[16], num[16];
                snprintf(sk, sizeof sk, "L%04d", ++genlabel);
                int n = snprintf(num, sizeof num, "%d", paras[st->dst].card);
                asm_line("", "CLI", "TRCFLG,1", "READY TRACE in effect?");
                asm_line("", "BNE", sk, "");
                snprintf(b, sizeof b, "DSPBUF(%d),%s", n, procedure_literal(num, n, n));
                asm_line("", "MVC", b, "the card number");
                snprintf(b, sizeof b, "1,%d", n); asm_line("", "LA", b, "");
                asm_line("", "STH", "1,EXLEN", "");
                asm_line("", "LA", "1,EXPARM", "");
                asm_line("", "L", "15,VDISP", "");
                asm_line("", "BALR", "14,15", "");
                asm_line(sk, "DS", "0H", "");
            }
            break;
        }
        case ST_EXIT:
            asm_comment(" EXIT");
            break;
        case ST_LABEL: {
            reset_bases();
            char l[16]; snprintf(l, sizeof l, "L%04d", st->dst);
            if (st->blk == 2) end_block(1);
            asm_line(l, "DS", "0H", "");
            if (st->blk == 2) start_block("reached by its address");
            break;
        }
        case ST_BRANCH: {
            char l[16]; snprintf(l, sizeof l, "L%04d", st->dst);
            asm_line("", "B", l, "");
            break;
        }
        case ST_IFTEST:
            asm_comment(" IF");
            gen_cond(st->cond, st->dst, 0);
            break;
        case ST_OPEN: {
            File *f = &files[st->dst];
            snprintf(b, sizeof b, " OPEN %s %s",
                     st->src == 1 ? "INPUT" : st->src == 2 ? "OUTPUT"
                                  : st->src == 3 ? "I-O" : "EXTEND", f->name);
            asm_comment(b);
            if (f->vsam) {
                /* VSAM takes its mode from the ACB's MACRF, so OPEN names only
                 * the control block. The paths of the alternate keys open with
                 * it for INPUT and I-O; a load (OUTPUT) leaves them shut, since
                 * VSAM does not maintain an alternate index while the base is
                 * being created -- BLDINDEX does that afterwards. */
                int nmodes = !!f->opened_input + !!f->opened_output + !!f->opened_io + !!f->opened_extend;
                char lmod[16] = "";
                if (f->opened_output && (nmodes > 1 || any_order_load(f))) {
                    /* One static ACB serves every OPEN of the file, so its
                     * assembled MACRF was the union of the program's modes:
                     * the OUT,RST of an OPEN OUTPUT emptied the cluster again
                     * at the OPEN INPUT that followed (#37). MODCB sets the
                     * mode for this OPEN while the ACB is shut. OUT for the
                     * modes that read, too: the retrieval RPL may say UPD. */
                    snprintf(b, sizeof b, "ACB=%s,MACRF=(%s,%s,%s)", f->label,
                             f->org == 0 ? "ADR" : "KEY",
                             f->access == 2 || (f->access == 1 && (f->opened_output || f->opened_io)) ? "SEQ,DIR"
                             : f->access == 1 ? "DIR" : "SEQ",
                             st->src == 2 && !f->nalt ? "OUT,RST" : "OUT,NRS");
                    asm_line("", "MODCB", b, "this OPEN's mode: MACRF is replaced whole");
                    snprintf(lmod, sizeof lmod, "L%04d", ++genlabel);
                    asm_line("", "LTR", "15,15", "");
                    asm_line("", "BNZ", lmod, "a MODCB that failed is an OPEN that failed");
                }
                if (f->has_write && f->opened_output
                    && (f->access == 2 ? f->opened_io || any_order_load(f) : f->access == 1 && f->org != 2)) {
                    /* A DYNAMIC or RANDOM file's insert string is DIR, so that a keyed
                     * GET after a WRITE finds no sequential hold in its way;
                     * but a cluster being loaded (OPEN OUTPUT: RST, or empty)
                     * takes only sequential PUTs -- feedback 116 for a direct
                     * one (#37). The string is SEQ while the file is being
                     * created and DIR for every other OPEN. */
                    /* An RRDS takes a direct PUT in load mode too, and needs
                     * one: a sequential PUT would ignore the RELATIVE KEY. */
                    int seq = (st->src == 2 && f->org != 2) || (f->access == 2 && !f->opened_io);
                    snprintf(b, sizeof b, "RPL=%s%c,OPTCD=(%s)", f->label, f->opened_io ? 'N' : 'R', seq ? "SEQ" : "DIR");
                    asm_line("", "MODCB", b, seq ? "insert sequentially: load mode" : "insert by key");
                }
                if (may_be_empty(f)) { snprintf(b, sizeof b, "%sE,X'00'", f->label); asm_line("", "MVI", b, ""); }
                if (any_order_load(f)) {
                    snprintf(b, sizeof b, "%sG,X'0%d'", f->label, st->src == 2);
                    asm_line("", "MVI", b, st->src == 2 ? "a load, no record in yet" : "not a load");
                }
                if (f->nalt && st->src == 1) {
                    /* INPUT: the base and its paths together. For I-O the
                     * base opens alone -- this VSAM will not have a path, or
                     * the alternate index itself, open in the same region
                     * while the base is open for output (ACB error 168, or
                     * an operation exception inside VSAM on the first GET
                     * when the base opened first) -- and VSAM maintains the
                     * alternate indexes through the base's upgrade set. */
                    int n = snprintf(b, sizeof b, "(%s", f->label);
                    for (int k = 0; k < f->nalt; k++) n += snprintf(b + n, sizeof b - n, ",,%sP%d", f->label, k + 1);
                    snprintf(b + n, sizeof b - n, ")");
                    asm_line("", "OPEN", b, "VSAM ACB and its paths");
                    snprintf(b, sizeof b, "%sV,X'01'", f->label); asm_line("", "MVI", b, "paths open");
                } else {
                    snprintf(b, sizeof b, "(%s)", f->label);
                    asm_line("", "OPEN", b, "VSAM ACB");
                    if (f->nalt) { snprintf(b, sizeof b, "%sV,X'00'", f->label); asm_line("", "MVI", b, "paths shut"); }
                }
                if (f->nalt) {
                    char rn[10]; rpl_name(f, 0, rn, sizeof rn);
                    rpl_set_ref(f, rn);              /* the prime key, VI-10 */
                }
                /* R15 = 4 is an open that succeeded with a warning in the
                 * ACB's error flag -- an empty cluster, a data set not closed
                 * properly last time -- and is not a failure. */
                asm_line("", "CH", "15,VSFOUR", "a warning?");
                asm_line("", "BNE", "*+6", "");
                asm_line("", "SR", "15,15", "then it opened");
                if (st->src == 3 && f->org != 0 && !f->nalt) gen_open_empty(f);
                if (st->src == 1 || (st->src == 3 && f->org == 0)) gen_open_input_empty(f);
                if (lmod[0]) asm_line(lmod, "DS", "0H", "");
                gen_vsam_status(f, NULL, vs_simple);
                if (f->posn) {
                    Sym c; int n = posn_arg(f, &c)->bytes;
                    snprintf(b, sizeof b, "KY%03d(%d),KY%03d", st->dst, n, st->dst);
                    asm_line("", "XC", b, "READ NEXT starts with the first record");
                    if (f->org == 2) { snprintf(b, sizeof b, "KY%03d+%d,X'01'", st->dst, n - 1); asm_line("", "MVI", b, ""); }
                    posn_set(f, "KM", 0, ""); posn_set(f, "KZ", 0, "");
                    posn_set(f, "KS", st->src == 3, "");
                }
                reset_bases();
                break;
            }
            char lskip[16]; lskip[0] = 0;
            if (f->optional && st->src == 1) {
                /* SELECT OPTIONAL: the DD may be absent. DEVTYPE says so
                 * without opening anything; the file is then marked absent,
                 * READ takes AT END at once and CLOSE does nothing. */
                use_devtype = 1;
                snprintf(lskip, sizeof lskip, "L%04d", ++genlabel);
                snprintf(b, sizeof b, "%sN,DVAREA", f->label);
                asm_line("", "DEVTYPE", b, "is the DD there?");
                asm_line("", "LTR", "15,15", "");
                snprintf(b, sizeof b, "%sA,X'00'", f->label); asm_line("", "MVI", b, "present");
                asm_line("", "BZ", "*+12", "");
                snprintf(b, sizeof b, "%sA,X'01'", f->label); asm_line("", "MVI", b, "absent: the file is empty");
                asm_line("", "B", lskip, "");
            }
            snprintf(b, sizeof b, "(%s,%s)", f->label,
                     st->src == 3 ? "UPDAT" : st->src == 4 ? "EXTEND"
                     : st->src == 1 ? (f->reversed ? "RDBACK" : "INPUT") : "OUTPUT");
            asm_line("", "OPEN", b, st->src == 3 ? "QSAM update mode" : st->src == 4 ? "append" : "");
            {
                /* MVS comes back from an OPEN it could not do -- no DD, the
                 * wrong DSORG -- with the DCB shut and DCBOFLGS' open bit off.
                 * The status was stored as 00 regardless, and the first READ
                 * went through the unopened DCB: 0C1 (#38). Status 30 and the
                 * USE procedure, as the standard has it; a program with
                 * neither cannot be told, so it ends here, with a message that
                 * names the file, instead of in the READ. */
                char lok[16], ldn[16];
                snprintf(lok, sizeof lok, "L%04d", ++genlabel);
                snprintf(ldn, sizeof ldn, "L%04d", ++genlabel);
                snprintf(b, sizeof b, "%s+48,X'10'", f->label);
                asm_line("", "TM", b, "DCBOFLGS: did it open?");
                asm_line("", "BO", lok, "");
                if (f->status_sym >= 0 || gen_use_decl >= 0) {
                    gen_file_status(f, "30");
                    gen_use_call();
                } else {
                    snprintf(b, sizeof b, "'COBC370: OPEN FAILED, DD %s',ROUTCDE=11", f->ddname);
                    asm_line("", "WTO", b, "");
                    asm_line("", "ABEND", "35", "");
                }
                asm_line("", "B", ldn, "");
                asm_line(lok, "DS", "0H", "");
                reset_bases();
                if (lskip[0]) asm_line(lskip, "DS", "0H", "");
                gen_file_status(f, "00");
                if (f->print && f->linage) {
                    /* The page starts over with the file: IV-15, the
                     * LINAGE-COUNTER is 1 when the file is opened (#38), the
                     * sizes are the items' values now, and the first page has
                     * its top margin too. */
                    gen_linage_sizes(f);
                    snprintf(b, sizeof b, "%sG(8),%sG+8", f->pbuf, f->pbuf);
                    asm_line("", "MVC", b, "the first page's sizes");
                    snprintf(b, sizeof b, "%sG+16(2),%sG+4", f->pbuf, f->pbuf);
                    asm_line("", "MVC", b, "its top margin is still to come");
                    const Sym *lc = syms[f->lc_sym];
                    need_sym_base(lc);
                    snprintf(b, sizeof b, "%s(2),=H'1'", lc->label);
                    asm_line("", "MVC", b, "LINAGE-COUNTER = 1 at OPEN");
                }
                if (f->isam != 2) { asm_line(ldn, "DS", "0H", ""); reset_bases(); }
                else snprintf(lskip, sizeof lskip, "%s", ldn);   /* closed below the GETMAIN */
            }
            if (f->isam == 2) {
                /* BISAM reads a whole BLOCK, not a record, and wants 16 bytes
                 * of working room in front of it. BLKSIZE is only known once
                 * OPEN has read the label, so the area is obtained here rather
                 * than assembled -- that way a BLOCK CONTAINS clause that is
                 * absent or wrong cannot corrupt storage. */
                snprintf(b, sizeof b, "0,%s+62", f->label);
                asm_line("", "LH", b, "DCBBLKSI, filled in by OPEN");
                asm_line("", "AH", "0,=H'16'", "ISAM's working prefix");
                asm_line("", "GETMAIN", "R,LV=(0)", "");
                snprintf(b, sizeof b, "1,DB%03d+12", st->dst);
                asm_line("", "ST", b, "area address into the DECB");
                asm_line(lskip, "DS", "0H", "");
                reset_bases();
            }
            break;
        }
        case ST_CLOSE: {
            File *f = &files[st->dst];
            snprintf(b, sizeof b, " CLOSE %s", f->name);
            asm_comment(b);
            char lsk[16]; lsk[0] = 0;
            if (f->optional) {
                snprintf(lsk, sizeof lsk, "L%04d", ++genlabel);
                snprintf(b, sizeof b, "%sA,X'01'", f->label);
                asm_line("", "CLI", b, "absent?");
                asm_line("", "BE", lsk, "nothing to close");
            }
            if (st->close_opt == 2) {
                snprintf(b, sizeof b, "%s", f->label);
                asm_line("", "FEOV", b, "CLOSE REEL/UNIT: force end of volume");
            } else if (f->nalt) {
                char lb[16], lj[16];
                snprintf(lb, sizeof lb, "L%04d", ++genlabel);
                snprintf(lj, sizeof lj, "L%04d", ++genlabel);
                snprintf(b, sizeof b, "%sV,X'01'", f->label);
                asm_line("", "CLI", b, "paths open?");
                asm_line("", "BNE", lb, "");
                int n = snprintf(b, sizeof b, "(%s", f->label);
                for (int k = 0; k < f->nalt; k++) n += snprintf(b + n, sizeof b - n, ",,%sP%d", f->label, k + 1);
                snprintf(b + n, sizeof b - n, ")");
                asm_line("", "CLOSE", b, "the base and its paths");
                asm_line("", "B", lj, "");
                asm_line(lb, "DS", "0H", "");
                snprintf(b, sizeof b, "(%s)", f->label);
                asm_line("", "CLOSE", b, "");
                asm_line(lj, "DS", "0H", "");
                reset_bases();
            } else {
                snprintf(b, sizeof b, st->close_opt == 1 ? "(%s,LEAVE)" : "(%s)", f->label);
                asm_line("", "CLOSE", b, st->close_opt == 1 ? "WITH NO REWIND" : "");
            }
            if (lsk[0]) { asm_line(lsk, "DS", "0H", ""); reset_bases(); }
            if (may_be_empty(f)) {
                /* Perhaps VSAM never opened it. */
                char lcl[16]; snprintf(lcl, sizeof lcl, "L%04d", ++genlabel);
                snprintf(b, sizeof b, "%sE,X'01'", f->label); asm_line("", "CLI", b, "a file with no records?");
                asm_line("", "BNE", lcl, "");
                snprintf(b, sizeof b, "%sE,X'00'", f->label); asm_line("", "MVI", b, "");
                asm_line("", "SR", "15,15", "it is closed, either way");
                asm_line(lcl, "DS", "0H", "");
            }
            if (f->vsam) { gen_vsam_status(f, NULL, vs_simple); reset_bases(); }
            else gen_file_status(f, "00");
            break;
        }
        case ST_READ: {
            File *f = &files[st->dst];
            int decl = (!st->had_atend) ? decl_for(st->dst) : -1;
            char le[16], lc[16];
            snprintf(le, sizeof le, "L%04d", st->lab1);
            snprintf(lc, sizeof lc, "L%04d", st->lab2);
            snprintf(b, sizeof b, " READ %s", f->name);
            asm_comment(b);
            gen_open_check(f);
            if (f->isam == 2) {
                /* BISAM, hand-built rather than via the READ macro so that the
                 * DECB lives in the data area and its area pointer can be the
                 * block obtained at OPEN. The two instructions below are what
                 * the macro itself generates: R1 -> DECB, then branch through
                 * DCBLRAN at DCB+88 ("address of read-write K module").
                 *
                 * Synchronisation is a plain WAIT on the DECB's own ECB. The
                 * documented macro is WAITF, which is not in TK5's SYS1.MACLIB;
                 * CHECK is NOT a substitute -- it loads a routine address from
                 * DCB+52, which in an ISAM DCB is DCBOPTCD, and branches into
                 * it (S0C1). */
                asm_line("", "MVI", "ISFLG,X'00'", "");
                snprintf(b, sizeof b, "DB%03d(4),DB%03d", st->dst, st->dst);
                asm_line("", "XC", b, "clear the ECB before each READ");
                snprintf(b, sizeof b, "DB%03d+24(2),DB%03d+24", st->dst, st->dst);
                asm_line("", "XC", b, "and the exception code");
                need_sym_base(syms[f->nominal_sym]);
                snprintf(b, sizeof b, "1,%s", syms[f->nominal_sym]->label);
                asm_line("", "LA", b, "NOMINAL KEY");
                snprintf(b, sizeof b, "1,DB%03d+20", st->dst);
                asm_line("", "ST", b, "into the DECB");
                snprintf(b, sizeof b, "1,DB%03d", st->dst);
                asm_line("", "LA", b, "R1 -> DECB, as the READ macro does");
                snprintf(b, sizeof b, "15,%s+88", f->label);
                asm_line("", "L", b, "DCBLRAN: read-write K module");
                asm_line("", "BALR", "14,15", "");
                snprintf(b, sizeof b, "ECB=DB%03d", st->dst);
                asm_line("", "WAIT", b, "not CHECK, and not WAITF");
                /* DECBEXC1 bit X'02' says the record came from the overflow
                 * area, which a file added to since its load is full of; it
                 * is information, not an exception (#38). */
                snprintf(b, sizeof b, "DB%03d+24,X'FD'", st->dst);
                asm_line("", "TM", b, "an exception, other than 'overflow record'?");
                asm_line("", "BNZ", le, "");
                snprintf(b, sizeof b, "DB%03d+25,X'00'", st->dst);
                asm_line("", "CLI", b, "");
                asm_line("", "BNE", le, "");
                asm_line("", "CLI", "ISFLG,X'00'", "or a permanent error?");
                asm_line("", "BNE", le, "");
                /* DECB+16 is the record pointer word: the logical record's
                 * address inside the block just read. */
                snprintf(b, sizeof b, "1,DB%03d+16", st->dst);
                asm_line("", "L", b, "record pointer word");
                need_sym_base(syms[f->rec_sym]);
                if (f->reclen > 256) {
                    snprintf(b, sizeof b, "2,%s", syms[f->rec_sym]->label);
                    asm_line("", "LA", b, "the FD area");
                    snprintf(b, sizeof b, "3,%s", intern_half(f->reclen));
                    asm_line("", "LH", b, "");
                    asm_line("", "LR", "4,1", "the record in the block");
                    asm_line("", "LR", "5,3", "");
                    asm_line("", "MVCL", "2,4", "block-relative record into the FD area (#38)");
                } else {
                    snprintf(b, sizeof b, "%s(%d),0(1)", syms[f->rec_sym]->label, f->reclen);
                    asm_line("", "MVC", b, "block-relative record into the FD area");
                }
                if (st->src >= 0) {
                    const Sym *t = syms[st->src];
                    asm_comment("  INTO: only reached when a record was found");
                    need_sym_base(t); need_sym_base(syms[f->rec_sym]);
                    emit_move(t, NULL, syms[f->rec_sym], NULL);
                }
                gen_file_status(f, "00");
                asm_line("", "B", lc, "");
                asm_line(le, "DS", "0H", "INVALID KEY");
                reset_bases();
                gen_isam_rd_status(f, st->dst);
                gen_use_call();
                reset_bases();
                break;
            }
            if (f->vsam) {
                /* GET moves the record into the FD area because the RPL says
                 * MVE. R15 is zero when a record came back; anything else is
                 * end of data or a failure, and both take the AT END path. */
                char rn[10]; rpl_name(f, 0, rn, sizeof rn);
                /* On a DYNAMIC file the two kinds of READ share one RPL,
                 * because VSAM keeps position there and READ NEXT has to
                 * carry on from wherever the keyed READ landed. So the
                 * request type is set on it each time. Nothing to do for the
                 * other access modes: their RPL was assembled saying it. */
                int bykey = (f->access == 1) ||
                            (f->access == 2 && !st->read_next);
                if (f->nalt) {
                    /* A keyed READ goes through the RPL of the key it names
                     * and makes that key the key of reference; a sequential
                     * READ goes through whichever RPL that is (VI-24). */
                    if (bykey) {
                        if (st->altkey) snprintf(rn, sizeof rn, "%sQ%d", f->label, st->altkey);
                        rpl_set_ref(f, rn);
                    } else rpl_ref(f, rn, sizeof rn);
                }
                char luser[16] = "";
                if (may_be_empty(f)) {
                    snprintf(luser, sizeof luser, "G%04d", ++gen_edited_labels);
                    gen_if_empty(f, bykey ? "23" : "10", luser);
                }
                if (f->access == 2) {
                    /* NSP, not NUP. A direct request only leaves the RPL
                     * positioned for a following sequential one if it is
                     * asked to note where it got to -- without it READ NEXT
                     * returns end of data immediately, which is a quiet way
                     * to lose half of what DYNAMIC is for. */
                    /* NSP keeps the position a direct request lands on; so
                     * does UPD, which an I-O file needs for the PUT or ERASE
                     * that may follow -- and MODCB replaces the whole
                     * NSP/NUP/UPD choice, so the I-O file names UPD here. */
                    rpl_load(f, rn);
                    if (!strcmp(rn, "(1)") && f->opened_io) {
                        /* Sequential through the key of reference: UPD only
                         * when that is the base string; a path is for input. */
                        char lp[16], lj[16];
                        snprintf(lp, sizeof lp, "L%04d", ++genlabel);
                        snprintf(lj, sizeof lj, "L%04d", ++genlabel);
                        snprintf(b, sizeof b, "2,%sR", f->label); asm_line("", "LA", b, "");
                        asm_line("", "CR", "1,2", "the base string?");
                        asm_line("", "BNE", lp, "");
                        asm_line("", "MODCB", "RPL=(1),OPTCD=(SEQ,UPD)", "next, for update");
                        asm_line("", "B", lj, "");
                        asm_line(lp, "DS", "0H", "");
                        asm_line("", "MODCB", "RPL=(1),OPTCD=(SEQ)", "next, through a path");
                        asm_line(lj, "DS", "0H", "");
                    } else {
                        int path = bykey && st->altkey > 0;
                        snprintf(b, sizeof b, "RPL=%s,OPTCD=(%s)", rn,
                                 bykey ? (f->opened_io && !path ? "DIR,UPD,KEQ" : "DIR,NSP,KEQ")
                                       : (f->opened_io ? "SEQ,UPD" : "SEQ"));
                        asm_line("", "MODCB", b, bykey ? "by key" : "next");
                    }
                    /* A MODCB that fails must not look like end of data. It
                     * takes the same branch the program wrote, but with a
                     * status of its own and without decoding a feedback code
                     * that describes some earlier request. */
                    int lok = ++gen_edited_labels;
                    if (!luser[0]) snprintf(luser, sizeof luser, "G%04d", ++gen_edited_labels);
                    char aok[16]; snprintf(aok, sizeof aok, "G%04d", lok);
                    asm_line("", "LTR", "15,15", "");
                    asm_line("", "BZ", aok, "");
                    if (f->status_sym >= 0) {
                        const Sym *st2 = syms[f->status_sym];
                        char fd[64];
                        need_sym_base(st2);
                        field_ref(st2, NULL, 2, 6, fd, sizeof fd);
                        snprintf(b, sizeof b, "%s,=C'30'", fd);
                        asm_line("", "MVC", b, "could not set the request type");
                    }
                    asm_line("", "B", luser, "");
                    asm_line(aok, "DS", "0H", "");
                    reset_bases();
                }
                if (f->posn && !bykey) {
                    char lgo[16], lat[16], rb[10]; rpl_name(f, 0, rb, sizeof rb);
                    snprintf(lgo, sizeof lgo, "L%04d", ++genlabel);
                    snprintf(lat, sizeof lat, "L%04d", ++genlabel);
                    snprintf(b, sizeof b, "KZ%03d,X'00'", st->dst);
                    asm_line("", "CLI", b, "moved off by a keyed update?");
                    asm_line("", "BE", lgo, "");
                    char lnone[16]; snprintf(lnone, sizeof lnone, "L%04d", ++genlabel);
                    snprintf(b, sizeof b, "KM%03d,X'03'", st->dst);
                    asm_line("", "CLI", b, "no record there to go back to?");
                    asm_line("", "BE", lnone, "");
                    posn_mvc(f, "KT", 1);
                    posn_mvc(f, "KY", 0);
                    snprintf(b, sizeof b, "RPL=%s,OPTCD=(KGE)", rb); asm_line("", "MODCB", b, "");
                    snprintf(b, sizeof b, "RPL=%s", rb);             asm_line("", "POINT", b, "back to the place");
                    asm_line("", "LR", "2,15", "");
                    reset_bases();
                    posn_mvc(f, "KT", 0);
                    asm_line("", "LTR", "2,2", "");
                    asm_line("", "BZ", lat, "");
                    asm_line(lnone, "DS", "0H", "");
                    reset_bases();
                    gen_file_status(f, "10");
                    gen_use_call();
                    asm_line("", "B", luser, "nothing at it or after it");
                    asm_line(lat, "DS", "0H", "");
                    snprintf(b, sizeof b, "KZ%03d(1),KM%03d", st->dst, st->dst);
                    asm_line("", "MVC", b, "");
                    asm_line(lgo, "DS", "0H", "");
                    reset_bases();
                }
                const VsFbk *rtab = bykey ? vs_read_dir : vs_read;
                for (int k = 0; k < f->nalt; k++) if (f->alt_dup[k]) vs_dupcheck = 1;
                if (bykey && f->org == 2) gen_rrn_to_cell(f);
                rpl_load(f, rn);
                snprintf(b, sizeof b, "RPL=%s", rn);
                asm_line("", "GET", b, bykey
                         ? "VSAM retrieval by key" : "VSAM sequential retrieval");
                rpl_mark(f, rn);
                asm_line("", "LTR", "15,15", "got a record?");
                asm_line("", "BNZ", le, "");
                if (f->posn && !bykey) {
                    char lgo[16], g[64]; Sym c;
                    const Sym *a = posn_arg(f, &c);
                    snprintf(lgo, sizeof lgo, "L%04d", ++genlabel);
                    snprintf(b, sizeof b, "KZ%03d,X'02'", st->dst);
                    asm_line("", "CLI", b, "");
                    asm_line("", "BNE", lgo, "");
                    posn_set(f, "KZ", 0, "");
                    reset_bases(); need_sym_base(a);
                    field_ref(a, NULL, a->bytes, 6, g, sizeof g);
                    snprintf(b, sizeof b, "%s,KY%03d", g, st->dst);
                    asm_line("", "CLC", b, "the one read before?");
                    asm_line("", "BNE", lgo, "");
                    rpl_load(f, rn);
                    snprintf(b, sizeof b, "RPL=%s", rn);
                    asm_line("", "GET", b, "then the one after it");
                    asm_line("", "LTR", "15,15", "");
                    asm_line("", "BNZ", le, "");
                    asm_line(lgo, "DS", "0H", "");
                    reset_bases();
                }
                posn_here(f, 1);
                if (f->keepkey) posn_mvc(f, "KL", 1);
                gen_vsam_status(f, rn, rtab);
                if (f->org == 2) gen_rrn_from_cell(f);
                if (st->src >= 0) {
                    const Sym *t = syms[st->src];
                    asm_comment("  INTO: only reached when a record was read");
                    need_sym_base(t); need_sym_base(syms[f->rec_sym]);
                    emit_move(t, NULL, syms[f->rec_sym], NULL);
                }
                asm_line("", "B", lc, "");
                asm_line(le, "DS", "0H", bykey ? "INVALID KEY" : "AT END");
                reset_bases();
                gen_vsam_status(f, rn, rtab);
                if (luser[0]) { asm_line(luser, "DS", "0H", ""); reset_bases(); }
                reset_bases();
                vs_dupcheck = 0;
                break;
            }
            /* COBOL's AT END is per-READ but DCBEODAD is per-file, so patch it
             * before each GET. Offset 33 (X'21') holds the low three bytes of
             * the address -- exactly what IKFCBL00 does. */
            if (f->optional) {
                snprintf(b, sizeof b, "%sA,X'01'", f->label);
                asm_line("", "CLI", b, "absent OPTIONAL file?");
                asm_line("", "BE", le, "then it is at end");
            }
            snprintf(b, sizeof b, "1,%s", le);       asm_line("", "LA", b, "this READ's AT END");
            snprintf(b, sizeof b, "1,7,%s+33", f->label); asm_line("", "STCM", b, "into DCBEODAD");
            need_sym_base(syms[f->rec_sym]);
            if (f->update) {
                /* Locate mode: GET returns R1 pointing at the record inside
                 * the access method's buffer. Keep that pointer -- a REWRITE
                 * has to put the new bytes back through it -- and copy the
                 * record out, because the program addresses its 01 at a fixed
                 * place and the buffer moves. */
                asm_line("", "GET", f->label, "QSAM locate mode");
                snprintf(b, sizeof b, "1,U%03d", st->dst);
                asm_line("", "ST", b, "remember where the record sits");
                if (f->varrec) {
                    /* The record and its RDW, as long as the RDW says. */
                    need_sym_base(syms[f->rdw_sym]);
                    snprintf(b, sizeof b, "2,%s", syms[f->rdw_sym]->label); asm_line("", "LA", b, "the RDW cell");
                    asm_line("", "LH", "3,0(0,1)", "the record's length, RDW included");
                    asm_line("", "LR", "4,1", "");
                    asm_line("", "LR", "5,3", "");
                    asm_line("", "MVCL", "2,4", "into the record area");
                } else {
                    snprintf(b, sizeof b, "%s(%d),0(1)", syms[f->rec_sym]->label, f->reclen);
                    asm_line("", "MVC", b, "into the record area");
                }
            } else if (f->varrec) {
                need_sym_base(syms[f->rdw_sym]);
                snprintf(b, sizeof b, "%s,%s", f->label, syms[f->rdw_sym]->label);
                asm_line("", "GET", b, "QSAM move mode: RDW, then the record");
            } else {
                snprintf(b, sizeof b, "%s,%s", f->label, syms[f->rec_sym]->label);
                asm_line("", "GET", b, "QSAM move mode");
            }
            if (st->src >= 0) {
                const Sym *t = syms[st->src];
                asm_comment("  INTO: only reached when a record was read");
                need_sym_base(t); need_sym_base(syms[f->rec_sym]);
                emit_move(t, NULL, syms[f->rec_sym], NULL);
            }
            gen_file_status(f, "00");
            asm_line("", "B", lc, "");
            asm_line(le, "DS", "0H", "AT END");
            reset_bases();
            gen_file_status(f, "10");
            if (decl >= 0) gen_call_range(decls[decl].sect,
                                          section_end(decls[decl].sect), &nret);
            break;
        }
        case ST_INITIATE: {
            /* VIII 3.2.4: sum counters to zero (none yet), LINE-COUNTER to
             * zero, PAGE-COUNTER to one. The first page is not "advanced"
             * to, so the eject is armed here and the headings come with the
             * first GENERATE. */
            Report *rp = &reports[st->dst];
            snprintf(b, sizeof b, " INITIATE %s", rp->name);
            asm_comment(b);
            reset_bases();
            asm_line("", "SR", "2,2", "");
            snprintf(b, sizeof b, "2,%s", rw_counter(rp, 0)); asm_line("", "ST", b, "LINE-COUNTER = 0");
            snprintf(b, sizeof b, "2,%s", rp->lbl_sng);      asm_line("", "ST", b, "no saved next group integer");
            asm_line("", "LA", "2,1", "");
            snprintf(b, sizeof b, "2,%s", rw_counter(rp, 1)); asm_line("", "ST", b, "PAGE-COUNTER = 1");
            snprintf(b, sizeof b, "%s,X'00'", rp->lbl_body); asm_line("", "MVI", b, "");
            snprintf(b, sizeof b, "%s,X'00'", rp->lbl_rh);   asm_line("", "MVI", b, "");
            snprintf(b, sizeof b, "%s,X'00'", rp->lbl_pf);   asm_line("", "MVI", b, "");
            snprintf(b, sizeof b, "%s,X'00'", rp->lbl_gen);  asm_line("", "MVI", b, "no GENERATE yet");
            snprintf(b, sizeof b, "%s,C'1'", rp->lbl_ctl);   asm_line("", "MVI", b, "eject before the first page");
            emit_set_indicate(st->dst);
            {
                int any = 0; char f[64];
                for (int i = 0; i < nrsum; i++) {
                    if (rgroups[rsums[i].group].report != st->dst) continue;
                    const Sym *c = syms[rsums[i].sym];
                    if (!any) { asm_comment(" sum counters to zero, 3.2.4(1)a"); any = 1; }
                    need_sym_base(c);
                    field_ref(c, NULL, c->bytes, 6, f, sizeof f);
                    snprintf(b, sizeof b, "%s,%s+15(1)", f, intern_const("0"));
                    asm_line("", "ZAP", b, c->name);
                }
                reset_bases();
            }
            break;
        }
        case ST_SUPPRESS:
            asm_comment(" SUPPRESS PRINTING");
            asm_line("", "MVI", "RSUPPR,X'01'", "the group being produced is not presented");
            break;
        case ST_TERMINATE: {
            /* VIII 3.4.4: nothing at all unless a GENERATE ran; else the
             * CONTROL FOOTINGs (not yet), then the PAGE FOOTING as the last
             * group of the page, then the REPORT FOOTING -- on a page of its
             * own when its LINE says NEXT PAGE, which is an eject with no
             * PAGE HEADING after it (2.21.4(3)a). */
            Report *rp = &reports[st->dst];
            snprintf(b, sizeof b, " TERMINATE %s", rp->name);
            asm_comment(b);
            reset_bases();
            char ldone[16]; snprintf(ldone, sizeof ldone, "L%04d", ++genlabel);
            snprintf(b, sizeof b, "%s,X'00'", rp->lbl_gen);
            asm_line("", "CLI", b, "any GENERATE since INITIATE?");
            asm_line("", "BE", ldone, "no: nothing to do");
            if (rp->nctl) {
                /* 3.4.4(1): as though a break in the most major control:
                 * every CONTROL FOOTING, minor to major, with prior values. */
                snprintf(b, sizeof b, "%s,X'01'", rp->lbl_brk);
                asm_line("", "MVI", b, "a break at the most major level");
                emit_control_groups(rp, 1);
            }
            if (rp->pf_group >= 0) {
                snprintf(b, sizeof b, "14,RG%03d", rp->pf_group);
                asm_line("", "BAL", b, "PAGE FOOTING, the last group of the page"); reload_block();
            }
            if (rp->rf_group >= 0) {
                snprintf(b, sizeof b, "14,RG%03d", rp->rf_group);
                asm_line("", "BAL", b, "REPORT FOOTING"); reload_block();
            }
            asm_line(ldone, "DS", "0H", "");
            reset_bases();
            break;
        }
        case ST_GENERATE: {
            /* VIII 3.1.4(5): the first GENERATE presents the REPORT HEADING
             * -- on a page by itself under NEXT GROUP NEXT PAGE, which is an
             * eject with no PAGE FOOTING before it (2.21.4(7)a) -- then the
             * PAGE HEADING, then the CONTROL HEADINGs, then the detail; the
             * renderer does the rest. GENERATE report-name (st->rec) does
             * everything but present the detail (2.21.4(11)). */
            int summary = st->rec > 0;      /* new_stmt leaves rec at -1 */
            int gi = summary ? -1 : st->dst;
            Report *rp = summary ? &reports[st->dst] : &reports[rgroups[st->dst].report];
            snprintf(b, sizeof b, " GENERATE %s", summary ? rp->name : rgroups[gi].name);
            asm_comment(b);
            reset_bases();
            char lnf[16]; snprintf(lnf, sizeof lnf, "L%04d", ++genlabel);
            snprintf(b, sizeof b, "%s,X'00'", rp->lbl_gen);
            asm_line("", "CLI", b, "the first GENERATE?");
            asm_line("", "BNE", lnf, "");
            snprintf(b, sizeof b, "%s,X'01'", rp->lbl_gen);
            asm_line("", "MVI", b, "");
            if (rp->rh_group >= 0) {
                snprintf(b, sizeof b, "14,RG%03d", rp->rh_group);
                asm_line("", "BAL", b, "REPORT HEADING"); reload_block();
                if (rgroups[rp->rh_group].ng_kind == NG_PAGE) {
                    char lno[16]; snprintf(lno, sizeof lno, "L%04d", ++genlabel);
                    snprintf(b, sizeof b, "%s,X'00'", rp->lbl_rh);
                    asm_line("", "CLI", b, "was it presented?");
                    asm_line("", "BE", lno, "no: suppressed");
                    snprintf(b, sizeof b, "14,%s", rp->lbl_ejc);
                    asm_line("", "BAL", b, "it had the first page to itself"); reload_block();
                    asm_line(lno, "DS", "0H", "");
                }
            }
            if (rp->ph_group >= 0) {
                snprintf(b, sizeof b, "14,RG%03d", rp->ph_group);
                asm_line("", "BAL", b, "the first page heading"); reload_block();
            }
            reset_bases();
            char ldet[16]; snprintf(ldet, sizeof ldet, "L%04d", ++genlabel);
            if (rp->nctl) {
                /* 3.1.4(5): save the control values, then every CONTROL
                 * HEADING, major to minor. */
                emit_save_controls(rp);
                snprintf(b, sizeof b, "%s,X'01'", rp->lbl_brk);
                asm_line("", "MVI", b, "every level, for the headings");
                emit_control_groups(rp, 0);
                asm_line("", "B", ldet, "");
                asm_line(lnf, "DS", "0H", "");
                /* 3.1.4(6): sense a break; on one, the CONTROL FOOTINGs minor
                 * to major with the prior values, the new values saved, then
                 * the CONTROL HEADINGs major to minor. */
                char lbrk[16]; snprintf(lbrk, sizeof lbrk, "L%04d", ++genlabel);
                emit_sense_break(rp, lbrk);
                asm_line("", "B", ldet, "no control break");
                asm_line(lbrk, "DS", "0H", "");
                reset_bases();
                emit_set_indicate((int)(rp - reports));
                emit_control_groups(rp, 1);
                emit_save_controls(rp);
                emit_control_groups(rp, 0);
            } else asm_line(lnf, "DS", "0H", "");
            asm_line(ldet, "DS", "0H", "");
            reset_bases();
            emit_subtotal((int)(rp - reports), gi);
            if (!summary) {
                snprintf(b, sizeof b, "14,RG%03d", gi);
                asm_line("", "BAL", b, ""); reload_block();
                reset_bases();
            } else {
                /* VIII 2.21.4(11)b: the one DETAIL's USE procedure is
                 * executed all the same; nothing is presented. */
                int ndet = 0, det = -1;
                for (int k = 0; k < nrgroup; k++)
                    if (rgroups[k].report == rp - reports && rgroups[k].type == RG_DETAIL) { ndet++; det = k; }
                if (ndet == 1 && emit_group_use(det)) {
                    asm_line("", "MVI", "RSUPPR,X'00'", "");
                    reset_bases();
                }
            }
            break;
        }
        case ST_GOTO: {
            char p[16]; snprintf(p, sizeof p, "P%04d", st->dst);
            snprintf(b, sizeof b, " GO TO %s", st->para);
            asm_comment(b);
            if (cur_para >= 0 && paras[cur_para].altered) {
                /* This paragraph is ALTERed somewhere, so the branch goes
                 * through a cell the ALTER can write. */
                snprintf(b, sizeof b, "15,AL%04d", cur_para);
                asm_line("", "L", b, "the current target");
                asm_line("", "BR", "15", "");
            } else branch_para(st->dst, "");
            (void)p;
            break;
        }
        case ST_STRING: {
            const Sym *d = syms[st->dst];
            int si = st->ix;
            char blk[12], cell[12], slot[24];
            snprintf(blk, sizeof blk, "SB%04d", si);
            snprintf(cell, sizeof cell, "SP%04d", si);
            snprintf(b, sizeof b, " STRING ... INTO %s", d->name);
            asm_comment(b);
            use_str = 1;
            /* The block: receiver, its length, the item count, the pointer
             * cell; then per item its address, length, delimiter length and
             * delimiter address. Twelve bytes each, so every address is on a
             * fullword. */
            int rn = st->dsub ? d->elem : d->bytes;
            pend(blk, "DS", "0F", "STRING parameter block");
            pend("", "DC", "AL4(0)", "the receiver");
            snprintf(b, sizeof b, "AL2(%d),AL2(%d)", rn, st->sop_n); pend("", "DC", b, "its length, the item count");
            if (st->ptr_sym >= 0) { snprintf(b, sizeof b, "AL4(%s)", cell); pend("", "DC", b, "WITH POINTER cell"); }
            else pend("", "DC", "AL4(0)", "no POINTER");
            for (int k = 0; k < st->sop_n; k++) {
                const SOp *o = &sops[st->sop_first + k];
                if (o->sym >= 0) pend("", "DC", "AL4(0)", "item, stored at run time");
                else { snprintf(b, sizeof b, "AL4(%s)", o->lab); pend("", "DC", b, "item, a constant"); }
                snprintf(b, sizeof b, "AL2(%d),AL2(%d)", sop_len(o, 0), o->dsize ? 0 : sop_len(o, 1));
                pend("", "DC", b, o->dsize ? "length; DELIMITED BY SIZE" : "length, delimiter length");
                if (o->dsize) pend("", "DC", "AL4(0)", "");
                else if (o->dsym >= 0) pend("", "DC", "AL4(0)", "delimiter, stored at run time");
                else { snprintf(b, sizeof b, "AL4(%s)", o->dlab); pend("", "DC", b, "delimiter, a constant"); }
            }
            if (st->ptr_sym >= 0) pend(cell, "DS", "F", "the POINTER as a fullword");
            /* Fill in what only exists at run time, convert the pointer, call. */
            {
                char f[64];
                field_ref_m(d, st->dsub, FR_RX, rn, 6, f, sizeof f);
                snprintf(b, sizeof b, "1,%s", f); asm_line("", "LA", b, "the receiver");
                snprintf(b, sizeof b, "1,%s", blk); asm_line("", "ST", b, "");
                snprintf(b, sizeof b, "%s+4", blk); gen_len_cell(d, st->dsub, b);
            }
            for (int k = 0; k < st->sop_n; k++) {
                const SOp *o = &sops[st->sop_first + k];
                snprintf(slot, sizeof slot, "%s+%d", blk, 12 + 12 * k);
                sop_addr(o, 0, slot);
                snprintf(slot, sizeof slot, "%s+%d", blk, 12 + 12 * k + 8);
                if (!o->dsize) sop_addr(o, 1, slot);
            }
            if (st->ptr_sym >= 0) cell_in(st->ptr_sym, st->ptr_sub, cell);
            snprintf(b, sizeof b, "1,%s", blk); asm_line("", "LA", b, "");
            asm_line("", "L", "15,VSTR", "");
            asm_line("", "BALR", "14,15", "COBSTR");
            reset_bases();
            if (st->ptr_sym >= 0) {
                asm_line("", "LR", "3,15", "keep the overflow flag");
                cell_out(st->ptr_sym, st->ptr_sub, cell);
                asm_line("", "LTR", "3,3", "overflow?");
            } else asm_line("", "LTR", "15,15", "overflow?");
            if (st->ovf) {
                snprintf(b, sizeof b, "L%04d", st->lab2);
                asm_line("", "BZ", b, "no: past the ON OVERFLOW statements");
            }
            reset_bases();
            break;
        }
        case ST_UNSTRING: {
            const Sym *sv = syms[st->src];
            int si = st->ix;
            char blk[12], pcell[12], tcell[12], slot[24];
            snprintf(blk, sizeof blk, "UB%04d", si);
            snprintf(pcell, sizeof pcell, "SP%04d", si);
            snprintf(tcell, sizeof tcell, "ST%04d", si);
            snprintf(b, sizeof b, " UNSTRING %s ...", sv->name);
            asm_comment(b);
            use_uns = 1;
            int sn = st->ssub ? sv->elem : sv->bytes;
            /* The block: sending item and length, delimiter count, pointer
             * cell, tally cell, receiver count; then the delimiters at eight
             * bytes each and the receivers at twenty-four. */
            pend(blk, "DS", "0F", "UNSTRING parameter block");
            pend("", "DC", "AL4(0)", "the sending item");
            snprintf(b, sizeof b, "AL2(%d),AL2(%d)", sn, st->sdl_n); pend("", "DC", b, "its length, the delimiter count");
            int one = st->serial && st->sop_n > 1;      /* a receiver to a call */
            if (st->ptr_sym >= 0 || one) { snprintf(b, sizeof b, "AL4(%s)", pcell); pend("", "DC", b, "WITH POINTER cell"); }
            else pend("", "DC", "AL4(0)", "no POINTER");
            if (st->tally_sym >= 0) { snprintf(b, sizeof b, "AL4(%s)", tcell); pend("", "DC", b, "TALLYING cell"); }
            else pend("", "DC", "AL4(0)", "no TALLYING");
            snprintf(b, sizeof b, "AL2(%d),AL2(0)", one ? 1 : st->sop_n); pend("", "DC", b, "the receiver count");
            pend("", "DC", "AL4(0)", "");
            for (int k = 0; k < st->sdl_n; k++) {
                const SOp *o = &sops[st->sdl_first + k];
                if (o->sym >= 0) pend("", "DC", "AL4(0)", "delimiter, stored at run time");
                else { snprintf(b, sizeof b, "AL4(%s)", o->lab); pend("", "DC", b, "delimiter, a constant"); }
                snprintf(b, sizeof b, "AL2(%d),AL2(%d)", sop_len(o, 0), o->all);
                pend("", "DC", b, o->all ? "length; ALL" : "length");
            }
            if (one) pend("", "DS", "XL24", "the receiver of this call");
            for (int k = 0; k < st->sop_n; k++) {
                const SOp *o = &sops[st->sop_first + k];
                const Sym *r = syms[o->sym];
                int rl = o->sub ? r->elem : r->bytes;
                int il = o->insym >= 0 ? (o->insub ? syms[o->insym]->elem : syms[o->insym]->bytes) : 0;
                pend("", "DC", "AL4(0)", r->name);
                snprintf(b, sizeof b, "AL2(%d),AL2(%d)", rl, il); pend("", "DC", b, "length, DELIMITER IN length");
                if (one && o->insym >= 0) { snprintf(b, sizeof b, "AL4(SD%04d%c)", si, 'A' + k); pend("", "DC", b, "DELIMITER IN, held"); }
                else pend("", "DC", "AL4(0)", o->insym >= 0 ? "DELIMITER IN, stored at run time" : "no DELIMITER IN");
                if (o->cntsym >= 0 || one) { snprintf(b, sizeof b, "AL4(SC%04d%c)", si, 'A' + k); pend("", "DC", b, "COUNT IN cell"); }
                else pend("", "DC", "AL4(0)", "no COUNT IN");
                int num = !(r->is_alpha || r->is_group), sep = num && r->sgn_sep, over = num && r->is_signed && !sep;
                snprintf(b, sizeof b, "AL1(%d,%d,%d,%d,%d,%d),AL2(0)", num ? 2 : r->just ? 1 : 0,
                         sep && r->sgn_lead, num ? r->digits - r->scale : 0, num ? r->digits : 0,
                         sep ? 2 : over ? 1 : 0, r->sgn_lead ? 0 : sep ? r->digits : over ? r->digits - 1 : 0);
                pend("", "DC", b, num ? "numeric: digits at, integers, digits; sign" : r->just ? "JUSTIFIED" : "");
            }
            if (st->ptr_sym >= 0 || one) pend(pcell, "DS", "F", "the POINTER as a fullword");
            if (st->tally_sym >= 0) pend(tcell, "DS", "F", "TALLYING as a fullword");
            for (int k = 0; k < st->sop_n; k++)
            {
                const SOp *o = &sops[st->sop_first + k];
                if (o->cntsym >= 0 || one) {
                    snprintf(b, sizeof b, "SC%04d%c", si, 'A' + k);
                    pend(b, "DS", "F", "COUNT IN as a fullword");
                }
                if (one && o->insym >= 0) {
                    /* DELIMITER IN is found after the receiver is stored */
                    int il = o->insub ? syms[o->insym]->elem : syms[o->insym]->bytes;
                    char l[24], d[24];
                    if (il > 256) limit("a DELIMITER IN of over 256 characters beside a receiver that subscripts another");
                    snprintf(l, sizeof l, "SD%04d%c", si, 'A' + k);
                    snprintf(d, sizeof d, "CL%d", il);
                    pend(l, "DS", d, "DELIMITER IN, held");
                }
            }
            /* Run-time addresses, the cells in, the call, the cells out. */
            {
                char f[64];
                field_ref_m(sv, st->ssub, FR_RX, sn, 6, f, sizeof f);
                snprintf(b, sizeof b, "1,%s", f); asm_line("", "LA", b, "the sending item");
                snprintf(b, sizeof b, "1,%s", blk); asm_line("", "ST", b, "");
                snprintf(b, sizeof b, "%s+4", blk); gen_len_cell(sv, st->ssub, b);
            }
            for (int k = 0; k < st->sdl_n; k++) {
                snprintf(slot, sizeof slot, "%s+%d", blk, 24 + 8 * k);
                sop_addr(&sops[st->sdl_first + k], 0, slot);
            }
            if (one) {
                if (st->ptr_sym >= 0) cell_in(st->ptr_sym, st->ptr_sub, pcell);
                else { asm_line("", "LA", "2,1", ""); snprintf(b, sizeof b, "2,%s", pcell); asm_line("", "ST", b, "from the first character"); }
                if (st->tally_sym >= 0) cell_in(st->tally_sym, st->tally_sub, tcell);
            }
            char ldone[16];
            if (one) snprintf(ldone, sizeof ldone, "L%04d", ++genlabel);
            int slots = 24 + 8 * st->sdl_n;
            for (int k0 = 0; k0 < st->sop_n; k0 = one ? k0 + 1 : st->sop_n) {
                int k1 = one ? k0 + 1 : st->sop_n;
                for (int k = k0; k < k1; k++) {
                    const SOp *o = &sops[st->sop_first + k];
                    int base = slots + 24 * (k + one);
                    snprintf(slot, sizeof slot, "%s+%d", blk, base);
                    sop_addr(o, 0, slot);
                    if (o->insym >= 0 && !one) {
                        SOp t; memset(&t, 0, sizeof t); t.dsym = o->insym; t.dsub = o->insub;
                        snprintf(slot, sizeof slot, "%s+%d", blk, base + 8);
                        sop_addr(&t, 1, slot);      /* its length before it too */
                    }
                    if (o->cntsym >= 0 || one) {
                        snprintf(b, sizeof b, "SC%04d%c,X'FF'", si, 'A' + k);
                        asm_line("", "MVI", b, "no count yet");
                    }
                }
                if (one) {
                    snprintf(b, sizeof b, "%s+%d(24),%s+%d", blk, slots, blk, slots + 24 * k1);
                    asm_line("", "MVC", b, "this receiver");
                } else {
                    if (st->ptr_sym >= 0) cell_in(st->ptr_sym, st->ptr_sub, pcell);
                    if (st->tally_sym >= 0) cell_in(st->tally_sym, st->tally_sub, tcell);
                }
                snprintf(b, sizeof b, "1,%s", blk); asm_line("", "LA", b, "");
                asm_line("", "L", "15,VUNS", "");
                asm_line("", "BALR", "14,15", "COBUNS");
                reset_bases();
                asm_line("", "LR", "3,15", "keep the overflow flag");
                if (!one) {
                    if (st->ptr_sym >= 0) cell_out(st->ptr_sym, st->ptr_sub, pcell);
                    if (st->tally_sym >= 0) cell_out(st->tally_sym, st->tally_sub, tcell);
                }
                for (int k = k0; k < k1; k++) {
                    const SOp *o = &sops[st->sop_first + k];
                    if (o->cntsym < 0 && !(one && o->insym >= 0)) continue;
                    char lc[16];
                    snprintf(lc, sizeof lc, "L%04d", ++genlabel);
                    snprintf(b, sizeof b, "SC%04d%c,X'FF'", si, 'A' + k);
                    asm_line("", "CLI", b, "a receiver not reached?");
                    asm_line("", "BE", lc, "its COUNT stays as it was");
                    reset_bases();
                    if (one && o->insym >= 0) {
                        const Sym *y = syms[o->insym];
                        char f[64];
                        field_ref_m(y, o->insub, FR_SS_LEN, o->insub ? y->elem : y->bytes, 6, f, sizeof f);
                        snprintf(b, sizeof b, "%s,SD%04d%c", f, si, 'A' + k);
                        asm_line("", "MVC", b, "DELIMITER IN");
                    }
                    snprintf(b, sizeof b, "SC%04d%c", si, 'A' + k);
                    if (o->cntsym >= 0) cell_out(o->cntsym, o->cntsub, b);
                    asm_line(lc, "DS", "0H", "");
                    reset_bases();
                }
                if (one && k1 < st->sop_n) {
                    asm_line("", "LTR", "3,3", "characters left?");
                    asm_line("", "BZ", ldone, "no: the other receivers stay as they were");
                    reset_bases();
                }
            }
            if (one) {
                asm_line(ldone, "DS", "0H", "");
                reset_bases();
                if (st->ptr_sym >= 0) cell_out(st->ptr_sym, st->ptr_sub, pcell);
                if (st->tally_sym >= 0) cell_out(st->tally_sym, st->tally_sub, tcell);
            }
            asm_line("", "LTR", "3,3", "overflow?");
            if (st->ovf) {
                snprintf(b, sizeof b, "L%04d", st->lab2);
                asm_line("", "BZ", b, "no: past the ON OVERFLOW statements");
            }
            reset_bases();
            break;
        }
        case ST_GODEP: {
            const Sym *v = syms[st->src];
            char lt[16], lx[16];
            snprintf(lt, sizeof lt, "L%04d", ++genlabel);
            snprintf(lx, sizeof lx, "L%04d", ++genlabel);
            snprintf(b, sizeof b, " GO TO ... DEPENDING ON %s", v->name);
            asm_comment(b);
            /* The value in a register, then a branch table indexed by it. A
             * value under 1 or past the last name falls through, which is
             * what the standard says happens. */
            need_sym_base(v);
            gen_load(v, st->ssub, "PWK1");
            asm_line("", "ZAP", "DWK(8),PWK1(16)", "");
            asm_line("", "CVB", "2,DWK", "the selector");
            asm_line("", "BCTR", "2,0", "1 selects the first entry");
            snprintf(b, sizeof b, "0,%s", intern_half(st->ndop));
            asm_line("", "LH", b, "the entry count");
            asm_line("", "CLR", "2,0", "past the last, or negative -- unsigned covers both");
            asm_line("", "BNL", lx, "out of range: fall through");
            asm_line("", "SLL", "2,2", "four bytes per entry");
            {
                /* The table holds addresses, in the constants: the targets
                 * are other paragraphs, in other code blocks. */
                char gl[16];
                snprintf(gl, sizeof gl, "GD%04d", i);
                snprintf(b, sizeof b, "15,%s(2)", gl);
                asm_line("", "L", b, "the target's address");
                asm_line("", "BR", "15", "");
                pend("", "DS", "0F", "");
                for (int k = 0; k < st->ndop; k++) {
                    char a[24];
                    snprintf(a, sizeof a, "A(P%04d)", st->dop[k].sym);
                    pend(k ? "" : gl, "DC", a, st->dop[k].lit);
                }
            }
            asm_line(lx, "DS", "0H", "");
            reset_bases();
            break;
        }
        case ST_SORT: {
            /* The control statements, IKFCBL00's format exactly:
             *   SORT FIELDS=(pppp,lll,ff,o,...)[,SIZE=Ennnnnnn]
             *   RECORD TYPE=F,LENGTH=(nnnnn)
             * pos and length per key, and the format from the key's usage:
             * CH for alphanumerics, groups and edited items, ZD for DISPLAY
             * numerics, PD for COMP-3 and FI (signed binary) for COMP. */
            const File *sf = &files[st->dst];
            const Sym *rec = syms[sf->rec_sym];
            char fl[512]; int fn = 0;
            fn += snprintf(fl + fn, sizeof fl - fn, " SORT FIELDS=(");
            for (int k = 0; k < st->ndop; k++) {
                const Sym *ks = syms[st->dop[k].sym];
                const char *fmt = chars_cat(ks) ? "CH"
                                : ks->usage == U_COMP3 ? "PD" : ks->usage == U_COMP ? "FI" : "ZD";
                fn += snprintf(fl + fn, sizeof fl - fn, "%s%04d,%03d,%s,%c", k ? "," : "",
                               ks->offset - rec->offset + 1, ks->bytes, fmt,
                               st->dop[k].litlen ? 'D' : 'A');
            }
            fn += snprintf(fl + fn, sizeof fl - fn, ")");
            char sl[16], lb[16];
            snprintf(sl, sizeof sl, "SRT%04d", i);
            snprintf(b, sizeof b, " SORT %s", sf->name);
            asm_comment(b);
            /* The statement text, in pieces a card can hold. */
            for (int off = 0; off < fn; off += 40) {
                char piece[64], opd[80];
                int n = fn - off < 40 ? fn - off : 40;
                memcpy(piece, fl + off, (size_t)n); piece[n] = 0;
                snprintf(opd, sizeof opd, "C'%s'", piece);
                if (off == 0) snprintf(lb, sizeof lb, "%sS", sl); else lb[0] = 0;
                pend(lb, "DC", opd, off == 0 ? "SORT statement" : "");
            }
            snprintf(lb, sizeof lb, "%sF", sl);
            pend(lb, "EQU", "*-1", "its end without SIZE");
            pend("", "DC", "C',SIZE=E'", "");
            snprintf(lb, sizeof lb, "%sZ", sl);
            pend(lb, "DC", "C'0000000'", "SORT-FILE-SIZE, when positive");
            snprintf(lb, sizeof lb, "%sG", sl);
            pend(lb, "EQU", "*-1", "its end with SIZE");
            snprintf(b, sizeof b, "C' RECORD TYPE=F,LENGTH=(%05d)'", sf->reclen);
            snprintf(lb, sizeof lb, "%sR", sl);
            pend(lb, "DC", b, "RECORD statement");
            snprintf(lb, sizeof lb, "%sQ", sl);
            pend(lb, "EQU", "*-1", "");
            /* The parameter list starts on a halfword that is not a fullword,
             * so the addresses after its length are aligned. */
            pend("", "DS", "0F", "");
            pend("", "DC", "H'0'", "");
            snprintf(lb, sizeof lb, "%sL", sl);
            pend(lb, "DC", "AL2(24)", "sort parameter list: its length");
            snprintf(b, sizeof b, "A(%sS,%sF,%sR,%sQ)", sl, sl, sl, sl);
            snprintf(lb, sizeof lb, "%sE", sl);
            pend(lb, "DC", b, "SORT and RECORD, first and last byte");
            pend("", "DC", "A(SRTE15,SRTE35)", "the exits");
            snprintf(b, sizeof b, "X'80',AL3(%sL)", sl);
            snprintf(lb, sizeof lb, "%sP", sl);
            pend(lb, "DC", b, "R1 -> this");
            snprintf(b, sizeof b, "A(L%04d)", st->lab1);
            snprintf(lb, sizeof lb, "%sI", sl);
            pend(lb, "DC", b, "the input part");

            if (use_merge) {
                asm_line("", "MVC", "MRGSV2(4),MRGNXT", "no MERGE while the sort runs");
                asm_line("", "XC", "MRGNXT(4),MRGNXT", "");
            }
            asm_line("", "STM", "2,12,SRTBAS", "the registers the exits resume with");
            snprintf(b, sizeof b, "15,%sI", sl);
            asm_line("", "L", b, "");
            asm_line("", "ST", "15,SRTRES", "E15 starts the input part");
            asm_line("", "MVI", "SRTHAVE,0", "");
            if (sortsize_sym >= 0) {
                /* SIZE=E from SORT-FILE-SIZE, or no SIZE when it is not
                 * positive. The end address in the list says which. */
                const Sym *zs = syms[sortsize_sym];
                char fr[64], lno[16], lset[16];
                snprintf(lno, sizeof lno, "L%04d", ++genlabel);
                snprintf(lset, sizeof lset, "L%04d", ++genlabel);
                need_sym_base(zs);
                field_ref_m(zs, NULL, FR_RX, 4, 6, fr, sizeof fr);
                snprintf(b, sizeof b, "15,%s", fr); asm_line("", "L", b, "SORT-FILE-SIZE");
                asm_line("", "LTR", "15,15", "");
                asm_line("", "BNP", lno, "");
                asm_line("", "CVD", "15,DWK", "");
                snprintf(b, sizeof b, "%sZ(7),DWK+4(4)", sl); asm_line("", "UNPK", b, "");
                snprintf(b, sizeof b, "%sZ+6,X'F0'", sl); asm_line("", "OI", b, "");
                snprintf(b, sizeof b, "15,%sG", sl); asm_line("", "LA", b, "");
                asm_line("", "B", lset, "");
                asm_line(lno, "DS", "0H", "");
                snprintf(b, sizeof b, "15,%sF", sl); asm_line("", "LA", b, "");
                asm_line(lset, "DS", "0H", "");
                snprintf(b, sizeof b, "15,%sE+4", sl); asm_line("", "ST", b, "the SORT statement's last byte");
                reset_bases();
            }
            asm_line("", "LA", "1,SRTSAVE", "a save area of its own, so the");
            asm_line("", "ST", "13,4(,1)", "procedures can use SAVEAREA while");
            asm_line("", "LR", "13,1", "the sort is running");
            snprintf(b, sizeof b, "1,%sP", sl);
            asm_line("", "LA", b, "");
            asm_line("", "LINK", "EP=SORT", "");
            asm_line("", "L", "13,4(,13)", "");
            if (use_merge) asm_line("", "MVC", "MRGNXT(4),MRGSV2", "");
            reset_bases();
            {
                const Sym *rs = syms[sortret_sym];
                char fr[64];
                need_sym_base(rs);
                field_ref_m(rs, NULL, FR_RX, 2, 6, fr, sizeof fr);
                snprintf(b, sizeof b, "15,%s", fr); asm_line("", "STH", b, "SORT-RETURN");
            }
            reset_bases();
            break;
        }
        case ST_RELEASE: {
            const Sym *rec = syms[files[st->dst].rec_sym];
            char fr[64], lr[16];
            snprintf(lr, sizeof lr, "L%04d", ++genlabel);
            asm_comment(" RELEASE: the record to the sort, and back here for the next");
            snprintf(b, sizeof b, "14,%s", lr); asm_line("", "LA", b, "");
            asm_line("", "ST", "14,SRTRES", "");
            asm_line("", "ST", "12,SRTR12", "");
            need_sym_base(rec);
            field_ref_m(rec, NULL, FR_RX, rec->bytes, 6, fr, sizeof fr);
            snprintf(b, sizeof b, "1,%s", fr); asm_line("", "LA", b, "the record");
            asm_line("", "LA", "15,12", "E15: insert it");
            asm_line("", "B", "SRTYLD", "");
            asm_line(lr, "DS", "0H", "");
            reset_bases();
            break;
        }
        case ST_RETURN: {
            const Sym *rec = syms[files[st->dst].rec_sym];
            char le[16], lc[16], lr[16], lt[16], fr[64];
            snprintf(le, sizeof le, "L%04d", st->lab1);
            snprintf(lc, sizeof lc, "L%04d", st->lab2);
            snprintf(lr, sizeof lr, "L%04d", ++genlabel);
            snprintf(lt, sizeof lt, "L%04d", ++genlabel);
            snprintf(b, sizeof b, " RETURN %s", files[st->dst].name);
            asm_comment(b);
            char lsort[16], lgot[16];
            if (use_merge) {
                /* A MERGE running: its step puts the next record into the
                 * SD's area itself, or says there is none. */
                snprintf(lsort, sizeof lsort, "L%04d", ++genlabel);
                snprintf(lgot, sizeof lgot, "L%04d", ++genlabel);
                asm_line("", "L", "15,MRGNXT", "a MERGE running?");
                asm_line("", "LTR", "15,15", "");
                asm_line("", "BZ", lsort, "no: the sort's record");
                asm_line("", "ST", "12,MRGRSV", "");
                asm_line("", "BALR", "14,15", "its next record");
                asm_line("", "L", "12,MRGRSV", "");
                asm_line("", "L", "1,SRTREC", "");
                asm_line("", "LTR", "1,1", "zero: no more");
                asm_line("", "BZ", le, "");
                asm_line("", "B", lgot, "it is in the SD's record");
                asm_line(lsort, "DS", "0H", "");
            }
            asm_line("", "CLI", "SRTHAVE,1", "a record the sort handed over?");
            asm_line("", "BE", lt, "");
            snprintf(b, sizeof b, "14,%s", lr); asm_line("", "LA", b, "");
            asm_line("", "ST", "14,SRTRES", "");
            asm_line("", "ST", "12,SRTR12", "");
            asm_line("", "LA", "15,4", "E35: taken; the next one, please");
            asm_line("", "B", "SRTYLD", "");
            asm_line(lr, "DS", "0H", "");
            asm_line(lt, "DS", "0H", "");
            reset_bases();
            asm_line("", "MVI", "SRTHAVE,0", "");
            asm_line("", "L", "1,SRTREC", "");
            asm_line("", "LTR", "1,1", "zero: the sort has no more");
            asm_line("", "BZ", le, "");
            need_sym_base(rec);
            for (int off = 0; off < rec->bytes; off += 256) {
                int n = rec->bytes - off < 256 ? rec->bytes - off : 256;
                field_ref_m(rec, NULL, FR_SS_NOLEN, rec->bytes, 6, fr, sizeof fr);
                snprintf(b, sizeof b, "%s+%d(%d),%d(1)", fr, off, n, off);
                asm_line("", "MVC", b, off ? "" : "into the SD's record");
            }
            if (use_merge) { asm_line(lgot, "DS", "0H", ""); reset_bases(); }
            if (st->src >= 0) {
                asm_comment("  INTO: only reached when a record was returned");
                emit_move(syms[st->src], st->ssub, rec, NULL);
            }
            asm_line("", "B", lc, "");
            asm_line(le, "DS", "0H", "AT END");
            reset_bases();
            break;
        }
        case ST_SRTEND:
            if (st->src == 15) {
                asm_comment(" end of the SORT's input: E15 says no more");
                snprintf(b, sizeof b, "15,L%04d", st->dst); asm_line("", "LA", b, "");
                asm_line("", "ST", "15,SRTRES", "E35 starts the output part");
                asm_line("", "ST", "12,SRTR12", "");
            } else {
                /* The output procedure may end before the sort does, and that
                 * is the end of the sort (VII-17, rule 8). OS Sort/Merge asked
                 * to stop there counts its records and abends U0047, so the
                 * rest are taken, and dropped. */
                char ltop[16], lend[16];
                snprintf(ltop, sizeof ltop, "L%04d", ++genlabel);
                snprintf(lend, sizeof lend, "L%04d", ++genlabel);
                asm_comment(" end of the SORT's output: any records left are dropped");
                asm_line(ltop, "DS", "0H", "");
                asm_line("", "L", "1,SRTREC", "");
                asm_line("", "LTR", "1,1", "");
                asm_line("", "BZ", lend, "the sort has no more");
                snprintf(b, sizeof b, "15,%s", ltop); asm_line("", "LA", b, "");
                asm_line("", "ST", "15,SRTRES", "");
                asm_line("", "ST", "12,SRTR12", "");
                asm_line("", "LA", "15,4", "E35: taken; the next one");
                asm_line("", "B", "SRTYLD", "");
                asm_line(lend, "DS", "0H", "E35 says no more");
            }
            asm_line("", "LA", "15,8", "");
            asm_line("", "B", "SRTYLD", "");
            reset_bases();
            break;
        case ST_MERGE: {
            Merge *mg = &merges[st->dst];
            const File *sf = &files[mg->sd];
            const Sym *rec = syms[sf->rec_sym];
            char mf[16], ma[16], mt[16], fr[64], l[16];
            snprintf(mf, sizeof mf, "MRGF%03d", st->dst);
            snprintf(ma, sizeof ma, "MRGA%03d", st->dst);
            snprintf(mt, sizeof mt, "MRGT%03d", st->dst);
            switch (st->imm) {
            case 6:
                /* All of it is after the sentence: there and back. */
                snprintf(b, sizeof b, " MERGE %s", sf->name);
                asm_comment(b);
                snprintf(l, sizeof l, "MRGE%03d", st->dst);
                snprintf(b, sizeof b, "A(L%04d)", mg->lab_go = ++genlabel);
                pend(l, "DC", b, "the MERGE");
                snprintf(b, sizeof b, "15,%s", l); asm_line("", "L", b, "");
                asm_line("", "BALR", "14,15", "");
                reload_block();
                reset_bases();
                break;
            case 0: {
                /* The setup: the cells of this MERGE, no file at end yet, the
                 * address of each file's record area, and the step routine
                 * as what RETURN calls. */
                snprintf(b, sizeof b, " the parts of MERGE %s", sf->name);
                asm_comment(b);
                end_block(1);
                snprintf(l, sizeof l, "L%04d", mg->lab_go); asm_line(l, "DS", "0H", "");
                start_block("reached by its address");
                reset_bases();
                snprintf(l, sizeof l, "MRGB%03d", st->dst);
                pend(l, "DS", "F", "where the MERGE goes back to");
                snprintf(b, sizeof b, "14,%s", l); asm_line("", "ST", b, "");
                pend(mf, "DS", "XL16", "MERGE: which USING files are at end");
                pend(ma, "DS", "16F", "each file's record area");
                for (int i = 0; i < mg->n; i++) {
                    snprintf(b, sizeof b, "A(L%04d)", mg->lab_rd[i]);
                    pend(i ? "" : mt, "DC", b, i ? "" : "each file's READ");
                }
                snprintf(b, sizeof b, "%s(16),%s", mf, mf);
                asm_line("", "XC", b, "no file at end");
                for (int i = 0; i < mg->n; i++) {
                    const Sym *ri = syms[files[mg->f[i]].rec_sym];
                    field_ref_m(ri, NULL, FR_SS_NOLEN, ri->bytes, 6, fr, sizeof fr);
                    snprintf(b, sizeof b, "1,%s", fr); asm_line("", "LA", b, files[mg->f[i]].name);
                    snprintf(b, sizeof b, "1,%s+%d", ma, 4 * i); asm_line("", "ST", b, "");
                }
                reset_bases();
                snprintf(l, sizeof l, "MRGS%03d", st->dst);
                snprintf(b, sizeof b, "A(L%04d)", mg->lab_step);
                pend(l, "DC", b, "the step");
                snprintf(b, sizeof b, "15,%s", l); asm_line("", "L", b, "");
                asm_line("", "ST", "15,MRGNXT", "RETURN calls the step while this runs");
                break;
            }
            case 1:
                /* The first READ of a file: through its READ block and back. */
                snprintf(b, sizeof b, "14,L%04d", st->lab1); asm_line("", "LA", b, "");
                asm_line("", "ST", "14,MRGRET", "");
                snprintf(b, sizeof b, "15,%s+%d", mt, 4 * st->src); asm_line("", "L", b, "");
                asm_line("", "BR", "15", "the file's first record");
                snprintf(l, sizeof l, "L%04d", st->lab1); asm_line(l, "DS", "0H", "");
                reload_block();
                reset_bases();
                break;
            case 2:
                asm_line("", "L", "14,MRGRET", "");
                asm_line("", "BR", "14", "back to whoever asked for the READ");
                reset_bases();
                break;
            case 3:
                snprintf(b, sizeof b, "%s+%d,1", mf, st->src); asm_line("", "MVI", b, "that file is at end");
                break;
            case 4: {
                /* The step: among the files not at end, the one whose current
                 * record comes first by the keys, the first-named file when
                 * they are equal. Its record into the SD's area, that file
                 * read again, and SRTREC says a record is there -- or is zero
                 * when every file is at end. R4 is the best record so far,
                 * R5 the candidate; the compare routine says in R15 whether
                 * the candidate comes first. */
                char lnone[16], lback[16], lcmp[16], lyes[16], lno[16];
                snprintf(lnone, sizeof lnone, "L%04d", ++genlabel);
                snprintf(lback, sizeof lback, "L%04d", ++genlabel);
                snprintf(lcmp, sizeof lcmp, "L%04d", ++genlabel);
                snprintf(lyes, sizeof lyes, "L%04d", ++genlabel);
                snprintf(lno, sizeof lno, "L%04d", ++genlabel);
                snprintf(b, sizeof b, " MERGE %s: the next record", sf->name);
                asm_comment(b);
                snprintf(l, sizeof l, "L%04d", mg->lab_step);
                end_block(1);
                asm_line(l, "DS", "0H", "");
                start_block("reached by its address");
                reset_bases();
                asm_line("", "ST", "14,MRGRT", "");
                asm_line("", "SR", "4,4", "no record yet");
                for (int i = 0; i < mg->n; i++) {
                    char lskip[16], ltake[16];
                    snprintf(lskip, sizeof lskip, "L%04d", ++genlabel);
                    snprintf(ltake, sizeof ltake, "L%04d", ++genlabel);
                    snprintf(b, sizeof b, "%s+%d,0", mf, i); asm_line("", "CLI", b, files[mg->f[i]].name);
                    asm_line("", "BNE", lskip, "at end");
                    snprintf(b, sizeof b, "5,%s+%d", ma, 4 * i); asm_line("", "L", b, "its record");
                    asm_line("", "LTR", "4,4", "");
                    asm_line("", "BZ", ltake, "the first candidate");
                    snprintf(b, sizeof b, "14,%s", lcmp); asm_line("", "BAL", b, "compare");
                    asm_line("", "LTR", "15,15", "");
                    asm_line("", "BZ", lskip, "the best so far stays");
                    asm_line(ltake, "DS", "0H", "");
                    asm_line("", "LR", "4,5", "");
                    snprintf(b, sizeof b, "5,%d", i); asm_line("", "LA", b, "");
                    asm_line("", "ST", "5,MRGBST", "the file it came from");
                    asm_line(lskip, "DS", "0H", "");
                }
                asm_line("", "LTR", "4,4", "");
                asm_line("", "BZ", lnone, "every file at end");
                need_sym_base(rec);
                for (int off = 0; off < rec->bytes; off += 256) {
                    int n = rec->bytes - off < 256 ? rec->bytes - off : 256;
                    field_ref_m(rec, NULL, FR_SS_NOLEN, rec->bytes, 6, fr, sizeof fr);
                    snprintf(b, sizeof b, "%s+%d(%d),%d(4)", fr, off, n, off);
                    asm_line("", "MVC", b, off ? "" : "into the SD's record");
                }
                reset_bases();
                asm_line("", "L", "15,MRGBST", "");
                asm_line("", "SLL", "15,2", "");
                snprintf(b, sizeof b, "15,%s(15)", mt); asm_line("", "L", b, "that file's READ");
                snprintf(b, sizeof b, "14,%s", lback); asm_line("", "LA", b, "");
                asm_line("", "ST", "14,MRGRET", "");
                asm_line("", "BR", "15", "read it again");
                asm_line(lback, "DS", "0H", "");
                reload_block();
                reset_bases();
                field_ref_m(rec, NULL, FR_SS_NOLEN, rec->bytes, 6, fr, sizeof fr);
                snprintf(b, sizeof b, "1,%s", fr); asm_line("", "LA", b, "");
                asm_line("", "ST", "1,SRTREC", "a record, in the SD's area");
                reset_bases();
                asm_line("", "L", "14,MRGRT", "");
                asm_line("", "BR", "14", "");
                asm_line(lnone, "DS", "0H", "");
                asm_line("", "SR", "1,1", "");
                asm_line("", "ST", "1,SRTREC", "no more");
                asm_line("", "L", "14,MRGRT", "");
                asm_line("", "BR", "14", "");
                /* The compare: R4 -> the best so far, R5 -> the candidate;
                 * R15 = 1 when the candidate comes first. Each key in turn,
                 * with the sort's formats: characters as they are, DISPLAY
                 * numerics packed first, COMP-3 as packed, COMP as signed
                 * binary. Equal on every key: the best stays. */
                asm_line(lcmp, "DS", "0H", "candidate before the best?");
                const Stmt *ks0 = stmts[mg->sti];
                for (int k = 0; k < ks0->ndop; k++) {
                    const Sym *ks = syms[ks0->dop[k].sym];
                    int desc = ks0->dop[k].litlen;
                    int off = ks->offset - rec->offset, len = ks->bytes;
                    if (chars_cat(ks)) {
                        snprintf(b, sizeof b, "%d(%d,4),%d(5)", off, len, off);
                        asm_line("", "CLC", b, ks->name);
                    } else if (ks->usage == U_COMP3) {
                        snprintf(b, sizeof b, "%d(%d,4),%d(%d,5)", off, len, off, len);
                        asm_line("", "CP", b, ks->name);
                    } else if (ks->usage == U_COMP) {
                        const char *ld = len == 2 ? "LH" : "L";
                        snprintf(b, sizeof b, "2,%d(,4)", off); asm_line("", ld, b, ks->name);
                        snprintf(b, sizeof b, "3,%d(,5)", off); asm_line("", ld, b, "");
                        asm_line("", "CR", "2,3", "");
                        if (len == 8) {
                            char ldw[16]; snprintf(ldw, sizeof ldw, "L%04d", ++genlabel);
                            asm_line("", "BNE", ldw, "");
                            snprintf(b, sizeof b, "2,%d(,4)", off + 4); asm_line("", "L", b, "the low words");
                            snprintf(b, sizeof b, "3,%d(,5)", off + 4); asm_line("", "L", b, "");
                            asm_line("", "CLR", "2,3", "");
                            asm_line(ldw, "DS", "0H", "");
                        }
                    } else {
                        snprintf(b, sizeof b, "PWK1(16),%d(%d,4)", off, len); asm_line("", "PACK", b, ks->name);
                        snprintf(b, sizeof b, "PWK2(16),%d(%d,5)", off, len); asm_line("", "PACK", b, "");
                        asm_line("", "CP", "PWK1(16),PWK2(16)", "");
                    }
                    asm_line("", desc ? "BL" : "BH", lyes, desc ? "DESCENDING" : "ASCENDING");
                    asm_line("", desc ? "BH" : "BL", lno, "");
                }
                asm_line(lno, "DS", "0H", "equal: the first-named file's");
                asm_line("", "SR", "15,15", "");
                asm_line("", "BR", "14", "");
                asm_line(lyes, "DS", "0H", "");
                asm_line("", "LA", "15,1", "");
                asm_line("", "BR", "14", "");
                reset_bases();
                break;
            }
            case 5: {
                /* The end: no MERGE running, and SORT-RETURN is zero, as after
                 * a sort that went well. */
                asm_line("", "SR", "1,1", "");
                asm_line("", "ST", "1,MRGNXT", "the MERGE is over");
                const Sym *rs = syms[sortret_sym];
                field_ref_m(rs, NULL, FR_RX, 2, 6, fr, sizeof fr);
                snprintf(b, sizeof b, "1,%s", fr); asm_line("", "STH", b, "SORT-RETURN");
                snprintf(b, sizeof b, "14,MRGB%03d", st->dst); asm_line("", "L", b, "");
                asm_line("", "BR", "14", "back to the program");
                reset_bases();
                break;
            }
            }
            break;
        }
        case ST_ACCEPT: {
            const Sym *d = syms[st->dst];
            int n = st->dsub ? d->elem : d->bytes;
            char fd[64];
            if (st->acc_from >= 1 && st->acc_from <= 3) {
                /* DATE, DAY or TIME: the runtime writes the digits into ZWK,
                 * and from there it is an ordinary MOVE from an unsigned
                 * DISPLAY integer of six, five or eight digits. */
                static const int dlen[4] = { 0, 6, 5, 8 };
                static const char *dnm[4] = { "", "DATE", "DAY", "TIME" };
                snprintf(b, sizeof b, " ACCEPT %s FROM %s", d->name, dnm[st->acc_from]);
                asm_comment(b);
                use_adt = 1;
                snprintf(b, sizeof b, "1,ADTP%d", st->acc_from); asm_line("", "LA", b, "");
                asm_line("", "L", "15,VADT", "");
                asm_line("", "BALR", "14,15", "the digits into ZWK");
                reset_bases();
                Sym tmp; memset(&tmp, 0, sizeof tmp);
                tmp.usage = U_DISPLAY; tmp.digits = dlen[st->acc_from];
                tmp.bytes = tmp.elem = dlen[st->acc_from];
                tmp.occ_parent = tmp.gparent = tmp.index_sym = tmp.askey_sym = -1;
                tmp.fd_file = tmp.redef_from = tmp.redef_cap = -1; tmp.parent = -1;
                snprintf(tmp.label, sizeof tmp.label, "ZWK");
                snprintf(tmp.name, sizeof tmp.name, "%s", dnm[st->acc_from]);
                need_sym_base(d);
                emit_move(d, st->dsub, &tmp, NULL);
                reset_bases();
                break;
            }
            snprintf(b, sizeof b, " ACCEPT %s%s", d->name, st->acc_from == 4 ? " FROM CONSOLE" : "");
            asm_comment(b);
            need_sym_base(d);
            field_ref_m(d, st->dsub, FR_SS_NOLEN, n, 6, fd, sizeof fd);
            /* The parameter list is built here rather than assembled as a
             * constant, because a subscripted receiver has no fixed address. */
            snprintf(b, sizeof b, "1,%s", fd);
            asm_line("", "LA", b, "A(item)");
            asm_line("", "ST", "1,ACCPARM", "");
            if (var_len(d) && !st->dsub) gen_var_len(d, 1); else load_int(1, n, "");
            asm_line("", "STH", "1,ACCLEN", "its length");
            asm_line("", "LA", "1,ACCLEN", "");
            asm_line("", "ST", "1,ACCPARM+4", "");
            asm_line("", "OI", "ACCPARM+4,X'80'", "last parameter");
            asm_line("", "LA", "1,ACCPARM", "");
            if (st->acc_from == 4) {
                use_wtor = 1;
                asm_line("", "L", "15,VWTOR", "");
                asm_line("", "BALR", "14,15", "a reply from the operator");
            } else {
                asm_line("", "L", "15,VACC", "");
                asm_line("", "BALR", "14,15", "from SYSIN, a card at a time");
            }
            reset_bases();
            break;
        }
        case ST_ALTER: {
            snprintf(b, sizeof b, " ALTER %s TO PROCEED TO %s", st->para, st->thru);
            asm_comment(b);
            used_pa[st->src] = 1;
            snprintf(b, sizeof b, "15,PA%04d", st->src);
            asm_line("", "L", b, "the new target");
            snprintf(b, sizeof b, "15,AL%04d", st->dst);
            asm_line("", "ST", b, "into that paragraph's branch cell");
            break;
        }
        case ST_WRITE: {
            File *f = &files[st->dst];
            char wle[16], wlc[16];
            snprintf(wle, sizeof wle, "L%04d", st->lab1);
            snprintf(wlc, sizeof wlc, "L%04d", st->lab2);
            const Sym *wrec = syms[st->rec >= 0 ? st->rec : f->rec_sym];
            snprintf(b, sizeof b, " WRITE %s", wrec->name);
            asm_comment(b);
            gen_open_check(f);
            if (st->src >= 0) {
                const Sym *sv = syms[st->src];
                asm_comment("  FROM: fill the record area first");
                need_sym_base(wrec); need_sym_base(sv);
                emit_move(wrec, NULL, sv, st->ssub);
            }
            if (f->vsam) {
                /* PUT stores from the FD area because the RPL says MVE. In
                 * load mode a key that is not greater than the last one
                 * written, or a cluster with no room to extend, come back as
                 * feedback codes rather than an abend -- which is exactly what
                 * COBOL's INVALID KEY is for. */
                need_sym_base(syms[f->rec_sym]);
                char wn[10]; rpl_name(f, 1, wn, sizeof wn);
                if (f->org == 2 && f->access != 0) gen_rrn_to_cell(f);
                /* A DYNAMIC relative file not opened I-O writes through its
                 * retrieval RPL, which is SEQ -- and a sequential PUT to an
                 * RRDS takes the next slot, whatever the RELATIVE KEY says.
                 * The WRITE is by number (VII-34), so the PUT is direct; an
                 * RRDS takes a direct PUT even while it is being loaded. */
                int rrdir = f->org == 2 && f->access == 2 && wn[strlen(wn) - 1] == 'R';
                if (rrdir) {
                    snprintf(b, sizeof b, "RPL=%s,OPTCD=(DIR)", wn);
                    asm_line("", "MODCB", b, "WRITE is by number");
                }
                if (f->access != 0 && f->opened_io && f->reads) {
                    /* The READ before held its control interval for update,
                     * and an insert near it was refused (feedback 20). */
                    char rn[10]; rpl_name(f, 0, rn, sizeof rn);
                    posn_lost(f);
                    rpl_endreq(rn, "let go what a READ held");
                }
                gen_vsam_reclen(f, wn, wrec);
                char again[16] = "";
                if (any_order_load(f)) {
                    snprintf(again, sizeof again, "L%04d", ++genlabel);
                    asm_line(again, "DS", "0H", "");
                }
                snprintf(b, sizeof b, "RPL=%s", wn);
                asm_line("", "PUT", b, f->access != 0
                         ? "VSAM insert by key" : "VSAM sequential store");
                if (rrdir) {
                    asm_line("", "LR", "2,15", "");
                    snprintf(b, sizeof b, "RPL=%s,OPTCD=(SEQ)", wn);
                    asm_line("", "MODCB", b, "and READ NEXT is sequential again");
                    asm_line("", "LR", "15,2", "the PUT's return code");
                }
                rpl_mark(f, wn);
                asm_line("", "LTR", "15,15", "stored?");
                asm_line("", "BNZ", wle, "");
                for (int k = 0; k < f->nalt; k++) if (f->alt_dup[k]) vs_dupcheck = 1;
                gen_vsam_status(f, wn, vs_write);
                vs_dupcheck = 0;
                if (f->org == 2) gen_rrn_from_cell(f);
                if (again[0]) {
                    snprintf(b, sizeof b, "%sG,X'01'", f->label); asm_line("", "CLI", b, "the load's first record?");
                    asm_line("", "BNE", wlc, "");
                    snprintf(b, sizeof b, "%sG,X'02'", f->label); asm_line("", "MVI", b, "it is in");
                }
                asm_line("", "B", wlc, "");
                asm_line(wle, "DS", "0H", "INVALID KEY");
                reset_bases();
                if (again[0]) {
                    char lno[16];
                    snprintf(lno, sizeof lno, "L%04d", ++genlabel);
                    snprintf(b, sizeof b, "%sG,X'02'", f->label); asm_line("", "CLI", b, "loading, in ascending order?");
                    asm_line("", "BNE", lno, "");
                    snprintf(b, sizeof b, "%sG,X'00'", f->label); asm_line("", "MVI", b, "from here on, in any order");
                    snprintf(b, sizeof b, "(%s)", f->label); asm_line("", "CLOSE", b, "");
                    snprintf(b, sizeof b, "ACB=%s,MACRF=(KEY,SEQ,DIR,OUT,NRS)", f->label);
                    asm_line("", "MODCB", b, "what is in stays");
                    snprintf(b, sizeof b, "RPL=%s,OPTCD=(DIR)", wn); asm_line("", "MODCB", b, "insert by key");
                    snprintf(b, sizeof b, "(%s)", f->label); asm_line("", "OPEN", b, "");
                    asm_line("", "CH", "15,VSFOUR", "");
                    asm_line("", "BNH", again, "this record again");
                    asm_line(lno, "DS", "0H", "");
                }
                gen_vsam_status(f, wn, vs_write);
                reset_bases();
                break;
            }
            if (f->isam) {
                /* QISAM load mode. PUT is the same macro as QSAM, but a key
                 * out of ascending order or a duplicate is reported by the
                 * access method through SYNAD -- that is what INVALID KEY
                 * tests. Records must be presented in ascending key order;
                 * ISAM has no way to insert during a load. */
                asm_line("", "MVI", "ISFLG,X'00'", "");
                snprintf(b, sizeof b, "%s+80(2),%s+80", f->label, f->label);
                asm_line("", "XC", b, "clear DCBEXCD before each PUT");
                need_sym_base(syms[f->rec_sym]);
                snprintf(b, sizeof b, "%s,%s", f->label, syms[f->rec_sym]->label);
                asm_line("", "PUT", b, "QISAM load");
                asm_line("", "CLI", "ISFLG,X'00'", "sequence or duplicate?");
                asm_line("", "BNE", wle, "");
                gen_file_status(f, "00");
                asm_line("", "B", wlc, "");
                asm_line(wle, "DS", "0H", "INVALID KEY");
                reset_bases();
                gen_isam_wr_status(f);
                break;
            }
            if (f->print) {
                /* The line goes out through the runtime, which writes the
                 * carriage control into the record's own first byte, IBM's
                 * way -- the program reserves it, as programs of this system
                 * do. The request is the line count, 999 for PAGE, a channel
                 * as 1000+n, negated when the phrase was BEFORE. A WRITE with
                 * no ADVANCING is BEFORE 1, which is what IKFCBL00 writes for
                 * it (X'09'); on a LINAGE file it is one line, AFTER-fashion,
                 * as general rule 9 on IV-35 has it. */
                int adv = st->adv == -2 ? (f->linage ? 1 : -1)
                        : st->adv == -1 ? 999 : st->adv;
                if (st->adv_before && st->adv != -2) adv = -adv;
                /* BEFORE 0 is not AFTER 0: IKFCBL00 writes the line with X'01'
                 * and no no-op ahead of it. Zero has no negative, so it goes
                 * as BEFORE CSP, which is exactly that. */
                if (st->adv_before && st->adv == 0 && st->adv_sym < 0) adv = -1013;
                if (f->varrec) gen_write_rdw(f, wrec);
                gen_linage_sizes(f);
                if (st->adv_sym >= 0) {
                    need_sym_base(syms[st->adv_sym]);
                    gen_load(syms[st->adv_sym], st->adv_sub, "PWK1");
                    asm_line("", "ZAP", "DWK(8),PWK1(16)", "");
                    asm_line("", "CVB", "1,DWK", "ADVANCING identifier LINES");
                    if (st->adv_before) {
                        char lz[16];
                        snprintf(lz, sizeof lz, "L%04d", ++genlabel);
                        asm_line("", "LCR", "1,1", "negative marks a BEFORE");
                        asm_line("", "BNZ", lz, "");
                        asm_line("", "LH", "1,=H'-1013'", "BEFORE 0: write, no spacing");
                        asm_line(lz, "DS", "0H", "");
                    }
                } else {
                    snprintf(b, sizeof b, "1,%d", adv < 0 ? -adv : adv);
                    asm_line("", "LA", b, adv < 0 ? "BEFORE" : "AFTER");
                    if (adv < 0) asm_line("", "LCR", "1,1", "negative marks a BEFORE");
                }
                snprintf(b, sizeof b, "1,%sQ", f->pbuf);
                asm_line("", "STH", b, "this line's request");
                snprintf(b, sizeof b, "1,%sP", f->pbuf);
                asm_line("", "LA", b, "");
                asm_line("", "L", "15,VADV", "");
                asm_line("", "BALR", "14,15", "carriage control and PUT");
                reset_bases();
                gen_file_status(f, "00");
                if (st->eop) {
                    snprintf(b, sizeof b, "L%04d", st->lab2);
                    asm_line("", "LTR", "15,15", "END-OF-PAGE?");
                    asm_line("", "BZ", b, "no: past the imperative statements");
                }
                break;
            }
            if (f->varrec) {
                /* The RDW carries the length of the record description named
                 * (IV-33: that is the record written), plus its own four. */
                const Sym *rw = syms[f->rdw_sym];
                gen_write_rdw(f, wrec);
                need_sym_base(rw);
                snprintf(b, sizeof b, "%s,%s", f->label, rw->label);
                asm_line("", "PUT", b, "variable-length record");
                gen_file_status(f, "00");
                break;
            }
            need_sym_base(syms[f->rec_sym]);
            snprintf(b, sizeof b, "%s,%s", f->label, syms[f->rec_sym]->label);
            asm_line("", "PUT", b, "");
            gen_file_status(f, "00");
            break;
        }
        case ST_INSPECT: {
            /* One left-to-right pass per phrase, as II-68 to II-70 have it:
             * at each position the operands are tried in the order written,
             * the first that matches tallies or replaces and the scan steps
             * past its string; none matching steps one character. TALLYING
             * and REPLACING in one statement are two such passes. Before
             * either, each operand's BEFORE/AFTER range is found in the
             * field as it stands, so no replacement moves a boundary; and a
             * LEADING operand stays live only while its matches have been
             * contiguous from the start of its range, a FIRST operand until
             * its one replacement. The operations used to run one after
             * another over the whole field, so a later operand saw what an
             * earlier one had replaced (#32).
             *
             * R7 is the field's start, R5 its end, R3 the position, R4
             * scratch. Everything per operand lives in cells -- the range,
             * the next-contiguous position, a live flag, a tally, the
             * operand addresses -- so nothing inside the loop needs a base
             * register loaded. */
            const Sym *sy = syms[st->dst];
            int n = st->dsub ? sy->elem : sy->bytes;
            /* A signed item is its digits; an overpunched sign is lifted off
             * for the scan and put back after it. */
            int sg = st->ins_unsign && ins_signed(sy), sgpos = sy->sgn_lead ? 0 : n - 1;
            char f[64], g[64], sgcell[16] = "";
            if (sg && sy->sgn_sep) n = sy->digits;
            else if (sg) {
                snprintf(sgcell, sizeof sgcell, "ISG%04d", ++genlabel);
                pend(sgcell, "DS", "C", "the sign an INSPECT keeps");
            }
            snprintf(b, sizeof b, " INSPECT %s", sy->name);
            asm_comment(b);
            for (int pass = 0; pass < 2; pass++) {
                int ops[16], nops = 0;
                for (int k = 0; k < st->ins_n; k++) {
                    const InsOp *o = &insops[st->ins_first + k];
                    int tallying = (o->kind <= INS_T_CHARS);
                    if (tallying != (pass == 0)) continue;
                    if (nops >= 16) die("an INSPECT phrase takes at most 16 operands here");
                    ops[nops++] = st->ins_first + k;
                }
                if (!nops) continue;
                use_inspect = 1;
                if (nops > max_insops) max_insops = nops;
                asm_comment(pass == 0 ? "  TALLYING pass" : "  REPLACING pass");
                need_sym_base(sy);
                field_ref_m(sy, st->dsub, FR_SS_NOLEN, n, 6, f, sizeof f);
                snprintf(b, sizeof b, "7,%s", f);
                asm_line("", "LA", b, "the field");
                if (sg && sy->sgn_sep && sy->sgn_lead) asm_line("", "LA", "7,1(7)", "past its sign");
                if (sgcell[0]) {
                    snprintf(b, sizeof b, "%s,%d(7)", sgcell, sgpos); asm_line("", "MVC", b, "keep the sign");
                    snprintf(b, sizeof b, "%d(7),X'F0'", sgpos);      asm_line("", "OI", b, "the digit alone");
                }
                if (var_len(sy) && !st->dsub) gen_var_len(sy, 5);
                else {
                    snprintf(b, sizeof b, "5,%s", intern_full(n));
                    asm_line("", "L", b, "its length");
                }
                asm_line("", "AR", "5,7", "its end");
                for (int j = 0; j < nops; j++) {
                    const InsOp *o = &insops[ops[j]];
                    int chars = (o->kind == INS_T_CHARS || o->kind == INS_R_CHARS);
                    if (!chars) {
                        if (o->c_len > 4095) die("an INSPECT operand longer than 4095 bytes is not implemented");
                        if (o->c_sym >= 0) ins_operand_ref(o->c_sym, o->c_len, st->ins_unsign, g, sizeof g);
                        else snprintf(g, sizeof g, "%s", o->c_lab);
                        snprintf(b, sizeof b, "4,%s", g); asm_line("", "LA", b, "the string looked for");
                        snprintf(b, sizeof b, "4,INSOPA+%d", 4 * j); asm_line("", "ST", b, "");
                    }
                    if (pass == 1) {
                        if (o->by_sym >= 0) ins_operand_ref(o->by_sym, o->by_len, st->ins_unsign, g, sizeof g);
                        else snprintf(g, sizeof g, "%s", o->by_lab);
                        snprintf(b, sizeof b, "4,%s", g); asm_line("", "LA", b, "the replacement");
                        snprintf(b, sizeof b, "4,INSOPB+%d", 4 * j); asm_line("", "ST", b, "");
                    }
                    if (o->bf_len) {
                        /* BEFORE/AFTER INITIAL: the first occurrence of the
                         * bounding string. BEFORE ranges up to it, or over the
                         * whole field when absent; AFTER from just past it, or
                         * over nothing. */
                        char lls[16], llf[16], llnf[16], llgo[16];
                        snprintf(lls, sizeof lls, "L%04d", ++genlabel);  snprintf(llf, sizeof llf, "L%04d", ++genlabel);
                        snprintf(llnf, sizeof llnf, "L%04d", ++genlabel); snprintf(llgo, sizeof llgo, "L%04d", ++genlabel);
                        if (o->bf_sym >= 0) ins_operand_ref(o->bf_sym, o->bf_len, st->ins_unsign, g, sizeof g);
                        else snprintf(g, sizeof g, "%s", o->bf_lab);
                        asm_line("", "LR", "3,7", "");
                        asm_line(lls, "LR", "4,5", "");
                        asm_line("", "SR", "4,3", "what is left");
                        snprintf(b, sizeof b, "4,%s", intern_half(o->bf_len));
                        asm_line("", "CH", b, "room for the bounding string?");
                        asm_line("", "BL", llnf, "");
                        snprintf(b, sizeof b, "0(%d,3),%s", o->bf_len, g);
                        asm_line("", "CLC", b, "INITIAL");
                        asm_line("", "BE", llf, "");
                        asm_line("", "LA", "3,1(3)", "");
                        asm_line("", "B", lls, "");
                        asm_line(llnf, "DS", "0H", "not found");
                        if (o->bf_after) { asm_line("", "LR", "3,5", "AFTER: nothing"); asm_line("", "LR", "4,5", ""); }
                        else { asm_line("", "LR", "3,7", "BEFORE: the whole field"); asm_line("", "LR", "4,5", ""); }
                        asm_line("", "B", llgo, "");
                        asm_line(llf, "DS", "0H", "found");
                        if (o->bf_after) {
                            snprintf(b, sizeof b, "3,%d(3)", o->bf_len);
                            asm_line("", "LA", b, "AFTER: from just past it");
                            asm_line("", "LR", "4,5", "");
                        } else { asm_line("", "LR", "4,3", "BEFORE: up to it"); asm_line("", "LR", "3,7", ""); }
                        asm_line(llgo, "DS", "0H", "");
                        snprintf(b, sizeof b, "3,INSRLO+%d", 4 * j); asm_line("", "ST", b, "the range");
                        snprintf(b, sizeof b, "4,INSRHI+%d", 4 * j); asm_line("", "ST", b, "");
                        snprintf(b, sizeof b, "3,INSNXT+%d", 4 * j); asm_line("", "ST", b, "");
                    } else {
                        snprintf(b, sizeof b, "7,INSRLO+%d", 4 * j); asm_line("", "ST", b, "the whole field");
                        snprintf(b, sizeof b, "5,INSRHI+%d", 4 * j); asm_line("", "ST", b, "");
                        snprintf(b, sizeof b, "7,INSNXT+%d", 4 * j); asm_line("", "ST", b, "");
                    }
                    snprintf(b, sizeof b, "INSFLG+%d,X'01'", j); asm_line("", "MVI", b, "live");
                    if (pass == 0) {
                        snprintf(b, sizeof b, "INSTLY+%d(4),INSTLY+%d", 4 * j, 4 * j);
                        asm_line("", "XC", b, "its tally");
                    }
                }
                char lpos[16], ldone[16];
                snprintf(lpos, sizeof lpos, "L%04d", ++genlabel);
                snprintf(ldone, sizeof ldone, "L%04d", ++genlabel);
                asm_line("", "LR", "3,7", "the position");
                asm_line(lpos, "CR", "3,5", "at the end?");
                asm_line("", "BNL", ldone, "");
                for (int j = 0; j < nops; j++) {
                    const InsOp *o = &insops[ops[j]];
                    int chars = (o->kind == INS_T_CHARS || o->kind == INS_R_CHARS);
                    int leading = (o->kind == INS_T_LEAD || o->kind == INS_R_LEAD);
                    int len = chars ? 1 : o->c_len;
                    char lnext[16], lkill[16];
                    snprintf(lnext, sizeof lnext, "L%04d", ++genlabel);
                    snprintf(lkill, sizeof lkill, "L%04d", ++genlabel);
                    snprintf(b, sizeof b, " operand %d", j + 1); asm_comment(b);
                    snprintf(b, sizeof b, "INSFLG+%d,X'00'", j); asm_line("", "CLI", b, "still live?");
                    asm_line("", "BE", lnext, "");
                    snprintf(b, sizeof b, "3,INSRLO+%d", 4 * j); asm_line("", "C", b, "in its range yet?");
                    asm_line("", "BL", lnext, "");
                    if (leading) {
                        snprintf(b, sizeof b, "3,INSNXT+%d", 4 * j); asm_line("", "C", b, "LEADING: still contiguous?");
                        asm_line("", "BNE", lkill, "");
                    }
                    snprintf(b, sizeof b, "4,%d(,3)", len); asm_line("", "LA", b, "");
                    snprintf(b, sizeof b, "4,INSRHI+%d", 4 * j); asm_line("", "C", b, "room within its range?");
                    asm_line("", "BH", leading ? lkill : lnext, "");
                    if (!chars) {
                        snprintf(b, sizeof b, "4,INSOPA+%d", 4 * j); asm_line("", "L", b, "");
                        snprintf(b, sizeof b, "0(%d,3),0(4)", len); asm_line("", "CLC", b, "the string?");
                        asm_line("", "BNE", leading ? lkill : lnext, "");
                    }
                    if (pass == 0) {
                        snprintf(b, sizeof b, "4,INSTLY+%d", 4 * j); asm_line("", "L", b, "one more");
                        asm_line("", "LA", "4,1(4)", "");
                        snprintf(b, sizeof b, "4,INSTLY+%d", 4 * j); asm_line("", "ST", b, "");
                    } else {
                        snprintf(b, sizeof b, "4,INSOPB+%d", 4 * j); asm_line("", "L", b, "");
                        snprintf(b, sizeof b, "0(%d,3),0(4)", o->by_len); asm_line("", "MVC", b, "replace");
                        if (o->kind == INS_R_FIRST) { snprintf(b, sizeof b, "INSFLG+%d,X'00'", j); asm_line("", "MVI", b, "FIRST: done"); }
                    }
                    snprintf(b, sizeof b, "3,%d(,3)", len); asm_line("", "LA", b, "past it");
                    if (leading) { snprintf(b, sizeof b, "3,INSNXT+%d", 4 * j); asm_line("", "ST", b, "contiguous so far"); }
                    asm_line("", "B", lpos, "");
                    if (leading) {
                        snprintf(b, sizeof b, "INSFLG+%d,X'00'", j);
                        asm_line(lkill, "MVI", b, "LEADING: a break ends it");
                    }
                    asm_line(lnext, "DS", "0H", "");
                }
                asm_line("", "LA", "3,1(3)", "nothing matched here: the next character");
                asm_line("", "B", lpos, "");
                asm_line(ldone, "DS", "0H", "");
                if (sgcell[0]) {
                    snprintf(b, sizeof b, "%d(1,7),%s", sgpos, sgcell); asm_line("", "MVZ", b, "the sign back");
                }
                reset_bases();
                if (pass == 0) {
                    for (int j = 0; j < nops; j++) {
                        const InsOp *o = &insops[ops[j]];
                        snprintf(b, sizeof b, "4,INSTLY+%d", 4 * j); asm_line("", "L", b, "");
                        asm_line("", "CVD", "4,DWK", "");
                        asm_line("", "ZAP", "PWK1(16),DWK(8)", "");
                        gen_load(syms[o->tally], o->tsub, "PWK2");
                        asm_line("", "AP", "PWK1(16),PWK2(16)", "TALLYING adds");
                        gen_store(syms[o->tally], o->tsub, "PWK1");
                    }
                }
            }
            break;
        }
        case ST_START: {
            File *f = &files[st->dst];
            char sle[16], slc[16];
            snprintf(sle, sizeof sle, "L%04d", st->lab1);
            snprintf(slc, sizeof slc, "L%04d", st->lab2);
            snprintf(b, sizeof b, " START %s", f->name);
            asm_comment(b);
            gen_open_check(f);
            char lemp[16] = "";
            if (may_be_empty(f)) { snprintf(lemp, sizeof lemp, "L%04d", ++genlabel); gen_if_empty(f, "23", lemp); }
            char sn[10]; rpl_name(f, 0, sn, sizeof sn);
            if (f->nalt && st->altkey) snprintf(sn, sizeof sn, "%sQ%d", f->label, st->altkey);
            if (f->org == 2) gen_rrn_to_cell(f);
            /* KEQ and KGE are the same field of the same RPL, and the RPL that
             * is positioned has to be the one the following READ uses -- VSAM
             * keeps position per RPL. So this is the one place a second
             * control block cannot stand in for a runtime change, and MODCB
             * earns its keep. It runs once per START, not once per record.
             *
             * A MODCB that fails takes the INVALID KEY path. The feedback code
             * decoded there will be whatever the RPL last held rather than a
             * reason for this failure, which is worth knowing but not worth
             * machinery: MODCB against a control block the assembler built
             * cannot fail for any reason a COBOL program can cause. */
            /* GREATER THAN is NOT LESS THAN the next key there could be:
             * the search argument, taken as one unsigned binary number, plus
             * one -- exact, since the key has a fixed length. The argument is
             * the user's key (or RELATIVE KEY), so it is kept, stepped, used
             * by POINT and put back. A key of all X'FF' has nothing after it:
             * INVALID KEY, status 23. */
            const Sym *arg = NULL; Sym cell;
            char kref[64], save[16], lmax[16], lend[16];
            if (st->rec >= 0)
                snprintf(b, sizeof b, "RPL=%s,OPTCD=(%s,GEN),KEYLEN=%d", sn,
                         st->src ? "KGE" : "KEQ", syms[st->rec]->bytes);
            else
            snprintf(b, sizeof b, "RPL=%s,OPTCD=(%s)", sn,
                     st->src ? "KGE" : "KEQ");
            asm_line("", "MODCB", b, st->src == 2 ? "greater than: not less than the next key"
                                     : st->src ? "not less than" : "equal to");
            asm_line("", "LTR", "15,15", "");
            asm_line("", "BNZ", sle, "");
            if (st->src == 2) {
                if (f->org == 2) {
                    if (f->rrn_via_cell) { rrn_cell_sym(f, &cell); arg = &cell; }
                    else arg = syms[f->key_sym];
                } else arg = syms[st->rec >= 0 ? st->rec : st->altkey ? f->alt_sym[st->altkey - 1] : f->key_sym];
                if (arg->bytes > 255) die("START KEY IS GREATER THAN: the key is over 255 bytes");
                snprintf(save, sizeof save, "SKG%04d", ++genlabel);
                snprintf(lmax, sizeof lmax, "L%04d", ++genlabel);
                snprintf(lend, sizeof lend, "L%04d", ++genlabel);
                snprintf(b, sizeof b, "CL%d", arg->bytes);
                pend(save, "DS", b, "START GREATER: the key, kept");
                need_sym_base(arg);
                field_ref_m(arg, NULL, FR_SS_NOLEN, 0, 6, kref, sizeof kref);
                snprintf(b, sizeof b, "%s(%d),%s", save, arg->bytes, kref);
                asm_line("", "MVC", b, "keep the key");
                snprintf(b, sizeof b, "1,%s+%d", arg->label, arg->bytes - 1);
                asm_line("", "LA", b, "its last byte");
                snprintf(b, sizeof b, "2,%d", arg->bytes);
                asm_line("", "LA", b, "");
                char lp[16], ldone[16];
                snprintf(lp, sizeof lp, "L%04d", ++genlabel);
                snprintf(ldone, sizeof ldone, "L%04d", ++genlabel);
                asm_line(lp, "SR", "0,0", "add one, carrying to the left");
                asm_line("", "IC", "0,0(0,1)", "");
                asm_line("", "A", "0,=F'1'", "");
                asm_line("", "STC", "0,0(0,1)", "");
                asm_line("", "C", "0,=F'256'", "a carry?");
                asm_line("", "BL", ldone, "");
                asm_line("", "BCTR", "1,0", "");
                snprintf(b, sizeof b, "2,%s", lp);
                asm_line("", "BCT", b, "");
                asm_line("", "B", lmax, "all X'FF': nothing is greater");
                asm_line(ldone, "DS", "0H", "");
            }
            snprintf(b, sizeof b, "RPL=%s", sn);
            asm_line("", "POINT", b, "position by key");
            if (st->rec >= 0) {
                char rc[16];
                snprintf(rc, sizeof rc, "SKG%04d", ++genlabel);
                pend(rc, "DS", "F", "what POINT returned");
                snprintf(b, sizeof b, "15,%s", rc);
                asm_line("", "ST", b, "");
                snprintf(b, sizeof b, "RPL=%s,OPTCD=(FKS),KEYLEN=%d", sn,
                         syms[st->altkey ? f->alt_sym[st->altkey - 1] : f->key_sym]->bytes);
                asm_line("", "MODCB", b, "the whole key again");
                snprintf(b, sizeof b, "15,%s", rc);
                asm_line("", "L", b, "");
            }
            if (st->src == 2) {
                need_sym_base(arg);
                field_ref(arg, NULL, arg->bytes, 6, kref, sizeof kref);
                snprintf(b, sizeof b, "%s,%s", kref, save);
                asm_line("", "MVC", b, "the key as it was");
            }
            rpl_mark(f, sn);
            asm_line("", "LTR", "15,15", "positioned?");
            asm_line("", "BNZ", sle, "");
            rpl_set_ref(f, sn);                        /* the key of reference, VI-30 */
            posn_here(f, st->src == 2);
            if (f->posn && (st->src || st->rec >= 0)) posn_set(f, "KS", 1, "the record found, whichever it is");
            gen_vsam_status(f, sn, vs_start);
            asm_line("", "B", slc, "");
            asm_line(sle, "DS", "0H", "INVALID KEY");
            reset_bases();
            gen_vsam_status(f, sn, vs_start);
            reset_bases();
            if (st->src == 2) {
                asm_line("", "B", lend, "");
                asm_line(lmax, "DS", "0H", "");
                reset_bases();
                need_sym_base(arg);
                field_ref(arg, NULL, arg->bytes, 6, kref, sizeof kref);
                snprintf(b, sizeof b, "%s,%s", kref, save);
                asm_line("", "MVC", b, "the key as it was");
                gen_file_status(f, "23");
                gen_use_call();
                asm_line(lend, "DS", "0H", "");
                reset_bases();
            }
            if (lemp[0]) { asm_line(lemp, "DS", "0H", ""); reset_bases(); }
            break;
        }
        case ST_REWRITE:
        case ST_DELETE: {
            File *f = &files[st->dst];
            int erase = (st->op == ST_DELETE);
            char keyout[16] = "";
            char wle[16], wlc[16];
            snprintf(wle, sizeof wle, "L%04d", st->lab1);
            snprintf(wlc, sizeof wlc, "L%04d", st->lab2);
            snprintf(b, sizeof b, " %s %s", erase ? "DELETE" : "REWRITE",
                     erase ? f->name : syms[f->rec_sym]->name);
            asm_comment(b);
            gen_open_check(f);
            if (!f->opened_io)
                die("REWRITE and DELETE need the file opened I-O");
            if (f->update) {
                /* The record goes back through the pointer the last GET
                 * returned, into the very buffer it came from, and PUTX with
                 * no output DCB tells QSAM to write that block back where it
                 * was read. Nothing here knows or cares whether the dataset is
                 * blocked. */
                if (st->src >= 0) {
                    const Sym *sv = syms[st->src];
                    asm_comment("  FROM: fill the record area first");
                    need_sym_base(syms[st->rec]); need_sym_base(sv);
                    emit_move(syms[st->rec], NULL, sv, NULL);
                }
                need_sym_base(syms[f->rec_sym]);
                snprintf(b, sizeof b, "1,U%03d", st->dst);
                asm_line("", "L", b, "where the last READ left the record");
                if (f->varrec) {
                    /* The record goes back at the length it was read with:
                     * IV-29, the rewritten record is the same size. */
                    need_sym_base(syms[f->rdw_sym]);
                    asm_line("", "LR", "2,1", "");
                    asm_line("", "LH", "3,0(0,1)", "the length in the buffer's RDW");
                    snprintf(b, sizeof b, "4,%s", syms[f->rdw_sym]->label); asm_line("", "LA", b, "");
                    asm_line("", "LR", "5,3", "");
                    asm_line("", "MVCL", "2,4", "back into the buffer");
                } else {
                    snprintf(b, sizeof b, "0(%d,1),%s", f->reclen, syms[f->rec_sym]->label);
                    asm_line("", "MVC", b, "back into the buffer");
                }
                asm_line("", "PUTX", f->label, "write that block back");
                gen_file_status(f, "00");
                break;
            }
            if (f->org == 2 && f->access != 0) gen_rrn_to_cell(f);
            if (erase && f->org == 0)
                die("a record cannot be deleted from a VSAM ESDS -- entry "
                    "sequence is fixed once written");
            if (st->src >= 0) {
                const Sym *sv = syms[st->src];
                asm_comment("  FROM: fill the record area first");
                need_sym_base(syms[st->rec]); need_sym_base(sv);
                emit_move(syms[st->rec], NULL, sv, NULL);
            }
            char un[10]; rpl_name(f, 0, un, sizeof un);
            if (f->access != 0) {
                /* RANDOM or DYNAMIC: the record is the one whose key is in
                 * the record area, READ or no READ (VI-13, VI-27). PUT and
                 * ERASE act on a held record, so GET it first, for update --
                 * around a copy of the record area, which the GET would
                 * otherwise overwrite with the stored record. A key VSAM
                 * cannot find is feedback 16, status 23 (#37). */
                const Sym *rs = syms[f->rec_sym];
                need_sym_base(rs);
                if (f->reclen > 256) {
                    snprintf(b, sizeof b, "2,%sS", f->label); asm_line("", "LA", b, "");
                    snprintf(b, sizeof b, "3,%s", intern_half(f->reclen)); asm_line("", "LH", b, "");
                    snprintf(b, sizeof b, "4,%s", rs->label); asm_line("", "LA", b, "");
                    asm_line("", "LR", "5,3", "");
                    asm_line("", "MVCL", "2,4", "keep the record area");
                } else {
                    snprintf(b, sizeof b, "%sS(%d),%s", f->label, f->reclen, rs->label);
                    asm_line("", "MVC", b, "keep the record area");
                }
                if (f->access == 2) {
                    posn_lost(f);
                    snprintf(b, sizeof b, "RPL=%s,OPTCD=(DIR,UPD,KEQ)", un);
                    asm_line("", "MODCB", b, "by key, for update");
                    asm_line("", "LTR", "15,15", "");
                    asm_line("", "BNZ", wle, "");
                }
                snprintf(b, sizeof b, "RPL=%s", un);
                asm_line("", "GET", b, "hold the record the key names");
                rpl_mark(f, un);
                asm_line("", "LR", "0,15", "");
                need_sym_base(rs);
                if (f->reclen > 256) {
                    snprintf(b, sizeof b, "2,%s", rs->label); asm_line("", "LA", b, "");
                    snprintf(b, sizeof b, "3,%s", intern_half(f->reclen)); asm_line("", "LH", b, "");
                    snprintf(b, sizeof b, "4,%sS", f->label); asm_line("", "LA", b, "");
                    asm_line("", "LR", "5,3", "");
                    asm_line("", "MVCL", "2,4", "the record area back");
                } else {
                    snprintf(b, sizeof b, "%s(%d),%sS", rs->label, f->reclen, f->label);
                    asm_line("", "MVC", b, "the record area back");
                }
                asm_line("", "LTR", "15,0", "found?");
                asm_line("", "BNZ", wle, "");
            }
            /* Neither macro takes a key. The RPL is holding the record the
             * last GET returned (or the GET just above), and that is the one
             * acted on -- which is why changing the key first is an error
             * rather than a move. */
            if (!erase && f->keepkey) {
                /* VSAM refuses a changed key too (feedback 96), but then has
                 * no place for the next READ to go on from. */
                char lsame[16], g[64];
                const Sym *ks = syms[f->key_sym];
                snprintf(lsame, sizeof lsame, "L%04d", ++genlabel);
                need_sym_base(ks);
                field_ref(ks, NULL, ks->bytes, 6, g, sizeof g);
                snprintf(b, sizeof b, "%s,KL%03d", g, st->dst);
                asm_line("", "CLC", b, "the key it was READ with?");
                asm_line("", "BE", lsame, "");
                gen_file_status(f, "21");
                gen_use_call();
                char lout[16]; snprintf(lout, sizeof lout, "L%04d", ++genlabel);
                asm_line("", "B", lout, "INVALID KEY");
                asm_line(lsame, "DS", "0H", "");
                reset_bases();
                snprintf(keyout, sizeof keyout, "%s", lout);
            }
            if (!erase) gen_vsam_reclen(f, un, syms[st->rec]);
            need_sym_base(syms[f->rec_sym]);
            snprintf(b, sizeof b, "RPL=%s", un);
            asm_line("", erase ? "ERASE" : "PUT", b,
                     erase ? "erase the held record" : "put the held record back");
            rpl_mark(f, un);
            asm_line("", "LTR", "15,15", "done?");
            asm_line("", "BNZ", wle, "");
            if (!erase) for (int k = 0; k < f->nalt; k++) if (f->alt_dup[k]) vs_dupcheck = 1;
            gen_vsam_status(f, un, vs_upd);
            vs_dupcheck = 0;
            asm_line("", "B", wlc, "");
            asm_line(wle, "DS", "0H", "INVALID KEY");
            reset_bases();
            gen_vsam_status(f, un, vs_upd);
            if (keyout[0]) asm_line(keyout, "DS", "0H", "");
            reset_bases();
            break;
        }
        case ST_PERFORM: {
            char p1[16], f[16], r[16], lt[16], le[16], pt[16];
            snprintf(p1, sizeof p1, "P%04d", st->dst);
            snprintf(f,  sizeof f,  "F%04d", st->src);
            snprintf(pt, sizeof pt, "PT%03d", i);
            if (!strcmp(st->para, st->thru)) snprintf(b, sizeof b, " PERFORM %s", st->para);
            else snprintf(b, sizeof b, " PERFORM %s THRU %s", st->para, st->thru);
            asm_comment(b);

            int looping = (st->cond != NULL) || (st->times_expr != NULL);
            if (st->vary_sym >= 0)
                emit_set_from_expr(syms[st->vary_sym], st->vary_from, 0);
            if (st->vary2_sym >= 0) {
                /* VARYING ... AFTER: every level starts from its FROM. Then
                 * the outermost condition ends the whole thing; an inner
                 * condition true resets its own level, augments the level
                 * above, and retests from there; the body runs only when
                 * every condition is false, and augments the innermost. */
                emit_set_from_expr(syms[st->vary2_sym], st->vary2_from, 0);
                if (st->vary3_sym >= 0) emit_set_from_expr(syms[st->vary3_sym], st->vary3_from, 0);
                int l1 = ++genlabel, l2 = ++genlabel, l3 = ++genlabel, lr2 = ++genlabel, lr3 = ++genlabel, lx = ++genlabel;
                char s1[16], s2[16], s3[16], sr2[16], sr3[16], sx[16];
                snprintf(s1, sizeof s1, "L%04d", l1); snprintf(s2, sizeof s2, "L%04d", l2);
                snprintf(s3, sizeof s3, "L%04d", l3); snprintf(sr2, sizeof sr2, "L%04d", lr2);
                snprintf(sr3, sizeof sr3, "L%04d", lr3); snprintf(sx, sizeof sx, "L%04d", lx);
                asm_line(s1, "DS", "0H", "outer test"); reset_bases();
                gen_cond(st->cond, lx, 1);
                asm_line(s2, "DS", "0H", "AFTER test"); reset_bases();
                gen_cond(st->acond2, lr2, 1);
                if (st->vary3_sym >= 0) {
                    asm_line(s3, "DS", "0H", "second AFTER test"); reset_bases();
                    gen_cond(st->acond3, lr3, 1);
                }
                snprintf(r, sizeof r, "R%04d", ++nret);
                perform_enter(st->src, nret);
                branch_para(st->dst, "");
                asm_line(r, "DS", "0H", "");
                reload_block();
                reset_bases();
                perform_return(st->src, nret);
                if (st->vary3_sym >= 0) {
                    emit_set_from_expr(syms[st->vary3_sym], st->vary3_by, 1);
                    asm_line("", "B", s3, "");
                    asm_line(sr3, "DS", "0H", "innermost done: reset it, step the middle"); reset_bases();
                    emit_set_from_expr(syms[st->vary3_sym], st->vary3_from, 0);
                    emit_set_from_expr(syms[st->vary2_sym], st->vary2_by, 1);
                    asm_line("", "B", s2, "");
                } else {
                    emit_set_from_expr(syms[st->vary2_sym], st->vary2_by, 1);
                    asm_line("", "B", s2, "");
                }
                asm_line(sr2, "DS", "0H", "AFTER level done: reset it, step the outer"); reset_bases();
                emit_set_from_expr(syms[st->vary2_sym], st->vary2_from, 0);
                emit_set_from_expr(syms[st->vary_sym], st->vary_by, 1);
                asm_line("", "B", s1, "");
                asm_line(sx, "DS", "0H", ""); reset_bases();
                break;
            }
            if (st->times_expr) {
                int L = gen_expr(st->times_expr, 0, 0, 1);
                char top[32]; tail_op("WK0", L, top, sizeof top);
                snprintf(b, sizeof b, "DWK(8),%s", top);
                asm_line("", "ZAP", b, "");
                asm_line("", "CVB", "2,DWK", "repeat count");
                snprintf(b, sizeof b, "2,%s", pt); asm_line("", "ST", b, "");
            }

            int ltop = ++genlabel, lend = ++genlabel;
            snprintf(lt, sizeof lt, "L%04d", ltop);
            snprintf(le, sizeof le, "L%04d", lend);
            if (looping) { asm_line(lt, "DS", "0H", ""); reset_bases(); }
            /* UNTIL tests before each iteration, so the body may run zero
               times -- that is the COBOL rule, not an implementation choice. */
            if (st->cond) gen_cond(st->cond, lend, 1);
            if (st->times_expr) {
                snprintf(b, sizeof b, "2,%s", pt); asm_line("", "L", b, "");
                asm_line("", "LTR", "2,2", "");
                asm_line("", "BNP", le, "");
            }

            snprintf(r, sizeof r, "R%04d", ++nret);
            perform_enter(st->src, nret);
            branch_para(st->dst, "");
            asm_line(r, "DS", "0H", "");
            reload_block();
            reset_bases();
            perform_return(st->src, nret);

            if (st->vary_sym >= 0)
                emit_set_from_expr(syms[st->vary_sym], st->vary_by, 1);
            if (st->times_expr) {
                snprintf(b, sizeof b, "2,%s", pt); asm_line("", "L", b, "");
                asm_line("", "BCTR", "2,0", "");
                snprintf(b, sizeof b, "2,%s", pt); asm_line("", "ST", b, "");
            }
            if (looping) {
                asm_line("", "B", lt, "");
                asm_line(le, "DS", "0H", "");
                reset_bases();
            }
            break;
        }
        case ST_SEARCH: {
            const Sym *tb = syms[st->dst];
            const Sym *ix = syms[st->serial && st->src >= 0 ? st->src : tb->index_sym];
            if (st->serial) {
                char lp[16], le[16], fx[64];
                int ltop = ++genlabel;
                snprintf(lp, sizeof lp, "L%04d", ltop);
                snprintf(le, sizeof le, "L%04d", st->lab1);
                snprintf(b, sizeof b, " SEARCH %s", tb->name);
                asm_comment(b);
                asm_line(lp, "DS", "0H", "");
                reset_bases();
                need_sym_base(ix);
                field_ref_m(ix, NULL, FR_RX, ix->bytes, 6, fx, sizeof fx);
                snprintf(b, sizeof b, "1,%s", fx); asm_line("", "L", b, "the index");
                asm_line("", "LTR", "1,1", "below the first occurrence?");
                asm_line("", "BNP", le, "AT END");
                if (tb->odo_dep >= 0) {
                    gen_load(syms[tb->odo_dep], NULL, "PWK2");
                    asm_line("", "ZAP", "DWK(8),PWK2(16)", "");
                    asm_line("", "CVB", "2,DWK", "DEPENDING ON count");
                    asm_line("", "CR", "1,2", "past the current last?");
                } else if (tb->occurs <= 32767) {
                    snprintf(b, sizeof b, "1,%s", intern_half(tb->occurs));
                    asm_line("", "CH", b, "past the last occurrence?");
                } else {
                    snprintf(b, sizeof b, "1,%s", intern_full(tb->occurs));
                    asm_line("", "C", b, "past the last occurrence?");
                }
                asm_line("", "BH", le, "AT END");
                for (int k = 0; k < st->nwhen; k++) {
                    reset_bases();
                    gen_cond(st->whens[k], st->when_lab[k], 1);
                }
                reset_bases();
                need_sym_base(ix);
                field_ref_m(ix, NULL, FR_RX, ix->bytes, 6, fx, sizeof fx);
                snprintf(b, sizeof b, "1,%s", fx); asm_line("", "L", b, "");
                asm_line("", "LA", "1,1(1)", "next occurrence");
                snprintf(b, sizeof b, "1,%s", fx); asm_line("", "ST", b, "");
                if (st->vary_sym >= 0) {
                    /* VARYING: stepped in step with the index, whatever it is */
                    Node *one = node(N_LIT); strcpy(one->lit, "1"); one->litscale = 0;
                    emit_set_from_expr(syms[st->vary_sym], one, 1);
                }
                asm_line("", "B", lp, "");
                reset_bases();
                break;
            }
            /* Binary search over a KEY table. Low and high live in storage
             * rather than registers because gen_cond is free to use any work
             * register, so nothing may stay live across it. */
            char lo[16], hi[16], lp[16], up[16];
            snprintf(lo, sizeof lo, "SL%03d", i);
            snprintf(hi, sizeof hi, "SH%03d", i);
            snprintf(lp, sizeof lp, "SP%03d", i);   /* loop top */
            snprintf(up, sizeof up, "SU%03d", i);   /* raise the low bound */
            snprintf(b, sizeof b, " SEARCH ALL %s", tb->name);
            asm_comment(b);
            asm_line("", "LA", "1,1", "");
            snprintf(b, sizeof b, "1,%s", lo);  asm_line("", "ST", b, "low = 1");
            if (tb->odo_dep >= 0) {
                gen_load(syms[tb->odo_dep], NULL, "PWK2");
                asm_line("", "ZAP", "DWK(8),PWK2(16)", "");
                asm_line("", "CVB", "1,DWK", "DEPENDING ON count");
            } else {
                /* LA reaches 4095; a longer table needs the count as a
                 * constant. */
                if (tb->occurs <= 4095) {
                    snprintf(b, sizeof b, "1,%d", tb->occurs);
                    asm_line("", "LA", b, "");
                } else {
                    snprintf(b, sizeof b, "1,%s", intern_full(tb->occurs));
                    asm_line("", "L", b, "");
                }
            }
            snprintf(b, sizeof b, "1,%s", hi);  asm_line("", "ST", b, "high = OCCURS");
            asm_line(lp, "DS", "0H", "");
            reset_bases();
            snprintf(b, sizeof b, "1,%s", lo);  asm_line("", "L", b, "");
            snprintf(b, sizeof b, "2,%s", hi);  asm_line("", "L", b, "");
            asm_line("", "CR", "1,2", "low > high means it is not there");
            snprintf(b, sizeof b, "L%04d", st->lab1);
            asm_line("", "BH", b, "");
            asm_line("", "AR", "1,2", "");
            asm_line("", "SRA", "1,1", "mid = (low + high) / 2");
            need_sym_base(ix);
            field_ref_m(ix, NULL, FR_RX, ix->bytes, 6, b + 64, 64);
            snprintf(b, sizeof b, "1,%s", b + 64);
            asm_line("", "ST", b, "the index is the occurrence number");
            gen_cond(st->cond,  st->lab2, 1);      /* key = value: found */
            gen_cond(st->cond2, st->src, 1);       /* key < value: raise low */
            /* key > value: lower the high bound and go round again. */
            need_sym_base(ix);
            field_ref_m(ix, NULL, FR_RX, ix->bytes, 6, b + 64, 64);
            snprintf(b, sizeof b, "1,%s", b + 64);
            asm_line("", "L", b, "");
            asm_line("", "BCTR", "1,0", "");
            snprintf(b, sizeof b, "1,%s", hi);  asm_line("", "ST", b, "high = mid - 1");
            asm_line("", "B", lp, "");
            snprintf(up, sizeof up, "L%04d", st->src);
            asm_line(up, "DS", "0H", "");
            reset_bases();
            need_sym_base(ix);
            field_ref_m(ix, NULL, FR_RX, ix->bytes, 6, b + 64, 64);
            snprintf(b, sizeof b, "1,%s", b + 64);
            asm_line("", "L", b, "");
            asm_line("", "LA", "1,1(1)", "");
            snprintf(b, sizeof b, "1,%s", lo);  asm_line("", "ST", b, "low = mid + 1");
            asm_line("", "B", lp, "");
            reset_bases();
            break;
        }
        case ST_CALL: {
            char pl[16], vc[16];
            snprintf(pl, sizeof pl, "PL%03d", i);
            snprintf(vc, sizeof vc, "VC%03d", i);
            snprintf(b, sizeof b, " CALL '%s'", st->para);
            asm_comment(b);
            if (call_now) {
                st->local_cells = 1;
                char resume[16];
                int nwords = st->ndop ? st->ndop : 1;
                snprintf(resume, sizeof resume, "CLX%04d", i);
                asm_line("", "B", resume, "skip this CALL's private cells");
                long before_cells = est_pc;
                snprintf(b, sizeof b, "%dF", nwords);
                asm_line(pl, "DS", b, "CALL parameter list");
                if (st->src < 0) {
                    snprintf(b, sizeof b, "V(%s)", st->para);
                    asm_line(vc, "DC", b, "static entry address");
                    nwords++;
                }
                est_pc = before_cells + nwords * 4 + 3;  /* fullword alignment */
                asm_line(resume, "DS", "0H", "");
            }
            for (int k = 0; k < st->ndop; k++) {
                const Sym *a = syms[st->dop[k].sym];
                char fa[64];
                need_sym_base(a);
                field_ref_m(a, st->dop[k].sub, FR_RX, a->bytes, 6, fa, sizeof fa);
                snprintf(b, sizeof b, "0,%s", fa);
                asm_line("", "LA", b, a->name);
                snprintf(b, sizeof b, "0,%s+%d", pl, k * 4);
                asm_line("", "ST", b, "");
            }
            if (st->ndop) {
                /* OS/360 convention: the high bit of the last address marks the
                 * end of the list, which is how the callee knows where to stop. */
                snprintf(b, sizeof b, "%s+%d,X'80'", pl, (st->ndop - 1) * 4);
                asm_line("", "OI", b, "high bit marks the last argument");
            }
            if (st->src >= 0) {
                /* By name: the name goes into an 8-byte field, space padded,
                 * and COBDCAL loads the program if it is not already loaded
                 * and calls it with R1 -> the parameter list. */
                const Sym *nm = syms[st->src];
                char fn[64];
                use_dcal = 1;
                asm_line("", "MVC", "DYNNAME,=CL8' '", "");
                need_sym_base(nm);
                field_ref_m(nm, NULL, FR_SS_NOLEN, nm->bytes, 7, fn, sizeof fn);
                snprintf(b, sizeof b, "DYNNAME(%d),%s", nm->bytes, fn);
                asm_line("", "MVC", b, "the program name");
                snprintf(b, sizeof b, "1,%s", pl);
                asm_line("", "LA", b, "");
                asm_line("", "ST", "1,DYNPARM+4", "the callee's parameter list");
                asm_line("", "LA", "1,DYNPARM", "");
                snprintf(b, sizeof b, "8(1),X'%s'", st->had_atend ? "01" : "00");
                asm_line("", "MVI", b, st->had_atend ? "ON OVERFLOW: a failed LOAD comes back"
                                                     : "no ON OVERFLOW: a failed LOAD abends");
                asm_line("", "L", "15,VDCAL", "");
                asm_line("", "BALR", "14,15", "CALL identifier: load by name and call");
                reset_bases();
                if (st->had_atend) {
                    char lo[16], lc[16];
                    snprintf(lo, sizeof lo, "L%04d", st->lab1);
                    snprintf(lc, sizeof lc, "L%04d", st->lab2);
                    asm_line("", "CLI", "DYNPARM+9,X'01'", "could it not be loaded?");
                    asm_line("", "BE", lo, "then nothing was called: ON OVERFLOW");
                    gen_call_retcode();
                    asm_line("", "B", lc, "");
                    asm_line(lo, "DS", "0H", "ON OVERFLOW");
                    reset_bases();
                    break;
                }
                gen_call_retcode();
                break;
            }
            snprintf(b, sizeof b, "1,%s", pl);
            asm_line("", "LA", b, "R1 -> parameter list");
            snprintf(b, sizeof b, "15,%s", vc);
            asm_line("", "L", b, "");
            asm_line("", "BALR", "14,15", "static call, resolved by the linkage editor");
            gen_call_retcode();
            if (st->had_atend) {
                /* Linked in before the run: never an overflow. */
                char lc[16];
                snprintf(lc, sizeof lc, "L%04d", st->lab2);
                asm_line("", "B", lc, "a CALL literal is linked in: no overflow");
                reset_bases();
            }
            break;
        }
        case ST_CANCEL: {
            use_dcal = 1;
            asm_comment(" CANCEL");
            asm_line("", "MVC", "DYNNAME,=CL8' '", "");
            if (st->src >= 0) {
                const Sym *nm = syms[st->src];
                char fn[64];
                need_sym_base(nm);
                field_ref_m(nm, NULL, FR_SS_NOLEN, nm->bytes, 7, fn, sizeof fn);
                snprintf(b, sizeof b, "DYNNAME(%d),%s", nm->bytes, fn);
                asm_line("", "MVC", b, "the program name");
            } else {
                int n = (int)strlen(st->para);
                snprintf(b, sizeof b, "DYNNAME(%d),%s", n, procedure_literal(st->para, n, n));
                asm_line("", "MVC", b, "the program name");
            }
            asm_line("", "LA", "1,DYNPARM", "");
            asm_line("", "L", "15,VCANC", "");
            asm_line("", "BALR", "14,15", "release it, if it was loaded");
            reset_bases();
            break;
        }
        case ST_EXITPGM:
        {
            char here[16];
            asm_comment(" EXIT PROGRAM: back to the caller; no effect in a main program");
            snprintf(here, sizeof here, "L%04d", ++genlabel);
            gen_br_main(1, here);
            /* RETURN-CODE, if the program ever named it, is the step's
             * condition code -- IBM passes it back in R15. It must be loaded
             * BEFORE the registers are restored, since the restore overwrites
             * R15's base and the halfword is addressed off it. */
            if (retcode_sym >= 0) {
                /* RETURN-CODE is the step's condition code, handed back in
                 * R15. Two things constrain the order. The value is addressed
                 * off a base locator, so it must be loaded while the bases
                 * still hold -- that is, before the registers are restored.
                 * And the usual LM 14,12,12(13) reloads R15 along with the
                 * rest, which would discard it. So the restore is split: R14
                 * and R0-R12 come back individually and R15 is left alone,
                 * which is what IBM's own epilogue does. */
                char rf[96], rb[128];
                field_ref_m(syms[retcode_sym], NULL, FR_RX, 2, 6, rf, sizeof rf);
                snprintf(rb, sizeof rb, "15,%s", rf);
                asm_line("", "LH", rb, "RETURN-CODE -> the step's condition code");
                asm_line("", "L", "13,4(13)", "restore caller's save area");
                asm_line("", "L", "14,12(13)", "caller's return address");
                asm_line("", "LM", "0,12,20(13)", "caller's R0-R12; R15 keeps the code");
            } else {
                asm_line("", "L", "13,4(13)", "restore caller's save area");
                asm_line("", "LM", "14,12,12(13)", "restore caller's registers");
                asm_line("", "SR", "15,15", "return code 0");
            }
            asm_line("", "BR", "14", "return to caller");
            asm_line(here, "DS", "0H", "");
            reset_bases();      /* the way here skipped any loaded for RETURN-CODE */
            break;
        }
        case ST_STOP:
            if (st->src == 2) { gen_stop_literal(st->para); break; }
            gen_stop_run(has_display, st->src == 1);
            break;
        case ST_DISPLAY_LIT: {
            int off = 0;
            asm_comment(st->upon_console ? " DISPLAY UPON CONSOLE" : " DISPLAY");
            if (st->varying) { gen_display_varying(st); st->litlen = 0; ++ndlit; break; }
            for (int k = 0; k < st->ndop; k++) {
                if (st->dop[k].sym < 0) {
                    const char *sl = procedure_literal(st->dop[k].lit, st->dop[k].litlen,
                                                st->dop[k].litlen);
                    snprintf(b, sizeof b, "DSPBUF+%d(%d),%s", off, st->dop[k].litlen, sl);
                    asm_line("", "MVC", b, "");
                    off += st->dop[k].litlen;
                } else if (display_converts(syms[st->dop[k].sym])) {
                    const Sym *sy = syms[st->dop[k].sym];
                    int n = st->dop[k].part_len;
                    need_sym_base(sy);
                    gen_display_digits(sy, st->dop[k].sub);
                    snprintf(b, sizeof b, "DSPBUF+%d(%d),ZWK+%d", off, n, st->dop[k].part_off);
                    asm_line("", "MVC", b, "");
                    off += n;
                } else {
                    const Sym *sy = syms[st->dop[k].sym];
                    int n = st->dop[k].part_len;
                    char f[64];
                    need_sym_base(sy);
                    if (st->dop[k].sub) {
                        field_ref_m(sy, st->dop[k].sub, FR_RX, sy->elem, 6, f, sizeof f);
                        snprintf(b, sizeof b, "6,%s", f);
                        asm_line("", "LA", b, "the element");
                        snprintf(b, sizeof b, "DSPBUF+%d(%d),%d(6)", off, n, st->dop[k].part_off);
                    } else snprintf(b, sizeof b, "DSPBUF+%d(%d),%s+%d", off, n, sy->label, st->dop[k].part_off);
                    asm_line("", "MVC", b, "");
                    off += n;
                }
                if (off > 120) die("internal: DISPLAY line longer than 120 characters");
            }
            if (st->upon_console) {
                use_wto = 1;
                snprintf(b, sizeof b, "1,%d", off); asm_line("", "LA", b, "");
                asm_line("", "STH", "1,WTOLEN", "");
                asm_line("", "LA", "1,WTOPARM", "");
                asm_line("", "L", "15,VWTO", "");
                asm_line("", "BALR", "14,15", "to the operator");
                st->litlen = off;
                break;
            }
            snprintf(lab, sizeof lab, "PARM%04d", ++ndlit);
            snprintf(b, sizeof b, "1,%s", lab);
            asm_line("", "LA", b, "");
            asm_line("", "L", "15,VDISP", "");
            asm_line("", "BALR", "14,15", "");
            st->litlen = off;                 /* remembered for the parm list */
            break;
        }
        case ST_DISPLAY_ID:
            break;
        case ST_TRACE:
            asm_comment(st->src ? " READY TRACE" : " RESET TRACE");
            asm_line("", "MVI", st->src ? "TRCFLG,1" : "TRCFLG,0", "");
            break;
        case ST_ONTEST: {
            /* ON: this statement's count, then the measured schedule. */
            char c[16], k[16], fire[16], els[16];
            snprintf(c, sizeof c, "ONC%04d", i);
            snprintf(k, sizeof k, "ONK%04d", i);
            snprintf(fire, sizeof fire, "L%04d", ++genlabel);
            snprintf(els, sizeof els, "L%04d", st->dst);
            if (st->lab3) snprintf(b, sizeof b, " ON %d AND EVERY %d UNTIL %d", st->lab1, st->lab2, st->lab3);
            else if (st->lab2) snprintf(b, sizeof b, " ON %d AND EVERY %d", st->lab1, st->lab2);
            else snprintf(b, sizeof b, " ON %d", st->lab1);
            asm_comment(b);
            snprintf(b, sizeof b, "15,%s", c); asm_line("", "L", b, "");
            asm_line("", "LA", "15,1(,15)", "");
            snprintf(b, sizeof b, "15,%s", c); asm_line("", "ST", b, "counted");
            snprintf(b, sizeof b, "15,%s", k); asm_line("", "C", b, "the first time");
            asm_line("", "BE", fire, "");
            if (!st->lab2) { asm_line("", "B", els, "only once"); }
            else {
                asm_line("", "BL", els, "not yet");
                if (st->lab3) {
                    snprintf(b, sizeof b, "15,%s+8", k); asm_line("", "C", b, "UNTIL");
                    asm_line("", "BNL", els, "");
                }
                if (st->lab2 > 1) {
                    asm_line("", "LR", "1,15", "");
                    snprintf(b, sizeof b, "1,%s", k); asm_line("", "S", b, "since the first");
                    asm_line("", "SR", "0,0", "");
                    snprintf(b, sizeof b, "0,%s+4", k); asm_line("", "D", b, "EVERY");
                    asm_line("", "LTR", "0,0", "");
                    asm_line("", "BNZ", els, "");
                }
            }
            asm_line(fire, "DS", "0H", "");
            reset_bases();
            break;
        }
        case ST_TRANSFORM: {
            /* A translate table built here each time from the identity:
             * FROM's characters indexed, TO's stored, then TR. */
            const Sym *t = syms[st->dst];
            char lp[16], fr[64];
            snprintf(b, sizeof b, " TRANSFORM %s", t->name);
            asm_comment(b);
            asm_line("", "MVC", "TRWK(256),TRID", "the identity");
            for (int k = 0; k < 2; k++) {
                const Dop *d = &st->dop[k];
                int reg = k ? 7 : 6;
                if (d->sym >= 0) {
                    need_sym_base(syms[d->sym]);
                    field_ref_m(syms[d->sym], d->sub, FR_RX, d->litlen, reg, fr, sizeof fr);
                    snprintf(b, sizeof b, "%d,%s", reg, fr);
                } else if (d->lit[0] || !d->part_off) {
                    snprintf(b, sizeof b, "%d,%s", reg, procedure_literal(d->lit, d->litlen, d->litlen));
                } else {
                    snprintf(b, sizeof b, "%d,TF%04d%c", reg, i, k ? 'T' : 'F');
                }
                asm_line("", "LA", b, k ? "TO" : "FROM");
            }
            snprintf(b, sizeof b, "15,%d", st->dop[0].litlen); asm_line("", "LA", b, "");
            snprintf(lp, sizeof lp, "L%04d", ++genlabel);
            asm_line(lp, "SR", "1,1", "");
            asm_line("", "IC", "1,0(,6)", "a FROM character");
            asm_line("", "LA", "1,TRWK(1)", "its place in the table");
            asm_line("", "MVC", "0(1,1),0(7)", "gets the TO character");
            asm_line("", "LA", "6,1(,6)", "");
            if (st->dop[1].litlen > 1) asm_line("", "LA", "7,1(,7)", "");
            snprintf(b, sizeof b, "15,%s", lp); asm_line("", "BCT", b, "");
            int n = st->dsub ? t->elem : t->bytes;
            need_sym_base(t);
            if (st->dsub) {
                field_ref_m(t, st->dsub, FR_RX, t->elem, 6, fr, sizeof fr);
                snprintf(b, sizeof b, "6,%s", fr); asm_line("", "LA", b, "the element");
            }
            if (var_len(t) && !st->dsub) {
                char tr[16], l1[16], l2[16];
                snprintf(tr, sizeof tr, "TR%04dX", i); snprintf(l1, sizeof l1, "L%04d", ++genlabel); snprintf(l2, sizeof l2, "L%04d", ++genlabel);
                pend(tr, "TR", "0(0,6),TRWK", "executed: a piece of a varying item");
                gen_var_len(t, 2);
                need_sym_base(t);
                field_ref_m(t, NULL, FR_RX, 0, 6, fr, sizeof fr);
                snprintf(b, sizeof b, "6,%s", fr); asm_line("", "LA", b, "the item");
                asm_line(l1, "LTR", "3,2", "what is left");
                asm_line("", "BNP", l2, "");
                snprintf(b, sizeof b, "3,%s", intern_half(256)); asm_line("", "CH", b, "");
                asm_line("", "BNH", "*+8", ""); asm_line("", "LA", "3,256", "a piece");
                asm_line("", "SR", "2,3", ""); asm_line("", "BCTR", "3,0", "");
                snprintf(b, sizeof b, "3,%s", tr); asm_line("", "EX", b, "");
                asm_line("", "LA", "6,1(3,6)", ""); asm_line("", "B", l1, "");
                asm_line(l2, "DS", "0H", "");
                reset_bases();
                break;
            }
            for (int off = 0; off < n; off += 256) {
                int m = n - off < 256 ? n - off : 256;
                if (st->dsub) snprintf(b, sizeof b, "%d(%d,6),TRWK", off, m);
                else snprintf(b, sizeof b, "%s+%d(%d),TRWK", t->label, off, m);
                asm_line("", "TR", b, "");
            }
            break;
        }
        case ST_EXHIBIT: {
            /* EXHIBIT: a line built with a cursor, EXCUR, since CHANGED
             * leaves pieces out at run time; then the DISPLAY runtime.
             * Measured forms: NAMED prints NAME = value; CHANGED prints the
             * changed values and blanks in place of the others; CHANGED
             * NAMED prints only the changed ones; literals always print;
             * pieces are one space apart; the first execution counts as a
             * change for everything; each statement keeps its own copy. */
            int named = st->src & 1, changed = (st->src & 2) != 0;
            char ef[16], done[16], fr[64];
            snprintf(ef, sizeof ef, "EF%04d", i);
            asm_comment(changed ? (named ? " EXHIBIT CHANGED NAMED" : " EXHIBIT CHANGED")
                                : (named ? " EXHIBIT NAMED" : " EXHIBIT"));
            asm_line("", "LA", "1,DSPBUF", "");
            asm_line("", "ST", "1,EXCUR", "the line so far");
            for (int k = 0; k < st->ndop; k++) {
                const Dop *d = &st->dop[k];
                int dyn_sep = changed && named;
                /* the separator: static except for CHANGED NAMED, where it
                 * depends on whether anything is on the line yet */
                if (dyn_sep) {
                    char nosep[16];
                    snprintf(nosep, sizeof nosep, "L%04d", ++genlabel);
                    asm_line("", "L", "1,EXCUR", "");
                    asm_line("", "LA", "15,DSPBUF", "");
                    asm_line("", "CR", "1,15", "anything yet?");
                    asm_line("", "BE", nosep, "");
                    asm_line("", "MVI", "0(1),C' '", "");
                    asm_line("", "LA", "1,1(,1)", "");
                    asm_line("", "ST", "1,EXCUR", "");
                    asm_line(nosep, "DS", "0H", "");
                    reset_bases();
                } else if (k) {
                    asm_line("", "L", "1,EXCUR", "");
                    asm_line("", "MVI", "0(1),C' '", "");
                    asm_line("", "LA", "1,1(,1)", "");
                    asm_line("", "ST", "1,EXCUR", "");
                }
                if (d->sym < 0) {
                    asm_line("", "L", "1,EXCUR", "");
                    snprintf(b, sizeof b, "0(%d,1),%s", d->litlen, procedure_literal(d->lit, d->litlen, d->litlen));
                    asm_line("", "MVC", b, "a literal");
                    snprintf(b, sizeof b, "1,%d(,1)", d->litlen); asm_line("", "LA", b, "");
                    asm_line("", "ST", "1,EXCUR", "");
                    continue;
                }
                const Sym *sy = syms[d->sym];
                int raw = d->sub ? sy->elem : sy->bytes;
                char save[16], chg[16], nxt[16];
                snprintf(save, sizeof save, "E%04dK%d", i, k);
                snprintf(chg, sizeof chg, "L%04d", ++genlabel);
                snprintf(nxt, sizeof nxt, "L%04d", ++genlabel);
                if (changed) {
                    if (raw > 256) die("EXHIBIT CHANGED of an item over 256 bytes is not implemented");
                    snprintf(b, sizeof b, "%s,0", ef); asm_line("", "CLI", b, "the first time?");
                    asm_line("", "BE", chg, "");
                    need_sym_base(sy);
                    if (d->sub) {
                        field_ref_m(sy, d->sub, FR_RX, sy->elem, 6, fr, sizeof fr);
                        snprintf(b, sizeof b, "6,%s", fr); asm_line("", "LA", b, "");
                        snprintf(b, sizeof b, "%s(%d),0(6)", save, raw);
                    } else snprintf(b, sizeof b, "%s(%d),%s", save, raw, sy->label);
                    asm_line("", "CLC", b, "changed since this EXHIBIT last ran?");
                    asm_line("", "BNE", chg, "");
                    if (!named) {
                        asm_line("", "L", "1,EXCUR", "");
                        snprintf(b, sizeof b, "0(%d,1),%s", d->part_len, procedure_literal("", 0, d->part_len));
                        asm_line("", "MVC", b, "unchanged: blanks in its place");
                        snprintf(b, sizeof b, "1,%d(,1)", d->part_len); asm_line("", "LA", b, "");
                        asm_line("", "ST", "1,EXCUR", "");
                    } else {
                        /* unchanged under NAMED: nothing, and take back the
                         * separator just written */
                        char keep[16];
                        snprintf(keep, sizeof keep, "L%04d", ++genlabel);
                        asm_line("", "L", "1,EXCUR", "");
                        asm_line("", "LA", "15,DSPBUF", "");
                        asm_line("", "CR", "1,15", "");
                        asm_line("", "BE", keep, "");
                        asm_line("", "BCTR", "1,0", "");
                        asm_line("", "ST", "1,EXCUR", "");
                        asm_line(keep, "DS", "0H", "");
                    }
                    asm_line("", "B", nxt, "");
                    asm_line(chg, "DS", "0H", "");
                    reset_bases();
                    need_sym_base(sy);
                    if (d->sub) {
                        field_ref_m(sy, d->sub, FR_RX, sy->elem, 6, fr, sizeof fr);
                        snprintf(b, sizeof b, "6,%s", fr); asm_line("", "LA", b, "");
                        snprintf(b, sizeof b, "%s(%d),0(6)", save, raw);
                    } else snprintf(b, sizeof b, "%s(%d),%s", save, raw, sy->label);
                    asm_line("", "MVC", b, "remembered for next time");
                }
                if (named) {
                    char nm[140];
                    int nl = snprintf(nm, sizeof nm, "%s = ", d->lit);
                    asm_line("", "L", "1,EXCUR", "");
                    snprintf(b, sizeof b, "0(%d,1),%s", nl, procedure_literal(nm, nl, nl));
                    asm_line("", "MVC", b, "the name");
                    snprintf(b, sizeof b, "1,%d(,1)", nl); asm_line("", "LA", b, "");
                    asm_line("", "ST", "1,EXCUR", "");
                }
                need_sym_base(sy);
                if (display_converts(sy)) {
                    gen_display_digits(sy, d->sub);
                    asm_line("", "L", "1,EXCUR", "");
                    snprintf(b, sizeof b, "0(%d,1),ZWK", d->part_len);
                } else {
                    asm_line("", "L", "1,EXCUR", "");
                    if (d->sub) {
                        field_ref_m(sy, d->sub, FR_RX, sy->elem, 6, fr, sizeof fr);
                        snprintf(b, sizeof b, "6,%s", fr); asm_line("", "LA", b, "the element");
                        snprintf(b, sizeof b, "0(%d,1),0(6)", d->part_len);
                    } else snprintf(b, sizeof b, "0(%d,1),%s", d->part_len, sy->label);
                }
                asm_line("", "MVC", b, "the value");
                if (var_len(sy) && !d->sub) {
                    gen_var_len(sy, 2);
                    asm_line("", "L", "1,EXCUR", "");
                    asm_line("", "AR", "1,2", "its length now");
                } else { snprintf(b, sizeof b, "1,%d(,1)", d->part_len); asm_line("", "LA", b, ""); }
                asm_line("", "ST", "1,EXCUR", "");
                asm_line(nxt, "DS", "0H", "");
                reset_bases();
            }
            if (changed) { snprintf(b, sizeof b, "%s,1", ef); asm_line("", "MVI", b, "not the first time again"); }
            snprintf(done, sizeof done, "L%04d", ++genlabel);
            asm_line("", "L", "1,EXCUR", "");
            asm_line("", "LA", "15,DSPBUF", "");
            asm_line("", "SR", "1,15", "the line's length");
            asm_line("", "STH", "1,EXLEN", "");
            asm_line("", "LA", "1,EXPARM", "");
            asm_line("", "L", "15,VDISP", "");
            asm_line("", "BALR", "14,15", "");
            (void)done;
            break;
        }

        case ST_COMPUTE: {
            const Sym *d = syms[st->dst];
            snprintf(b, sizeof b, " COMPUTE %s%s = ...%s", d->name,
                     st->rounded ? " ROUNDED" : "",
                     st->size_err ? " (ON SIZE ERROR)" : "");
            asm_comment(b);
            char lok[16], lskip[16];
            if (st->size_err) {
                use_szflg = 1;
                snprintf(lok, sizeof lok, "L%04d", ++genlabel);
                snprintf(lskip, sizeof lskip, "L%04d", ++genlabel);
                snprintf(gen_size_skip, sizeof gen_size_skip, "%s", lskip);
                if (st->size_first) asm_line("", "MVI", "SZFLG,X'00'", "no size error yet");
            }
            char top[32];
            if (IS_FLOAT(d) || expr_has_float(st->expr)) {
                gen_fexpr(st->expr, 0);
                if (IS_FLOAT(d)) {
                    gen_fstore_sym(d, st->dsub);
                    if (st->size_err) {
                        asm_line(lskip, "DS", "0H", "");
                        reset_bases();
                        gen_size_skip[0] = 0;
                        if (st->size_last) {
                            snprintf(b, sizeof b, "L%04d", st->lab2);
                            asm_line("", "CLI", "SZFLG,X'00'", "any size error in the series?");
                            asm_line("", "BE", b, "none: past the imperative statements");
                        }
                    }
                    break;
                }
                gen_fpk("PWK1", d->scale);          /* ROUNDED is what the conversion does anyway */
                snprintf(top, sizeof top, "PWK1(16)");
            } else {
                int rs, rp;
                expr_shape(st->expr, d->scale, &rs, &rp);
                int L = gen_expr(st->expr, 0, d->scale, d->scale > rs ? pk_bytes(rp + d->scale - rs) : 1);
                gen_rescale_t("WK0", L, rs, d->scale, st->rounded);
                tail_op("WK0", L, top, sizeof top);
            }
            if (st->size_err) {
                snprintf(b, sizeof b, "PWK1(16),%s", top);
                asm_line("", "ZAP", b, "");
                /* A size error is a result whose magnitude has more integer
                 * digits than the item holds -- after ROUNDED, since rounding
                 * can carry. The magnitude is compared against 10 to the
                 * item's digit count at the item's scale; the sign nibble is
                 * forced positive so one compare covers both signs. */
                char lim[40];
                lim[0] = '1';
                memset(lim + 1, '0', (size_t)d->digits);
                lim[d->digits + 1] = 0;
                asm_line("", "ZAP", "WK1(16),PWK1(16)", "");
                asm_line("", "OI", "WK1+15,X'0F'", "magnitude");
                { char kr[48]; snprintf(b, sizeof b, "WK1(16),%s", const_ref(lim, kr, sizeof kr)); }
                asm_line("", "CP", b, "against 10 ** digits");
                asm_line("", "BL", lok, "fits");
                asm_line("", "MVI", "SZFLG,X'01'", "size error: the item is left alone");
                asm_line("", "B", lskip, "");
                asm_line(lok, "DS", "0H", "");
                reset_bases();
                store_arith = 1;
                gen_store(d, st->dsub, "PWK1");
                store_arith = 0;
                asm_line(lskip, "DS", "0H", "");
                reset_bases();
                gen_size_skip[0] = 0;
                if (st->size_last) {
                    snprintf(b, sizeof b, "L%04d", st->lab2);
                    asm_line("", "CLI", "SZFLG,X'00'", "any size error in the series?");
                    asm_line("", "BE", b, "none: past the imperative statements");
                }
            } else { store_arith = 1; gen_store_op(d, st->dsub, top); store_arith = 0; }
            break;
        }
        case ST_MOVE:
        case ST_ADD:
        case ST_SUB: {
            const Sym *d = syms[st->dst];
            const char *verb = st->op == ST_MOVE ? "MOVE" :
                               st->op == ST_ADD  ? "ADD"  : "SUBTRACT";
            const char *figname = fig_name(st->fig);
            if (st->fig)      snprintf(b, sizeof b, " %s %s -> %s", verb, figname, d->name);
            else if (st->imm == 2) snprintf(b, sizeof b, " %s %s -> %s", verb, st->lit, d->name);
            else if (st->imm) snprintf(b, sizeof b, " %s %s -> %s", verb, st->immdigits, d->name);
            else              snprintf(b, sizeof b, " %s %s -> %s", verb, syms[st->src]->name, d->name);
            asm_comment(b);
            if (st->op != ST_MOVE && (IS_FLOAT(d) || (!st->imm && IS_FLOAT(syms[st->src])))) {
                /* ADD x TO f, SUBTRACT f FROM y: as COMPUTE, in floating point. */
                Node dn, sn, opn;
                memset(&dn, 0, sizeof dn); memset(&sn, 0, sizeof sn); memset(&opn, 0, sizeof opn);
                dn.kind = N_SYM; dn.sym = st->dst; dn.sub = st->dsub;
                if (st->imm) { sn.kind = N_LIT; snprintf(sn.lit, sizeof sn.lit, "%s", st->immdigits); sn.litscale = st->immscale; }
                else { sn.kind = N_SYM; sn.sym = st->src; sn.sub = st->ssub; }
                opn.kind = st->op == ST_ADD ? N_ADD : N_SUB; opn.l = &dn; opn.r = &sn;
                if (st->size_err) die("ON SIZE ERROR with a floating-point ADD or SUBTRACT is not implemented; use COMPUTE");
                gen_fexpr(&opn, 0);
                if (IS_FLOAT(d)) gen_fstore_sym(d, st->dsub);
                else { gen_fpk("PWK1", d->scale); store_arith = 1; gen_store(d, st->dsub, "PWK1"); store_arith = 0; }
                break;
            }
            if (st->op == ST_MOVE && d->usage == U_COMP && !d->is_index && d->scale >= 0
                && (d->elem == 2 || d->elem == 4)
                && (st->imm == 1 || st->fig == FIG_ZERO)) {
                /* A literal or ZERO into a halfword or fullword binary item:
                 * the value is known here, so one MVC from a binary constant,
                 * as IBM's compilers do (Harry E, H390-MVS), rather than
                 * packing it and converting at run time. NOTRUNC (#45): the
                 * literal's binary value, not its PICTURE digits, and the
                 * low-order 16 or 32 bits of it -- MOVE 30000 to a S9(4) COMP
                 * is 30000, and MOVE 123456 is -7616, both measured on
                 * IKFCBL00. An unsigned receiver takes the magnitude. */
                unsigned long long m = 0; int neg = 0;
                if (st->imm == 1) {
                    const char *q = st->immdigits;
                    if (*q == '-') { neg = 1; q++; } else if (*q == '+') q++;
                    /* modulo 2**32 digit by digit: no 64-bit divide on MVS */
                    for (; *q; q++) m = ((m * 10) + (unsigned)(*q - '0')) & 0xFFFFFFFFULL;
                }
                unsigned long w32 = (unsigned long)(m & 0xFFFFFFFFULL);
                if (neg && d->is_signed) w32 = (unsigned long)((0x100000000ULL - w32) & 0xFFFFFFFFULL);
                long v = (w32 & 0x80000000UL) ? -(long)(0xFFFFFFFFUL - w32) - 1 : (long)w32;
                if (inline_call_cells && !st->dsub && d->bytes == d->elem
                    && v >= 0 && v < 16L * 1024 * 1024) {
                    /* In a large CALL-heavy program, line numbers and other
                     * small binary literals need no shared constant entry. */
                    load_int(2, v, "binary MOVE literal");
                    gen_comp_store_r(d, st->dsub, 2);
                    break;
                }
                const char *kc = intern_full(v);
                char fd[64], ks[32];
                need_sym_base(d);
                /* FR_SS_LEN carries the length inside the reference, which is
                 * the only form that is right for a subscripted receiver:
                 * 0(4,6), not 0(6)(4). The NOLEN form with a length appended
                 * assembled for plain items only, and GL040 found it. */
                field_ref_m(d, st->dsub, FR_SS_LEN, d->elem, 6, fd, sizeof fd);
                snprintf(ks, sizeof ks, "%s%s", kc, d->elem == 2 ? "+2" : "");
                snprintf(b, sizeof b, "%s,%s", fd, ks);
                asm_line("", "MVC", b, "a binary constant");
                break;
            }
            if (st->op == ST_MOVE && IS_FLOAT(d)) {
                if (st->fig == FIG_ZERO || (st->imm == 1)) {
                    char t[48], fd[64];
                    if (st->fig) { asm_line("", "SDR", "0,0", "ZERO"); }
                    else {
                        float_lit_text(st->immdigits, st->immscale, t, sizeof t);
                        snprintf(b, sizeof b, "0,=D'%s'", t);
                        asm_line("", "LD", b, "literal");
                    }
                    (void)fd;
                    gen_fstore_sym(d, st->dsub);
                    break;
                }
                if (st->fig || st->imm == 2) die("only a numeric literal or ZERO moves to a floating-point item");
            }
            if (st->op == ST_MOVE) {
                if (st->fig) {
                    /* Set the first byte and let MVC propagate it across the
                     * rest, one byte at a time, which is what the overlapping
                     * operands of an SS instruction do. That needs no constant
                     * at all -- the earlier version built one the width of the
                     * receiving item, which capped MOVE SPACES at the token
                     * buffer rather than at anything the language cares about.
                     * Addressing goes through R1 so it works the same whether
                     * the item is subscripted or reached off a base locator. */
                    int dn = st->dsub ? d->elem : d->bytes;
                    char fd[64];
                    if (var_len(d) && !st->dsub) { gen_fill_var(d, st->fig, st->lit, st->litlen); reset_bases(); break; }
                    field_ref_m(d, st->dsub, FR_RX, dn, 6, fd, sizeof fd);
                    snprintf(b, sizeof b, "1,%s", fd);
                    asm_line("", "LA", b, figname);
                    int ul = 1;
                    if (st->fig == FIG_ALL) {
                        /* The first copy of the unit, then the overlapping MVC
                         * repeats it: each byte is copied from one unit-length
                         * behind, so the pattern carries across. A unit longer
                         * than the item is simply cut. */
                        ul = st->litlen < dn ? st->litlen : dn;
                        snprintf(b, sizeof b, "0(%d,1),%s", ul, procedure_literal(st->lit, ul, ul));
                        asm_line("", "MVC", b, "the unit");
                    } else {
                        snprintf(b, sizeof b, "0(1),%s", fig_byte(st->fig));
                        asm_line("", "MVI", b, "");
                    }
                    /* Past the first stretch the propagation continues in
                     * further MVCs, each copying a whole number of units
                     * from behind -- st, the most units that fit in 256
                     * bytes, so an ALL pattern keeps its phase (copying from
                     * exactly 256 behind slipped any unit that does not
                     * divide 256). A record area is often longer than 256
                     * bytes, and MOVE SPACES to one was refused (#38). */
                    int stp = (256 / ul) * ul;
                    int first = dn < stp ? dn : stp;
                    if (first > ul) {
                        snprintf(b, sizeof b, "%d(%d,1),0(1)", ul, first - ul);
                        asm_line("", "MVC", b, "propagate across the item");
                    }
                    if (dn <= 4096) {
                        for (int done = first; done < dn; ) {
                            int k = dn - done; if (k > stp) k = stp;
                            snprintf(b, sizeof b, "%d(%d,1),%d(1)", done, k, done - stp);
                            asm_line("", "MVC", b, "and on");
                            done += k;
                        }
                        if (d->edited && d->is_alpha)
                            for (int k = 0; k < d->masklen; k++)
                                if (d->mask[k]) {
                                    snprintf(b, sizeof b, "%d(1),X'%02X'", k, d->mask[k]);
                                    asm_line("", "MVI", b, "the insertion character");
                                }
                        break;
                    }
                    /* Longer than a displacement reaches: a loop, R1
                     * stepping a stretch at a time, R15 counting. */
                    {
                        int rest = dn - first, n = rest / stp, last = rest % stp;
                        char lp[16];
                        snprintf(lp, sizeof lp, "L%04d", ++genlabel);
                        snprintf(b, sizeof b, "15,=F'%d'", n);
                        asm_line("", "L", b, "stretches still to fill");
                        snprintf(b, sizeof b, "%d(%d,1),0(1)", stp, stp);
                        asm_line(lp, "MVC", b, "the next stretch, from the one before");
                        snprintf(b, sizeof b, "1,%d(1)", stp);
                        asm_line("", "LA", b, "");
                        snprintf(b, sizeof b, "15,%s", lp);
                        asm_line("", "BCT", b, "");
                        if (last) {
                            snprintf(b, sizeof b, "%d(%d,1),0(1)", stp, last);
                            asm_line("", "MVC", b, "and the rest");
                        }
                    }
                    break;
                }
                if (st->imm == 2 && !(d->is_alpha || d->is_group)) {
                    /* An alphanumeric literal into a numeric item. COBOL takes
                     * the characters as the digits and aligns on the decimal
                     * point, which for an integer means right-aligned, zero
                     * filled or truncated on the left -- the same rule the
                     * item-to-item path below implements. Being a literal, the
                     * whole thing can be worked out here and moved as one
                     * constant.
                     *
                     * This is legal ANS COBOL and real programs do it. It
                     * stopped compiling when quoted literals were correctly
                     * typed as alphanumeric rather than numeric, which is what
                     * MOVE '20' TO a PIC 99 had been relying on. */
                    if (d->usage != U_DISPLAY || d->is_signed || d->scale != 0 ||
                        d->edited)
                        die("MOVE of a nonnumeric literal to that numeric item "
                            "is not implemented yet -- only an unsigned display "
                            "integer");
                    for (int k = 0; k < st->litlen; k++)
                        if (!isdigit((unsigned char)st->lit[k]))
                            die("MOVE of a nonnumeric literal to a numeric item "
                                "needs the literal to be all digits");
                    int dn = st->dsub ? d->elem : d->bytes;
                    int sn = st->litlen;
                    if (dn > 256) die("MVC is limited to 256 bytes");
                    char pad[MAXSCONST];
                    if (sn >= dn) memcpy(pad, st->lit + (sn - dn), dn);
                    else {
                        memset(pad, '0', dn - sn);
                        memcpy(pad + dn - sn, st->lit, sn);
                    }
                    const char *sl = procedure_literal(pad, dn, dn);
                    char fd[64];
                    need_sym_base(d);
                    field_ref(d, st->dsub, dn, 6, fd, sizeof fd);
                    snprintf(b, sizeof b, "%s,%s", fd, sl);
                    asm_line("", "MVC", b, "literal digits, right aligned");
                    break;
                }
                if (st->imm == 2 && ((var_len(d) && !st->dsub) ||
                                     (d->just && (st->dsub ? d->elem : d->bytes) > 256))) {
                    /* As an alphanumeric item that is the literal. */
                    Sym tmp; memset(&tmp, 0, sizeof tmp);
                    tmp.is_alpha = 1; tmp.bytes = tmp.elem = st->litlen;
                    tmp.occ_parent = tmp.gparent = tmp.index_sym = tmp.askey_sym = tmp.odo_dep = -1;
                    tmp.fd_file = tmp.redef_from = tmp.redef_cap = tmp.parent = -1;
                    snprintf(tmp.label, sizeof tmp.label, "%s", procedure_literal(st->lit, st->litlen, st->litlen));
                    snprintf(tmp.name, sizeof tmp.name, "literal");
                    gen_move_alpha(d, st->dsub, &tmp, NULL);
                    break;
                }
                if (st->imm == 2) {
                    int dn = st->dsub ? d->elem : d->bytes;
                    if (dn > 256 && !d->edited && !d->just && (st->dsub || !var_len(d))) {
                        /* The literal itself fits one MVC. Keep just those
                         * bytes in the constant pool and fill the tail. */
                        char fd[64];
                        field_ref(d, st->dsub, 0, 6, fd, sizeof fd);
                        snprintf(b, sizeof b, "1,%s", fd);
                        asm_line("", "LA", b, "long literal MOVE destination");
                        if (st->litlen) {
                            const char *sl = procedure_literal(st->lit, st->litlen, st->litlen);
                            snprintf(b, sizeof b, "0(%d,1),%s", st->litlen, sl);
                            asm_line("", "MVC", b, "copy only the literal bytes");
                            snprintf(b, sizeof b, "1,%d(,1)", st->litlen);
                            asm_line("", "LA", b, "skip the copied bytes");
                        }
                        gen_space_fill_r1(dn - st->litlen);
                        break;
                    }
                    if (dn > 256) die("MVC is limited to 256 bytes");
                    const char *sl;
                    if (d->edited && d->is_alpha) {
                        /* Alphanumeric edited: the literal's characters into
                         * the data positions, in order, spaces after it, the
                         * insertion characters as the mask has them -- all
                         * known here, so one MVC (#31). */
                        char img[PIC_MAXMASK + 1]; int k = 0;
                        for (int i = 0; i < d->masklen; i++)
                            img[i] = d->mask[i] ? (char)d->mask[i]
                                   : (k < st->litlen ? st->lit[k++] : ' ');
                        for (int i = 0; i < d->masklen; i++)
                            if (d->mask[i]) img[i] = (char)host_from_ebcdic(d->mask[i]);
                        img[d->masklen] = 0;
                        sl = procedure_literal(img, d->masklen, dn);
                    } else if (d->just) {
                        /* A literal is a compile-time string, so JUSTIFIED
                         * costs nothing at run time: pad it on the left, and
                         * keep the right-hand characters when it is too long. */
                        char pad[MAXSCONST];
                        int sn = st->litlen;
                        if (sn >= dn) memcpy(pad, st->lit + (sn - dn), dn);
                        else {
                            memset(pad, ' ', dn - sn);
                            memcpy(pad + dn - sn, st->lit, sn);
                        }
                        sl = procedure_literal(pad, dn, dn);
                    } else sl = procedure_literal(st->lit, st->litlen, dn);
                    char fd[64];
                    field_ref(d, st->dsub, dn, 6, fd, sizeof fd);
                    snprintf(b, sizeof b, "%s,%s", fd, sl);
                    asm_line("", "MVC", b, "literal move, space padded");
                    break;
                }
                if (!st->imm && (d->is_alpha || d->is_group ||
                                 syms[st->src]->is_alpha || syms[st->src]->is_group)) {
                    const Sym *sv = syms[st->src];
                    int s_alpha = sv->is_alpha || sv->is_group;
                    int d_alpha = d->is_alpha  || d->is_group;
                    if (s_alpha && !sv->is_group && !d_alpha && d->usage == U_DISPLAY &&
                        !d->is_signed && d->scale == 0 && !d->edited) {
                        /* Alphanumeric into an unsigned display integer. The
                         * characters are already the zoned digits, so this is a
                         * copy aligned on the right, zero filled or truncated
                         * on the left the way a decimal point alignment would
                         * leave it. */
                        int dn = st->dsub ? d->elem : d->bytes;
                        int sn = st->ssub ? sv->elem : sv->bytes;
                        int cp = dn < sn ? dn : sn;
                        int skip = 0;
                        char fs2[64], fdr[64];
                        if (dn > 256 || cp > 256) die("that move needs a loop");
                        /* Truncate the leading characters of an elementary
                         * alphanumeric sender. Preserve the group and edited
                         * sending forms handled by this older path. */
                        if (!sv->is_group && !sv->is_alphabetic && !sv->edited
                            && (st->ssub || !var_len(sv)))
                            skip = sn - cp;
                        need_sym_base(d); need_sym_base(sv);
                        /* Address the receiver through R1 so the offsets below
                         * are plain displacements. Doing the arithmetic on the
                         * label instead produces a relocatable displacement,
                         * which the assembler rejects (IFO228). */
                        field_ref_m(d, st->dsub, FR_RX, dn, 6, fdr, sizeof fdr);
                        snprintf(b, sizeof b, "1,%s", fdr);
                        asm_line("", "LA", b, "");
                        if (dn > cp) {
                            asm_line("", "MVI", "0(1),C'0'", "zero fill on the left");
                            if (dn - cp > 1) {
                                snprintf(b, sizeof b, "1(%d,1),0(1)", dn - cp - 1);
                                asm_line("", "MVC", b, "");
                            }
                        }
                        field_ref_m(sv, st->ssub, FR_SS_NOLEN, cp, 7, fs2, sizeof fs2);
                        if (skip && !st->ssub && skip < CHUNK - sv->offset % CHUNK) {
                            snprintf(fs2, sizeof fs2, "%s+%d", sv->label, skip);
                        } else if (skip) {
                            /* An indexed sender already has its address in R7.
                             * Take the address for a direct sender that crosses
                             * its base window before forming the MVC operand. */
                            if (!st->ssub) {
                                snprintf(b, sizeof b, "7,%s", fs2);
                                asm_line("", "LA", b, "address of the sending item");
                            }
                            while (skip >= CHUNK) {
                                snprintf(b, sizeof b, "7,%d(,7)", CHUNK - 1);
                                asm_line("", "LA", b, "skip leading digits");
                                skip -= CHUNK - 1;
                            }
                            snprintf(fs2, sizeof fs2, "%d(7)", skip);
                        }
                        snprintf(b, sizeof b, "%d(%d,1),%s", dn - cp, cp, fs2);
                        asm_line("", "MVC", b, "alphanumeric into a numeric item");
                        /* A last character that is no digit still leaves an
                         * unsigned item its F zone, as IKFCBL00 does. */
                        snprintf(b, sizeof b, "%d(1),X'F0'", dn - 1);
                        asm_line("", "OI", b, "unsigned");
                        break;
                    }
                    /* One dispatcher for the category rules, shared with the
                     * Report Writer's SOURCE placement. */
                    emit_move(d, st->dsub, sv, st->ssub);
                    break;
                }
                int alldig = st->imm;
                for (const char *q = st->immdigits; alldig && *q; q++) if (!isdigit((unsigned char)*q)) alldig = 0;
                if (st->imm && alldig && d->usage == U_DISPLAY && !d->edited && !d->is_signed && !d->bwz
                    && !d->sgn_lead && !d->sgn_sep && d->bytes == d->digits && !var_len(d)
                    && d->digits <= 18 && (int)strlen(st->immdigits) <= 34) {
                    /* The literal is already scaled to the receiver: as a
                     * zoned constant of the receiver's width it is one MVC. */
                    char z[40], fd[64];
                    zero_pad(st->immdigits, d->digits, z, sizeof z);
                    need_sym_base(d);
                    field_ref(d, st->dsub, d->digits, 6, fd, sizeof fd);
                    snprintf(b, sizeof b, "%s,%s", fd, procedure_literal(z, d->digits, d->digits));
                    asm_line("", "MVC", b, "numeric literal as zoned digits");
                } else if (st->imm) {
                    gen_load_imm(st->immdigits, "PWK1");
                    gen_store(d, st->dsub, "PWK1");
                } else {
                    /* Item to item, through the same dispatcher the
                     * alphanumeric categories use. This was an inline copy of
                     * emit_move's tail -- load, rescale, store -- which meant a
                     * numeric MOVE never saw anything emit_move learned. That
                     * is the second time a duplicate of this path has gone
                     * stale; there is now only one. */
                    emit_move(d, st->dsub, syms[st->src], st->ssub);
                }
            } else {
                /* Compute at the wider of the two scales, then truncate once on
                   store. Rescaling the source down first would lose digits that
                   the addition still needs: at scale 1, 0.05 + 0.05 must give
                   0.1, not 0.0. */
                int ss = st->imm ? st->immscale : syms[st->src]->scale;
                int ws = d->scale > ss ? d->scale : ss;
                /* Both packed at the same scale: the instruction the machine
                 * has for exactly this, on the fields themselves. AP into the
                 * receiver's own length truncates on the left, which is
                 * COBOL's rule; an unsigned receiver takes the magnitude, as
                 * the sign nibble forced to F makes it. A literal is added at
                 * the receiver's scale from the tail of its constant. */
                char fop[64];
                if (d->usage == U_COMP && !d->edited && ws == d->scale) {
                    /* A binary receiver at one scale: load, add, store. The
                     * general path went CVD, ZAP, AP, ZAP, CVB and back --
                     * six instructions and four decimal operations to add a
                     * fullword. Nothing is lost by skipping them: that path
                     * never truncated a COMP result to its picture either
                     * (CVB stores what the register holds), and STH keeps
                     * the same low halfword whichever way the sum was made.
                     * Only a sum past 31 bits differs -- CVB took a
                     * fixed-point-divide exception, the add wraps -- and the
                     * standard leaves that result undefined. A literal
                     * comes from a halfword constant when it fits one. */
                    const char *op = NULL; long v = 0;
                    if (!st->imm && syms[st->src]->usage == U_COMP && syms[st->src]->scale == d->scale) {
                        const Sym *sv = syms[st->src];
                        need_sym_base(d); need_sym_base(sv);
                        gen_comp_load_r(d, st->dsub, 2, "");
                        if (comp_rx_aligned(sv)) {
                            field_ref(sv, st->ssub, 0, 7, fop, sizeof fop);
                            snprintf(b, sizeof b, "2,%s", fop);
                            asm_line("", sv->elem == 2 ? (st->op == ST_ADD ? "AH" : "SH")
                                                       : (st->op == ST_ADD ? "A"  : "S"),
                                     b, "binary, same scale: in the register");
                        } else {
                            gen_comp_load_r(sv, st->ssub, 3, "");
                            asm_line("", st->op == ST_ADD ? "AR" : "SR", "2,3",
                                     "binary, same scale: in the register");
                        }
                        gen_comp_store_r(d, st->dsub, 2);
                        break;
                    } else if (st->imm && binary_lit_value(st->immdigits, st->immscale, d->scale, &v)) {
                        if (v >= -32768 && v <= 32767) {
                            snprintf(fop, sizeof fop, "%s", intern_half((int)v));
                            op = st->op == ST_ADD ? "AH" : "SH";
                        } else {
                            snprintf(fop, sizeof fop, "%s", intern_full(v));
                            op = st->op == ST_ADD ? "A" : "S";
                        }
                    }
                    if (op) {
                        need_sym_base(d);
                        gen_comp_load_r(d, st->dsub, 2, "");
                        snprintf(b, sizeof b, "2,%s", fop);
                        asm_line("", op, b, "binary, same scale: in the register");
                        gen_comp_store_r(d, st->dsub, 2);
                        break;
                    }
                }
                int direct = d->usage == U_COMP3 && !d->edited && !var_len(d) &&
                    ((!st->imm && syms[st->src]->usage == U_COMP3 && syms[st->src]->scale == d->scale)
                     || (st->imm && packed_lit_operand(st->immdigits, st->immscale, d->scale, fop, sizeof fop)));
                if (direct) {
                    char fd2[64];
                    if (!st->imm) {
                        need_sym_base(syms[st->src]);
                        field_ref_m(syms[st->src], st->ssub, FR_SS_LEN,
                                    st->ssub ? syms[st->src]->elem : syms[st->src]->bytes, 7, fop, sizeof fop);
                    }
                    need_sym_base(d);
                    field_ref_m(d, st->dsub, FR_SS_LEN, st->dsub ? d->elem : d->bytes, 6, fd2, sizeof fd2);
                    /* Finding the receiver's element can evict a direct sender's
                     * base; an indexed sender has its address in R7. */
                    if (!st->imm && !st->ssub) need_sym_base(syms[st->src]);
                    snprintf(b, sizeof b, "%s,%s", fd2, fop);
                    asm_line("", st->op == ST_ADD ? "AP" : "SP", b, "packed, same scale: in place");
                    gen_even_digits(d, st->dsub);
                    if (!d->is_signed) {
                        need_sym_base(d);
                        gen_unsigned_sign(d, st->dsub, "X'0F'", "unsigned: the magnitude, F sign");
                    }
                    break;
                }
                gen_load(d, st->dsub, "PWK1");
                gen_rescale("PWK1", d->scale, ws);
                if (st->imm) { gen_load_imm(st->immdigits, "PWK2"); }
                else { gen_load(syms[st->src], st->ssub, "PWK2"); }
                gen_rescale("PWK2", ss, ws);
                asm_line("", st->op == ST_ADD ? "AP" : "SP", "PWK1(16),PWK2(16)", "");
                gen_rescale("PWK1", ws, d->scale);
                store_arith = 1;
                gen_store(d, st->dsub, "PWK1");
                store_arith = 0;
            }
            break;
        }
        }
    }

    free(order);

    if (cur_para >= 0 && paras[cur_para].is_range_end) emit_range_end(cur_para);
    /* Nothing says what follows the last statement. IKFCBL00's goes back to
     * the caller, as GOBACK does, and from a main program that ends the run. */
    asm_comment(" end of the Procedure Division: an implicit GOBACK");
    gen_stop_run(has_display, 1);
    end_block(0);

    /* ---- the constants region: everything from here on is based on R11
     * and R10, set once in the prologue. Code here -- the sort exits, the
     * report renderers, the SPIE exit -- has no block of its own. */
    in_code = 0;
    cur_block = -1;
    asm_line("", "DROP", "12", "");
    asm_line("COBCON", "DS", "0D", "constants, work areas, out-of-line code");
    in_con = 1; est_con = 0;

    if (use_sort) {
        /* The sort's exits. Entered from the sort with its registers and its
         * save area; they keep both, take up the program's registers as they
         * were at the SORT (base registers above all), and resume the
         * procedure where it last handed control back. SRTYLD is the way
         * back: the sort's registers again, a return code in R15 and, for an
         * insert, the record's address in R1. */
        asm_comment(" SORT exits: E15 resumes the input part, E35 the output");
        asm_line("SRTE15", "STM", "14,12,12(13)", "");
        asm_line("", "LM", "2,12,SRTBAS-SRTE15(15)", "the program's registers");
        asm_line("", "L", "12,SRTR12", "the resume point's code block");
        asm_line("", "ST", "13,SRTR13", "the sort's save area");
        asm_line("", "LA", "13,SAVEAREA", "");
        asm_line("", "L", "14,SRTRES", "");
        asm_line("", "BR", "14", "resume the input part");
        asm_line("SRTE35", "STM", "14,12,12(13)", "");
        asm_line("", "LM", "2,12,SRTBAS-SRTE35(15)", "");
        asm_line("", "L", "12,SRTR12", "");
        asm_line("", "ST", "13,SRTR13", "");
        asm_line("", "L", "0,0(,1)", "the record leaving the sort; 0 at the end");
        asm_line("", "ST", "0,SRTREC", "");
        asm_line("", "MVI", "SRTHAVE,1", "");
        asm_line("", "LA", "13,SAVEAREA", "");
        asm_line("", "L", "14,SRTRES", "");
        asm_line("", "BR", "14", "resume the output part");
        asm_line("SRTYLD", "L", "13,SRTR13", "back to the sort: R15 and R1 are set");
        asm_line("", "L", "14,12(,13)", "");
        asm_line("", "LM", "2,12,28(13)", "");
        asm_line("", "BR", "14", "");
        asm_line("SRTBAS", "DS", "11F", "R2-R12 at the SORT");
    }

    for (int i = 0; i < nfile; i++) if (files[i].posn) emit_posn_routine(&files[i]);
    if (use_dspapp) emit_display_append();
    {
        int any_isam = 0;
        for (int i = 0; i < nfile; i++)
            if (files[i].isam == 2 || (files[i].isam && files[i].opened_output))
                any_isam = 1;
        if (any_isam) {
            asm_comment(" BISAM permanent-error exit; a missing record instead");
            asm_comment(" shows up as a non-zero exception code in the DECB");
            asm_line("ISYNAD", "MVI", "ISFLG,X'01'", "");
            asm_line("", "BR", "14", "");
            asm_line("ISFLG", "DC", "X'00'", "");
            /* One DECB per BISAM READ statement. Layout is exactly what the
             * READ macro generates, confirmed against its expansion. */
            for (int k = 0; k < nstmt; k++) {
                if (stmts[k]->op != ST_READ) continue;
                File *rf = &files[stmts[k]->dst];
                if (rf->isam != 2) continue;
                char lab[16]; snprintf(lab, sizeof lab, "DB%03d", stmts[k]->dst);
                static int done[MAXFILE];
                if (done[stmts[k]->dst]) continue;
                done[stmts[k]->dst] = 1;
                asm_line(lab, "DS", "0F", "BISAM DECB");
                asm_line("", "DC", "A(0)", "+0  ECB");
                asm_line("", "DC", "X'0280'", "+4  type");
                asm_line("", "DC", "AL2(0)", "+6  length");
                char ab[64];
                snprintf(ab, sizeof ab, "A(%s)", rf->label);
                asm_line("", "DC", ab, "+8  DCB");
                asm_line("", "DC", "A(0)", "+12 area, set at OPEN");
                asm_line("", "DC", "A(0)", "+16 record pointer word");
                asm_line("", "DC", "A(0)", "+20 key, set at READ");
                asm_line("", "DC", "AL2(0)", "+24 exception code");
            }
        }
    }
    for (int i = 0; i < nstmt; i++)
        if (stmts[i]->op == ST_SEARCH) {
            char lab[16];
            snprintf(lab, sizeof lab, "SL%03d", i);
            asm_line(lab, "DC", "F'0'", "SEARCH ALL low bound");
            snprintf(lab, sizeof lab, "SH%03d", i);
            asm_line(lab, "DC", "F'0'", "high bound");
        }
    for (int i = 0; i < nstmt; i++)
        if (stmts[i]->op == ST_PERFORM && stmts[i]->times_expr) {
            char lab[16]; snprintf(lab, sizeof lab, "PT%03d", i);
            asm_line("", "DS", "0F", "");
            asm_line(lab, "DC", "F'0'", "PERFORM n TIMES counter: 40000 TIMES is legal (#35)");
        }

    /* ---- report group renderers and page advances, reached only by BAL ---- */
    for (int i = 0; i < nrgroup; i++) emit_report_group(i);
    for (int i = 0; i < nreport; i++)
        if (reports[i].lc_sym >= 0) { emit_report_eject(i); emit_report_advance(i); }
    if (nreport) {
        asm_line("VWRL", "DC", "V(COBWRL)", "");
        for (int i = 0; i < nrgroup; i++) {
            char lab[16];
            snprintf(lab, sizeof lab, "RGP%03d", i);
            Report *rp = &reports[rgroups[i].report];
            snprintf(b, sizeof b, "A(%s)", files[rp->file].label);
            asm_line(lab, "DC", b, rgroups[i].name);
            snprintf(b, sizeof b, "A(%s)", rp->lbl_phy); asm_line("", "DC", b, "the physical line");
            asm_line("", "DC", "A(RTGT)", "");
            asm_line("", "DC", "A(RBUF)", "");
            snprintf(b, sizeof b, "A(%s)", rp->lbl_ctl); asm_line("", "DC", b, "pending carriage control");
            snprintf(b, sizeof b, "A(%s)", syms[rp->lc_sym]->label); asm_line("", "DC", b, "LINE-COUNTER");
            snprintf(b, sizeof b, "X'80',AL3(%s)", rp->has_code ? rp->lbl_blank : "RTBLNK");
            asm_line("", "DC", b, "the blank line; last parameter");
            snprintf(lab, sizeof lab, "RGS%03d", i);
            asm_line(lab, "DS", "F", "return address");
            if (rgroups[i].has_gind) {
                snprintf(lab, sizeof lab, "RGI%03d", i);
                asm_line(lab, "DC", "X'01'", "GROUP INDICATE: show them");
            }
        }
        asm_line("RSUPPR", "DC", "X'00'", "SUPPRESS PRINTING was executed");
        for (int i = 0; i < nreport; i++) {
            if (reports[i].lc_sym < 0) continue;
            asm_line(reports[i].lbl_ctl,  "DC", "C' '",  reports[i].name);
            asm_line(reports[i].lbl_body, "DC", "X'00'", "a body group is on this page");
            asm_line(reports[i].lbl_gen,  "DC", "X'00'", "the first GENERATE has happened");
            asm_line(reports[i].lbl_rh,   "DC", "X'00'", "the REPORT HEADING is on this page");
            asm_line(reports[i].lbl_pf,   "DC", "X'00'", "the PAGE FOOTING is on this page");
            asm_line(reports[i].lbl_sng,  "DC", "F'0'",  "saved next group integer");
            asm_line(reports[i].lbl_phy,  "DC", "F'0'",  "the physical line");
            asm_line(reports[i].lbl_brk,  "DC", "X'00'", "the level of the control break");
            if (reports[i].has_code) {
                snprintf(b, sizeof b, "C' ',C'%s',CL132' '", reports[i].code);
                asm_line(reports[i].lbl_blank, "DC", b, "a blank line with the CODE");
            }
            asm_line(reports[i].lbl_advs, "DS", "F",     "page advance return");
            asm_line(reports[i].lbl_ejcs, "DS", "F",     "eject return");
        }
        asm_line("RTGT", "DS", "F", "target line");
        asm_line("RBUF", "DC", "CL135' '", "ASA byte, room for a CODE, 132 columns");
    }

    /* ---- PERFORM exit cells ---- */
    for (int i = 0; i < npara; i++) {
        if (!paras[i].altered) continue;
        char x[16];
        snprintf(x, sizeof x, "AL%04d", i);
        if (paras[i].alter_to >= 0) snprintf(b, sizeof b, "A(P%04d)", paras[i].alter_to);
        else snprintf(b, sizeof b, "A(0)");
        asm_line(x, "DC", b, paras[i].alter_to >= 0 ? paras[i].name : "bare GO TO: undefined until ALTERed");
        if (use_segs && paras[i].segno >= 50) {
            snprintf(x, sizeof x, "AI%04d", i);
            asm_line(x, "DC", b, "as written: an independent segment's reset");
        }
    }
    if (use_segs) asm_line("SEGCUR", "DC", "X'00'", "the segment control is in");
    for (int i = 0; i < npara; i++) {
        if (!paras[i].is_range_end) continue;
        char x[16], f[16];
        snprintf(x, sizeof x, "X%04d", i); snprintf(f, sizeof f, "F%04d", i);
        if (exit_is_local(i)) {
            if (!used_exit[i]) continue;
            snprintf(b, sizeof b, "A(%s)", x);
            snprintf(x, sizeof x, "XA%04d", i);
        } else {
            snprintf(b, sizeof b, "A(%s)", f);
        }
        asm_line(x, "DC", b, paras[i].name);
    }

    /* ---- constants and parameter lists ---- */
    if (has_display) {
        asm_line("VDISP", "DC", "V(COBDISP)", "");
        asm_line("VTERM", "DC", "V(COBTERM)", "");
    }
    /* Outside the DISPLAY guard: a program may want the date and print
     * nothing. */
    if (curdate_sym >= 0) asm_line("VDATE", "DC", "V(COBDATE)", "");
    for (int i = 0; i < nfile; i++)
        if (files[i].print) { asm_line("VADV", "DC", "V(COBADV)", ""); break; }
    if (uses_switches) {
        /* In the program's own CSECT, where the tests can reach it. */
        asm_line("UPSIB", "DC", "X'00'", "the eight switches, UPSI-0 leftmost");
        if (!is_subprogram) asm_line("VUPSI", "DC", "V(COBUPSI)", "");
    }
    for (int i = 0; i < nstmt; i++)
        if (stmts[i]->op == ST_ACCEPT) {
            asm_line("VACC", "DC", "V(COBACC)", "");
            asm_line("ACCPARM", "DS", "2F", "ACCEPT parameter list");
            asm_line("ACCLEN", "DS", "H", "");
            break;
        }
    ndlit = 0;
    for (int i = 0; i < nstmt; i++) {
        Stmt *st = stmts[i];
        if (st->op == ST_DISPLAY_LIT) {
            char plab[24], llab[24];
            snprintf(plab, sizeof plab, "PARM%04d", ++ndlit);
            snprintf(llab, sizeof llab, "LEN%04d", ndlit);
            asm_line(plab, "DC", "A(DSPBUF)", "");
            snprintf(b, sizeof b, "X'80',AL3(%s)", llab); asm_line("", "DC", b, "last parameter");
            snprintf(b, sizeof b, "H'%d'", st->litlen); asm_line(llab, "DC", b, "");
        }
    }
    if (use_exhibit || use_trace) {
        asm_line("EXPARM", "DC", "A(DSPBUF)", "EXHIBIT and TRACE lines");
        asm_line("", "DC", "X'80',AL3(EXLEN)", "");
        asm_line("EXLEN", "DS", "H", "");
        asm_line("EXCUR", "DS", "A", "the EXHIBIT line's cursor");
    }
    if (use_trace) asm_line("TRCFLG", "DC", "X'00'", "READY TRACE in effect");
    for (int i = 0; i < nstmt; i++) {
        Stmt *st = stmts[i];
        char lb[16];
        if (st->op == ST_EXHIBIT && (st->src & 2)) {
            snprintf(lb, sizeof lb, "EF%04d", i); asm_line(lb, "DC", "X'00'", "EXHIBIT CHANGED: run before");
            for (int k = 0; k < st->ndop; k++) {
                if (st->dop[k].sym < 0) continue;
                const Sym *sy = syms[st->dop[k].sym];
                snprintf(lb, sizeof lb, "E%04dK%d", i, k);
                snprintf(b, sizeof b, "XL%d", st->dop[k].sub ? sy->elem : sy->bytes);
                asm_line(lb, "DS", b, "its value last time");
            }
        }
        if (st->op == ST_ONTEST) {
            snprintf(lb, sizeof lb, "ONC%04d", i); asm_line(lb, "DC", "F'0'", "ON: times reached");
            snprintf(lb, sizeof lb, "ONK%04d", i);
            snprintf(b, sizeof b, "F'%d',F'%d',F'%d'", st->lab1, st->lab2, st->lab3);
            asm_line(lb, "DC", b, "first, EVERY, UNTIL");
        }
        if (st->op == ST_TRANSFORM) {
            for (int k = 0; k < 2; k++) {
                const Dop *d = &st->dop[k];
                if (d->sym >= 0 || d->lit[0] || !d->part_off) continue;
                snprintf(lb, sizeof lb, "TF%04d%c", i, k ? 'T' : 'F');
                asm_line(lb, "DC", fig_byte(d->part_off), "a figurative constant");
            }
        }
    }
    if (use_transform) {
        asm_line("TRWK", "DS", "XL256", "TRANSFORM's table");
        for (int r = 0; r < 16; r++) {
            char hx[40]; int q = 0;
            for (int c = 0; c < 16; c++) q += snprintf(hx + q, sizeof hx - q, "%02X", r * 16 + c);
            snprintf(b, sizeof b, "XL16'%s'", hx);
            asm_line(r ? "" : "TRID", "DC", b, r ? "" : "the identity, for TRANSFORM");
        }
    }

    /* A program without data can still evaluate an expression: PERFORM
     * 2 TIMES does, and its count goes through WK0 and DWK. */
    if (nsym || use_work) {
        asm_comment(" work areas for decimal arithmetic");
        asm_line("DWK", "DS", "D", "CVD/CVB doubleword");
        if (use_hvals) asm_line("HVALS", "DC", "256X'FF'", "HIGH-VALUES, for comparison");
        if (use_lvals) asm_line("LVALS", "DC", "256X'00'", "LOW-VALUES, for comparison");
        if (use_qvals) asm_line("QVALS", "DC", "256X'7D'", "QUOTES, for comparison");
        if (use_spcs)  asm_line("SPCS", "DC", "256C' '", "space padding, for comparison");
        if (use_szflg) asm_line("SZFLG", "DS", "X", "ON SIZE ERROR: set by any receiver of a series");
        if (use_str) asm_line("VSTR", "DC", "V(COBSTR)", "");
        if (use_uns) asm_line("VUNS", "DC", "V(COBUNS)", "");
        if (use_nop) asm_line("VNOP", "DC", "V(COBNOP)", "");
        if (use_float) {
            asm_line("", "DS", "0D", "");
            asm_line("FSTK", "DS", "8D", "floating-point operands waiting, one per nesting level");
            asm_line("VPKF", "DC", "V(COBPKF)", "packed -> floating");
            asm_line("VFPK", "DC", "V(COBFPK)", "floating -> packed");
            asm_line("VFPW", "DC", "V(COBFPW)", "x ** y");
            asm_line("VFDS", "DC", "V(COBFDS)", "floating point as DISPLAY shows it");
        }
        if (use_inspect) {
            /* Sized to the widest phrase in the program: the constants region
             * is 8K, and COBXREF's was within 400 bytes of it. */
            char nf[12], nx[12];
            snprintf(nf, sizeof nf, "%dF", max_insops);
            snprintf(nx, sizeof nx, "XL%d", max_insops);
            asm_line("INSRLO", "DS", nf, "INSPECT: each operand's range");
            asm_line("INSRHI", "DS", nf, "");
            asm_line("INSNXT", "DS", nf, "where a LEADING operand must match next");
            asm_line("INSTLY", "DS", nf, "each operand's tally");
            asm_line("INSOPA", "DS", nf, "the strings looked for");
            asm_line("INSOPB", "DS", nf, "the replacements");
            asm_line("INSFLG", "DS", nx, "live flags");
        }
        if (use_sort) {
            asm_line("SRTSAVE", "DS", "18F", "the save area the sort is called with");
            asm_line("SRTR13", "DS", "F", "the sort's save area, inside an exit");
            asm_line("SRTR12", "DS", "F", "the code block SRTRES is in");
            asm_line("SRTRES", "DS", "F", "where the procedure resumes");
            asm_line("SRTREC", "DS", "F", "E35: the record, or 0 at the end");
            asm_line("SRTHAVE", "DS", "X", "E35 handed a record not yet returned");
        }
        if (use_merge) {
            asm_line("MRGNXT", "DS", "F", "the running MERGE's step, 0 when none");
            asm_line("MRGRSV", "DS", "F", "RETURN's own code block, while it calls");
            asm_line("MRGRT", "DS", "F", "where the step returns to");
            asm_line("MRGRET", "DS", "F", "where a file's READ returns to");
            asm_line("MRGBST", "DS", "F", "the file whose record was taken");
            asm_line("MRGSV2", "DS", "F", "MRGNXT across a SORT");
        }
        if (use_wto) {
            asm_line("VWTO", "DC", "V(COBWTO)", "");
            asm_line("WTOPARM", "DC", "A(DSPBUF),X'80',AL3(WTOLEN)", "DISPLAY UPON CONSOLE");
            asm_line("WTOLEN", "DS", "H", "");
        }
        if (use_wtor) asm_line("VWTOR", "DC", "V(COBWTOR)", "");
        if (use_dcal) {
            asm_line("VDCAL", "DC", "V(COBDCAL)", "");
            asm_line("VCANC", "DC", "V(COBCANC)", "");
            asm_line("DYNPARM", "DC", "A(DYNNAME),A(0),XL4'00'",
                     "CALL identifier: name, parameter list, ON OVERFLOW?, not loaded?");
            asm_line("DYNNAME", "DS", "CL8", "");
        }
        if (use_mvl) {
            asm_line("VMVL", "DC", "V(COBMVL)", "");
            asm_line("MVLPARM", "DC", "A(0),A(0),X'80',AL3(MVLLEN)", "COBMVL: receiver, sender, lengths");
            asm_line("MVLLEN", "DS", "2H", "receiver length, sender length");
        }
        if (use_adt) {
            asm_line("VADT", "DC", "V(COBADT)", "");
            asm_line("ADTP1", "DC", "A(ZWK),X'80',AL3(ADTK1)", "ACCEPT FROM DATE");
            asm_line("ADTP2", "DC", "A(ZWK),X'80',AL3(ADTK2)", "ACCEPT FROM DAY");
            asm_line("ADTP3", "DC", "A(ZWK),X'80',AL3(ADTK3)", "ACCEPT FROM TIME");
            asm_line("ADTK1", "DC", "H'1'", "");
            asm_line("ADTK2", "DC", "H'2'", "");
            asm_line("ADTK3", "DC", "H'3'", "");
        }
        for (int k = 0; k < npend_dc; k++)
            asm_line(pend_dc[k].lab, pend_dc[k].op, pend_dc[k].opd, pend_dc[k].cmt);
        asm_line("PWK1", "DS", "PL16", "");
        asm_line("PWK2", "DS", "PL16", "");
        asm_line("EDSRC", "DS", "PL16", "ED source, sized to the selectors");
        asm_line("EDWK", "DS", "CL64", "ED pattern and result");
        asm_line("ZWK", "DS", "CL24", "zoned work area");
        asm_line("MULT8", "DS", "PL8", "** multiplier");
        asm_line("QTMP", "DS", "PL16", "DP quotient");
        if (use_ntwk) asm_line("NTWK", "DS", "PL16", "NOTRUNC: a COMP result modulo 2**32");
        for (int i = 0; i < 6; i++) {
            char w[8]; snprintf(w, sizeof w, "WK%d", i);
            asm_line(w, "DS", "PL16", i == 0 ? "expression stack" : "");
        }
    }
    for (int i = 0; i < nfile; i++) {
        File *f = &files[i];
        char first[96];
        if (i == 0) asm_comment(" file control blocks");
        if (f->sort) continue;           /* the sort is the SD's access method */
        if (f->vsam) {
            /* VSAM wants an ACB, an RPL and an exit list where QSAM wants a
             * DCB. VSAMIOS builds these with MODCB because it serves any file
             * at run time; a compiler knows the organization, access and mode
             * when it emits them, so they can be assembled outright.
             *
             * MACRF/OPTCD for a KSDS: KEY addressing, SEQ sequence, NUP
             * because no record is being held for update, and MVE because the
             * record is moved to and from the FD area rather than the program
             * being handed a pointer into VSAM's buffer.
             *
             * IN or OUT comes from how the program opens the file. OUT in
             * SEQ is load mode, which is the only way records get into a KSDS
             * in the first place -- and which is why the keys have to arrive in
             * ascending order. OPEN I-O is OUT as well, since IN is retrieval
             * only, but without RST -- emptying a file the program means to
             * update would be a spectacular way to misread the verb.
             *
             * The RPL's NUP/UPD is the other half of I-O. Under UPD a GET does
             * not merely return the record, it holds it, and the PUT or ERASE
             * that follows acts on what is held rather than on a key. That is
             * exactly COBOL's rule that REWRITE and DELETE follow a READ.
             *
             * RST goes with it. OPEN OUTPUT in COBOL means this program
             * creates the file's contents, and RST is how VSAM says that: the
             * cluster is emptied at OPEN. It requires the cluster to be
             * defined REUSE, which is the right attribute for anything a
             * program loads. The alternative is to DELETE and DEFINE the
             * cluster before every load, which is catalog surgery, and this
             * system has demonstrated what that can cost. */
            /* No EXLST. An exit routine is entered on VSAM's terms, with
             * its own save area and return conventions, which suits a callable
             * routine like VSAMIOS but not code generated inline. Without an
             * EODAD, VSAM simply returns 8 in R15 with feedback 4 at end of
             * data, which is easier to test and impossible to get wrong. */
            /* OUT covers everything that writes. RST is what separates
             * creating a file from adding to one: OPEN OUTPUT means this
             * program supplies the contents, so the cluster is emptied at
             * OPEN; OPEN EXTEND and OPEN I-O mean it is already there. For an
             * ESDS that distinction is the whole of ESDSLOAD versus ESDSADDT,
             * which are otherwise the same program. */
            /* RST needs a REUSE cluster, and a cluster with an alternate index
             * cannot be one: a load then relies on the cluster being empty. */
            const char *macrf = f->opened_output ? (f->nalt ? "OUT" : "OUT,RST")
                              : (f->opened_io || f->opened_extend) ? "OUT"
                              : "IN";
            const char *optcd = f->opened_io ? "UPD" : "NUP";
            /* KEY finds a record by what is in it, ADR by where it is. An
             * entry-sequenced dataset has no key, so it can only be the
             * second. */
            const char *keyadr = f->org == 0 ? "ADR" : "KEY";
            /* SEQ walks the file in key order; DIR goes straight to one record
             * by key. That is the whole of ACCESS IS SEQUENTIAL versus RANDOM,
             * and it is why a random READ has an INVALID KEY rather than an AT
             * END: there is no end to reach when you asked for one record. */
            /* DYNAMIC is both, and the ACB has to say so. The RPL can only
             * be one at a time, so it is set per request -- see the READ. */
            const char *seqdir  = f->access == 1 ? "DIR" : "SEQ";
            const char *macrfsd = f->access == 2 || (f->access == 1 && (f->opened_output || f->opened_io)) ? "SEQ,DIR" : seqdir;
            snprintf(b, sizeof b, "DDNAME=%s,MACRF=(%s,%s,%s)",
                     f->ddname, keyadr, macrfsd, macrf);
            asm_line(f->label, "ACB", b, "VSAM access method control block");

            /* A direct request has to say which record it means. ARG is the
             * address of the search key and KEYLEN its length; the key lives
             * inside the record area, exactly where RECORD KEY says it does,
             * which is also where VSAMIOS points ARG. */
            char keyarg[80] = "";
            char rrncell[10] = "";
            if (f->org == 2) {
                /* An RRDS always needs an argument, even for a sequential
                 * write that does not use one: VSAM reads the field to report
                 * back which slot it assigned, and an RPL with none abends
                 * S0C4 on the first PUT. VSAMIOS sets ARG for every non-ESDS
                 * request for the same reason.
                 *
                 * COBOL only requires a RELATIVE KEY when the program reads by
                 * number, so when there is none the compiler supplies a
                 * fullword of its own to be written into. No KEYLEN either --
                 * a record number is always four bytes and VSAM knows it. */
                if (f->key_sym >= 0 && !f->rrn_via_cell)
                    snprintf(keyarg, sizeof keyarg, "ARG=%s,",
                             syms[f->key_sym]->label);
                else {
                    snprintf(rrncell, sizeof rrncell, "%sK", f->label);
                    snprintf(keyarg, sizeof keyarg, "ARG=%s,", rrncell);
                }
            } else if ((f->access != 0 || f->has_start) && f->key_sym >= 0) {
                const Sym *k = syms[f->key_sym];
                snprintf(keyarg, sizeof keyarg, "ARG=%s,KEYLEN=%d,",
                         k->label, k->bytes);
            }
            for (int pass = 0; pass < 2; pass++) {
                /* pass 1 is the insert RPL, and only an I-O file that also
                 * inserts needs one. */
                if (pass == 1 && !(f->opened_io && f->has_write)) continue;
                char rlab[10];
                snprintf(rlab, sizeof rlab, "%s%c", f->label, pass ? 'N' : 'R');
                snprintf(b, sizeof b, "%sA", rlab);
                asm_line(b, "DC", "F'0'", "has carried a request");
                snprintf(first, sizeof first, "%-8s RPL   ACB=%s,AREA=%s,",
                         rlab, f->label, syms[f->rec_sym]->label);
                char second[100];
                /* KEQ is an OPTCD sub-option, not an RPL keyword of its own:
                 * find the record whose key equals the argument, rather than
                 * the first one greater than or equal to it. */
                /* The insert RPL of a DYNAMIC file is DIR: a sequential PUT
                 * keeps its string positioned and its interval held, and the
                 * retrieval string's next keyed GET then meets the hold
                 * (feedback 20). A RANDOM file's is DIR already. */
                snprintf(second, sizeof second,
                         "AREALEN=%d,RECLEN=%d,%sOPTCD=(%s,%s,%s%s,MVE)",
                         f->reclen, f->reclen, keyarg, keyadr,
                         (pass && f->access == 2) ? "DIR" : seqdir,
                         f->access != 0 ? "KEQ," : "",
                         pass ? "NUP" : optcd);
                asm_cont(first, second);
            }
            if (rrncell[0])
                asm_line(rrncell, "DS", "F", "relative record number");
            if (f->access != 0 && f->opened_io) {
                snprintf(b, sizeof b, "%sS", f->label);
                char ln[24]; snprintf(ln, sizeof ln, "CL%d", f->reclen);
                asm_line(b, "DS", ln, "the record area, across a REWRITE's GET");
            }
            if (f->nalt) {
                /* Each alternate key: an ACB on its path, and a retrieval RPL
                 * whose search argument is that key inside the record. The
                 * paths are for input and open only with OPEN INPUT: on this
                 * VSAM nothing else in the sphere can be open while the base
                 * is open for output, and shared resources (LSR) are refused
                 * for a base with an upgrade set (error 212). Updates go
                 * through the base alone, VSAM upgrading the indexes. */
                for (int k = 0; k < f->nalt; k++) {
                    const Sym *a = syms[f->alt_sym[k]];
                    snprintf(b, sizeof b, "DDNAME=%s,MACRF=(KEY,SEQ,DIR,IN)", f->alt_dd[k]);
                    char lab[10]; snprintf(lab, sizeof lab, "%sP%d", f->label, k + 1);
                    asm_line(lab, "ACB", b, a->name);
                    snprintf(b, sizeof b, "%sQ%dA", f->label, k + 1);
                    asm_line(b, "DC", "F'0'", "has carried a request");
                    snprintf(first, sizeof first, "%sQ%d   RPL   ACB=%s,AREA=%s,", f->label, k + 1, lab, syms[f->rec_sym]->label);
                    char second[100];
                    snprintf(second, sizeof second,
                             "AREALEN=%d,RECLEN=%d,ARG=%s,KEYLEN=%d,OPTCD=(KEY,%s,%sNUP,MVE)",
                             f->reclen, f->reclen, a->label, a->bytes, seqdir,
                             f->access != 0 ? "KEQ," : "");
                    asm_cont(first, second);
                }
                snprintf(b, sizeof b, "A(%sR)", f->label);
                snprintf(first, sizeof first, "%sX", f->label);
                asm_line(first, "DC", b, "the key of reference's RPL");
                snprintf(first, sizeof first, "%sV", f->label);
                asm_line(first, "DC", "X'00'", "the paths are open");
            }
            if (may_be_empty(f)) {
                snprintf(first, sizeof first, "%sE", f->label);
                asm_line(first, "DC", "X'00'", "opened INPUT with no records");
            }
            if (any_order_load(f)) {
                snprintf(first, sizeof first, "%sG", f->label);
                asm_line(first, "DC", "X'00'", "how far a load is");
            }
            continue;
        }
        if (f->isam && f->opened_output) {
            /* QISAM load mode. Reading an ISAM file takes every attribute from
             * the label, but creating one means there is no label yet, so the
             * DCB has to carry the geometry: LRECL and BLKSIZE from the FD,
             * and KEYLEN and RKP worked out from where the RECORD KEY sits
             * inside the 01 record.
             *
             * OPTCD=L is the delete option: it reserves the first byte of each
             * record as a delete flag, which is why the corpus records all
             * begin with one and why the key starts at RKP=1. */
            if (f->key_sym < 0) die("an ISAM file opened OUTPUT needs a RECORD KEY");
            int keylen = syms[f->key_sym]->bytes;
            int rkp    = syms[f->key_sym]->offset - syms[f->rec_sym]->offset;
            if (rkp < 1)
                die("RECORD KEY must follow the delete flag; put a PIC X first");
            int blksize = f->blk_chars > 0 ? f->blk_chars
                        : f->reclen * (f->blk_records > 0 ? f->blk_records : 1);
            snprintf(first, sizeof first,
                     "%-8s DCB   DDNAME=%s,DSORG=IS,MACRF=(PM),RECFM=%s,",
                     f->label, f->ddname,
                     (f->blk_records > 1 || (f->blk_chars > 0 && f->blk_chars > f->reclen))
                         ? "FB" : "F");
            char second[96];
            if (f->cylofl)
                snprintf(second, sizeof second,
                         "LRECL=%d,BLKSIZE=%d,KEYLEN=%d,RKP=%d,OPTCD=LY,CYLOFL=%d,SYNAD=ISYNAD",
                         f->reclen, blksize, keylen, rkp, f->cylofl);
            else
                snprintf(second, sizeof second,
                         "LRECL=%d,BLKSIZE=%d,KEYLEN=%d,RKP=%d,OPTCD=L,SYNAD=ISYNAD",
                         f->reclen, blksize, keylen, rkp);
            asm_cont(first, second);
            continue;
        }
        if (f->isam) {
            /* Reading: RECFM, LRECL, BLKSIZE, KEYLEN and RKP all come from the
             * dataset label at OPEN, so the DCB only has to say which access
             * method. Random retrieval is BISAM; sequential is QISAM (GET),
             * which is why the MACRF differs. */
            /* State the record format when the FD states it. OPEN merges JCL
             * DCB= only into fields the program left zero, so a DCB that says
             * nothing lets the JCL win -- and BATCH codes RECFM=F on a DESCIDX
             * that GL039 blocked 257 to a block, which is S03B at OPEN. Where
             * the FD gives no BLOCK CONTAINS, stay silent and let the label
             * speak, which is what the sequential ISAM tests rely on. */
            char rf[16] = "";
            if (f->blk_records > 1 || (f->blk_chars > 0 && f->blk_chars > f->reclen))
                snprintf(rf, sizeof rf, ",RECFM=FB");
            else if (f->blk_records == 1 || f->blk_chars > 0)
                snprintf(rf, sizeof rf, ",RECFM=F");
            snprintf(b, sizeof b, "DDNAME=%s,DSORG=IS,MACRF=(%s)%s%s",
                     f->ddname, f->isam == 2 ? "R" : "GM", rf,
                     f->isam == 2 ? ",SYNAD=ISYNAD" : "");
            asm_line(f->label, "DCB", b, "");
            continue;
        }
        if (f->update) {
            /* Update mode. GL/PL is GET locate and PUTX: the access method
             * hands back a pointer into its own buffer and puts the block back
             * where it came from. The geometry comes from the label, as for
             * any file that already exists. */
            snprintf(b, sizeof b, "DDNAME=%s,DSORG=PS,MACRF=(GL,PL)", f->ddname);
            asm_line(f->label, "DCB", b, "");
            continue;
        }
        if (!f->opened_output) {
            /* Reading: RECFM, LRECL and BLKSIZE all come from the label, so
             * saying nothing is not laziness, it is the only correct thing.
             * Asserting BLKSIZE=LRECL here declared every input file
             * unblocked, and reading a real blocked dataset -- SVD001.COMPANY
             * is FB 50/23450 -- then abends S001-4 the moment OPEN compares
             * them. A DD * gets its attributes from the reader the same way. */
            snprintf(b, sizeof b, "DDNAME=%s,DSORG=PS,MACRF=(GM)", f->ddname);
            asm_line(f->label, "DCB", b, "");
            continue;
        }
        /* Writing: there is no label yet, so the geometry has to be stated.
         * BLOCK CONTAINS gives the blocking factor when the program declares
         * one; without it the records go out unblocked. */
        {
            /* A print file's records carry an ASA control byte the program
             * never sees, so the physical record is one longer than the 01. */
            /* Variable-length: RECFM=V, LRECL counting the RDW, a block that
             * holds BLOCK CONTAINS records of the longest kind plus its BDW
             * -- or V unblocked, LRECL plus the BDW. BLOCK CONTAINS 0 leaves
             * BLKSIZE to the DD or the label. */
            /* A print file carries machine carriage control in its record's
             * first byte, as IKFCBL00's do: RECFM=FM, unblocked unless BLOCK
             * CONTAINS says otherwise, LRECL the record itself (measured). */
            int blocked = f->blk_records > 1 || f->blk_chars > 0 || f->blk_zero;
            /* A report file's record already counts its ASA byte (and CODE):
             * 133 bytes for 132 columns, RECFM=FA, as IKFCBL00's (measured). */
            const char *recfm = f->report >= 0 ? (blocked ? "FBA" : "FA")
                              : f->print ? (f->varrec ? (blocked ? "VBM" : "VM") : (blocked ? "FBM" : "FM"))
                              : f->varrec ? (blocked ? "VB" : "V")
                              : "FB";
            int lrecl = f->reclen + (f->varrec ? 4 : 0);
            int blk = f->blk_chars > 0 ? f->blk_chars
                    : f->varrec ? (f->blk_records > 1 ? lrecl * f->blk_records + 4 : lrecl + 4)
                    : lrecl * (f->blk_records > 0 ? f->blk_records : 1);
            if (!f->varrec && f->blk_chars > 0 && f->blk_chars % lrecl)
                die("BLOCK CONTAINS n CHARACTERS must be a whole number of "
                    "records for a fixed-length file");
            if (f->varrec && f->blk_chars > 0 && f->blk_chars < lrecl + 4) {
                char m[240];
                snprintf(m, sizeof m, "%s: BLOCK CONTAINS %d CHARACTERS cannot hold its longest record, "
                         "which takes %d with the lengths in front of it and the block; spanned "
                         "records are not implemented", f->name, f->blk_chars, lrecl + 4);
                die(m);
            }
            /* A file the program both writes and reads needs both macros: a
             * DCB carrying only PM abends S013 at OPEN INPUT. The geometry is
             * still stated, because the file is created before it is read. */
            const char *macrf = f->opened_input ? "GM,PM" : "PM";
            snprintf(first, sizeof first,
                     "%-8s DCB   DDNAME=%s,DSORG=PS,MACRF=(%s),RECFM=%s,",
                     f->label, f->ddname, macrf, recfm);
            char second[80];
            if (f->blk_zero) snprintf(second, sizeof second, "LRECL=%d%s%d", lrecl, f->reserve ? ",BUFNO=" : "", f->reserve);
            else if (f->reserve) snprintf(second, sizeof second, "LRECL=%d,BLKSIZE=%d,BUFNO=%d", lrecl, blk, f->reserve);
            else snprintf(second, sizeof second, "LRECL=%d,BLKSIZE=%d", lrecl, blk);
            if (f->blk_zero && !f->reserve) second[strlen(second) - 1] = 0;   /* drop the trailing 0 */
            asm_cont(first, second);
        }
    }
    for (int i = 0; i < nfile; i++) {
        if (!files[i].update) continue;
        char ul[12]; snprintf(ul, sizeof ul, "U%03d", i);
        asm_line(ul, "DS", "F", "the record the last GET located");
    }
    for (int i = 0; i < nfile; i++) {
        if (!files[i].print) continue;
        char pb[16]; snprintf(pb, sizeof pb, "%s", files[i].pbuf);
        char lab[20];
        snprintf(lab, sizeof lab, "%sP", pb);
        snprintf(b, sizeof b, "A(%s)", files[i].label);
        asm_line(lab, "DC", b, "COBADV parameter list");
        snprintf(b, sizeof b, "A(%s)", syms[files[i].varrec ? files[i].rdw_sym : files[i].rec_sym]->label);
        asm_line("", "DC", b, files[i].varrec ? "what PUT writes: the RDW" : "what PUT writes");
        snprintf(b, sizeof b, "A(%s)", syms[files[i].rec_sym]->label);
        asm_line("", "DC", b, "the record: its first byte is the code");
        snprintf(b, sizeof b, "A(%sQ)", pb);         asm_line("", "DC", b, "");
        if (files[i].linage) {
            snprintf(b, sizeof b, "A(%sG)", pb);     asm_line("", "DC", b, "LINAGE cells");
            snprintf(b, sizeof b, "X'80',AL3(%s)", syms[files[i].lc_sym]->label);
            asm_line("", "DC", b, "LINAGE-COUNTER");
        } else {
            asm_line("", "DC", "A(0)", "no LINAGE");
            asm_line("", "DC", "X'80',AL3(0)", "");
        }
        snprintf(lab, sizeof lab, "%sL", pb);
        snprintf(b, sizeof b, "H'%d'", files[i].reclen);
        asm_line(lab, "DC", b, "the record length");
        snprintf(lab, sizeof lab, "%sQ", pb);
        asm_line(lab, "DS", "H", "this line's request");
        if (files[i].linage) {
            snprintf(lab, sizeof lab, "%sG", pb);
            snprintf(b, sizeof b, "H'%d',H'%d',H'%d',H'%d'", files[i].linage,
                     files[i].footing, files[i].top, files[i].bottom);
            asm_line(lab, "DC", b, "LINAGE, FOOTING, TOP, BOTTOM");
            asm_line("", "DC", b, "the next page's");
            asm_line("", "DC", "H'0'", "the first page's top margin, when due");
        }
    }
    for (int i = 0; i < nfile; i++) {
        if (!files[i].optional) continue;
        snprintf(b, sizeof b, "CL8'%s'", files[i].ddname);
        char lab[20]; snprintf(lab, sizeof lab, "%sN", files[i].label);
        asm_line(lab, "DC", b, "the ddname, for DEVTYPE");
        snprintf(lab, sizeof lab, "%sA", files[i].label);
        asm_line(lab, "DC", "X'00'", "1 when the OPTIONAL file is absent");
    }
    if (use_devtype) asm_line("DVAREA", "DS", "6F", "DEVTYPE's answer");
    /* A TRT table: X'FF' everywhere, then zeros punched into the ranges the
     * test accepts. ORG is the compact way to say that, and it is how the
     * S/370 assembler manuals write it. */
    if (class_used[CLS_DIGIT]) {
        asm_comment(" IS NUMERIC: the digits");
        asm_line("CLSNUM", "DC", "256X'FF'", "");
        asm_line("", "ORG", "CLSNUM+X'F0'", "");
        asm_line("", "DC", "10X'00'", "0-9");
        asm_line("", "ORG", "CLSNUM+256", "");
    }
    if (class_used[CLS_ALPHA]) {
        asm_comment(" IS ALPHABETIC: A-Z and the space");
        asm_line("CLSALF", "DC", "256X'FF'", "");
        asm_line("", "ORG", "CLSALF+X'40'", "");
        asm_line("", "DC", "X'00'", "space");
        asm_line("", "ORG", "CLSALF+X'C1'", "");
        asm_line("", "DC", "9X'00'", "A-I");
        asm_line("", "ORG", "CLSALF+X'D1'", "");
        asm_line("", "DC", "9X'00'", "J-R");
        asm_line("", "ORG", "CLSALF+X'E2'", "");
        asm_line("", "DC", "8X'00'", "S-Z");
        asm_line("", "ORG", "CLSALF+256", "");
    }
    if (class_used[CLS_SIGN]) {
        asm_comment(" the overpunched digit: a C, D or F zone is all valid");
        asm_line("CLSSGN", "DC", "256X'FF'", "");
        asm_line("", "ORG", "CLSSGN+X'C0'", "");
        asm_line("", "DC", "10X'00'", "positive");
        asm_line("", "ORG", "CLSSGN+X'D0'", "");
        asm_line("", "DC", "10X'00'", "negative");
        asm_line("", "ORG", "CLSSGN+X'F0'", "");
        asm_line("", "DC", "10X'00'", "unsigned");
        asm_line("", "ORG", "CLSSGN+256", "");
    }

    for (int i = 0; i < nconst; i++) {
        char e[16];
        int l = consts[i].len < 1 ? 1 : consts[i].len;
        snprintf(e, sizeof e, "*-%d", 16 - l);
        asm_line(consts[i].label, "EQU", e, i ? "" : "numeric constants, as long as used");
        snprintf(b, sizeof b, "PL%d'%s'", l, consts[i].digits);
        asm_line("", "DC", b, "");
    }
    for (int i = 0; i < nmconst; i++) {
        /* Twenty bytes to a card: a pattern may have sixty-four. */
        for (int from = 0; from < mconsts[i].len; from += 20) {
            char hex[48]; int j = 0, n = mconsts[i].len - from < 20 ? mconsts[i].len - from : 20;
            for (int k = 0; k < n; k++)
                j += snprintf(hex + j, sizeof hex - j, "%02X", mconsts[i].b[from + k]);
            snprintf(b, sizeof b, "XL%d'%s'", n, hex);
            asm_line(from ? "" : mconsts[i].label, "DC", b, i || from ? "" : "ED patterns");
        }
    }
    for (int i = 0; i < nhconst; i++) {
        snprintf(b, sizeof b, "H'%d'", hconsts[i].v);
        asm_line(hconsts[i].label, "DC", b, i ? "" : "element sizes");
    }
    for (int i = 0; i < nfconst; i++) {
        snprintf(b, sizeof b, "F'%ld'", fconsts[i].v);
        asm_line(fconsts[i].label, "DC", b, i ? "" : "binary literals");
    }
    for (int i = 0; i < nsconst; i++) {
        /* A literal padded out to a wide item makes a constant too long for
         * one statement -- MOVE 'HI' TO an X(80) is enough. Adjacent DCs lay
         * down the same bytes. */
        emit_split_dc(sconsts[i].label, sconsts[i].text, sconsts[i].len,
                      i ? "" : "nonnumeric constants");
    }
    for (int i = 0; i < nlit_alias; i++)
        asm_line(lit_alias[i].label, "EQU", lit_alias[i].str, "its block had no room");
    /* One base locator per 4096-byte chunk of COBWS. */
    {
        int nchunk = (wslen + CHUNK - 1) / CHUNK;
        if (nchunk < 1) nchunk = 1;
        asm_comment(" base locator cells, one per 4096 bytes of COBWS");
        for (int i = 0; i < nchunk; i++) {
            char lab[16];
            snprintf(lab, sizeof lab, "BL%04d", i);
            snprintf(b, sizeof b, "A(WSC%04d)", i);
            asm_line(lab, "DC", b, "");
        }
    }
    {
        int any = 0;
        for (int i = 0; i < nstmt; i++) {
            if (stmts[i]->op != ST_CALL || stmts[i]->local_cells) continue;
            char lab[16];
            if (!any) { asm_comment(" CALL parameter lists and entry points"); any = 1; }
            snprintf(lab, sizeof lab, "PL%03d", i);
            snprintf(b, sizeof b, "%dF", stmts[i]->ndop ? stmts[i]->ndop : 1);
            asm_line(lab, "DS", b, "");
            if (stmts[i]->src >= 0) continue;         /* by name: no V-constant */
            snprintf(lab, sizeof lab, "VC%03d", i);
            snprintf(b, sizeof b, "V(%s)", stmts[i]->para);
            asm_line(lab, "DC", b, "");
        }
    }
    if (nlinkarea) {
        asm_comment(" one cell per LINKAGE 01, filled in from the parameter list");
        for (int i = 0; i < nlinkarea; i++) {
            char lab[16];
            snprintf(lab, sizeof lab, "PBL%04d", i);
            asm_line(lab, "DC", "A(0)", syms[link_root[i]]->name);
        }
    }
    /* Must sit in the program CSECT: it is addressed off the code base. */
    if (has_display) asm_line("DSPBUF", "DS", "CL121", "DISPLAY line");
    {
        int anyvsam = 0;
        for (int i = 0; i < nfile; i++) if (files[i].vsam) anyvsam = 1;
        if (anyvsam) asm_line("VSFB", "DS", "F", "VSAM SHOWCB feedback word");
        if (anyvsam) asm_line("VSFOUR", "DC", "H'4'", "an OPEN warning");

    }
    asm_line("SAVEAREA", "DS", "18F", "");
    if (gen_lines && nlinetab) {
        /* A program check reports an address; a programmer wants a line. The
         * exit turns one into the other and then lets the abend happen for
         * real, so the completion code and the dump are exactly what they
         * would have been.
         *
         * R15 addresses the exit on entry, which is what makes this possible
         * without a base register of its own -- there is nowhere to save one
         * until you have one. */
        asm_comment(" program-check exit: report the source line, then let it abend");
        asm_line("COBSPIE", "DS", "0H", "");
        asm_line("", "USING", "COBSPIE,15", "");
        asm_line("", "STM", "14,12,SPIEREGS", "R15 is our base on entry");
        asm_line("", "LR", "9,15", "keep a base across the WTO");
        asm_line("", "DROP", "15", "");
        asm_line("", "USING", "COBSPIE,9", "");
        asm_line("", "LR", "10,1", "the PIE");
        asm_comment("  the interruption code, as the digit people know it");
        asm_line("", "SR", "7,7", "");
        asm_line("", "IC", "7,7(,10)", "low byte of the interruption code");
        asm_line("", "N", "7,SPIE15", "");
        asm_line("", "LA", "7,SPIEHEX(7)", "");
        asm_line("", "MVC", "SPIECODE(1),0(7)", "");
        asm_comment("  the interrupt address, as an offset into this module");
        asm_line("", "L", "2,8(,10)", "second word of the old PSW");
        asm_line("", "N", "2,SPIEADR", "leaves the instruction address");
        asm_line("", "S", "2,SPIEBEG", "relative to the entry point");
        asm_comment("  the last table entry at or before it names the statement");
        asm_line("", "L", "3,SPIETAB", "");
        asm_line("", "LH", "4,SPIENUM", "");
        asm_line("", "SR", "5,5", "no line yet");
        asm_line("SPIELOOP", "LTR", "4,4", "");
        asm_line("", "BZ", "SPIEFND", "");
        asm_line("", "L", "6,0(,3)", "this statement's offset");
        asm_line("", "CR", "6,2", "");
        /* The PSW is past the instruction that failed: at the next
         * statement, when it was the last one of its own. */
        asm_line("", "BNL", "SPIEFND", "not before it: the previous one");
        asm_line("", linetab_wide ? "L" : "LH", "5,4(,3)", "");
        asm_line("", "LA", "3,8(,3)", "");
        asm_line("", "BCTR", "4,0", "");
        asm_line("", "B", "SPIELOOP", "");
        asm_line("SPIEFND", "CVD", "5,SPIEDW", "");
        asm_line("", "UNPK", "SPIELINE(5),SPIEDW+5(3)", "");
        asm_line("", "OI", "SPIELINE+4,X'F0'", "");
        /* And the offset itself, in hex: a fault in the runtime maps to the
         * last statement, which says nothing, and the offset is what the
         * assembler listing is indexed by. */
        asm_line("", "ST", "2,SPIEDW", "the offset, relative to COBBEG");
        asm_line("", "UNPK", "SPIEOFF(7),SPIEDW+1(4)", "low three bytes to zoned");
        asm_line("", "TR", "SPIEOFF(6),SPIEHEXT", "zoned to hex digits");
        asm_line("", "WTO", "MF=(E,SPIEWTO)", "into the job log, beside the abend");
        asm_comment("  cancel the exit and back up to the failing instruction,");
        asm_comment("  so the abend happens for real -- same code, same dump");
        /* Then end the task, with a code that names the interrupt: 3000
         * plus the program interruption code, so a data exception is U3007.
         *
         * The tidier ending would keep S0C7 itself -- back the resume
         * address up by the instruction length, cancel SPIE, and let the
         * instruction check again for real. That was tried both before and
         * after the cancel and neither worked: the program carried on and
         * returned a meaningless code instead of abending. Under 3.8j the
         * PIE's PSW does not appear to steer the resume. An explicit ABEND
         * is deterministic, and the message above names the real code, which
         * is the part a programmer needs. -s turns all of this off and
         * restores a bare S0C7. */
        asm_line("", "SR", "2,2", "");
        asm_line("", "IC", "2,7(,10)", "the interruption code");
        asm_line("", "A", "2,SPIE3000", "");
        asm_line("", "ABEND", "(2),DUMP", "");
        asm_line("SPIEHEX", "DC", "C'0123456789ABCDEF'", "");
        /* A full translate table: zoned X'F0'-X'FF' to the digit. Indexing
         * SPIEHEX-240 instead gives a negative displacement under the exit's
         * base, which assembles without complaint and reads garbage. */
        asm_line("SPIEHEXT", "DC", "240X'00',C'0123456789ABCDEF'", "");
        asm_line("SPIE15", "DC", "F'15'", "");
        asm_line("SPIE3000", "DC", "F'3000'", "");
        asm_line("SPIEADR", "DC", "X'00FFFFFF'", "");
        asm_line("SPIEBEG", "DC", "A(COBBEG)", "");
        asm_line("SPIETAB", "DC", "A(SPIELTB)", "");
        char nb[24]; snprintf(nb, sizeof nb, "H'%d'", nlinetab);
        asm_line("SPIENUM", "DC", nb, "statements in the table");
        asm_line("SPIEREGS", "DS", "15F", "");
        asm_line("SPIEDONE", "DC", "X'00'", "1 once this module's SPIE is armed");
        asm_line("SPIEDW", "DS", "D", "");
        asm_cont("SPIEWTO  WTO   'COBC370: PROGRAM CHECK 0C0 LINE 00000 OFFSET 000000',",
                 "MF=L");
        asm_line("SPIECODE", "EQU", "SPIEWTO+29,1", "the 0C? digit, patched above");
        asm_line("SPIELINE", "EQU", "SPIEWTO+36,5", "the line number, likewise");
        asm_line("SPIEOFF", "EQU", "SPIEWTO+49,7", "the offset from COBBEG, in hex");
    }

    /* The code blocks' bases and the paragraph addresses cross-block branches
     * go through. Last, because the report renderers above ask for some. */
    long all_locators = (long)nblock * 4;
    for (int k = 0; k < npara; k++)
        if (used_pa[k]) all_locators += 4;
    for (int k = 0; k < MAXSV; k++)
        if (used_sv[k]) all_locators += 4;
    /* Only reload_block emits references to CB cells. When the complete
     * table would exhaust the region, keep just those referenced cells. */
    int sparse_cb = inline_call_cells || local_procedure_cells || npara >= CHUNK / 4
                 || constants_size(est_con + all_locators) > con_limit;
    asm_line("", "DS", "0F", "");
    for (int k = 0; k < nblock; k++) {
        if (sparse_cb && !used_cb[k]) continue;
        char cl[16], a[24];
        snprintf(cl, sizeof cl, "CB%04d", k); snprintf(a, sizeof a, "A(B%04d)", k);
        asm_line(cl, "DC", a, "a code block's base");
    }
    for (int k = 0; k < npara; k++) {
        char cl[16], a[24];
        if (used_pa[k]) {
            snprintf(cl, sizeof cl, "PA%04d", k); snprintf(a, sizeof a, "A(P%04d)", k);
            asm_line(cl, "DC", a, paras[k].name);
        }
    }
    for (int k = 0; k < MAXSV; k++)
        if (used_sv[k]) {
            char cl[16];
            snprintf(cl, sizeof cl, "SV%04d", k);
            asm_line(cl, "DS", "F", "a PERFORM site's saved exit cell");
        }
    /* The literal pool here, inside the region's 8K, rather than at the end
     * of the CSECT -- which is past the line table. */
    in_con = 0;
    /* Everything from COBCON to here is addressed off R11, R10 (and R9):
     * 8K, or 12K. Past that the assembler fails on every later reference
     * with no hint why; say so here instead, with the size (#36). The
     * estimate ignores alignment, hence the allowance. */
    if (constants_size(est_con) > con_limit) {
        char m[200];
        snprintf(m, sizeof m, "the program's constants and work areas come to about %ld bytes; "
                 "%ld is what the base registers reach. Fewer or shorter literals, "
                 "fewer files or reports, or a smaller program", est_con, con_limit);
        die(m);
    }
    asm_line("", "LTORG", "", "");
    if (gen_lines) {
        /* Last of all and out of any base's reach, which it needs no base
         * for: the SPIE exit finds it through SPIETAB. Eight bytes a
         * statement, so it is also the biggest thing here. */
        asm_comment(" statement offsets, ascending, paired with source lines");
        asm_line("SPIELTB", "DS", "0F", "");
        for (int i = 0; i < nlinetab; i++) {
            char t[64];
            snprintf(t, sizeof t, linetab_wide ? "A(T%04d-COBBEG,%d)"
                                               : "A(T%04d-COBBEG),AL2(%d,0)", i, linetab[i]);
            asm_line("", "DC", t, "");
        }
    }

    /* ---- COBWS: WORKING-STORAGE and the file records ----
     * A separate CSECT so its size never competes with code addressability.
     * Chunk origins are EQUs, so no padding is needed and a field may straddle
     * a boundary: only its first byte must be within 4095 of its base. */
    {
        int nchunk = (wslen + CHUNK - 1) / CHUNK;
        if (nchunk < 1) nchunk = 1;
        /* Private code, not a named CSECT. Every program's WORKING-STORAGE
         * was once called COBWS, and the linkage editor keeps only the first
         * of two CSECTs with one name: a caller and a separately compiled
         * subprogram, linked together, shared the caller's storage, and each
         * wrote over the other's items. Unnamed sections are never merged. */
        asm_line("", "CSECT", "", "WORKING-STORAGE: private code, one per program");
        asm_line("COBWS", "DS", "0D", "");
        /* An empty private section cannot be the target of an address
         * constant (IEW0622), as a named one could; give it a doubleword. */
        if (wslen == 0) asm_line("", "DS", "D", "no WORKING-STORAGE: something to point at");
        for (int i = 0; i < nchunk; i++) {
            char lab[16];
            snprintf(lab, sizeof lab, "WSC%04d", i);
            if (i == 0) snprintf(b, sizeof b, "COBWS");
            else snprintf(b, sizeof b, "COBWS+%d", i * CHUNK);
            asm_line(lab, "EQU", b, i ? "" : "chunk origins");
        }
        asm_comment(" WORKING-STORAGE");
        /* Emit one element's worth of definition per item and let the gap
         * filler reserve the rest of a table. A group's DS 0CLn occupies no
         * storage at all -- it is only a label -- so without this a table
         * reserves a single element and everything after it lands on top of
         * elements two onward. */
        int at = 0;
        for (int i = 0; i < nsym; i++) {
            Sym *sy = syms[i];
            char cmt[96];
            if (sy->is_88 || sy->is_switch) continue;
            if (sy->linkage) continue;      /* described by a DSECT, not stored */
            if (sy->alias) {
                /* Shares storage with what it redefines, so it defines no bytes
                 * -- just a name for the same address. COBWS is the CSECT
                 * origin, and the assembler works out the displacement from
                 * whichever chunk base is in use. */
                snprintf(b, sizeof b, "COBWS+%d", sy->offset);
                snprintf(cmt, sizeof cmt, "%s REDEFINES", sy->name);
                asm_line(sy->label, "EQU", b, cmt);
                continue;
            }
            if (sy->in_gvalue && !sy->is_group) {
                /* Laid down by the group's VALUE above it: a name only. */
                snprintf(b, sizeof b, "COBWS+%d", sy->offset);
                snprintf(cmt, sizeof cmt, "%s, in its group's VALUE", sy->name);
                asm_line(sy->label, "EQU", b, cmt);
                continue;
            }
            if (sy->offset > at) {
                ds_len(b, sizeof b, 'X', sy->offset - at);
                asm_line("", "DS", b, "reserve the rest of a table");
                at = sy->offset;
            }
            if (sy->is_group && sy->has_value) {
                /* VALUE on a group: its characters over the whole group,
                 * whatever the items under it are (II-29). */
                int w = sy->bytes;
                snprintf(cmt, sizeof cmt, "%s (%02d group) VALUE", sy->name, sy->level);
                if (sy->has_value >= 4 && sy->has_value <= 6) {
                    const char *by = sy->has_value == 4 ? "00" : sy->has_value == 5 ? "FF" : "7D";
                    snprintf(b, sizeof b, "%dX'%s'", w, by);
                    asm_line(sy->label, "DC", b, cmt);
                } else if (sy->has_value == 2) {
                    snprintf(b, sizeof b, "%dC' '", w);
                    asm_line(sy->label, "DC", b, cmt);
                } else {
                    int ul = (int)strlen(sy->value);
                    int n = sy->has_value == 7 ? w : (ul < w ? ul : w);
                    if (sy->has_value == 3 && ul > w)
                        caution_at(sy->dline, "the VALUE literal is longer than the group; "
                                   "it is cut to the group's length");
                    char *v = malloc((size_t)n + 1);
                    if (!v) die("internal: out of memory");
                    for (int k = 0; k < n; k++) v[k] = sy->value[sy->has_value == 7 ? k % ul : k];
                    v[n] = 0;
                    emit_split_dc(sy->label, v, n, cmt);
                    free(v);
                    if (w > n) {
                        snprintf(b, sizeof b, "%dC' '", w - n);
                        asm_line("", "DC", b, "the rest of the group, spaces");
                    }
                }
                at = sy->offset + w;
                continue;
            }
            if (sy->is_group) {
                if (sy->elem == 0) snprintf(b, sizeof b, "0C");   /* a hidden report group: a name, no storage */
                else if (sy->elem <= 256) snprintf(b, sizeof b, "0CL%d", sy->elem);
                else                 snprintf(b, sizeof b, "0C");
                if (sy->occurs) snprintf(cmt, sizeof cmt, "%s (%02d group, OCCURS %d)",
                                         sy->name, sy->level, sy->occurs);
                else            snprintf(cmt, sizeof cmt, "%s (%02d group)", sy->name, sy->level);
                asm_line(sy->label, "DS", b, cmt);
                continue;                      /* a label only: no storage */
            }
            char dup[12] = "";
            if (sy->occurs > 1) snprintf(dup, sizeof dup, "%d", sy->occurs);
            if (IS_FLOAT(sy)) {
                /* The assembler converts the decimal; the length modifier
                 * keeps it from aligning, as with H and F. */
                snprintf(b, sizeof b, "%s%s'%s'", dup, sy->usage == U_COMP2 ? "DL8" : "EL4",
                         sy->has_value == 1 ? sy->value : "0");
                snprintf(cmt, sizeof cmt, "%s %s", sy->name, sy->usage == U_COMP2 ? "COMP-2, long hex float" : "COMP-1, short hex float");
                asm_line(sy->label, "DC", b, cmt);
                at = sy->offset + sy->bytes;
                continue;
            }
            if (sy->is_alpha && sy->has_value == 7) {
                /* VALUE ALL literal: the unit repeated to the item's width and
                 * laid down as a run of DCs, which is what a long plain
                 * literal becomes too. */
                char allrep[257];
                int ul = (int)strlen(sy->value), w = sy->elem;
                if (w > 256 || sy->occurs)
                    die("VALUE ALL on an item wider than 256 bytes, or on a table, is not implemented");
                for (int k = 0; k < w; k++) allrep[k] = sy->value[k % ul];
                allrep[w] = 0;
                snprintf(cmt, sizeof cmt, "%s PIC X(%d) VALUE ALL", sy->name, w);
                emit_split_dc(sy->label, allrep, w, cmt);
                at = sy->offset + sy->bytes;
                continue;
            }
            if (sy->is_alpha) {
                if (sy->has_value == 3 && sy->elem > 256)
                    die("a VALUE literal on an item longer than 256 bytes is "
                        "not implemented yet");
                if (sy->has_value == 3 && !dup[0]
                    && escaped_len(sy->value) + 8 > 71 - 15) {
                    /* Too long for one statement. Adjacent DCs lay the same
                     * bytes down, so the field is unchanged; only the source
                     * is split. The label goes on the first. */
                    snprintf(cmt, sizeof cmt, "%s PIC X(%d)", sy->name, sy->elem);
                    emit_split_dc(sy->label, sy->value, sy->elem, cmt);
                    at = sy->offset + sy->bytes;
                    continue;
                } else if (sy->has_value == 3) {
                    char op[MAXTOK * 2 + 24]; int j = 0;
                    j += snprintf(op + j, sizeof op - j, "%sCL%d'", dup, sy->elem);
                    for (const char *q = sy->value; *q; q++) {
                        if (*q == '\'' || *q == '&') op[j++] = *q;
                        op[j++] = *q;
                    }
                    op[j++] = '\''; op[j] = 0;
                    snprintf(b, sizeof b, "%s", op);
                } else if (sy->has_value >= 4) {
                    /* A repeated byte: X'00', X'FF', or the EBCDIC quote X'7D'.
                     * A duplication factor keeps this independent of length,
                     * so tables and long items need no special case. */
                    const char *by = sy->has_value == 4 ? "00"
                                   : sy->has_value == 5 ? "FF" : "7D";
                    snprintf(b, sizeof b, "%dX'%s'",
                             sy->elem * (sy->occurs ? sy->occurs : 1), by);
                } else if (sy->elem <= 256) {
                    snprintf(b, sizeof b, "%sCL%d' '", dup, sy->elem);
                } else {
                    snprintf(b, sizeof b, "%dC' '", sy->elem * (sy->occurs ? sy->occurs : 1));
                }
                snprintf(cmt, sizeof cmt, "%s PIC X(%d)%s", sy->name, sy->elem,
                         sy->occurs ? " table" : "");
                asm_line(sy->label, "DC", b, cmt);
                at = sy->offset + sy->bytes;
                continue;
            }
            if (sy->edited && sy->has_value == 3) {
                char v[MAXTOK];
                snprintf(v, sizeof v, "%.*s", sy->elem, sy->value);
                snprintf(cmt, sizeof cmt, "%s edited, %d chars, VALUE", sy->name, sy->elem);
                emit_split_dc(sy->label, v, sy->elem, cmt);
                at = sy->offset + sy->bytes;
                continue;
            }
            if (sy->edited) {           /* an edited field holds characters */
                snprintf(b, sizeof b, "%sCL%d' '", dup, sy->elem);
                snprintf(cmt, sizeof cmt, "%s edited, %d chars", sy->name, sy->elem);
                asm_line(sy->label, "DC", b, cmt);
                at = sy->offset + sy->bytes;
                continue;
            }
            const char *v = (sy->has_value == 1) ? sy->value : "0";
            char digs[80], hex[96];
            switch (sy->usage) {
            case U_DISPLAY:
                /* A Z constant signs the last byte's zone C for a positive
                 * value. An UNSIGNED item must carry F there, or DISPLAY shows
                 * the final digit as a letter -- 12345 prints as 1234E -- and
                 * any byte-wise comparison against it fails. */
                if (dup[0] && sy->is_signed && (sy->elem > 16 || sy->sgn_sep || sy->sgn_lead)) {
                    /* A table of these: a duplication factor repeats only the
                     * first constant of a list, so the item is one hex
                     * constant. As two it reserved 13 bytes of 45 for
                     * S9(5) SIGN LEADING OCCURS 9 and moved all that follows. */
                    const char *p2 = v; int neg = 0, j = 0;
                    if (*p2 == '+' || *p2 == '-') { neg = (*p2 == '-'); p2++; }
                    zero_pad(p2, sy->digits, digs, sizeof digs);
                    if (sy->sgn_sep && sy->sgn_lead) j += snprintf(hex + j, sizeof hex - j, "%s", neg ? "60" : "4E");
                    for (int k = 0; k < sy->digits; k++) {
                        int over = !sy->sgn_sep && k == (sy->sgn_lead ? 0 : sy->digits - 1);
                        j += snprintf(hex + j, sizeof hex - j, "%c%c", !over ? 'F' : neg ? 'D' : 'C', digs[k]);
                    }
                    if (sy->sgn_sep && !sy->sgn_lead) snprintf(hex + j, sizeof hex - j, "%s", neg ? "60" : "4E");
                    snprintf(b, sizeof b, "%sXL%d'%s'", dup, sy->elem, hex);
                }
                else if (sy->is_signed && sy->elem > 16) {
                    /* A Z constant is capped at 16 bytes like everything else
                     * that touches zoned data, so a wide one is written as the
                     * digits followed by the last one carrying its own sign
                     * zone -- which is all a Z constant would have produced. */
                    const char *p2 = v; int neg = 0;
                    if (*p2 == '+' || *p2 == '-') { neg = (*p2 == '-'); p2++; }
                    zero_pad(p2, sy->elem, digs, sizeof digs);
                    snprintf(b, sizeof b, "%sCL%d'%.*s',XL1'%c%c'", dup,
                             sy->elem - 1, sy->elem - 1, digs,
                             neg ? 'D' : 'C', digs[sy->elem - 1]);
                }
                else if (sy->is_signed && (sy->sgn_sep || sy->sgn_lead)) {
                    /* The sign where the SIGN clause puts it: a separate
                     * character before or after the digits, or the zone of
                     * the first digit. A Z constant would have overpunched
                     * the last (#34). */
                    const char *p2 = v; int neg = 0;
                    if (*p2 == '+' || *p2 == '-') { neg = (*p2 == '-'); p2++; }
                    zero_pad(p2, sy->digits, digs, sizeof digs);
                    if (sy->sgn_sep && sy->sgn_lead)
                        snprintf(b, sizeof b, "%sC'%c',CL%d'%s'", dup, neg ? '-' : '+', sy->digits, digs);
                    else if (sy->sgn_sep)
                        snprintf(b, sizeof b, "%sCL%d'%s',C'%c'", dup, sy->digits, digs, neg ? '-' : '+');
                    else
                        snprintf(b, sizeof b, "%sXL1'%c%c',CL%d'%s'", dup, neg ? 'D' : 'C', digs[0],
                                 sy->digits - 1, digs + 1);
                }
                else if (sy->is_signed) snprintf(b, sizeof b, "%sZL%d'%s'", dup, sy->elem, v);
                else {
                    zero_pad(v, sy->elem, digs, sizeof digs);
                    snprintf(b, sizeof b, "%sCL%d'%s'", dup, sy->elem, digs);
                }
                break;
            case U_COMP3:
                /* Same for packed: a P constant signs C, and an unsigned packed
                 * item carries F. Latent until such a field is compared as
                 * bytes -- which is exactly what an ISAM key is. */
                if (sy->is_signed) snprintf(b, sizeof b, "%sPL%d'%s'", dup, sy->elem, v);
                else {
                    zero_pad(v, sy->elem * 2 - 1, digs, sizeof digs);
                    snprintf(hex, sizeof hex, "%sF", digs);
                    snprintf(b, sizeof b, "%sXL%d'%s'", dup, sy->elem, hex);
                }
                break;
            default:
                /* The length modifier is not decoration: a bare DC F or DC H is
                 * ALIGNED by the assembler, which slides in slack bytes this
                 * compiler's no-padding layout knows nothing about. Label-based
                 * addressing hides that -- every internal access stays
                 * self-consistent -- until a GROUP address crosses a boundary
                 * the layout did not predict: CALL 'DYNALOAD' USING MB-FTL-IN
                 * handed FTL an address three slack bytes short of where
                 * FTL-YEAR had really been placed, FTL read a garbage date, and
                 * GL024 selected 0 of 24525 transactions with RC=0000. FL4/HL2
                 * are byte-aligned, which S/370's byte-oriented operands allow.
                 */
                snprintf(b, sizeof b, "%s%sL%d'%s'", dup,
                         sy->elem == 2 ? "H" : "F", sy->elem, v);
                break;
            }
            snprintf(cmt, sizeof cmt, "%s PIC %s9(%d)v%d %s%s",
                     sy->name, sy->is_signed ? "S" : "", sy->digits, sy->scale,
                     sy->usage == U_COMP ? "COMP" : sy->usage == U_COMP3 ? "COMP-3" : "DISP",
                     sy->occurs ? " table" : "");
            /* Every base is an offset into this storage: a constant of another
             * size would silently misplace everything after it. */
            if (dcds_len(b) != sy->bytes) die("internal: a storage constant is not the size of its item");
            asm_line(sy->label, "DC", b, cmt);
            at = sy->offset + sy->bytes;
        }
        if (wslen > at) {
            ds_len(b, sizeof b, 'X', wslen - at);
            asm_line("", "DS", b, "reserve the rest of the last table");
        }
    }

    /* ---- LINKAGE SECTION: one DSECT per 01 ----
     * These describe storage the caller owns. A DSECT reserves nothing; it just
     * names the offsets, and the USING on the matching PBL cell supplies the
     * address that arrived in the parameter list. */
    for (int a = 0; a < nlinkarea; a++) {
        char lab[16], cmt[96];
        snprintf(lab, sizeof lab, "LS%04d", a);
        snprintf(cmt, sizeof cmt, "%s (caller's storage)", syms[link_root[a]]->name);
        asm_line(lab, "DSECT", "", cmt);
        int at = 0;
        for (int i = 0; i < nsym; i++) {
            Sym *sy = syms[i];
            if (!sy->linkage || sy->link_area != a || sy->is_88 || sy->is_switch) continue;
            if (sy->alias) {
                /* REDEFINES or 66: another name for storage already placed;
                 * as a DS it shifted every later item (#34). */
                snprintf(b, sizeof b, "LS%04d+%d", a, sy->offset);
                snprintf(cmt, sizeof cmt, "%s %s", sy->name, sy->level == 66 ? "RENAMES" : "REDEFINES");
                asm_line(sy->label, "EQU", b, cmt);
                continue;
            }
            if (sy->offset > at) {
                ds_len(b, sizeof b, 'X', sy->offset - at);
                asm_line("", "DS", b, "");
                at = sy->offset;
            }
            if (sy->is_group) {
                if (sy->elem == 0) snprintf(b, sizeof b, "0C");   /* a hidden report group: a name, no storage */
                else if (sy->elem <= 256) snprintf(b, sizeof b, "0CL%d", sy->elem);
                else                 snprintf(b, sizeof b, "0C");
                snprintf(cmt, sizeof cmt, "%s (%02d group)", sy->name, sy->level);
                asm_line(sy->label, "DS", b, cmt);
                continue;
            }
            ds_len(b, sizeof b, 'C', sy->elem * (sy->occurs ? sy->occurs : 1));
            snprintf(cmt, sizeof cmt, "%s", sy->name);
            asm_line(sy->label, "DS", b, cmt);
            at = sy->offset + sy->bytes;
        }
    }

    /* The runtime carries COBWRL as well as COBDISP, so a report program
       needs it even with no DISPLAY anywhere -- and so does anything else
       that calls into it: ADVANCING, STRING, UNSTRING, ACCEPT, CALL
       identifier, the clock. It was once emitted only for DISPLAY and
       reports, and a program that printed without displaying anything
       linked with COBADV unresolved and branched to zero. */
    int need_rt = has_display || nreport || curdate_sym >= 0 || use_str || use_uns || use_float
                  || use_wto || use_wtor || use_dcal || use_mvl || use_adt || use_nop
                  || (uses_switches && !is_subprogram);
    for (int i = 0; i < nfile; i++) if (files[i].print) need_rt = 1;
    for (int i = 0; i < nstmt; i++) if (stmts[i]->op == ST_ACCEPT) need_rt = 1;
    if (need_rt) emit_runtime();
    asm_line("", "END", "", "");
}

/* A path in a make rule: a space or # escaped with a backslash, $ doubled. */
static void dep_put(FILE *f, const char *p)
{
    for (; *p; p++) {
        if (*p == ' ' || *p == '#') fputc('\\', f);
        if (*p == '$') fputc('$', f);
        fputc(*p, f);
    }
}

/* -MMD [-MF file] [-MT target] [-MP], as GCC spells them: a make rule
 * naming the source and every copybook opened. The file defaults to the
 * output's name with .d for its extension, and the target to the output. */
static int write_deps(const char *df, const char *target, const char *in, int phony)
{
    FILE *f = fopen(df, "wb");
    if (!f) { perror(df); return 2; }
    dep_put(f, target); fputs(":", f);
    fputs(" ", f); dep_put(f, in);
    for (int i = 0; i < ndeps; i++) { fputs(" \\\n ", f); dep_put(f, dep_files[i]); }
    fputs("\n", f);
    if (phony)
        for (int i = 0; i < ndeps; i++) { fputs("\n", f); dep_put(f, dep_files[i]); fputs(":\n", f); }
    int bad = ferror(f);
    if (fclose(f) != 0 || bad) { perror(df); return 2; }
    return 0;
}

/* On MVS a DD that is not there leaves errno 0, and perror() says
 * "No Error"; say what happened. */
static void open_failed(const char *name)
{
    if (errno) perror(name);
    else fprintf(stderr, "%s: cannot be opened (is its DD statement there?)\n", name);
}

int main(int argc, char **argv)
{
    const char *in = NULL, *outname = NULL;
    const char *dep_file = NULL, *dep_target = NULL;
    int want_deps = 0, dep_phony = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-o") && i + 1 < argc) outname = argv[++i];
        else if (!strcmp(argv[i], "-MMD") || !strcmp(argv[i], "-MD")) want_deps = 1;
        else if (!strcmp(argv[i], "-MF") && i + 1 < argc) { dep_file = argv[++i]; want_deps = 1; }
        else if (!strcmp(argv[i], "-MT") && i + 1 < argc) dep_target = argv[++i];
        else if (!strcmp(argv[i], "-MP")) dep_phony = 1;
        else if (!strcmp(argv[i], "-s")) gen_lines = 0;
        else if (!strcmp(argv[i], "-I") && i + 1 < argc) { if (ncopy_dirs < 16) copy_dirs[ncopy_dirs++] = argv[++i]; }
        else if (!strncmp(argv[i], "-I", 2) && argv[i][2]) { if (ncopy_dirs < 16) copy_dirs[ncopy_dirs++] = argv[i] + 2; }
        else in = argv[i];
    }
#ifdef MVS370
    /* No operands: the source is the SYSIN DD, the assembler goes to
     * SYSPUNCH, and PARM carries only the options. -I is a directory
     * search this system does not have; SYSLIB is the search. */
    if (!in) in = "dd:SYSIN";
    if (!outname) outname = "dd:SYSPUNCH";
#else
    if (in) {
        const char *sl = strrchr(in, '/');
#ifdef _WIN32
        const char *bs = strrchr(in, '\\');
        if (bs && (!sl || bs > sl)) sl = bs;
#endif
        if (sl) snprintf(src_dir, sizeof src_dir, "%.*s", (int)(sl - in), in);
    }
    if (!in) { fprintf(stderr, "usage: cobc370 prog.cbl [-o prog.asm] [-s] [-I dir]... [-MMD [-MF f] [-MT t] [-MP]]\n"
                       "  -s      strip the line table and program-check exit\n"
                       "  -I dir  a directory to find COPY text in (repeatable)\n"
                       "  -MMD    write a make rule: the output depends on the source and the\n"
                       "          copybooks it opened; -MF names the file (default: the output\n"
                       "          with .d), -MT the target, -MP adds an empty rule per copybook\n"); return RC_TERM; }
#endif

    errno = 0;
    src.fp = fopen(in, "r");
    if (!src.fp) { open_failed(in); return RC_TERM; }
    src.name = in; src.p = NULL; src.line = 0;

    errno = 0;
#ifdef MVS370
    out = outname ? fopen(outname, "w") : stdout;
#else
    /* Binary on a host, so the assembler is the same bytes everywhere: in
     * text mode Windows would end every line with CR LF. On MVS the text
     * mode is what turns each line into a card. */
    out = outname ? fopen(outname, "wb") : stdout;
#endif
    if (!out) { open_failed(outname); return RC_TERM; }

    next();
    parse_program_id();
    parse_environment();
    parse_data_division();
    parse_procedure();
    if (nerrors) {
        fprintf(stderr, "%s: %d error%s; nothing generated\n", src.name, nerrors, nerrors == 1 ? "" : "s");
        return RC_ERROR;
    }
    generate();

    /* A write that failed must fail the step. libc370 since 1.0.6 turns an
     * out-of-space SYSPUNCH into ferror() and ENOSPC instead of an SD37, and
     * since 1.0.7 reports a failure writing the last block at fclose(); with
     * neither checked, a deck cut off mid-program ended RC 0 and COBCCLG
     * assembled it (#44, from mvslovers' Mike Grossmann). RC 16, as for
     * the other I/O failures here, so COBCCLG skips the assembly. */
    {
        int bad = ferror(out);
        if (out != stdout) { if (fclose(out) != 0) bad = 1; }
        else if (fflush(out) != 0) bad = 1;
        if (bad) {
            perror(outname ? outname : "output");
            return RC_TERM;
        }
    }
#ifndef MVS370
    if (want_deps) {
        char dfb[600], tgb[600];
        const char *target = dep_target;
        if (!target) {
            if (outname) target = outname;
            else {
                /* to standard output: name the target as -o would have */
                const char *b = strrchr(in, '/'); b = b ? b + 1 : in;
                const char *dot = strrchr(b, '.');
                snprintf(tgb, sizeof tgb, "%.*s.asm", dot ? (int)(dot - b) : (int)strlen(b), b);
                target = tgb;
            }
        }
        if (!dep_file) {
            const char *base = outname ? outname : target;
            const char *sl = strrchr(base, '/'), *dot = strrchr(base, '.');
            int stem = (dot && (!sl || dot > sl)) ? (int)(dot - base) : (int)strlen(base);
            snprintf(dfb, sizeof dfb, "%.*s.d", stem, base);
            dep_file = dfb;
        }
        if (write_deps(dep_file, target, in, dep_phony)) return RC_TERM;
    }
#else
    (void)want_deps; (void)dep_file; (void)dep_target; (void)dep_phony;
#endif
    return max_rc;             /* 0, or 4 or 8 for warnings and cautions */
}
