/* Compact arenas: block placement (embedded-browser patch). New blocks go to
   the fullest pages of their class, so pages left sparse by frees only lose
   blocks and go back to the embedder. Build with -DQJS_COMPACT_ARENA, also
   under -fsanitize=address with -DQJS_ARENA_ASAN (plain ASan bypasses the
   arenas, and the test then skips):
     cc -g -DQJS_COMPACT_ARENA arena-placement-test.c quickjs.c libregexp.c \
        libunicode.c dtoa.c -lm -o arena-placement-test */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "quickjs.h"

#define PAGE      JS_ARENA_PAGE_SIZE
#define MAX_PAGES 4096
#define SIZE      200  /* one size class (208 B) */
#define BLOCKS    4000 /* about 200 pages */

static void *held[MAX_PAGES];
static int n_held;

static void *page_alloc(void *opaque)
{
    void *p;
    (void)opaque;
    if (n_held == MAX_PAGES || posix_memalign(&p, PAGE, PAGE))
        return NULL;
    held[n_held++] = p;
    return p;
}

static void page_free(void *opaque, void *page)
{
    int i;
    (void)opaque;
    for (i = 0; i < n_held; i++) {
        if (held[i] == page) {
            held[i] = held[--n_held];
            free(page);
            return;
        }
    }
    assert(!"a page the runtime never got");
}

static int is_held(uintptr_t page)
{
    int i;
    for (i = 0; i < n_held; i++) {
        if ((uintptr_t)held[i] == page)
            return 1;
    }
    return 0;
}

static uintptr_t page_of(void *p)
{
    return (uintptr_t)p & ~(uintptr_t)(PAGE - 1);
}

static void *blk[BLOCKS];
static int run_start[BLOCKS], run_end[BLOCKS]; /* pages filled by this test alone */
static void *kept[BLOCKS], *fresh[BLOCKS];

int main(void)
{
    static const JSArenaPageFunctions pf = { page_alloc, page_free };
    JSRuntime *rt;
    int i, j, n_runs = 0, half, n_kept = 0, n_dense = 0;

    JS_SetArenaPageDefaults(&pf, NULL);
    rt = JS_NewRuntime();
    assert(rt);
    for (i = 0; i < BLOCKS; i++) {
        blk[i] = js_malloc_rt(rt, SIZE);
        assert(blk[i]);
    }
    if (!is_held(page_of(blk[0]))) {
        printf("arena placement: skipped (arenas bypassed)\n");
        goto done;
    }
    /* runs of blocks in one page, without the first and last run: the
       runtime's own blocks may share those pages */
    for (i = 0; i < BLOCKS; i = j) {
        for (j = i; j < BLOCKS && page_of(blk[j]) == page_of(blk[i]); j++)
            ;
        if (i > 0 && j < BLOCKS) {
            run_start[n_runs] = i;
            run_end[n_runs++] = j;
        }
    }
    assert(n_runs >= 20);
    half = n_runs / 2;

    /* the second half of the pages loses one block each (dense), first; the
       first half all blocks but one (sparse), last, so that a list of pages
       with room in free order has the sparse ones in front */
    for (j = half; j < n_runs; j++) {
        i = run_start[j];
        js_free_rt(rt, blk[i]);
        blk[i] = NULL;
        n_dense++;
    }
    for (j = 0; j < half; j++) {
        kept[n_kept++] = blk[run_start[j]];
        for (i = run_start[j]; i < run_end[j]; i++) {
            if (i > run_start[j])
                js_free_rt(rt, blk[i]);
            blk[i] = NULL;
        }
    }

    /* as many new blocks as the dense pages have room for: they go there */
    for (i = 0; i < n_dense; i++) {
        fresh[i] = js_malloc_rt(rt, SIZE);
        assert(fresh[i]);
    }
    /* the sparse pages' last blocks go, and every sparse page with them */
    for (i = 0; i < n_kept; i++)
        js_free_rt(rt, kept[i]);
    for (i = 0; i < n_kept; i++) {
        if (is_held(page_of(kept[i]))) {
            fprintf(stderr, "arena placement: sparse page %d of %d still held\n",
                    i, n_kept);
            return 1;
        }
    }
    printf("arena placement: %d sparse pages returned, %d dense pages refilled\n",
           n_kept, n_dense);
    for (i = 0; i < n_dense; i++)
        js_free_rt(rt, fresh[i]);
done:
    for (i = 0; i < BLOCKS; i++)
        js_free_rt(rt, blk[i]);
    JS_FreeRuntime(rt);
    assert(n_held == 0);
    JS_SetArenaPageDefaults(NULL, NULL);
    return 0;
}
