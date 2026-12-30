#ifndef SOURCE_SNAPSHOT_H
#define SOURCE_SNAPSHOT_H

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* Read twice through the same open file. The first pass alone can contain
   pieces of different exports, even when its length and timestamp match. */
typedef enum {
    SNAPSHOT_OK, SNAPSHOT_NOMEM, SNAPSHOT_IO, SNAPSHOT_LENGTH, SNAPSHOT_CHANGED
} SnapshotResult;

#ifdef _WIN32
typedef HANDLE SnapshotFile;
typedef DWORD SnapshotError;
static size_t snapshot_read(SnapshotFile file, char *dst, size_t n, SnapshotError *error) {
    DWORD got;
    if (ReadFile(file, dst, (DWORD)n, &got, NULL)) return got;
    *error = GetLastError();
    return SIZE_MAX;
}
static int snapshot_rewind(SnapshotFile file, SnapshotError *error) {
    LARGE_INTEGER zero = {0};
    if (SetFilePointerEx(file, zero, NULL, FILE_BEGIN)) return 1;
    *error = GetLastError();
    return 0;
}
#else
#include <errno.h>
#include <unistd.h>
typedef int SnapshotFile;
typedef int SnapshotError;
static size_t snapshot_read(SnapshotFile file, char *dst, size_t n, SnapshotError *error) {
    ssize_t got;
    do { got = read(file, dst, n); } while (got < 0 && errno == EINTR);
    if (got >= 0) return (size_t)got;
    *error = errno;
    return SIZE_MAX;
}
static int snapshot_rewind(SnapshotFile file, SnapshotError *error) {
    if (lseek(file, 0, SEEK_SET) == 0) return 1;
    *error = errno;
    return 0;
}
#endif

enum { SNAPSHOT_BLOCK = 1024 * 1024 };

/* With a scratch buffer, compare every byte without altering the snapshot. */
static SnapshotResult snapshot_pass(SnapshotFile file, char *data, size_t len,
                                    char *scratch, SnapshotError *error) {
    size_t pos = 0;
    while (pos < len) {
        size_t n = len - pos;
        if (n > SNAPSHOT_BLOCK) n = SNAPSHOT_BLOCK;
        size_t got = snapshot_read(file, scratch ? scratch : data + pos, n, error);
        if (got == SIZE_MAX) return SNAPSHOT_IO;
        if (!got) return SNAPSHOT_LENGTH;
        if (scratch && memcmp(data + pos, scratch, got)) return SNAPSHOT_CHANGED;
        pos += got;
    }
    char extra;
    size_t got = snapshot_read(file, &extra, 1, error);
    if (got == SIZE_MAX) return SNAPSHOT_IO;
    return got ? SNAPSHOT_LENGTH : SNAPSHOT_OK;
}

static SnapshotResult read_snapshot(SnapshotFile file, size_t len, char **out, SnapshotError *error) {
    if (len == SIZE_MAX) return SNAPSHOT_NOMEM;
    char *data = malloc(len + 1);
    if (!data) return SNAPSHOT_NOMEM;
    SnapshotResult result = snapshot_pass(file, data, len, NULL, error);
    if (result == SNAPSHOT_OK && !snapshot_rewind(file, error)) result = SNAPSHOT_IO;
    if (result == SNAPSHOT_OK) {
        char *scratch = malloc(len < SNAPSHOT_BLOCK ? len + 1 : SNAPSHOT_BLOCK);
        if (!scratch) result = SNAPSHOT_NOMEM;
        else {
            result = snapshot_pass(file, data, len, scratch, error);
            free(scratch);
        }
    }
    if (result != SNAPSHOT_OK) {
        free(data);
        return result;
    }
    data[len] = 0;
    *out = data;
    return SNAPSHOT_OK;
}

#endif
