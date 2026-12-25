#!/bin/sh
# Starts the program that waits for web push messages; `$1` is the folder with the browser's socket.
exec "$(dirname "$(readlink -f "$0")")/run.sh" push "$1"
