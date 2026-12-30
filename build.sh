#!/usr/bin/env bash
set -euo pipefail
cd -- "$(dirname -- "$0")"
export LC_ALL=C
build=$(mktemp -d ./.build.XXXXXXXX)
cleanup_build() {
    python3 -c 'import shutil, sys; shutil.rmtree(sys.argv[1])' "$build"
}
trap cleanup_build EXIT
flags=(-std=c11 -Wall -Wextra -Wpedantic -Werror -O2)

gcc "${flags[@]}" -fno-builtin -DTEST_ALLOC -Wl,--wrap=malloc,--wrap=realloc,--wrap=free \
    cls2nci_core.c core_test.c -lm -o core_test
(cd "$build" && ../core_test)
if [[ "$(gcc -dumpmachine)" == x86_64-* ]]; then
    # Exercise reduced x87 precision as well as the Linux default.
    gcc "${flags[@]}" -mpc64 -fno-builtin cls2nci_core.c core_test.c -lm -o "$build/core_pc53"
    (cd "$build" && ./core_pc53 > core_pc53.out)
    echo "PASS core_test with x87 PC53"
fi
gcc "${flags[@]}" cls2nci_core.c cls2nci_cli.c -lm -o cls2nci_cli
# All CLI inputs and independent NCI references live in the test's temporary directory.
python3 -E test_cli.py
python3 -E test_gui.py
python3 -E package_release.py --test

# Zig 0.13.0 bundles the MinGW headers, resource compiler and linker.
mkdir -p tools
zig="$PWD/tools/zig-linux-x86_64-0.13.0/zig"
if [[ ! -x "$zig" ]]; then
    if command -v zig >/dev/null && [[ "$(zig version)" == 0.13.0 ]]; then
        zig=$(command -v zig)
    else
        echo "Fetching Zig 0.13.0 for Linux x86_64 from ziglang.org..."
        python3 - "$build" <<'PY'
import hashlib, json, pathlib, shutil, sys, urllib.request
version = "0.13.0"
name = "zig-linux-x86_64-" + version
url = f"https://ziglang.org/download/{version}/{name}.tar.xz"
with urllib.request.urlopen("https://ziglang.org/download/index.json", timeout=60) as r:
    meta = json.load(r)[version]["x86_64-linux"]
if meta["tarball"] != url:
    raise SystemExit("Unexpected Zig download URL")
archive = pathlib.Path(sys.argv[1]) / "zig.tar.xz"
with urllib.request.urlopen(url, timeout=120) as r, archive.open("wb") as out:
    shutil.copyfileobj(r, out)
if hashlib.sha256(archive.read_bytes()).hexdigest() != meta["shasum"]:
    raise SystemExit("Zig checksum mismatch")
PY
        tar -xJf "$build/zig.tar.xz" -C tools
    fi
fi
export ZIG_GLOBAL_CACHE_DIR="$PWD/tools/.zig-cache" ZIG_LOCAL_CACHE_DIR="$PWD/tools/.zig-local"
echo "Zig $("$zig" version) -> x86_64-windows-gnu"
"$zig" rc /fo "$build/app.res" app.rc
for name in cls2nci_core main_win32 win32_runtime; do
    "$zig" cc -target x86_64-windows-gnu -std=c11 -Wall -Wextra -Werror -Os \
        -ffreestanding -fno-stack-protector -c "$name.c" -o "$build/$name.obj"
done
# lld-link honors SOURCE_DATE_EPOCH for the PE/COFF timestamp.
SOURCE_DATE_EPOCH=0 "$zig" cc -target x86_64-windows-gnu -Wl,--subsystem,windows -nostdlib -static -s \
    "$build/"*.obj "$build/app.res" -o "$build/Cls2NciTool.exe" \
    -luser32 -lkernel32 -lgdi32 -lcomdlg32 -lshell32

objdump -p "$build/Cls2NciTool.exe" > "$build/pe.txt"
grep -q 'file format pei-x86-64' "$build/pe.txt"
grep -E '^Subsystem[[:space:]]+00000002[[:space:]]+\(Windows GUI\)' "$build/pe.txt"
for function in CreateThread PostMessageW SendMessageW SetFilePointerEx; do
    grep -qE "[[:space:]]${function}$" "$build/pe.txt"
done
dlls=$(awk '/DLL Name:/ {print tolower($3)}' "$build/pe.txt" | sort -u | paste -sd ' ')
if [[ "$dlls" != 'comdlg32.dll gdi32.dll kernel32.dll shell32.dll user32.dll' ]]; then
    echo "Unexpected imports: $dlls" >&2
    exit 1
fi
python3 - "$build/Cls2NciTool.exe" <<'PY'
import pathlib, sys
pe = pathlib.Path(sys.argv[1]).read_bytes()
header = int.from_bytes(pe[60:64], "little")
if pe[header:header+4] != b"PE\0\0" or pe[header+8:header+12] != bytes(4):
    raise SystemExit("Unexpected PE signature or nonzero COFF timestamp")
if b'<assemblyIdentity version="2.8.5.0"' not in pe:
    raise SystemExit("Missing v2.8.5 assembly identity")
for label in ("CLS 转 NCI 工具 v2.8.5", "v2.8.5  工序 ", "刀具号", "覆盖刀具号", "覆盖全部切削进给",
              "输出目录不存在。", "输出文件 ", "正在转换", "内容已变，已重填参数", "内容未变，已保留原设置",
              "读取过程中 CLS 文件发生变化"):
    if label.encode("utf-16-le") not in pe:
        raise SystemExit(f"Missing GUI string: {label}")
print("PASS PE: zero COFF timestamp, v2.8.5 window title, report, overrides, busy and output messages (UTF-16LE)")
PY
mv -f -- "$build/Cls2NciTool.exe" ./Cls2NciTool.exe
echo "PASS PE x64 GUI: $dlls"
