# berry: vendored Berry VM

Vendored 2026-07-07 from **github.com/berry-lang/berry** commit
`bd9c93b65dfadddc27e3203fc04e60e986a0fa5f` (MIT). Berry is a tiny
embedded scripting language (the Tasmota scripting engine). Sole
consumer: `script_engine` (WiCAN's UDS/automation scripting). Design +
bindings: `components/uds_manager/TASK_uds_manager.md` §5 and
`components/event_manager/SCRIPTING.md`.

## Local changes (this repo)

1. **coc codegen pre-generated + vendored.** Berry's build normally
   runs `tools/coc/coc` (a python "constant object compiler") to
   generate `generate/*.h`. Those 23 headers were generated ONCE
   (`python tools/coc/coc -o generate src -c default/berry_conf.h`) and
   committed, so the IDF build needs no build-time python codegen. If
   `berry_conf.h` or the core sources change, regenerate.
2. **berry_conf.h (default/):** `BE_EXPLICIT_MALLOC/REALLOC/FREE` →
   `berry_port_malloc/realloc/free` (PSRAM via heap_caps, the VM heap
   and working set live in PSRAM, internal RAM is scarce);
   `BE_USE_FILE_SYSTEM = 0` and `BE_USE_OS_MODULE = 0` (scripts use our
   bindings, not VFS/POSIX: avoids the file/dir dependency).
3. **be_port.c (default/):** `be_writebuffer` patched to route script
   output through `berry_port_write` (capture sink for /api/scripts +
   the log) instead of stdout. The file's `be_fopen/fread/fwrite/
   fclose` are KEPT: Berry's core (be_bytecode/be_exec/be_debug)
   references them regardless of the fs module.
4. **berry_esp_port.c (NEW):** the ESP glue, PSRAM allocator funcs +
   `berry_port_write` (capture + line-buffered log) + a settable
   capture sink (`berry_port_set_capture`) + the heap hook (item 5).
5. **2026-12-16, for the add-on engine (`addon_manager`):**
   `BE_VM_OBSERVABILITY_SAMPLING` 20 → 13 in `berry_conf.h` (the
   observability hook every 4096 instructions instead of every ~500k; it
   is a mask test per instruction either way, and no generated header
   depends on it); `be_fopen` in `be_port.c` returns NULL (no script
   opens a file: an `import` of an unknown module or
   `compile(..., "file")` would otherwise open /data from the VM's PSRAM
   stack, which aborts); a heap hook in `berry_esp_port.c`,
   `berry_port_set_heap_hook()` in the new `include/berry_port.h`.
6. **2026-12-18, a store to a builtin's name:** the builtins are a const
   table in flash (`generate/be_fixed_m_builtin.h`), and upstream's
   compiler turns a top-level `def open()`, `print = nil`, `var map = 1`
   or `class list` into a `SETGBL` on the builtin's own slot. On the
   device that write to flash is a cache error ("Dbus write to cache
   rejected") that resets the chip. `be_code.c` now gives such a store a
   new global of the same name (`gbl_store_idx`), which shadows the
   builtin from then on, as upstream behaves when the table is in RAM;
   `be_vm.c`'s `SETGBL` raises `internal_error` instead of writing below
   the builtin count. Host suite: `host_test/`.
7. **CMakeLists.txt (NEW):** IDF component; compiles `src/*.c` +
   `default/{be_port,be_modtab}.c` + `berry_esp_port.c`; includes
   `src`, `default`, `include`, `generate`. Third-party -Werror
   relaxations.

8. **2026-12-30, a C-stack guard (stability review):** Berry bounds its
   value stack, not the C stack, and recurses in C where source or data
   nests. On the device's 12 and 16 KB task stacks, `json.load` of deep
   brackets, a recursive `tostring()` or deeply nested source overflowed
   the stack and reset the chip. New `src/be_cstack.c` / `src/be_cstack.h`:
   a task names its floor with `berry_port_cstack_guard()` (in
   `include/berry_port.h`); `BE_CSTACK_CHECK` in `be_dofunc` (`be_vm.c`),
   `sub_expr` and `block` (`be_parser.c`), and the JSON parser and dumper
   (`be_jsonlib.c`) raise `runtime_error: nesting too deep for the stack`
   below it. Host builds keep one floor per thread. Host suite: four tests.

9. **2026-12-31, memory safety under a full heap (found by the alpicool
   add-on in the PC harness, near its PSRAM cap):**
   - `be_string.c` `newshortstr`: the table grew after the new string was
     linked; a refused growth forces a collection in which the new string,
     on no stack yet, was freed, and the caller (`string.format`, `str()`)
     read freed memory. The table now grows before the string is made.
     Host test `test_new_string_survives_table_growth_gc` (refuses that one
     realloc).
   - `be_string.c` `resize` / `be_gcstrtab`: a collection forced inside
     `resize()`'s realloc could shrink the same table under it; a
     `resizing` flag in `struct bstringtable` (`be_vm.h`) leaves the size
     alone then (strings are still freed). `be_gcstrtab` no longer shrinks
     the table at all (only the debug-build resize stays): a shrink inside
     a collection could fail the same way.
   - `be_list.c` `be_list_new`: `data` and `capacity` are set before the
     first allocation, so a collection forced by it sees an empty list.
   - `be_func.c` `init_upvals`: a native closure's upvalue slots are set to
     NULL before they are allocated (a collection marked garbage pointers);
     `be_gc.c` `free_ntvclos` skips NULL slots.

 and the host tools/tests/examples are
NOT vendored (only the embeddable VM + our port).
