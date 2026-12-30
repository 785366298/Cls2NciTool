#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "cls2nci_core.h"
#include "output_batch.h"

#define TITLE L"CLS 转 NCI 工具 v2.8.3"
#define APP_CLASS L"Cls2NciTool.Main"
#define WM_CONFIRM_REPLACE (WM_APP + 1)
#define WM_JOB_DONE (WM_APP + 2)
#define NAVY RGB(18,48,82)
#define TEAL RGB(0,116,112)
#define MUTED RGB(78,100,123)
#define INK RGB(24,48,73)
#define BG RGB(241,245,249)
#define EDGE RGB(205,218,229)
#define WHITE RGB(255,255,255)
#define BAD RGB(178,52,38)
#define AMBER RGB(155,87,5)

enum { WIDTH = 780, HEIGHT = 620, PATH_CAP = 32768 };
enum { ID_OPEN = 101, ID_SAVE, ID_CONVERT, ID_SOURCE, ID_OUTPUT,
       ID_FEED, ID_RPM, ID_DIAMETER, ID_TOOL_NUMBER, ID_REPORT,
       ID_MODE_SPLIT, ID_MODE_SINGLE, ID_OVERRIDE, ID_OVERRIDE_TOOL };
enum Status { WAITING, SCANNED, SAVED, WARNING, FAILED, CANCELLED, SCANNING, CONVERTING };
static const wchar_t *const states[] = {
    L"等待选择", L"已读取", L"已转换", L"已转换 · 请核对", L"操作失败", L"已取消",
    L"正在扫描", L"正在转换"
};
/* One job at a time. The worker owns the snapshot until it signals completion.
   Only the window thread accesses ui or displays dialogs. */
typedef struct {
    uint64_t size;
    uint64_t write_time;
    uint64_t volume_id;
    uint64_t file_id;
} SourceStamp;
typedef struct {
    HWND owner;
    int scan;
    wchar_t path[PATH_CAP], target[PATH_CAP];
    char feed[NCI_NUM_SIZE], rpm[NCI_NUM_SIZE], diameter[NCI_NUM_SIZE], tool_number[NCI_NUM_SIZE];
    NciOptions options;
    const wchar_t *confirm_path;
    enum Status status;
    NciReport result;
    NciError error;
    const wchar_t *failure;
    DWORD win_error;
    int cleanup_warning;
    SourceStamp source_stamp;
    int have_source_stamp;
    int invalidate_scan;
    volatile LONG done;
} Job;
static void start_job(int scan);
static struct {
    HINSTANCE instance;
    HWND window, src, dest, feed, rpm, diameter, tool_number, report, open, save, convert;
    HWND mode_split, mode_single, override_feed, override_tool;
    HFONT normal, bold, large, small, action;
    int dpi;
    enum Status status;
    wchar_t path[PATH_CAP], target[PATH_CAP], selected[PATH_CAP];
    wchar_t notice[PATH_CAP + 128];
    SourceStamp scan_stamp;
    int scan_valid;
    Job *job;
} ui;

static int px(int v) { return MulDiv(v, ui.dpi, 96); }
static RECT box(int x, int y, int width, int height) {
    RECT r = {px(x), px(y), px(x+width), px(y+height)};
    return r;
}

static void show_status(enum Status status, const wchar_t *message) {
    ui.status = status;
    SetWindowTextW(ui.report, message);
    SendMessageW(ui.report, EM_SETSEL, 0, 0);
    InvalidateRect(ui.window, NULL, FALSE);
}
static void problem(const wchar_t *message) {
    show_status(FAILED, message);
    MessageBoxW(ui.window, message, TITLE, MB_ICONERROR | MB_OK);
}
static void io_error(const wchar_t *what, DWORD code) {
    wchar_t reason[512] = {0};
    FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                   NULL, code, 0, reason, ARRAYSIZE(reason), NULL);
    /* Fixed internal format, bounded arguments (< 600 characters). */
    wsprintfW(ui.notice, L"%s（Windows %lu）\r\n%s", what, code, reason);
    problem(ui.notice);
}

static int job_error(Job *job, const wchar_t *message, DWORD code) {
    job->failure = message;
    job->win_error = code;
    job->status = FAILED;
    return 0;
}

/* Deny other writers and deletion while reading or converting. Keep this
   handle open until commit, so an alias cannot replace the source file. */
static int stamp_from_handle(HANDLE file, SourceStamp *stamp, DWORD *code) {
    BY_HANDLE_FILE_INFORMATION info;
    if (!GetFileInformationByHandle(file, &info)) {
        if (code) *code = GetLastError();
        return 0;
    }
    stamp->size = ((uint64_t)info.nFileSizeHigh << 32) | info.nFileSizeLow;
    stamp->write_time = ((uint64_t)info.ftLastWriteTime.dwHighDateTime << 32) |
                        info.ftLastWriteTime.dwLowDateTime;
    stamp->volume_id = info.dwVolumeSerialNumber;
    stamp->file_id = ((uint64_t)info.nFileIndexHigh << 32) | info.nFileIndexLow;
    return 1;
}

