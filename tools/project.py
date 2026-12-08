"""Build, package, deploy, and launch Dark Reign in Windows Sandbox."""

import argparse
import hashlib
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess
import sys
import tempfile
import uuid


ROOT = Path(__file__).resolve().parents[1]
ARTIFACTS = ROOT / "artifacts"
BUILD = ARTIFACTS / "build"
BUILD_NINJA = ARTIFACTS / "build-ninja-x64"
DIST = ARTIFACTS / "dist" / "darkreign"
NATIVE_EXE = "dkreign-re.exe"
NATIVE_RUNTIME = ROOT / "runtime" / "future-of-war"
DEFAULT_INSTALL = Path(r"C:\Games\Dark Reign")
PACKED_SHA256 = "b85498ce12fdddd80f0ee7473630e8afd5e5d14682273f49a7d5490cea72acef"
GOG_HOTFIX_SHA256 = "0a4cb66129108d625a54eaba641210090dc842162816ea935ea7e37da3c50361"
SDL2 = ARTIFACTS / "dependencies" / "SDL2"
SDL2_TAG = "release-2.32.10"
SDL2_REVISION = "5d249570393f7a37e037abf22cd6012a4cc56a71"
SDL2_D3D_PATCH = ROOT / "tools/patches/sdl2-disable-windows-d3d-loaders.patch"
SDL2_WINDOWS_VIDEO_PRISTINE = "0109de90ab8ca0590a69067f7fbd0247f399fc036919c566bb2077b8ce4fa284"
SDL2_WINDOWS_VIDEO_PATCHED = "bc99632398b5b9374f1bb9ef95e5f90b7d31ba1d422fdc421385cadc2a058fa6"
SDL2_MIXER = ARTIFACTS / "dependencies" / "SDL2_mixer"
SDL2_MIXER_TAG = "release-2.8.1"
SDL2_MIXER_REVISION = "171eb2d420d5643e4ee11514a06e04a41a463bbd"
LIBSMACKER = ARTIFACTS / "dependencies" / "libsmacker"
LIBSMACKER_REVISION = "76094fb9c8e98bd5fac982c504e8d9aeff3ece01"
LIBSMACKER_PATCH = ROOT / "tools/patches/libsmacker-bounded-records.patch"
LIBSMACKER_PRISTINE = "bcfc02e9f3b53685a9ca46f46399ecf8af1e73f88831f6cf788ecbda320b9e91"
LIBSMACKER_PATCHED = "59c902282317f6e62bc76ab5fb24471c8509937584f0123fd55ecb5d991bb182"
ANET = ARTIFACTS / "dependencies" / "anet"
ANET_URL = "http://kegel.com/anet/anet-0.10.tar.gz"
ANET_ARCHIVE = ARTIFACTS / "dependencies" / "anet-0.10.tar.gz"
ANET_SHA256 = "e21cb8e30e482214949fbd99a35009e6f87a2a62e9489d07e426ab1509787851"
ANET_PATCH = ROOT / "tools/patches/anet-0.10-win64-static.patch"
ANET_PATCH_MARKER = "DarkReignRE: win64 static anet2 + Linux LP64 nonblocking UDP; host-loss v1"

