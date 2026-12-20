# Per-thread CPU share of the flashed firmware, idle and with web clients (read-only).
# $1: board IP (default: asked over the shell). $2: seconds per scenario (default 10).
# Needs CONFIG_THREAD_RUNTIME_STATS, CONFIG_THREAD_NAME and the kernel thread shell.
show cpu .venv/bin/python .agents/checks/cpu_threads.py "$@"
