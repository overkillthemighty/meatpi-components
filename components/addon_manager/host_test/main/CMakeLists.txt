# The engine's pure parts only: the manifest scanner, the meter, the CPU
# window, the crash limit, the key pool and the timer wheel. The VM, the
# task and the HTTP route are glue, run on the device.
set(comp_dir "${CMAKE_CURRENT_LIST_DIR}/../..")

idf_component_register(
    SRCS "test_main.c"
         "test_manifest.c"
         "test_core.c"
         "${comp_dir}/addon_manifest.c"
         "${comp_dir}/addon_core.c"
         "${comp_dir}/addon_timer.c"
    INCLUDE_DIRS "${comp_dir}" "${comp_dir}/include"
    REQUIRES unity
)
