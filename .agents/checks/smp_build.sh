# Build hello_dualcore with SMP and the upstream SMP, IPI and FPU sharing kernel tests
# (MCUboot + USB console) into build/smp_tests/, in parallel.
tmp="$(mktemp -d)"
applied=()
# Apply the patches once here: parallel build.sh runs must not apply and revert them.
for p in patches/zephyr/*.patch; do
  git -C zephyr apply --reverse --check "$PWD/$p" 2>/dev/null && continue
  git -C zephyr apply "$PWD/$p" && applied=("$PWD/$p" "${applied[@]}")
done
revert() { for p in "${applied[@]}"; do git -C zephyr apply --reverse "$p"; done; applied=(); }
trap revert EXIT INT TERM

run() { local n="$1"; shift; { ./scripts/build.sh -c hp -p "$@"; echo $? > "$tmp/$n.rc"; } > "$tmp/$n.log" 2>&1 & }
result() { cat "$tmp/$1.log"; return "$(cat "$tmp/$1.rc")"; }

run hello hello_dualcore
tests="multiprocessing/smp multiprocessing/ipi_optimize multiprocessing/cpu_mask fpu_sharing/generic"
for t in $tests; do
  n="${t##*/}"; [ "$n" = generic ] && n=fpu_sharing
  run "$n" -d "build/smp_tests/$n" "zephyr/tests/kernel/$t" -- -DSB_CONFIG_BOOTLOADER_MCUBOOT=y -DCONFIG_SMP=y \
    "-DEXTRA_DTC_OVERLAY_FILE=$PWD/apps/hello_dualcore/kernel_tests/usb_console.overlay"
done
wait
revert
for n in hello smp ipi_optimize cpu_mask fpu_sharing; do step "$n" result "$n"; done
rm -rf "$tmp"
