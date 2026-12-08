/* Objects the engine makes are whole or not made (embedded-browser patch,
   docs/js/runtime-objects.md). Before, several property definitions on new objects ignored
   out of memory: a function could come back without its name or length, a for-in loop could
   skip keys, a descriptor could miss fields, and a lazily made property (a function's
   prototype, a global such as Math) became undefined for good when making it failed. Runs each case under a memory limit stepped up
   from what is in use, and checks that every case either throws or returns a complete object.
   Build like the other tests, e.g.
     cc -g -DQJS_COMPACT_ARENA oom-props-test.c quickjs.c libregexp.c libunicode.c dtoa.c \
        -lm -o oom-props-test */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "quickjs.h"

static JSValue js_limit(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    int64_t n;
    if (JS_ToInt64(ctx, &n, argv[0]))
        return JS_EXCEPTION;
    JS_SetMemoryLimit(JS_GetRuntime(ctx), n); /* 0: no limit */
    return JS_UNDEFINED;
}

static JSValue js_used(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    JSMemoryUsage mu;
    JS_ComputeMemoryUsage(JS_GetRuntime(ctx), &mu);
    return JS_NewInt64(ctx, mu.malloc_size);
}

static JSValue js_gc(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    JS_RunGC(JS_GetRuntime(ctx));
    return JS_UNDEFINED;
}

/* A Promise catches what its executor throws, so an executor that cannot run under the limit
   counts as "not made" (the case throws), not as half made. */
