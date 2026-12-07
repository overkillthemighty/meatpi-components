idf_component_register(
    SRCS "tx_log.c"
         "tx_log_core.c"
         "tx_log_file.c"
         "tx_log_http.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "."
    # 2026-12-07 (private build): the transmit log. Knows nothing of obd_chip
    # or can_manager (the composition root hands their hooks to tx_log_*).
    # external_storage: the card's mount state; http_server_manager +
    # esp_http_server: GET/DELETE /api/txlog; esp_timer: the uptime stamp.
    PRIV_REQUIRES external_storage http_server_manager esp_http_server
                  esp_timer
)
