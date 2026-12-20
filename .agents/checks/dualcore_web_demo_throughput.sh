# HTTPS throughput of the flashed firmware (about 30 s, no playback). $1: board IP.
# Upload appends silence to the song buffer in PSRAM; download fetches /docs (body time, no handshake).
ip="$1"
curl_bin="$(command -v curl.exe || command -v curl)"
null=/dev/null
case "$curl_bin" in *.exe) null=NUL ;; esac
upload() {
  head -c 1048576 /dev/zero | "$curl_bin" -ks -m 60 -o "$null" -H 'Expect:' --data-binary @- \
    -w '%{size_upload} %{time_appconnect} %{time_total}\n' "https://$ip/api/audio/song?mode=append" |
    awk '{ if ($1 < 1048576) exit 1; printf "upload %.0f kB/s\n", $1 / ($3 - $2) / 1000 }'
}
download() {
  "$curl_bin" -ks -m 60 -o "$null" -w '%{size_download} %{time_appconnect} %{time_total}\n' "https://$ip/docs" |
    awk '{ if ($1 < 1000) exit 1; printf "download %.0f kB/s\n", $1 / ($3 - $2) / 1000 }'
}
for i in 1 2 3; do show "upload$i" upload; show "download$i" download; done
