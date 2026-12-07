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
    char *json = malloc(N * 16 + 16), *w = json;
    int64_t before, per;
    JSValue v;
    int i;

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

    /* sizes: an array of N distinct 5-character strings ("s0001") against the same array of
       numbers, which take no block of their own: the difference is the strings' blocks */
    for (int pass = 0; pass < 2; pass++) {
        w = json;
        *w++ = '[';
        for (i = 0; i < N; i++)
            w += sprintf(w, pass ? "%s\"s%04d\"" : "%s%d", i ? "," : "", i);
        *w++ = ']';
        *w = 0;
        JS_RunGC(rt);
        before = heap(rt);
        v = JS_ParseJSON(ctx, json, w - json, "<test>");
        assert(!JS_IsException(v));
        if (pass == 0)
            per = heap(rt) - before;
        else
            per = (heap(rt) - before - per) / N;
        JS_FreeValue(ctx, v);
    }
    fprintf(stderr, "json-string-test: %lld bytes per 5-character string\n", (long long)per);
    /* header (20 to 40 B with pointers and the leak-list link) + 6 B in its block class: at
       most 48 B; a 48-character buffer gave 80 (32-bit) to 96 (64-bit) */
    assert(per <= 64);
    free(json);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    printf("json-string-test: ok\n");
    return 0;
}
