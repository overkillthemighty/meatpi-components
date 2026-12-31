/*
 * This file is part of the MeatPi components project.
 *
 * Copyright (C) 2022-2026 MeatPi Electronics.
 * Written by Ali Slim <ali@meatpi.com>
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Affero General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Affero General Public License for more details.
 *
 * You should have received a copy of the GNU Affero General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

/**
 * @file test_main.c
 * @brief Host suite for the vendored Berry VM's local changes: a script
 *        that defines or assigns a global with a builtin's name gets its
 *        own global, the const builtin table is never written, and a
 *        collection forced by a refused allocation frees the buffers of
 *        dead bytes.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>

#include "unity.h"
#include "berry.h"
#include "be_gc.h"
#include "be_vm.h"
#include "berry_port.h"

/* ---- the port: malloc in place of the device's PSRAM heap, with a meter -- */

/* Each block carries its size in front, so the port knows what is in use and
   can refuse a block past s_cap (0 = no cap), as the add-on engine does at an
   add-on's psram_kb. A refused block makes Berry collect with GC_ALLOC set. */
typedef struct
{
    size_t size;
    size_t pad;                         /* 16-byte alignment kept */
} blk_t;

static size_t s_used;
static size_t s_cap;
static unsigned s_refused;
static size_t s_refuse_once;            /* refuse the next block of this size, once */

void *berry_port_malloc(size_t size)
{
    if (s_cap != 0 && s_used + size > s_cap)
    {
        s_refused++;
        return NULL;
    }

    blk_t *b = malloc(sizeof(blk_t) + size);

    if (b == NULL)
    {
        return NULL;
    }

    b->size = size;
    s_used += size;
    return b + 1;
}

void berry_port_free(void *ptr)
{
    if (ptr != NULL)
    {
        blk_t *b = (blk_t *)ptr - 1;

        s_used -= b->size;
        free(b);
    }
}

void *berry_port_realloc(void *ptr, size_t size)
{
    if (ptr == NULL)
    {
        return berry_port_malloc(size);
    }

    blk_t *b = (blk_t *)ptr - 1;
    size_t old = b->size;

    if (s_refuse_once != 0 && size == s_refuse_once)
    {
        s_refuse_once = 0;
        s_refused++;
        return NULL;
    }

    if (s_cap != 0 && size > old && s_used + (size - old) > s_cap)
    {
        s_refused++;
        return NULL;
    }

    blk_t *n = realloc(b, sizeof(blk_t) + size);

    if (n == NULL)
    {
        return NULL;
    }

    n->size = size;
    s_used = s_used - old + size;
    return n + 1;
}

void berry_port_write(const char *buffer, size_t length)
{
    (void)buffer;
    (void)length;
}

/* ---- helpers --------------------------------------------------------------- */

static bvm *s_vm;

void setUp(void)
{
    s_cap = 0;
    s_refuse_once = 0;
    s_refused = 0;
    s_vm = be_vm_new();
}

void tearDown(void)
{
    s_cap = 0;
    be_vm_delete(s_vm);
    s_vm = NULL;
}

/* runs @p src as a script; its result: 0 when it ran */
static int run(const char *src)
{
    int r = be_loadstring(s_vm, src);

    if (r == 0)
    {
        r = be_pcall(s_vm, 0);
    }

    if (r != 0)
    {
        printf("berry: %s: %s\n",
               be_top(s_vm) >= 2 ? be_tostring(s_vm, -2) : "?",
               be_top(s_vm) >= 1 ? be_tostring(s_vm, -1) : "?");
    }

    be_pop(s_vm, be_top(s_vm));
    return r;
}

static bint gint(const char *name)
{
    be_getglobal(s_vm, name);
    TEST_ASSERT_TRUE_MESSAGE(be_isint(s_vm, -1), name);
    bint v = be_toint(s_vm, -1);
    be_pop(s_vm, 1);
    return v;
}

static bool gbool(const char *name)
{
    be_getglobal(s_vm, name);
    TEST_ASSERT_TRUE_MESSAGE(be_isbool(s_vm, -1), name);
    bool v = be_tobool(s_vm, -1);
    be_pop(s_vm, 1);
    return v;
}

/* ---- tests ----------------------------------------------------------------- */

/* the echo add-on's shape: a top-level `def open()` and a call to it */
static void test_def_with_a_builtin_name(void)
{
    TEST_ASSERT_EQUAL_INT(0, run("def open() return 42 end\n"
                                 "r = open()\n"));
    TEST_ASSERT_EQUAL_INT(42, gint("r"));
}

