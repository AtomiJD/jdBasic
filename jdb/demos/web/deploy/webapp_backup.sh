#!/usr/bin/env bash
# Encrypted snapshot of the SQLite database of one web app.
#   webapp_backup.sh <app>          run as the app's user, hourly from cron
#
# Reads /opt/<app>/<app>.db through jdBasic (VACUUM INTO, a consistent copy
# while the app runs), packs it with gzip and encrypts it with gpg (AES256,
# passphrase in /opt/<app>/.backup_pass), and writes
# /var/backups/<app>/<app>-<utc time>.db.gz.gpg. The newest KEEP files stay.
# The folder is readable for other users, so a pull from another machine
# needs no access to /opt/<app>; the files are of use only with the passphrase.
set -euo pipefail

APP="${1:?usage: webapp_backup.sh <app>}"
HOME_DIR="/opt/$APP"
DB="$HOME_DIR/$APP.db"
JDB="$HOME_DIR/jdBasic"
SNAP_JDB="$HOME_DIR/backup_snap.jdb"
OUT="/var/backups/$APP"
PASS="$HOME_DIR/.backup_pass"
export GNUPGHOME="$HOME_DIR/.gnupg"
KEEP="${KEEP:-48}"

exec 9>"$HOME_DIR/.backup.lock"
flock -n 9 || { echo "backup already running, skip"; exit 0; }

ts=$(date -u +%Y%m%dT%H%M%SZ)
work=$(mktemp -d "/tmp/$APP-bk.XXXXXX")
trap 'rm -rf "$work"' EXIT
snap="$work/$APP-$ts.db"

"$JDB" "$SNAP_JDB" "$DB" "$snap"
[ -s "$snap" ] || { echo "ERROR: snapshot empty or failed"; exit 1; }
grep -aq "SQLite format 3" "$snap" || { echo "ERROR: snapshot is not a sqlite database"; exit 1; }

gzip -9 "$snap"
gpg --batch --yes --no-tty --pinentry-mode loopback \
    --passphrase-file "$PASS" \
    --symmetric --cipher-algo AES256 \
    -o "$OUT/$APP-$ts.db.gz.gpg" "$snap.gz"
chmod 644 "$OUT/$APP-$ts.db.gz.gpg"

ls -1t "$OUT"/"$APP"-*.db.gz.gpg 2>/dev/null | tail -n +$((KEEP+1)) | xargs -r rm -f

echo "OK $(date -u +%FT%TZ) $APP-$ts.db.gz.gpg ($(stat -c%s "$OUT/$APP-$ts.db.gz.gpg") bytes)"
