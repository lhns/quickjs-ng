/* Values that share an existing atom's string (embedded-browser patch, docs/js/runtime-strings.md,
   design 2). A JSON string and a string from JS_NewStringLen that equal a string atom are that
   atom's string, not a copy: checks the bytes each keeps, that the atom lives exactly as long
   as its last value or atom reference, that such a value works as a property key, and that
   appending to a value that alone holds an atom's string does not change the atom. Build like
   the other tests, e.g. with -DQJS_COMPACT_ARENA -DQJS_LAZY_FUNCTIONS:
     cc -g -DQJS_COMPACT_ARENA string-atom-test.c quickjs.c libregexp.c libunicode.c dtoa.c \
        -lm -o string-atom-test */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "quickjs.h"

#define N 4000

static JSMemoryUsage usage(JSRuntime *rt)
{
    JSMemoryUsage mu;
    JS_RunGC(rt);
    JS_ComputeMemoryUsage(rt, &mu);
    return mu;
}

static void eval_ok(JSContext *ctx, const char *src, const char *expect)
{
    JSValue v = JS_Eval(ctx, src, strlen(src), "<test>", JS_EVAL_TYPE_GLOBAL);
    const char *s;
    if (JS_IsException(v)) {
        JSValue e = JS_GetException(ctx);
        s = JS_ToCString(ctx, e);
        fprintf(stderr, "exception: %s\n", s);
        exit(1);
    }
    s = JS_ToCString(ctx, v);
    if (strcmp(s, expect)) {
        fprintf(stderr, "%s\ngave \"%s\", expected \"%s\"\n", src, s, expect);
        exit(1);
    }
    JS_FreeCString(ctx, s);
    JS_FreeValue(ctx, v);
}

/* bytes per element of an array of N strings "k0000".., from JSON or from JS_NewStringLen,
   less the same array of numbers */
static int64_t per_string(JSRuntime *rt, JSContext *ctx, int from_json)
{
    char *json = malloc(N * 16 + 16), *w;
    int64_t before, base = 0;
    JSValue v;
    int i;
    for (int pass = 0; pass < 2; pass++) {
        w = json;
        *w++ = '[';
        for (i = 0; i < N; i++)
            w += sprintf(w, pass ? "%s\"k%04d\"" : "%s%d", i ? "," : "", i);
        *w++ = ']';
        *w = 0;
        before = usage(rt).malloc_size;
        if (from_json) {
            v = JS_ParseJSON(ctx, json, w - json, "<test>");
        } else {
            v = JS_NewArray(ctx);
            for (i = 0; i < N; i++) {
                char k[8];
                snprintf(k, sizeof k, "k%04d", i);
                JS_SetPropertyUint32(ctx, v, i, pass ? JS_NewStringLen(ctx, k, 5) : JS_NewInt32(ctx, i));
            }
        }
        assert(!JS_IsException(v));
        if (pass == 0)
            base = usage(rt).malloc_size - before;
        else
            base = (usage(rt).malloc_size - before - base) / N;
        JS_FreeValue(ctx, v);
    }
    free(json);
    return base;
}