/* a closure made after the def calls the script's own function */
static void test_later_closure_sees_the_shadow(void)
{
    TEST_ASSERT_EQUAL_INT(0, run("def open() return 7 end\n"
                                 "def later() return open() end\n"
                                 "r = later()\n"));
    TEST_ASSERT_EQUAL_INT(7, gint("r"));
}

static void test_assign_and_var_with_builtin_names(void)
{
    TEST_ASSERT_EQUAL_INT(0, run("print = nil\n"
                                 "var map = 5\n"
                                 "size = 3\n"
                                 "a = (print == nil)\n"
                                 "b = map + size\n"));
    TEST_ASSERT_TRUE(gbool("a"));
    TEST_ASSERT_EQUAL_INT(8, gint("b"));
}

static void test_class_with_a_builtin_name(void)
{
    TEST_ASSERT_EQUAL_INT(0, run("class list var n def init() self.n = 9 end end\n"
                                 "r = list().n\n"));
    TEST_ASSERT_EQUAL_INT(9, gint("r"));
}

/* the builtins themselves are unchanged: other names still reach them, and
   a new VM sees them as before */
static void test_builtins_untouched(void)
{
    TEST_ASSERT_EQUAL_INT(0, run("def type() return 1 end\n"
                                 "print = nil\n"));
    be_vm_delete(s_vm);
    s_vm = be_vm_new();
    TEST_ASSERT_EQUAL_INT(0, run("a = (type(1) == 'int')\n"
                                 "b = (classname(map) == 'map')\n"
                                 "c = (size([1, 2]) == 2)\n"));
    TEST_ASSERT_TRUE(gbool("a"));
    TEST_ASSERT_TRUE(gbool("b"));
    TEST_ASSERT_TRUE(gbool("c"));
}

/* a read before the shadow gets the builtin, a read after gets the global */
static void test_read_before_and_after(void)
{
    TEST_ASSERT_EQUAL_INT(0, run("a = type(1)\n"
                                 "type = 5\n"
                                 "b = type\n"));
    be_getglobal(s_vm, "a");
    TEST_ASSERT_TRUE(be_isstring(s_vm, -1));
    TEST_ASSERT_EQUAL_STRING("int", be_tostring(s_vm, -1));
    be_pop(s_vm, 1);
    TEST_ASSERT_EQUAL_INT(5, gint("b"));
}

/* ---- a collection forced by a refused allocation -------------------------- */

/* be_gc.c's GC_ALLOC (private there): no destructor runs while it is set */
#define T_GC_ALLOC (1 << 2)

/* Buffers of 8, 24 and 12 bytes come from Berry's small-block pools, where
   the size freed picks the pool: a wrong size there would corrupt the heap.
   48 KB stay alive, so Berry's own next collection (at twice the live
   memory) is past a cap 24 KB above it: every collection in the churn below
   is forced by a refused block and runs no destructor. Before the fix the
   buffers of the dead bytes leaked at each one, and the churn ran out of
   memory within a few hundred rounds. */
static const char *KEEP =
    "keep = []\n"
    "for i: 0 .. 95 var b = bytes(-512) b[0] = i keep.push(b) end\n";

static const char *CHURN =
    "class sub : bytes end\n"
    "n = 0\n"
    "for i: 1 .. 4000\n"
    "  var b = bytes(300)\n"
    "  var s = sub(-200)\n"
    "  var t1 = bytes(-8) var t2 = bytes(-24) var t3 = bytes(4) t3.resize(12)\n"
    "  b.resize(400)\n"
    "  n += size(b) - 400\n"
    "end\n"
    "ok = true\n"
    "for i: 0 .. 95 if keep[i][0] != i || size(keep[i]) != 512 ok = false end end\n";

static void test_forced_collection_frees_dead_bytes(void)
{
    TEST_ASSERT_EQUAL_INT(0, run(KEEP));
    be_gc_collect(s_vm);
    size_t live = be_gc_memcount(s_vm);

    s_cap = s_used + 24 * 1024;
    TEST_ASSERT_EQUAL_INT(0, run(CHURN));
    TEST_ASSERT_TRUE_MESSAGE(s_refused > 10, "the cap forced collections");
    TEST_ASSERT_TRUE_MESSAGE(gbool("ok"), "the live bytes are intact");
    TEST_ASSERT_EQUAL_INT(0, gint("n"));

    /* once collected for good, the memory is back where it was */
    s_cap = 0;
    be_gc_collect(s_vm);
    size_t after = be_gc_memcount(s_vm);
    TEST_ASSERT_TRUE_MESSAGE(after < live + 2048, "no dead buffer left");
}

