# Wi-Fi under SMP: reboot cycles, wait for the stored network, HTTPS load on Wi-Fi and Ethernet.
# No flash writes. $1: Ethernet IP, $2: cycles (default 10), $3: load seconds per cycle (default 20).
show wifi .venv/bin/python .agents/checks/smp_wifi.py "$@"
