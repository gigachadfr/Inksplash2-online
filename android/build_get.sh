#!/bin/bash
# libinkget.so, the program of the app that receives the game (server/cmd/inksplash2-get): GET of build.sh.
#   build_get.sh OUT        -> OUT/arm64-v8a/libinkget.so
# A plain program, named like a library: Android only lets an app run what came in its APK as one. The addresses of the server are found by
# the app (Receive.java): a program without the system's libraries cannot ask Android for them.
set -euo pipefail
O="$(mkdir -p "${1:?OUT}" && cd "$1" && pwd)"
cd "$(dirname "$(readlink -f "$0")")/../server"
CGO_ENABLED=0 GOOS=android GOARCH=arm64 go build -trimpath -ldflags "-s -w" -o "$O/arm64-v8a/libinkget.so" ./cmd/inksplash2-get
ls -l "$O"/arm64-v8a/libinkget.so
