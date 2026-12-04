#!/bin/sh
set -eu

server_dir=$(CDPATH= cd "$(dirname "$0")" && pwd)
if [ "$#" -eq 0 ]; then
    set -- --config "$server_dir/config.json" serve
fi

exec "${PYTHON:-python3}" -u "$server_dir/run_server.py" "$@"
