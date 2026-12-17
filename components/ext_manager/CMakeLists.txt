# ext_manager: the boot hooks of the component packs in a build (several
# per build since 2026-12-16). A pack declares WICAN_EXTENSION(...) and
# calls ext_manager_register_extension(<id>) (project_include.cmake); the
# descriptors are collected from the ".wican_ext" section (linker.lf).
# See include/ext_manager.h for the contract with main.
idf_component_register(
    SRCS "ext_manager.c"
         "ext_manager_table.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "."
    LDFRAGMENTS "linker.lf"
)
