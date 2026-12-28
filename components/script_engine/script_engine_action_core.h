/** @file script_engine_action_core.h  action()'s warning line (pure, 2026-12-28). */
#pragma once

#include <stddef.h>

#include "esp_err.h"

/** The one log line for action(@p name) that returned @p err (not ESP_OK):
 *  "action(<name>): no such action" for ESP_ERR_NOT_FOUND,
 *  "action(<name>): not callable from a script" for ESP_ERR_NOT_SUPPORTED,
 *  else "action(<name>) failed (<esp_err_to_name>)". Cut to @p len. */
void se_action_warning(const char *name, esp_err_t err, char *out, size_t len);
