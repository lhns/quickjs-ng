/* JS_ComputeMemoryUsage counts closures' variables and Map/Set records (embedded-browser patch,
   docs/js/runtime-objects.md). Before, js_func_size dropped the var refs it had added (it was
   overwritten at the end), and Map/Set state and records counted as blocks of no size. Makes N
   closures that each capture their own variable, and a Map and a Set of N entries, and checks
   that js_func_size and memory_used_size grow by at least their known sizes. Build like the other
   tests, e.g.
     cc -g -DQJS_COMPACT_ARENA memory-usage-test.c quickjs.c libregexp.c libunicode.c dtoa.c \
        -lm -o memory-usage-test */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "quickjs.h"

#define N 1000

static JSValue eval(JSContext *ctx, const char *src)
{
    JSValue v = JS_Eval(ctx, src, strlen(src), "<test>", 0);
    assert(!JS_IsException(v));
    return v;
}

int main(void)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    JSMemoryUsage a, b;
    JSMemoryUsageDetail d0, d1;
    int64_t funcs, used;
    JSValue keep;
    char src[512];

    JS_RunGC(rt);
    JS_ComputeMemoryUsage(rt, &a);
    JS_ComputeMemoryUsageDetail(rt, &d0);
    snprintf(src, sizeof(src),
             "(() => { const fs = [], m = new Map(), s = new Set();"
             " for (let i = 0; i < %d; i++) { let x = i; fs.push(() => x); m.set(i, i); s.add(i); }"
             " return [fs, m, s]; })()", N);
    keep = eval(ctx, src);
    JS_RunGC(rt);
    JS_ComputeMemoryUsage(rt, &b);
    JS_ComputeMemoryUsageDetail(rt, &d1);
    funcs = b.js_func_size - a.js_func_size;
    used = b.memory_used_size - a.memory_used_size;
    fprintf(stderr, "memory-usage-test: functions +%lld B, used +%lld B; var refs +%lld (%lld B), "
            "closure slots +%lld, maps +%lld, records +%lld (%lld B)\n",
            (long long)funcs, (long long)used,
            (long long)(d1.var_ref_count - d0.var_ref_count),
            (long long)(d1.var_ref_size - d0.var_ref_size),
            (long long)(d1.closure_var_slots - d0.closure_var_slots),
            (long long)(d1.map_count - d0.map_count),
            (long long)(d1.map_record_count - d0.map_record_count),
            (long long)(d1.map_size - d0.map_size));
    /* each closure: a var ref (at least 16 B) and a one-slot var_refs array */
    assert(funcs >= (int64_t)N * (16 + (int64_t)sizeof(void *)));
    assert(d1.var_ref_count - d0.var_ref_count >= N);
    assert(d1.map_count - d0.map_count == 2);
    assert(d1.map_record_count - d0.map_record_count == 2 * N);
    /* every Map/Set record (key, value and links: at least 32 B) counts in the total */
    assert(used >= funcs + 2 * N * 32);
    JS_FreeValue(ctx, keep);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    printf("memory-usage-test: ok\n");
    return 0;
}
