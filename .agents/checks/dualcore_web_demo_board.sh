# On-board test of the flashed firmware: shell, web API, audio loopback, BLE. Optional $1: board IP.
# Unlike other checks it writes to peripherals (LED, displays, speaker): run only on request.
py=".venv/bin/python .agents/checks/dualcore_web_demo_board.py"
ip="${1:-$($py ip)}"
# HTTP tests use the Windows Python on WSL2: the WSL NAT drops about 1% of these requests.
http_test() {
  local script=.agents/checks/dualcore_web_demo_board.py
  if command -v py.exe >/dev/null; then py.exe - "$@" < "$script" | tr -d '\r'; return "${PIPESTATUS[0]}"; fi
  $py "$@"
}
show shell $py shell
show web   http_test web "$ip"
show audio http_test audio "$ip"
show ble   $py ble "$ip"
