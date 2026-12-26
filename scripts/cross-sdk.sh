# Sourced from the project root by the Windows and Linux build scripts.
if [ -n "${APERTURE_SDK_APP:-}" ]; then
    : "${APERTURE_SDK_ARCHIVES:?Point APERTURE_SDK_ARCHIVES to the matching ZIP files and SHA256SUMS}"
    APERTURE_SDK_APP="$(cd "$APERTURE_SDK_APP" && pwd)"
    APERTURE_SDK_ARCHIVES="$(cd "$APERTURE_SDK_ARCHIVES" && pwd)"
    export APERTURE_SDK_APP APERTURE_SDK_ARCHIVES
    compiler="$APERTURE_SDK_APP/Contents/Resources/NodeSDK/bin/teyra"
    "$compiler" --version | grep -Fq '0.106.0'
else
    teyra="${TEYRA_ROOT:?Set TEYRA_ROOT or use the public SDK from an existing release}"
    compiler="${YASIP_COMPILER:-$teyra/bin/teyra}"
fi
test -x "$compiler"
test -s "$(dirname "$compiler")/std/.teyra-standard-bundle.json"
