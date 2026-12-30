"""Linux filesystem checks and an independent decimal/motion oracle."""
from decimal import Decimal, ROUND_HALF_UP, localcontext
from itertools import zip_longest
from pathlib import Path
import math
import os
import random
import re
import resource
import shlex
import shutil
import signal
import subprocess
import tempfile
import time


def reference_header(start, *, tool=1, diameter=10, rpm=9000, length=75, down="250."):
    """Independent 20-record header for synthetic cases with nominal feed 250."""
    rows = [
        "1050", "9 34 0 0 0 0 0 0 T",
        "1011", "0. 0. 0. 0. 0. 0. 0. 0. 0. 0.",
        "1012", "2 0 0 0 0 0 0 0 0 0",
        "1013", fr"0 {diameter}. 0.2 1 1 0. 0. 0. 2 C:\MCAM9\MILL\TOOLS\FLATMILL.MC9",
        "1014", "1. 0. 0. 0. 1. 0. 0. 0. 1.",
        "1016", "2 19 1 1 0. 0. 0. 41 0 1 2 0 0. -1 1 2 2",
        "1017", "1. 0. 0. 0. 1. 0. 0. 0. 1.",
        "1025", "0 0 0 0 0 0 0 0 0 0",
        "1027", "1. 0. 0. 0. 1. 0. 0. 0. 1. 0. 0. 0.",
        "1028", "0 0 0. 0. 1. 0. 0. 1. 0 0 0 0",
        "1029", "0. 0. 0. 0. 0. 0. 0. 0. 0. 0 0",
        "1020", "0. 0. 0. 0. 0. 0. 0 0. 0. 0. 0. 0 10000 NONE",
        "20001", "粗皮刀",
        "20002", "",
        "20003", "",
        "20004", f"{tool} 19 5 1 {diameter}. 0.2 0. 0. {tool} {tool} 250. {down} 250. {rpm} 1 2",
        "20006", "0 0. 0. 0. 0. 0. 0. 0.",
        "20007", f"0. {length}. 77. 76. 25. 50. 25. 0 0. 0. 1",
        "20008", "0. 0. 1. 0 0. 0. 0 0. 0.",
        "1001", f"0 100 2 {tool} {tool} {tool} 0 {rpm} 250. 1 {start} 0. 0. 0. 0 0.",
    ]
    return ("\r\n".join(rows) + "\r\n").encode("gbk")


TAIL = b"1003\r\n0. 0. 0.\r\n"
STRAIGHT_CLS = (
    b"TOOL PATH/TEST_RAMP\r\nPAINT/PATH\r\n"
    b"RAPID\r\nGOTO/-7.25,2,9\r\n"
    b"FEDRAT/42.5\r\nGOTO/-7.25,2,1\r\n"
    b"FEDRAT/MMPM,315\r\nGOTO/-3,6,-1.25\r\n"
    b"RAPID\r\nGOTO/-3,6,9\r\nEND-OF-PATH\r\n"
)
STRAIGHT_NCI = reference_header("-7.25 2. 9.", down="42.5") + (
    b"0\r\n0 -7.25 2. 9. -2. 0\r\n"
    b"1\r\n0 -7.25 2. 1. 42.5 0\r\n"
    b"1\r\n0 -3. 6. -1.25 315. 3300\r\n"
    b"0\r\n0 -3. 6. 9. -2. 0\r\n"
) + TAIL


def size_limit(limit, disposition=signal.SIG_DFL):
    def setup():
        signal.signal(signal.SIGXFSZ, disposition)
        resource.setrlimit(resource.RLIMIT_FSIZE, (limit, limit))
    return setup


def convert(src, dst, args=("250", "9000", "10"), *, expect=True, limit=False):
    run = subprocess.run(["./cls2nci_cli", src, dst, *args], capture_output=True,
                         preexec_fn=size_limit(120, signal.SIG_IGN) if limit else None)
    assert run.returncode == (0 if expect else 1), (run.returncode, run.stderr)
    return run


def check_files(folder):
    source = folder / "三轴 测试.cls"
    output = folder / "转换 结果.nci"
    reference = folder / "straight-reference.nci"
    reference.write_bytes(STRAIGHT_NCI)
    valid = STRAIGHT_CLS
    for existing in (False, True):
        if existing:
            output.write_bytes(b"unchanged")
        source.write_bytes(valid.replace(b"END-OF-PATH", b"CIRCLE/1,2,3\r\nEND-OF-PATH"))
        failed = convert(source, output, expect=False)
        assert b"CIRCLE" in failed.stderr and "第 11 行".encode() in failed.stderr
        source.write_bytes(valid)
        convert(source, output, ("250", "NaN", "10"), expect=False)
        failed = convert(source, output, expect=False, limit=True)
        assert "文件大小限制" in failed.stderr.decode()
        assert output.exists() == existing
        if existing:
            assert output.read_bytes() == b"unchanged"
        assert not list(folder.glob("*.tmp.*"))
    for dst, msg in ((source, "同一文件"), (folder, "输出目标是目录")):
        failed = convert(source, dst, expect=False)
        assert msg.encode() in failed.stderr and not failed.stdout
    output.chmod(0o444)
    try:
        assert "只读".encode() in convert(source, output, expect=False).stderr
        assert output.read_bytes() == b"unchanged"
    finally:
        output.chmod(0o600)
    alias = folder / "alias.nci"
    alias.hardlink_to(source)
    assert "同一文件".encode() in convert(source, alias, expect=False).stderr
    assert source.read_bytes() == alias.read_bytes() == valid
    result = convert(source, output)
    assert result.stdout.endswith(f"输出文件 {output}\n".encode())
    assert output.read_bytes() == reference.read_bytes() and not list(folder.glob("*.tmp.*"))
    failed = convert(source, folder / "missing" / "out.nci", expect=False)
    assert "输出目录不存在".encode() in failed.stderr and not (folder / "missing").exists()
    print("PASS CLI: Unicode paths, directory, read-only and same-file guards, no create/overwrite on errors or short write")


def listed_paths(report):
    def unescape(match):
        code = match[1]
        if code.startswith(b"x"):
            return bytes.fromhex(code[1:].decode("ascii"))
        return {b"\\": b"\\", b"r": b"\r", b"n": b"\n"}[code]

    prefix = "输出文件 ".encode()
    return [re.sub(rb"\\(x[0-9A-F]{2}|.)", unescape, line[len(prefix):])
            for line in report.splitlines() if line.startswith(prefix)]


def check_path_listing(folder):
    src = folder / "listing.cls"
    src.write_bytes(STRAIGHT_CLS * 2)
    for name, escaped in [
        ("中文 空格", "中文 空格"),
        ("一\n输出文件 二\r\\n\\r\\x41", r"一\n输出文件 二\r\\n\\r\\x41"),
        ("\\\t\x01\v\f\x1b\x1f\x7f", r"\\\x09\x01\x0B\x0C\x1B\x1F\x7F"),
        ("\x85\u2028\u2029", r"\xC2\x85\xE2\x80\xA8\xE2\x80\xA9"),
        (os.fsdecode(b"raw\xff\xf4\x90\x80\x80"), r"raw\xFF\xF4\x90\x80\x80"),
    ]:
        base = folder / (name + ".nci")
        for split in (False, True):
            suffixes = ["_1.nci", "_2.nci"] if split else [".nci"]
            paths = [folder / (name + suffix) for suffix in suffixes]
            args = ("250", "9000", "10", "--mode=split" if split else "--mode=single")
            run = convert(src, base, args)
            assert not run.stderr
            lines = [f"输出文件 {folder}/{escaped}{suffix}" for suffix in suffixes]
            assert run.stdout.decode().splitlines()[-len(lines):] == lines
            assert listed_paths(run.stdout) == [os.fsencode(p) for p in paths]
            expected = STRAIGHT_NCI if split else STRAIGHT_NCI.removesuffix(TAIL) + STRAIGHT_NCI
            assert all(p.read_bytes() == expected for p in paths)
    print("PASS L26-02: single/split path round-trip, Unicode, spaces, backslash, CR/LF, controls and raw bytes")


def check_file_size_limit(folder):
    work = folder / "file_size"
    work.mkdir()
    src, dst, report = work / "two.cls", work / "o.nci", work / "report"
    src.write_text("FEDRAT/1\nGOTO/0,0,1\nEND-OF-PATH\nTOOL PATH/B\n"
                   "FEDRAT/2\nGOTO/0,0,2\nEND-OF-PATH\n")
    args = ("250", "1500", "10", "--mode=split")
    reference = convert(src, dst, args)
    paths = [work / f"o_{i}.nci" for i in (1, 2)]
    new = [p.read_bytes() for p in paths]
    old = [b"old1", b"old2"]
    assert [len(data) for data in new] == [766, 766] and len(reference.stdout) > 820
    for limit in (120, 765, 766, 820):
        for path, data in zip(paths, old):
            path.write_bytes(data)
        with report.open("wb") as stream:
            run = subprocess.run(["./cls2nci_cli", src, dst, *args], stdout=stream,
                                 stderr=subprocess.PIPE, preexec_fn=size_limit(limit), timeout=5)
        committed = limit >= 766
        assert run.returncode == (0 if committed else 1), (limit, run.returncode, run.stderr)
        message = run.stderr.decode()
        assert "文件大小限制" in message
        assert ("警告：NCI 文件已提交，报告输出失败" if committed else "保存失败") in message
        assert report.read_bytes() == (reference.stdout[:limit] if committed else b"")
        assert [p.read_bytes() for p in paths] == (new if committed else old)
        assert set(work.iterdir()) == {src, report, *paths}
    print("PASS M25-01: default SIGXFSZ 120/765/766/820 B, status, stderr, exact files and no residue")


