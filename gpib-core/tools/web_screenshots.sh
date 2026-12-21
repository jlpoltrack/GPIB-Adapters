#!/bin/zsh
# Screenshots of the adapter's web page from the host server (simulated instruments at GPIB 5, 6 and 14), for the docs.
# Usage: tools/web_screenshots.sh [out_dir]   (default ../LANGPIB-WCH/docs/web; needs Google Chrome)
set -eu
cd "${0:A:h}/.."
OUT=${1:-../LANGPIB-WCH/docs/web}
CHROME="/Applications/Google Chrome.app/Contents/MacOS/Google Chrome"
TMP=$(mktemp -d)
WEB=18087
U=http://127.0.0.1:$WEB

make host
mkdir -p "$OUT"
timeout 120 build/host/vxi11_host -p 11187 -w $WEB -b > "$TMP/host.log" 2>&1 &
HOST=$!
trap 'kill $HOST 2>/dev/null; rm -rf "$TMP"' EXIT
for i in {1..50}; do curl -s -m 1 -o /dev/null $U/ && break; sleep 0.1; done

curl -s -m 10 -X POST --data 'mode=dhcp&autoid=quiet&qaddr=5' $U/net -o /dev/null
curl -s -m 10 $U/ -o "$TMP/home.html"
curl -s -m 20 -X POST --data 'do=scan&idn=1' $U/bus -o "$TMP/bus-scan.html"
curl -s -m 20 -X POST --data 'do=query&addr=5' --data-urlencode 'cmd=*IDN?' $U/bus -o "$TMP/bus-query.html"
curl -s -m 10 -X POST --data 'mode=dhcp&autoid=on' $U/net -o /dev/null

shot() { # page, CSS height
	timeout 60 "$CHROME" --headless=new --user-data-dir="$TMP/chrome" --disable-gpu --hide-scrollbars \
		--force-device-scale-factor=2 --window-size=760,$2 --screenshot="$OUT/$1.png" "file://$TMP/$1.html" 2>/dev/null
}
shot home 1180
shot bus-scan 660
shot bus-query 600
ls -l "$OUT"
