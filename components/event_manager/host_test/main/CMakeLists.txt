# Pure modules: rule parse/eval + templates. EM_HOST_TEST strips the
# target-only core JSON builders from the private header. The registries
# (event_manager_registry.c) too, for room() and name_used(): EM_HOST_TEST
# leaves its event ring and JSON builders out, and test_registry.c stubs
# the clock.
set(comp_dir "${CMAKE_CURRENT_LIST_DIR}/../..")

idf_component_register(
    SRCS "test_main.c"
         "test_hold.c"
         "test_boot.c"
         "${comp_dir}/event_manager_rules.c"
         "${comp_dir}/event_manager_eval.c"
         "${comp_dir}/event_manager_template.c"
         "${comp_dir}/event_manager_defer.c"
         "${comp_dir}/event_manager_status_core.c"
         "${comp_dir}/event_manager_whenx.c"
         "test_status.c"
         "test_asleep.c"
         "test_registry.c"
         "test_call.c"
         "${comp_dir}/event_manager_call.c"
         "${comp_dir}/event_manager_registry.c"
    INCLUDE_DIRS "${comp_dir}" "${comp_dir}/include"
    REQUIRES unity esp_timer freertos
)
target_compile_definitions(${COMPONENT_LIB} PRIVATE EM_HOST_TEST=1)
