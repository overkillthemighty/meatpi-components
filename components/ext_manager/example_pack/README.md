# Example component pack

Two pack components that show how several packs share one build through
ext_manager (see `../README.md`):

| Component | Order | What |
|---|---|---|
| `ext_hello_b` | 100 | one I line per phase: init, init_late, start, start_late, stop |
| `ext_hello_a` | 200 | the same |

Each is one source file with a `WICAN_EXTENSION(...)` and a
`CMakeLists.txt` that calls `ext_manager_register_extension(...)`.

To build it into the firmware, copy this directory beside
`meatpi-components` under the name `meatpi-components-example` (the
firmware's root `CMakeLists.txt` adds every `meatpi-components-*/components`
it finds there) and build. The boot log then has, in each phase,
`ext_hello_b`'s line before `ext_hello_a`'s, and in the stop phase
`ext_hello_a`'s first. The components here are not part of a normal build:
the firmware only adds the `components/` directories it is given.
