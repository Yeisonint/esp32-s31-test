# Silent FFT accuracy and CPU cost (writes the board song and audio settings: run on request).
# $1: board IP, $2: optional result JSON.
ip="${1:-$(.venv/bin/python .agents/checks/dualcore_web_demo_board.py ip)}"
show fft_load .venv/bin/python .agents/checks/dualcore_web_demo_fft_load.py "$ip" ${2:+"$2"}
