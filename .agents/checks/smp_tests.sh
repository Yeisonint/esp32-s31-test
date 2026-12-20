# Flash each upstream SMP kernel test built by smp_build and read its verdict.
# WRITES TO FLASH: run only when the user asks. Leaves the last test on the board.
for n in ${1:-smp ipi_optimize cpu_mask fpu_sharing}; do
  step "flash $n" ./scripts/flash.sh -d "build/smp_tests/$n/hpcore" || continue
  show "$n" .venv/bin/python .agents/checks/smp_tests.py
done
