# SMP boot probe of the flashed hello_dualcore across warm reboots.
# $1: number of reboots (default 50).
show probe .venv/bin/python .agents/checks/hello_smp.py "$@"
