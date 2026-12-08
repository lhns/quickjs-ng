/* JSON strings sized when they are made (embedded-browser patch, docs/js/runtime-strings.md).
   Parses an array of short strings and checks the bytes each element keeps: a string built in
   a 48-character buffer kept a 72-byte block whatever its length. Also checks the contents of
   strings with escapes, non-ASCII and empty ones. Build like the other tests, e.g. with
   -DQJS_COMPACT_ARENA -DQJS_LAZY_FUNCTIONS:
     cc -g -DQJS_COMPACT_ARENA json-string-test.c quickjs.c libregexp.c libunicode.c dtoa.c \
        -lm -o json-string-test */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "quickjs.h"

#define N 4000

static int64_t heap(JSRuntime *rt);

/* bytes each string of an array of N keeps: `fmt` (printf, one %d for the index) makes each
   string's source text; the same array of numbers is subtracted */
static int64_t bytes_per_string(JSRuntime *rt, JSContext *ctx, char *json, const char *fmt)
{
    int64_t base = 0, per = 0, before;
    char *w;
    int i, pass;
    JSValue v;
    for (pass = 0; pass < 2; pass++) {
        w = json;
        *w++ = '[';
        for (i = 0; i < N; i++) {
            if (i)
                *w++ = ',';
            if (pass) {
                *w++ = '"';
                w += sprintf(w, fmt, i);
                *w++ = '"';
            } else {
                w += sprintf(w, "%d", i);
            }
        }
        *w++ = ']';
        *w = 0;
        JS_RunGC(rt);
        before = heap(rt);
        v = JS_ParseJSON(ctx, json, w - json, "<test>");
        assert(!JS_IsException(v));
        if (pass == 0)
            base = heap(rt) - before;
        else
            per = (heap(rt) - before - base) / N;
        JS_FreeValue(ctx, v);
    }
    return per;
}

static int64_t heap(JSRuntime *rt)
{
    JSMemoryUsage mu;
    JS_ComputeMemoryUsage(rt, &mu);
    return mu.malloc_size;
}

static void check(JSContext *ctx, const char *json, const char *expect)
{
    JSValue v = JS_ParseJSON(ctx, json, strlen(json), "<test>");
    const char *s;
    assert(!JS_IsException(v));
    s = JS_ToCString(ctx, v);
    if (strcmp(s, expect)) {
        fprintf(stderr, "JSON %s gave \"%s\", expected \"%s\"\n", json, s, expect);
        exit(1);
    }
    JS_FreeCString(ctx, s);
    JS_FreeValue(ctx, v);
}

int main(void)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    char *json = malloc(N * 260 + 16);
    int64_t per;
    JSValue v;

    /* contents */
    check(ctx, "\"\"", "");
    check(ctx, "\"abc\"", "abc");
    check(ctx, "\"a\\nb\\\"c\\\\d\\/e\"", "a\nb\"c\\d/e");
    check(ctx, "\"\\u00e9t\\u00e9\"", "\xc3\xa9t\xc3\xa9");
    check(ctx, "\"caf\xc3\xa9 \xe2\x82\xac\"", "caf\xc3\xa9 \xe2\x82\xac");
    check(ctx, "\"\\ud83d\\ude00!\"", "\xf0\x9f\x98\x80!");
    check(ctx, "[\"x\",\"\",\"y\\tz\"]", "x,,y\tz");
    check(ctx, "{\"key\":\"value\"}", "[object Object]");
    v = JS_ParseJSON(ctx, "\"unterminated", 13, "<test>");
    assert(JS_IsException(v));
    JS_FreeValue(ctx, JS_GetException(ctx));
    v = JS_ParseJSON(ctx, "\"bad \\q\"", 8, "<test>");
    assert(JS_IsException(v));
    JS_FreeValue(ctx, JS_GetException(ctx));

    /* sizes: an array of N distinct strings against the same array of numbers, which take
       no block of their own: the difference is the strings' blocks */
    per = bytes_per_string(rt, ctx, json, "s%04d");
    fprintf(stderr, "json-string-test: %lld bytes per 5-character string\n", (long long)per);
    /* header (20 to 40 B with pointers and the leak-list link) + 6 B in its block class: at
       most 48 B; a 48-character buffer gave 80 (32-bit) to 96 (64-bit) */
    assert(per <= 64);
    /* 20 CJK characters as \uXXXX escapes and as UTF-8, after a 4-digit index: 24 16-bit
       units, 48 B + header (20 to 40 B), at most 96 B. A buffer sized by the source bytes and
       widened to 16 bits kept up to twice the source bytes: up to 512 B the arena keeps a
       block that shrinks within it. */
    {
        char cjk_esc[400], cjk_utf8[200], *c;
        int k;
        c = cjk_esc;
        c += sprintf(c, "%%04d");
        for (k = 0; k < 20; k++)
            c += sprintf(c, "\\u%04x", 0x4e00 + k);
        c = cjk_utf8;
        c += sprintf(c, "%%04d");
        for (k = 0; k < 20; k++) {
            int u = 0x4e00 + k;
            *c++ = 0xe0 | (u >> 12);
            *c++ = 0x80 | ((u >> 6) & 0x3f);
            *c++ = 0x80 | (u & 0x3f);
        }
        *c = 0;
        per = bytes_per_string(rt, ctx, json, cjk_esc);
        fprintf(stderr, "json-string-test: %lld bytes per escaped 24-unit CJK string\n", (long long)per);
        assert(per <= 96);
        per = bytes_per_string(rt, ctx, json, cjk_utf8);
        fprintf(stderr, "json-string-test: %lld bytes per UTF-8 24-unit CJK string\n", (long long)per);
        assert(per <= 96);
    }
    free(json);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    printf("json-string-test: ok\n");
    return 0;
}
