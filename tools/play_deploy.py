"""Build the native game and copy it, with the staged game data, into a play folder.

The play folder is a plain directory the player runs from (double-click dkreign-re.exe).
The executable is copied under --exe-name (default: dkreign_Advanced.exe).
Nothing is ever deleted there: saves, logs and edited config files stay untouched.

    py -3 -B tools/play_deploy.py --install "<GOG install>" --to "<play folder>"
"""

import argparse
import shutil
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import project  # noqa: E402

# Settings the game itself rewrites; copy them only when the play folder has none yet.
KEEP_IF_PRESENT = {name.lower() for name in project.NATIVE_ROOT_FILES}


def same_file(source, target):
    if not target.is_file():
        return False
    a, b = source.stat(), target.stat()
    return a.st_size == b.st_size and int(a.st_mtime) == int(b.st_mtime)


def copy_tree(source_root, target_root):
    copied = 0
    for source in sorted(source_root.rglob("*")):
        if not source.is_file():
            continue
        relative = source.relative_to(source_root)
        target = target_root / relative
        if target.exists() and len(relative.parts) == 1 and relative.name.lower() in KEEP_IF_PRESENT:
            continue
        if same_file(source, target):
            continue
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, target)
        copied += 1
    return copied


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--install", type=Path, required=True, help="Unmodified GOG install (data source).")
    parser.add_argument("--to", type=Path, required=True, help="Play folder to fill and run from.")
    parser.add_argument("--no-build", action="store_true", help="Skip building; copy the last build.")
    parser.add_argument("--restage", action="store_true", help="Re-copy the game data from --install first.")
    parser.add_argument("--exe-name", default="dkreign_Advanced.exe",
                        help="File name of the executable in the play folder (default: dkreign_Advanced.exe).")
    parser.add_argument("--parallel", type=int, default=None, help="Parallel build jobs (default: CPU count).")
    args = parser.parse_args()

    install, play = args.install.resolve(), args.to.resolve()
    if play == install or play.is_relative_to(install) or install.is_relative_to(play):
        parser.error("--to must be a separate folder from --install")
    if play.is_relative_to(project.ROOT.resolve()):
        parser.error("--to must be outside the repository")

    if Path(args.exe_name).name != args.exe_name or not args.exe_name.lower().endswith(".exe"):
        parser.error("--exe-name must be a plain .exe file name")

    if not args.no_build:
        project.build(targets=["darkreign"], parallel=args.parallel, install=install)
    binary = project.BUILD / "Release" / project.NATIVE_EXE
    if not binary.is_file():
        raise RuntimeError(f"Build output is missing: {binary}")

    if args.restage or not project.NATIVE_RUNTIME.is_dir():
        project.deploy_native(install)
    project.validate_native_stage()

    play.mkdir(parents=True, exist_ok=True)
    copied = copy_tree(project.NATIVE_RUNTIME, play)
    executable = play / args.exe_name
    shutil.copy2(binary, executable)
    # Advanced: the settings launcher (prebuilt; launcher/build_launcher.sh rebuilds it).
    launcher = project.ROOT / "launcher" / "bin" / "DarkReign_Launcher.exe"
    if launcher.is_file() and not same_file(launcher, play / launcher.name):
        shutil.copy2(launcher, play / launcher.name)
        print(f"Launcher: {play / launcher.name}")
    print(f"Game data: {copied} file(s) updated in {play}")
    print(f"Executable: {executable}")
    print(f"SHA-256: {project.sha256(executable)}")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        raise SystemExit(str(error))
