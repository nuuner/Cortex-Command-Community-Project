#!/bin/sh
# Run: sh test_upload_stats.sh  (uses a fake curl; no network)
here=$(cd "$(dirname "$0")" && pwd)
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
cat > "$T/fakecurl" <<'EOS'
#!/bin/sh
echo "$@" >> "$FAKE_LOG"
while [ $# -gt 0 ]; do
  case $1 in --upload-file) cp "$2" "$FAKE_BODY.$(date +%s%N 2>/dev/null || echo $$)$$.$RANDOM" ;; esac
  last=$1; shift
done
echo "$last" >> "$FAKE_LOG.urls"
[ -z "$FAKE_FAIL" ]
EOS
cat > "$T/failcurl" <<'EOS'
#!/bin/sh
exit 22
EOS
chmod +x "$T/fakecurl" "$T/failcurl"
export B2_KEY_ID=kid B2_APP_KEY=appkey STATS_FILE_KEY=testkey STATS_DIR="$T/stats" \
  STATS_ENDPOINT=https://example.invalid STATS_BUCKET=bkt FAKE_LOG="$T/log" FAKE_BODY="$T/body"
fails=0
check() { if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; fails=$((fails+1)); fi; }
reset() { rm -rf "$T/stats" "$T"/log* "$T"/body*; mkdir "$T/stats"; }
cur=$(date -u +%Y-%m-%d-%H)

reset
echo old > "$T/stats/2020-01-02-03.log"; echo cur > "$T/stats/$cur.log"; echo x > "$T/stats/other.log"
STATS_CURL="$T/fakecurl" sh "$here/upload_stats.sh"
check "old file uploaded to YYYY/MM/DD/HH.log.enc" 'rg -q "https://example.invalid/bkt/2020/01/02/03.log.enc" "$T/log.urls"'
check "current-hour file uploaded to its object" 'rg -q "/bkt/$(echo $cur | sed "s|-|/|g").log.enc" "$T/log.urls"'
check "non-matching file ignored" '[ "$(wc -l < "$T/log.urls" | tr -d " ")" = 2 ]'
check "old file deleted" '[ ! -e "$T/stats/2020-01-02-03.log" ]'
check "current file kept" '[ -e "$T/stats/$cur.log" ]'
check "other.log kept" '[ -e "$T/stats/other.log" ]'
ok=0
for b in "$T"/body.*; do
  [ "$(openssl enc -d -aes-256-cbc -pbkdf2 -pass env:STATS_FILE_KEY -in "$b")" = old ] && ok=1
done
check "body decrypts to original" '[ $ok = 1 ]'
check "key not in curl args" '! rg -q testkey "$T/log"'

reset
echo old > "$T/stats/2020-01-02-03.log"
STATS_CURL="$T/failcurl" sh "$here/upload_stats.sh"
check "failed upload keeps plain file" '[ -e "$T/stats/2020-01-02-03.log" ]'

reset
echo old > "$T/stats/2020-01-02-03.log"
STATS_FILE_KEY= STATS_CURL="$T/fakecurl" sh "$here/upload_stats.sh"
check "unset key uploads nothing" '[ ! -e "$T/log" ] && [ -e "$T/stats/2020-01-02-03.log" ]'

[ $fails = 0 ] && echo "all passed" || { echo "$fails failed"; exit 1; }
