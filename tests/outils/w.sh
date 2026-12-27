#!/bin/bash
exec timeout ${TMO:-60} env -i PATH=/usr/bin:/bin HOME=/root WINEPREFIX=/tmp/wp2 WINEDEBUG=${WD:--all} WINESERVER=/usr/lib/wine/wineserver64 /usr/lib/wine/wine64 "$@"
