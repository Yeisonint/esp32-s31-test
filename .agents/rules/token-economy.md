# Token economy

- Locate before reading: `grep -rn` / `git grep` (or `graphify query`) for symbols, then read only the
  needed line range (`StartLine` / `EndLine`). Avoid reading entire large files.
- Never open vendored or build/generated trees unless the task specifically inspects a Zephyr driver or DTS:
  - `zephyr/**` is readable (read-only, targeted reads of the relevant files); never edit it
  - `modules/**`, `bootloader/**`
  - `build/**`, `.venv/**`, `graphify-out/**`, `*.map`, `*.elf`, `*.bin`
  - generated files: `apps/**/generated/**` (e.g. `docs_bundle.h`, ~450 KB); never read, grep or diff them
  - these paths are listed in `.aiexclude`, `.geminiignore`, `.graphifyignore` and the Claude deny list;
    keep all four in sync
- Builds and docs: run `./.agents/skills/fw-build/scripts/fw_build.sh` or `fw_docs.sh`; never paste
  full build logs. On failure inspect only the failing lines from the log file.
- Edit with targeted replacements; never rewrite a whole existing source file.
- Keep generated output out of `src/`; write it under `generated/` or `build/`.
- Do not re-read a file you just edited; do not re-run a passing command just to re-confirm it.
- Keep edits minimal and scoped to the request. No unrequested refactors or reformatting of untouched code.
- Replies: concise, result first, with clickable `file://` links to referenced files.