def check_input_errors(folder):
    src, dst = folder / "input.cls", folder / "protected.nci"
    dst.write_bytes(b"keep")
    def check(path, reason, setup=None):
        run = subprocess.run(["./cls2nci_cli", path, dst, "250", "1500", "10"],
                             capture_output=True, timeout=5, preexec_fn=setup)
        assert run.returncode == 1 and not run.stdout and reason in run.stderr.decode(), run
        assert dst.read_bytes() == b"keep" and not list(folder.glob("protected.nci.*"))
    check(src, "文件不存在")
    check(folder, "普通文件")
    src.write_bytes(STRAIGHT_CLS)
    check(src / "x", "非目录项")
    src.chmod(0)
    try:
        if not os.access(src, os.R_OK):
            check(src, "权限不足")
        else:
            print("SKIP chmod 000: process can bypass read permissions")
    finally:
        src.chmod(0o600)
    # A sparse input larger than the child's address space fails at read allocation.
    os.truncate(src, 64 * 1024**2)
    def cap_memory():
        resource.setrlimit(resource.RLIMIT_AS, (32 * 1024**2,) * 2)
    check(src, "内存不足", cap_memory)
    # procfs reports zero length but provides data, like growth after fstat.
    status = Path("/proc/self/status")
    if status.is_file() and status.stat().st_size == 0:
        check(status, "长度发生变化")
    print("PASS L25-03: input error diagnostics and existing output protection")


def check_concurrent_rewrite(folder):
    # Pause a test build after the first real read so even a very fast host
    # exercises the race. Additional timed trials run the unmodified binary.
    paused = folder / "paused_cli"
    hook = r"""
#include <assert.h>
#include <unistd.h>
ssize_t __real_read(int, void *, size_t);
ssize_t __wrap_read(int fd, void *buf, size_t n) {
    static int ready;
    ssize_t count = __real_read(fd, buf, n);
    if (!ready && count > 0) {
        ready = 1;
        char ack;
        assert(count < 8 * 1024 * 1024 && write(2, "R", 1) == 1);
        assert(__real_read(0, &ack, 1) == 1 && ack == 'W');
    }
    return count;
}
"""
    subprocess.run(["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wl,--wrap=read",
                    "cls2nci_core.c", "cls2nci_cli.c", "-x", "c", "-", "-lm", "-o", paused],
                   input=hook.encode(), check=True)
    work = folder / "concurrent"
    work.mkdir()
    src, dst = work / "source.cls", work / "part.nci"
    offset = 8 * 1024 * 1024
    a, b = STRAIGHT_CLS, STRAIGHT_CLS.replace(b"-3,6,", b"-3,8,")
    assert len(a) == len(b) and a != b
    src.write_bytes(a + b"$" * (offset - len(a) - 1) + b"\n" + a)
    old, new = STRAIGHT_NCI, STRAIGHT_NCI.replace(b"-3. 6.", b"-3. 8.")

    def publish(part):
        with src.open("r+b", buffering=0) as f:
            for pos in (0, offset):
                assert os.pwrite(f.fileno(), part, pos) == len(part)

    def outputs():
        return {p: p.read_bytes() for p in work.iterdir() if p != src}

    counts = dict(old=0, new=0, rejected=0)
    for split in (False, True):
        args = ("250", "9000", "10") + (("--mode=separate",) if split else ())
        targets = [work / "part_1.nci", work / "part_2.nci"] if split else [dst]
        controls = []
        for part, expected in ((a, old), (b, new)):
            publish(part)
            convert(src, dst, args)
            control = dict.fromkeys(targets, expected if split else expected.removesuffix(TAIL) + expected)
            assert outputs() == control
            controls.append(control)
        for existing in (False, True):
            for delay in (None, 0, .001, .002, .004, .006, .010):
                for path in targets:
                    path.unlink(missing_ok=True)
                    if existing:
                        path.write_bytes(b"prior " + path.name.encode())
                prior = outputs()
                publish(a)
                before = src.stat()
                sync = delay is None
                cmd = [paused if sync else "./cls2nci_cli", src, dst, *args]
                with subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                      stderr=subprocess.PIPE) as p:
                    if sync:
                        assert p.stderr.read(1) == b"R"
                    else:
                        time.sleep(delay)
                    publish(b)  # AA -> BA -> BB. Accept only complete AA or BB.
                    if sync:
                        os.utime(src, ns=(before.st_atime_ns, before.st_mtime_ns))
                    out, err = p.communicate(b"W" if sync else None, timeout=15)
                after = src.stat()
                assert (before.st_ino, before.st_size) == (after.st_ino, after.st_size)
                if sync:
                    assert before.st_mtime_ns == after.st_mtime_ns and p.returncode == 1
                actual = outputs()
                if p.returncode == 0:
                    assert not err and listed_paths(out) == list(map(os.fsencode, targets))
                    assert actual in controls, "mixed operations or unexpected output"
                    counts["old" if actual == controls[0] else "new"] += 1
                else:
                    assert p.returncode == 1 and not out and "CLS 文件发生变化" in err.decode()
                    assert actual == prior, "output changed or temporary file left behind"
                    counts["rejected"] += 1
        for path in targets:
            path.unlink(missing_ok=True)
    print(f"PASS M06 CLI: {sum(counts.values())} rewrites, {counts}, zero mixed, "
          "4 synchronized rejections, single/split, existing/absent targets")


def formatted(n):
    value = n.quantize(Decimal(".0001"), rounding=ROUND_HALF_UP)
    return format(value, "f").rstrip("0") if value else "0."


def check_moves(folder):
    rand = random.Random(91)
    source = folder / "moves.cls"
    output = folder / "moves.nci"
    records, expected = [], []
    prev = None
    for i in range(50000):
        rapid = i % 11 == 0
        point = [Decimal(rand.randrange(-10000000, 10000001)).scaleb(rand.randrange(-9, 0))
                 for _ in range(3)]
        if prev and i % 7 == 0:
            point[:2] = prev[:2]
        if prev and list(map(formatted, point)) == list(map(formatted, prev)):
            point[2] += Decimal(".0001")
        if rapid or i % 11 == 1:
            records.append("RAPID" if rapid else "FEDRAT/MMPM,250")
        records.append("GOTO/" + ",".join(map(str, point)))
        flag = 0 if rapid or list(map(formatted, prev[:2])) == list(map(formatted, point[:2])) else 3300
        xyz = " ".join(map(formatted, point))
        expected += ["0" if rapid else "1", f"0 {xyz} {'-2.' if rapid else '250.'} {flag}"]
        prev = point
    source.write_text("\n".join(records + ["END-OF-PATH"]), encoding="ascii")
    convert(source, output)
    rows = output.read_bytes().split(b"\r\n")
    assert rows[40:-3] == [x.encode("ascii") for x in expected]
    print("PASS CLI: 50000 moves checked against Python Decimal")


def check_large_arcs(folder):
    source = folder / "large_arcs.cls"
    output = folder / "large_arcs.nci"
    records = ["RAPID", "GOTO/1,0,1", "FEDRAT/MMPM,125", "GOTO/1,0,0"]
    for i in range(25000):
        normal = "1" if i % 2 == 0 else "-1"
        # Keep each generated quarter turn on the measured CLS direction.
        if normal == "1":
            nx, ny, nz = 0, -1, 0
        else:
            nx, ny, nz = 1, 0, 0
        records.append(f"CIRCLE/0,0,0,0,0,{normal},1")
        records.append(f"GOTO/{nx},{ny},{nz}")
    source.write_text("\n".join(records + ["END-OF-PATH"]), encoding="ascii")
    result = convert(source, output, ("125", "1500", "10"), expect=True)
    assert output.exists()
    text = output.read_bytes()
    assert text.count(b"\r\n3\r\n") + text.count(b"\r\n2\r\n") == 25000
    assert "圆弧移动 25000".encode() in result.stdout
    print("PASS CLI: 50000-line large arc file, 25000 arcs and counts")


def assert_nx_bytes(actual, expected):
    if actual != expected:
        rows = zip_longest(actual.split(b"\r\n"), expected.split(b"\r\n"))
        for line, (got, want) in enumerate(rows, 1):
            assert got == want, f"NX NCI line {line}: got {got!r}, expected {want!r}"


def check_nx_counterexamples(data, expected):
    # Inject the two audit differences in memory only, after checking the original.
    first = b"2\r\n0 0 0. -1. 0. 0. 0. -1. 100. 0\r\n"
    extra = b"3\r\n0 0 0. 1. 0. 0. 1. -1. 100. 0\r\n"
    assert first in data
    for replacement in (first.replace(b"100.", b"101."), extra + first):
        changed = data.replace(first, replacement, 1)
        try:
            assert_nx_bytes(changed, expected)
        except AssertionError:
            continue
        raise AssertionError("NX assertion accepted corrupted motion data")


