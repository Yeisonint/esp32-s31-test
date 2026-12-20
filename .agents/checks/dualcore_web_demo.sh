# Build the app; with a board IP as $1, also probe the running firmware (read-only, never flashes).
step build .agents/skills/fw-build/scripts/fw_build.sh --app dualcore_web_demo --core hp
if [ -n "${1:-}" ]; then
  step page curl -fksS -m 10 -o /dev/null "https://$1/"
  show status curl -fksS -m 10 "https://$1/api/status"
fi
