"""Linux tests for the Win32 selection, worker, conversion and scaled geometry."""
from hashlib import sha256
from pathlib import Path
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parent
source = (root / "main_win32.c").read_text(encoding="utf-8")


def section(start, end):
    pos = source.index(start)
    return source[pos:source.index(end, pos)]


def check_digest():
    # Include embedded NULs, SHA-256 padding boundaries and a multi-read file.
    lengths = [*range(130), 1024 * 1024 + 3]
    data = bytes(range(256)) * 4097
    harness = r"""
#include "source_digest.h"
#include <stdio.h>
int main(void) {
    static char data[1048579];
    for (size_t i = 0; i < sizeof data; ++i) data[i] = (char)i;
    for (size_t n = 0; n <= 130; ++n) {
        SourceDigest d = source_digest(data, n == 130 ? sizeof data : n);
        for (unsigned i = 0; i < 8; ++i) printf("%08x", d.words[i]);
        putchar('\n');
    }
}
"""
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / "digest_test"
        subprocess.run(["gcc", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                        "-I.", "-x", "c", "-", "-o", exe], cwd=root, input=harness.encode(), check=True)
        output = subprocess.check_output([exe], cwd=tmp, text=True)
        assert output.splitlines() == [sha256(data[:n]).hexdigest() for n in lengths]
    print("PASS SHA-256: 131 binary inputs match hashlib, including padding boundaries")


