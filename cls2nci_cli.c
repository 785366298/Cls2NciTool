#define _GNU_SOURCE
#include "cls2nci_core.h"
#include <errno.h>
#include <fcntl.h>
#include <locale.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include <wchar.h>
#include "output_batch.h"
#include "source_snapshot.h"

static const char *source_error(int code) {
    switch (code) {
    case ENOENT: return "输入 CLS 文件不存在。\n";
    case ENOTDIR: return "输入路径中有非目录项。\n";
    case EPERM:
    case EACCES: return "读取 CLS 文件权限不足。\n";
    case ENOMEM: return "内存不足，无法读取 CLS 文件。\n";
    case EIO: return "读取 CLS 文件时发生 I/O 错误。\n";
    default: return "读取 CLS 文件失败，请检查输入路径及存储设备。\n";
    }
}
static int same_version(const struct stat *a, const struct stat *b) {
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino && a->st_size == b->st_size &&
           a->st_mtim.tv_sec == b->st_mtim.tv_sec && a->st_mtim.tv_nsec == b->st_mtim.tv_nsec &&
           a->st_ctim.tv_sec == b->st_ctim.tv_sec && a->st_ctim.tv_nsec == b->st_ctim.tv_nsec;
}
static char *read_source(const char *path, size_t *len, struct stat *info, const char **error) {
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_NOCTTY);
    if (fd < 0) { *error = source_error(errno); return NULL; }
    *error = NULL;
    if (fstat(fd, info) != 0)
        *error = source_error(errno);
    else if (!S_ISREG(info->st_mode))
        *error = "输入 CLS 必须是普通文件。\n";
    else if (info->st_size < 0 || (uintmax_t)info->st_size > SIZE_MAX - 1)
        *error = "输入 CLS 文件大小无效或超出可读取范围。\n";
    if (*error) { close(fd); return NULL; }
    *len = (size_t)info->st_size;
    char *data = NULL;
    SnapshotError code = 0;
    SnapshotResult result = read_snapshot(fd, *len, &data, &code);
    if (result == SNAPSHOT_OK) {
        struct stat after;
        if (fstat(fd, &after)) *error = source_error(errno);
        else if (!same_version(info, &after)) result = SNAPSHOT_CHANGED;
    }
    if (result == SNAPSHOT_IO) *error = source_error(code);
    else if (result == SNAPSHOT_NOMEM) *error = source_error(ENOMEM);
    else if (result == SNAPSHOT_LENGTH) *error = "读取过程中 CLS 文件长度发生变化，请重试。\n";
    else if (result == SNAPSHOT_CHANGED)
        *error = "读取过程中 CLS 文件发生变化，已停止操作。请等待导出完成后重试。\n";
    if (close(fd) && !*error) *error = source_error(errno);
    if (*error) { free(data); return NULL; }
    return data;
}
static char *operation_path(const char *base, size_t index, size_t count) {
    if (count == 1) return strdup(base);
    const char *dot = strrchr(base, '.');
    size_t stem = dot && !strcasecmp(dot, ".nci") ? (size_t)(dot - base) : strlen(base);
    char suffix[32]; int n = snprintf(suffix, sizeof suffix, "_%zu.nci", index + 1);
    if (n < 0 || (size_t)n > SIZE_MAX - stem - 1) return NULL;
    char *path = malloc(stem + (size_t)n + 1);
    if (!path) return NULL;
    memcpy(path, base, stem); memcpy(path + stem, suffix, (size_t)n + 1);
    return path;
}
static const char *save_error(int code) {
    switch (code) {
    case ENOENT: return "输出目录不存在。";
    case ENOTDIR: return "输出路径中有非目录项。";
    case EISDIR: return "输出目标是目录，请指定文件名。";
    case EROFS: return "输出文件系统只读。";
    case EPERM:
    case EACCES: return "没有写入权限。";
    case ENOSPC: return "磁盘空间不足。";
    case EFBIG: return "超过文件大小限制。";
    case ENOMEM: return "内存不足。";
    default: return "无法写入或替换目标文件，请检查输出路径及磁盘状态。";
    }
}
static const char *check_target(OutputFile *file, const struct stat *source) {
    struct stat target;
    if (stat(file->path, &target) == 0) {
        if (S_ISDIR(target.st_mode)) return save_error(EISDIR);
        if (!S_ISREG(target.st_mode)) return "输出目标不是普通文件。";
        if (target.st_dev == source->st_dev && target.st_ino == source->st_ino)
            return "输入和输出是同一文件。";
        /* A directory rename could otherwise replace a read-only file. */
        if (!(target.st_mode & (S_IWUSR | S_IWGRP | S_IWOTH)) || access(file->path, W_OK))
            return "输出文件只读或没有写入权限。";
        file->replace = 1;
    } else if (errno != ENOENT) return save_error(errno);
    return NULL;
}
static int stage_output(OutputFile *file, const NciBuffer *out, int batch) {
    size_t n = strlen(file->path);
    if (!n || n > SIZE_MAX - 32) return 0;
    file->temp = malloc(n + sizeof ".tmp.XXXXXX");
    if (!file->temp) return 0;
    memcpy(file->temp, file->path, n);
    memcpy(file->temp + n, ".tmp.XXXXXX", sizeof ".tmp.XXXXXX");
    int fd = mkstemp(file->temp), ok = 0;
    if (fd >= 0) {
        file->staged = 1;
        size_t pos = 0;
        while (pos < out->size) {
            size_t chunk = out->size - pos;
            if (chunk > 1048576) chunk = 1048576;
            ssize_t wrote = write(fd, out->data + pos, chunk);
            if (wrote < 0 && errno == EINTR) continue;
            if (!wrote) errno = EIO;
            if (wrote <= 0) break;
            pos += (size_t)wrote;
        }
        ok = pos == out->size && fsync(fd) == 0;
        int code = errno;
        if (close(fd) && ok) return 0;
        if (!ok) errno = code;
        if (ok && batch && file->replace) ok = prepare_backup(file, strlen(file->temp));
    }
    return ok;
}
/* Escape only the listing. Preserve ordinary UTF-8 and encode unsafe or
   undecodable characters byte by byte so even non-UTF-8 names round-trip. */
