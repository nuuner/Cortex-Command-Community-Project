#!/bin/sh
# One pass: encrypt each hourly stats file and PUT it to B2; drop plain files from past hours.
[ -n "$B2_KEY_ID" ] && [ -n "$B2_APP_KEY" ] && [ -n "$STATS_FILE_KEY" ] && [ -n "$STATS_DIR" ] || exit 0
export STATS_FILE_KEY
CURL=${STATS_CURL:-curl}
now=$(date -u +%Y-%m-%d-%H)
tmp=$(mktemp) || exit 0
trap 'rm -f "$tmp"' EXIT
for f in "$STATS_DIR"/*.log; do
  name=$(basename "$f" .log)
  case $name in
    [0-9][0-9][0-9][0-9]-[0-9][0-9]-[0-9][0-9]-[0-9][0-9]) ;;
    *) continue ;;
  esac
  obj=$(echo "$name" | sed 's|^\(....\)-\(..\)-\(..\)-\(..\)$|\1/\2/\3/\4|').log.enc
  openssl enc -aes-256-cbc -pbkdf2 -salt -pass env:STATS_FILE_KEY -in "$f" -out "$tmp" || continue
  $CURL --fail --silent --output /dev/null --aws-sigv4 "aws:amz:eu-central-003:s3" \
    --user "$B2_KEY_ID:$B2_APP_KEY" --upload-file "$tmp" \
    "$STATS_ENDPOINT/$STATS_BUCKET/$obj" || continue
  # names sort chronologically, so "<" means an earlier hour
  [ "$name" \< "$now" ] && rm -f "$f"
done
exit 0
