<p align="center">
  <img src=".github/assets/aperture.svg" width="88" height="88" alt="">
</p>

<h1 align="center">Aperture</h1>

<p align="center">
  A <b>Float32</b> astrophotography editor for Windows, Linux and macOS.<br>
  Combine monochrome channels and compare different edits in the same graph.
</p>

<p align="center">
  <a href="https://github.com/movpushmov/aperture/releases/latest"><img src="https://img.shields.io/github/v/release/movpushmov/aperture?label=release&amp;color=437ddc" alt="GitHub release"></a>
  <img src="https://img.shields.io/badge/platforms-Windows%20%7C%20Linux%20%7C%20macOS-437ddc" alt="Windows, Linux, macOS">
  <a href="APERTURE-NODES.md"><img src="https://img.shields.io/badge/nodes-Teyra%20%E2%86%92%20WASM-437ddc" alt="Teyra to WebAssembly"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-437ddc" alt="MIT"></a>
</p>

<p align="center">
  <a href="https://movpushmov.dev/aperture/?lang=en"><b>Website</b></a> ·
  <a href="https://github.com/movpushmov/aperture/releases/latest"><b>Download</b></a> ·
  <a href="https://github.com/movpushmov/aperture/raw/refs/heads/main/examples/Aperture-Branches.aproj">Sample project</a> ·
  <a href="docs/processing.ru.md">Processing guide</a> ·
  <a href="APERTURE-NODES.md">Nodes</a> ·
  <a href="PLUGINS.md">Plugins</a> ·
  <a href="https://github.com/movpushmov/aperture/issues">Issues</a>
</p>

<p align="center">
  <b>English</b> · <a href="README.ru.md">Русский</a>
</p>

<p align="center">
  <img src=".github/assets/graph-en.png" width="980" alt="Three monochrome channels feed one RGB image and three independent processing branches"><br>
  <sub>One RGB frame feeds stretch, star removal and denoise. Star removal returns a mask and a background.</sub>
</p>

## Start with a frame

