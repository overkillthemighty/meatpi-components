# This fork: what lives where

This is the components half of a personal fork of MeatPi's WiCAN firmware. It is **not supported by MeatPi**.

| Repository | Branch | What it is |
|---|---|---|
| [overkillthemighty/wican-fw](https://github.com/overkillthemighty/wican-fw/tree/volt-build) | **`volt-build`** | The firmware application. Build there. Its [FORK.md](https://github.com/overkillthemighty/wican-fw/blob/volt-build/FORK.md) is the full description: what the fork adds, versions, signed updates and how to build. |
| [overkillthemighty/meatpi-components](https://github.com/overkillthemighty/meatpi-components/tree/volt-build) (this repository) | **`volt-build`** | The components. Check it out next to `wican-fw`, on the same branch name. |
| [overkillthemighty/meatpi-devices](https://github.com/overkillthemighty/meatpi-devices) | `main` | The fork's release list and signed release images. |

Upstream is [meatpiHQ/meatpi-components](https://github.com/meatpiHQ/meatpi-components) (`main`). This fork is rebased onto it, and rewritten history goes to a new branch name.

The branches `mesh-link` and `mesh-link-2` held an earlier, Meshtastic-only version. They are abandoned and kept only for history. The `mesh_link` component that followed them is gone too: Meshtastic is now a Berry add-on that uses the add-on engine's `serial` binding.

Components this fork adds or changes most:
- `tx_log` (a transmit log);
- the status-provider registry in `event_manager`;
- the Status LED table in `led_manager` and its page in `web_ui_v2`;
- the chip park and `can.send` `listen_ms` / `wait_ms` in `autopid`;
- CP210x support in `usb_acm_cli`, which the serial claim (the add-on engine's `serial` binding) covers too;
- the runtime add-on engine (`addon_manager`): Berry add-ons with permissions (default deny), helpers, and USB serial access through the claim.
