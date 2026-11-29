#!/bin/sh
# psp2i_server's container start-up:
#   - /data/config gets the default config files that are not there yet (edited ones are kept);
#     the first drop tables shipped (placeholder data), if unedited, become the current ones;
#   - PUID / PGID (optional): the server runs as that user and owns /data (Synology: your DSM user's ids);
#   - PSP2I_ADMIN_USER / PSP2I_ADMIN_PASSWORD (optional): that admin account is created if it does
#     not exist yet (a password of at least 8 characters), for signing in to the web panel;
#   - then the server, from /data, with the container's arguments (compose "command"), console off.
set -e

echo "psp2i-server container (entrypoint 2026-11-30): starting"

DATA=/data
DEFAULTS=/usr/local/share/psp2i_server/config

mkdir -p "$DATA/config"
for f in "$DEFAULTS"/*; do
    [ -f "$f" ] || continue        # files only: a NAS's own folders (Synology's @eaDir) are not config
    name=$(basename "$f")
    [ -e "$DATA/config/$name" ] || cp "$f" "$DATA/config/$name"
done

# The first drop_tables.json shipped (version 1: placeholder data, before the game's own tables) is
# replaced by the current one (the game's tables, by area, filled in by the games), but only if it's
# exactly that file: edited tables are kept. The old file is kept beside it as a .bak.
OLD_DROPS=64aa22544a6c3ff09f82fbc0e49caf5b2f859d9b5e3842b0ef55dd922daf9c81
DROPS="$DATA/config/drop_tables.json"
if [ -f "$DROPS" ] && [ "$(sha256sum "$DROPS" | cut -c1-64)" = "$OLD_DROPS" ]; then
    mv "$DROPS" "$DROPS.v1-placeholder.bak"
    cp "$DEFAULTS/drop_tables.json" "$DROPS"
    echo "drop_tables.json: the old placeholder tables replaced by the game's (the old file: drop_tables.json.v1-placeholder.bak)"
fi

RUN=""
if [ -n "$PUID" ] && [ "$PUID" != "0" ]; then
    chown -R "$PUID:${PGID:-$PUID}" "$DATA"
    RUN="su-exec $PUID:${PGID:-$PUID}"
fi

cd "$DATA"

if [ -n "$PSP2I_ADMIN_USER" ] && [ -n "$PSP2I_ADMIN_PASSWORD" ]; then
    # "already exists" after the first start: not an error here
    $RUN psp2i_server --add-admin "$PSP2I_ADMIN_USER" "$PSP2I_ADMIN_PASSWORD" || true
fi

exec $RUN psp2i_server --no-console "$@"