1. Choose an installer from the [Aperture website](https://movpushmov.dev/aperture/?lang=en#get) or [GitHub Releases](https://github.com/movpushmov/aperture/releases/latest). For a portable copy, extract the matching ZIP into a writable folder and keep the application and its resources together.
2. Open the [sample project](examples/Aperture-Branches.aproj) or click **Add source frame** to load FITS or XISF data.
3. Select three monochrome frames for RGB or four for LRGB. Check the channel order before combining.
4. Drag from a blue image to a red operation, or click the two ports in turn. Connect the same image to another operation to compare results. Select any output to preview or export it.

| Platform | Fresh install | Portable ZIP |
| --- | --- | --- |
| Windows 10 or 11 on x64 | Run the EXE or use the MSI for deployment. Both install the same app. | `Aperture/Aperture.exe` |
| Linux on x64, tested on Debian 13 | From the download folder run `sudo apt install ./Aperture-*-Linux-x64.deb` with only one version present. | `./Aperture/Aperture` |
| macOS 27.2+ on Apple Silicon | Open the DMG and drag Aperture into Applications. | `Aperture.app` |

The Windows build is unsigned. The macOS build is ad hoc signed and has no Apple notarization. Each release includes `SHA256SUMS`. The DEB pulls in the necessary system packages through apt. For the portable ZIP on Debian 13, install the desktop dependencies before starting Aperture.

```sh
sudo apt install zenity libsdl3-0 libcurl4t64 libpangocairo-1.0-0 libgssapi-krb5-2
```

**Language** follows your system preferences at startup. Aperture uses the first supported language and falls back to English. Choose **System default**, **English** or **Русский** in **Settings → General → Interface language**. Changes take effect immediately and persist across launches.

**Updates** are available under **Settings → General → Check for updates**. Aperture checks the latest stable release on GitHub on request. It asks for confirmation and checks the size and SHA-256 of the download. Save your work and quit the editor before installing. Windows installations made with EXE or MSI use the EXE setup that wraps the same Windows Installer package. A DEB update opens the system package installer. Portable and macOS updates keep a copy of the previous version alongside the app.

If `Aperture.exe` is missing, close the editor and run the current Windows EXE installer again to repair it. Setup shows the log path on failure. For temporary access, extract the entire portable ZIP to a separate folder.

## What you can do

- **Calibrate and stack.** Match bias, dark and flat frames, review star measurements, align exposures and inspect rejection maps.
- **Work with linear data.** Inspect Float32 samples, preview faint detail with STF and adjust levels with **Hist** (Histogram Transform). Export TIFF, FITS and XISF as Float32.
- **[Use masks](examples/Aperture-Masks.agraph).** Connect a mask to the diamond on **Curves** to protect dark areas. Use **Apply Mask** to multiply a frame by the mask and keep the result as a separate image.
- **Branch and compare.** Split stars from the background, process each result independently and keep the original frame in the project.
- **Reuse your work.** Save an `.aproj` project or run a selected graph output from the command line. The [processing guide](docs/processing.ru.md) covers FITS, XISF, PixelMath, color, masks and batch integration.

## Working on the canvas

Drop FITS or XISF files onto the canvas, or copy several files in a file manager and press **⌘V**. On Windows and Linux, use **Ctrl** for **⌘** and **Alt** for **Option**.

| Action | Gesture |
| --- | --- |
| Select nodes | Drag a rectangle or click with **Shift** or **⌘**. **⌘A** selects all |
| Add to or subtract from the selection | Drag a rectangle with **Shift** to add or **Option** to subtract |
| Move or duplicate | Drag any selected node. Hold **Option** to drag a copy |
| Group, expand or collapse | **⌘G**. Use **⌘⇧G** to ungroup |
| Pan the canvas | Hold **Space** and drag |
| Cut, copy, paste | **⌘X**, **⌘C**, **⌘V**. Right-click the canvas to paste at a specific spot |
| Copy the preview as a picture | **⌘⌥C**. Paste a screenshot on the canvas with **⌘V** |
| Delete, undo, redo | **Delete** or **Backspace**, **⌘Z**, **⌘⇧Z** |

Select a branch and press **⌘G**. Its external inputs and outputs stay available on the subgraph card. Double-click to expand it in place. Use the **···** menu to rename or ungroup it.

Pasting in the graph restores nodes, settings and connections. Paste into a file manager to get the source files and any available FITS results. You can also drag them out of the window. Right-click the canvas and choose **Graph controls** for all shortcuts.

## Work with an agent

Select a blue image node, open **Settings → Agents & MCP** and connect Codex or another MCP client. Try asking “Bring out the faint dust, keep the star colors and show me two versions before applying one.”

The agent can inspect the pixels, build alternative branches and compare them at the same display scale. Review the resulting nodes on the canvas. One **Undo** reverts a committed graph edit. Access ends when you close the window.

[Set up MCP and explore the tools](docs/mcp.md)

## Write your own nodes

The editor compiles Teyra to WebAssembly offline. The compiler, standard library and WASM tooling ship with all three builds. Try the [gain example](examples/teyra-gain/gain.te).

```teyra
export native fn process_channel(value: f32, amount: f32): f32 {
    return value * amount;
}
```

Install a node (`.anode`), plugin (`.aplugin`) or mixed pack (`.apack`) from a file or GitHub in **Settings → Plugins**. Plugins can add controls, panels and their own workspaces. Review an extension before installing it.

[Node authoring](APERTURE-NODES.md) · [WASM plugin API](PLUGINS.md) · [Example pack](examples/teyra-gain/Orion.apack) · [Build and release](docs/build.md)

## License

Aperture is available under the [MIT License](LICENSE). Bundled dependencies retain their own licenses. The Orion Nebula tool previews use an [image by ESO/Igor Chekalin](src/aperture/assets/LICENSE-M42.txt) under CC BY 4.0. See [website credits](docs/build.md#website) for the photos and typeface.
