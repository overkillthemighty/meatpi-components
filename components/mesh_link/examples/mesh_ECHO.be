# mesh_ECHO: proves the whole path (a timed command: ECHO <words>, then send back the reply (or just its code);
# or ECHO <words> <unix time> from an automation).
# Event fields via `global`, so the script also compiles (and runs) without
# a triggering event, e.g. the editor's check.
import global
def g(k)
  if global.contains(k) return str(global.(k)) end
  return ''
end
mesh_reply('ECHO ok: ' + g('evt_args') + ' (from ' + g('evt_sender') + ', t ' + g('evt_t') + ')')
