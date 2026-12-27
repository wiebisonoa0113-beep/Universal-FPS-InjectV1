#!/system/bin/sh
while [ "$(getprop sys.boot_completed)" != "1" ]; do
  sleep 2
done
sleep 5

MAX_HZ=$(dumpsys display 2>/dev/null | grep -oE 'fps=[0-9]+(\.[0-9]+)?' | cut -d= -f2 | sort -rn | head -n1)
if [ -n "$MAX_HZ" ]; then
  settings put system peak_refresh_rate "$MAX_HZ" >/dev/null 2>&1
fi