def check_nx_scale(folder):
    source, base = folder / "nx.cls", folder / "nx.nci"
    records, operations = [], []
    # Pure Z cutting lines only descend, predominantly at 3000. No upward feed.
    head = reference_header("1. 0. 1.", tool=3, diameter=8, rpm=6000, length=60, down="3000.")
    for op in range(4):
        records += [f"TOOL PATH/ROUGH_{op+1},TOOL,D8", "TLDATA/MILL,8,0,60,0,0",
                    "MSYS/0,0,0,1,0,0,0,1,0"]
        if op == 0:
            records.append("LOAD/TOOL,3,ADJUST,3")
        records += ["SPINDL/RPM,6000,CLW", "PAINT/PATH", "RAPID", "GOTO/1,0,1,0,0,1"]
        moves = ["0", "0 1. 0. 1. -2. 0"]
        x, y = 1, 0
        for step, i in enumerate(range(op, 12000, 4)):
            records += ["PAINT/COLOR,31", "FEDRAT/MMPM,100" if i % 3 == 0 else "FEDRAT/3000.0000"]
            feed = "100." if i % 3 == 0 else "3000."
            z = formatted(Decimal(-i).scaleb(-4))
            if i < 11000:
                normal = 1 if step % 10 < 5 else -1
                records.append(f"CIRCLE/0,0,0,0,0,{normal},1")
                ex, ey = normal*y, -normal*x
                # Determine the reference code from geometry, independent of the CLI.
                cross = x*ey - y*ex
                assert abs(cross) == 1
                moves += ["2" if cross < 0 else "3", f"0 0 {ex}. {ey}. 0. 0. {z} -1. {feed} 0"]
                x, y = ex, ey
            else:
                moves += ["1", f"0 {x}. {y}. {z} {feed} 0"]
            records.append(f"GOTO/{x},{y},{-i/10000:.4f}")
            if i < 7000:
                records.append(f"GOTO/{x},{y},{-(i+1)/10000:.4f}")
                next_z = formatted(Decimal(-i-1).scaleb(-4))
                moves += ["1", f"0 {x}. {y}. {next_z} {feed} 0"]
        records.append("END-OF-PATH")
        assert moves[::2].count("2") == moves[::2].count("3") == 1375
        operations.append(head + ("\r\n".join(moves) + "\r\n").encode())
    assert len(records) == 54033
    source.write_bytes("".join(s + ("\r\n" if i % 2 else "\n")
                               for i, s in enumerate(records)).rstrip().encode())
    paths = [folder / f"nx_{i}.nci" for i in range(1, 5)]
    for mode, message in [("split", "按工序分文件输出。"), ("single", "单文件输出。")]:
        run = convert(source, base, ("250", "6000", "8", f"--mode={mode}", "--no-override-feed"))
        lines = run.stdout.decode().splitlines()
        assert lines[:2] == ["v2.8.5  工序 4    总行数 54033    忽略 PAINT 12004",
                             "快速移动 4    直线移动 8000    圆弧移动 11000"]
        assert "CLS 刀径 8 mm    CLS 进给 3000 mm/min（范围 100-3000）    CLS 转速 6000 rpm    刀号 3" in lines
        assert "头段名义进给 250 mm/min    切削段保留 CLS 逐段进给。  " + message in lines
        assert "说明：未指定 LOAD 的后续工序沿用上一工序刀号。" in lines
        assert listed_paths(run.stdout) == [os.fsencode(p) for p in (paths if mode == "split" else [base])]

    parts = [path.read_bytes() for path in paths]
    merged = base.read_bytes()
    expected_single = b"".join(operations) + TAIL
    for data, operation in zip(parts, operations, strict=True):
        assert_nx_bytes(data, operation + TAIL)
    assert_nx_bytes(merged, expected_single)
    assert merged == b"".join(data.removesuffix(TAIL) for data in parts) + TAIL
    check_nx_counterexamples(parts[0], operations[0] + TAIL)
    check_nx_counterexamples(merged, expected_single)
    print("PASS synthetic NX: 54033 lines, 4 operations, 5500 CW + 5500 CCW, exact headers and moves in both modes")
    print("PASS L26-01: rejected first arc feed 100 -> 101 and extra code 3 in both modes")


def check_mirrored_arcs(folder):
    # Two mirrored pairs of quarter turns about (4, -2), starting east.
    for normal, mid_y, code in [(1, -5, 2), (-1, 1, 3)]:
        source = folder / f"mirror{code}.cls"
        output = folder / f"mirror{code}.nci"
        reference = folder / f"mirror{code}-reference.nci"
        source.write_text("RAPID\nGOTO/7,-2,4\nFEDRAT/165.5\n"
                          f"CIRCLE/4,-2,4,0,0,{normal},3\nGOTO/4,{mid_y},2.5\n"
                          f"FEDRAT/205\nCIRCLE/4,-2,2.5,0,0,{normal},3\nGOTO/1,-2,1\n"
                          "END-OF-PATH\n", encoding="ascii")
        reference.write_bytes(reference_header("7. -2. 4.") + (
            "0\r\n0 7. -2. 4. -2. 0\r\n"
            f"{code}\r\n0 0 4. {mid_y}. 4. -2. 2.5 -1. 165.5 0\r\n"
            f"{code}\r\n0 0 1. -2. 4. -2. 1. -1. 205. 0\r\n"
        ).encode() + TAIL)
        convert(source, output)
        data = output.read_bytes()
        assert data == reference.read_bytes()
        moves = data.split(b"\r\n")[40:-3]
        x, y = map(Decimal, moves[1].decode().split()[1:3])
        for turn, row in zip(moves[2::2], moves[3::2], strict=True):
            ex, ey, cx, cy = map(Decimal, row.decode().split()[2:6])
            ax, ay, bx, by = x-cx, y-cy, ex-cx, ey-cy
            assert ax*ax + ay*ay == bx*bx + by*by == 9 and ax*bx + ay*by == 0
            cross = ax*by - ay*bx
            assert cross == -9 * normal and turn == (b"2" if cross < 0 else b"3")
            x, y = ex, ey
    print("PASS M26-01: synthetic mirrored arcs, exact NCI bytes, quarter-turn cross products and helix Z")


def check_v2(folder):
    source = folder / "arc_multi.cls"
    base = folder / "arc_output.nci"
    source.write_text("""TOOL PATH/PLANAR_MILL_2
TLDATA/MILL,10
LOAD/TOOL,2,ADJUST,2
SPINDL/RPM,1500,CLW
RAPID
GOTO/1,0,1
FEDRAT/MMPM,100
GOTO/1,0,0
FEDRAT/200
CIRCLE/0,0,0,0,0,1,1
GOTO/0,-1,-0.5
CIRCLE/0,0,0,0,0,-1,1
GOTO/1,0,-1
END-OF-PATH
TOOL PATH/ROUGH_03
FEDRAT/300
GOTO/0,0,0
FEDRAT/MMPM,400
GOTO/0,1,0
END-OF-PATH
""", encoding="ascii")
    run = convert(source, base, ("100", "1500", "10", "--mode", "separate"))
    assert not base.exists()
    assert all(s.encode() in run.stdout for s in
               ("v2.8.5", "工序 2", "快速移动 1", "直线移动 3", "圆弧移动 2", "范围 100-400",
                "最低快速移动终点 Z 1 mm", "快速移动直达低位", "工序 1  末段 Z -1 mm", "工序 2  末段 Z 0 mm",
                "圆弧扫角", "cflg", "圆弧进给显式写值", "单文件多工序拼法", "1016", "1050", "CCLW"))
    assert run.stdout.decode().count("末段无退刀") == 2
    assert [row for row in run.stdout.decode().splitlines() if row.startswith("输出文件 ")] == [
        f"输出文件 {folder}/arc_output_{n}.nci" for n in (1, 2)]
    assert (folder / "arc_output_1.nci").exists() and (folder / "arc_output_2.nci").exists()
    first = (folder / "arc_output_1.nci").read_bytes()
    assert b"20004\r\n2 19 5 1 10. 0.2 0. 0. 2 2 100. 100. 100. 1500 1 2" in first
    assert first.split(b"\r\n")[40:-3] == [
        b"0", b"0 1. 0. 1. -2. 0",
        b"1", b"0 1. 0. 0. 100. 0",  # Z only, before FEDRAT/200
        b"2", b"0 0 0. -1. 0. 0. -0.5 -1. 200. 0",
        b"3", b"0 0 1. 0. 0. 0. -1. -1. 200. 0",
    ]
    second = (folder / "arc_output_2.nci").read_bytes()
    assert second.split(b"\r\n")[40:-3] == [
        b"1", b"0 0. 0. 0. 300. 3300",  # no known preceding point
        b"1", b"0 0. 1. 0. 400. 3300",
    ]
    single = folder / "arc_single.nci"
    # Exercise the real two-operation CLI default, with no mode flag.
    merged = convert(source, single, ("100", "1500", "10"))
    assert "单文件输出".encode() in merged.stdout and not list(folder.glob("arc_single_*.nci"))
    assert "待 MC9.1 实测".encode() in merged.stdout
    assert [row for row in merged.stdout.decode().splitlines() if row.startswith("输出文件 ")] == [
        f"输出文件 {single}"]
    data = single.read_bytes()
    assert data == first.removesuffix(b"1003\r\n0. 0. 0.\r\n") + second
    assert data.count(b"1050\r\n") == 2 and data.count(b"1003\r\n") == 1
    convert(source, single, ("100", "1500", "10", "--single"))
    assert single.read_bytes() == data
    convert(source, single, ("750", "1500", "10", "--mode", "single", "--override-feed"))
    rows = single.read_bytes().split(b"\r\n")
    feeds = [row.split()[-2] for code, row in zip(rows[::2], rows[1::2])
             if code in (b"0", b"1", b"2", b"3")]
    assert feeds == [b"-2."] + [b"750."] * 5
    bad = folder / "bad_arc.cls"
    bad.write_text("FEDRAT/MMPM,100\nGOTO/1,0,0\nCIRCLE/0,0,0,0,0,1,2\nGOTO/0,1,0\nEND-OF-PATH\n", encoding="ascii")
    failed = convert(bad, base, ("100", "1500", "10"), expect=False)
    assert b"CIRCLE" in failed.stderr and "第 3 行".encode() in failed.stderr
    assert not base.exists()
    print("PASS CLI v2.8.5: two operation files, default single = explicit single, arc error protection")


