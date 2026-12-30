#!/bin/bash
# Only for the throwaway Debian container created by the Release job.
set -euo pipefail
test -f /.dockerenv
test "$(dpkg-query -W -f='${Status}' aperture)" = 'install ok installed'
test "$(cat /opt/aperture/Resources/Installation)" = deb
test -x /usr/bin/aperture
test -f /usr/share/applications/aperture.desktop
test -f /usr/share/icons/hicolor/scalable/apps/aperture.svg
temp="$(mktemp -d)"
trap 'rm -rf "$temp"' EXIT
export HOME="$temp" APERTURE_HOME="$temp/data" APERTURE_NODE_DIR="$temp/nodes" YASIP_PLUGIN_DIR="$temp/plugins"
mkdir -p "$APERTURE_HOME" "$APERTURE_NODE_DIR" "$YASIP_PLUGIN_DIR"
aperture-cli graph run examples/Aperture-Branches.aproj "$temp/result.fits" > "$temp/graph.json"
test -s "$temp/result.fits"
aperture-cli convert "$temp/result.fits.fz" "$temp/result.fits"
aperture-cli inspect "$temp/result.fits.fz"
/opt/aperture/Resources/NodeSDK/bin/teyra --version
aperture-mcp --version
dpkg --remove aperture
test ! -e /usr/bin/aperture
test ! -L /usr/bin/aperture-mcp
test ! -e /usr/share/applications/aperture.desktop
test ! -e /opt/aperture/Aperture
test -s "$temp/result.fits"
