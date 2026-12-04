/* Lazy function bodies: pins (embedded-browser patch). Evicts every body at every suspension
   point of generators, async functions and async generators, and inside running code, then
   resumes them; checks that a pinned body is never reloaded (it stayed) and that an unpinned
   one is (it went). Build with -DQJS_LAZY_FUNCTIONS -DQJS_LAZY_FORCE, best under
   -fsanitize=address,undefined; add -DQJS_LAZY_STRESS for the pin cross-check at each pass:
     cc -g -DQJS_LAZY_FUNCTIONS -DQJS_LAZY_FORCE -fsanitize=address,undefined \
        lazy-pin-test.c quickjs.c libregexp.c libunicode.c dtoa.c -lm -o lazy-pin-test */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "quickjs.h"

static int evict_between_jobs;

static JSValue js_evict(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    /* evict(): every unpinned body; evict(false): two plain passes (the first clears `called`) */
    JSRuntime *rt = JS_GetRuntime(ctx);
    int n;
    if (argc > 0 && !JS_ToBool(ctx, argv[0])) {
        n = JS_EvictFunctionBodies(rt, 0);
        n += JS_EvictFunctionBodies(rt, 0);
    } else {
        n = JS_EvictFunctionBodies(rt, JS_EVICT_ALL);
    }
    return JS_NewInt32(ctx, n);
}

static JSValue js_loads(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    JSLazyStats st;
    JS_GetLazyStats(JS_GetRuntime(ctx), &st);
    return JS_NewInt64(ctx, (int64_t)st.loads);
}

static JSValue js_gc(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    JS_RunGC(JS_GetRuntime(ctx));
    return JS_UNDEFINED;
}

static JSValue js_print(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    const char *s = JS_ToCString(ctx, argv[0]);
    if (s) {
        printf("%s\n", s);
        JS_FreeCString(ctx, s);
    }
    return JS_UNDEFINED;
}

static JSContext *new_context(JSRuntime *rt)
{
    JSContext *ctx = JS_NewContext(rt);
    JSValue g = JS_GetGlobalObject(ctx);
    JS_SetPropertyStr(ctx, g, "evict", JS_NewCFunction(ctx, js_evict, "evict", 1));
    JS_SetPropertyStr(ctx, g, "loads", JS_NewCFunction(ctx, js_loads, "loads", 0));
    JS_SetPropertyStr(ctx, g, "gc", JS_NewCFunction(ctx, js_gc, "gc", 0));
    JS_SetPropertyStr(ctx, g, "print", JS_NewCFunction(ctx, js_print, "print", 1));
#ifdef QJS_LAZY_STRESS
    JS_SetPropertyStr(ctx, g, "stressed", JS_TRUE);
#else
    JS_SetPropertyStr(ctx, g, "stressed", JS_FALSE);
#endif
    JS_FreeValue(ctx, g);
    return ctx;
}

static void check_exception(JSContext *ctx, JSValue v)
{
    if (JS_IsException(v)) {
        JSValue e = JS_GetException(ctx);
        const char *s = JS_ToCString(ctx, e);
        JSValue st = JS_GetPropertyStr(ctx, e, "stack");
        const char *ss = JS_ToCString(ctx, st);
        fprintf(stderr, "FAIL: %s\n%s\n", s ? s : "?", ss ? ss : "");
        exit(1);
    }
    JS_FreeValue(ctx, v);
}

static void run(JSContext *ctx, const char *name, const char *code)
{
    check_exception(ctx, JS_Eval(ctx, code, strlen(code), name, JS_EVAL_TYPE_GLOBAL));
}

/* runs the job queue; with `evict_between_jobs`, every body goes before each job (the host's
   safe points: no JS on the C stack) */
static void run_jobs(JSContext *ctx)
{
    JSRuntime *rt = JS_GetRuntime(ctx);
    JSContext *c;
    for(;;) {
        if (evict_between_jobs) {
            JS_EvictFunctionBodies(rt, 0);
            JS_EvictFunctionBodies(rt, 0);
            JS_EvictFunctionBodies(rt, JS_EVICT_ALL);
        }
        int r = JS_ExecutePendingJob(rt, &c);
        if (r < 0)
            check_exception(c, JS_EXCEPTION);
        if (r <= 0)
            break;
    }
}