def check_fedrat_errors(folder):
    source = folder / "bad_feed.cls"
    base = folder / "bad_feed.nci"
    first = folder / "bad_feed_1.nci"
    prefix = "TOOL PATH/A\r\nFEDRAT/100\nGOTO/0,0,0\r\nEND-OF-PATH\nTOOL PATH/B\r\n"
    for value in ("IPM,10", "0", "-5", "abc", "MMPM", "MMPM,", "10,20"):
        source.write_bytes((prefix + f"FEDRAT/{value}\nGOTO/1,0,0\nEND-OF-PATH").encode())
        for flags in ((), ("--mode=split",), ("--mode=single", "--override-feed")):
            failed = convert(source, base, ("250", "1500", "10", *flags), expect=False)
            assert "第 6 行".encode() in failed.stderr and b"FEDRAT" in failed.stderr
            assert not list(folder.glob("bad_feed*.nci*"))
    first.write_bytes(b"old")
    convert(source, base, ("250", "9000", "10", "--mode=split"), expect=False)
    assert first.read_bytes() == b"old" and not (folder / "bad_feed_2.nci").exists()
    print("PASS CLI v2.8.5: invalid FEDRAT in operation 2, exact line and no output in either mode")


def check_batch_save(folder):
    source = folder / "batch.cls"
    base = folder / "batch.NCI"
    first, second = folder / "batch_1.nci", folder / "batch_2.nci"
    source.write_bytes(STRAIGHT_CLS * 2)
    first.write_bytes(b"original")
    second.mkdir()
    split = ("250", "9000", "10", "--mode=split")
    assert "是目录".encode() in convert(source, base, split, expect=False).stderr
    assert first.read_bytes() == b"original" and second.is_dir()
    second.rmdir()
    # A dangling link looks absent to stat but blocks the final no-replace
    # rename. The first file has already been installed when this happens.
    second.symlink_to("missing")
    convert(source, base, split, expect=False)
    assert first.read_bytes() == b"original" and second.is_symlink()
    first.unlink()
    convert(source, base, split, expect=False)
    assert not first.exists() and second.is_symlink()
    second.unlink()
    second.write_bytes(b"old second")
    convert(source, base, ("250", "9000", "10", "--mode", "separate"))
    assert first.read_bytes() == second.read_bytes() == STRAIGHT_NCI
    assert not base.exists() and not list(folder.glob("batch*.tmp.*"))
    print("PASS CLI v2.8.5: batch preflight, rollback after second rename fails, overwrite and .NCI suffix")



def header(path):
    rows = path.read_bytes().split(b"\r\n")
    return {code.decode(): row.split() for code, row in zip(rows[:40:2], rows[1:40:2])}


def check_headers(folder):
    source, dest = folder / "tools.cls", folder / "tools.nci"
    args = ("250", "7777", "11", "--mode=split")
    for dia2, rpm2 in [("6", "8000"), ("6", "1500"), ("10", "8000"), ("10", "1500")]:
        source.write_text(f"""TOOL PATH/A
TLDATA/MILL,10,2.5,50
SPINDL/RPM,1500,CLW
LOAD/TOOL,2,ADJUST,2
RAPID
GOTO/0,0,5
FEDRAT/100
GOTO/0,0,4
FEDRAT/200
GOTO/0,0,3
GOTO/0,0,2
FEDRAT/100
GOTO/0,0,1
FEDRAT/80
GOTO/0,0,2
FEDRAT/300
GOTO/0,0,3
GOTO/0,0,4
FEDRAT/777
GOTO/1,0,3
GOTO/2,0,2
GOTO/3,0,1
GOTO/4,0,0
RAPID
GOTO/4,0,5
END-OF-PATH
TOOL PATH/B
TLDATA/MILL,{dia2},0,60
LOAD/TOOL,5,ADJUST,5
SPINDL/RPM,{rpm2},CLW
RAPID
FEDRAT/600
GOTO/2,0,4
FEDRAT/501
GOTO/2,0,3
END-OF-PATH
TOOL PATH/C
FEDRAT/10
GOTO/1,1,0
END-OF-PATH
""", encoding="ascii")
        text = convert(source, dest, args).stdout.decode()
        md, mr = dia2 != "10", rpm2 != "1500"
        assert ("忽略刀径框值" in text) == md and ("忽略转速框值" in text) == mr
        assert "缺少 TLDATA" in text and "缺少 SPINDL" in text
        assert "快速移动直达低位" not in text and text.count("末段无退刀") == 2
        for i, (tool, d, rpm, corner, length, zfeed) in enumerate([
                (2, 10 if md else 11, 1500 if mr else 7777, "2.5", 50, [100, 300]),
                (5, 6 if md else 11, 8000 if mr else 7777, "0.2", 60, [501, 250]),
                (5, 11, 7777, "0.2", 75, [250, 250])], 1):
            h = header(folder / f"tools_{i}.nci")
            a, b, c = h["1013"], h["20004"], h["1001"]
            assert a[1:3] == b[4:6] == [f"{d}.".encode(), corner.encode()]
            assert h["20007"][1] == f"{length}.".encode()
            assert b[13] == c[7] == str(rpm).encode()
            assert [b[0], *b[8:10], *c[3:6]] == [str(tool).encode()] * 6
            assert c[8] == b[10] == b"250."
            assert b[11:13] == [f"{f}.".encode() for f in zfeed]
        rows = (folder / "tools_2.nci").read_bytes().split(b"\r\n")
        assert rows[40:-3] == [b"0", b"0 2. 0. 4. -2. 0", b"1", b"0 2. 0. 3. 501. 0"]
    convert(source, dest, (*args, "--override-feed"))
    assert header(folder / "tools_1.nci")["20004"][10:13] == [b"250."] * 3
    for d, corner, expected in [("0.3", "0", b"0.15"), ("2", "2.5", b"1."), ("0.3001", "1", b"0.15")]:
        source.write_text(f"TLDATA/MILL,10,{corner},0\nFEDRAT/250\nGOTO/0,0,1\nEND-OF-PATH")
        run = convert(source, dest, ("250", "1500", d))
        h = header(dest)
        assert h["1013"][2] == h["20004"][5] == expected and h["20007"][1] == b"75."
        assert "钳制".encode() in run.stdout
    source.write_text("TOOL PATH/A\nTLDATA/MILL,10.12345\nFEDRAT/250\nGOTO/0,0,1\nEND-OF-PATH\n"
                      "TOOL PATH/B\nTLDATA/MILL,10.12349\nFEDRAT/250\nGOTO/1,2,3\nEND-OF-PATH")
    text = convert(source, dest, ("250", "1500", "10.12345", "--mode=split")).stdout.decode()
    assert "刀径不一致" not in text and "多个 TLDATA" not in text
    assert header(folder / "tools_1.nci")["1013"][1] == b"10.1235"
    print("PASS v2.8.5: independent D/S selection, Z feed modes and ties, tool geometry, clamping, rounding")


def check_full_arcs(folder):
    source, dest = folder / "full.cls", folder / "full.nci"
    for k, z, flag in [(1, "4", ()), (-1, "-7.0001", ("--override-feed",))]:
        source.write_text("RAPID\nGOTO/13,2,4\nFEDRAT/120\n"
                          f"CIRCLE/10,-2,0,0,0,{k},5,0.02,0.5,10,0\nGOTO/13,2,{z}\nEND-OF-PATH")
        run = convert(source, dest, ("250", "9000", "10", *flag))
        assert "圆弧移动 2".encode() in run.stdout
        lines = dest.read_bytes().split(b"\r\n")[42:-3]
        assert len(lines) == 4
        x, y = Decimal(13), Decimal(2)
        for i, (code, row) in enumerate(zip(lines[::2], lines[1::2])):
            assert code == (b"2" if k > 0 else b"3")
            fields = row.decode().split()
            ex, ey, cx, cy, ez = map(Decimal, fields[2:7])
            assert (cx, cy) == (10, -2)
            assert (ex, ey) == (2*cx - x, 2*cy - y) and (ex-cx)**2 + (ey-cy)**2 == 25
            assert formatted(ez) == formatted((4+Decimal(z))/2 if not i else Decimal(z))
            assert fields[7:] == ["-1.", "250." if flag else "120.", "0"]
            x, y = ex, ey
        assert (x, y) == (13, 2)
    print("PASS v2.8.5: two half-arcs per full circle/helix, endpoints, center, Z, codes and feeds")


