# Building Aperture

End users can download a [desktop release](https://github.com/movpushmov/aperture/releases/latest). All three builds contain a Teyra compiler, its standard library and the WebAssembly tools used by the node editor.

To publish through GitHub Actions, go directly to [Publish a stable release](#publish-a-stable-release). The instructions below cover local builds.

## Build the macOS app

Use an Apple Silicon Mac with macOS 27.2 or later and Xcode command line tools. Install Homebrew packages for the native libraries, build tools, updater and MCP server. Use Python 3.10+ and Go 1.23+.

```sh
brew install python go cmake llvm lld zstd lz4 libgit2
```

The `APERTURE_SDK_APP` option takes the compiler and UI library from an existing matching desktop build. Run the following from the checkout with Aperture installed in Applications.

```sh
export APERTURE_SDK_APP=/Applications/Aperture.app
./build-macos.sh
open dist/Aperture.app
dist/aperture-cli graph run examples/Aperture-Branches.aproj rgb.fits
```

The script builds CFITSIO from a pinned source archive. It validates the example plugins, checks the app signature and compiles a sample node with developer tools removed from the search path.

## Build all three targets

For local builds, use an Apple Silicon Mac. Set `APERTURE_BUILD_JOBS=1` in the environment to serialize dependency downloads and the CFITSIO compilation on a busy host. Choose one SDK source.

- **Public release**. Use the matching macOS application, Windows and Linux ZIPs, and `SHA256SUMS` from the same trusted release. Set `APERTURE_SDK_APP` as above and point `APERTURE_SDK_ARCHIVES` at the directory containing the two ZIPs and the checksum file. Each cross-build verifies its archive, reuses the Teyra UI library, compiler and matching standard modules, then rebuilds Aperture itself. This path works for changes to the editor and the processing code. To change the native Teyra UI adapter, use the source SDK.
- **Source SDK**. For a first release or an SDK upgrade, unset `APERTURE_SDK_APP` and point `TEYRA_ROOT` at a matching **Teyra 0.106.0 Release Preview** source checkout with `bin/teyra`, `bin/std` and `bin/libteyra_ui_native.dylib`. The Teyra source repository is currently private. Keep it outside this checkout.

```sh
brew install mingw-w64 cairo little-cms2 libidn2 glslang
python3 scripts/version.py
python3 scripts/release.py --check-source
./build-macos.sh
./build-windows.sh
./build-linux.sh
version="$(python3 scripts/version.py)"
python3 scripts/package.py dist/Aperture.app Aperture.app "dist/Aperture-$version-macOS-arm64.zip"
python3 scripts/release.py
(cd dist/release && shasum -a 256 -c SHA256SUMS)
```

Use a clean checkout. The source archive follows the Git index in a repository and an explicit list of public directories in a source ZIP. Keep new source files in the index before packaging. The release scanner rejects local paths, known credential formats, unsafe archive entries and private build files. Review the final diff and assets as well.

The Windows and Linux scripts verify package digests from [MSYS2](../windows/msys.json) and [Debian plus Wasmtime](../linux/debian.json). `APERTURE_MSYS_CACHE` and `APERTURE_LINUX_CACHE` may point to persistent download caches. Linux and Windows use Vulkan where available. Windows can also use Direct3D 12 or 11. macOS uses Metal. The image worker checks the device with known Float32 samples and can fall back to the CPU.

## Run the tests

```sh
if [ -n "${APERTURE_SDK_APP:-}" ]; then
    compiler="$APERTURE_SDK_APP/Contents/Resources/NodeSDK/bin/teyra"
else
    compiler="$TEYRA_ROOT/bin/teyra"
fi
export YASIP_CFITSIO_LIBRARY="$PWD/dist/libcfitsio.dylib"
export TEYRA_UI_LIBRARY="$PWD/dist/Aperture.app/Contents/MacOS/libteyra_ui_native.dylib"
"$compiler" check . --all-targets
"$compiler" check src/cli.te --all-targets
"$compiler" test tests --jobs 1 --memory-check
python3 -m unittest discover -s scripts
export APERTURE_RELEASE_DIR="$PWD/dist/release"
export APERTURE_VERSION="$(python3 scripts/version.py)"
(cd updater && go vet ./... && go test -count=1 ./...)
(cd src/mcp && go vet ./... && go test -race -count=1 ./...)
python3 -B tests/mcp_session.py dist/Aperture.app/Contents/MacOS/aperture-mcp
```

The [MCP server](mcp.md) is a stdio adapter written in Go with no external modules. It runs the bundled Teyra CLI as a separate process. The integration test uses a temporary profile and needs the complete application, including the node SDK. It verifies the public protocol, graph transactions, image output, measurements, Teyra node compilation and export.

For the live editor test, run `python3 -B tests/macos_mcp_session.py dist/Aperture.app --language en` on a Mac with a desktop session. Repeat with `--language ru`. The test builds an instrumented copy in a temporary directory, opens a sample project, grants and revokes access, and checks a preview, A/B comparison, native Undo and a stale draft. The test input stays in that copy.

On Windows, run `python windows/verify.py` followed by the Windows archive path. On Debian 13, install the [desktop dependencies](../README.md), `unzip`, `xvfb`, `xauth`, `x11-utils` and `fonts-dejavu-core`. Run `bash linux/verify.sh` followed by the Linux archive path.

## Build clean-install packages

Each installer is built from the corresponding tested ZIP in dist. Run the installer script on the host used to package that platform.

| Output | Host | Command |
| --- | --- | --- |
| EXE and MSI | Debian 13 with Python, wixl, msitools, NSIS and gcc-mingw-w64-x86-64-win32 | `python3 scripts/installers.py Windows-x64` |
| DEB | Linux with Python and dpkg-deb | `python3 scripts/installers.py Linux-x64` |
| DMG | macOS with Python and hdiutil | `python3 scripts/installers.py macOS-arm64` |

The Windows wizard embeds the same MSI offered to managed desktops. Windows Installer owns the files and Start menu shortcut in either case. The MSI backs up only known package files and the shortcut during a managed upgrade or repair. A rollback restores missing files before discarding the temporary copy. The release job tests each installer on a clean Windows runner, including a deliberate failure after writing files, a missing executable, an upgrade and an uninstall. Debian installs dependencies through APT and verifies the CLI and compiler before removal. macOS mounts the image read-only, checks the application signature and verifies the Applications shortcut.

## Publish a stable release

1. Open [Actions → Release](https://github.com/movpushmov/aperture/actions/workflows/release.yml), select **Run workflow** and keep the default branch selected.
2. Leave **Version** blank to use the next patch number. If the checkout already declares a newer version, that number wins. To select a minor or major release, enter a stable version such as `0.4.0`.
3. Leave **Publish** checked to release. Clear it for a read-only rehearsal. Click **Run workflow**.

All jobs use GitHub-hosted machines. The [SDK setup](../scripts/hosted-sdk.sh) downloads Teyra from the pinned v0.3.10 assets and checks their SHA-256 digests before extraction. Keep that release available. To upgrade the compiler, update the SDK version and hashes together, then test with **Publish** cleared.

The [workflow](../.github/workflows/release.yml) uses Apple Silicon for the macOS build and Ubuntu for the Windows and Linux builds. It runs Teyra tests, exercises the Windows build on Windows and opens the Linux build on Debian 13. The `aperture-release` artifact contains the portable ZIPs, EXE, MSI, DMG, DEB, source archive and `SHA256SUMS` for 14 days.

Only a manual run with **Publish** checked can update the branch or create a release. After the checks pass, the publishing job confirms that the branch still points to the tested commit. It commits the version files if necessary, uploads all nine files to a draft, verifies their sizes and GitHub digests, then marks the release as latest. If the branch moved, start a fresh run. A failed upload leaves the draft available for inspection.

Local builds use `movpushmov/aperture` by default. Set `APERTURE_REPOSITORY=owner/repository` at build time to select another public repository. Actions uses the current repository. The updater reads [the latest stable release](https://docs.github.com/en/rest/releases/releases#get-the-latest-release) and expects a tag like `v1.2.3` and a matching platform package. Portable installations and macOS use the ZIP. Windows Installer and Debian installations use MSI and DEB respectively. A checksum guards against download corruption. The current builds rely on the publishing repository for authenticity.

## Website

The [Aperture website](https://movpushmov.dev/aperture/) is a static page in `site/`. Build into a fresh directory with Python 3.10 or newer. The builder also includes both editor screenshots and the downloadable examples from this repository.

```sh
python3 scripts/build_site.py --preview dist/site-preview
python3 -m http.server 8000 --bind 127.0.0.1 --directory dist/site-preview
```

For production, use the public release metadata to embed working links for offline API fallback.

```sh
gh api repos/movpushmov/aperture/releases/latest | python3 scripts/build_site.py dist/site
```

Serve the contents of `dist/site/` at `/aperture/`. The page can discover a newer complete release through the public GitHub API. No GitHub credentials or build tools are needed on the web server. Use `?lang=ru` or `?lang=en` to share a specific language.

The [Helix Nebula](https://www.eso.org/public/images/eso0907a/) is credited to ESO and the [Orion Nebula](https://www.eso.org/public/images/eso1103a/) to ESO/Igor Chekalin. Both use [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/). The page crops the photos and adjusts the displayed channels or brightness. [Manrope](https://fontsource.org/fonts/manrope) is served locally under the [SIL Open Font License 1.1](../site/assets/manrope-OFL.txt).
