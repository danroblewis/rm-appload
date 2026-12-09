#!/bin/sh
# Runs ON THE TABLET: replace appload.so by the staged build and restart xochitl with xovi. This closes every app.
# The old one is kept as /home/root/xovi/appload.so.prev. If xochitl restarts by itself within 90 s, the old one is
# put back at once (xochitl may start 4 times in 10 minutes; after that the tablet goes to emergency mode).
# Usage: install.sh [/home/root/appload-staged/appload.so]      Undo: install.sh /home/root/xovi/appload.so.prev
NEW=${1:-/home/root/appload-staged/appload.so}
CUR=/home/root/xovi/extensions.d/appload.so
PREV=/home/root/xovi/appload.so.prev
restarts() { systemctl show xochitl -p NRestarts --value; }
cp "$NEW" /home/root/xovi/appload.so.new || exit 1
cp "$CUR" "$PREV.tmp" || exit 1
mv /home/root/xovi/appload.so.new "$CUR" && mv "$PREV.tmp" "$PREV" # renames: the running xochitl keeps its old file
systemctl reset-failed xochitl
/home/root/xovi/start
first=$(restarts); pid=$(systemctl show xochitl -p MainPID --value)
echo "started: pid $pid, NRestarts $first"
i=0
while [ $i -lt 90 ]; do
  if [ "$(restarts)" != "$first" ] || [ "$(systemctl show xochitl -p MainPID --value)" != "$pid" ]; then
    echo "xochitl restarted by itself after $i s: putting the old appload.so back"
    cp "$PREV" /home/root/xovi/appload.so.new && mv /home/root/xovi/appload.so.new "$CUR"
    systemctl reset-failed xochitl
    /home/root/xovi/start
    exit 1
  fi
  sleep 1; i=$((i + 1))
done
echo "xochitl steady for 90 s"