def check_large_sweep_split(folder):
    source, dest = folder / "large_sweep.cls", folder / "large_sweep.nci"
    source.write_text("RAPID\nGOTO/1,0,1\nFEDRAT/120\nGOTO/1,0,0\n"
                      "CIRCLE/0,0,0,0,0,1,1\nGOTO/0,1,10\nEND-OF-PATH",
                      encoding="ascii")
    convert(source, dest, ("120", "1500", "10"))
    rows = dest.read_bytes().split(b"\r\n")[40:-3]
    assert rows == [
        b"0", b"0 1. 0. 1. -2. 0",
        b"1", b"0 1. 0. 0. 120. 0",
        b"2", b"0 0 -1. 0. 0. 0. 6.6667 -1. 120. 0",
        b"2", b"0 0 0. 1. 0. 0. 10. -1. 120. 0",
    ]
    for k in (1, -1):
        for x, y in [(0, 5), (-3, 4), (4, 3)]:
            source.write_text(f"FEDRAT/100\nGOTO/5,0,0\nCIRCLE/0,0,0,0,0,{k},5\n"
                              f"GOTO/{x},{k*y},-9\nEND-OF-PATH")
            convert(source, dest)
            rows = dest.read_bytes().split(b"\r\n")[42:-3]
            sweep = math.tau - math.atan2(y, x)
            z = formatted(Decimal(str(-9 * math.pi / sweep)))
            assert rows[::2] == ([b"2"] if k == 1 else [b"3"]) * 2
            assert rows[1] == f"0 0 -5. 0. 0. 0. {z} -1. 100. 0".encode()
            assert rows[3] == f"0 0 {x}. {k*y}. 0. 0. -9. -1. 100. 0".encode()
    print("PASS CLI v2.8.5 helix: both directions, 270 and oblique sweeps, antipode and proportional Z")


def check_rounded_arcs(folder):
    src, dst = folder / "rounded.cls", folder / "rounded.nci"
    for start, end, center, radius, reason in [
        ("10,10.00004", "10.00004,10.000051", "0,0", "14.1422", "翻转"),
        ("10,10.00004", "-10.00004,-10.000051", "0,0", "14.1422", "翻转"),
        ("10.00004,10.000051", "-10,-10.00004", "0,0", "14.1422", "翻转"),
        ("1,0", "-1,.000049", "0,0", "1", "退化"),
        ("1,0", "1,-.000051", "0,0", "1", "1%"),  # same direction, nearly double
        ("1,0", "1.00001,0", "0,0", "1", "零扫角"),
        (".0001,0", "0,-.0101", "0,0", ".0001", "半径"),
        # Both source radii pass, but independent rounding of center and start fails.
        (".005151,0", ".000049,-.0051", ".000049,0", ".00505", "半径"),
    ]:
        src.write_text(f"RAPID\nGOTO/{start},0\nFEDRAT/120\nCIRCLE/{center},0,0,0,1,{radius}\n"
                       f"GOTO/{end},0\nEND-OF-PATH\n")
        for existing in (False, True):
            if existing:
                dst.write_bytes(b"keep")
            run = convert(src, dst, expect=False)
            assert "第 4 行：CIRCLE" in run.stderr.decode() and reason in run.stderr.decode()
            assert not run.stdout and not list(folder.glob("rounded*.tmp.*"))
            if existing:
                assert dst.read_bytes() == b"keep"
                dst.unlink()
            else:
                assert not dst.exists()
    print("PASS CLI v2.8.5 rounding: round_flip, round_half, collapse, angle and radius changes, no output")


def check_translated_halves(folder):
    src, dst = folder / "halves.cls", folder / "halves.nci"
    # Audit cases on the output grid and the same 200 cases translated off it.
    for shift in (Decimal(0), Decimal(".00001")):
        records, expected = [], []
        for k in (1, -1):
            for i in range(1, 11):
                for j in range(1, 11):
                    x, y = Decimal(i)/10 + shift, Decimal(j)/10 + shift
                    records += [f"TOOL PATH/Half_{k}_{i}_{j}", "RAPID", f"GOTO/{x+3},{y+4},0",
                                "FEDRAT/120", f"CIRCLE/{x},{y},0,0,0,{k},5",
                                f"GOTO/{x-3},{y-4},0", "END-OF-PATH"]
                    fields = " ".join(map(formatted, (x-3, y-4, x, y)))
                    expected.append((b"2" if k == 1 else b"3", f"0 0 {fields} 0. -1. 120. 0".encode()))
        src.write_text("\n".join(records))
        run = convert(src, dst)
        rows = dst.read_bytes().splitlines()
        assert "圆弧移动 200".encode() in run.stdout
        assert [(c, r) for c, r in zip(rows[::2], rows[1::2]) if c in (b"2", b"3")] == expected
    print("PASS CLI v2.8.5 halves: 200 translated half circles + 200 off-grid, no duplicate segment")


def check_record_modes(folder):
    src, dst = folder / "records.cls", folder / "records.nci"
    for cls, expected in [
        ("fedrat/100\ngoto/0,0,1\nend-of-path", [b"1", b"0 0. 0. 1. 100. 3300"]),
        ("RAPID\nFEDRAT/100\nGOTO/0,0,1\nGOTO/1,0,0\nEND-OF-PATH",
         [b"0", b"0 0. 0. 1. -2. 0", b"1", b"0 1. 0. 0. 100. 3300"]),
    ]:
        src.write_text(cls)
        report = convert(src, dst).stdout.decode()
        assert "警告：工序 1 无 TOOL PATH 名称（匿名工序）" in report
        assert dst.read_bytes().splitlines()[40:-2] == expected
    print("PASS CLI v2.8.5 modal: lower case, origin, RAPID then FEDRAT, anonymous warning")


def check_errors(folder):
    source, dest = folder / "reject.cls", folder / "reject.nci"
    prefix = ("TOOL PATH/A\nTLDATA/MILL,10\nSPINDL/RPM,1500,CLW\nFEDRAT/250\nGOTO/1,2,3\n"
              "END-OF-PATH\nTOOL PATH/B\nTLDATA/MILL,6\nLOAD/TOOL,5,ADJUST,5\n")
    cut = "FEDRAT/250\nGOTO/10,0,0\n"
    cases = [
        ("SPINDL/RPM,8000,CCLW\n"+cut, 10, "CCLW"),
        ("SPINDL/RPM,8000,CLW\nSPINDL/RPM,1000,CLW\n"+cut, 11, "SPINDL"),
        ("PAINT\n"+cut, 10, "PAINT"), ("TOOL PATH/C\n"+cut, 10, "TOOL PATH"),
        ("RAPID\nGOTO/10,0,0\n"+cut, 13, "零长"),
        ("FEDRAT/25\nRAPID\nGOTO/10,0,0\nGOTO/1,0,0\n", 13, "GOTO"),
        ("SPINDL/RPM,1e-323,CLW\n"+cut, 10, "SPINDL"),
        ("FEDRAT/0.00009999\nGOTO/1,0,0\n", 10, "FEDRAT"),
        ("FEDRAT/100001\nGOTO/1,0,0\n", 10, "FEDRAT"),
        ("SPINDL/RPM,200000,CLW\n"+cut, 10, "SPINDL"),
        ("RAPID\nGOTO/1e20,0,1\n"+cut, 11, "GOTO"),
        ("RAPID\nGOTO/1,0,1\nFEDRAT/10\nCIRCLE/1000001,0,0,0,0,1,1000000\nGOTO/2,0,1\n", 13, "圆心"),
        ("RAPID\nGOTO/1,0,1\nFEDRAT/10\nCIRCLE/0,0,0,0,0,1,1000001\nGOTO/0,1,1\n", 13, "半径"),
        ("FEDRAT/10\nGOTO/1,0,0\nCIRCLE/0,0,0,0,0,1,1\nGOTO/1.005,0,0\n", 12, "零扫角"),
    ]
    for start, end in [(600, 600.5), (600, 599.4), (599.9899, 600), (600.011, 600)]:
        cases.append((f"FEDRAT/10\nGOTO/{start},0,0\nCIRCLE/0,0,0,0,0,1,600\nGOTO/0,{end},0\n", 12, "0.01"))
    for case, line, message in cases:
        source.write_text(prefix + case + "END-OF-PATH")
        for flags in [(), ("--mode=split",), ("--single", "--override-feed")]:
            run = convert(source, dest, ("250", "9000", "10", *flags), expect=False)
            assert f"第 {line} 行".encode() in run.stderr and message.encode() in run.stderr, run.stderr
            assert not run.stdout and not list(folder.glob("reject*.nci*"))
    source.write_text(prefix.replace("MILL,6", "MILL,1000.00001") + cut + "END-OF-PATH")
    assert "第 8 行".encode() in convert(source, dest, expect=False).stderr
    source.write_text(prefix + "SPINDL/RPM,8000,CLW\n" + cut + "END-OF-PATH")
    for args in [("99999999", "9000", "10"), ("250", "200000", "10"), ("250", "9000", "1000.00001")]:
        convert(source, dest, args, expect=False)
    for i in range(3):
        for value in ("1e-323", "0.000099999999999999999999"):
            args = ["250", "9000", "10", "--override-feed"]
            args[i] = value
            assert b"0.0001" in convert(source, dest, args, expect=False).stderr
    assert not list(folder.glob("reject*.nci*"))
    print("PASS v2.8.5: late failures including multi-tool CCLW, ranges, arc tolerance, exact lines, no output")


