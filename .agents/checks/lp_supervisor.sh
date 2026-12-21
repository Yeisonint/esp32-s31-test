# LP supervisor on the board (USB serial): forced hangs of main loop, each HP CPU must reset it,
# ROM download mode must not. Resets the board; no flash writes. $@: sources (default: all the build monitors).
show lp .venv/bin/python .agents/checks/lp_supervisor.py "$@"
