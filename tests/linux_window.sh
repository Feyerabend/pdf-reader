#!/bin/bash
# Opens the reader in a real window and prints through CUPS to a PDF printer.
# Usage: linux_window.sh reader file.pdf outdir   (needs X, openbox, xdotool, ImageMagick, cups-pdf)
set -e
openbox & sleep 1
lpstat -e
"$1" "$2" & pid=$!
begun=$(date +%s%N)
until xdotool search --onlyvisible --name features >/dev/null 2>&1; do
  kill -0 $pid || { echo "FAIL: the reader ended"; exit 1; }
  [ $(( ($(date +%s%N) - begun) / 1000000000 )) -lt 30 ] || { echo "FAIL: no window after 30 s"; cat /proc/$pid/wchan; exit 1; }
  sleep 0.1
done
echo "ok: window after $(( ($(date +%s%N) - begun) / 1000000 )) ms"
sleep 2
import -window root "$3/window.png"
xdotool search --onlyvisible --name features windowactivate --sync getwindowname
xdotool key ctrl+p; sleep 2; import -window root "$3/print.png"
xdotool key Return; sleep 4; import -window root "$3/printed.png"
for i in $(seq 30); do
  made=$(sudo find "$HOME/PDF" /var/spool/cups-pdf -name '*.pdf' -size +1k 2>/dev/null | head -1)
  [ -z "$made" ] || break
  sleep 1
done
[ -n "$made" ] || { echo "FAIL: nothing was printed"; lpstat -t; sudo tail -30 /var/log/cups/error_log; exit 1; }
sudo cp "$made" "$3/printed.pdf"; sudo chmod a+r "$3/printed.pdf"
kill -0 $pid; xdotool search --onlyvisible --name features windowclose; echo "ok: window opened and page printed"
kill $pid 2>/dev/null || true
