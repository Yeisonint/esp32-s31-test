# Internal SRAM report of a built app (read-only). $1: app, then --top N, --section S, --lib L.
show report python3 .agents/checks/build_report.py "$@"
sed -n '/^=== report/,$p' "$log" | tail -n +2
