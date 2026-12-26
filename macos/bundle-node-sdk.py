"""Assemble a relocatable, offline Teyra -> WebAssembly toolchain at build time."""
from pathlib import Path
import os
import shutil
import subprocess
import sys

sdk = Path(sys.argv[1]).resolve()
compiler = Path(sys.argv[2]).resolve()
arch = os.uname().machine
brew = Path("/opt/homebrew/opt" if arch == "arm64" else "/usr/local/opt")
llvm = Path(os.getenv("APERTURE_LLVM_PREFIX", brew / "llvm"))
lld = Path(os.getenv("APERTURE_LLD_PREFIX", brew / "lld"))
bins, libs, licenses = (sdk / name for name in ("bin", "lib", "licenses"))
for path in (bins, libs, licenses):
    path.mkdir(parents=True, exist_ok=True)
def output(*args):
    return subprocess.check_output(args, text=True)
def require(condition, message):
    if not condition:
        raise SystemExit(message)
def linked(path):
    return [s.strip().split(" (compatibility")[0] for s in output("/usr/bin/otool", "-L", path).splitlines()[1:] if s.strip()]
def system(name):
    return name.startswith(("/usr/lib/", "/System/Library/"))
def resolve(name, parent):
    if name.startswith("@rpath/"):
        for base in [parent.parent, parent.parent.parent / "lib", llvm / "lib", lld / "lib"]:
            path = base / name[7:]
            if path.is_file():
                return path.resolve()
    if name.startswith("@loader_path/"):
        return (parent.parent / name[13:]).resolve()
    require(name.startswith("/"), f"Unsupported load command {name} in {parent}")
    return Path(name).resolve()

sources = {}
def stage(src, dest):
    src = src.resolve()
    if dest in sources:
        require(sources[dest] == src, f"Conflicting copies of {dest.name}")
        return
    sources[dest] = src
    require(src.is_file(), f"Missing compiler component {src}")
    arches = output("/usr/bin/lipo", "-archs", src).split()
    require(arch in arches, f"Missing {arch} in {src}")
    if len(arches) == 1:
        shutil.copyfile(src, dest)
    else:
        subprocess.check_call(["/usr/bin/lipo", src, "-thin", arch, "-output", dest])
    dest.chmod(0o755)
    if dest.name == 'teyra':
        subprocess.check_call(['/usr/bin/strip', '-S', dest])
    changes = []
    names = linked(src)
    if dest.parent == libs:
        names = names[1:]   # LC_ID_DYLIB
        changes += ["-id", "@loader_path/" + dest.name]
    for name in names:
        if system(name):
            continue
        dependency = resolve(name, src)
        target = libs / dependency.name
        stage(dependency, target)
        changes += ["-change", name, "@loader_path/" + os.path.relpath(target, dest.parent)]
    commands = output("/usr/bin/otool", "-l", src).splitlines()
    for i, command in enumerate(commands):
        if command.strip() == "cmd LC_RPATH":
            rpath = commands[i + 2].strip()[5:].split(" (offset ")[0]
            changes += ["-delete_rpath", rpath]
    if changes:
        subprocess.check_call(["/usr/bin/install_name_tool", *changes, dest])
    for name in linked(dest):
        require(system(name) or (name.startswith("@loader_path/") and resolve(name, dest).is_file()), f"Unresolved dependency {name}")
    subprocess.check_call(["/usr/bin/codesign","--force","--sign","-",dest])
    subprocess.check_call(["/usr/bin/codesign","--verify","--strict",dest])

stage(Path(sys.argv[3]), bins / "git-reader")
stage(compiler, bins / "teyra")
stage(llvm / "bin/opt", bins / "opt")
stage(llvm / "bin/llvm-objdump", bins / "llvm-objdump")
stage(lld / "bin/wasm-ld", bins / "wasm-ld")
std = compiler.parent / "std"
require(std.is_dir(), f"Expected a matching Teyra standard library at {std}")
subprocess.check_call([sys.executable, Path(__file__).resolve().parents[1]/"scripts/stage-std.py", std, bins/"std"])
for root, file, name in [(llvm, "LICENSE.TXT","LLVM"), (lld, "LICENSE.TXT","LLD")]:
    shutil.copyfile(root / file, licenses / (name + ".txt"))
for path, src in sources.items():
    if path.name.startswith("libgit2."):
        shutil.copyfile(src.parent.parent / "COPYING", licenses / "libgit2.txt")
    if path.name.startswith("libssl."):
        shutil.copyfile(src.parent.parent / "LICENSE.txt", licenses / "OpenSSL.txt")
    if path.name.startswith("libssh2."):
        shutil.copyfile(src.parent.parent / "COPYING", licenses / "libssh2.txt")
    if path.name.startswith("libllhttp."):
        for file in ("LICENSE", "LICENSE-MIT"):
            shutil.copyfile(src.parent.parent / file, licenses / ("llhttp-" + file + ".txt"))
    if path.name.startswith("libz3."):
        shutil.copyfile(src.parent.parent / "LICENSE.txt", licenses / "Z3.txt")
    if path.name.startswith("libzstd."):
        shutil.copyfile(src.parent.parent / "LICENSE", licenses / "Zstandard.txt")
for file in ("licenses/Teyra.txt", "LICENSE", "LICENSE.txt", "LICENSE.md"):
    source = compiler.parent.parent / file
    if source.is_file():
        shutil.copyfile(source, licenses / "Teyra.txt")
        break
require((licenses / "Teyra.txt").is_file(), "Missing Teyra license")
print(f"Node SDK: {len(sources)} signed components, {output(bins/'teyra','--version').strip()}")