static int stamp_from_path(const wchar_t *path, SourceStamp *stamp, DWORD *code) {
    HANDLE file = CreateFileW(path, FILE_READ_ATTRIBUTES,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        if (code) *code = GetLastError();
        return 0;
    }
    int ok = stamp_from_handle(file, stamp, code);
    CloseHandle(file);
    return ok;
}

static int same_stamp(const SourceStamp *a, const SourceStamp *b) {
    return a->size == b->size && a->write_time == b->write_time &&
           a->volume_id == b->volume_id && a->file_id == b->file_id;
}

static HANDLE read_cls(Job *job, char **data, size_t *len, SourceStamp *stamp) {
    HANDLE file = CreateFileW(job->path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        job_error(job, L"无法打开 CLS 文件。", GetLastError());
        return INVALID_HANDLE_VALUE;
    }
    LARGE_INTEGER size;
    if (!GetFileSizeEx(file, &size) || size.QuadPart < 0) {
        DWORD code = GetLastError();
        CloseHandle(file);
        job_error(job, L"无法读取 CLS 文件大小。", code);
        return INVALID_HANDLE_VALUE;
    }
    *len = (size_t)size.QuadPart;
    *data = malloc(*len+1);
    if (!*data) {
        CloseHandle(file);
        job_error(job, L"内存不足，无法读取 CLS 文件。", 0);
        return INVALID_HANDLE_VALUE;
    }
    size_t pos = 0;
    while (pos < *len) {
        DWORD got = 0;
        DWORD chunk = (DWORD)min(*len - pos, (size_t)1048576);
        if (!ReadFile(file, *data + pos, chunk, &got, NULL) || !got) {
            DWORD code = GetLastError();
            free(*data);
            CloseHandle(file);
            job_error(job, L"读取 CLS 文件失败。", code ? code : ERROR_HANDLE_EOF);
            return INVALID_HANDLE_VALUE;
        }
        pos += got;
    }
    (*data)[pos] = 0;
    DWORD stamp_error = 0;
    if (!stamp_from_handle(file, stamp, &stamp_error)) {
        free(*data);
        CloseHandle(file);
        job_error(job, L"无法确认 CLS 文件版本，已停止操作。", stamp_error);
        return INVALID_HANDLE_VALUE;
    }
    return file;
}

