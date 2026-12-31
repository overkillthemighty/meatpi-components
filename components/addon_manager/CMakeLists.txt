# addon_manager: the runtime add-on engine (Berry add-ons in /data/addons).
# A pack of the base build: it joins the boot through ext_manager
# (WICAN_EXTENSION in addon_manager.c), so main calls nothing of it.
idf_component_register(
    SRCS "addon_manager.c"
         "addon_vm.c"
         "addon_bind.c"
         "addon_bind_hooks.c"
         "addon_bind_lib.c"
         "addon_bind_wire.c"
         "addon_bind_perm.c"
         "addon_bind_serial.c"
         "addon_serial.c"
         "addon_sbuf.c"
         "addon_ble.c"
         "addon_ble_parse.c"
         "addon_ble_core.c"
         "addon_ble_share_core.c"
         "addon_ble_check.c"
         "addon_ble_push.c"
         "addon_ble_run.c"
         "addon_ble_conn.c"
         "addon_ble_conn_run.c"
         "addon_ble_conn_core.c"
         "addon_ble_pick.c"
         "addon_ble_pick_core.c"
         "addon_ble_pick_http.c"
         "addon_ble_conn_q.c"
         "addon_ble_disc_core.c"
         "addon_bind_ble_disc.c"
         "addon_bind_ble_conn.c"
         "addon_bind_ble.c"
         "addon_http.c"
         "addon_ui.c"
         "addon_http_json.c"
         "addon_reg.c"
         "addon_settings.c"
         "addon_tramp.c"
         "addon_json.c"
         "addon_manifest.c"
         "addon_manifest_hooks.c"
         "addon_manifest_ble.c"
         "addon_manifest_settings.c"
         "addon_perm.c"
         "addon_perm_core.c"
         "addon_lib.c"
         "addon_wire.c"
         "addon_store.c"
         "addon_core.c"
         "addon_list.c"
         "addon_events.c"
         "addon_uninstall.c"
         "addon_kv_sync.c"
         "addon_disable.c"
         "addon_disable_core.c"
         "addon_restart.c"
         "addon_restart_core.c"
         "addon_install.c"
         "addon_install_http.c"
         "addon_install_buffer.c"
         "addon_install_recover.c"
         "addon_wca_core.c"
         "addon_wca_check.c"
         "addon_crash.c"
         "addon_load.c"
         "addon_settings_check.c"
         "addon_logger_core.c"
         "addon_bind_logger.c"
         "addon_sd_core.c"
         "addon_sd.c"
         "addon_bind_sd.c"
         "addon_timer.c"
         "addon_hooks.c"
         "addon_publish_core.c"
         "addon_bind_publish.c"
         "addon_usb_core.c"
         "addon_bind_usb.c"
         "addon_crypto_core.c"
         "addon_crypto_ecdh.c"
         "addon_bind_crypto.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "."
    # berry: the VMs and the heap hook; event_manager: emit, the
    # addon.stopped source, an add-on's statuses, events, actions and
    # values; settings_manager: an add-on's settings descriptor;
    # filesystem: /data/addons (manifests, main files, load(), kv.json) and
    # an add-on's folder on the card; external_storage: whether the card is
    # mounted (the `sd` permission);
    # ext_manager: the boot hooks; http_server_manager: GET /api/addons;
    # ble_manager: the scan arbiter and the link state (`ble.*`, 2026-12-28);
    # the helpers: rtc_manager (clock), security_log (audit), mbedtls
    # (PSA: sha256, hmac_sha256); usb_acm_cli: the serial port's claim;
    # esp_app_format: the running version (the .wca firmware check);
    # usb_eth_host: the attached USB device's snapshot (`usb.devices()`, 2026-12-31)
    PRIV_REQUIRES berry event_manager settings_manager ext_manager filesystem
                  external_storage
                  http_server_manager log_manager esp_timer esp_http_server
                  ble_manager interface_manager
                  rtc_manager security_log mbedtls usb_acm_cli restart_tracker
                  esp_app_format autopid usb_eth_host
)
ext_manager_register_extension(addon_manager)
