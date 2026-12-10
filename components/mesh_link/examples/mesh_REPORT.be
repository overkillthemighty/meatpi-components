# mesh_REPORT: send one telemetry packet now (to report_to), then confirm.
# An open command: REPORT, no time needed.
var r = mesh_report()
if r == nil
  mesh_reply('REPORT failed: no session, report list or destination')
else
  mesh_reply('REPORT ' + r)
end
