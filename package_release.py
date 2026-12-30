"""Assemble the public v2.8.5 files from reviewed inputs, then seal and verify them."""
import argparse
from hashlib import sha256
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent
RELEASE = "release-v2.8.5"
REPORT = "验证报告-v2.8.5.md"
EXE = "Cls2NciTool.exe"
MANIFEST = "SHA256SUMS.txt"
FILES = sorted((
    EXE, "README.md", "MAPPING.md", REPORT, "build.sh", "app.rc",
    "assets/app.manifest", "assets/cls2nci.ico",
    "cls2nci_core.c", "cls2nci_core.h", "arc_decimal.h", "cls2nci_cli.c",
    "main_win32.c", "win32_runtime.c", "output_batch.h", "source_digest.h", "source_snapshot.h",
    "core_test.c", "test_cli.py", "test_gui.py", "package_release.py",
    "examples/README.md", "examples/tool-number-demo.cls",
))


def write_manifest(folder):
    with (folder / MANIFEST).open("w", encoding="utf-8", newline="\n") as stream:
        for name in FILES:
            digest = sha256((folder / name).read_bytes()).hexdigest()
            stream.write(f"{digest}  {name}\n")


def verify(folder, source_exe=None):
    entries = list(folder.rglob("*"))
    expected = set(FILES) | {MANIFEST, "assets", "examples"}
    if ({p.relative_to(folder).as_posix() for p in entries} != expected
            or any(p.is_symlink() for p in entries)
            or not all((folder / name).is_file() for name in [*FILES, MANIFEST])):
        raise ValueError("Unexpected release tree")
    rows = (folder / MANIFEST).read_text(encoding="utf-8").splitlines()
    # Emit bare relative names. Also accept the uniform "./" from find .,
    # without normalizing arbitrary paths or weakening the ordered allowlist.
    prefix = "./" if rows and rows[0][66:].startswith("./") else ""
    if [row[64:] for row in rows] != ["  " + prefix + name for name in FILES]:
        raise ValueError("Missing, duplicate or unexpected manifest entry")
    subprocess.run(["sha256sum", "--check", "--strict", "--quiet", MANIFEST],
                   cwd=folder, check=True, capture_output=True)
    binary = (folder / EXE).read_bytes()
    if source_exe is not None and binary != source_exe.read_bytes():
        raise ValueError("Root and packaged executables differ")
    if sha256(binary).hexdigest() not in (folder / REPORT).read_text(encoding="utf-8"):
        raise ValueError("Report does not identify the packaged executable")
    if "合成示例" not in (folder / "examples/README.md").read_text(encoding="utf-8"):
        raise ValueError("Missing synthetic example label")


def regression():
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        for name in FILES:
            path = root / name
            path.parent.mkdir(exist_ok=True)
            path.write_bytes(b"synthetic")
        (root / "examples/README.md").write_text("合成示例", encoding="utf-8")
        shutil.copyfile(__file__, root / "package_release.py")
        exe = root / EXE
        (root / REPORT).write_text(sha256(exe.read_bytes()).hexdigest())
        package(root)
        folder = root / RELEASE
        manifest = folder / MANIFEST
        rows = manifest.read_text(encoding="utf-8").splitlines()
        assert [row[64:] for row in rows] == ["  " + name for name in FILES]
        for cwd in (root, folder):
            subprocess.run([sys.executable, "-E", "package_release.py", "--check"],
                           cwd=cwd, check=True, capture_output=True)
        prefixed = [row[:66] + "./" + row[66:] for row in rows]
        manifest.write_text("\n".join(prefixed) + "\n", encoding="utf-8")
        verify(folder, exe)
        manifest.write_text("\n".join(rows[:1] + prefixed[1:]) + "\n", encoding="utf-8")
        try:
            verify(folder)
        except ValueError as error:
            assert "manifest entry" in str(error)
        else:
            raise AssertionError("Mixed manifest prefixes went undetected")
        write_manifest(folder)
        print("PASS D04: canonical relative paths, both --check entry points, uniform ./ accepted, mixed rejected")
        # A later build can leave a valid package but a different root executable.
        exe.write_bytes(b"synthetiX")
        verify(folder)
        try:
            verify(folder, exe)
        except ValueError as error:
            assert "executables differ" in str(error)
        else:
            raise AssertionError("Root executable drift went undetected")
        print("PASS D01: identical executable copied, one-byte root drift rejected despite valid package")
        report = folder / REPORT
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


def package(root):
    target = root / RELEASE
    if target.exists():
        raise FileExistsError("Release exists. Run --check from the release copy to verify it.")
    with tempfile.TemporaryDirectory(dir=root) as tmp:
        stage = Path(tmp) / target.name
        stage.mkdir()
        for name in FILES:
            src = root / name
            if not src.is_file() or src.resolve() != src:
                raise ValueError(f"Expected regular source file: {name}")
            (stage / name).parent.mkdir(exist_ok=True)
            shutil.copy(src, stage / name)
        write_manifest(stage)
        verify(stage, root / EXE)
        stage.rename(target)
    verify(target, root / EXE)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--test", action="store_true", help="exercise manifest checks in a temporary directory")
    mode.add_argument("--check", action="store_true", help="verify unpacked release or compare it with the development executable")
    mode.add_argument("--package", action="store_true", help="package reviewed files from the development tree")
    args = parser.parse_args()
    if args.test:
        regression()
    else:
        if args.package:
            package(ROOT)
        elif (ROOT / MANIFEST).exists():
            verify(ROOT)
        else:
            verify(ROOT / RELEASE, ROOT / EXE)
        print(f"PASS release content and SHA-256: {len(FILES)}/{len(FILES)}")
