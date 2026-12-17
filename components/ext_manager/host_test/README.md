# ext_manager host test

Unity tests of the pack table (`ext_manager_table.c`, pure) and of the
section reader (`ext_manager.c`) on the linux target. Three test packs
(`main/test_packs.c`, each hook writing to a trace) and the two example
packs (`../example_pack/components/`) declare `WICAN_EXTENSION`
descriptors in the one section; the suite runs main's five calls and
reads the trace. The component is linked `WHOLE_ARCHIVE`: the packs'
files are referenced by nothing, which is the case the firmware's
`-u` link option covers.

Run:

```
.\test.ps1 host ext_manager
```

or by hand:

```
idf.py --preview set-target linux
idf.py build
./build/ext_manager_host_test.elf
```

Expected output (the tail):

```
./main/test_main.c:...:test_build_sorts_by_order_then_name:PASS
./main/test_main.c:...:test_build_leaves_out_empty_and_nameless:PASS
./main/test_main.c:...:test_build_keeps_the_first_of_a_name:PASS
./main/test_main.c:...:test_build_is_bounded:PASS
./main/test_main.c:...:test_run_in_order_and_stop_in_reverse:PASS
./main/test_main.c:...:test_failed_pack_gets_no_further_call:PASS
./main/test_main.c:...:test_has_and_phase_names:PASS
./main/test_main.c:...:test_section_holds_every_pack_in_order:PASS
./main/test_main.c:...:test_boot_sequence_through_the_main_hooks:PASS

-----------------------
9 Tests 0 Failures 0 Ignored
OK
```
