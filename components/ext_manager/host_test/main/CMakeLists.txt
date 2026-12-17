# The pure table (ext_manager_table.c) and the section reader
# (ext_manager.c) on the linux target, where GNU ld makes the section's
# __start_/__stop_ symbols. Three test packs (test_packs.c) and the two
# example packs of example_pack/ join the one section, as several packs
# of a firmware build do.
set(comp_dir "${CMAKE_CURRENT_LIST_DIR}/../..")
set(pack_dir "${comp_dir}/example_pack/components")

idf_component_register(
    SRCS "test_main.c"
         "test_packs.c"
         "${comp_dir}/ext_manager.c"
         "${comp_dir}/ext_manager_table.c"
         "${pack_dir}/ext_hello_a/ext_hello_a.c"
         "${pack_dir}/ext_hello_b/ext_hello_b.c"
    INCLUDE_DIRS "${comp_dir}/include" "${comp_dir}"
    REQUIRES unity
    WHOLE_ARCHIVE
)
