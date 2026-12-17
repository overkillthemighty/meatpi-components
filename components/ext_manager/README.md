# ext_manager

## Summary

The boot hooks of the optional component packs in a build. A pack is a
component in a sibling repository `meatpi-components-<suffix>` cloned
beside `meatpi-components`: the firmware's root `CMakeLists.txt` adds
every such `components/` directory to the build by itself. Until
2026-12-16 a pack replaced this whole component with its own copy, so a
build could carry one pack; now each pack component **registers** a
descriptor and any number of packs share the build.

A pack declares its hooks in one of its source files:

```c
#include "ext_manager.h"

WICAN_EXTENSION(my_pack, 100,
                .init = my_pack_init,
                .start = my_pack_start,
                .stop = my_pack_stop);
```

and keeps the descriptor in the image with one line in its
`CMakeLists.txt`, after `idf_component_register()`:

```cmake
ext_manager_register_extension(my_pack)
```

That line matters: an object file that nothing in the firmware references
is left in its archive by the linker, and a pack that only registers
itself is exactly such a file. The function (`project_include.cmake`)
adds `-u wican_ext_my_pack` to the link, and the linker fragment
(`linker.lf`) keeps the `.wican_ext` section and places it between
`_wican_ext_start` and `_wican_ext_end` in flash.

ext_manager reads the section once, drops what it cannot run (a
descriptor without a name, a second pack with a name already taken, the
packs past `EXT_MANAGER_MAX` that would run last: each with an E line), sorts the rest by
`order` (lower first; the name breaks a tie, so the order never depends
on the link) and calls each phase's hooks from main:

| main calls | when | the packs' hooks |
|---|---|---|
| `ext_manager_init()` | after the core managers' `*_init`: settings can still register, nothing is started | every `init_early`, then every `init` |
| `ext_manager_init_late()` | after every component's init, right before `settings_manager_start` (2026-12-17; right after `event_manager_init` before): the firmware's own sources, actions, values and statuses are registered, so a pack sees what is free and which names are taken | `init_late`: sources, actions, values, statuses, settings, HTTP routes |
| `ext_manager_start()` | after `can_manager_start`, before `bridge_manager` pulls its endpoints | `start` |
| `ext_manager_start_late()` | right before `event_manager_start`: USB, the console and the filesystem are up | `start_late` |
| `ext_manager_stop()` | the ordered shutdown before sleep, after `uds_manager_stop`, before `can_manager_stop` | every `on_sleep` (all packs still up), then every `stop` in reverse order |
| `esp_restart()` | through one shutdown handler, registered only when a pack has the hook | `on_restart` |

`init_early` runs before any pack's `init`, not before the firmware's own
components: main has no earlier hook.

A pack whose `init_early`, `init` or `init_late` returns an error gets no
further call (no later init, no start, no stop) and an E line names it;
every other pack carries on and boot completes. A failed `start`,
`start_late` or `stop` is a W line.

**A pack that still replaces ext_manager** (the way before 2026-12-16)
keeps working once its copy adds `ext_manager_init_late()` and
`ext_manager_start_late()` (empty is fine); main calls both. Moving it to
`WICAN_EXTENSION` lets it share the build with other packs.

`example_pack/` is a pack of two components, `ext_hello_a` (order 200)
and `ext_hello_b` (order 100), each logging one line per phase. Copy the
directory beside `meatpi-components` as `meatpi-components-example` and
build: b's lines come before a's in every phase, and the stop phase runs
a before b.

## API

| Function / macro | What |
|---|---|
| `WICAN_EXTENSION(id, order, hooks...)` | declare a pack: its name (a C identifier), its order, its hooks as designated initialisers |
| `ext_manager_register_extension(id)` (CMake) | keep the descriptor in the link; once per `WICAN_EXTENSION` |
| `ext_manager_ext_t` | `name`, `order`, `init_early`, `init`, `init_late`, `start`, `start_late`, `stop` (each `esp_err_t (*)(void)`), `on_sleep`, `on_restart` (`void (*)(void)`); every hook optional |
| `ext_manager_init()` / `_init_late()` / `_start()` / `_start_late()` / `_stop()` | the phases above; each returns the first error a hook returned (`ESP_OK` without packs) |
| `ext_manager_count()` / `ext_manager_name(i)` | the packs in the build, in the order they run |
| `EXT_MANAGER_MAX` | 16 packs per build |

## Dependencies

None beyond IDF (`esp_system` for the shutdown handler). main calls the
five phases; packs depend on this component for the header and the CMake
function.

## Settings

None.

## Memory footprint

| What | Where | Size |
|---|---|---|
| the table (16 pointers, 16 flags, a count) and one flag | PSRAM `.bss` | 88 B (estimated) |
| a pack's descriptor and its pointer in the section | flash rodata | 44 B + 4 B per pack (estimated) |
| task stacks, heap | none | 0 |

The hooks run on main's task (and the shutdown handler on the task that
restarts). No flash writes.

## Tests

`host_test/` (9 tests): the table sorted by order then name, the
descriptors it leaves out (empty, nameless, a name twice, past 16), the
phases in order and `stop` in reverse, a pack whose init or init_late
fails getting no further call while the others carry on, the first error
returned. Then the section itself on the linux target: three test packs
and the two example packs, compiled from five object files into one
image, are all found and run in their own order through the five calls
main makes.

The device build shows the same with the example pack beside the
components: both descriptors are in the linker map (`.wican_ext`, the
`wican_ext_ext_hello_a` and `wican_ext_ext_hello_b` symbols) and their
lines are in the boot log in order.