/* the same in a sandboxed VM, as every add-on runs in: there the GC runs
   bytes' own destructor only, and the forced collections free the rest */
static void test_forced_collection_frees_dead_bytes_sandboxed(void)
{
    s_vm->sandboxed = btrue;
    test_forced_collection_frees_dead_bytes();
}

/* the add-on engine deletes a VM with GC_ALLOC set (no destructor may run
   then): the deletion still frees every bytes buffer, live or dead */
static void test_deletion_without_destructors_frees_bytes(void)
{
    be_vm_delete(s_vm);
    size_t base = s_used;               /* what other tests left: none */

    s_vm = be_vm_new();
    TEST_ASSERT_EQUAL_INT(0, run(KEEP));
    TEST_ASSERT_EQUAL_INT(0, run("class sub : bytes end\n"
                                 "s = sub(-1000)\n"
                                 "for i: 1 .. 50 var d = bytes(-700) end\n"));
    s_vm->gc.status |= T_GC_ALLOC;
    be_vm_delete(s_vm);
    size_t left = s_used - base;

    s_vm = be_vm_new();                 /* first: tearDown deletes it */
    TEST_ASSERT_EQUAL_UINT(0, left);
}

/* a mapped bytes' memory is not the VM's: never freed by the collection */
static void test_forced_collection_leaves_mapped_bytes(void)
{
    static uint8_t area[64];

    memset(area, 0x5A, sizeof(area));
    be_pushcomptr(s_vm, area);
    be_setglobal(s_vm, "area");
    be_pop(s_vm, 1);
    TEST_ASSERT_EQUAL_INT(0, run(KEEP));
    TEST_ASSERT_EQUAL_INT(0, run("for i: 1 .. 200 var m = bytes(area, 64) end\n"));
    s_cap = s_used + 8 * 1024;
    TEST_ASSERT_EQUAL_INT(0, run("for i: 1 .. 2000 var m = bytes(area, 64)\n"
                                 "  var b = bytes(-300) end\n"));
    TEST_ASSERT_TRUE(s_refused > 0);
    TEST_ASSERT_EQUAL_HEX8(0x5A, area[0]);
}

/* ---- the C-stack guard (2026-12-30, be_cstack.c) -------------------------- */

/* The device's add-on task has 16 KB of stack; deep nesting overflowed it.
   Each deep case runs on a thread of its own with an 8 MB stack and the
   guard's floor 1 MB below the thread's first frame (ASan frames are large;
   the host's FreeRTOS main task is small and checks its own stack): nesting
   past the floor must raise, not crash, and the VM must go on. */
static int s_deep_rc;
static const char *s_deep_src;

static void *deep_thread(void *arg)
{
    (void)arg;
    berry_port_cstack_guard((const char *)__builtin_frame_address(0) - 1024 * 1024);
    s_deep_rc = run(s_deep_src);
    berry_port_cstack_guard(NULL);
    return NULL;
}

static int run_deep(const char *src)
{
    pthread_attr_t at;
    pthread_t th;

    s_deep_src = src;
    s_deep_rc = -12345;
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 8 * 1024 * 1024);
    TEST_ASSERT_EQUAL_INT(0, pthread_create(&th, &at, deep_thread, NULL));
    pthread_join(th, NULL);
    pthread_attr_destroy(&at);
    return s_deep_rc;
}

/* "<head><open * n><tail>" built in C (Berry has no string repeat) */
static char *nested(const char *head, const char *open, int n, const char *tail)
{
    size_t lh = strlen(head), lo = strlen(open), lt = strlen(tail);
    char *s = malloc(lh + lo * (size_t)n + lt + 1);
    char *p = s;

    memcpy(p, head, lh);
    p += lh;

    for (int i = 0; i < n; i++, p += lo)
    {
        memcpy(p, open, lo);
    }

    memcpy(p, tail, lt + 1);
    return s;
}

static void test_guard_json_load_deep(void)
{
    char *src = nested("import json\nx = json.load('", "[", 200000, "')\n");

    TEST_ASSERT_NOT_EQUAL_INT(-12345, run_deep(src));
    TEST_ASSERT_NOT_EQUAL_INT(0, s_deep_rc);
    free(src);
    TEST_ASSERT_EQUAL_INT(0, run("import json\ny = json.load('[[[1]]]')[0][0][0]\n"));
    TEST_ASSERT_EQUAL_INT(1, gint("y"));
}

