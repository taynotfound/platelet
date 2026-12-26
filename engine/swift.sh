#!/bin/sh
# Starts Hemoglobin, the engine for ordinary pages, for the browser: swift.sh FOLDER
exec "$(dirname "$(readlink -f "$0")")/hemo" --embed "$1"
