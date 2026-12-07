/* Lazy function bodies: a function is a stub plus a record (embedded-browser patch, ADR 0025).
   Evicts records and reads them again; checks that what the stub keeps (closure creation,
   names, lengths) never needs the record, that what the record holds (positions, source,
   code) comes back, and that template objects and nested functions keep their identity
   (docs/js/code-to-store.md section 2). Build like lazy-pin-test.c:
     cc -g -DQJS_LAZY_FUNCTIONS -DQJS_LAZY_FORCE -fsanitize=address,undefined \
        lazy-record-test.c quickjs.c libregexp.c libunicode.c dtoa.c -lm -o lazy-record-test
   and again with -DQJS_LAZY_STRESS (every idle body evicted at each GC and interrupt poll). */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "quickjs.h"

static JSValue js_evict(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    return JS_NewInt32(ctx, JS_EvictFunctionBodies(JS_GetRuntime(ctx), JS_EVICT_ALL));
}

static JSValue js_loads(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    JSLazyStats st;
    JS_GetLazyStats(JS_GetRuntime(ctx), &st);
    return JS_NewInt64(ctx, (int64_t)st.loads);
}

static JSValue js_atoms(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    JSMemoryUsage mu;
    JS_ComputeMemoryUsage(JS_GetRuntime(ctx), &mu);
    return JS_NewInt64(ctx, mu.atom_count);
}

static JSValue js_used(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    JSMemoryUsage mu;
    JS_ComputeMemoryUsage(JS_GetRuntime(ctx), &mu);
    return JS_NewInt64(ctx, mu.malloc_size);
}

static JSValue js_limit(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    int64_t n;
    if (JS_ToInt64(ctx, &n, argv[0]))
        return JS_EXCEPTION;
    JS_SetMemoryLimit(JS_GetRuntime(ctx), n);
    return JS_UNDEFINED;
}