NATIVE_ROOT_FILES = ("TACTICS.CFG", "LAYOUT.CFG", "servers.dat")
SCENARIO_DIRS = frozenset(("campaign", "fixed", "mission", "multi", "single"))
BASE_MISSIONS = (
    *(f"M{number:02}{side}" for number in range(1, 13) for side in "FI"),
    "M13T", "T1", "T2", "T3", "T4",
)
STOCK_MISSIONS = (*BASE_MISSIONS, *(f"{prefix}{number}" for prefix in ("FGX", "SH") for number in range(1, 8)))
# Expansion files are copied when present; the native runtime probes for usable Expansion data.
NATIVE_REQUIRED_DATA = (
    "dark/PACKMAN.CFG",
    *(f"dark/deftxt/{name}.TXT"
      for name in ("ANIMATE", "BUILD", "DAMAGE", "GENERAL", "OVERLAY", "OVLEFF", "TRNEFF", "UNITS", "WEAPON")),
    "dark/graphics/SPRITES.FTG", "dark/graphics/FOGTILE.FOG", "dark/graphics/INTFACE/MOUSE.CRS",
    "dark/sndfx/SOUNDS.FTG",
    "dark/local/GAMEMSG.TXT", "dark/local/MLSTRING.CFG",
    "dark/shell/PACKMAN.CFG", "dark/shell/shellCFG.h", "dark/shell/shell.rld",
    "dark/shell/shell.rli", "dark/shell/SOUNDS.FTG",
    "dark/scenario/CAMPAIGN/DEFAULT/TACTICS.MAP", "dark/scenario/CAMPAIGN/DEFAULT/TACTICS.SCN",
    "dark/scenario/MULTI/2bah/2bah.map", "dark/scenario/MULTI/2bah/2bah.scn",
    "dark/scenario/MULTI/2bah/tactics.mm",
    *(f"dark/scenario/FIXED/{mission}/{mission}.{extension}"
      for mission in BASE_MISSIONS for extension in ("map", "scn")),
)
NATIVE_ASSET_TYPES = {
    "aip": {".aip", ".fsm", ".h"},
    "deftxt": {".txt"},
    "deftxtex": {".txt"},
    "graphics": {".act", ".bmp", ".cfg", ".crs", ".fog", ".ftg", ".pal", ".pcx", ".til"},
    "local": {".txt", ".cfg"},
    "movies": {".smk"},
    "scenario": {".add", ".aip", ".brf", ".cfg", ".end", ".fsm", ".ftg", ".map", ".mm", ".pcx", ".scn", ".txt", ".wav"},
    "shell": {".txt", ".smk", ".pcx", ".cfg", ".rld", ".rli", ".ftg"},
    "sndfx": {".ftg"},
}


def run(command, timeout=120, **kwargs):
    return subprocess.run([str(arg) for arg in command], cwd=ROOT, timeout=timeout,
                          check=True, **kwargs)


