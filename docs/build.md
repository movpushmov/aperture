# Building Aperture

End users can download a [desktop release](https://github.com/movpushmov/aperture/releases/latest). All three builds contain a Teyra compiler, its standard library and the WebAssembly tools used by the node editor.

## Build the macOS app

Use an Apple Silicon Mac with macOS 27.2 or later and Xcode command line tools. Install Homebrew packages for the native libraries, build tools and the Go updater. Use Python 3.10+ and Go 1.23+.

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

The release host is an Apple Silicon Mac. Choose one SDK source.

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

The Windows and Linux scripts verify package digests from [MSYS2](../windows/msys.json) and [Debian plus Wasmtime](../linux/debian.json). `APERTURE_MSYS_CACHE` and `APERTURE_LINUX_CACHE` may point to persistent download caches. Linux uses CPU image processing. Windows supports Vulkan and Direct3D, and macOS supports Metal.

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
```

On Windows, run `python windows/verify.py` followed by the Windows archive path. On Debian 13, install the [desktop dependencies](../README.md), `unzip`, `xvfb`, `xauth`, `x11-utils` and `fonts-dejavu-core`. Run `bash linux/verify.sh` followed by the Linux archive path.

## Publish a stable release

1. Configure an isolated, disposable ARM64 macOS runner with the label `aperture`, the full build toolchain above and the variables for either SDK source in the runner environment. Limit the runner to trusted release code. Keep credentials and personal data off this machine.
2. Set the stable version in [project.json](../project.json), [version.te](../src/aperture/version.te), [Info.plist](../macos/Info.plist), [app.rc](../windows/app.rc) and [the Windows readme](../windows/README.txt). Increment the numeric build number in both platform resources. Run `python3 scripts/version.py` to check consistency.
3. From the default branch, choose **Actions → Release → Run workflow**. Leave **publish** off for a test run. The [workflow](../.github/workflows/release.yml) builds four ZIP files and `SHA256SUMS`. Separate hosted jobs exercise the Windows and Debian packages.
4. Enable **publish** to ship a new version. Only the hosted publishing job has write access. It refuses duplicate tags or older versions, creates a draft for the exact commit and compares every uploaded asset with its [GitHub SHA-256 digest](https://docs.github.com/en/rest/releases/assets). If all match, it marks the release as latest. An interrupted upload can leave a draft for manual review.

Local builds use `movpushmov/aperture` by default. Set `APERTURE_REPOSITORY=owner/repository` at build time to select another public repository. Actions uses the current repository. The updater reads [the latest stable release](https://docs.github.com/en/rest/releases/releases#get-the-latest-release) and expects a tag like `v1.2.3` and an exact platform ZIP name. A checksum guards against download corruption. The current builds rely on the publishing repository for authenticity.