def check_selection():
    assert "reset_source_settings();" in section("static int controls(", "static void panel(")
    assert "首工序有效刀号" in source
    readme = (root / "README.md").read_text(encoding="utf-8").replace("**", "")
    assert "首工序有效刀号" in readme and "首工序没有 LOAD 时缺省为 1" in readme

    # Run the real event branches, read_cls, worker and core synchronously.
    # Use a real file in a temporary directory. Capture each save in memory.
    harness = r"""
#define _POSIX_C_SOURCE 200809L
#include "cls2nci_core.h"
#include "source_digest.h"
#include <assert.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <wctype.h>
typedef int HWND, HANDLE, BOOL, HINSTANCE, HFONT, LONG, HDROP;
typedef unsigned DWORD, UINT;
typedef uintptr_t WPARAM;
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
#define WINAPI
#define INVALID_HANDLE_VALUE (-1)
#define WM_JOB_DONE 20
#define InterlockedExchange(p,v) (*(p) = (v))
#define PostMessageW(w,m,p,l) ((w) && (m) == WM_JOB_DONE && (p) == (WPARAM)ui.job && !(l))
#define min(a,b) ((a) < (b) ? (a) : (b))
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
enum { GENERIC_READ = 1, FILE_SHARE_READ = 2, OPEN_EXISTING = 3,
       FILE_ATTRIBUTE_NORMAL = 4, FILE_FLAG_SEQUENTIAL_SCAN = 8, ERROR_HANDLE_EOF = 38 };
typedef struct { long long QuadPart; } LARGE_INTEGER;
typedef struct {
    DWORD nFileSizeHigh, nFileSizeLow, dwVolumeSerialNumber, nFileIndexHigh, nFileIndexLow;
    struct { DWORD dwHighDateTime, dwLowDateTime; } ftLastWriteTime;
} BY_HANDLE_FILE_INFORMATION;
enum { NO_ERROR, FAIL_OPEN, FAIL_SIZE, FAIL_READ, FAIL_INFO, SIZE_MISMATCH,
       FAIL_REWIND, FAIL_VERIFY, FAIL_FINAL_INFO, TIME_MISMATCH };
static int fault, handles, scans, conversions, saves, verifying;
static const char *rewrite;
static int rewrites;
static size_t saved_count;
static char saved[2][4096];
static const char *file_name = "source.cls";
static int CreateFileW(const wchar_t *path, int access, int share, void *a, int mode, int flags, void *b) {
    assert(!wcscmp(path, ui.path) && access == GENERIC_READ && share == FILE_SHARE_READ);
    assert(!a && !b && mode == OPEN_EXISTING && flags == (FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN));
    if (fault == FAIL_OPEN) return INVALID_HANDLE_VALUE;
    verifying = 0;
    int fd = open(file_name, O_RDONLY);
    if (fd >= 0) ++handles;
    return fd;
}
static void CloseHandle(HANDLE h) {
    if (h != 1) { assert(h > 2 && close(h) == 0); --handles; }
}
static int GetFileSizeEx(HANDLE h, LARGE_INTEGER *size) {
    struct stat st;
    assert(fstat(h, &st) == 0);
    size->QuadPart = st.st_size;
    return fault != FAIL_SIZE;
}
enum { FILE_BEGIN = 0 };
static int SetFilePointerEx(HANDLE h, LARGE_INTEGER offset, void *out, DWORD origin) {
    assert(!offset.QuadPart && !out && origin == FILE_BEGIN);
    verifying = 1;
    return fault != FAIL_REWIND && lseek(h, 0, SEEK_SET) == 0;
}
static int ReadFile(HANDLE h, char *buf, DWORD n, DWORD *got, void *overlap) {
    assert(!overlap);
    if (fault == FAIL_READ || (verifying && fault == FAIL_VERIFY)) return 0;
    ssize_t count = read(h, buf, n);
    assert(count >= 0);
    *got = (DWORD)count;
    if (rewrite) {
        // Model a share that permits another writer. Restore the exact timestamp.
        struct stat st;
        assert(!verifying && count == 1048576 && !fstat(h, &st));
        assert(st.st_size == (off_t)strlen(rewrite));
        int fd = open(file_name, O_WRONLY);
        struct timespec times[] = {st.st_atim, st.st_mtim};
        assert(fd >= 0 && pwrite(fd, rewrite, st.st_size, 0) == st.st_size);
        assert(!futimens(fd, times) && !close(fd));
        rewrite = NULL;
        ++rewrites;
    }
    return 1;
}
#define _WIN32
#include "source_snapshot.h"
#undef _WIN32
static int GetFileInformationByHandle(HANDLE h, BY_HANDLE_FILE_INFORMATION *info) {
    struct stat st;
    assert(fstat(h, &st) == 0);
    uint64_t t = (uint64_t)st.st_mtim.tv_sec * 10000000 + st.st_mtim.tv_nsec / 100;
    if (verifying && fault == TIME_MISMATCH) ++t;
    info->ftLastWriteTime.dwHighDateTime = t >> 32;
    info->ftLastWriteTime.dwLowDateTime = (DWORD)t;
    info->nFileSizeHigh = (uint64_t)st.st_size >> 32;
    info->nFileSizeLow = (DWORD)st.st_size + (fault == SIZE_MISMATCH);
    info->dwVolumeSerialNumber = (DWORD)st.st_dev;
    info->nFileIndexHigh = (uint64_t)st.st_ino >> 32;
    info->nFileIndexLow = (DWORD)st.st_ino;
    return fault != FAIL_INFO && !(verifying && fault == FAIL_FINAL_INFO);
}
static void put(const char *path, const char *cls, int offset) {
    FILE *f = fopen(path, "wb");
    assert(f && fputs(cls, f) >= 0 && fclose(f) == 0);
    struct timespec times[] = {{1700000000, 0}, {1700000000 + offset, 123456700}};
    assert(utimensat(AT_FDCWD, path, times, 0) == 0);
}
static void save_results(Job *j, const NciBuffers *out, HANDLE source_file) {
    assert(!j->scan && source_file > 2 && handles == 1);
    ++saves;
    saved_count = out->count;
    assert(saved_count && saved_count <= ARRAYSIZE(saved));
    memset(saved, 0, sizeof saved);
    for (size_t i = 0; i < saved_count; ++i) {
        assert(out->items[i].size < sizeof saved[i]);
        memcpy(saved[i], out->items[i].data, out->items[i].size);
    }
    j->status = SAVED;
}
#define nci_scan(...) (++scans, nci_scan(__VA_ARGS__))
#define nci_convert_v2(...) (++conversions, nci_convert_v2(__VA_ARGS__))

static void show_status(enum Status s, const wchar_t *value) { assert(value); ui.status = s; }
static void problem(const wchar_t *msg) { assert(*msg); ++errors; ui.status = FAILED; }
static void io_error(const wchar_t *msg, DWORD code) { assert(code); problem(msg); }
static int SendMessageW(HWND h, int msg, WPARAM val, int unused) {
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
    assert(!wcscmp(job->path, edits[ui.src]));
    return !thread_fails;
}
""" + section("static int job_error(", "static DWORD stage_output(") + section(
        "static void fill_number", "static wchar_t *output_path_for") + section(
        "static DWORD WINAPI run_job(", "/* Fixed layout") + r"""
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
static void complete(enum Status expected, size_t error_line) {
    Job *j = ui.job;
    int c = conversions, s = saves, n = scans;
    int before = rewrites;
    assert(j && !j->done && !handles);
    assert(run_job(j) == 0 && j->done && !handles);
    if (before != rewrites) {
        assert(j->read_failed && j->failure && wcsstr(j->failure, L"读取过程中 CLS 文件发生变化"));
        assert(scans == n && conversions == c && saves == s);
    }
    assert(j->error.line == error_line);
    if (error_line) assert(wcsstr(j->error.message, L"COOLNT"));
    if (expected == SAVED) {
        assert(conversions == c+1 && saves == s+1 && scans == n);
    } else {
        assert(conversions == c && saves == s && scans == n + !j->read_failed);
    }
    finish_job(j);
    assert(ui.status == expected && ui.scan_valid == (expected != FAILED));
    assert(!ui.job && drag_enabled && !disabled[ui.override_feed] && !disabled[ui.override_tool]);
}
static void scan(const char *cls, int error_line) {
    assert(ui.job && ui.job->scan && !ui.scan_valid);
    settings(0, L"250", L"9000", L"10", L"1");
    put(file_name, cls, 0);
    complete(error_line ? FAILED : SCANNED, error_line);
}
static void check_output(int manual_mode, const wchar_t *target, size_t count) {
    command(ID_CONVERT, NULL);
    Job *j = ui.job;
    assert(j && !j->scan && !wcscmp(j->target, target));
    assert(j->options.override_feed == manual_mode && j->options.override_tool == manual_mode);
    assert(j->options.mode == (manual_mode ? NCI_SPLIT_OPERATIONS : NCI_SINGLE_FILE));
    drop(1, L"busy.cls");
    command(ID_OPEN, L"busy.cls");
    assert(ui.job == j && !wcscmp(ui.path, j->path));
    complete(SAVED, 0);
    assert(saved_count == count);
    if (manual_mode) {
        for (size_t i = 0; i < count; ++i)
            assert(strstr(saved[i], "93 19 5 1 15. 0.2 0. 0. 93 93 88. 88. 88. 1234 "));
    } else {
        assert(strstr(saved[0],
            "20004\r\n4 19 5 1 10. 0.2 0. 0. 4 4 1000. 50. 1000. 9000 1 2\r\n"));
        assert(strstr(saved[0],
            "1\r\n0 0. 0. 0. 50. 0\r\n1\r\n0 1. 0. 0. 1000. 3300\r\n1\r\n0 2. 0. 0. 1000. 3300\r\n"));
    }
}
static void click(void) { command(ID_CONVERT, NULL); }
static void verify_properties(int size_changed, int time_changed, int id_changed) {
    SourceStamp actual;
    const SourceStamp *before = &ui.scanned.stamp;
    int fd = open(file_name, O_RDONLY);
    assert(fd >= 0 && stamp_from_handle(fd, &actual) && !close(fd));
    assert(before->volume_id == actual.volume_id);
    assert((before->size != actual.size) == size_changed);
    assert((before->write_time != actual.write_time) == time_changed);
    assert((before->file_id != actual.file_id) == id_changed);
}
static void compare_reselection(void) {
    assert(!wcscmp(edits[ui.dest], L"custom.nci"));
    click();
    assert(!wcscmp(ui.job->target, L"custom.nci"));
    complete(SAVED, 0);
    assert(saved_count == 1);
    char result[sizeof saved[0]];
    memcpy(result, saved[0], sizeof result);
    drop(1, L"same.cls");
    complete(SCANNED, 0);
    click();
    complete(SAVED, 0);
    assert(saved_count == 1 && !memcmp(result, saved[0], sizeof result));
}
static void changed_source(void) {
    const char *a = "TOOL PATH/A\nLOAD/TOOL,7,ADJUST,7\nTLDATA/MILL,6\nSPINDL/RPM,1500,CLW\n"
        "FEDRAT/310\nGOTO/2,0,0\nEND-OF-PATH\n";
    const char *b = "TOOL PATH/A\nLOAD/TOOL,9,ADJUST,9\nTLDATA/MILL,3\nSPINDL/RPM,6200,CLW\n"
        "FEDRAT/940\nGOTO/4,0,0\nEND-OF-PATH\n";
    assert(strlen(a) == strlen(b));
    for (int mode = 0; mode < 4; ++mode) {
        command(ID_OPEN, L"same.cls");
        scan(a, 0);
        settings(0, L"310", L"1500", L"6", L"7");
        if (mode) manual();
        else command(ID_SAVE, L"custom.nci");
        if (mode == 1) click();  // Rewrite between queuing and opening the file.
        put(file_name, b, mode == 2);
        verify_properties(0, mode == 2, 0);
        if (mode != 1) click();
        complete(REFILLED, 0);
        settings(0, L"940", L"6200", L"3", L"9");
        compare_reselection();
    }
    // Before clicking, edit a coordinate located beyond the first MiB.
    const char *end = "TOOL PATH/Z\nFEDRAT/230\nGOTO/5,1,0\nEND-OF-PATH\n";
    static char pair[1048576 + 512];
    memset(pair, '$', 1048576);
    snprintf(pair + 1048576, 512, "\n%s%s", a, end);
    command(ID_OPEN, L"same.cls");
    scan(pair, 0);
    manual();
    strstr(pair, "GOTO/5")[5] = '6';
    put(file_name, pair, 0);
    verify_properties(0, 0, 0);
    click();
    complete(REFILLED, 0);
    settings(0, L"310", L"1500", L"6", L"7");
    compare_reselection();
    // Different length, no diameter, speed or tool: fill defaults.
    manual();
    put(file_name, end, 0);
    verify_properties(1, 0, 0);
    click();
    complete(REFILLED, 0);
    settings(0, L"230", L"9000", L"10", L"1");
    compare_reselection();

    command(ID_OPEN, L"same.cls");
    scan(a, 0);
    manual();
    char broken[256];
    strcpy(broken, a);
    memcpy(strstr(broken, "TLDATA"), "COOLNT", 6);
    put(file_name, broken, 0);
    verify_properties(0, 0, 0);
    click();
    complete(FAILED, 3);
    settings(0, L"250", L"9000", L"10", L"1");
    manual();
    click();
    assert(ui.job->scan);
    complete(FAILED, 3);
    thread_fails = 1;
    click();
    assert(!ui.job && !ui.scan_valid);
    thread_fails = 0;
    put(file_name, b, 0);
    click();
    assert(ui.job->scan);
    complete(SCANNED, 0);
    settings(0, L"940", L"6200", L"3", L"9");
    compare_reselection();
}
static void concurrent_source(void) {
    // Pre-scan AB: even an accidental match with the old scan digest must not
    // authorize conversion of a torn AB read while AA is changing to BB.
    const char *a = "TOOL PATH/T\nFEDRAT/310\nGOTO/2,1,0\nEND-OF-PATH\n";
    static char pair[SNAPSHOT_BLOCK + 128], next[sizeof pair];
    memset(pair, '$', SNAPSHOT_BLOCK);
    memcpy(pair, a, strlen(a));
    pair[SNAPSHOT_BLOCK - 1] = '\n';
    strcpy(pair + SNAPSHOT_BLOCK, a);
    strcpy(next, pair);
    strstr(next, "GOTO/2")[5] = '4';
    strstr(next + SNAPSHOT_BLOCK, "GOTO/2")[5] = '4';
    for (int mode = 0; mode < 3; ++mode) {
        command(ID_OPEN, L"same.cls");
        if (mode) {
            char *second = strstr(pair + SNAPSHOT_BLOCK, "GOTO/") + 5;
            *second = '4';
            scan(pair, 0);
            *second = '2';
            if (mode == 2) manual();
            click();
            assert(!ui.job->scan);
        }
        put(file_name, pair, 0);
        rewrite = next;
        complete(FAILED, 0);
        assert(!rewrite && rewrites == mode + 1);
        if (mode) verify_properties(0, 0, 0);
        click();
        assert(ui.job->scan);
        complete(mode ? REFILLED : SCANNED, 0);
        click();
        complete(SAVED, 0);
        assert(saved_count == 1 && !strstr(saved[0], "0 2. 1. 0. 310. 3300"));
        const char *move = "0 4. 1. 0. 310. 3300";
        const char *first = strstr(saved[0], move);
        assert(first && strstr(first + 1, move));
    }
}
static void unchanged_source(const char *multi) {
    command(ID_OPEN, L"same.cls");
    scan(multi, 0);
    manual();
    check_output(1, L"custom.nci", 2);
    char original[sizeof saved];
    memcpy(original, saved, sizeof original);
    for (int mode = -1; mode <= TIME_MISMATCH; ++mode) {
        if (mode == -1) {
            put(file_name, multi, 1);
            verify_properties(0, 1, 0);
        } else if (mode == 0) {
            put("new.cls", multi, 1);
            assert(!rename("new.cls", file_name));
            verify_properties(0, 0, 1);
        } else {
            fault = mode;
            click();
            complete(FAILED, 0);
            click();
            assert(ui.job->scan);
            complete(FAILED, 0);
            fault = NO_ERROR;
            settings(1, L"88", L"1234", L"15", L"93");
        }
        click();
        complete(PRESERVED, 0);
        settings(1, L"88", L"1234", L"15", L"93");
        check_output(1, L"custom.nci", 2);
        assert(!memcmp(original, saved, sizeof saved));
    }
    // Preserve independently toggled overrides and a hand-edited value.
    checked[ui.override_tool] = 0;
    SetWindowTextW(ui.tool_number, L"ignored");
    put(file_name, multi, 2);
    click();
    complete(PRESERVED, 0);
    assert(checked[ui.override_feed] && !checked[ui.override_tool]);
    assert(!wcscmp(edits[ui.tool_number], L"ignored"));
    click();
    complete(SAVED, 0);
    assert(saved_count == 2 && strstr(saved[1], "7 19 5 1 15. 0.2 0. 0. 7 7 88."));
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
    check_output(1, L"custom.nci", 2);
    settings(1, L"88", L"1234", L"15", L"93");

    // Second pass reselects the same path via drag and drop.
    for (int i = 0; i < 2; ++i) {
        manual();
        if (i) drop(1, L"new.CLS");
        else command(ID_OPEN, L"new.CLS");
        assert(!wcscmp(ui.path, L"new.CLS") && !wcscmp(edits[ui.dest], L"new.nci"));
        scan(sensitive, 0);
        settings(0, L"1000", L"9000", L"10", L"4");
        check_output(0, L"new.nci", 1);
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

    assert(!ui.scan_valid);
    thread_fails = 0;
    click();
    scan(sensitive, 0);
    changed_source();
    concurrent_source();
    unchanged_source(multi);
}
"""
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / "selection_test"
        subprocess.run(["gcc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-I.", "cls2nci_core.c",
                        "-x", "c", "-", "-lm", "-o", exe], input=harness.encode(), cwd=root, check=True)
        subprocess.run([exe], cwd=tmp, check=True)
    print("PASS M05: equal-length edits, restored mtime, same inode, late changes, scan retry and byte checks")
    print("PASS M06 GUI: 3 mid-read rewrites rejected before scan/convert/save, stable retry uses both new operations")
    print("PASS L06: touch, identical replacement, open/size/read/info failures retain edits, overrides, split and target")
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
    check_digest()
    check_selection()
    check_layout()
