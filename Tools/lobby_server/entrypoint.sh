#!/bin/sh
upload_stats.sh restore
while true; do upload_stats.sh; sleep 300; done &
exec lobby_server
