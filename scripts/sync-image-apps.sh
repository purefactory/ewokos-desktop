#!/bin/sh
# Fast in-place sync of /apps/* and /etc/desk/* configs into an existing ext3
# EwokOS disk image using e2fsprogs debugfs -w (typically < 0.15s, avoiding
# base-rootfs rdump and full 1 GiB mke2fs rebuilds when binaries didn't change).
#
# Checks existing directories first so `mkdir` is never called on an existing
# directory (which would leave an unconnected directory inode in debugfs).
set -eu

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

IMG="${1:-build/deploy/root_aarch64-desk.img}"
if [ -z "${E2FSPROGS:-}" ]; then
    for d in /opt/homebrew/opt/e2fsprogs/sbin /usr/local/opt/e2fsprogs/sbin /sbin /usr/sbin; do
        if [ -x "$d/debugfs" ]; then
            E2FSPROGS="$d"
            break
        fi
    done
fi
DEBUGFS="${E2FSPROGS:+$E2FSPROGS/}debugfs"

if [ ! -f "$IMG" ]; then
    echo "sync-image-apps: $IMG does not exist — run 'make deploy-image' first" >&2
    exit 1
fi

CMDS="$(mktemp /tmp/desk_debugfs_sync.XXXXXX)"
CHECK="$(mktemp /tmp/desk_debugfs_check.XXXXXX)"
NSHB_TMP="$(mktemp -d /tmp/desk_nshb.XXXXXX)"
trap 'rm -rf "$CMDS" "$CHECK" "$NSHB_TMP"' EXIT

PRECOMPILE_BIN="target/release/nsh-precompile"
if [ ! -x "$PRECOMPILE_BIN" ]; then
    cargo build --release -p nsh-precompile >/dev/null 2>&1 || true
fi
if [ -x "$PRECOMPILE_BIN" ]; then
    "$PRECOMPILE_BIN" "apps" "$NSHB_TMP"
fi

# Discover apps via apps/*/nsh.json (or NSH_APPS override)
if [ -n "${NSH_APPS:-}" ]; then
    APPS="$NSH_APPS"
else
    APPS=""
    for m in apps/*/nsh.json; do
        [ -f "$m" ] || continue
        a="$(basename "$(dirname "$m")")"
        APPS="$APPS $a"
    done
fi

# Collect all candidate directories we need to ensure exist
DIRS="/etc/desk /etc/desk/themes /usr/system /usr/system/wallpapers /apps"
if [ -d "apps/shared" ]; then
    DIRS="$DIRS /apps/shared"
fi
for app in $APPS; do
    [ -d "apps/$app" ] || continue
    DIRS="$DIRS /apps/$app"
    if [ -d "apps/$app/assets" ]; then
        DIRS="$DIRS /apps/$app/assets"
        for d in $(find "apps/$app/assets" -mindepth 1 -type d); do
            rel="${d#apps/$app/assets}"
            DIRS="$DIRS /apps/$app/assets$rel"
        done
    fi
done

# Query existing directories in a single debugfs invocation
for d in $DIRS; do
    printf 'stat "%s"\n' "$d" >> "$CHECK"
done
STAT_OUT="$("$DEBUGFS" -f "$CHECK" "$IMG" 2>&1 || true)"

dir_exists() {
    # debugfs outputs `stat "/path"` followed by `Inode:` if present, or `File not found` if absent.
    printf '%s\n' "$STAT_OUT" | awk -v target="$1" '
        index($0, "stat \"" target "\"") > 0 { hit = 1; next }
        hit && /^Inode:/ { found = 1; exit }
        hit && /File not found|stat "/ { exit }
        END { exit(found ? 0 : 1) }
    '
}

for d in $DIRS; do
    if ! dir_exists "$d"; then
        printf 'mkdir "%s"\n' "$d" >> "$CMDS"
    fi
done

emit_write() {
    # debugfs `write` refuses to overwrite existing files, so `rm` first (harmless if missing).
    printf 'rm "%s"\n' "$2" >> "$CMDS"
    printf 'write "%s" "%s"\n' "$1" "$2" >> "$CMDS"
}

# Sync /etc configs
emit_write "deploy/init0.rd" "/etc/init0.rd"
emit_write "deploy/desk.json" "/etc/desk.json"
emit_write "deploy/display.json" "/etc/display.json"
for cfg in fonts.json shell.json theme.json session.json apps.json; do
    emit_write "deploy/$cfg" "/etc/desk/$cfg"
done
for th in deploy/themes/*.json; do
    [ -f "$th" ] || continue
    emit_write "$th" "/etc/desk/themes/$(basename "$th")"
done
for wp in deploy/assets/wallpapers/*.jpg deploy/assets/wallpapers/*.jpeg deploy/assets/wallpapers/*.png; do
    [ -f "$wp" ] || continue
    emit_write "$wp" "/usr/system/wallpapers/$(basename "$wp")"
done

# Sync shared CSS-token theme modules
SYNC_COUNT=0
if [ -d "apps/shared" ]; then
    for f in apps/shared/*.tsx apps/shared/*.ts apps/shared/*.jsx apps/shared/*.js; do
        case "$f" in *.test.*|*'*'*) continue ;; esac
        [ -f "$f" ] || continue
        emit_write "$f" "/apps/shared/$(basename "$f")"
        SYNC_COUNT=$((SYNC_COUNT + 1))
    done
fi

# Sync all apps
for app in $APPS; do
    [ -d "apps/$app" ] || continue
    for f in "apps/$app"/*.tsx "apps/$app"/*.ts "apps/$app"/*.jsx "apps/$app"/*.js "apps/$app/nsh.json"; do
        case "$f" in *.test.*|*'*'*) continue ;; esac
        [ -f "$f" ] || continue
        emit_write "$f" "/apps/$app/$(basename "$f")"
        SYNC_COUNT=$((SYNC_COUNT + 1))
    done
    if [ -f "$NSHB_TMP/$app/bundle.nshb" ]; then
        emit_write "$NSHB_TMP/$app/bundle.nshb" "/apps/$app/bundle.nshb"
        SYNC_COUNT=$((SYNC_COUNT + 1))
    fi
    if [ -d "apps/$app/assets" ]; then
        find "apps/$app/assets" -type f | while IFS= read -r f; do
            rel="${f#apps/$app/assets/}"
            emit_write "$f" "/apps/$app/assets/$rel"
        done
    fi
done

"$DEBUGFS" -w -f "$CMDS" "$IMG" >/dev/null 2>&1
echo "synced apps ($APPS) + configs into $IMG ($SYNC_COUNT app files, in-place)"
