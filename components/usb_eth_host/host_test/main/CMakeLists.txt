# Pure module only: the attached-device snapshot (usb_eth_host_detail_core.c,
# 2026-12-31): string sanitising and the cut at 8 interfaces / 4 endpoints.
set(comp_dir "${CMAKE_CURRENT_LIST_DIR}/../..")

idf_component_register(
    SRCS "test_main.c"
         "${comp_dir}/usb_eth_host_detail_core.c"
    INCLUDE_DIRS "${comp_dir}/include" "${comp_dir}"
    REQUIRES unity
)
