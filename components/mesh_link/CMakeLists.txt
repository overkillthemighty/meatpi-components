idf_component_register(
    SRCS "mesh_link.c"
         "mesh_link_pb.c"
         "mesh_link_auth.c"
         "mesh_link_chal.c"
         "mesh_link_settings.c"
         "mesh_link_events.c"
         "mesh_link_http.c"
         "mesh_link_status.c"
         "mesh_link_report.c"
         "mesh_link_report_send.c"
         "mesh_link_nodecfg.c"
         "mesh_link_pki.c"
         "mesh_link_migrate.c"
         "mesh_link_node.c"
         "mesh_link_port.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "."
    # Research (2026-12-09, not upstream): a stock Meshtastic node on the USB
    # port as the device's mesh radio, over usb_acm_cli's serial claim; commands
    # authenticated here, acted on by event_manager rules.
    PRIV_REQUIRES usb_acm_cli event_manager script_engine autopid
                  settings_manager
                  log_manager http_server_manager esp_http_server rtc_manager
                  esp_timer esp_hw_support espressif__cjson
)
