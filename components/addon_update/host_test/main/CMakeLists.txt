# Pure modules only: the version grammar and order, the list's parse, the
# selection, the source and URL rules, the outcome words and the HA summary.
# addon_manager's permission API and its firmware rule are compiled in from
# its own sources (the real ones, not stubs). No IDF glue is compiled.
set(comp_dir "${CMAKE_CURRENT_LIST_DIR}/../..")
set(am_dir "${comp_dir}/../addon_manager")

idf_component_register(
    SRCS "test_main.c"
         "test_fixture.c"
         "test_list.c"
         "test_list_bounds.c"
         "test_select.c"
         "test_install.c"
         "test_job.c"
         "${comp_dir}/addon_update_core.c"
         "${comp_dir}/addon_update_list.c"
         "${comp_dir}/addon_update_install_core.c"
         "${am_dir}/addon_perm.c"
         "${am_dir}/addon_perm_core.c"
         "${am_dir}/addon_wca_check.c"
    INCLUDE_DIRS "${comp_dir}" "${comp_dir}/include" "${am_dir}" "${am_dir}/include"
    REQUIRES unity
)
# the parse reads untrusted bytes: the suite runs under AddressSanitizer and
# UndefinedBehaviorSanitizer
target_compile_options(${COMPONENT_LIB} PRIVATE -fsanitize=address,undefined
                       -fno-sanitize-recover=all -fno-omit-frame-pointer)
target_link_libraries(${COMPONENT_LIB} INTERFACE -fsanitize=address,undefined)