/* Shared helpers. Every test function is padded past the 64-byte "read at once" size.
   gone(n, m): after a plain top-level `evict()` and only native calls since, exactly `n` bodies
   lost their last pin: collect, evict, count (`gone` itself runs, so it is pinned). Stressed
   builds evict on their own, so there the count is not checked. A body evicted while a frame
   could still run or resume into it shows as a use after free under ASan. */
static const char prelude[] =
    "var log = [];\n"
    "function assert(c, m) { if (!c) throw new Error('assertion failed: ' + m); }\n"
    "function eq(a, b, m) { if (a !== b) throw new Error(m + ': ' + a + ' !== ' + b); }\n"
    "function gone(n, m) { gc(); var c = evict(); if (!stressed) eq(c, n, m + ' (bodies evicted)'); }\n";

static const char generators[] =
    "function* inner(v) { var pad = [1, 2, 3, 4, 5, 6, 7, 8].length; log.push('inner ' + v + pad);\n"
    "  var r = yield v * 2; log.push('inner got ' + r); return r + 1; }\n"
    "function* gen(a) { var pad = [1, 2, 3, 4, 5, 6, 7, 8].length; log.push('start ' + a + pad);\n"
    "  var y = yield a + 1;\n"
    "  log.push('y=' + y);\n"
    "  try { var z = yield* inner(y); log.push('z=' + z); yield 'after'; log.push('not here'); }\n"
    "  catch (e) { log.push('caught ' + e); yield 'from catch'; }\n"
    "  finally { log.push('finally'); }\n"
    "  return a + y; }\n"
    /* evicted at every point: suspended at the start, at yield, at yield* (two frames), then
       return() into finally */
    "var it = gen(1);\n"
    "evict(); var r = it.next(); eq(r.value, 2, 'first yield');\n"
    "evict(); r = it.next(10); eq(r.value, 20, 'yield*');\n"
    "evict(); r = it.next(5); eq(r.value, 'after', 'after yield*');\n"
    "evict(); r = it.return(99); eq(r.value, 99, 'return'); eq(r.done, true, 'done');\n"
    "eq(log.join('|'), 'start 18|y=10|inner 108|inner got 5|z=6|finally', 'log 1');\n"
    "evict(); it = null; gone(0, 'gen frame ended by return()');\n"
    /* throw() into catch, with a yield in the catch */
    "log = []; it = gen(2); it.next(); it.next(3); it.next();\n"
    "evict(); r = it.throw('boom'); eq(r.value, 'from catch', 'throw caught');\n"
    "evict(); r = it.next(); eq(r.value, 5, 'return value'); eq(r.done, true, 'done 2');\n"
    /* return() and throw() at the start, an uncaught throw() */
    "it = gen(3); evict(); eq(it.return(7).value, 7, 'return at start');\n"
    "it = gen(3); evict(); try { it.throw(8); assert(false, 'no throw'); } catch (e) { eq(e, 8, 'throw at start'); }\n"
    "it = gen(4); it.next(); evict(); try { it.throw(new Error('x')); } catch (e) {}\n"
    /* a dropped unfinished generator, freed by its count: its pin goes with it */
    "it = gen(6); it.next(); evict(); it = null; gone(1, 'dropped generator');\n"
    /* two suspended frames of one function: the body goes with the last */
    "var i1 = gen(7), i2 = gen(8); i1.next(); i2.next(); evict(); i1 = null; gone(0, 'one of two');\n"
    "evict(); i2 = null; gone(1, 'last of two');\n"
    /* evicted inside the generator's own run: running, so it stays */
    "function* self() { var pad = [1, 2, 3, 4, 5, 6, 7, 8].length; var n = evict(); yield pad; evict(); var x = [n].length; yield x + pad; }\n"
    "it = self(); eq(it.next().value, 8, 'self 1'); eq(it.next().value, 9, 'self 2'); eq(it.next().done, true, 'self 3');\n"
    "evict(); it = null; gone(0, 'self completed');\n";

/* a frame and its own closure collected together as a cycle: the frame's unpin must still reach
   the bytecode, which the parent's constant pool keeps alive */