def check_feed_scale(folder):
    src, dst = folder / "freq.cls", folder / "freq.nci"
    # Many distinct feeds and a late tie. The earlier key must win even when
    # the other one reached the maximum count first, across table resizes.
    for n in (20000, 100000):
        feeds = [Decimal(100) + Decimal(i)/100 for i in range(n)]
        feeds += [feeds[-1], feeds[0]]
        src.write_text("RAPID\nGOTO/0,0,10\n" + "".join(
            f"FEDRAT/{f}\nGOTO/0,0,{-i}\n" for i, f in enumerate(feeds)) + "END-OF-PATH")
        start = time.monotonic()
        run = subprocess.run(["./cls2nci_cli", src, dst, "250", "1500", "10"],
                             capture_output=True, timeout=10, check=True)
        elapsed = time.monotonic() - start
        text = run.stdout.decode()
        assert f"直线移动 {len(feeds)}" in text and f"CLS 进给 100 mm/min（范围 100-{feeds[-2]}）" in text
        assert header(dst)["20004"][10:13] == [b"250.", b"100.", b"250."]
        values = [row.split()[4] for row in dst.read_bytes().split(b"\r\n")[43:-3:2]]
        assert values == [formatted(f).encode() for f in feeds]
        print(f"PASS v2.8.5: {n} distinct feeds, all values, tie and range, {elapsed:.3f}s (limit 10s)")


def check_long_report(folder):
    src, dst = folder / "long.cls", folder / "long.nci"
    src.write_text("".join(f"TOOL PATH/OP{i}\nFEDRAT/1\nGOTO/0,0,{i}\nEND-OF-PATH\n"
                           for i in range(1, 121)))
    text = convert(src, dst, ("250", "9000", "10", "--mode=split")).stdout.decode()
    assert len(text) > 4096 and text.count("末段无退刀") == 120
    assert all(f"工序 {i}  末段 Z {i} mm" in text and f"输出文件 {folder}/long_{i}.nci" in text
               for i in range(1, 121))
    print("PASS v2.8.5: 120 operations, no truncation of final Z warnings or output list")


def rejected(src, dst, line, reason):
    for existing in (False, True):
        if existing:
            dst.write_bytes(b"preserve")
        else:
            dst.unlink(missing_ok=True)
        run = convert(src, dst, expect=False)
        message = run.stderr.decode()
        assert not run.stdout and f"第 {line} 行：" in message and reason in message, (src.read_text(), message)
        assert not list(dst.parent.glob(dst.name + ".tmp.*"))
        if existing:
            assert dst.read_bytes() == b"preserve"
        else:
            assert not dst.exists()


def check_translated_sweeps(folder):
    src, dst = folder / "sweep.cls", folder / "sweep.nci"
    D = Decimal
    shifts = [(0, 0), ("35.00001", "-21.99999"), ("-1200.50001", "8300.40001"),
              ("900000.00001", "800000.00001"), ("-990000.00001", "-910000.00001")]
    total = 0
    for tx, ty in shifts:
        cx, cy = D(tx), D(ty)
        for k in (1, -1):
            # Mirror the local input with the normal so the expected sweep is identical.
            for sx, sy, ex, ey, radius, expected in [
                ("1", ".0001", "1.0001", ".0001", "1.00005", 1),
                ("1", "0", "1", "-.0001", "1", 1),
                ("1", "0", "1", "-.00007", "1", "1%"),
                (".001", "0", "-.001", "-1e-8", ".001", 1),
                (".001", "0", "-.001", "1e-8", ".001", "退化"),
                (".0001", "0", "0", ".0001", ".0001", 2),  # grid determinant -1
                ("1", "0", "-1", "1e-22", "1", "退化"),
                ("1", "0", "-1", ".0001", "1", 2),
                ("3", "4", "-3", "-4", "5", 1),
                ("5", "0", "-3", "4", "5", 2),
                ("5", "0", "0", "5", "5", 2),
                ("5", "0", "3", "4", "5", 2),
                ("1", "0", "1", "0", "1", 2),
            ]:
                x, y, u, v = cx + D(sx), cy + k * D(sy), cx + D(ex), cy + k * D(ey)
                src.write_text(f"FEDRAT/100\nGOTO/{x},{y},0\nCIRCLE/{cx},{cy},0,0,0,{k},{radius}\n"
                               f"GOTO/{u},{v},-9\nEND-OF-PATH\n")
                total += 1
                if isinstance(expected, str):
                    rejected(src, dst, 3, expected)
                    continue
                convert(src, dst)
                rows = dst.read_bytes().splitlines()[42:-2]
                assert rows[::2] == [b"2" if k == 1 else b"3"] * expected
                fields = [row.decode().split() for row in rows[1::2]]
                assert all(f[4:6] == [formatted(cx), formatted(cy)] and
                           f[7:] == ["-1.", "100.", "0"] for f in fields)
                assert fields[-1][2:4] == [formatted(u), formatted(v)] and fields[-1][6] == "-9."
                if expected == 2:
                    assert fields[0][2:4] == [formatted(cx-D(sx)), formatted(cy-k*D(sy))]
                    theta = math.tau - math.atan2(float(ey), float(ex))
                    assert fields[0][6] == formatted(D(str(-9 * math.pi / theta)))
    for tx in (0, 50, 50000, 900000):
        for k in (1, -1):
            src.write_text(f"FEDRAT/100\nGOTO/{tx}.00005,1e-9,0\n"
                           f"CIRCLE/{tx}.0000499999,0,0,0,0,{k},.0001\n"
                           f"GOTO/{D(tx)-D('.0001')},0,-1\nEND-OF-PATH")
            rejected(src, dst, 3, "径长")
            total += 1
    print(f"PASS H01: {total} sweeps, signed translations, both normals, small/half/large/full and short vectors")


def check_decimal_radii(folder):
    src, dst = folder / "radius.cls", folder / "radius.nci"
    D = Decimal
    cases = 0
    for shift in map(D, ("0", "900000.00001", "-700000.00001")):
        for r in map(D, (".005", ".01", ".1", "1", "123")):
            tol = min(D(".01"), max(D(".0001"), r / 100))
            for side in (1, -1):
                for offset in (-1, 0, 1):
                    length = r + side * (tol + D("1e-12") * offset)
                    src.write_text(f"FEDRAT/100\nGOTO/{shift+length},{shift},0\n"
                                   f"CIRCLE/{shift},{shift},0,0,0,1,{r}\n"
                                   f"GOTO/{shift},{shift-r},0\nEND-OF-PATH")
                    if offset > 0:
                        rejected(src, dst, 3, "半径")
                    else:
                        convert(src, dst)
                        assert dst.read_bytes().splitlines()[41].split()[1] == formatted(shift+length).encode()
                    cases += 1
    # Exact non-axial boundary (0.606, 0.808), and a perturbation invisible to binary64.
    for y in ("0.808", "0.808000000000000000000001"):
        src.write_text(f"FEDRAT/1\nGOTO/.606,{y},0\nCIRCLE/0,0,0,0,0,1,1\nGOTO/0,-1,0\nEND-OF-PATH")
        if y == "0.808":
            convert(src, dst)
        else:
            rejected(src, dst, 3, "半径")
    for r, accept in [("1e-7", False), (".00006666666666666666", False),
                      (".00006666666666666667", True), (".0001", True)]:
        c = D(".00005") - D(r) if r == "1e-7" else D(0)
        src.write_text(f"FEDRAT/1\nGOTO/{c+D(r)},{c},0\nCIRCLE/{c},{c},0,0,0,-1,{r}\n"
                       f"GOTO/{c},{c+D(r)},0\nEND-OF-PATH")
        if accept:
            convert(src, dst)
        else:
            rejected(src, dst, 3, "50%")
    print(f"PASS M01 L01: sub-grid distortion, {cases} translated radius limits and oblique squared distances")


def check_pitch_boundaries(folder):
    src, dst = folder / "pitch.cls", folder / "pitch.nci"
    # End Z for a midpoint exactly at a half step. Oblique values were
    # evaluated independently as Zs + (B-Zs)*(2*pi-atan2(y,x))/pi.
    cases = [
        ("5", "0", "1", "1.0001", True),
        ("0", "5", "10", "10.000075", True),
        ("-3.5355", "3.5355", "1", "1.0000625", True),
        ("3.5355", "3.5355", "1", "1.0000875", True),
        ("3", "4", "1", "1.00008524163823495667258245989237752594740488654761130821054", False),
        ("-3", "4", "1", "1.00006475836176504332741754010762247405259511345238869178946", False),
        ("4", "3", "900000", "-715650.51168102153175067860978699283908956809040133875789116837", False),
    ]
    total = 0
    with localcontext() as context:
        context.prec = 80
        for x, y, zs, ze, rational in cases:
            for sign in (1, -1):
                for k in (1, -1):
                    for side in ((-1, 0, 1) if rational else (-1, 1)):
                        delta = Decimal("1e-18" if rational else "1e-40") * side
                        start = sign * Decimal(zs)
                        end = sign * (Decimal(ze) + delta)
                        shift = Decimal(".00001") if k < 0 else Decimal(0)
                        src.write_text(f"FEDRAT/100\nGOTO/{shift+5},0,{start}\n"
                                       f"CIRCLE/{shift},0,0,0,0,{k},5\n"
                                       f"GOTO/{shift+Decimal(x)},{k*Decimal(y)},{end}\nEND-OF-PATH")
                        convert(src, dst)
                        rows = dst.read_bytes().splitlines()[42:-2]
                        assert rows[::2] == [b"2" if k == 1 else b"3"] * 2
                        base = Decimal(0 if zs == "900000" else zs)
                        expected = sign * (base + (Decimal(".0001") if side >= 0 else 0))
                        assert rows[1].split()[6] == formatted(expected).encode(), (src.read_text(), rows)
                        assert rows[3].split()[6] == formatted(end).encode()
                        total += 1
    print(f"PASS M02: {total} signed midpoint boundaries, 225/270/315/360, oblique and cancelling Z")


