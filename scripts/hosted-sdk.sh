#!/bin/bash
# Bootstrap Teyra from one immutable, independently hashed set of desktop ZIPs.
set -euo pipefail
target="${1:?Missing target}"
sdk="${RUNNER_TEMP:?}/aperture-sdk"
mkdir -p "$sdk"
cd "$sdk"
version=0.3.10
base="https://github.com/movpushmov/aperture/releases/download/v$version"
cat > SHA256SUMS <<'HASHES'
09d0f4e186c6f80d9f4cb627e93a33aca47435b0b275facf4102392df797f606  Aperture-0.3.10-Linux-x64.zip
8d47fb820885fa0792e5a618e0d227f31e81a3d8855fa43be8934d5304e3f2a2  Aperture-0.3.10-Windows-x64.zip
13f9afa8743176909d2cc86a29196d09fbf203c70a948737453cfae0010cdd4c  Aperture-0.3.10-macOS-arm64.zip
HASHES

fetch_sdk() {
    local file="Aperture-$version-$1.zip"
    if [[ ! -f "$file" ]]; then
        curl --proto '=https' --proto-redir '=https' --fail --silent --show-error \
            --location --retry 4 --retry-all-errors --max-time 480 "$base/$file" -o "$file.tmp"
        mv "$file.tmp" "$file"
    fi
    grep -F "  $file" SHA256SUMS | shasum -a 256 -c -
}

case "$target" in
    macOS-arm64) host=macOS-arm64; app="$sdk/Aperture.app"; resources="$app/Contents/Resources" ;;
    Linux-x64|Windows-x64) host=Linux-x64; app="$sdk/Aperture"; resources="$app/Resources" ;;
    *) echo 'Unknown release platform' >&2; exit 1 ;;
esac
fetch_sdk "$host"
if [[ "$host" != "$target" ]]; then fetch_sdk "$target"; fi
unzip -qo "Aperture-$version-$host.zip"
compiler="$resources/NodeSDK/bin/teyra"
test "$(cat "$resources/Aperture.version")" = "$version"
"$compiler" --version | grep -F '0.106.0'
test -s "$(dirname "$compiler")/std/.teyra-standard-bundle.json"
{
    echo "APERTURE_SDK_ARCHIVES=$sdk"
    echo "APERTURE_SDK_APP=$app"
    echo "APERTURE_COMPILER=$compiler"
} >> "${GITHUB_ENV:?}"
