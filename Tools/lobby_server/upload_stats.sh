#!/bin/sh
# One pass: encrypt each hourly stats file and PUT it to B2; drop plain files from past hours.
# "upload_stats.sh restore": fetch the current hour's object back into STATS_DIR (once, at container start).
[ -n "$B2_KEY_ID" ] && [ -n "$B2_APP_KEY" ] && [ -n "$STATS_FILE_KEY" ] && [ -n "$STATS_DIR" ] || exit 0
export STATS_FILE_KEY
umask 077
CURL=${STATS_CURL:-curl}
now=$(date -u +%Y-%m-%d-%H)
tmp=$(mktemp) || exit 0
trap 'rm -f "$tmp" "$tmp.d"' EXIT
objof() { echo "$1" | sed 's|^\(....\)-\(..\)-\(..\)-\(..\)$|\1/\2/\3/\4|'; }
if [ "$1" = restore ]; then
  f="$STATS_DIR/$now.log"
  [ -e "$f" ] && exit 0
  $CURL --fail --silent --show-error --max-time 60 --output "$tmp" --aws-sigv4 "aws:amz:eu-central-003:s3" \
    --user "$B2_KEY_ID:$B2_APP_KEY" "$STATS_ENDPOINT/$STATS_BUCKET/$(objof "$now").log.enc" &&
    openssl enc -d -aes-256-cbc -pbkdf2 -pass env:STATS_FILE_KEY -in "$tmp" -out "$tmp.d" &&
    # An upgrade can restore an hour written by a server that stored raw addresses.
    awk -F '\t' 'BEGIN { OFS = FS } NF >= 3 && ($2 !~ /^src1_[0-9a-f]+$/ || length($2) != 37) { $2 = "legacy" } { print }' "$tmp.d" > "$tmp" &&
    mkdir -p "$STATS_DIR" && mv "$tmp" "$f"
  exit 0
fi
for f in "$STATS_DIR"/*.log; do
  name=$(basename "$f" .log)
  case $name in
    [0-9][0-9][0-9][0-9]-[0-9][0-9]-[0-9][0-9]-[0-9][0-9]) ;;
    *) continue ;;
  esac
  obj=$(objof "$name").log.enc
  openssl enc -aes-256-cbc -pbkdf2 -salt -pass env:STATS_FILE_KEY -in "$f" -out "$tmp" || continue
  $CURL --fail --silent --show-error --max-time 60 --output /dev/null --aws-sigv4 "aws:amz:eu-central-003:s3" \
    --user "$B2_KEY_ID:$B2_APP_KEY" --upload-file "$tmp" \
    "$STATS_ENDPOINT/$STATS_BUCKET/$obj" || continue
  # names sort chronologically, so "<" means an earlier hour
  [ "$name" \< "$now" ] && rm -f "$f"
done
exit 0
