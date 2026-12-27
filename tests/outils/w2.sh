#!/bin/bash
exec timeout ${TMO:-90} env -i PATH=/usr/bin:/bin HOME=/root WINEPREFIX=/tmp/wp2 WINEDEBUG=${WD:--all} http_proxy=$HTTPS_PROXY https_proxy=$HTTPS_PROXY WINESERVER=/usr/lib/wine/wineserver64 /usr/lib/wine/wine64 "$@"