static DWORD stage_output(OutputFile *dest, const NciBuffer *out, int batch) {
    size_t n = (size_t)lstrlenW(dest->path);
    if (n + 32 >= PATH_CAP) return ERROR_FILENAME_EXCED_RANGE;
    dest->temp = malloc((n + 32) * sizeof(wchar_t));
    if (!dest->temp) return ERROR_NOT_ENOUGH_MEMORY;
    memcpy(dest->temp, dest->path, n * sizeof(wchar_t));
    HANDLE file = INVALID_HANDLE_VALUE;
    for (unsigned i = 0; i < 128; ++i) {
        wsprintfW(dest->temp + n, L".%08lX.%08lX.tmp", GetCurrentProcessId(), GetTickCount()+i);
        file = CreateFileW(dest->temp, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (file != INVALID_HANDLE_VALUE || GetLastError() != ERROR_FILE_EXISTS) break;
    }
    if (file == INVALID_HANDLE_VALUE) return GetLastError();
    dest->staged = 1;
    DWORD error = 0;
    size_t pos = 0;
    while (pos < out->size) {
        DWORD chunk = (DWORD)min(out->size - pos, (size_t)1048576), wrote = 0;
        if (!WriteFile(file, out->data + pos, chunk, &wrote, NULL)) {
            error = GetLastError(); break;
        }
        if (!wrote) { error = ERROR_WRITE_FAULT; break; }
        pos += wrote;
    }
    if (!error && !FlushFileBuffers(file)) error = GetLastError();
    if (!CloseHandle(file) && !error) error = GetLastError();
    if (!error && batch && dest->replace && !prepare_backup(dest, (size_t)lstrlenW(dest->temp)))
        error = ERROR_NOT_ENOUGH_MEMORY;
    return error;
}

static void fill_number(HWND edit, const char *s) {
    wchar_t wide[NCI_NUM_SIZE];
    size_t i = 0;
    for (; s[i] && i+1 < ARRAYSIZE(wide); ++i) wide[i] = (unsigned char)s[i];
    wide[i] = 0;
    SetWindowTextW(edit, wide);
}
static void get_number(HWND edit, char *s) {
    wchar_t text[NCI_NUM_SIZE];
    int n = GetWindowTextW(edit, text, NCI_NUM_SIZE);
    for (int i = 0; i < n; ++i)
        s[i] = text[i] < 128 ? (char)text[i] : '?';
    s[n] = 0;
}

static int extension(const wchar_t *path, const wchar_t *ext) {
    int n = lstrlenW(path);
    return n >= 4 && CompareStringOrdinal(path+n-4, 4, ext, 4, TRUE) == CSTR_EQUAL;
}

/* Use the same defaults at startup and before scanning every accepted source. */
static void reset_source_settings(void) {
    SendMessageW(ui.override_feed, BM_SETCHECK, BST_UNCHECKED, 0);
    SendMessageW(ui.override_tool, BM_SETCHECK, BST_UNCHECKED, 0);
    SendMessageW(ui.mode_split, BM_SETCHECK, BST_UNCHECKED, 0);
    SendMessageW(ui.mode_single, BM_SETCHECK, BST_CHECKED, 0);
    SetWindowTextW(ui.feed, L"250");
    SetWindowTextW(ui.rpm, L"9000");
    SetWindowTextW(ui.diameter, L"10");
    SetWindowTextW(ui.tool_number, L"1");
}
static void choose_source(void) {
    if (!extension(ui.selected, L".cls")) {
        problem(L"请选择或拖入一个 .cls 文件。"); return;
    }
    reset_source_settings();
    ui.scan_valid = 0;
    ui.target[0] = 0; /* convert() resolves the new output edit before starting a job. */
    size_t n = (size_t)lstrlenW(ui.selected);
    memcpy(ui.path, ui.selected, (n+1)*sizeof(wchar_t));
    SetWindowTextW(ui.src, ui.path);
    memcpy(ui.selected+n-4, L".nci", 5*sizeof(wchar_t));
    SetWindowTextW(ui.dest, ui.selected);
    start_job(1);
}
static void browse(int output) {
    OPENFILENAMEW ofn = {0};
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = ui.window;
    ofn.lpstrFilter = output ? L"NCI 文件 (*.nci)\0*.nci\0\0" :
                              L"NX 刀路文件 (*.cls)\0*.cls\0\0";
    ofn.lpstrTitle = output ? L"选择 NCI 输出位置" : L"选择 CLS 刀路文件";
    ofn.lpstrDefExt = output ? L"nci" : L"cls";
    ofn.lpstrFile = ui.selected;
    ofn.nMaxFile = PATH_CAP;
    ofn.Flags = OFN_EXPLORER | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
    ui.selected[0] = 0;
    if (output) GetWindowTextW(ui.dest, ui.selected, PATH_CAP);
    else ofn.Flags |= OFN_FILEMUSTEXIST;
    if (output ? GetSaveFileNameW(&ofn) : GetOpenFileNameW(&ofn)) {
        if (output) SetWindowTextW(ui.dest, ui.selected);
        else choose_source();
    } else if (CommDlgExtendedError()) problem(L"文件选择窗口打开失败，请检查路径或文件名。");
}

static wchar_t *output_path_for(const wchar_t *target, size_t index, size_t count) {
    size_t n = (size_t)lstrlenW(target);
    wchar_t *path = malloc((n + 32) * sizeof(wchar_t));
    if (!path) return NULL;
    memcpy(path, target, (n + 1) * sizeof(wchar_t));
    if (count > 1) wsprintfW(path + n - 4, L"_%lu.nci", (unsigned long)(index + 1));
    return path;
}
static int check_target(Job *job, OutputFile *dest, HANDLE source) {
    DWORD attr = GetFileAttributesW(dest->path);
    if (attr == INVALID_FILE_ATTRIBUTES) {
        DWORD code = GetLastError();
        if (code == ERROR_FILE_NOT_FOUND) return 1;
        return job_error(job, code == ERROR_PATH_NOT_FOUND ? L"输出目录不存在。" : L"无法检查输出文件。", code);
    }
    if (attr & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_READONLY)) {
        return job_error(job, L"输出位置是目录或只读文件，请重新选择。", 0);
    }
    HANDLE target = CreateFileW(dest->path, FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (target == INVALID_HANDLE_VALUE) {
        return job_error(job, L"无法检查已有输出文件。", GetLastError());
    }
    BY_HANDLE_FILE_INFORMATION a, b;
    int known = GetFileInformationByHandle(source, &a) && GetFileInformationByHandle(target, &b);
    CloseHandle(target);
    if (!known || (a.dwVolumeSerialNumber == b.dwVolumeSerialNumber &&
                   a.nFileIndexHigh == b.nFileIndexHigh && a.nFileIndexLow == b.nFileIndexLow)) {
        return job_error(job, L"无法确认输入与输出是不同文件，请重新选择。", 0);
    }
    dest->replace = 1;
    return 1;
}
/* Allocate space before writing. Show the prepared paths only after commit. */
static int add_output_paths(NciReport *report, const OutputFile *files, size_t count) {
    const wchar_t prefix[] = L"\r\n输出文件 ";
    size_t used = (size_t)lstrlenW(report->text), len = used;
    for (size_t i = 0; i < count; ++i) {
        size_t extra = ARRAYSIZE(prefix) - 1 + (size_t)lstrlenW(files[i].path);
        if (extra >= INT_MAX - len) return 0;
        len += extra;
    }
    wchar_t *text = realloc(report->text, (len + 1) * sizeof(wchar_t));
    if (!text) return 0;
    report->text = text;
    for (size_t i = 0; i < count; ++i) {
        memcpy(text + used, prefix, sizeof prefix);
        used += ARRAYSIZE(prefix) - 1;
        size_t n = (size_t)lstrlenW(files[i].path);
        memcpy(text + used, files[i].path, (n + 1) * sizeof(wchar_t));
        used += n;
    }
    return 1;
}
static void save_results(Job *job, const NciBuffers *outputs, HANDLE source) {
    size_t count = outputs->count;
    if (!count || count > SIZE_MAX / sizeof(OutputFile) || count > MAXDWORD) {
        job_error(job, L"工序数量过多，无法一次写出。", 0); return;
    }
    OutputFile *files = malloc(count * sizeof(*files));
    if (!files) { job_error(job, L"内存不足，无法准备输出路径。", 0); return; }
    memset(files, 0, count * sizeof(*files));
    for (size_t i = 0; i < count; ++i) {
        files[i].path = output_path_for(job->target, i, count);
        if (!files[i].path || lstrlenW(files[i].path) + 32 >= PATH_CAP) {
            job_error(job, L"内存不足或输出路径过长。", 0);
            goto abandon;
        }
        if (!check_target(job, &files[i], source)) goto abandon;
    }
    for (size_t i = 0; i < count; ++i) {
        if (!files[i].replace) continue;
        /* Synchronous: the worker keeps the path alive while the UI asks.
           No staging starts until every existing destination was approved. */
        job->confirm_path = files[i].path;
        LRESULT answer = SendMessageW(job->owner, WM_CONFIRM_REPLACE, (WPARAM)job, 0);
        job->confirm_path = NULL;
        if (answer != IDYES) {
            job->status = CANCELLED;
            goto abandon;
        }
    }
    if (!add_output_paths(&job->result, files, count)) {
        job_error(job, L"内存不足或输出文件清单过长。", 0);
        goto abandon;
    }
    DWORD error = 0;
    for (size_t i = 0; !error && i < count; ++i)
        error = stage_output(&files[i], &outputs->items[i], count > 1);
    int saved = !error && commit_outputs(files, count);
    if (!saved && !error) error = GetLastError();
    int clean = finish_outputs(files, count, saved);
    free_output_files(files, count);
    if (!saved) {
        if (!clean) job_error(job, L"保存和恢复文件时出错，请检查输出目录中的临时文件和 .bak 备份。", 0);
        else if (error == ERROR_PATH_NOT_FOUND) job_error(job, L"输出目录不存在。", error);
        else job_error(job, L"写入 NCI 失败，请检查权限、磁盘空间或文件占用。", error);
        return;
    }
    job->cleanup_warning = !clean;
    const NciReport *r = &job->result;
    job->status = !clean || r->diameter_changed || r->feed_changed || r->rpm_changed ||
                  r->load_adjust_mismatch || r->multiple_diameters || r->multiple_rpms ||
                  (r->override_tool && strcmp(r->tool_override_from, r->tool_override_to)) ||
                  r->tool_override_multiple ||
                  r->missing_diameter || r->missing_rpm || r->anonymous_operation ||
                  r->low_rapid || r->missing_retract || r->corner_clamped ? WARNING : SAVED;
    return;
abandon:
    finish_outputs(files, count, 0);
    free_output_files(files, count);
}

static DWORD WINAPI run_job(void *context) {
    Job *job = context;
    char *data;
    size_t len;
    SourceStamp actual_stamp = {0};
    HANDLE file = read_cls(job, &data, &len, &actual_stamp);
    if (file == INVALID_HANDLE_VALUE && !job->scan) job->invalidate_scan = 1;
    if (file != INVALID_HANDLE_VALUE) {
        if (!job->scan && (!job->have_source_stamp || !same_stamp(&actual_stamp, &job->source_stamp))) {
            free(data);
            CloseHandle(file);
            job->invalidate_scan = 1;
            job_error(job, L"CLS 文件在转换前后发生变化，已停止转换，请重新扫描。", 0);
            goto done;
        }
        NciBuffers outputs = {0};
        int ok = job->scan ? nci_scan(data, len, &job->result, &job->error) :
                 nci_convert_v2(data, len, &job->options, &outputs, &job->result, &job->error);
        free(data);
        if (!ok) job_error(job, job->error.message, 0);
        else if (job->scan) {
            job->source_stamp = actual_stamp;
            job->have_source_stamp = 1;
            job->status = SCANNED;
        }
        else save_results(job, &outputs, file);
        CloseHandle(file);
        nci_free_all(&outputs);
    }
done:
    ;
    /* Transfer ownership only after closing files and finishing rollback.
       A full message queue must not leave the window permanently busy. */
    HWND owner = job->owner;
    WPARAM id = (WPARAM)job;
    InterlockedExchange(&job->done, 1);
    if (!PostMessageW(owner, WM_JOB_DONE, id, 0))
        SendMessageW(owner, WM_JOB_DONE, id, 0);
    return 0;
}

static int single_mode(void) {
    return SendMessageW(ui.mode_single, BM_GETCHECK, 0, 0) == BST_CHECKED;
}
static void enable_inputs(BOOL enabled) {
    HWND controls[] = {ui.open, ui.save, ui.src, ui.dest, ui.feed, ui.rpm, ui.diameter,
                       ui.tool_number, ui.convert, ui.mode_single, ui.mode_split,
                       ui.override_feed, ui.override_tool};
    for (size_t i = 0; i < ARRAYSIZE(controls); ++i) EnableWindow(controls[i], enabled);
    DragAcceptFiles(ui.window, enabled);
}
static void start_job(int scan) {
    if (ui.job) return;
    Job *job = malloc(sizeof *job);
    if (!job) { problem(L"内存不足，无法启动任务。"); return; }
    memset(job, 0, sizeof *job);
    job->owner = ui.window;
    job->scan = scan;
    memcpy(job->path, ui.path, sizeof job->path);
    if (!scan) {
        memcpy(job->target, ui.target, sizeof job->target);
        job->source_stamp = ui.scan_stamp;
        job->have_source_stamp = ui.scan_valid;
        get_number(ui.feed, job->feed);
        get_number(ui.rpm, job->rpm);
        get_number(ui.diameter, job->diameter);
        get_number(ui.tool_number, job->tool_number);
        job->options = (NciOptions){{job->feed, job->rpm, job->diameter},
            SendMessageW(ui.override_feed, BM_GETCHECK, 0, 0) == BST_CHECKED,
            single_mode() ? NCI_SINGLE_FILE : NCI_SPLIT_OPERATIONS,
            SendMessageW(ui.override_tool, BM_GETCHECK, 0, 0) == BST_CHECKED,
            job->tool_number};
    }
    ui.job = job;
    enable_inputs(FALSE);
    show_status(scan ? SCANNING : CONVERTING,
                scan ? L"正在扫描 CLS 文件，请稍候…" : L"正在转换并保存 NCI 文件，请稍候…");
    HANDLE thread = CreateThread(NULL, 0, run_job, job, 0, NULL);
    if (thread) {
        CloseHandle(thread); /* The window never waits on a worker that may need a dialog. */
    } else {
        DWORD code = GetLastError();
        ui.job = NULL;
        free(job);
        enable_inputs(TRUE);
        io_error(L"无法启动后台线程。", code);
    }
}
static void finish_job(Job *job) {
    ui.job = NULL;
    enable_inputs(TRUE);
    if (job->invalidate_scan || (job->scan && job->status != SCANNED)) ui.scan_valid = 0;
    if (job->status == FAILED) {
        if (job->win_error) io_error(job->failure, job->win_error);
        else problem(job->failure);
    } else if (job->status == CANCELLED) {
        show_status(CANCELLED, L"已取消整批转换，原文件保持不变。");
    } else {
        NciReport *r = &job->result;
        if (job->scan) {
            ui.scan_stamp = job->source_stamp;
            ui.scan_valid = 1;
            if (*r->cls_feed) fill_number(ui.feed, r->cls_feed);
            if (*r->cls_diameter) fill_number(ui.diameter, r->cls_diameter);
            if (*r->cls_rpm) fill_number(ui.rpm, r->cls_rpm);
            if (*r->cls_tool) fill_number(ui.tool_number, r->cls_tool);
            if (r->multiple_tools)
                MessageBoxW(ui.window, L"该 CLS 含多个刀号，已填入首工序有效刀号（无 LOAD 时为 1）。勾选“覆盖刀具号”后才会统一修改。",
                            TITLE, MB_ICONWARNING | MB_OK);
        }
        show_status(job->status, r->text);
        if (job->cleanup_warning)
            MessageBoxW(ui.window, L"已保存 NCI，部分 .bak 备份未能清理。", TITLE, MB_ICONWARNING);
    }
    nci_free_report(&job->result);
    free(job);
}
static void convert(void) {
    if (!*ui.path) { problem(L"请先选择或拖入一个 CLS 文件。"); return; }
    GetWindowTextW(ui.dest, ui.selected, PATH_CAP);
    if (!extension(ui.selected, L".nci")) { problem(L"请指定扩展名为 .nci 的输出文件。" ); return; }
    DWORD n = GetFullPathNameW(ui.selected, PATH_CAP, ui.target, NULL);
    if (!n || n >= PATH_CAP || !extension(ui.target, L".nci") ||
        CompareStringOrdinal(ui.path, -1, ui.target, -1, TRUE) == CSTR_EQUAL) {
        problem(L"输出路径无效或与输入文件相同。" ); return;
    }
    SourceStamp current;
    DWORD stamp_error = 0;
    if (!ui.scan_valid) {
        reset_source_settings();
        start_job(1);
        return;
    }
    if (!stamp_from_path(ui.path, &current, &stamp_error)) {
        io_error(L"无法检查 CLS 文件，已停止转换。", stamp_error);
        ui.scan_valid = 0;
        return;
    }
    if (!same_stamp(&current, &ui.scan_stamp)) {
        reset_source_settings();
        ui.scan_valid = 0;
        start_job(1);
        return;
    }
    start_job(0);
}

/* Fixed layout in logical pixels. Controls are native edits and buttons. */
static HFONT font(int size, int weight) {
    LOGFONTW lf = {0};
    lf.lfHeight = -px(size);
    lf.lfWeight = weight;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    lstrcpyW(lf.lfFaceName, L"Microsoft YaHei");
    HFONT result = CreateFontIndirectW(&lf);
    HDC dc = GetDC(ui.window);
    HFONT prev = SelectObject(dc, result);
    wchar_t face[LF_FACESIZE] = {0};
    GetTextFaceW(dc, LF_FACESIZE, face);
    SelectObject(dc, prev);
    ReleaseDC(ui.window, dc);
    if (lstrcmpiW(face, lf.lfFaceName)) {
        NONCLIENTMETRICSW m = {0};
        m.cbSize = sizeof m;
        if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof m, &m, 0)) {
            DeleteObject(result);
            lf = m.lfMessageFont;
            lf.lfHeight = -px(size);
            lf.lfWeight = weight;
            result = CreateFontIndirectW(&lf);
        }
    }
    return result;
}

