#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
platform="$1"
output="$2"
repo="${APERTURE_REPOSITORY:-movpushmov/aperture}"
version=$(python3 scripts/version.py)
printf '%s\n' "$repo" | grep -Eq '^[a-zA-Z0-9_-]+/[a-zA-Z0-9_.-]+$' || exit 1
flags="-s -w -X main.repository=$repo -X main.version=$version -X main.platform=$platform"
case "$platform" in
    macOS-arm64) GOOS=darwin GOARCH=arm64 ;;
    Windows-x64) GOOS=windows GOARCH=amd64 flags="$flags -H=windowsgui" ;;
    Linux-x64) GOOS=linux GOARCH=amd64 ;;
    *) exit 1 ;;
esac
export GOOS GOARCH CGO_ENABLED=0
cd updater
go build -trimpath -buildvcs=false -ldflags "$flags" -o "$output" .
