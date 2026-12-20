# FFT calibration with known tones (speaker output: run only on request). $1: board IP.
ip="${1:-$(.venv/bin/python .agents/checks/dualcore_web_demo_board.py ip)}"
# Windows Python on WSL2: avoids the WSL NAT drops.
fft_test() {
  local script=.agents/checks/dualcore_web_demo_fft.py
  if command -v py.exe >/dev/null; then py.exe - "$@" < "$script" | tr -d '\r'; return "${PIPESTATUS[0]}"; fi
  .venv/bin/python "$script" "$@"
}
show fft fft_test "$ip"