static HWND child(const wchar_t *cls, int id, const wchar_t *text, DWORD style,
                  int x, int y, int width, int height, HFONT f) {
    RECT r = box(x, y, width, height);
    HWND control = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | style,
        r.left, r.top, r.right-r.left, r.bottom-r.top, ui.window, (HMENU)(INT_PTR)id,
        ui.instance, NULL);
    if (control) SendMessageW(control, WM_SETFONT, (WPARAM)f, TRUE);
    return control;
}
static HWND edit(int id, const wchar_t *value, int x, int y, int w) {
    DWORD style = ES_AUTOHSCROLL | (id == ID_SOURCE ? ES_READONLY : 0);
    HWND h = child(L"EDIT", id, value, style, x+10, y+8, w-20, 22, ui.normal);
    if (h) {
        SendMessageW(h, EM_LIMITTEXT, id <= ID_OUTPUT ? PATH_CAP-1 : NCI_NUM_SIZE-1, 0);
        SendMessageW(h, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
    }
    return h;
}
static int controls(void) {
    ui.normal = font(15, FW_NORMAL);
    ui.small = font(14, FW_NORMAL);
    ui.bold = font(16, FW_BOLD);
    ui.large = font(22, FW_BOLD);
    ui.action = font(20, FW_BOLD);
    ui.src = edit(ID_SOURCE, L"", 118, 122, 518);
    ui.open = child(L"BUTTON", ID_OPEN, L"浏览…", BS_OWNERDRAW, 648, 122, 92, 36, ui.normal);
    ui.dest = edit(ID_OUTPUT, L"", 118, 170, 518);
    ui.save = child(L"BUTTON", ID_SAVE, L"浏览…", BS_OWNERDRAW, 648, 170, 92, 36, ui.normal);
    ui.feed = edit(ID_FEED, L"", 40, 285, 158);
    ui.rpm = edit(ID_RPM, L"", 218, 285, 158);
    ui.diameter = edit(ID_DIAMETER, L"", 396, 285, 158);
    ui.tool_number = edit(ID_TOOL_NUMBER, L"", 574, 285, 166);
    ui.mode_split = child(L"BUTTON", ID_MODE_SPLIT, L"分工序文件", BS_AUTORADIOBUTTON | WS_GROUP, 40, 328, 130, 25, ui.normal);
    ui.mode_single = child(L"BUTTON", ID_MODE_SINGLE, L"单文件多工序（待 MC9.1 实测）", BS_AUTORADIOBUTTON, 180, 328, 268, 25, ui.normal);
    ui.override_feed = child(L"BUTTON", ID_OVERRIDE, L"覆盖全部切削进给", BS_AUTOCHECKBOX | WS_GROUP, 448, 328, 120, 25, ui.normal);
    ui.override_tool = child(L"BUTTON", ID_OVERRIDE_TOOL, L"覆盖刀具号", BS_AUTOCHECKBOX, 574, 328, 166, 25, ui.normal);
    ui.convert = child(L"BUTTON", ID_CONVERT, L"转换", BS_OWNERDRAW, 576, 361, 164, 44, ui.action);
    ui.report = child(L"EDIT", ID_REPORT, L"", ES_MULTILINE | ES_AUTOVSCROLL |
                      ES_READONLY | WS_VSCROLL, 40, 465, 700, 110, ui.normal);
    if (!ui.normal || !ui.bold || !ui.large || !ui.action || !ui.small || !ui.src ||
        !ui.dest || !ui.open || !ui.save || !ui.feed || !ui.rpm || !ui.diameter || !ui.tool_number ||
        !ui.convert || !ui.report || !ui.mode_split || !ui.mode_single || !ui.override_feed || !ui.override_tool) return 0;
    reset_source_settings();
    show_status(WAITING, L"选择 CLS 文件，或将文件拖入窗口。换源会关闭两项覆盖并恢复单文件模式。\r\n"
                         L"读取后会自动填写刀径、刀具号、转速和切削段最常用的进给，请核对参数再转换。");
    return 1;
}

static void panel(HDC dc, RECT r, COLORREF fill, COLORREF edge, int radius) {
    HBRUSH b = CreateSolidBrush(fill);
    HPEN p = CreatePen(PS_SOLID, max(1, px(1)), edge);
    HGDIOBJ old_b = SelectObject(dc, b), old_p = SelectObject(dc, p);
    RoundRect(dc, r.left, r.top, r.right, r.bottom, px(radius), px(radius));
    SelectObject(dc, old_b); SelectObject(dc, old_p);
    DeleteObject(b); DeleteObject(p);
}
static void label(HDC dc, RECT r, HFONT f, COLORREF color, const wchar_t *s, UINT align) {
    HGDIOBJ prev = SelectObject(dc, f);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    DrawTextW(dc, s, -1, &r, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | align);
    SelectObject(dc, prev);
}
static void section(HDC dc, int y, int height, const wchar_t *title) {
    panel(dc, box(20, y, 740, height), WHITE, RGB(222,231,238), 16);
    panel(dc, box(40, y+16, 4, 16), TEAL, TEAL, 4);
    label(dc, box(54, y+9, 200, 30), ui.bold, INK, title, DT_LEFT);
}
static void field(HDC dc, HWND h, int x, int y, int w) {
    panel(dc, box(x, y, w, 36), WHITE, GetFocus() == h ? TEAL : EDGE, 10);
}
static void paint(HWND window) {
    PAINTSTRUCT ps;
    HDC dest = BeginPaint(window, &ps);
    RECT client;
    GetClientRect(window, &client);
    HDC dc = CreateCompatibleDC(dest);
    HBITMAP image = CreateCompatibleBitmap(dest, client.right, client.bottom);
    HGDIOBJ prev = SelectObject(dc, image);
    HBRUSH brush = CreateSolidBrush(BG);
    FillRect(dc, &client, brush);
    DeleteObject(brush);
    RECT banner = box(0, 0, WIDTH, 64);
    brush = CreateSolidBrush(NAVY);
    FillRect(dc, &banner, brush);
    DeleteObject(brush);
    HICON mark = LoadIconW(ui.instance, MAKEINTRESOURCEW(1));
    DrawIconEx(dc, px(22), px(12), mark, px(40), px(40), 0, NULL, DI_NORMAL);
    label(dc, box(74, 0, 270, 64), ui.large, WHITE, TITLE, DT_LEFT);
    label(dc, box(335, 0, 416, 64), ui.normal, RGB(184,221,235),
          L"Siemens NX    →    Mastercam 9.1    /    三轴", DT_RIGHT);

    section(dc, 78, 140, L"文件选择");
    label(dc, box(212, 87, 528, 30), ui.small, MUTED,
          single_mode() ? L"支持拖入 .cls 文件    |    全部工序写入指定的 NCI 文件" :
          L"支持拖入 .cls 文件    |    NCI 输出为基准名，仅多工序追加 _1、_2…", DT_RIGHT);
    label(dc, box(40, 122, 76, 36), ui.normal, INK, L"CLS 输入", DT_LEFT);
    label(dc, box(40, 170, 76, 36), ui.normal, INK, L"NCI 输出", DT_LEFT);
    field(dc, ui.src, 118, 122, 518);
    field(dc, ui.dest, 118, 170, 518);

    section(dc, 230, 185, L"加工参数");
    label(dc, box(40, 261, 158, 24), ui.small, MUTED, L"进给  mm/min", DT_LEFT);
    label(dc, box(218, 261, 158, 24), ui.small, MUTED, L"转速  rpm", DT_LEFT);
    label(dc, box(396, 261, 158, 24), ui.small, MUTED, L"刀具直径  mm", DT_LEFT);
    label(dc, box(574, 261, 166, 24), ui.small, MUTED, L"刀具号", DT_LEFT);
    field(dc, ui.feed, 40, 285, 158);
    field(dc, ui.rpm, 218, 285, 158);
    field(dc, ui.diameter, 396, 285, 158);
    field(dc, ui.tool_number, 574, 285, 166);

    section(dc, 425, 150, L"转换报告");
    COLORREF status = ui.status == FAILED ? BAD : ui.status == WARNING ? AMBER :
                      ui.status == WAITING || ui.status == CANCELLED ? MUTED : TEAL;
    label(dc, box(365, 434, 375, 30), ui.normal, status, states[ui.status], DT_RIGHT);
    label(dc, box(20, 590, 740, 28), ui.small, MUTED,
          L"导入 Mastercam 9.1 后，请先用 Backplot / Verify 检查刀路与安全高度，再后处理。", DT_CENTER);
    BitBlt(dest, 0, 0, client.right, client.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, prev);
    DeleteObject(image);
    DeleteDC(dc);
    EndPaint(window, &ps);
}
static void draw_button(const DRAWITEMSTRUCT *d) {
    int big = d->CtlID == ID_CONVERT;
    int down = d->itemState & ODS_SELECTED;
    COLORREF fill = big ? (down ? RGB(0,88,85) : TEAL) :
                          (down ? RGB(210,232,241) : RGB(235,244,249));
    if (d->itemState & ODS_DISABLED) fill = big ? MUTED : BG;
    FillRect(d->hDC, &d->rcItem, GetStockObject(WHITE_BRUSH));
    panel(d->hDC, d->rcItem, fill, big ? fill : EDGE, 12);
    label(d->hDC, d->rcItem, big ? ui.action : ui.normal, big ? WHITE : NAVY,
          big ? (ui.job ? L"处理中…" : L"转换") : L"浏览…", DT_CENTER);
    if (d->itemState & ODS_FOCUS) {
        RECT inner = d->rcItem;
        InflateRect(&inner, -px(4), -px(4));
        DrawFocusRect(d->hDC, &inner);
    }
}
static LRESULT CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE:
        ui.window = hwnd;
        if (!controls()) return -1;
        DragAcceptFiles(hwnd, TRUE);
        return 0;
    case WM_PAINT: paint(hwnd); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORSTATIC:
        SetTextColor((HDC)wp, (HWND)lp == ui.report && ui.status == FAILED ? BAD : INK);
        SetBkColor((HDC)wp, WHITE);
        return (LRESULT)GetStockObject(WHITE_BRUSH);
    case WM_DRAWITEM:
        if (wp) { draw_button((const DRAWITEMSTRUCT *)lp); return TRUE; }
        break;
    case WM_CONFIRM_REPLACE: {
        if (!ui.job || (WPARAM)ui.job != wp || !ui.job->confirm_path) return IDNO;
        const wchar_t prefix[] = L"以下输出文件已存在，确定覆盖吗？\r\n\r\n";
        const wchar_t *path = ui.job->confirm_path;
        memcpy(ui.notice, prefix, sizeof prefix);
        memcpy(ui.notice + ARRAYSIZE(prefix) - 1, path, (lstrlenW(path) + 1) * sizeof(wchar_t));
        return MessageBoxW(hwnd, ui.notice, TITLE, MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
    }
    case WM_JOB_DONE:
        if (ui.job && (WPARAM)ui.job == wp && InterlockedCompareExchange(&ui.job->done, 0, 1))
            finish_job(ui.job);
        return 0;
    case WM_CLOSE:
        if (ui.job) {
            show_status(ui.status, L"任务仍在进行，请等扫描或保存结束后再关闭窗口。");
            return 0;
        }
        break;
    case WM_DROPFILES: {
        HDROP drop = (HDROP)wp;
        if (ui.job) { DragFinish(drop); return 0; }
        UINT count = DragQueryFileW(drop, 0xffffffff, NULL, 0);
        UINT len = DragQueryFileW(drop, 0, NULL, 0);
        int ok = count == 1 && len < PATH_CAP &&
                 DragQueryFileW(drop, 0, ui.selected, PATH_CAP) != 0;
        DragFinish(drop);
        if (ok) choose_source();
        else problem(L"一次请拖入一个 .cls 文件，并检查路径长度。");
        return 0;
    }
    case WM_COMMAND:
        if (HIWORD(wp) == EN_SETFOCUS || HIWORD(wp) == EN_KILLFOCUS)
            InvalidateRect(hwnd, NULL, FALSE);
        if (!ui.job && HIWORD(wp) == BN_CLICKED) {
            switch (LOWORD(wp)) {
            case ID_MODE_SPLIT:
            case ID_MODE_SINGLE: InvalidateRect(hwnd, NULL, FALSE); break;
            case ID_OPEN: browse(0); break;
            case ID_SAVE: browse(1); break;
            case ID_CONVERT: convert(); break;
            }
        }
        return 0;
    case WM_DESTROY:
        DragAcceptFiles(hwnd, FALSE);
        DeleteObject(ui.normal); DeleteObject(ui.small); DeleteObject(ui.bold);
        DeleteObject(ui.large); DeleteObject(ui.action);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous, LPWSTR command, int show) {
    (void)previous; (void)command;
    ui.instance = instance;
    HDC screen = GetDC(NULL);
    ui.dpi = GetDeviceCaps(screen, LOGPIXELSX);
    ReleaseDC(NULL, screen);
    WNDCLASSW wc = {0};
    wc.lpfnWndProc = window_proc;
    wc.hInstance = instance;
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.lpszClassName = APP_CLASS;
    if (!RegisterClassW(&wc)) return 1;
    DWORD style = WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    RECT r = box(0, 0, WIDTH, HEIGHT), work;
    AdjustWindowRect(&r, style, FALSE);
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    int w = r.right-r.left, h = r.bottom-r.top;
    HWND window = CreateWindowExW(0, APP_CLASS, TITLE, style,
        work.left+max(0,(work.right-work.left-w)/2), work.top+max(0,(work.bottom-work.top-h)/2),
        w, h, NULL, NULL, instance, NULL);
    if (!window) {
        MessageBoxW(NULL, L"窗口或控件创建失败。", TITLE, MB_OK | MB_ICONERROR);
        return 1;
    }
    ShowWindow(window, show);
    UpdateWindow(window);
    SetFocus(ui.open);
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (ui.job && msg.message == WM_KEYDOWN) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            continue;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_TAB) {
            SetFocus(GetNextDlgTabItem(window, GetFocus(), GetKeyState(VK_SHIFT) < 0));
            continue;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam >= VK_LEFT && msg.wParam <= VK_DOWN &&
            (msg.hwnd == ui.mode_split || msg.hwnd == ui.mode_single)) {
            HWND next = msg.hwnd == ui.mode_split ? ui.mode_single : ui.mode_split;
            SetFocus(next);
            SendMessageW(next, BM_CLICK, 0, 0);
            continue;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN) {
            HWND focus = GetFocus();
            int button = focus == ui.open || focus == ui.save || focus == ui.mode_split ||
                         focus == ui.mode_single || focus == ui.override_feed || focus == ui.override_tool;
            SendMessageW(button ? focus : ui.convert, BM_CLICK, 0, 0);
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}
