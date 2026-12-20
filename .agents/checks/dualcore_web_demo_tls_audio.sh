# I2S stream breaks during full and aborted TLS handshakes. $1: board IP, $2: connections.
show tls_audio .venv/bin/python .agents/checks/dualcore_web_demo_tls_audio.py "$@"
