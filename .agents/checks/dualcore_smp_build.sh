# Build dualcore_web_demo default (single core, Wi-Fi) and SMP (smp.conf) variants, in parallel.
tmp="$(mktemp -d)"
applied=()
# Apply the patches once here: parallel build.sh runs must not apply and revert them.
for p in patches/zephyr/*.patch; do
  git -C zephyr apply --reverse --check "$PWD/$p" 2>/dev/null && continue
  git -C zephyr apply "$PWD/$p" && applied=("$PWD/$p" "${applied[@]}")
done
revert() { for p in "${applied[@]}"; do git -C zephyr apply --reverse "$p"; done; applied=(); }
trap revert EXIT INT TERM

run() { local n="$1"; shift; { ./scripts/build.sh -c hp -m "$@"; echo $? > "$tmp/$n.rc"; } > "$tmp/$n.log" 2>&1 & }
result() { cat "$tmp/$1.log"; return "$(cat "$tmp/$1.rc")"; }

run default dualcore_web_demo
run smp -d build/dualcore_web_demo_smp dualcore_web_demo -- \
  -DEXTRA_CONF_FILE=smp.conf -DEXTRA_DTC_OVERLAY_FILE=smp.overlay
wait
revert
for n in default smp; do step "$n" result "$n"; done
rm -rf "$tmp"
