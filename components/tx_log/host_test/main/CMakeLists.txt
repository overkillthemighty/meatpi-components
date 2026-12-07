# Compiles ONLY the pure core (line assembly, formatting, text ring, file
# naming / pruning): no FreeRTOS / VFS needed on the linux target.
set(comp_dir "${CMAKE_CURRENT_LIST_DIR}/../..")

idf_component_register(
    SRCS "test_main.c"
         "${comp_dir}/tx_log_core.c"
    INCLUDE_DIRS "${comp_dir}"
    REQUIRES unity
)
