"""Linux checks of Win32 wiring, the actual selection function and scaled geometry."""
from pathlib import Path
import re
import subprocess
import tempfile

source = Path(__file__).with_name("main_win32.c").read_text(encoding="utf-8")


def check_selection():
    # Verify both entry points, then compile their shared function with control stubs.
    assert "case ID_OPEN: browse(0);" in source
    browse = source.split("static void browse(int output) {")[1].split("\n}")[0]
    assert "GetOpenFileNameW(&ofn)" in browse and "else choose_source();" in browse
    drop = source.split("case WM_DROPFILES:")[1].split("case WM_COMMAND:")[0]
    assert "DragQueryFileW" in drop and "if (ok) choose_source();" in drop
    assert "SendMessageW(ui.override_tool, BM_GETCHECK, 0, 0) == BST_CHECKED" in source
    assert "fill_number(ui.tool_number, r->cls_tool)" in source
    assert "首工序有效刀号" in source
    readme = Path(__file__).with_name("README.md").read_text(encoding="utf-8").replace("**", "")
    assert "首工序有效刀号" in readme and "首工序没有 LOAD 时缺省为 1" in readme

    choose = re.search(r"static void choose_source\(void\) \{.*?\n\}", source, re.S).group()
    harness = r"""
#include <assert.h>
#include <wchar.h>
#include <string.h>
#define lstrlenW wcslen
enum { BM_SETCHECK = 1, BST_UNCHECKED = 0 };
static struct {
    wchar_t selected[80], path[80], src[80], dest[80], feed[80], rpm[80], diameter[80], tool_number[80];
    int override_tool;
} ui;
static int checked, scans, errors;
static int extension(const wchar_t *path, const wchar_t *ext) {
    return wcscmp(wcsrchr(path, '.'), ext) == 0;
}
static void problem(const wchar_t *message) { assert(*message); ++errors; }
static void SetWindowTextW(wchar_t *control, const wchar_t *value) { wcscpy(control, value); }
static void SendMessageW(int control, int msg, int state, int unused) {
    assert(control == ui.override_tool && msg == BM_SETCHECK && !unused);
    checked = state;
}
static void start_job(int scan) {
    assert(scan && !checked && !wcscmp(ui.tool_number, L"1"));
    ++scans;
}
""" + choose + r"""
int main(void) {
    wcscpy(ui.selected, L"previous.cls");
    choose_source();
    checked = 1;
    wcscpy(ui.tool_number, L"9");
    wcscpy(ui.selected, L"invalid.txt");
    choose_source();
    assert(checked && errors == 1 && scans == 1 && !wcscmp(ui.path, L"previous.cls"));
    wcscpy(ui.selected, L"multi.cls");
    choose_source();
    assert(!checked && scans == 2 && !wcscmp(ui.path, L"multi.cls"));
    assert(!wcscmp(ui.dest, L"multi.nci"));
}
"""
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / "selection_test"
        subprocess.run(["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-x", "c", "-", "-o", exe],
                       input=harness.encode(), check=True)
        subprocess.run([exe], check=True)
    print("PASS M01: browse/drop wiring, simulated controls reset before scan, invalid selection preserved")


def check_layout():
    def bounds(control):
        call = re.search(rf"ui\.{control}\s*=\s*child\((.*?)\);", source, re.S).group(1)
        x, y, width, height = map(int, call.split(",")[-5:-1])
        assert width > 0 and height > 0
        return y, y + height

    _, bottom = bounds("override_tool")
    top, _ = bounds("convert")
    assert "MulDiv(v, ui.dpi, 96)" in source and "px(y+height)" in source
    for dpi in range(96, 481):
        # MulDiv rounds each positive edge to the nearest pixel, not the height separately.
        gap = (top * dpi + 48) // 96 - (bottom * dpi + 48) // 96
        assert gap > 0, (dpi, gap)
    print(f"PASS L04: {top-bottom} logical pixels between checkbox and button, DPI 96..480")


if __name__ == "__main__":
    check_selection()
    check_layout()