static JSValue js_gc(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
{
    JS_RunGC(JS_GetRuntime(ctx));
    return JS_UNDEFINED;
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

/* 600 chars: a slice this long of a wide string stays wide (over JS_STRING_SLICE_LEN_MAX) */
#define ZQ10 "zqzqzqzqzq"
#define ZQ60 ZQ10 ZQ10 ZQ10 ZQ10 ZQ10 ZQ10
#define ZQ600 ZQ60 ZQ60 ZQ60 ZQ60 ZQ60 ZQ60 ZQ60 ZQ60 ZQ60 ZQ60
#define ZQ6000 ZQ600 ZQ600 ZQ600 ZQ600 ZQ600 ZQ600 ZQ600 ZQ600 ZQ600 ZQ600

/* Every test function is padded past the 64-byte "read at once" size. */
static const char tests[] =
    "function assert(c, m) { if (!c) throw new Error('assertion failed: ' + m); }\n"
    "function eq(a, b, m) { if (a !== b) throw new Error(m + ': ' + a + ' !== ' + b); }\n"
    "function tag(s) { var pad = [1, 2, 3, 4, 5, 6, 7, 8].length; return pad && s; }\n"
    /* 1. a template object is the same object after its function's record went */
    "function site() { var pad = [1, 2, 3, 4, 5, 6, 7, 8].length; return tag`a${pad}b`; }\n"
    "var first = site(); var l0 = loads(); evict(); eq(site(), first, 'template identity');\n"
    "assert(stressed || loads() > l0, 'the record was read again');\n"
    /* 2. a template whose only other reference is a WeakMap key */
    "function wsite() { var pad = [1, 2, 3, 4, 5, 6, 7, 8].length; return tag`w${pad}`; }\n"
    "var wm = new WeakMap(); wm.set(wsite(), 1); evict(); gc(); evict();\n"
    "assert(wm.has(wsite()), 'a weakly held template keeps its identity');\n"
    /* 3. a closure made before an eviction and one made after return the same template */
    "function outer() { var pad = [1, 2, 3, 4, 5, 6, 7, 8].length;\n"
    "  return function inner() { var p2 = [1, 2, 3, 4, 5, 6, 7, 8].length; return tag`c${pad + p2}`; }; }\n"
    "var a = outer(); var ta = a(); evict(); gc(); var b = outer();\n"
    "eq(b(), ta, 'closure made after'); eq(a(), ta, 'closure made before');\n"
    /* 4. an inner function with no closure left whose template the page holds */
    "function outer2() { var pad = [1, 2, 3, 4, 5, 6, 7, 8].length;\n"
    "  function inner2() { var p2 = [1, 2, 3, 4, 5, 6, 7, 8].length; return tag`r${pad + p2}`; }\n"
    "  return inner2(); }\n"
    "var held = outer2(); evict(); gc(); evict(); eq(outer2(), held, 'nested template held by the page');\n"
    /* 6. a page cannot mark a template it does not hold: no private field on a frozen array */
    "class Base { constructor(o) { return o; } }\n"
    "class Stamp extends Base { #x = 1; static has(o) { return #x in o; } }\n"
    "var threw = false; try { new Stamp(first); } catch (e) { threw = e instanceof TypeError; }\n"
    "assert(threw, 'a private field on a template throws'); assert(!Stamp.has(first), 'not stamped');\n"
    /* the stub alone: names, lengths, closures and classes need no record */
    "function named(x, y, z) { var pad = [1, 2, 3, 4, 5, 6, 7, 8].length; return x + y + z + pad; }\n"
    "class K { constructor(v) { var pad = [1, 2, 3, 4, 5, 6, 7, 8].length; this.v = v + pad; }\n"
    "  m(a, b) { var pad = [1, 2, 3, 4, 5, 6, 7, 8].length; return this.v + a + b + pad; } }\n"
    "function mk(k) { var pad = [1, 2, 3, 4, 5, 6, 7, 8].length; return (q) => k + q + pad; }\n"
    "evict(); var l1 = loads(), sv = named.name + named.length + K.prototype.m.length;\n"
    "var c1 = mk(1), cv = c1.length + c1.name, l2 = loads();\n"
    "eq(sv, 'named32', 'stub fields'); eq(cv, '1', 'arrow made from an evicted parent body');\n"
    "assert(stressed || l2 === l1 + 1, 'only mk was read: ' + (l2 - l1));\n"
    "eq(new K(1).m(2, 3), 22, 'class'); eq(c1(2), 11, 'arrow'); eq(named(1, 2, 3), 14, 'call');\n"
    /* the record: positions come back with it */
    "function where() {\n"
    "  var pad = [1, 2, 3, 4, 5, 6, 7, 8].length; return pad; }\n"
    "where(); var line = where.lineNumber, col = where.columnNumber; evict();\n"
    "eq(where.lineNumber, line, 'lineNumber'); eq(where.columnNumber, col, 'columnNumber');\n"
    "eq(where.fileName, 'record.js', 'fileName'); evict();\n"
    "function thrower() { var pad = [1, 2, 3, 4, 5, 6, 7, 8].length; throw new Error('x' + pad); }\n"
    "thrower.length; evict(); var st = ''; try { thrower(); } catch (e) { st = e.stack; }\n"
    "assert(st.indexOf('thrower (record.js:') >= 0, 'stack position: ' + st);\n"
    /* generators and async functions read their record at start, resume into it */
    "function* g() { var pad = [1, 2, 3, 4, 5, 6, 7, 8].length; var x = yield pad; return x + 1; }\n"
    "evict(); var it = g(); eq(it.next().value, 8, 'generator'); evict(); eq(it.next(4).value, 5, 'resumed');\n"
    /* many nested pool entries of every kind, skipped one by one on a reload */
    "function pool() { var pad = [1, 2, 3, 4, 5, 6, 7, 8].length;\n"
    "  var s = 'str' + pad, n = 1.5 + pad, big = 12345678901234567890n, re = /x+/g;\n"
    "  var f1 = function () { return tag`p1${pad}`; }, f2 = () => tag`p2${pad}`;\n"
    "  return [s, n, String(big), re.source, f1(), f2(), tag`p3${pad}`]; }\n"
    "var p1 = pool(); evict(); var p2 = pool();\n"
    "eq(p2.slice(0, 4).join(','), 'str8,9.5,12345678901234567890,x+', 'pool values');\n"
    "eq(p2[6], p1[6], 'own template kept');\n"
    /* with the atoms in the record (QJS_LAZY_RECORD_ATOMS), names only an evicted body uses
       are freed with it and interned again when it is read */
    "function uniq() { var pad = [1, 2, 3, 4, 5, 6, 7, 8].length, o = {};\n"
    "  o.zqOnlyInUniqA = pad; o.zqOnlyInUniqB = pad; return o.zqOnlyInUniqA + o.zqOnlyInUniqB; }\n"
    "eq(uniq(), 16, 'uniq'); var a1 = atoms(); evict(); gc(); var a2 = atoms();\n"
    "assert(stressed || (record_atoms ? a2 <= a1 - 2 : a2 === a1), 'atoms ' + a1 + ' -> ' + a2);\n"
    "eq(uniq(), 16, 'uniq read again');\n"
    /* a name the page made as a wide string of 8-bit chars is the same atom when read again
       (a regexp's source keeps its pattern's width; a slice as a key would leak its parent) */
    "var wkey = new RegExp(('\\u0100' + 'zq'.repeat(300)).slice(1)).source, wo = {}; wo[wkey] = 7;\n"
    "function wide(o) { var pad = [1, 2, 3, 4, 5, 6, 7, 8].length; return o." ZQ600 " + pad; }\n"
    "eq(wide(wo), 15, 'wide'); evict(); gc(); eq(wide(wo), 15, 'wide name read again');\n"
    /* atom tables around the reader's 64 on the stack: 40 to 80 names of their own each */
    "for (var n = 40; n <= 80; n++) {\n"
    "  var src = 'function many' + n + '() { var pad = [1, 2, 3, 4, 5, 6, 7, 8].length, o = {};';\n"
    "  for (var j = 0; j < n; j++) src += ' o.zqm' + n + '_' + j + ' = pad;';\n"
    "  (0, eval)(src + ' return Object.keys(o).length + pad; }'); }\n"
    "for (var n = 40; n <= 80; n++) eq(globalThis['many' + n](), n + 8, 'many' + n);\n"
    "var lm = loads(); evict(); gc();\n"
    "for (var n = 40; n <= 80; n++) eq(globalThis['many' + n](), n + 8, 'many read again ' + n);\n"
    "assert(stressed || loads() >= lm + 41, 'the many were read again');\n"
    /* a read that runs out of memory throws, at whichever allocation fails (a 6000-char name
       is the largest): an InternalError, or null when even that does not fit */
    "function oomer() { var pad = [1, 2, 3, 4, 5, 6, 7, 8].length, o = {};\n"
    "  o." ZQ6000 " = pad; return o." ZQ6000 "; }\n"
    "eq(oomer(), 8, 'oomer'); var failed = 0;\n"
    "for (var k = 0; k < 96; k++) { evict(); gc(); var r, base = used(); limit(base + k * 256);\n"
    "  try { r = oomer(); } catch (e) { r = e; } limit(0);\n"
    "  assert(r === 8 || r === null || r instanceof InternalError,'a failed read throws: ' + r); if (r !== 8) failed++; }\n"
    "assert(stressed || failed > 0, 'the limit failed some reads'); eq(oomer(), 8, 'oomer after');\n"
    "'ok';\n";

int main(void)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    JSValue g = JS_GetGlobalObject(ctx);
    JS_SetPropertyStr(ctx, g, "evict", JS_NewCFunction(ctx, js_evict, "evict", 0));
    JS_SetPropertyStr(ctx, g, "loads", JS_NewCFunction(ctx, js_loads, "loads", 0));
    JS_SetPropertyStr(ctx, g, "gc", JS_NewCFunction(ctx, js_gc, "gc", 0));
    JS_SetPropertyStr(ctx, g, "atoms", JS_NewCFunction(ctx, js_atoms, "atoms", 0));
    JS_SetPropertyStr(ctx, g, "used", JS_NewCFunction(ctx, js_used, "used", 0));
    JS_SetPropertyStr(ctx, g, "limit", JS_NewCFunction(ctx, js_limit, "limit", 1));
#ifdef QJS_LAZY_RECORD_ATOMS
    JS_SetPropertyStr(ctx, g, "record_atoms", JS_TRUE);
#else
    JS_SetPropertyStr(ctx, g, "record_atoms", JS_FALSE);
#endif
#ifdef QJS_LAZY_STRESS
    JS_SetPropertyStr(ctx, g, "stressed", JS_TRUE);
#else
    JS_SetPropertyStr(ctx, g, "stressed", JS_FALSE);
#endif
    JS_FreeValue(ctx, g);
    check_exception(ctx, JS_Eval(ctx, tests, strlen(tests), "record.js", JS_EVAL_TYPE_GLOBAL));
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    printf("lazy-record-test: ok\n");
    return 0;
}