def check_precision_guards(folder):
    src, dst = folder / "limit.cls", folder / "limit.nci"
    # Even the last accepted input digit can turn a half into a long arc.
    src.write_text("FEDRAT/1\nGOTO/1,0,0\nCIRCLE/0,0,0,0,0,1,1\nGOTO/-1,1e-323,1\nEND-OF-PATH")
    rejected(src, dst, 3, "退化")
    # The angular difference from 270 degrees is below the fixed-point
    # resolution, and the nominal midpoint is exactly on the boundary.
    inconclusive = ("FEDRAT/100\nGOTO/10,0,10\nCIRCLE/0,0,0,0,0,1,10\n"
                    "GOTO/1e-100,10,10.000075\nEND-OF-PATH")
    rejected_body = [
        (inconclusive, "舍入边界"),
        ("FEDRAT/100\nGOTO/1,0,0\nCIRCLE/0,0,0,0,0,1,1\n"
         "GOTO/-1,.00009900990098359605592339331468476199110744,-2\nEND-OF-PATH", "超过 1%"),
        ("FEDRAT/1\nGOTO/.00005,.0000499,0\nCIRCLE/.0000499,.0000499,0,0,0,-1,1e-7\n"
         "GOTO/.0000499,.00005,0\nEND-OF-PATH", "径长"),
        ("FEDRAT/1\nGOTO/1,0,0\nCIRCLE/0,0,0,0,0,1,1\nGOTO/0,-1.010000000001,0\nEND-OF-PATH", "半径"),
    ]
    first, second = folder / "limit_1.nci", folder / "limit_2.nci"
    first.write_bytes(b"first")
    for body, reason in rejected_body:
        src.write_text("FEDRAT/1\nGOTO/0,0,0\nEND-OF-PATH\nTOOL PATH/B\n" + body)
        rejected(src, dst, 7, reason)
        run = convert(src, dst, ("250", "1500", "10", "--mode=split"), expect=False)
        assert "第 7 行：CIRCLE" in run.stderr.decode() and not run.stdout
        assert first.read_bytes() == b"first" and not second.exists() and not list(folder.glob("limit*.tmp.*"))
    print("PASS H01 M01 M02 L01: final decimal digit, unresolved rounding, late single/split failures")


def check_path_components(folder):
    src, dst = folder / "modal.cls", folder / "modal.nci"
    msys = "MSYS/0,0,0,1,0,0,0,1,0\n"
    cut = "FEDRAT/100\nGOTO/0,0,1\nEND-OF-PATH\n"
    for prefix, line in [("", 1), (msys, 2)]:
        src.write_text(prefix + "END-OF-PATH\nTOOL PATH/B\n" + msys + cut)
        rejected(src, dst, line, "END-OF-PATH")
    src.write_text(msys + cut + "TOOL PATH/B\n" + msys + cut)
    report = convert(src, dst).stdout.decode()
    assert "工序 2" in report and report.count("匿名工序") == 1
    src.write_text(msys + "TOOL PATH/A\n" + cut)
    assert "匿名工序" not in convert(src, dst).stdout.decode()
    src.write_text(msys + "TOOL PATH/A\n" + msys + cut)
    rejected(src, dst, 3, "MSYS")
    for delta, ok in [("0.0000009999999", True), ("1e-6", True),
                      (".0000010000009", False), (".0000010000011", False),
                      (".00000100000000000000001", False)]:
        for value in (delta, "-" + delta):
            for body, line, key in [
                (f"MSYS/{value},0,0,1,0,0,0,1,0\n" + cut, 1, "MSYS"),
                (f"FEDRAT/1\nGOTO/1,0,0,{value},0,1\nEND-OF-PATH", 2, "GOTO"),
                (f"FEDRAT/1\nGOTO/1,0,0\nCIRCLE/0,0,0,0,{value},-1,1\n"
                 "GOTO/0,1,0\nEND-OF-PATH", 3, "CIRCLE"),
            ]:
                src.write_text(body)
                if ok:
                    convert(src, dst)
                else:
                    rejected(src, dst, line, key)
    for value, ok in [(".999999", True), ("1.000001", True),
                      (".9999989999999999999999", False), ("1.000001000000000000001", False)]:
        for body, line, key in [
            (f"MSYS/0,0,0,{value},0,0,0,1,0\n" + cut, 1, "MSYS"),
            (f"FEDRAT/1\nGOTO/1,0,0,0,0,{value}\nEND-OF-PATH", 2, "GOTO"),
            (f"FEDRAT/1\nGOTO/1,0,0\nCIRCLE/0,0,0,0,0,-{value},1\n"
             "GOTO/0,1,0\nEND-OF-PATH", 3, "CIRCLE"),
        ]:
            src.write_text(body)
            if ok:
                convert(src, dst)
            else:
                rejected(src, dst, line, key)
    print("PASS M03 L02: orphan end, fresh path state, anonymous start, exact 1e-6 component bounds")


def check_pipes(folder):
    src, dst = folder / "fifo.cls", folder / "fifo.nci"
    os.mkfifo(src)
    run = subprocess.run(["./cls2nci_cli", src, dst, "250", "1500", "10"],
                         capture_output=True, timeout=1)
    assert run.returncode == 1 and "普通文件" in run.stderr.decode() and not dst.exists()
    assert not run.stdout
    print("PASS L03: FIFO without writer rejected within one second")
    src, dst = folder / "pipe.cls", folder / "pipe.nci"
    for n, unbuffered in [(2, True), (2, False), (20, False)]:
        src.write_text("TOOL PATH/A\nFEDRAT/100\nGOTO/0,0,0\nEND-OF-PATH\n" * n)
        paths = [folder / f"pipe_{i+1}.nci" for i in range(n)]
        for path in paths:
            path.write_bytes(b"old")
        prefix = ["stdbuf", "-o0"] if unbuffered else []
        r, w = os.pipe()
        os.close(r)
        try:
            run = subprocess.run([*prefix, "./cls2nci_cli", src, dst, "250", "1500", "10", "--mode=split"],
                                 stdout=w, stderr=subprocess.PIPE, timeout=5)
        finally:
            os.close(w)
        assert run.returncode == 0 and "已提交" in run.stderr.decode() and "报告输出失败" in run.stderr.decode()
        assert all(p.read_bytes().endswith(b"1003\r\n0. 0. 0.\r\n") for p in paths)
        assert not dst.exists() and set(folder.glob("pipe_*.nci*")) == set(paths)
    print("PASS L04: closed stdout (unbuffered, default, long), rc=0, committed files, no temporary/backup files")


def check_tool_bytes(before, after, tools, target):
    """Only replace the six verified digit spans per operation. Preserve every separator."""
    assert before.endswith(TAIL)
    lines = before[:-2].split(b"\r\n")
    assert len(lines) % 2 == 0 and not any(b"\r" in s or b"\n" in s for s in lines)
    headers = []
    for index in range(0, len(lines), 2):
        code = lines[index]
        if code == b"1050":
            assert len(headers) < len(tools)
            headers.append([])
        if code not in (b"20004", b"1001"):
            continue
        assert headers
        headers[-1].append(code)
        row = lines[index+1]
        fields = list(re.finditer(rb"\S+", row))
        assert len(fields) == (16 if code == b"20004" else 18)
        for number in ((10, 9, 1) if code == b"20004" else (6, 5, 4)):
            span = fields[number-1]
            assert span.group() == str(tools[len(headers)-1]).encode()
            row = row[:span.start()] + str(target).encode() + row[span.end():]
        lines[index+1] = row
    assert headers == [[b"20004", b"1001"]] * len(tools)
    assert after == b"\r\n".join(lines) + b"\r\n"


def check_tool_override(folder):
    src = folder / "tool_override.cls"
    src.write_text(
        "TOOL PATH/A\nLOAD/TOOL,2,ADJUST,2\nTLDATA/MILL,10\nSPINDL/RPM,4200,CLW\n"
        "FEDRAT/100\nGOTO/0,0,0\nEND-OF-PATH\n"
        "TOOL PATH/B\nLOAD/TOOL,7,ADJUST,3\nTLDATA/MILL,6\nSPINDL/RPM,5700,CLW\n"
        "FEDRAT/200\nGOTO/1,0,0\nEND-OF-PATH\n"
        "TOOL PATH/C\nFEDRAT/300\nGOTO/3,1,0\nEND-OF-PATH\n")
    tools = [2, 7, 7]
    for split in (False, True):
        dst = folder / "tool.nci"
        paths = [folder / f"tool_{i}.nci" for i in (1, 2, 3)] if split else [dst]
        groups = [[t] for t in tools] if split else [tools]

        def output(*flags):
            for path in paths:
                path.unlink(missing_ok=True)
            mode = "--mode=split" if split else "--mode=single"
            run = convert(src, dst, ("250", "9000", "10", mode, *flags))
            assert not run.stderr and listed_paths(run.stdout) == [os.fsencode(p) for p in paths]
            return [p.read_bytes() for p in paths], run.stdout.decode()

        baseline, report = output()
        assert "刀号覆盖" not in report and "ADJUST 与刀号不同" in report
        assert baseline == output("--no-override-tool-number")[0]
        for value in (9, 2, 2147483647):
            changed, report = output("--tool-number", str(value))
            assert changed == output(f"--tool-number={value}")[0]
            assert f"刀号覆盖：2→{value}" in report and "多刀号已统一" in report
            assert "ADJUST 与刀号不同" in report and report.count(f"  T{value}  ") == len(tools)
            for plain, forced, original in zip(baseline, changed, groups, strict=True):
                check_tool_bytes(plain, forced, original, value)

        # Prove the check detects corruption beyond the first header, even in split mode.
        plain, forced, original = baseline[-1], changed[-1], groups[-1]
        for marker in (b"2147483647", b"300.", b"\xb4\xd6", b"\r\n"):
            pos = forced.rindex(marker)
            corrupted = forced[:pos] + b"X" + forced[pos+1:]
            try:
                check_tool_bytes(plain, corrupted, original, value)
            except AssertionError:
                continue
            raise AssertionError("undetected tool, motion, GBK or CRLF corruption")
    print("PASS L05 CLI: every operation, all six fields, unchanged other bytes and injected corruption in both modes")
    check_option_errors(folder, src)


