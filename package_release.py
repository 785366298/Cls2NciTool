"""Assemble the public v2.8.1 files from reviewed inputs, then seal and verify them."""
import argparse
from hashlib import sha256
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent
REPORT = "验证报告-v2.8.1.md"
EXE = "Cls2NciTool.exe"
MANIFEST = "SHA256SUMS.txt"
FILES = sorted((
    EXE, "README.md", "MAPPING.md", REPORT, "build.sh", "app.rc",
    "assets/app.manifest", "assets/cls2nci.ico",
    "cls2nci_core.c", "cls2nci_core.h", "arc_decimal.h", "cls2nci_cli.c",
    "main_win32.c", "win32_runtime.c", "output_batch.h",
    "core_test.c", "test_cli.py", "test_gui.py", "package_release.py",
    "examples/README.md", "examples/tool-number-demo.cls",
))


def write_manifest(folder):
    with (folder / MANIFEST).open("w", encoding="utf-8", newline="\n") as stream:
        for name in FILES:
            digest = sha256((folder / name).read_bytes()).hexdigest()
            stream.write(f"{digest}  {name}\n")


def verify(folder):
    entries = list(folder.rglob("*"))
    expected = set(FILES) | {MANIFEST, "assets", "examples"}
    if ({p.relative_to(folder).as_posix() for p in entries} != expected
            or any(p.is_symlink() for p in entries)
            or not all((folder / name).is_file() for name in [*FILES, MANIFEST])):
        raise ValueError("Unexpected release tree")
    rows = (folder / MANIFEST).read_text(encoding="utf-8").splitlines()
    if [row[64:] for row in rows] != ["  " + name for name in FILES]:
        raise ValueError("Missing, duplicate or unexpected manifest entry")
    subprocess.run(["sha256sum", "--check", "--strict", "--quiet", MANIFEST],
                   cwd=folder, check=True, capture_output=True)
    if sha256((folder / EXE).read_bytes()).hexdigest() not in (folder / REPORT).read_text(encoding="utf-8"):
        raise ValueError("Report does not identify the packaged executable")
    if "合成示例" not in (folder / "examples/README.md").read_text(encoding="utf-8"):
        raise ValueError("Missing synthetic example label")


def regression():
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp)
        for name in FILES:
            path = folder / name
            path.parent.mkdir(exist_ok=True)
            path.write_bytes(b"synthetic")
        (folder / "examples/README.md").write_text("合成示例", encoding="utf-8")
        report = folder / REPORT
        report.write_text(sha256((folder / EXE).read_bytes()).hexdigest())
        write_manifest(folder)
        verify(folder)
        with report.open("a", encoding="utf-8") as stream:
            stream.write("\nFinal edit\n")
        try:
            verify(folder)
        except subprocess.CalledProcessError as error:
            assert error.returncode == 1 and REPORT.encode() in error.stdout
        else:
            raise AssertionError("Stale report digest went undetected")
        write_manifest(folder)
        verify(folder)
        (folder / "unlisted.nci").touch()
        try:
            verify(folder)
        except ValueError:
            pass
        else:
            raise AssertionError("Unexpected output file went undetected")
    print("PASS M03: stale report rejected, refreshed checksums verified, unlisted output rejected")


def package():
    target = ROOT / "release-v2.8.1"
    if target.exists():
        raise FileExistsError("Release exists. Run --check from the release copy to verify it.")
    with tempfile.TemporaryDirectory(dir=ROOT) as tmp:
        stage = Path(tmp) / target.name
        stage.mkdir()
        for name in FILES:
            src = ROOT / name
            if not src.is_file() or src.resolve() != src:
                raise ValueError(f"Expected regular source file: {name}")
            (stage / name).parent.mkdir(exist_ok=True)
            shutil.copy(src, stage / name)
        write_manifest(stage)
        verify(stage)
        stage.rename(target)
    verify(target)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--test", action="store_true", help="exercise manifest checks in a temporary directory")
    mode.add_argument("--check", action="store_true", help="verify this unpacked release before building")
    mode.add_argument("--package", action="store_true", help="package reviewed files from the development tree")
    args = parser.parse_args()
    if args.test:
        regression()
    else:
        if args.check:
            verify(ROOT)
        else:
            package()
        print(f"PASS release content and SHA-256: {len(FILES)}/{len(FILES)}")
