# The engine's pure parts only: the JSON scanner and the manifest (its hook
# keys too), the meter, the CPU window, the crash limit, the key pool, the
# timer wheel, the hooks' core (the action queue and a run's state too),
# an add-on's part of GET /api/addons, the helpers, the store, the serial
# stream buffer, the logger's and the sd rules. The VM, the task, the
# registrations and the HTTP route are glue, run on the device.
set(comp_dir "${CMAKE_CURRENT_LIST_DIR}/../..")

idf_component_register(
    SRCS "test_main.c"
         "test_manifest.c"
         "test_core.c"
         "test_hooks_manifest.c"
         "test_hooks_core.c"
         "test_hooks_text.c"
         "test_hooks_live.c"
         "test_lib.c"
         "test_wire.c"
         "test_store.c"
         "test_sbuf.c"
         "test_logsd.c"
         "test_uninstall.c"
         "test_disable.c"
         "test_disable_more.c"
         "test_restart.c"
         "test_ble.c"
         "test_ble_core.c"
         "test_ble_share.c"
         "test_ble_check.c"
         "test_ble_conn.c"
         "test_ble_conn_more.c"
         "test_ble_conn_stream.c"
         "test_ble_disc.c"
         "test_usb.c"
         "test_crypto.c"
         "test_crypto_ecdh.c"
         "test_wca.c"
         "test_publish.c"
         "test_wca_fields.c"
         "test_wca_recover.c"
         "test_perm_api.c"
         "test_ble_pick.c"
         "test_ble_pick_manifest.c"
         "test_install_buffer.c"
         "${comp_dir}/addon_json.c"
         "${comp_dir}/addon_manifest.c"
         "${comp_dir}/addon_manifest_hooks.c"
         "${comp_dir}/addon_manifest_settings.c"
         "${comp_dir}/addon_perm.c"
         "${comp_dir}/addon_perm_core.c"
         "${comp_dir}/addon_core.c"
         "${comp_dir}/addon_timer.c"
         "${comp_dir}/addon_hooks.c"
         "${comp_dir}/addon_http_json.c"
         "${comp_dir}/addon_lib.c"
         "${comp_dir}/addon_wire.c"
         "${comp_dir}/addon_store.c"
         "${comp_dir}/addon_sbuf.c"
         "${comp_dir}/addon_logger_core.c"
         "${comp_dir}/addon_sd_core.c"
         "${comp_dir}/addon_settings_check.c"
         "${comp_dir}/addon_disable_core.c"
         "${comp_dir}/addon_restart_core.c"
         "${comp_dir}/addon_ble_parse.c"
         "${comp_dir}/addon_ble_core.c"
         "${comp_dir}/addon_ble_share_core.c"
         "${comp_dir}/addon_ble_check.c"
         "${comp_dir}/addon_ble_conn_core.c"
         "${comp_dir}/addon_ble_pick_core.c"
         "${comp_dir}/addon_ble_conn_q.c"
         "${comp_dir}/addon_ble_disc_core.c"
         "${comp_dir}/addon_usb_core.c"
         "${comp_dir}/addon_crypto_core.c"
         "${comp_dir}/addon_crypto_ecdh.c"
         "${comp_dir}/addon_manifest_ble.c"
         "${comp_dir}/addon_wca_core.c"
         "${comp_dir}/addon_wca_check.c"
         "${comp_dir}/addon_publish_core.c"
    INCLUDE_DIRS "${comp_dir}" "${comp_dir}/include"
    REQUIRES unity mbedtls esp_hw_support
)
# the helpers read untrusted bytes (the wire reader is fuzzed): the suite
# runs under AddressSanitizer and UndefinedBehaviorSanitizer
target_compile_options(${COMPONENT_LIB} PRIVATE -fsanitize=address,undefined
                       -fno-sanitize-recover=all -fno-omit-frame-pointer)
target_link_libraries(${COMPONENT_LIB} INTERFACE -fsanitize=address,undefined)
# the linux link names each mbedtls library once, in dependency order, and
# tf-psa-crypto calls back into the port (see ota_manager's host test): the
# three symbols are asked for by name so their objects are pulled in
target_link_libraries(${COMPONENT_LIB} INTERFACE
    "-u mbedtls_ms_time" "-u esp_mbedtls_mem_calloc" "-u esp_mbedtls_mem_free")
