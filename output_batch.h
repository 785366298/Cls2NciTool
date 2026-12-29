#ifndef OUTPUT_BATCH_H
#define OUTPUT_BATCH_H

/* Filesystem layer shared by the CLI and GUI. The callers check every target
   and stage complete, flushed files in the destination directory. */
#ifdef _WIN32
typedef wchar_t PathChar;
#define BACKUP_SUFFIX L".bak"
static int move_output(const PathChar *from, const PathChar *to, int replace) {
    return MoveFileExW(from, to, MOVEFILE_WRITE_THROUGH |
                       (replace ? MOVEFILE_REPLACE_EXISTING : 0)) != 0;
}
static int remove_output(const PathChar *path) { return DeleteFileW(path) != 0; }
#else
typedef char PathChar;
#define BACKUP_SUFFIX ".bak"
static int move_output(const PathChar *from, const PathChar *to, int replace) {
    return renameat2(AT_FDCWD, from, AT_FDCWD, to, replace ? 0 : RENAME_NOREPLACE) == 0;
}
static int remove_output(const PathChar *path) { return unlink(path) == 0; }
#endif

typedef struct {
    PathChar *path, *temp, *backup;
    int replace, staged, backed_up, installed;
} OutputFile;

static int prepare_backup(OutputFile *file, size_t temp_len) {
    file->backup = malloc(temp_len * sizeof(PathChar) + sizeof BACKUP_SUFFIX);
    if (!file->backup) return 0;
    memcpy(file->backup, file->temp, temp_len * sizeof(PathChar));
    memcpy(file->backup + temp_len, BACKUP_SUFFIX, sizeof BACKUP_SUFFIX);
    return 1;
}

/* A single rename is atomic. For a batch, retain the originals until the last
   rename succeeds. Never overwrite an unconfirmed target or a backup. */
static int commit_outputs(OutputFile *files, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        OutputFile *f = &files[i];
        if (count > 1 && f->replace) {
            if (!move_output(f->path, f->backup, 0)) return 0;
            f->backed_up = 1;
        }
        if (!move_output(f->temp, f->path, count == 1 && f->replace)) return 0;
        f->staged = 0;
        f->installed = 1;
    }
    return 1;
}

/* Also called on preflight, cancellation and staging failures. A failed
   restore leaves the original under its unique .bak name for recovery. */
static int finish_outputs(OutputFile *files, size_t count, int committed) {
    int ok = 1;
    while (count) {
        OutputFile *f = &files[--count];
        if (f->backed_up) {
            if (committed) ok &= remove_output(f->backup);
            else ok &= move_output(f->backup, f->path, f->installed);
        } else if (!committed && f->installed) {
            ok &= remove_output(f->path);
        }
        if (f->staged) ok &= remove_output(f->temp);
    }
    return ok;
}
/* Keep paths available for the report after all filesystem work is done. */
static void free_output_files(OutputFile *files, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        free(files[i].backup);
        free(files[i].temp);
        free(files[i].path);
    }
    free(files);
}
#endif
