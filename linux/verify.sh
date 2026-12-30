#!/bin/bash
# Exercise a release extracted on a clean Debian desktop.
set -euo pipefail
project="$(cd "$(dirname "$0")/.." && pwd)"
archive="$(realpath "$1")"
temp="$(mktemp -d)"
trap 'rm -rf "$temp"' EXIT
cd "$temp"
export HOME="$temp" APERTURE_HOME="$temp/data" APERTURE_NODE_DIR="$temp/nodes" YASIP_PLUGIN_DIR="$temp/plugins"
mkdir -p "$APERTURE_HOME" "$APERTURE_NODE_DIR" "$YASIP_PLUGIN_DIR"
unzip -q "$archive"
cli="$PWD/Aperture/aperture-cli"
./Aperture/aperture-update --version
python3 -B "$project/tests/mcp_session.py" "$PWD/Aperture/Resources/aperture-mcp"
./Aperture/Resources/NodeSDK/bin/teyra --version
"$cli" graph run "$project/examples/Aperture-Branches.aproj" rgb.fits > graph.json
test -s rgb.fits
"$cli" convert --checksum fits rgb.fits.fz rgb.fits
"$cli" verify-fits --require rgb.fits.fz
"$cli" convert restored.fits rgb.fits.fz
"$cli" inspect restored.fits
"$cli" node compile "$project/examples/teyra-gain/gain.te" example.gain Gain gain.anode 1.25
"$cli" pack create mixed.apack gain.anode Aperture/Resources/Examples/linear-gain.yasip-plugin
"$cli" pack install mixed.apack
"$cli" plugin apply yasip.linear-gain rgb.fits bright.fits 1.5
"$cli" inspect bright.fits
export TEYRA_UI_GPU=off
xvfb-run -a -s "-screen 0 1440x900x24" bash -ec '
  ./Aperture/Aperture "$1" &
  pid=$!
  trap "kill $pid 2>/dev/null || true" EXIT
  for attempt in {1..30}; do
    kill -0 "$pid"
    if xwininfo -root -tree | grep -Eq "Апертура|Aperture"; then exit 0; fi
    sleep 1
  done
  echo "Desktop window did not open" >&2
  exit 1
' desktop "$project/examples/Aperture-Branches.aproj"
