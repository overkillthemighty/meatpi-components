# mesh_STATUS: a one-line snapshot, run by the mesh_dispatch rule for a
# STATUS DM (an open command: no time needed). value(name) reads the same
# names a rule template uses (autopid.<parameter>, battery.voltage, ...);
# nil = not known yet. Change the names to your car's parameters.
def v(name, unit)
  var x = value(name)
  if x == nil return '?' end
  return x + unit
end

var line = 'SOC ' + v('autopid.SOC', '%') +
           ' 12V ' + v('battery.voltage', 'V') +
           ' ' + v('time.iso', '')
mesh_reply(line)
