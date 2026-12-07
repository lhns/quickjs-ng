/* Objects without properties hold no property array (embedded-browser patch,
   docs/js/runtime-objects.md, design 2's first half). Makes N empty objects from C and checks
   that each costs its object block alone (before, two property slots came with it), then runs
   the paths that give such an object its first properties. Build like the other tests, e.g.
     cc -g -DQJS_COMPACT_ARENA empty-props-test.c quickjs.c libregexp.c libunicode.c dtoa.c \
        -lm -o empty-props-test */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "quickjs.h"

#define N 2000

static const char *checks[] = {
    "(() => { const o = {}; o.a = 1; o.b = 2; o.c = 3; return o.a + o.b + o.c === 6; })()",
    "(() => { const o = {}; for (let i = 0; i < 100; i++) o['k' + i] = i;"
    " return Object.keys(o).length === 100 && o.k99 === 99; })()",
    "(() => { const a = [{}, {}]; a[0].x = 1; a[1].y = 2; return a[0].x + a[1].y === 3; })()",
    "(() => { const o = Object.create(null); Object.defineProperty(o, 'g', { get() { return 5; } });"
    " return o.g === 5; })()",
    "(() => { const m = new Map(); m.extra = 1; m.set(1, 2); return m.extra === 1 && m.get(1) === 2; })()",
    "(() => { const p = Promise.resolve(1); p.tag = 't'; return p.tag === 't'; })()",
    "Object.isFrozen(Object.freeze({})) && Object.keys({}).length === 0",
    "(() => { const o = {}; o.a = 1; delete o.a; o.b = 2; return JSON.stringify(o) === '{\"b\":2}'; })()",
    "(() => { class A extends Array {} const a = new A(); a.push(1); return a.length === 1; })()",
    "(() => { const s = new Set(); Object.assign(s, { a: 1, b: 2 }); return s.a + s.b === 3; })()",
    "(() => { function f() {} return f.name === 'f' && f.length === 0 && typeof f.prototype === 'object'; })()",
    "(() => { const o = {}; Object.setPrototypeOf(o, { p: 1 }); o.q = 2; return o.p + o.q === 3; })()",
    "(() => { const a = []; for (let i = 0; i < 50; i++) { const o = {}; o.i = i; a.push(o); }"
    " return a[49].i === 49; })()",
};

int main(void)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    JSValue *objs = malloc(sizeof(JSValue) * N);
    JSMemoryUsage a, b;
    size_t block;
    int64_t per;
    unsigned i;

    for (i = 0; i < sizeof(checks) / sizeof(checks[0]); i++) {
        JSValue r = JS_Eval(ctx, checks[i], strlen(checks[i]), "<test>", 0);
        if (!JS_IsBool(r) || !JS_ToBool(ctx, r)) {
            fprintf(stderr, "empty-props-test: failed: %s\n", checks[i]);
            return 1;
        }
        JS_FreeValue(ctx, r);
    }

    JS_RunGC(rt);
    JS_ComputeMemoryUsage(rt, &a);
    for (i = 0; i < N; i++)
        objs[i] = JS_NewObject(ctx);
    JS_ComputeMemoryUsage(rt, &b);
    block = js_malloc_usable_size_rt(rt, JS_VALUE_GET_PTR(objs[0]));
    per = (b.malloc_size - a.malloc_size) / N;
    fprintf(stderr, "empty-props-test: %lld B per empty object, its block %zu B, property "
            "arrays +%lld B\n", (long long)per, block, (long long)(b.prop_size - a.prop_size));
    /* the object's block and the allocator's own share, no property array */
    assert(b.prop_size == a.prop_size);
    assert(per < (int64_t)block + 16);
    /* the first property still works on each */
    for (i = 0; i < N; i++) {
        assert(JS_SetPropertyStr(ctx, objs[i], "x", JS_NewInt32(ctx, i)) >= 0);
        JS_FreeValue(ctx, objs[i]);
    }
    free(objs);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    printf("empty-props-test: ok\n");
    return 0;
}