static const char cycles[] =
    "function mk(tag) { var keep;\n"
    "  var f = function* () { var pad = [1, 2, 3, 4, 5, 6, 7, 8].length; keep; yield tag + pad; log.push('never'); };\n"
    "  keep = f(); keep.next(); return null; }\n"
    "function amk(tag) { var keep; var p = new Promise(function () {});\n"
    "  var f = async function () { var pad = [1, 2, 3, 4, 5, 6, 7, 8].length; keep; p; await p; log.push('never ' + tag + pad); };\n"
    "  keep = f(); return null; }\n"
    "function gmk(tag) { var keep; var p = new Promise(function () {});\n"
    "  var f = async function* () { var pad = [1, 2, 3, 4, 5, 6, 7, 8].length; keep; p; yield 1; await p; log.push('never ' + tag + pad); };\n"
    "  keep = f(); keep.next(); keep.next(); return null; }\n"
    "for (var i = 0; i < 3; i++) mk(i);\n"
    "evict(); gone(1, 'generator cycle');\n"
    "for (var i = 0; i < 3; i++) amk(i);\n"
    "evict(); gone(1, 'async cycle');\n"
    "for (var i = 0; i < 3; i++) gmk(i);\n";

static const char cycles_check[] =
    "evict(); gone(1, 'async generator cycle');\n";

/* async functions: suspended at await, evicted between every job (run_jobs) and from inside */
static const char async_fns[] =
    "async function af(p) { var pad = [1, 2, 3, 4, 5, 6, 7, 8].length; log.push('af start');\n"
    "  var v = await p; log.push('af v=' + v); evict();\n"
    "  try { await Promise.reject('no'); } catch (e) { log.push('af caught ' + e); }\n"
    "  var w = await 2; log.push('af w=' + w); return v + w + pad; }\n"
    "async function bad() { var pad = [1, 2, 3, 4, 5, 6, 7, 8].length; await null; throw new Error('bad ' + pad); }\n"
    "var results = [];\n"
    "log = []; af(Promise.resolve(40)).then(function (x) { results.push(x); });\n"
    "bad().catch(function (e) { results.push(e.message); });\n"
    /* waits on a promise that never settles: only a cycle collection ends it */
    "var never = af(new Promise(function () {}));\n";

static const char async_fns_check[] =
    "eq(results.join(','), 'bad 8,50', 'async results');\n"
    "eq(log.join('|'), 'af start|af start|af v=40|af caught no|af w=2', 'async log');\n"
    "evict(); never = null; gone(1, 'never-settled frame collected');\n";

static const char async_gens[] =
    "async function* ag(n) { var pad = [1, 2, 3, 4, 5, 6, 7, 8].length; log.push('ag start');\n"
    "  try { for (var i = 0; i < n; i++) { var x = await i; var s = yield x * 10; log.push('ag sent ' + s); } }\n"
    "  finally { log.push('ag finally'); await null; log.push('ag after finally await'); }\n"
    "  return 'end' + pad; }\n"
    "var agr = [];\n"
    "log = []; var ai = ag(3);\n"
    "ai.next().then(function (r) { agr.push(r.value); return ai.next('a'); })\n"
    "  .then(function (r) { agr.push(r.value); return ai.return('ret'); })\n"
    "  .then(function (r) { agr.push(r.value + ':' + r.done); return ai.next(); })\n"
    "  .then(function (r) { agr.push(r.done); });\n"
    /* throw() into a suspended async generator */
    "var ai2 = ag(2); ai2.next().then(function () { return ai2.throw('t'); }).catch(function (e) { agr.push('thrown ' + e); });\n"
    /* return() at the start with a promise (completed, then awaiting-return) */
    "var ai3 = ag(1); ai3.return(Promise.resolve('early')).then(function (r) { agr.push(r.value); });\n"
    /* left suspended at a yield */
    "var ai4 = ag(2); ai4.next();\n";

static const char async_gens_check[] =
    "eq(agr.join(','), 'early,0,thrown t,10,ret:true,true', 'async generator results');\n"
    "ai = ai2 = ai3 = null; evict(); ai4 = null; gone(1, 'async generator at a yield dropped');\n";

