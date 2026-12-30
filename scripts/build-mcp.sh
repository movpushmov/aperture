#!/bin/sh
# A stdio server must keep its console handles, including on Windows.
set -eu
cd "$(dirname "$0")/.."
target="$1"
output="$2"
version=$(python3 scripts/version.py)
case "$target" in
    macOS-arm64) GOOS=darwin GOARCH=arm64 ;;
    Windows-x64) GOOS=windows GOARCH=amd64 ;;
    Linux-x64) GOOS=linux GOARCH=amd64 ;;
    *) exit 1 ;;
esac
export GOOS GOARCH CGO_ENABLED=0
cd src/mcp
go build -trimpath -buildvcs=false -ldflags "-s -w -X main.version=$version" -o "$output" .
