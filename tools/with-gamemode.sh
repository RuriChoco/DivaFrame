#!/bin/sh
# Run only the game command with GameMode. Preserve the existing preload list.
set -e
export DIVA_GAMEMODE_REQUEST=unavailable
if [ "${DIVA_GAMEMODE:-1}" = 0 ]; then
    export DIVA_GAMEMODE_REQUEST=disabled
elif command -v gamemoderun >/dev/null 2>&1; then
    export DIVA_GAMEMODE_REQUEST=gamemoderun
    exec gamemoderun "$@"
else
    # Steam Runtime 4 exposes the host's client libraries under /run/host
    # but omits gamemoderun. Preload the client too, so auto can find it.
    for lib in /run/host/usr/lib64 /run/host/usr/lib/x86_64-linux-gnu; do
        if [ -r "$lib/libgamemode.so.0" ] && [ -r "$lib/libgamemodeauto.so.0" ]; then
            export DIVA_GAMEMODE_REQUEST=host-libraries
            export LD_PRELOAD="$lib/libgamemode.so.0:$lib/libgamemodeauto.so.0${LD_PRELOAD:+:$LD_PRELOAD}"
            break
        fi
    done
fi
exec "$@"
