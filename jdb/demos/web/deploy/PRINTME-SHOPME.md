# Deploying printme and shopme

Two small apps on the JDWEB framework, each with its own user, folder, port,
database and nginx site, next to jdTrakr on the same box. The jdBasic build is
the one DEPLOY.md describes (HTTP + SQLite, headless).

| app | port | folder | database |
|---|---|---|---|
| printme | 8082 | /opt/printme | printme.db |
| shopme | 8083 | /opt/shopme | shopme.db |

Take another port in the app's JSON and its nginx file when one is in use
(`ss -ltnp`).

## Files of one app

Shown for printme; shopme is the same with its name.

```bash
scp jdb/demos/web/printme.jdb jdb/demos/web/printme.json lib/jdweb.jdb lib/tmpl.jdb lib/secret.jdb you@your-vps:/tmp/printme/
scp -r jdb/demos/web/jdweb_tpl jdb/demos/web/printme_tpl jdb/demos/web/printme_static you@your-vps:/tmp/printme/

sudo useradd --system --home /opt/printme --shell /usr/sbin/nologin printme
sudo mkdir -p /opt/printme
sudo cp -r /tmp/printme/. /opt/printme/
sudo cp /path/to/jdBasic /opt/printme/
sudo chown -R printme:printme /opt/printme
```

## Config

Edit `/opt/<app>/<app>.json` on the box; the copy in the repository carries
placeholders only.

- `"secure": true`, since the site is served over HTTPS.
- `"admin"`: the one name that manages users, and in printme decides requests.
- `"users"`: the names that may sign in besides the admin. They are created
  on the first start, while the database has no user yet; after that users
  are added and removed on the Users page by the admin only.
- printme, `"order_admin_only": true`: only the admin changes the order.
- printme, `"printers"`: the printers, each with a `key` (letters and digits)
  and a `name`. The request form then has a box to choose one, and the list
  filters by printer as well as by state. A request keeps its printer as long
  as the key stays; a database from before the printers puts all requests on
  the first one at the next start.
- shopme, `"lists"`: the lists, each with a `key` (letters and digits) and a
  `name`. Renaming a list keeps its items as long as the key stays.

## Before the switch

The apps and their tests were written against the jdBasic build of the
repository. With the binary that runs on the box, run both tests first
(they start the app on a database of their own, on ports 18482 and 18483):

```bash
JDBASIC_PATH=lib /path/to/jdBasic jdb/demos/web/printme_test.jdb
JDBASIC_PATH=lib /path/to/jdBasic jdb/demos/web/shopme_test.jdb
```

Expect 61 and 40 passed checks. A build older than the type name `VARIANT`
(jdBasic 1.2) refuses the sources with "unknown type 'VARIANT'"; the
interpreter does not need the declaration, so the copies on the box go
without it, and the tests are run on those copies:

```bash
sed -i -E 's/ AS VARIANT//g' *.jdb
```

## Service, nginx, certificate

```bash
sudo cp printme.service /etc/systemd/system/
sudo systemctl daemon-reload && sudo systemctl enable --now printme
sudo cp nginx-webapps-ratelimit.conf /etc/nginx/conf.d/webapps-ratelimit.conf   # once, for both apps
sudo cp nginx-printme.conf /etc/nginx/sites-available/printme   # set server_name and port
sudo ln -s /etc/nginx/sites-available/printme /etc/nginx/sites-enabled/
sudo nginx -t && sudo systemctl reload nginx
sudo certbot --nginx -d printme.example.com
```

The site file limits every client address: 5 sign-in attempts a minute, 10
requests a second, 20 connections, 64 KB a request, short timeouts for slow
senders; a client over a limit gets 429. This slows guessing and a single
flooding address. It does not absorb a distributed flood; that needs a
network in front of the box.

Until the admin has signed in, keep the site closed to everyone else: put
`allow <your address>; deny all;` into both `location` blocks, and take it
out afterwards. Inside the locations the certificate check of certbot still
gets through.

The pages carry inline scripts, so the policy needs their hashes; after every
change of a template:

```bash
CONF=/etc/nginx/sites-available/printme TPLDIRS="/opt/printme/printme_tpl /opt/printme/jdweb_tpl" ./update_csp.sh
```

## First sign-in

A name has no password until its first sign-in, which sets it. Until then
anyone who knows the name can claim it, so the admin signs in right after the
service starts, and every user soon after. The admin clears a user's password
on the Users page ("Passwort zurücksetzen"); the admin's own is cleared in the
database: `UPDATE users SET salt = NULL, pass_hash = NULL WHERE name = '...'`
and `DELETE FROM sessions WHERE username = '...'`.

## Check

```bash
systemctl is-active printme
curl -s -o /dev/null -w '%{http_code}\n' http://127.0.0.1:8082/login   # 200
curl -s -o /dev/null -w '%{http_code}\n' http://127.0.0.1:8082/zzz     # 404
```

Then open the site in a browser: a page that stays empty with no server error
is the policy blocking a script whose hash is missing.

## Home screen

With `"icons": true` in the config the pages link `/manifest.json` and the
icons in `<app>_static/`, so "Add to Home Screen" on a phone gives the app
its own icon and opens it without the browser bars. The icons are drawn by
`webapp_icons.jdb`; run it again after changing the drawing.

## Backup

`webapp_backup.sh <app>` writes an encrypted snapshot of the database to
`/var/backups/<app>/` and keeps the newest 48. Per app, once:

```bash
sudo install -o printme -g printme -m 750 webapp_backup.sh /opt/printme/
sudo install -o printme -g printme -m 644 backup_snap.jdb /opt/printme/
sudo install -o printme -g printme -m 600 /path/to/passphrase /opt/printme/.backup_pass
sudo install -d -o printme -g printme -m 700 /opt/printme/.gnupg
sudo install -d -o printme -g printme -m 755 /var/backups/printme
```

and in `/etc/cron.d/printme-backup`:

```
PATH=/usr/local/bin:/usr/bin:/bin
23 * * * * printme /opt/printme/webapp_backup.sh printme >> /var/backups/printme/backup.log 2>&1
```

Pull the `.gpg` files to another machine from time to time. Restore:
`gpg -d --passphrase-file .backup_pass <file> | gunzip > restored.db`.
Without the passphrase the snapshots cannot be read, so keep a copy of it
off the box.
