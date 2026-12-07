/* Object size (embedded-browser patch, docs/js/runtime-objects.md). With 32-bit NaN boxing the
   object's union stores its JSValue as two 32-bit words, so an object takes 40 bytes instead
   of 48 where uint64_t is 8-aligned (wasm32, riscv32); i686 already packs it. Checks the block
   each object gets, and that every class keeping a value in the object (Date, Number, String,
   Boolean, Symbol, BigInt, Error) still reads and writes it. Build like the other tests, e.g.
   for wasm32 with wasi-sdk:
     clang --target=wasm32-wasip1 -D_WASI_EMULATED_SIGNAL -DQJS_COMPACT_ARENA object-size-test.c \
        quickjs.c libregexp.c libunicode.c dtoa.c -lwasi-emulated-signal -o object-size-test.wasm */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "quickjs.h"

static const char *checks[] = {
    "new Date(5).getTime() === 5",
    "(() => { const d = new Date(5); d.setTime(7); return d.valueOf() === 7; })()",
    "new Number(3) + 1 === 4",
    "Object('ab').length === 2 && Object('ab')[1] === 'b'",
    "new String('xyz').valueOf() === 'xyz'",
    "new Boolean(false).valueOf() === false",
    "Object(Symbol.iterator).valueOf() === Symbol.iterator",
    "Object(1n) + 1n === 2n",
    "typeof new Error('x').stack === 'string'",
    "JSON.stringify([new Number(1), new String('s'), new Boolean(true)]) === '[1,\"s\",true]'",
};

int main(void)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    size_t usable, plain;
    JSValue o;
    unsigned i;

    for (i = 0; i < sizeof(checks) / sizeof(checks[0]); i++) {
        JSValue r = JS_Eval(ctx, checks[i], strlen(checks[i]), "<test>", 0);
        if (!JS_IsBool(r) || !JS_ToBool(ctx, r)) {
            fprintf(stderr, "object-size-test: failed: %s\n", checks[i]);
            return 1;
        }
        JS_FreeValue(ctx, r);
    }

    o = JS_NewObject(ctx);
    usable = js_malloc_usable_size_rt(rt, JS_VALUE_GET_PTR(o));
    JS_FreeValue(ctx, o);
    /* the size the block was asked for is below its usable size by at most one alignment
       step: compare with a plain 40-byte block from the same allocator */
    {
        void *b = js_malloc_rt(rt, 40);
        plain = js_malloc_usable_size_rt(rt, b);
        js_free_rt(rt, b);
    }
    fprintf(stderr, "object-size-test: object block %zu B, a 40-byte block %zu B (pointer %zu B)\n",
            usable, plain, sizeof(void *));
    if (sizeof(void *) == 4)
        assert(usable == plain);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    printf("object-size-test: ok\n");
    return 0;
}