static void test_guard_source_deep(void)
{
    char *src = nested("x = ", "(", 100000, "1");

    be_gc_collect(s_vm);
    size_t before = s_used;

    TEST_ASSERT_NOT_EQUAL_INT(-12345, run_deep(src));
    TEST_ASSERT_NOT_EQUAL_INT(0, s_deep_rc);
    free(src);
    /* the raise goes through the lexer's error path: its buffer is freed
       (2026-12-31, review of batch 1) */
    be_gc_collect(s_vm);
    TEST_ASSERT_LESS_OR_EQUAL_UINT(before + 256, s_used);
    TEST_ASSERT_EQUAL_INT(0, run("z = ((((2))))\n"));
    TEST_ASSERT_EQUAL_INT(2, gint("z"));
}

/* a tostring() that recurses through str(): native into Berry, every level */
static void test_guard_recursive_tostring(void)
{
    TEST_ASSERT_NOT_EQUAL_INT(0, run_deep(
        "class n var c def tostring() return str(self.c) end end\n"
        "var a = 1\n"
        "for i: 1 .. 200000 var b = n() b.c = a a = b end\n"
        "s = str(a)\n"));
    /* the GC still runs: no raise came out of a destructor (2026-12-31) */
    TEST_ASSERT_FALSE(be_gc_halted(s_vm));
    TEST_ASSERT_EQUAL_INT(0, run("ok = 1\n"));
}

/* below the floor nothing is refused, and with no guard nothing is checked */
static void test_guard_shallow_and_off(void)
{
    TEST_ASSERT_EQUAL_INT(0, run_deep(
        "import json\nd = size(json.load('[[[[[[[[[[1]]]]]]]]]]'))\n"));
    TEST_ASSERT_EQUAL_INT(1, gint("d"));
    TEST_ASSERT_EQUAL_INT(0, berry_port_cstack_low());
}

/* 2026-12-31: a new short string was linked into the table, then the table
   grew; a growth that is refused forces a collection, in which the new string
   (on no stack yet) was white and freed, and the caller got freed memory. The
   table's realloc is refused once exactly when the next string grows it. */
static void test_new_string_survives_table_growth_gc(void)
{
    char text[32];
    int n = 0;

    for (;;)
    {
        int size = s_vm->strtab.size;

        if (s_vm->strtab.count == size << 2)
        {
            s_refuse_once = (size_t)(size << 1) * sizeof(bstring *);
            break;
        }
        snprintf(text, sizeof(text), "fill_%d", n++);
        be_pushstring(s_vm, text);
        be_pop(s_vm, 1);                /* garbage: a collection frees it */
    }

    unsigned refused = s_refused;
    /* longer than a 32-byte pool slot: a freed one goes back to malloc, where
       ASan sees a read of it */
    static const char *NEW = "the_new_string_made_while_the_table_grows";

    be_pushstring(s_vm, NEW);
    TEST_ASSERT_EQUAL_UINT_MESSAGE(refused + 1, s_refused, "the growth was refused once");
    TEST_ASSERT_EQUAL_STRING(NEW, be_tostring(s_vm, -1));
    const bstring *first = var_tostr(s_vm->top - 1);
    be_pushstring(s_vm, NEW);           /* found in the table: the same string */
    TEST_ASSERT_EQUAL_STRING(NEW, be_tostring(s_vm, -1));
    TEST_ASSERT_TRUE_MESSAGE(first == var_tostr(s_vm->top - 1),
                             "one string in the table, not two");
    be_pop(s_vm, 2);
}

void app_main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_def_with_a_builtin_name);
    RUN_TEST(test_later_closure_sees_the_shadow);
    RUN_TEST(test_assign_and_var_with_builtin_names);
    RUN_TEST(test_class_with_a_builtin_name);
    RUN_TEST(test_builtins_untouched);
    RUN_TEST(test_read_before_and_after);
    RUN_TEST(test_forced_collection_frees_dead_bytes);
    RUN_TEST(test_forced_collection_frees_dead_bytes_sandboxed);
    RUN_TEST(test_deletion_without_destructors_frees_bytes);
    RUN_TEST(test_forced_collection_leaves_mapped_bytes);
    RUN_TEST(test_guard_json_load_deep);
    RUN_TEST(test_guard_source_deep);
    RUN_TEST(test_guard_recursive_tostring);
    RUN_TEST(test_guard_shallow_and_off);
    RUN_TEST(test_new_string_survives_table_growth_gc);
    UNITY_END();
}
