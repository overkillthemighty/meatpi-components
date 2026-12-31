# Host test compiles ONLY the pure rules: the registration object, the
# revision and the push reply (ha_webhooks_reg.c: strings and cJSON, no IDF
# glue), and when the next push goes out (ha_webhooks_pace.c).
set(comp_dir "${CMAKE_CURRENT_LIST_DIR}/../..")

idf_component_register(
    SRCS "test_main.c"
         "test_pace.c"
         "test_snapshot.c"
         "test_reduced.c"
         "test_filter.c"
         "test_mask.c"
         "${comp_dir}/ha_webhooks_reg.c"
         "${comp_dir}/ha_webhooks_gone.c"
         "${comp_dir}/ha_webhooks_pace.c"
         "${comp_dir}/ha_webhooks_snapshot.c"
         "${comp_dir}/ha_webhooks_reduced.c"
         "${comp_dir}/ha_webhooks_filter.c"
         "${comp_dir}/ha_webhooks_mask.c"
    INCLUDE_DIRS "${comp_dir}" "${comp_dir}/include"
    REQUIRES unity
)
