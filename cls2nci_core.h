#ifndef CLS2NCI_CORE_H
#define CLS2NCI_CORE_H

#include <stddef.h>
#include <wchar.h>

enum { NCI_NUM_SIZE = 640, NCI_ERROR_SIZE = 320, NCI_REPORT_SIZE = 4096 };

typedef struct {
    const char *feed;
    const char *rpm;
    const char *diameter;
} NciParams;

typedef enum {
    NCI_SPLIT_OPERATIONS = 0,
    NCI_SINGLE_FILE = 1
} NciOutputMode;

typedef struct {
    NciParams values;
    int override_feed;
    NciOutputMode mode;
    /* When set, replace every operation's LOAD-derived tool number. */
    int override_tool;
    const char *tool_number;
} NciOptions;

typedef struct {
    char *data;
    size_t size;
} NciBuffer;

typedef struct {
    NciBuffer *items;
    size_t count;
} NciBuffers;

typedef struct {
    size_t lines, paint, rapid, linear, arc, operations;
    char cls_diameter[NCI_NUM_SIZE], cls_feed[NCI_NUM_SIZE];
    char cls_feed_min[NCI_NUM_SIZE], cls_feed_max[NCI_NUM_SIZE];
    char cls_rpm[NCI_NUM_SIZE], cls_tool[NCI_NUM_SIZE];
    int multiple_feeds, multiple_rpms, multiple_diameters, multiple_tools;
    int diameter_changed, feed_changed, rpm_changed;
    int load_adjust_mismatch, inherited_tool, spindle_direction_unknown;
    int override_tool, tool_override_multiple;
    char tool_override_from[NCI_NUM_SIZE], tool_override_to[NCI_NUM_SIZE];
    int low_rapid, missing_retract, missing_diameter, missing_rpm, corner_clamped;
    int anonymous_operation;
    char min_rapid_z[NCI_NUM_SIZE];
    /* Full report includes one line per operation. Release after a successful
       scan or conversion, before reusing this report. */
    wchar_t *text;
    int override_feed;
    NciOutputMode mode;
    char feed[NCI_NUM_SIZE], rpm[NCI_NUM_SIZE], diameter[NCI_NUM_SIZE];
} NciReport;

typedef struct {
    size_t line;
    wchar_t message[NCI_ERROR_SIZE];
} NciError;

int nci_scan(const char *cls, size_t size, NciReport *report, NciError *error);
int nci_convert(const char *cls, size_t size, const NciParams *params,
                NciBuffer *output, NciReport *report, NciError *error);
int nci_convert_v2(const char *cls, size_t size, const NciOptions *options,
                   NciBuffers *outputs, NciReport *report, NciError *error);
void nci_free(NciBuffer *output);
void nci_free_all(NciBuffers *outputs);
void nci_free_report(NciReport *report);
/* Bounded copy for v2 callers. Use report->text for the entire report. */
void nci_report_text(const NciReport *report, wchar_t text[NCI_REPORT_SIZE]);

#endif
