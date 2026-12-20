# Flash erase/write/verify under HTTPS load on the SMP build. WRITES to storage_partition.
# $1: board IP, $2: repeats (default 100), $3: size (default 0x1000, the shell maximum),
# $4: offset (default 0xfd0000, past the settings NVS).
show flash .venv/bin/python .agents/checks/smp_flash.py "$@"
