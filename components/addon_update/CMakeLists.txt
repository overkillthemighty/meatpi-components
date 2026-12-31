# addon_update: add-on updates from the meatpi-devices add-on release list.
# A pack of the base build: it joins the boot through ext_manager
# (WICAN_EXTENSION in addon_update.c), so main calls nothing of it but wires
# three providers (main_glue_wire_addon_update). Phase 3 (2026-12-30): the
# install job (addon_update_job.c, _download.c, _api.c) and its pure half
# (addon_update_install_core.c).
idf_component_register(
    SRCS "addon_update.c"
         "addon_update_check.c"
         "addon_update_install_core.c"
         "addon_update_download.c"
         "addon_update_job.c"
         "addon_update_api.c"
         "addon_update_core.c"
         "addon_update_list.c"
         "addon_update_fetch.c"
         "addon_update_status.c"
         "addon_update_ha.c"
         "addon_update_settings.c"
         "addon_update_http.c"
         "addon_update_cli.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "."
    # addon_manager: the installed add-ons, the permission API and the
    # firmware rule (public header: REQUIRES). The service: the list fetch
    # (http_client_manager), the schedule and the sleep hold, the settings,
    # the routes and the console command. cJSON comes from the managed
    # espressif/cjson dependency (idf_component.yml). No dependency on
    # fw_update: the address, certificate set and channel of the firmware
    # updater come from the composition root.
    REQUIRES addon_manager
    PRIV_REQUIRES esp_timer esp_http_server console esp_hw_support heap
                  log_manager settings_manager cmdline_manager
                  http_server_manager http_client_manager dev_status_manager
                  sleep_manager ext_manager
                  # the install job: the package's SHA-256 (PSA) as it arrives
                  # and the restart after an update that was asked to
                  mbedtls restart_tracker
)
ext_manager_register_extension(addon_update)