int main(void)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    JSAtom keys[N];
    int64_t per_json, per_new, atoms0;
    JSValue a, b;
    int i;

    /* a value equal to a string atom costs no block while the atom lives */
    for (i = 0; i < N; i++) {
        char k[8];
        snprintf(k, sizeof k, "k%04d", i);
        keys[i] = JS_NewAtom(ctx, k);
    }
    per_json = per_string(rt, ctx, 1);
    per_new = per_string(rt, ctx, 0);
    fprintf(stderr, "string-atom-test: %lld (JSON) and %lld (JS_NewStringLen) bytes per string equal to an atom\n",
            (long long)per_json, (long long)per_new);
    assert(per_json <= 4 && per_new <= 4);
    for (i = 0; i < N; i++)
        JS_FreeAtom(ctx, keys[i]);

    /* the shared value keeps the atom, and the atom goes with the last reference */
    atoms0 = usage(rt).atom_count;
    keys[0] = JS_NewAtom(ctx, "fresh-key");
    assert(usage(rt).atom_count == atoms0 + 1);
    a = JS_ParseJSON(ctx, "\"fresh-key\"", 11, "<test>");
    b = JS_NewStringLen(ctx, "fresh-key", 9);
    JS_FreeAtom(ctx, keys[0]);
    assert(usage(rt).atom_count == atoms0 + 1);
    {
        const char *s = JS_ToCString(ctx, a);
        assert(!strcmp(s, "fresh-key"));
        JS_FreeCString(ctx, s);
    }
    JS_FreeValue(ctx, a);
    assert(usage(rt).atom_count == atoms0 + 1);
    JS_FreeValue(ctx, b);
    assert(usage(rt).atom_count == atoms0);
    /* no atom is made for a string that has none */
    a = JS_ParseJSON(ctx, "[\"no-atom-1\",\"no-atom-2\"]", 25, "<test>");
    b = JS_NewStringLen(ctx, "no-atom-3", 9);
    assert(usage(rt).atom_count == atoms0);
    JS_FreeValue(ctx, a);
    JS_FreeValue(ctx, b);

    /* contents and use as a key, and as a value equal to a constant atom */
    eval_ok(ctx, "var o = { alpha: 1, length: 2 }; var v = JSON.parse('[\"alpha\",\"length\",\"zeta\"]');"
                 "[o[v[0]], o[v[1]], v[0] === 'alpha', v[1] + v[0], v.join('|'), typeof v[2]].join(',')",
            "1,2,true,lengthalpha,alpha|length|zeta,string");

    /* appending to the sole holder of an atom's string leaves the atom as it was: the new
       string is found by its contents, as a property key and as an atom */
    eval_ok(ctx,
            "var bad = [];"
            "for (var n = 1; n < 40; n++) {"
            "  var name = 'q'.repeat(n);"
            "  var f = new Function('var o = {}; o[\"' + name.slice(1) + '\" + \"q\"] = 1; return JSON.parse(\\'\"' + name + '\"\\');');"
            "  var g = new Function('var o = {}; o[\"' + name.slice(1) + '\" + \"q\"] = 1; return Object.keys(o)[0];');"
            "  for (var h of [f, g]) {"
            "    var s = h() + 'z';"
            "    var p = new Function('return { ' + name + 'z: 1 };')();"
            "    if (p[s] !== 1 || !(s in p)) bad.push(n);"
            "  }"
            "}"
            "bad.join(',')",
            "");

    /* the other places that take a string over: a symbol made from a shared value copies it
       (the atom stays a string atom), a slice of an atom's string keeps the atom alive and
       becomes a key of its own, and a shared value survives its atom's last other reference */
    eval_ok(ctx,
            "var out = [];"
            "var o = { alpha: 1 };"
            "var a = JSON.parse('\"alpha\"');"
            "var y = Symbol(a); var z = Symbol.for(a);"
            "out.push(y.description, z === Symbol.for('alpha'), o[a], a in o, typeof a);"
            "var long = 'k'.repeat(1500) + 'tail';"
            "var mk = new Function('return { ' + long + ': 7 };');"
            "var sl = (function () { var t = mk(); var k = Object.keys(t)[0]; return k.substring(0, 1504 - 4); })();"
            "var q = {}; q[sl] = 8; out.push(sl.length, q['k'.repeat(1500)], Object.keys(q)[0] === sl);"
            "var held = (function () { var t = JSON.parse('{\"once\":1}'); return JSON.parse('[\"once\"]')[0]; })();"
            "out.push(held, held + '!', ({ once: 2 })[held]);"
            "out.join(',')",
            "alpha,true,1,true,string,1500,8,true,once,once!,2");

    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    printf("string-atom-test: ok\n");
    return 0;
}
