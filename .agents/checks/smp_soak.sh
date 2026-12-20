# SMP soak: Wi-Fi + Ethernet HTTPS load, WebSocket, BLE audio stream (audible on the board), telemetry sampling.
# Never opens the serial port. $1: Ethernet IP, $2: minutes (default 60), $3: sample seconds (default 30).
show soak .venv/bin/python .agents/checks/smp_soak.py "$@"
