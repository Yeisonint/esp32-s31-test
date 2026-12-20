# CPU1 boot proof of the flashed hello_dualcore across warm reboots.
# $1: number of reboots (default 20).
show probe .venv/bin/python .agents/checks/hello_cpu1.py "$@"
