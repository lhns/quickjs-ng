/* Appending to an atom's string (embedded-browser patch, docs/js/runtime-strings.md).
   A value can hold an atom's string (Object.keys and other JS_AtomToString results). Once the
   value is its only holder, `s + 'z'` concatenated in place into the atom's block: the atom
   kept its old hash with new contents, and an equal string found a different atom, so `p[s]`
   missed a property named by the same text. Build like the other tests, e.g.:
     cc -g -DQJS_COMPACT_ARENA atom-concat-test.c quickjs.c libregexp.c libunicode.c dtoa.c \
        -lm -o atom-concat-test */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "quickjs.h"

static const char src[] =
    "var bad = [];"
    "for (var n = 1; n < 40; n++) {"
    "  var name = 'q'.repeat(n);"
    /* the key is made at run time, so only the object holds its atom; Object.keys hands out
       the atom's string, and returning it frees the object */
    "  var key = new Function('var o = {}; o[\"' + name.slice(1) + '\" + \"q\"] = 1; return Object.keys(o)[0];');"
    "  var s = key() + 'z';"
    "  var p = new Function('return { ' + name + 'z: 1 };')();"
    "  if (s !== name + 'z' || p[s] !== 1 || !(s in p) || Object.keys(p)[0] !== s) bad.push(n);"
    "}"
    "bad.join(',')";

int main(void)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    JSValue v = JS_Eval(ctx, src, strlen(src), "<test>", JS_EVAL_TYPE_GLOBAL);
    const char *s;
    assert(!JS_IsException(v));
    s = JS_ToCString(ctx, v);
    if (*s) {
        fprintf(stderr, "atom-concat-test: a key appended to misses its property for lengths %s\n", s);
        return 1;
    }
    JS_FreeCString(ctx, s);
    JS_FreeValue(ctx, v);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    printf("atom-concat-test: ok\n");
    return 0;
}