/* running frames: an eviction deep in a recursion, and while an exception unwinds */
static const char running[] =
    "function rec(n) { var pad = [1, 2, 3, 4, 5, 6, 7, 8].length; if (n === 0) return evict() >= 0 ? pad : 0;\n"
    "  var r = rec(n - 1); return r + 1; }\n"
    "eq(rec(50), 58, 'recursion');\n"
    "function thrower(n) { var pad = [1, 2, 3, 4, 5, 6, 7, 8].length; if (n === 0) { evict(); throw pad; }\n"
    "  try { thrower(n - 1); } finally { evict(); log.push(n); } }\n"
    "log = []; try { thrower(5); } catch (e) { eq(e, 8, 'thrown'); }\n"
    "eq(log.join(','), '1,2,3,4,5', 'unwind');\n"
    "evict(); gone(0, 'nothing left running');\n";

/* more suspended frames of one function than the count holds: it saturates and stays */
static const char many[] =
    "function* one(i) { var pad = [1, 2, 3, 4, 5, 6, 7, 8].length; var x = yield i; return x + i + pad; }\n"
    "var its = [];\n"
    "for (var i = 0; i < 70000; i++) { var g = one(i); g.next(); its.push(g); }\n"
    "evict();\n"
    "var sum = 0; for (var i = 0; i < its.length; i++) sum += its[i].next(1).value;\n"
    "eq(sum, 70000 * 69999 / 2 + 70000 * 9, 'saturated');\n"
    "evict(); its = null; gone(0, 'saturated stays');\n"
    "eq(one(1).next().value, 1, 'after saturation');\n";

/* frames still live when the context and runtime go */
static const char teardown[] =
    "var t1 = gen(1); t1.next();\n"
    "var t2 = af(new Promise(function () {}));\n"
    "var t3 = ag(5); t3.next();\n"
    "function mkp() { var keep; var f = function* () { var pad = [1, 2, 3, 4, 5, 6, 7, 8].length; keep; yield pad; }; keep = f(); keep.next(); }\n"
    "mkp();\n";

int main(void)
{
    JSRuntime *rt;
    JSContext *ctx, *ctx2;
    JSLazyStats st;

    for (evict_between_jobs = 0; evict_between_jobs < 2; evict_between_jobs++) {
        rt = JS_NewRuntime();
        /* collections only where the tests ask for them, so the counts are exact */
        JS_SetGCThreshold(rt, (size_t)-1);
        ctx = new_context(rt);
        run(ctx, "prelude", prelude);
        run(ctx, "generators", generators);
        run(ctx, "cycles", cycles);
        run_jobs(ctx);
        run(ctx, "cycles check", cycles_check);
        run(ctx, "async", async_fns);
        run_jobs(ctx);
        run(ctx, "async check", async_fns_check);
        run_jobs(ctx);
        run(ctx, "async generators", async_gens);
        run_jobs(ctx);
        run(ctx, "async generators check", async_gens_check);
        run_jobs(ctx);
        run(ctx, "running", running);
#ifndef FORCE_GC_AT_MALLOC /* too slow with a collection per allocation */
        if (!evict_between_jobs)
            run(ctx, "many", many);
#endif
        JS_GetLazyStats(rt, &st);
        printf("pass %d: %llu stubs, %llu loads, %llu evictions\n", evict_between_jobs,
               (unsigned long long)st.stubs, (unsigned long long)st.loads,
               (unsigned long long)st.evictions);
        assert(st.loads > 0 && st.evictions > 0);
        /* teardown with frames live, in a second realm too */
        ctx2 = new_context(rt);
        run(ctx2, "prelude 2", prelude);
        run(ctx2, "generators 2", "function* gen(a) { var pad = [1, 2, 3, 4, 5, 6, 7, 8].length; yield a + pad; yield a; }\n"
                                  "async function af(p) { var pad = [1, 2, 3, 4, 5, 6, 7, 8].length; await p; return pad; }\n"
                                  "async function* ag(n) { var pad = [1, 2, 3, 4, 5, 6, 7, 8].length; await null; yield n + pad; }\n");
        run(ctx2, "teardown 2", teardown);
        run(ctx, "teardown", teardown);
        run_jobs(ctx);
        JS_FreeContext(ctx2);
        JS_EvictFunctionBodies(rt, JS_EVICT_ALL);
        JS_FreeContext(ctx);
        JS_FreeRuntime(rt);
    }
    printf("lazy-pin-test: ok\n");
    return 0;
}