static const char *script =
    "'use strict';\n"
    "const has = (o, ...k) => k.every(n => Object.getOwnPropertyDescriptor(o, n) !== undefined);\n"
    "const proto = { p1: 1, p2: 2 };\n"
    "const big = {}; for (let i = 0; i < 24; i++) big['k' + i] = i;\n"
    "const slow = Object.create(proto); for (let i = 0; i < 24; i++) slow['s' + i] = i;\n"
    "class R extends RegExp {}\n"
    "const cases = [\n"
    "  ['closure', () => function g(a, b) {}, f => has(f, 'length', 'name', 'prototype') && f.name === 'g' && f.length === 2],\n"
    "  ['arrow', () => (a) => a, f => has(f, 'length', 'name') && f.length === 1],\n"
    "  ['generator', () => function* gen() {}, f => has(f, 'length', 'name', 'prototype') && typeof f.prototype === 'object'],\n"
    "  ['class', () => class C { constructor(a, b, c) {} }, f => has(f, 'length', 'name', 'prototype') && f.length === 3],\n"
    "  ['bind', () => Math.max.bind(null, 1), f => has(f, 'length', 'name') && f.name === 'bound max'],\n"
    "  ['resolving functions', () => { let r; new Promise(res => { r = res; }); if (r === undefined) throw 0; return r; }, f => has(f, 'length', 'name') && f.length === 1],\n"
    "  ['for-in', () => { const k = []; for (const n in big) k.push(n); return k; }, k => k.length === 24],\n"
    "  ['for-in through a prototype', () => { const k = []; for (const n in slow) k.push(n); return k; }, k => k.length === 26],\n"
    "  ['descriptor', () => Object.getOwnPropertyDescriptor(big, 'k3'), d => has(d, 'value', 'writable', 'enumerable', 'configurable')],\n"
    "  ['Proxy.revocable', () => Proxy.revocable({}, {}), r => has(r, 'proxy', 'revoke')],\n"
    "  ['String object', () => new String('abc'), s => has(s, 'length') && s.length === 3],\n"
    "  ['Object(string)', () => Object('abcd'), s => has(s, 'length') && s.length === 4],\n"
    "  ['RegExp subclass', () => new R('a+'), r => has(r, 'lastIndex') && r.lastIndex === 0],\n"
    "  ['Error with a cause', () => new Error('m', { cause: 1 }), e => has(e, 'message', 'cause')],\n"
    "  ['AggregateError', () => new AggregateError([1, 2], 'm'), e => has(e, 'message', 'errors')],\n"
    "  ['SuppressedError', () => new SuppressedError(1, 2, 'm'), e => has(e, 'error', 'suppressed', 'message')],\n"
    "];\n"
    "for (const [name, make, whole] of cases) {\n"
    "  let built = 0, threw = 0;\n"
    "  for (let k = 0; k < 4000 && built < 20; k++) {\n"
    "    gc(); const base = used(); let r, failed = false;\n"
    "    limit(base + k * 8);\n"
    "    try { r = make(); } catch (e) { failed = true; }\n"
    "    limit(0);\n"
    "    if (failed) { threw++; continue; }\n"
    "    if (!whole(r)) throw new Error(name + ': made half at step ' + k);\n"
    "    built++;\n"
    "  }\n"
    "  if (!built) throw new Error(name + ': never made');\n"
    "}\n"
    "for (let k = 0; k < 600; k++) {\n"
    "  const f = function () {};\n"
    "  gc(); const base = used();\n"
    "  limit(base + k * 8);\n"
    "  try { f.prototype; } catch (e) {}\n"
    "  limit(0);\n"
    "  if (typeof f.prototype !== 'object') throw new Error('lazy prototype lost at step ' + k);\n"
    "}\n"
    /* builtins made from bytecode on first access: a failed argument fails the builtin
       (and frees the others) instead of caching a builtin built on an exception */
    "for (const [name, get, use] of [\n"
    "    ['Iterator.zip', () => Iterator.zip, () => JSON.stringify(Array.from(Iterator.zip([[1, 2], [3, 4]]))) === '[[1,3],[2,4]]'],\n"
    "    ['Iterator.zipKeyed', () => Iterator.zipKeyed, () => JSON.stringify(Array.from(Iterator.zipKeyed({ a: [1], b: [2] }))) === '[{\"a\":1,\"b\":2}]'],\n"
    "    ['Array.fromAsync', () => Array.fromAsync, () => typeof Array.fromAsync === 'function']]) {\n"
    "  let made = false;\n"
    "  for (let k = 0; k < 4000 && !made; k++) {\n"
    "    gc(); const base = used();\n"
    "    limit(base + k * 16);\n"
    "    try { made = typeof get() === 'function'; } catch (e) {}\n"
    "    limit(0);\n"
    "  }\n"
    "  if (!made || !use()) throw new Error(name + ': made half');\n"
    "}\n"
    /* the JSON property list is defined, not set (no memory pressure involved) */
    "Object.defineProperty(Array.prototype, 0, { value: 1, writable: false });\n"
    "if (JSON.stringify({ a: 1 }, ['a']) !== '{\"a\":1}') throw new Error('JSON property list');\n"
    "'ok'\n";

int main(void)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    JSValue g = JS_GetGlobalObject(ctx), r;
    const char *s;

    JS_SetPropertyStr(ctx, g, "limit", JS_NewCFunction(ctx, js_limit, "limit", 1));
    JS_SetPropertyStr(ctx, g, "used", JS_NewCFunction(ctx, js_used, "used", 0));
    JS_SetPropertyStr(ctx, g, "gc", JS_NewCFunction(ctx, js_gc, "gc", 0));
    JS_FreeValue(ctx, g);
    r = JS_Eval(ctx, script, strlen(script), "<oom-props-test>", 0);
    if (JS_IsException(r)) {
        JSValue e = JS_GetException(ctx);
        s = JS_ToCString(ctx, e);
        fprintf(stderr, "oom-props-test: %s\n", s ? s : "?");
        return 1;
    }
    s = JS_ToCString(ctx, r);
    assert(s && !strcmp(s, "ok"));
    JS_FreeCString(ctx, s);
    JS_FreeValue(ctx, r);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    printf("oom-props-test: ok\n");
    return 0;
}
