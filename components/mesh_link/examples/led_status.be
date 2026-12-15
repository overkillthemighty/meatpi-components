# led_status: the status LED shows the network state, one rule + this script
# instead of five rules (2026-12-15). Rule: rule_led_status.json (on
# status.changed, which fires when ANY status provider changes: Wi-Fi, the
# VPN, a USB device, GPS, MQTT, Bluetooth, the dongle, the mesh node ...;
# GET /api/events/status lists them). The event is only the trigger: this
# script reads the states it cares about with value('status.<id>').
#
#   Wi-Fi up,   VPN up              -> solid green
#   Wi-Fi up,   VPN down            -> orange, slow blink
#   Wi-Fi down, a USB device        -> green, slow blink  (e.g. the radio node)
#   Wi-Fi down, no USB device       -> red, fast blink
#
# Uses the ALERT slot of the LED, like the led.indicate rule action. Keep a
# separate rule, on sleep.entering, that runs the led.clear action: this
# script never clears the LED, so without it the last colour stays on while
# the unit goes to sleep. Nothing is shown before the first change after boot
# (status.changed is an edge): run the script once by hand, or add a rule on
# an event that suits you to set the first colour. For "the Meshtastic radio
# is ready" rather than "a USB device", read value('status.mesh').
var wifi = value('status.wifi') == 'true'
var vpn = value('status.vpn') == 'true'
var usb = value('status.usb') == 'true'

if wifi
  if vpn
    led(0, 255, 0)
  else
    led(255, 100, 0, 'blink_slow')
  end
elif usb
  led(0, 255, 0, 'blink_slow')
else
  led(255, 0, 0, 'blink_fast')
end
