# System heap high-water per phase (boot, Wi-Fi, BLE scan, HTTPS load). Reboots the board, no flash
# writes. $1: Ethernet IP, $2: HTTPS load seconds (default 30).
show heap .venv/bin/python .agents/checks/heap_usage.py "$@"