def check_option_errors(folder, src):
    off, on = "--no-override-tool-number", "--override-tool-number"
    feed, no_feed = "--override-feed", "--no-override-feed"
    tool = "--tool-number"
    cases = [(tool, value) for value in ("", " ", "abc", "0", "-1", "1.5", "1e-3",
                                         "2147483647.0000000001", "2147483648", "9e308", "9"*640)]
    cases += [(tool,), (tool + "=",), (on,)]
    duplicates = [(tool, "0", tool, "9"), (tool, "9", tool, "0"), (tool, "9", tool, "9"),
                  (tool, "7", tool + "=9"), (tool + "=abc", feed, tool, "9"),
                  (tool + "=", tool + "=9"), (tool, tool, "9"), (tool, off),
                  (tool, "abc", off), (off, tool, "9"), (tool + "=9", off),
                  (on, tool, "9"), (tool + "=9", on), (on, off), (off, on), (off, off), (on, on)]
    checks = [(1, "覆盖刀具号", args) for args in cases]
    checks += [(2, "刀号覆盖选项重复或冲突", args) for args in duplicates]
    checks += [(2, "进给覆盖选项冲突", args) for args in [(feed, no_feed), (no_feed, feed)]]
    single = [("--single",), ("--mode", "single"), ("--mode=single",)]
    split = [("--mode", "split"), ("--mode=split",), ("--mode", "separate"), ("--mode=separate",)]
    modes = single + split
    pairs = [(*a, *b) for a in modes for b in modes]
    work = folder / "reject_options"
    work.mkdir()
    dest = work / "out.nci"

    def snapshot():
        return {p.name: (p.stat().st_ino, p.stat().st_mtime_ns, p.read_bytes()) for p in work.iterdir()}

    def reject(path, status, reason, flags):
        run = subprocess.run(["./cls2nci_cli", path, dest, "250", "9000", "10", *flags],
                             capture_output=True)
        assert run.returncode == status and reason in run.stderr.decode() and not run.stdout, flags
        assert snapshot() == previous, flags

    for existing in (False, True):
        if existing:
            for suffix in ("", "_1", "_2", "_3"):
                (work / f"out{suffix}.nci").write_bytes(b"old\x00\xff" + suffix.encode())
        previous = snapshot()
        for mode in ("--mode=single", "--mode=split"):
            for status, reason, flags in checks:
                reject(src, status, reason, (mode, *flags))
        for flags in pairs:
            reject(src, 2, "输出模式选项重复或冲突", flags)
        for flags in [("--mode",), ("--mode=",), ("--mode", "other"), ("--mode", "--single")]:
            reject(src, 2, "用法", flags)
    # Option conflicts must be rejected before attempting to read even a missing input.
    missing = work / "missing.cls"
    reject(missing, 2, "刀号覆盖选项重复或冲突", (tool, "0", tool, "9"))
    for a in modes:
        for b in modes:
            reject(missing, 2, "输出模式选项重复或冲突", (*a, no_feed, tool, "7", *b))
    print(f"PASS M02: {4 * len(checks)} invalid or conflicting calls, single/split, no creation or overwrite")

    # Test every alias alone, checking actual targets as well as the reported list.
    base = folder / "aliases.nci"
    parts = [folder / f"aliases_{i}.nci" for i in (1, 2, 3)]
    convert(src, base)
    default_bytes = base.read_bytes()
    for flags in modes:
        for path in [base, *parts]:
            path.unlink(missing_ok=True)
        run = convert(src, base, ("250", "9000", "10", *flags))
        paths = [base] if flags in single else parts
        assert not run.stderr and listed_paths(run.stdout) == [os.fsencode(p) for p in paths]
        assert sorted(folder.glob("aliases*.nci")) == paths
        data = [p.read_bytes() for p in paths]
        assert all(part.endswith(TAIL) for part in data)
        assert b"".join(part.removesuffix(TAIL) for part in data) + TAIL == default_bytes
    print(f"PASS D02: {len(modes)} mode forms, {len(pairs)} ordered pairs rejected on fresh, existing and missing-input cases")


def check_tool_notation(folder):
    for doc in ("README.md", "MAPPING.md"):
        text = Path(doc).read_text(encoding="utf-8")
        assert all(example in text for example in ("1.0", "1e2", "1.5", "1e-3", "恰为"))
    src, dst = folder / "notation.cls", folder / "notation.nci"
    body = "FEDRAT/120\nGOTO/1,0,0\nEND-OF-PATH\n"
    args = ("250", "9000", "10")
    src.write_text(body)
    convert(src, dst, (*args, "--override-feed"))
    plain = dst.read_bytes()
    for value, expected in (("1.0", 1), ("2.", 2), ("1e2", 100), ("+09", 9), ("2.147483647e9", 2147483647)):
        src.write_text(f"LOAD/TOOL,{value},ADJUST,{value}\n" + body)
        convert(src, dst, (*args, "--override-feed"))
        loaded = dst.read_bytes()
        check_tool_bytes(plain, loaded, [1], expected)
        src.write_text(body)
        convert(src, dst, (*args, "--tool-number", value, "--override-feed"))
        assert dst.read_bytes() == loaded
    for value in ("1.5", "1e-3", "2147483647.0000000001"):
        src.write_text(f"LOAD/TOOL,{value},ADJUST,1\n" + body)
        failed = convert(src, dst, (*args, "--tool-number", "9"), expect=False)
        assert "第 1 行" in failed.stderr.decode() and b"LOAD" in failed.stderr and dst.read_bytes() == loaded
    print("PASS L03: exact integer decimals and exponents agree with LOAD, fractional values fail")


def check_demo(folder):
    # Run the command copied from the README in an isolated copy of the example.
    work = folder / "demo"
    examples = work / "examples"
    examples.mkdir(parents=True)
    shutil.copyfile("examples/tool-number-demo.cls", examples / "tool-number-demo.cls")
    (work / "cls2nci_cli").symlink_to(Path("cls2nci_cli").resolve())
    readme = Path("examples/README.md").read_text(encoding="utf-8")
    assert "合成示例" in readme
    command, = re.findall(r"^(\.\./cls2nci_cli .+)$", readme, re.MULTILINE)
    args = shlex.split(command)
    assert args == ["../cls2nci_cli", "tool-number-demo.cls", "demo.nci", "250", "9000", "10", "--tool-number", "9"]
    run = subprocess.run(args, cwd=examples, capture_output=True, check=True)
    assert "刀号覆盖：2→9" in run.stdout.decode() and "多刀号已统一" in run.stdout.decode()
    forced = (examples / "demo.nci").read_bytes()
    src = examples / args[1]
    plain = work / "plain.nci"
    convert(src, plain)
    check_tool_bytes(plain.read_bytes(), forced, [2, 7], 9)
    assert b"0\r\n0 0. 0. 5. -2. 0\r\n1\r\n0 0. 0. 0. 250. 0\r\n" in forced
    assert b"1\r\n0 1. 0. 0. 300. 3300\r\n" in forced
    print("PASS L01: documented synthetic demo command, both feeds and both sets of six fields")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as work:
        check_files(Path(work))
        check_path_listing(Path(work))
        check_file_size_limit(Path(work))
        check_input_errors(Path(work))
        check_concurrent_rewrite(Path(work))
        check_headers(Path(work))
        check_full_arcs(Path(work))
        check_large_sweep_split(Path(work))
        check_rounded_arcs(Path(work))
        check_translated_halves(Path(work))
        check_record_modes(Path(work))
        check_errors(Path(work))
        check_v2(Path(work))
        check_fedrat_errors(Path(work))
        check_batch_save(Path(work))
        check_mirrored_arcs(Path(work))
        check_nx_scale(Path(work))
        check_large_arcs(Path(work))
        check_moves(Path(work))
        check_feed_scale(Path(work))
        check_long_report(Path(work))
        check_translated_sweeps(Path(work))
        check_decimal_radii(Path(work))
        check_pitch_boundaries(Path(work))
        check_precision_guards(Path(work))
        check_path_components(Path(work))
        check_pipes(Path(work))
        check_tool_override(Path(work))
        check_tool_notation(Path(work))
        check_demo(Path(work))
