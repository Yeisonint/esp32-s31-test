# Read-only latency/FPS measurement of the flashed firmware (about 30 s). $1: board IP.
# Extra args are passed on; --write also times TFT message round trips (restored afterwards).
script=.agents/checks/dualcore_web_demo_latency.py
ip="${1:-$(.venv/bin/python .agents/checks/dualcore_web_demo_board.py ip)}"
[ "$#" -gt 0 ] && shift
# Measure from the Windows Python on WSL2: the WSL NAT adds losses and delay.
measure() {
  if command -v py.exe >/dev/null; then py.exe - "$ip" "$@" < "$script" | tr -d '\r'; return "${PIPESTATUS[0]}"; fi
  .venv/bin/python "$script" "$ip" "$@"
}
show latency measure "$@"
