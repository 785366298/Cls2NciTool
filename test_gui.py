"""Linux tests for the Win32 selection flow, conversion options and scaled geometry."""
from pathlib import Path
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parent
source = (root / "main_win32.c").read_text(encoding="utf-8")


def section(start, end):
    pos = source.index(start)
    return source[pos:source.index(end, pos)]


def check_selection():
    assert "reset_source_settings();" in section("static int controls(", "static void panel(")
    assert "首工序有效刀号" in source
    readme = (root / "README.md").read_text(encoding="utf-8").replace("**", "")
    assert "首工序有效刀号" in readme and "首工序没有 LOAD 时缺省为 1" in readme

    # Compile the real Win32 event branches and job snapshots. Replace OS calls,
    # then run the same scan and conversion core synchronously, without saving.
    harness = r"""
#include "cls2nci_core.h"
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wctype.h>
typedef int HWND, HANDLE, BOOL, HINSTANCE, HFONT, LONG, HDROP;
typedef unsigned DWORD, UINT;
typedef struct {
    int lStructSize, hwndOwner, nMaxFile, Flags;
    const wchar_t *lpstrFilter, *lpstrTitle, *lpstrDefExt;
    wchar_t *lpstrFile;
} OPENFILENAMEW;
enum { FALSE, TRUE, CSTR_EQUAL, BM_GETCHECK, BM_SETCHECK, WM_COMMAND, WM_DROPFILES };
enum { BST_UNCHECKED, BST_CHECKED };
enum { BN_CLICKED, EN_SETFOCUS, EN_KILLFOCUS };
enum { OFN_EXPLORER, OFN_PATHMUSTEXIST, OFN_NOCHANGEDIR, OFN_HIDEREADONLY, OFN_FILEMUSTEXIST };
#define lstrlenW wcslen
#define ARRAYSIZE(s) (sizeof(s)/sizeof(*(s)))
#define GetLastError() 1
#define CloseHandle(a) ((void)(a))
#define InvalidateRect(a,b,c) ((void)0)
#define LOWORD(w) ((w)&65535)
#define HIWORD(w) ((w)>>16)
#define MessageBoxW(w,text,title,flags) (++alerts)
#define CreateThread(a,b,f,job,c,d) start_thread(job)
#define GetSaveFileNameW GetOpenFileNameW
#define CommDlgExtendedError() dialog_error
""" + section("enum { WIDTH", "static int px(") + r"""
static int checked[ID_OVERRIDE_TOOL+1], disabled[ID_OVERRIDE_TOOL+1];
static wchar_t edits[ID_OVERRIDE_TOOL+1][128];
static const wchar_t *choice;
static int errors, alerts, dialog_error, thread_fails, drag_enabled;
static SourceStamp current_stamp = {1, 2, 3, 4};
static int stamp_fail;

static int stamp_from_path(const wchar_t *path, SourceStamp *stamp, DWORD *code) {
    (void)path;
    if (stamp_fail) { *code = 5; return 0; }
    (void)code;
    *stamp = current_stamp;
    return 1;
}
static int same_stamp(const SourceStamp *a, const SourceStamp *b) {
    return a->size == b->size && a->write_time == b->write_time &&
           a->volume_id == b->volume_id && a->file_id == b->file_id;
}

static void show_status(enum Status s, const wchar_t *value) { assert(value); ui.status = s; }
static void problem(const wchar_t *msg) { assert(*msg); ++errors; }
static void io_error(const wchar_t *msg, DWORD code) { assert(code); problem(msg); }
static int SendMessageW(HWND h, int msg, int val, int unused) {
    assert(!unused);
    if (msg == BM_SETCHECK) checked[h] = val;
    else assert(msg == BM_GETCHECK);
    return checked[h];
}
static void SetWindowTextW(HWND h, const wchar_t *s) {
    assert(wcslen(s) < ARRAYSIZE(edits[h]));
    wcscpy(edits[h], s);
}
static int GetWindowTextW(HWND h, wchar_t *s, int cap) {
    assert(wcslen(edits[h]) < (size_t)cap);
    wcscpy(s, edits[h]);
    return wcslen(s);
}
static int CompareStringOrdinal(const wchar_t *a, int an, const wchar_t *b, int bn, int ic) {
    assert(ic);
    if (an == -1) an = wcslen(a);
    if (bn == -1) bn = wcslen(b);
    if (an != bn) return 0;
    for (int i = 0; i < an; ++i) if (towlower(a[i]) != towlower(b[i])) return 0;
    return CSTR_EQUAL;
}
static int GetOpenFileNameW(OPENFILENAMEW *ofn) {
    if (!choice) return 0;
    wcscpy(ofn->lpstrFile, choice);
    return 1;
}
static UINT DragQueryFileW(int count, UINT k, wchar_t *out, int cap) {
    if (k == 0xffffffff) return count;
    if (out) { assert((size_t)cap > wcslen(choice)); wcscpy(out, choice); }
    return wcslen(choice);
}
static void DragFinish(int n) { assert(n); }
static DWORD GetFullPathNameW(const wchar_t *s, int cap, wchar_t *out, void *n) {
    assert(!n && wcslen(s) < (size_t)cap);
    wcscpy(out, s);
    return wcslen(s);
}
static void EnableWindow(HWND h, int yn) { disabled[h] = !yn; }
static void DragAcceptFiles(HWND w, int yn) { assert(w); drag_enabled = yn; }

static void settings(int manual, const wchar_t *feed, const wchar_t *rpm,
                     const wchar_t *diameter, const wchar_t *tool) {
    assert(checked[ui.override_feed] == manual && checked[ui.override_tool] == manual);
    assert(checked[ui.mode_split] == manual && checked[ui.mode_single] == !manual);
    assert(!wcscmp(edits[ui.feed], feed) && !wcscmp(edits[ui.rpm], rpm));
    assert(!wcscmp(edits[ui.diameter], diameter) && !wcscmp(edits[ui.tool_number], tool));
}
static HANDLE start_thread(Job *job) {
    assert(job == ui.job && !drag_enabled && disabled[ui.override_feed] && disabled[ui.override_tool]);
    if (job->scan) {
        settings(0, L"250", L"9000", L"10", L"1");
        assert(!wcscmp(job->path, edits[ui.src]));
    }
    return !thread_fails;
}
""" + section("static void fill_number", "static wchar_t *output_path_for") + section(
        "static int single_mode", "/* Fixed layout") + r"""
static int dispatch(int msg, unsigned wp) {
    switch (msg) {
""" + section("case WM_DROPFILES:", "case WM_DESTROY:") + r"""
    }
    return -1;
}
static void command(int id, const wchar_t *s) { choice = s; assert(!dispatch(WM_COMMAND, id)); }
static void drop(int n, const wchar_t *s) { choice = s; assert(!dispatch(WM_DROPFILES, n)); }
static void manual(void) {
    checked[ui.override_feed] = checked[ui.override_tool] = checked[ui.mode_split] = 1;
    checked[ui.mode_single] = 0;
    SetWindowTextW(ui.feed, L"88");
    SetWindowTextW(ui.rpm, L"1234");
    SetWindowTextW(ui.diameter, L"15");
    SetWindowTextW(ui.tool_number, L"93");
    command(ID_SAVE, L"custom.nci");
}
static void scan(const char *cls, int error_line) {
    Job *j = ui.job;
    assert(j && j->scan);
    int ok = nci_scan(cls, strlen(cls), &j->result, &j->error);
    assert(ok == !error_line && j->error.line == (size_t)error_line);
    j->failure = j->error.message;
    j->source_stamp = current_stamp;
    j->have_source_stamp = 1;
    j->status = ok ? SCANNED : FAILED;
    finish_job(j);
    assert(!ui.job && drag_enabled && !disabled[ui.override_feed] && !disabled[ui.override_tool]);
}
static void check_output(const char *cls, int manual_mode, const wchar_t *target, size_t count) {
    command(ID_CONVERT, NULL);
    Job *j = ui.job;
    assert(j && !j->scan && !wcscmp(j->target, target));
    assert(j->options.override_feed == manual_mode && j->options.override_tool == manual_mode);
    assert(j->options.mode == (manual_mode ? NCI_SPLIT_OPERATIONS : NCI_SINGLE_FILE));
    drop(1, L"busy.cls");
    command(ID_OPEN, L"busy.cls");
    assert(ui.job == j && !wcscmp(ui.path, j->path));
    NciBuffers out = {0};
    assert(nci_convert_v2(cls, strlen(cls), &j->options, &out, &j->result, &j->error));
    assert(out.count == count);
    if (manual_mode) {
        assert(j->result.feed_changed && j->result.override_tool);
        assert(strstr(out.items[0].data, "93 19 5 1 15. 0.2 0. 0. 93 93 88. 88. 88. 1234 "));
    } else {
        assert(!j->result.feed_changed && !j->result.override_tool);
        assert(strstr(out.items[0].data,
            "20004\r\n4 19 5 1 10. 0.2 0. 0. 4 4 1000. 50. 1000. 9000 1 2\r\n"));
        assert(strstr(out.items[0].data,
            "1\r\n0 0. 0. 0. 50. 0\r\n1\r\n0 1. 0. 0. 1000. 3300\r\n1\r\n0 2. 0. 0. 1000. 3300\r\n"));
    }
    nci_free_all(&out);
    j->status = SAVED;
    finish_job(j);
}
int main(void) {
    ui.window = 1; ui.src = ID_SOURCE; ui.dest = ID_OUTPUT; ui.open = ID_OPEN; ui.save = ID_SAVE;
    ui.feed = ID_FEED; ui.rpm = ID_RPM; ui.diameter = ID_DIAMETER; ui.tool_number = ID_TOOL_NUMBER;
    ui.override_feed = ID_OVERRIDE; ui.override_tool = ID_OVERRIDE_TOOL; ui.convert = ID_CONVERT;
    ui.mode_single = ID_MODE_SINGLE; ui.mode_split = ID_MODE_SPLIT;
    assert(states[0]);
    reset_source_settings();
    settings(0, L"250", L"9000", L"10", L"1");
    const char *multi = "TOOL PATH/A\nTLDATA/MILL,6\nSPINDL/RPM,4200,CLW\n"
        "FEDRAT/120\nGOTO/0,0,1\nEND-OF-PATH\nTOOL PATH/B\nLOAD/TOOL,7,ADJUST,7\n"
        "FEDRAT/300\nGOTO/1,0,0\nEND-OF-PATH\n";
    const char *sensitive = "TOOL PATH/X\nLOAD/TOOL,4,ADJUST,4\nRAPID\nGOTO/0,0,10\n"
        "FEDRAT/50\nGOTO/0,0,0\nFEDRAT/1000\nGOTO/1,0,0\nGOTO/2,0,0\n"
        "RAPID\nGOTO/2,0,10\nEND-OF-PATH\n";
    command(ID_OPEN, L"first.cls");
    scan(multi, 0);
    settings(0, L"120", L"4200", L"6", L"1");
    assert(alerts == 1);
    manual();
    command(ID_OPEN, NULL);
    dialog_error = 1;
    command(ID_OPEN, NULL);
    dialog_error = 0;
    command(ID_OPEN, L"invalid.txt");
    drop(2, L"many.cls");
    drop(1, L"bad.txt");
    command(ID_SAVE, NULL);
    command(ID_MODE_SPLIT, NULL);
    assert(!ui.job && errors == 4 && !wcscmp(ui.path, L"first.cls"));
    settings(1, L"88", L"1234", L"15", L"93");
    check_output(multi, 1, L"custom.nci", 2);
    settings(1, L"88", L"1234", L"15", L"93");

    // Second pass reselects the same path via drag and drop.
    for (int i = 0; i < 2; ++i) {
        manual();
        if (i) drop(1, L"new.CLS");
        else command(ID_OPEN, L"new.CLS");
        assert(!wcscmp(ui.path, L"new.CLS") && !wcscmp(edits[ui.dest], L"new.nci"));
        scan(sensitive, 0);
        settings(0, L"1000", L"9000", L"10", L"4");
        check_output(sensitive, 0, L"new.nci", 1);
    }
    manual();
    drop(1, L"other.cls");
    scan(multi, 0);
    settings(0, L"120", L"4200", L"6", L"1");
    assert(alerts == 2);
    // Clear a lone override too. Missing fields must not pick up the last manual
    // value or the automatic value from the previous scan.
    manual();
    checked[ui.override_tool] = 0;
    command(ID_OPEN, L"rpm.cls");
    scan("SPINDL/RPM,6400,CLW\nFEDRAT/310\nGOTO/1,0,0\nEND-OF-PATH\n", 0);
    settings(0, L"310", L"6400", L"10", L"1");
    checked[ui.override_tool] = 1;
    drop(1, L"diameter.cls");
    scan("TLDATA/MILL,8\nFEDRAT/350\nGOTO/2,0,0\nEND-OF-PATH\n", 0);
    settings(0, L"350", L"9000", L"8", L"1");
    manual();
    drop(1, L"broken.cls");
    scan("TLDATA/MILL,8\nSPINDL/RPM,5000,CLW\nCOOLNT/ON\n", 3);
    settings(0, L"250", L"9000", L"10", L"1");
    assert(!wcscmp(edits[ui.dest], L"broken.nci") && errors == 5);
    manual();
    thread_fails = 1;
    command(ID_OPEN, L"failed.cls");
    assert(!ui.job && errors == 6 && !wcscmp(edits[ui.dest], L"failed.nci"));
    settings(0, L"250", L"9000", L"10", L"1");

    // A same-path re-export invalidates the previous scan. The changed file
    // is scanned first, and a failed scan cannot fall back to old parameters.
    thread_fails = 0;
    command(ID_OPEN, L"same-path.cls");
    scan(sensitive, 0);
    manual();
    current_stamp.size++;
    stamp_fail = 1;
    command(ID_CONVERT, NULL);
    assert(!ui.job && !ui.scan_valid);
    stamp_fail = 0;
    command(ID_CONVERT, NULL);
    assert(ui.job && ui.job->scan);
    settings(0, L"250", L"9000", L"10", L"1");
    scan("TLDATA/MILL,8\nCOOLNT/ON\n", 2);
    assert(!ui.job && !ui.scan_valid);
    command(ID_CONVERT, NULL);
    assert(ui.job && ui.job->scan);
    settings(0, L"250", L"9000", L"10", L"1");
    scan(sensitive, 0);
    settings(0, L"1000", L"9000", L"10", L"4");
    check_output(sensitive, 0, L"custom.nci", 1);
}
"""
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / "selection_test"
        subprocess.run(["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-I.", "cls2nci_core.c",
                        "-x", "c", "-", "-lm", "-o", exe], input=harness.encode(), cwd=root, check=True)
        subprocess.run([exe], cwd=tmp, check=True)
    print("PASS M01/M04: browse/drop, reselect, cancel, busy, scan/start failure, resets and autofill")
    print("PASS M04: GUI job + core, F50/1000/1000 and 20004.12=50, explicit overrides and split preserved")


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