def sha256(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def vs_installation():
    vswhere = Path(os.environ["ProgramFiles(x86)"]) / "Microsoft Visual Studio/Installer/vswhere.exe"
    if not vswhere.is_file():
        return None
    installation = run([vswhere, "-latest", "-products", "*", "-requires",
                        "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
                        "-property", "installationPath"], capture_output=True, text=True).stdout.strip()
    return Path(installation) if installation else None


def cmake_path():
    if executable := shutil.which("cmake"):
        return executable
    installation = vs_installation()
    executable = installation / "Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe" if installation else None
    if not executable or not executable.is_file():
        raise RuntimeError("Install Visual Studio 2022 C++ x64 tools and CMake.")
    return executable


def ninja_path():
    if executable := shutil.which("ninja"):
        return executable
    installation = vs_installation()
    executable = installation / "Common7/IDE/CommonExtensions/Microsoft/CMake/Ninja/ninja.exe" if installation else None
    if executable and executable.is_file():
        return str(executable)
    return None


def msvc_x64_env():
    if os.environ.get("VSCMD_ARG_TGT_ARCH", "").lower() == "x64" and shutil.which("cl"):
        return None
    installation = vs_installation()
    if not installation:
        raise RuntimeError("Install Visual Studio 2022 C++ x64 tools to use Ninja builds.")
    for name in ("vcvars64.bat", "vcvarsx86_amd64.bat"):
        script = installation / "VC/Auxiliary/Build" / name
        if script.is_file():
            output = subprocess.run(
                f'call "{script}" >nul && set',
                shell=True, cwd=ROOT, capture_output=True, text=True, timeout=60, check=True,
            ).stdout
            env = {}
            for line in output.splitlines():
                if "=" in line:
                    key, value = line.split("=", 1)
                    if key:
                        env[key] = value
            return env
    raise RuntimeError("Could not locate MSVC x64 vcvars script in Visual Studio installation.")


def default_parallel():
    return max(1, os.cpu_count() or 4)


def is_reparse(metadata):
    return (stat.S_ISLNK(metadata.st_mode) or
            getattr(metadata, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT)


def plain_metadata(path, predicate):
    try:
        metadata = path.lstat()
    except FileNotFoundError:
        raise RuntimeError(f"Missing Future of War input: {path}") from None
    if not predicate(metadata.st_mode) or is_reparse(metadata):
        raise RuntimeError(f"Future of War input is not a plain file or directory: {path}")
    return metadata


def required_file(root, relative):
    path = root / relative
    for directory in reversed(path.parents):
        if directory != root and directory.is_relative_to(root):
            plain_metadata(directory, stat.S_ISDIR)
    if not plain_metadata(path, stat.S_ISREG).st_size:
        raise RuntimeError(f"Empty Future of War input: {path}")
    return path


def verify_hash(path, expected):
    if (actual := sha256(path)) != expected:
        raise RuntimeError(f"Future of War SHA-256 mismatch for {path}: expected {expected}, found {actual}")


def packed_input(install):
    plain_metadata(install, stat.S_ISDIR)
    executable = required_file(install, "dkreign.exe")
    if sha256(executable) != GOG_HOTFIX_SHA256:
        verify_hash(executable, PACKED_SHA256)
    return executable


def validate_native_assets(root):
    plain_metadata(root, stat.S_ISDIR)
    for relative in (*NATIVE_ROOT_FILES, *NATIVE_REQUIRED_DATA):
        required_file(root, relative)


def allowed_native_asset(relative, directory, root_files):
    parts = tuple(part.lower() for part in relative.parts)
    if len(parts) == 1:
        return parts[0] in (("dark", "music") if directory else (name.lower() for name in root_files))
    if parts[0] == "music":
        return not directory and len(parts) == 2 and re.fullmatch(r"track[0-9]{2}\.ogg", parts[1]) is not None
    if parts[0] != "dark":
        return False
    if len(parts) == 2:
        return parts[1] in (NATIVE_ASSET_TYPES if directory else ("packman.cfg", "packmnex.cfg"))
    if parts == ("dark", "shell", "shellcfg.h"):
        return not directory
    if parts[1] == "scenario":
        if parts[2] not in SCENARIO_DIRS or (len(parts) == 3 and not directory):
            return False
        if parts[2] == "fixed" and len(parts) >= 4 and (
            parts[3].upper() not in STOCK_MISSIONS or (len(parts) == 4 and not directory)
        ):
            return False
    extensions = NATIVE_ASSET_TYPES.get(parts[1], ())
    return (bool(extensions) and (directory or relative.suffix.lower() in extensions) and
            not {"addon", "backup", "mods", "save", "temp"}.intersection(parts[2:]))


def native_asset_files(root, directory, root_files, reject_unlisted=False):
    for path in directory.iterdir():
        relative = path.relative_to(root)
        metadata = path.lstat()
        if is_reparse(metadata):
            if reject_unlisted or any(allowed_native_asset(relative, kind, root_files) for kind in (False, True)):
                raise RuntimeError(f"Linked Future of War asset refused: {path}")
            continue
        is_directory = stat.S_ISDIR(metadata.st_mode)
        if allowed_native_asset(relative, is_directory, root_files):
            if is_directory:
                yield from native_asset_files(root, path, root_files, reject_unlisted)
                continue
            if stat.S_ISREG(metadata.st_mode):
                yield path, relative
                continue
        if reject_unlisted:
            raise RuntimeError(f"Unexpected file or directory in Future of War staging: {path}")


def validate_native_stage():
    validate_native_assets(NATIVE_RUNTIME)
    for _ in native_asset_files(NATIVE_RUNTIME, NATIVE_RUNTIME, NATIVE_ROOT_FILES, reject_unlisted=True):
        pass


def deploy_native(install):
    packed_input(install)
    validate_native_assets(install)
    source, destination = install.resolve(), NATIVE_RUNTIME.resolve()
    if source.is_relative_to(destination) or destination.is_relative_to(source):
        raise RuntimeError("The Future of War installation and staging directory must be separate.")
    NATIVE_RUNTIME.parent.mkdir(parents=True, exist_ok=True)
    plain_metadata(NATIVE_RUNTIME.parent, stat.S_ISDIR)
    if NATIVE_RUNTIME.exists() or NATIVE_RUNTIME.is_symlink():
        plain_metadata(NATIVE_RUNTIME, stat.S_ISDIR)
    # Never merge with a previous stage. Keep it intact if copying the new tree fails.
    with tempfile.TemporaryDirectory(prefix="future-of-war-", dir=NATIVE_RUNTIME.parent) as temporary:
        fresh = Path(temporary) / "new"
        fresh.mkdir()
        for path, relative in native_asset_files(install, install, NATIVE_ROOT_FILES):
            target = fresh / relative
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(path, target)
        old = Path(temporary) / "old"
        if NATIVE_RUNTIME.exists():
            NATIVE_RUNTIME.rename(old)
        try:
            fresh.rename(NATIVE_RUNTIME)
        except OSError:
            if old.exists():
                old.rename(NATIVE_RUNTIME)
            raise
    print(f"Staged Future of War assets in {NATIVE_RUNTIME}")


def ensure_dk_data(install=DEFAULT_INSTALL):
    executable = packed_input(install)
    generated = ROOT / "src/re/dk_data.cpp"
    ARTIFACTS.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="dk-data-", dir=ARTIFACTS) as temporary:
        expected = Path(temporary) / generated.name
        run([sys.executable, "-B", ROOT / "tools/research/extract_dk_data.py",
             "--input", executable, "--output", expected], timeout=120)
        if not generated.is_file() or generated.read_bytes() != expected.read_bytes():
            expected.replace(generated)


def patch_sdl2_windows_video():
    source = SDL2 / "src/video/windows/SDL_windowsvideo.c"

    def digest():
        # Git on Windows may check out the same pinned content with CRLF.
        return hashlib.sha256(source.read_bytes().replace(b"\r\n", b"\n")).hexdigest()

    if not source.is_file():
        raise RuntimeError(f"Missing pinned SDL2 source: {source}")
    before = digest()
    if before == SDL2_WINDOWS_VIDEO_PATCHED:
        return
    if before != SDL2_WINDOWS_VIDEO_PRISTINE:
        raise RuntimeError(f"Conflicting SDL2 source: {source} is neither pristine nor exactly patched "
                           f"(SHA-256 {before}). Preserve local changes before preparing SDL2.")
    patch = SDL2_D3D_PATCH.read_bytes().replace(b"\r\n", b"\n")
    run(["git", "-C", SDL2, "apply", "-"], input=patch)
    if digest() != SDL2_WINDOWS_VIDEO_PATCHED:
        raise RuntimeError(f"SDL2 patch did not produce the expected source: {source}")


def acquire_source(path, repository, tag, revision):
    if not path.exists():
        path.parent.mkdir(parents=True, exist_ok=True)
        run(["git", "clone", "--quiet", "--depth", "1", "--branch", tag, repository, path], timeout=180)
    actual = run(["git", "-C", path, "rev-parse", "HEAD"], capture_output=True, text=True).stdout.strip()
    if actual != revision:
        raise RuntimeError(f"{path.name} identity mismatch: {actual}")


def prepare_libsmacker():
    if not LIBSMACKER.exists():
        LIBSMACKER.parent.mkdir(parents=True, exist_ok=True)
        run(["git", "-c", "core.autocrlf=false", "clone", "--quiet", "--no-checkout",
             "https://github.com/greg-kennedy/libsmacker.git", LIBSMACKER], timeout=180)
        run(["git", "-C", LIBSMACKER, "-c", "core.autocrlf=false",
             "checkout", "--quiet", "--detach", LIBSMACKER_REVISION])
    actual = run(["git", "-C", LIBSMACKER, "rev-parse", "HEAD"], capture_output=True, text=True).stdout.strip()
    if actual != LIBSMACKER_REVISION:
        raise RuntimeError(f"libsmacker identity mismatch: {actual}")
    source = LIBSMACKER / "smacker.c"
    before = sha256(source)
    if before == LIBSMACKER_PATCHED:
        return
    if before != LIBSMACKER_PRISTINE:
        raise RuntimeError(f"Conflicting libsmacker source: {source} (SHA-256 {before})")
    patch = LIBSMACKER_PATCH.read_bytes().replace(b"\r\n", b"\n")
    run(["git", "-C", LIBSMACKER, "-c", "core.autocrlf=false", "apply", "--whitespace=error", "-"], input=patch)
    verify_hash(source, LIBSMACKER_PATCHED)


def ensure_anet():
    header = ANET / "h/anet.h"
    marker = ANET_PATCH_MARKER.encode("ascii")
    if header.is_file() and marker in header.read_bytes():
        return
    ANET.parent.mkdir(parents=True, exist_ok=True)
    if not ANET_ARCHIVE.is_file():
        with tempfile.TemporaryDirectory(dir=ANET.parent) as temp:
            download = Path(temp) / ANET_ARCHIVE.name
            run(["curl.exe", "--fail", "--silent", "--show-error", "--location",
                 "--output", download, ANET_URL], timeout=120)
            verify_hash(download, ANET_SHA256)
            download.replace(ANET_ARCHIVE)
    verify_hash(ANET_ARCHIVE, ANET_SHA256)
    with tempfile.TemporaryDirectory(dir=ANET.parent) as temp:
        extracted = Path(temp) / ANET.name
        extracted.mkdir()
        run(["tar", "-xzf", ANET_ARCHIVE, "-C", extracted, "--strip-components=1"], timeout=60)
        patch = ANET_PATCH.read_bytes().replace(b"\r\n", b"\n")
        run(["git", "-c", "core.autocrlf=false", "apply", "--whitespace=error",
             f"--directory={extracted.relative_to(ROOT).as_posix()}", "-"], input=patch)
        if marker not in (extracted / "h/anet.h").read_bytes():
            raise RuntimeError(f"ANet patch did not produce the expected source: {header}")
        old = Path(temp) / "old"
        if ANET.exists():
            ANET.rename(old)
        try:
            extracted.rename(ANET)
        except OSError:
            if old.exists():
                old.rename(ANET)
            raise


def build(targets=None, parallel=None, generator="vs2022", config="Release", skip_configure=False, install=DEFAULT_INSTALL):
    ensure_dk_data(install)
    acquire_source(SDL2, "https://github.com/libsdl-org/SDL.git", SDL2_TAG, SDL2_REVISION)
    patch_sdl2_windows_video()
    acquire_source(SDL2_MIXER, "https://github.com/libsdl-org/SDL_mixer.git",
                   SDL2_MIXER_TAG, SDL2_MIXER_REVISION)
    prepare_libsmacker()
    ensure_anet()
    cmake = cmake_path()
    jobs = default_parallel() if parallel is None else parallel
    if generator == "ninja":
        ninja = ninja_path()
        if not ninja:
            raise RuntimeError("Ninja executable not found on PATH or in Visual Studio BuildTools.")
        build_dir = BUILD_NINJA
        env = msvc_x64_env()
        configured = (build_dir / "CMakeCache.txt").is_file() and (build_dir / f"build-{config}.ninja").is_file()
        if not skip_configure or not configured:
            run([cmake, "-S", ROOT, "-B", build_dir, "-G", "Ninja Multi-Config",
                 f"-DCMAKE_MAKE_PROGRAM={ninja}", "-DCMAKE_CXX_COMPILER=cl",
                 "-DCMAKE_POLICY_DEFAULT_CMP0141=NEW", "-DCMAKE_MSVC_DEBUG_INFORMATION_FORMAT=Embedded"],
                env=env, timeout=180)
        command = [cmake, "--build", build_dir, "--config", config, "--parallel", str(jobs)]
        if targets:
            command.extend(["--target", *targets])
        run(command, env=env, timeout=600)
        return build_dir / config
    build_dir = BUILD
    cache = build_dir / "CMakeCache.txt"
    configured = cache.is_file()
    platform = "CMAKE_GENERATOR_PLATFORM:INTERNAL=x64"
    native_cache = configured and platform in cache.read_text(encoding="utf-8").splitlines()
    need_configure = not skip_configure or not native_cache
    if need_configure:
        configure = [cmake, "-S", ROOT, "-B", build_dir, "-G", "Visual Studio 17 2022", "-A", "x64"]
        if configured and not native_cache:
            configure.append("--fresh")
        run(configure, timeout=180)
    command = [cmake, "--build", build_dir, "--config", config, "--parallel", str(jobs)]
    if targets:
        command.extend(["--target", *targets])
    run(command, timeout=600)
    return build_dir / config


def package_release(binary):
    """Publish only release files, without replacing user files or following links."""
    names = (NATIVE_EXE, "README-RUN.txt", "SHA256SUMS.txt")
    previous = DIST / "darkreign.exe"
    for directory in (ARTIFACTS, DIST.parent, DIST):
        if directory.exists() or directory.is_symlink():
            metadata = directory.lstat()
            if (not stat.S_ISDIR(metadata.st_mode) or
                    getattr(metadata, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT):
                raise RuntimeError(f"Package directory is not a plain directory: {directory}")
        else:
            directory.mkdir()
    for entry in DIST.iterdir():
        metadata = entry.lstat()
        if (entry.name not in (*names, previous.name) or not stat.S_ISREG(metadata.st_mode) or
                getattr(metadata, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT):
            raise RuntimeError(f"Unexpected package entry; left untouched: {entry}")
    if previous.exists():
        manifest = DIST / names[2]
        expected = f"{sha256(previous)}  {previous.name}"
        if not manifest.is_file() or expected not in manifest.read_text(encoding="ascii").splitlines():
            raise RuntimeError(f"Unexpected package entry; left untouched: {previous}")

    with tempfile.TemporaryDirectory(prefix="native-package-", dir=DIST.parent) as staging:
        staging = Path(staging)
        shutil.copy2(binary, staging / names[0])
        shutil.copyfile(ROOT / "README.md", staging / names[1])
        (staging / names[2]).write_text("".join(
            f"{sha256(staging / name)}  {name}\n" for name in names[:2]
        ), encoding="ascii", newline="\n")
        for name in names:
            (staging / name).replace(DIST / name)
        previous.unlink(missing_ok=True)
    print(f"Packaged {DIST}")
    print(f"{NATIVE_EXE} SHA-256: {sha256(DIST / NATIVE_EXE)}")


def launch_native():
    import sandbox

    binary = BUILD / "Release" / NATIVE_EXE
    validate_native_stage()
    if not binary.is_file():
        raise RuntimeError(f"Standalone Sandbox executable is missing: {binary}")
    if not sandbox.sandbox_environments():
        sandbox.open_sandbox(mode="native")
        sandbox.wait_ready(120)
    lifecycle = sandbox.read_json(sandbox.LIFECYCLE)
    if lifecycle["session"] != sandbox.read_json(sandbox.EXCHANGE / "session.json")["session"]:
        raise RuntimeError("Sandbox lifecycle/session mismatch.")
    sandbox_id = str(uuid.UUID(lifecycle["id"]))
    if not any(env["Id"] == sandbox_id for env in sandbox.sandbox_environments()):
        raise RuntimeError("The active Sandbox is not the prepared project Sandbox.")
    if lifecycle.get("mode") != "native":
        raise RuntimeError("Close the comparison Sandbox before starting native play.")
    if sha256(binary) != sha256(sandbox.NATIVE_BIN / NATIVE_EXE):
        raise RuntimeError("The build changed; close the native Sandbox and run again to stage it.")
    command = (r"powershell.exe -NoProfile -ExecutionPolicy Bypass -File "
               r"C:\DarkReignRE\Source\Tools\guest-native-startup.ps1 -Interactive -WaitSeconds 5")
    return subprocess.run(["wsb.exe", "exec", "--id", sandbox_id, "--run-as", "ExistingLogin",
                           "--command", command], cwd=ROOT, timeout=120).returncode


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("setup", "build", "deploy", "run", "package"))
    parser.add_argument("--install", type=Path, help=f"Owned target install (default: {DEFAULT_INSTALL}).")
    parser.add_argument("--mode", choices=("native",), default="native")
    parser.add_argument("--target", action="append", dest="targets",
                        help="Build specific CMake target(s); may be passed multiple times.")
    parser.add_argument("--parallel", type=int, default=None,
                        help="Parallel build job count (defaults to CPU count).")
    parser.add_argument("--generator", choices=("vs2022", "ninja"), default="vs2022",
                        help="CMake generator: vs2022 (default, artifacts/build) or ninja (artifacts/build-ninja-x64).")
    parser.add_argument("--config", default="Release", help="Build configuration (default: Release).")
    parser.add_argument("--skip-configure", action="store_true",
                        help="Skip CMake configure when CMakeCache.txt already exists.")
    args = parser.parse_args()
    if args.parallel is not None and args.parallel < 1:
        parser.error("parallel must be >= 1")
    if args.action == "setup" and (args.generator != "vs2022" or args.config != "Release"):
        parser.error("setup requires VS2022 Release so native Sandbox play uses artifacts/build/Release")
    if args.action == "package" and (args.generator != "vs2022" or args.config != "Release" or args.targets):
        parser.error("package builds the VS2022 Release x64 native target only")
    install = args.install or DEFAULT_INSTALL
    if args.action == "setup":
        validate_native_assets(install)
    if args.action in ("setup", "build"):
        build(targets=args.targets, parallel=args.parallel, generator=args.generator,
              config=args.config, skip_configure=args.skip_configure, install=install)
    if args.action in ("setup", "deploy"):
        deploy_native(install)
    if args.action == "package":
        output = build(targets=["darkreign"], parallel=args.parallel or 1,
                       skip_configure=args.skip_configure, install=install)
        package_release(output / NATIVE_EXE)
    if args.action == "run":
        return launch_native()
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        raise SystemExit(str(error))
