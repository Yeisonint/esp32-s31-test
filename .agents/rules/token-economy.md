# Token economy

- Locate before reading: `grep -rn` / `git grep` (or `graphify query`) for symbols, then read only the
  needed line range (`StartLine` / `EndLine`). Avoid reading entire large files.
- Never open vendored or build/generated trees unless the task specifically inspects a Zephyr driver or DTS:
  - `zephyr/**` (only inspect targeted driver/DTS lines when debugging integration)
  - `modules/**`, `bootloader/**`
  - `build/**`, `.venv/**`, `graphify-out/**`, `*.map`, `*.elf`, `*.bin`
- Builds and docs: run `./.agents/skills/fw-build/scripts/fw_build.sh` or `fw_docs.sh`; never paste
  full build logs. On failure inspect only the failing lines from the log file.
- Do not re-read a file you just edited; do not re-run a passing command just to re-confirm it.
- Keep edits minimal and scoped to the request. No unrequested refactors or reformatting of untouched code.
- Replies: concise, result first, with clickable `file://` links to referenced files.