static int print_output_path(const char *path) {
    if (fputs("输出文件 ", stdout) == EOF) return 0;
    mbstate_t state = {0};
    size_t left = strlen(path);
    while (left) {
        wchar_t c;
        size_t n = mbrtowc(&c, path, left, &state);
        if (n == (size_t)-1 || n == (size_t)-2) {
            state = (mbstate_t){0};
            n = 1;
            c = 0; /* Hex-escape this byte. */
        }
        if (c == L'\\' || c == L'\r' || c == L'\n') {
            if (fputs(c == L'\\' ? "\\\\" : c == L'\r' ? "\\r" : "\\n", stdout) == EOF)
                return 0;
        } else if (c < 0x20 || (c >= 0x7f && c <= 0x9f) ||
                   c == 0x2028 || c == 0x2029 || c > 0x10ffff) {
            for (size_t i = 0; i < n; ++i)
                if (printf("\\x%02X", (unsigned char)path[i]) < 0) return 0;
        } else if (fwrite(path, 1, n, stdout) != n) {
            return 0;
        }
        path += n;
        left -= n;
    }
    return putchar('\n') != EOF;
}
static void usage(void) {
    fputs("用法：cls2nci_cli 输入.cls 输出.nci 进给 转速 刀径 [--override-feed | --no-override-feed] "
          "[--tool-number N | --no-override-tool-number] [--mode single|separate|split | --single]\n", stderr);
}
int main(int argc, char **argv) {
    /* A closed report consumer must never interrupt a commit or rollback. */
    if (signal(SIGPIPE, SIG_IGN) == SIG_ERR) {
        fputs("无法初始化报告管道处理，未保存文件。\n", stderr);
        return 1;
    }
    /* RLIMIT_FSIZE must produce a recoverable EFBIG, even on stdout. */
    if (signal(SIGXFSZ, SIG_IGN) == SIG_ERR) {
        fputs("无法初始化文件大小限制处理，未保存文件。\n", stderr);
        return 1;
    }
    if (!setlocale(LC_CTYPE, "C.UTF-8")) setlocale(LC_CTYPE, "");
    if (argc < 6) { usage(); return 2; }
    /* Keep omitted and explicitly disabled distinct while parsing. */
    int override_feed = -1, override_tool = -1, mode_seen = 0;
    const char *tool_number = NULL;
    NciOutputMode mode = NCI_SINGLE_FILE;
    for (int i = 6; i < argc; ++i) {
        const char *arg = argv[i];
        if (!strcmp(arg, "--override-feed") || !strcmp(arg, "--no-override-feed")) {
            int enabled = !strcmp(arg, "--override-feed");
            if (override_feed != -1 && override_feed != enabled) {
                fputs("进给覆盖选项冲突，不能同时指定 --override-feed 和 --no-override-feed。\n", stderr);
                return 2;
            }
            override_feed = enabled;
        } else if (!strcmp(arg, "--tool-number") || !strncmp(arg, "--tool-number=", 14) ||
                   !strcmp(arg, "--override-tool-number") || !strcmp(arg, "--no-override-tool-number")) {
            if (override_tool != -1) {
                fputs("刀号覆盖选项重复或冲突，请只指定一次 --tool-number N 或 --no-override-tool-number。\n", stderr);
                return 2;
            }
            override_tool = strcmp(arg, "--no-override-tool-number") != 0;
            if (!strcmp(arg, "--tool-number")) {
                if (i + 1 < argc && strncmp(argv[i+1], "--", 2)) tool_number = argv[++i];
            } else if (!strncmp(arg, "--tool-number=", 14)) {
                tool_number = arg + 14;
            }
        } else {
            const char *value;
            if (!strcmp(arg, "--single")) value = "single";
            else if (!strncmp(arg, "--mode=", 7)) value = arg + 7;
            else if (!strcmp(arg, "--mode") && i + 1 < argc) value = argv[++i];
            else { usage(); return 2; }
            if (mode_seen) {
                fputs("输出模式选项重复或冲突，请只指定一次 --mode 或 --single。\n", stderr);
                return 2;
            }
            mode_seen = 1;
            if (!strcmp(value, "single")) mode = NCI_SINGLE_FILE;
            else if (!strcmp(value, "separate") || !strcmp(value, "split")) mode = NCI_SPLIT_OPERATIONS;
            else { usage(); return 2; }
        }
    }
    if (override_tool == 1 && !tool_number) {
        fputs("覆盖刀具号缺少数值，请使用 --tool-number N。\n", stderr);
        return 1;
    }
    struct stat source_info;
    size_t size;
    const char *read_error;
    char *source = read_source(argv[1], &size, &source_info, &read_error);
    if (!source) { fputs(read_error, stderr); return 1; }
    NciOptions options = {{argv[3], argv[4], argv[5]}, override_feed == 1, mode,
                          override_tool == 1, tool_number};
    NciBuffers outputs = {0}; NciReport report; NciError error;
    int ok = nci_convert_v2(source, size, &options, &outputs, &report, &error);
    free(source);
    if (!ok) { fwprintf(stderr, L"%ls\n", error.message); return 1; }
    OutputFile *files = calloc(outputs.count, sizeof *files);
    if (!files) {
        nci_free_report(&report); nci_free_all(&outputs);
        fputs("内存不足。\n", stderr); return 1;
    }
    const char *failure = NULL;
    struct stat base;
    if (outputs.count > 1 && !stat(argv[2], &base) && S_ISDIR(base.st_mode))
        failure = save_error(EISDIR);
    for (size_t i = 0; !failure && i < outputs.count; ++i) {
        files[i].path = operation_path(argv[2], i, outputs.count);
        failure = files[i].path ? check_target(&files[i], &source_info) : save_error(ENOMEM);
    }
    for (size_t i = 0; !failure && i < outputs.count; ++i) {
        errno = 0;
        if (!stage_output(&files[i], &outputs.items[i], outputs.count > 1))
            failure = save_error(errno);
    }
    if (!failure && !commit_outputs(files, outputs.count)) failure = save_error(errno);
    ok = !failure;
    if (!finish_outputs(files, outputs.count, ok))
        fputs("清理或恢复文件失败，请检查输出目录中的临时文件和 .bak 备份。\n", stderr);
    if (ok) {
        int sent = printf("%ls\n", report.text) >= 0;
        for (size_t i = 0; sent && i < outputs.count; ++i)
            sent = print_output_path(files[i].path);
        int code = sent ? 0 : errno;
        int flushed = fflush(stdout);
        if (flushed && !code) code = errno;
        if (flushed || !sent || ferror(stdout))
            fputs(code == EFBIG ? "警告：NCI 文件已提交，报告输出失败，超过文件大小限制。\n"
                                : "警告：NCI 文件已提交，报告输出失败。\n", stderr);
    }
    free_output_files(files, outputs.count);
    nci_free_report(&report);
    nci_free_all(&outputs);
    if (!ok) {
        fprintf(stderr, "保存失败，%s\n", failure);
        return 1;
    }
    return 0;
}
