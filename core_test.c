#include "cls2nci_core.h"
#include <fenv.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "FAIL at %s:%d: %s\n", __FILE__, __LINE__, #x); exit(1); \
} } while (0)

static const NciParams defaults = {"250", "9000", "10"};
static const char minimal[] = "FEDRAT/MMPM,250\nGOTO/0,0,1\nEND-OF-PATH";
static NciError error;
static NciReport report;
static NciBuffer out;

/* Self-contained CLS and hand-written reference bytes, including the entire header. */
static const char straight_cls[] =
    "TOOL PATH/TEST_SLOT\r\n"
    "TLDATA/MILL,7.5\r\n"
    "MSYS/0,0,0,1,0,0,0,1,0\r\n"
    "$$ synthetic slot\r\n"
    "PAINT/PATH\r\n"
    "RAPID\r\nGOTO/12.5,-3,6,0,0,1\r\n"
    "FEDRAT/MMPM,415\r\nGOTO/12.5,-3,-0.75\r\n"
    "PAINT/COLOR,14\r\nGOTO/18,-1.5,-0.75\r\n"
    "RAPID\r\nGOTO/18,-1.5,6\r\n"
    "END-OF-PATH\r\n";

static const char expected[] =
    "1050\r\n"
    "9 34 0 0 0 0 0 0 T\r\n"
    "1011\r\n"
    "0. 0. 0. 0. 0. 0. 0. 0. 0. 0.\r\n"
    "1012\r\n"
    "2 0 0 0 0 0 0 0 0 0\r\n"
    "1013\r\n"
    "0 7.5 0.2 1 1 0. 0. 0. 2 C:\\MCAM9\\MILL\\TOOLS\\FLATMILL.MC9\r\n"
    "1014\r\n"
    "1. 0. 0. 0. 1. 0. 0. 0. 1.\r\n"
    "1016\r\n"
    "2 19 1 1 0. 0. 0. 41 0 1 2 0 0. -1 1 2 2\r\n"
    "1017\r\n"
    "1. 0. 0. 0. 1. 0. 0. 0. 1.\r\n"
    "1025\r\n"
    "0 0 0 0 0 0 0 0 0 0\r\n"
    "1027\r\n"
    "1. 0. 0. 0. 1. 0. 0. 0. 1. 0. 0. 0.\r\n"
    "1028\r\n"
    "0 0 0. 0. 1. 0. 0. 1. 0 0 0 0\r\n"
    "1029\r\n"
    "0. 0. 0. 0. 0. 0. 0. 0. 0. 0 0\r\n"
    "1020\r\n"
    "0. 0. 0. 0. 0. 0. 0 0. 0. 0. 0. 0 10000 NONE\r\n"
    "20001\r\n"
    "\xb4\xd6\xc6\xa4\xb5\xb6\r\n"
    "20002\r\n"
    "\r\n"
    "20003\r\n"
    "\r\n"
    "20004\r\n"
    "1 19 5 1 7.5 0.2 0. 0. 1 1 415. 415. 415. 4200 1 2\r\n"
    "20006\r\n"
    "0 0. 0. 0. 0. 0. 0. 0.\r\n"
    "20007\r\n"
    "0. 75. 77. 76. 25. 50. 25. 0 0. 0. 1\r\n"
    "20008\r\n"
    "0. 0. 1. 0 0. 0. 0 0. 0.\r\n"
    "1001\r\n"
    "0 100 2 1 1 1 0 4200 415. 1 12.5 -3. 6. 0. 0. 0. 0 0.\r\n"
    "0\r\n"
    "0 12.5 -3. 6. -2. 0\r\n"
    "1\r\n"
    "0 12.5 -3. -0.75 415. 0\r\n"
    "1\r\n"
    "0 18. -1.5 -0.75 415. 3300\r\n"
    "0\r\n"
    "0 18. -1.5 6. -2. 0\r\n"
    "1003\r\n"
    "0. 0. 0.\r\n";

static void straight_test(void) {
    const NciParams params = {"415", "4200", "7.5"};
    const size_t size = sizeof straight_cls - 1;
    CHECK(nci_scan(straight_cls, size, &report, &error));
    CHECK(!strcmp(report.cls_diameter, "7.5") && !strcmp(report.cls_feed, "415"));
    nci_free_report(&report);
    CHECK(nci_convert(straight_cls, size, &params, &out, &report, &error));
    CHECK(out.size == sizeof expected - 1 && memcmp(out.data, expected, out.size) == 0);
    CHECK(report.lines == 14 && report.paint == 2 && report.rapid == 2 && report.linear == 2);
    CHECK(!report.diameter_changed && !report.feed_changed);
    printf("PASS M26-01: synthetic straight path, %zu exact bytes including CRLF and GBK\n", out.size);
    nci_free(&out);
    nci_free_report(&report);
    const NciParams changed = {"123.45000", "7654.50", "10.5000"};
    CHECK(nci_convert(straight_cls, size, &changed, &out, &report, &error));
    CHECK(strstr(out.data, "1013\r\n0 10.5 0.2 1 1 0. 0. 0. 2 C:\\MCAM9\\MILL\\TOOLS\\FLATMILL.MC9\r\n"));
    CHECK(strstr(out.data, "20004\r\n1 19 5 1 10.5 0.2 0. 0. 1 1 123.45 123.45 123.45 7654.5 1 2\r\n"));
    CHECK(strstr(out.data, "1001\r\n0 100 2 1 1 1 0 7654.5 123.45 1 12.5 -3. 6. 0. 0. 0. 0 0.\r\n"
          "0\r\n0 12.5 -3. 6. -2. 0\r\n1\r\n0 12.5 -3. -0.75 123.45 0\r\n"
          "1\r\n0 18. -1.5 -0.75 123.45 3300\r\n0\r\n0 18. -1.5 6. -2. 0\r\n1003\r\n"));
    CHECK(report.diameter_changed && report.feed_changed);
    wchar_t summary[NCI_REPORT_SIZE];
    nci_report_text(&report, summary);
    CHECK(wcsstr(summary, L"以界面设置为准") && wcsstr(summary, L"已覆盖"));
    CHECK(wcsstr(summary, L"123.45") && wcsstr(summary, L"7654.5") && wcsstr(summary, L"10.5"));
    nci_free(&out);
    nci_free_report(&report);
    puts("PASS all parameter fields, rapid -2., scan and warnings");
}

static void motion_test(void) {
    const char cls[] =
        "\xef\xbb\xbf  $$ comment\r\n \t\n PAINT/COLOR,4\r"
        " MSYS/1e-6,-.000001,0,1.000001,0,0,0,.999999,0\n"
        "FEDRAT/MMPM,250\nGOTO/ 1, 2, 3, 0.000001, -1e-6, 0.999999 \n"
        "GOTO/1.0,2.00,0\nGOTO/1,3,-1\nGOTO/4,3,0\n"
        "RAPID\n$$text\nPAINT/PATH\nGOTO/5,6,7\nFEDRAT/MMPM,800\n"
        "GOTO/5,6,8\nEND-OF-PATH\n$$end\n\n";
    CHECK(nci_scan(cls, sizeof cls-1, &report, &error));
    CHECK(!*report.cls_diameter && !strcmp(report.cls_feed, "250") && report.multiple_feeds);
    nci_free_report(&report);
    CHECK(nci_convert(cls, sizeof cls-1, &defaults, &out, &report, &error));
    CHECK(report.lines == 18 && report.paint == 2 && report.linear == 5 && report.rapid == 1);
    CHECK(report.feed_changed && !report.diameter_changed);
    CHECK(strstr(out.data,
        "1001\r\n0 100 2 1 1 1 0 9000 250. 1 1. 2. 3. 0. 0. 0. 0 0.\r\n"
        "1\r\n0 1. 2. 3. 250. 3300\r\n1\r\n0 1. 2. 0. 250. 0\r\n"
        "1\r\n0 1. 3. -1. 250. 3300\r\n1\r\n0 4. 3. 0. 250. 3300\r\n"
        "0\r\n0 5. 6. 7. -2. 0\r\n1\r\n0 5. 6. 8. 250. 0\r\n1003\r\n"));
    nci_free(&out);
    nci_free_report(&report);
    puts("PASS modal feed, first/XY/Z cflg, tolerances, comments and PAINT");
}

static void v2_fedrat_form_test(void) {
    const char cls[] =
        "TOOL PATH/PLANAR_MILL_2\n"
        "PAINT/COLOR,12\nPAINT/SPEED,200\nPAINT/TOOL,NOMORE\n"
        "RAPID\nGOTO/0,0,1,0,0,1\n"
        "FEDRAT/MMPM,20000.0000\nGOTO/0,0,0\n"
        "FEDRAT/1234.0000\nGOTO/1,0,0\nEND-OF-PATH\n"
        "TOOL PATH/ROUGH_03\n"
        "FEDRAT/4444.0000\nGOTO/0,0,0\n"
        "FEDRAT/MMPM,5555.0000\nGOTO/0,1,0\nEND-OF-PATH\n";
    NciOptions options = {{"250", "9000", "10"}, 0, NCI_SPLIT_OPERATIONS, 0, NULL};
    NciBuffers outputs = {0};
    CHECK(nci_convert_v2(cls, sizeof cls - 1, &options, &outputs, &report, &error));
    CHECK(outputs.count == 2 && report.operations == 2 && report.rapid == 1 && report.linear == 4 && report.paint == 3);
    CHECK(strstr(outputs.items[0].data, "0 0. 0. 0. 20000. 0\r\n"));
    CHECK(strstr(outputs.items[0].data, "0 1. 0. 0. 1234. 3300\r\n"));
    CHECK(strstr(outputs.items[1].data, "0 0. 0. 0. 4444. 3300\r\n"));
    CHECK(strstr(outputs.items[1].data, "0 0. 1. 0. 5555. 3300\r\n"));
    nci_free_all(&outputs);
    nci_free_report(&report);
    puts("PASS v2.7: FEDRAT/MMPM and unitless FEDRAT mixed across operations, modal feeds retained");
}

static void nx_operations_test(void) {
    const char cls[] =
        "TOOL PATH/PLANAR_MILL_2,TOOL,10\r\n"
        "TLDATA/MILL,10.0000,0.0000,75.0000,0.0000,0.0000\n"
        "MSYS/0,0,0,1,0,0,0,1,0\r\n"
        "LOAD/TOOL,2,ADJUST,2\nSPINDL/RPM,1500.0000,CLW\r\n"
        "PAINT/PATH\nRAPID\r\nPAINT/COLOR,186\nGOTO/1,0,1,0,0,1\n"
        "FEDRAT/MMPM,100\nGOTO/1,0,0\r\nFEDRAT/1234.0000\n"
        "CIRCLE/0,0,0,0,0,1,1,0,0,0\nPAINT/SPEED,10\nGOTO/0,-1,-1,0,0,1\r\n"
        "GOTO/0,2,-1\nRAPID\nGOTO/0,2,5\nFEDRAT/200\nGOTO/0,2,2\n"
        "PAINT/TOOL,NOMORE\r\nEND-OF-PATH\n"
        "TOOL PATH/ROUGH 03-A,TOOL,D10\nTLDATA/MILL,10,0,75,0,0\r\n"
        "MSYS/0,0,0,1,0,0,0,1,0\nSPINDL/RPM,1500,CLW\n"
        "FEDRAT/MMPM,300\nGOTO/0,2,2\nEND-OF-PATH";
    NciOptions options = {{"250", "1500", "10"}, 0, NCI_SPLIT_OPERATIONS, 0, NULL};
    NciBuffers outputs = {0};
    wchar_t summary[NCI_REPORT_SIZE];
    CHECK(nci_scan(cls, sizeof cls - 1, &report, &error));
    CHECK(report.lines == 29 && report.paint == 4 && report.rapid == 2 &&
          report.linear == 4 && report.arc == 1 && report.operations == 2);
    CHECK(!strcmp(report.cls_diameter, "10") && !strcmp(report.cls_rpm, "1500"));
    /* 1234 is set once but used on two cutting moves, one arc and one line. */
    CHECK(!strcmp(report.cls_feed, "1234") && !strcmp(report.cls_feed_min, "100") &&
          !strcmp(report.cls_feed_max, "1234"));
    CHECK(report.inherited_tool && !report.multiple_tools && !strcmp(report.cls_tool, "2"));
    nci_report_text(&report, summary);
    CHECK(wcsstr(summary, L"沿用") && !wcsstr(summary, L"逐段进给"));
    nci_free_report(&report);
    CHECK(nci_convert_v2(cls, sizeof cls - 1, &options, &outputs, &report, &error));
    CHECK(outputs.count == 2 && !report.diameter_changed && !report.rpm_changed);
    for (size_t i = 0; i < outputs.count; ++i) {
        CHECK(strstr(outputs.items[i].data, i == 0 ?
              "20004\r\n2 19 5 1 10. 0.2 0. 0. 2 2 250. 100. 250. 1500 1 2\r\n" :
              "20004\r\n2 19 5 1 10. 0.2 0. 0. 2 2 250. 250. 250. 1500 1 2\r\n"));
        CHECK(strstr(outputs.items[i].data, "1001\r\n0 100 2 2 2 2 0 1500 250. "));
    }
    CHECK(strstr(outputs.items[0].data,
        "1\r\n0 1. 0. 0. 100. 0\r\n2\r\n0 0 0. -1. 0. 0. -1. -1. 1234. 0\r\n"
        "1\r\n0 0. 2. -1. 1234. 3300\r\n0\r\n0 0. 2. 5. -2. 0\r\n"
        "1\r\n0 0. 2. 2. 200. 0\r\n1003\r\n"));
    CHECK(strstr(outputs.items[1].data, "1\r\n0 0. 2. 2. 300. 3300\r\n1003\r\n"));
    nci_free_all(&outputs);
    nci_free_report(&report);
    puts("PASS NX: per-operation TLDATA/MSYS/SPINDL, inherited tool, PAINT, axes, RAPID reset, mixed EOL and scan");
}

static void tool_change_test(void) {
    const char cls[] =
        "TOOL PATH/A\nTLDATA/MILL,10\nSPINDL/RPM,1500,CLW\nFEDRAT/100\nGOTO/0,0,0\nEND-OF-PATH\n"
        "TOOL PATH/B\nTLDATA/MILL,6\nLOAD/TOOL,7,ADJUST,3\nSPINDL/RPM,2000,CLW\n"
        "FEDRAT/200\nGOTO/1,0,0\nEND-OF-PATH";
    /* The GUI fills the box from the scan, even if only later operations have LOAD. */
    CHECK(nci_scan(cls, sizeof cls - 1, &report, &error));
    CHECK(!strcmp(report.cls_tool, "1") && report.multiple_tools);
    nci_free_report(&report);
    puts("PASS L02: first operation without LOAD scans as 1 even with a later explicit tool");
    NciOptions options = {{"250", "9999", "12"}, 0, NCI_SINGLE_FILE, 0, NULL};
    NciBuffers outputs = {0};
    CHECK(nci_convert_v2(cls, sizeof cls - 1, &options, &outputs, &report, &error));
    CHECK(outputs.count == 1 && report.multiple_tools && !report.inherited_tool);
    CHECK(report.load_adjust_mismatch && !strcmp(report.cls_tool, "1"));
    CHECK(report.multiple_diameters && !report.diameter_changed && !strcmp(report.cls_diameter, "10"));
    CHECK(report.multiple_rpms && !report.rpm_changed && !strcmp(report.cls_rpm, "1500"));
    CHECK(strstr(outputs.items[0].data, "1013\r\n0 10. 0.2 "));
    CHECK(strstr(outputs.items[0].data, "1013\r\n0 6. 0.2 "));
    CHECK(strstr(outputs.items[0].data, "1001\r\n0 100 2 1 1 1 0 1500 250. "));
    CHECK(strstr(outputs.items[0].data, "1001\r\n0 100 2 7 7 7 0 2000 250. "));
    CHECK(strstr(outputs.items[0].data, "20004\r\n7 19 5 1 6. 0.2 0. 0. 7 7 250. 250. 250. 2000 1 2\r\n"));
    wchar_t summary[NCI_REPORT_SIZE];
    nci_report_text(&report, summary);
    CHECK(wcsstr(summary, L"待 MC9.1 实测") && !wcsstr(summary, L"沿用"));
    CHECK(wcsstr(summary, L"多个 TLDATA") && wcsstr(summary, L"多个 SPINDL") && wcsstr(summary, L"ADJUST"));
    nci_free_all(&outputs);
    nci_free_report(&report);
    puts("PASS v2.7: per-operation tool, diameter and rpm in merged headers, warnings");
}

/* Rebuild the expected bytes in the disposable baseline. These fixtures use
   one-digit tools. The CLI suite also checks replacements of different widths. */
static void check_tool_bytes(NciBuffer *base, const NciBuffer *changed, const char *original, char target) {
    size_t op = 0;
    int headers = 0;
    CHECK(strlen(base->data) == base->size && base->size == changed->size);
    for (char *code = base->data; *code; ) {
        char *end = strstr(code, "\r\n");
        CHECK(end);
        char *row = end + 2;
        end = strstr(row, "\r\n");
        CHECK(end);
        if (!strncmp(code, "1050\r\n", 6)) {
            CHECK((!op || headers == 2) && original[op]);
            ++op;
            headers = 0;
        } else if (!strncmp(code, "20004\r\n", 7) || !strncmp(code, "1001\r\n", 6)) {
            int tool_table = *code == '2';
            CHECK(op && headers == (tool_table ? 0 : 1));
            ++headers;
            int field = 0;
            while (row < end) {
                char *next = row + strcspn(row, " \r\n");
                CHECK(next > row && next <= end);
                ++field;
                if (tool_table ? (field == 1 || field == 9 || field == 10) : (field >= 4 && field <= 6)) {
                    CHECK(next == row + 1 && *row == original[op-1]);
                    *row = target;
                }
                row = next + 1;
            }
            CHECK(field == (tool_table ? 16 : 18));
        }
        code = end + 2;
    }
    CHECK(op == strlen(original) && headers == 2);
    CHECK(!memcmp(base->data, changed->data, base->size));
}

static void tool_override_test(void) {
    const char cls[] =
        "TOOL PATH/A\nLOAD/TOOL,2,ADJUST,2\nFEDRAT/100\nGOTO/0,0,0\nEND-OF-PATH\n"
        "TOOL PATH/B\nLOAD/TOOL,7,ADJUST,3\nFEDRAT/200\nGOTO/1,0,0\nEND-OF-PATH\n"
        "TOOL PATH/C\nFEDRAT/300\nGOTO/3,1,0\nEND-OF-PATH\n";
    NciBuffers outputs = {0}, baseline = {0};
    for (int split = 0; split <= 1; ++split) {
        NciOutputMode mode = split ? NCI_SPLIT_OPERATIONS : NCI_SINGLE_FILE;
        NciOptions plain = {defaults, 0, mode, 0, "ignored when unchecked"};
        NciOptions forced = {defaults, 0, mode, 1, "9"};
        CHECK(nci_convert_v2(cls, sizeof cls - 1, &plain, &baseline, &report, &error));
        CHECK(!report.override_tool && baseline.count == (split ? 3u : 1u));
        nci_free_report(&report);
        CHECK(nci_convert_v2(cls, sizeof cls - 1, &forced, &outputs, &report, &error));
        CHECK(outputs.count == baseline.count && report.override_tool && report.tool_override_multiple);
        CHECK(report.inherited_tool && report.load_adjust_mismatch);
        for (size_t i = 0; i < outputs.count; ++i)
            check_tool_bytes(&baseline.items[i], &outputs.items[i], split ? (i ? "7" : "2") : "277", '9');
        CHECK(wcsstr(report.text, L"刀号覆盖：2→9") && wcsstr(report.text, L"多刀号已统一"));
        nci_free_all(&baseline);
        nci_free_all(&outputs);
        nci_free_report(&report);
    }
    puts("PASS L05 core: all six fields per operation and all other bytes, single and split");

    const char *bad[] = {"", "abc", "0", "-1", "1.5", "1e-3", "2147483647.0000000001", "2147483648"};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; ++i) {
        NciOptions invalid = {defaults, 0, NCI_SINGLE_FILE, 1, bad[i]};
        CHECK(!nci_convert_v2(cls, sizeof cls - 1, &invalid, &outputs, &report, &error));
        CHECK(!outputs.items && !outputs.count && error.line == 0 &&
              wcsstr(error.message, L"覆盖刀具号"));
        nci_free_report(&report);
    }
    puts("PASS v2.8.2 tool override: multi-tool warning, invalid value family");
}

static void v2_arc_operation_test(void) {
    const char cls[] =
        "TOOL PATH/PLANAR_MILL_2\nTLDATA/MILL,10\nLOAD/TOOL,2,ADJUST,2\nSPINDL/RPM,1500,CLW\n"
        "RAPID\nGOTO/1,0,1\nFEDRAT/MMPM,100\nGOTO/1,0,0\n"
        "CIRCLE/0,0,0,0,0,1,1\nGOTO/0,-1,-0.5\n"
        "CIRCLE/0,0,0,0,0,-1,1\nGOTO/1,0,-1\nEND-OF-PATH\n"
        "TOOL PATH/ROUGH_03\nFEDRAT/MMPM,200\nGOTO/0,0,0\nEND-OF-PATH\n";
    NciOptions options = {{"100", "1500", "10"}, 0, NCI_SPLIT_OPERATIONS, 0, NULL};
    NciBuffers outputs = {0};
    CHECK(nci_convert_v2(cls, sizeof cls - 1, &options, &outputs, &report, &error));
    CHECK(outputs.count == 2 && report.operations == 2 && report.rapid == 1 &&
          report.linear == 2 && report.arc == 2);
    CHECK(report.cls_tool[0] == '2' && report.cls_rpm[0] == '1');
    CHECK(strstr(outputs.items[0].data, "20004\r\n2 19 5 1 10. 0.2 0. 0. 2 2 100. 100. 100. 1500 1 2\r\n"));
    CHECK(strstr(outputs.items[0].data, "1001\r\n0 100 2 2 2 2 0 1500 100. 1 1. 0. 1. 0. 0. 0. 0 0.\r\n"));
    CHECK(strstr(outputs.items[0].data, "2\r\n0 0 0. -1. 0. 0. -0.5 -1. 100. 0\r\n"));
    CHECK(strstr(outputs.items[0].data, "3\r\n0 0 1. 0. 0. 0. -1. -1. 100. 0\r\n"));
    CHECK(strstr(outputs.items[1].data, "20004\r\n2 19 5 1 10. 0.2 0. 0. 2 2 100. 100. 100. 1500 1 2\r\n"));
    nci_free_all(&outputs);
    nci_free_report(&report);
    options.mode = NCI_SINGLE_FILE;
    CHECK(nci_convert_v2(cls, sizeof cls - 1, &options, &outputs, &report, &error));
    CHECK(outputs.count == 1);
    size_t headers = 0;
    for (char *p = outputs.items[0].data; (p = strstr(p, "1050\r\n")); ++p) ++headers;
    CHECK(headers == 2 && strstr(outputs.items[0].data, "1003\r\n0. 0. 0.\r\n"));
    nci_free_all(&outputs);
    nci_free_report(&report);
    puts("PASS v2.7: LOAD/SPINDL, measured arc directions, helix Z, split and single operation output");
}

static void arc_direction_and_split_test(void) {
    const char cls[] =
        "RAPID\nGOTO/1,0,1\nFEDRAT/100\nGOTO/1,0,0\n"
        /* +Z follows the measured clockwise direction and this is a small arc. */
        "CIRCLE/0,0,0,0,0,1,1\nGOTO/0,-1,-2\n"
        /* -Z follows the measured counter-clockwise direction and is small. */
        "CIRCLE/0,0,0,0,0,-1,1\nGOTO/1,0,-4\n"
        /* +Z from (1,0) to (0,1) is a 270 degree clockwise sweep. */
        "CIRCLE/0,0,0,0,0,1,1\nGOTO/0,1,10\nEND-OF-PATH";
    NciOptions options = {{"100", "1500", "10"}, 0, NCI_SINGLE_FILE, 0, NULL};
    NciBuffers outputs = {0};
    CHECK(nci_convert_v2(cls, sizeof cls - 1, &options, &outputs, &report, &error));
    CHECK(outputs.count == 1 && report.rapid == 1 && report.linear == 1 && report.arc == 4);
    const char *data = outputs.items[0].data;
    CHECK(strstr(data, "2\r\n0 0 0. -1. 0. 0. -2. -1. 100. 0\r\n"));
    CHECK(strstr(data, "3\r\n0 0 1. 0. 0. 0. -4. -1. 100. 0\r\n"));
    CHECK(strstr(data, "2\r\n0 0 -1. 0. 0. 0. 5.3333 -1. 100. 0\r\n"));
    CHECK(strstr(data, "2\r\n0 0 0. 1. 0. 0. 10. -1. 100. 0\r\n"));
    nci_free_all(&outputs);
    nci_free_report(&report);
    puts("PASS v2.7: +Z/-Z small-arc codes, geometry direction and >180 degree split");
}

static void v2_arc_reject_test(void) {
    static const char *bad[] = {
        "FEDRAT/MMPM,100\nGOTO/1,0,0\nCIRCLE/0,0,0,0,0,1,2\nGOTO/0,1,0\nEND-OF-PATH",
        "FEDRAT/100\nGOTO/0.1,0,0\nCIRCLE/0,0,0,0,0,1,0.1\nGOTO/0,0.089,0\nEND-OF-PATH",
        "FEDRAT/MMPM,100\nGOTO/1,0,0\nCIRCLE/0,0,0,1,0,0,1\nGOTO/0,1,0\nEND-OF-PATH",
        "RAPID\nGOTO/1,0,0\nCIRCLE/0,0,0,0,0,1,1\nGOTO/0,1,0\nEND-OF-PATH",
        "FEDRAT/MMPM,100\nGOTO/1,0,0\nCIRCLE/0,0,0,0,0,1,1\nEND-OF-PATH"
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; ++i) {
        NciOptions options = {{"100", "1500", "10"}, 0, NCI_SINGLE_FILE, 0, NULL};
        NciBuffers outputs = {0};
        CHECK(!nci_convert_v2(bad[i], strlen(bad[i]), &options, &outputs, &report, &error));
        CHECK(!outputs.items && !outputs.count && error.line > 0);
        nci_free_all(&outputs);
        nci_free_report(&report);
    }
    puts("PASS v2.7: arc radius, normal, feed and missing GOTO errors include line and no output");
}

static void motion_boundary_test(void) {
    const char cls[] = "FEDRAT/250\nGOTO/0,0,10\nGOTO/0,0,0\nGOTO/10,0,0\n"
        "RAPID\nFEDRAT/101\nPAINT/PATH\nGOTO/10,0,1\nFEDRAT/222\nGOTO/10,0,-2\nEND-OF-PATH";
    CHECK(nci_convert(cls, sizeof cls-1, &defaults, &out, &report, &error));
    CHECK(strstr(out.data, "1\r\n0 0. 0. 10. 250. 3300\r\n1\r\n0 0. 0. 0. 250. 0\r\n"
        "1\r\n0 10. 0. 0. 250. 3300\r\n0\r\n0 10. 0. 1. -2. 0\r\n1\r\n0 10. 0. -2. 250. 0\r\n"));
    CHECK(report.low_rapid && report.missing_retract && !strcmp(report.min_rapid_z,"1"));
    CHECK(wcsstr(report.text,L"快速移动直达低位") && wcsstr(report.text,L"末段无退刀"));
    CHECK(wcsstr(report.text,L"末段 Z -2 mm") && wcsstr(report.text,L"缺少 SPINDL"));
    nci_free(&out);
    nci_free_report(&report);
    const char limits[] = "TOOL PATH/Limits\nTLDATA/MILL,1000\nSPINDL/RPM,100000,CLW\nRAPID\nGOTO/1000000,0,5\n"
        "FEDRAT/100000\nCIRCLE/0,0,-1000000,0,0,1,1000000\nGOTO/0,-1000000,0\n"
        "RAPID\nGOTO/0,0,1.0001\nEND-OF-PATH";
    const NciParams upper = {"100000","100000","1000"};
    CHECK(nci_convert(limits, sizeof limits-1, &upper, &out, &report, &error));
    CHECK(!report.low_rapid && !report.missing_retract && !wcsstr(report.text,L"警告"));
    nci_free(&out);
    nci_free_report(&report);
    const char inside[] = "FEDRAT/1\nGOTO/600.01,0,1\nCIRCLE/0,0,0,0,0,1,600\n"
        "GOTO/0,599.99,1\nEND-OF-PATH";
    CHECK(nci_scan(inside, sizeof inside-1, &report, &error));
    CHECK(!report.rapid && !report.low_rapid && report.missing_retract);
    nci_free_report(&report);
    puts("PASS v2.7: first linear 3300, RAPID/FEDRAT sequence, Z warnings, inclusive range and radius boundaries");
}

static void modal_test(void) {
    const char src[] =
        "fedrat/100\ngoto/0,0,1\ngoto/0,0,0\nend-of-path\n"
        "tool path/Mixed_Case\nRaPiD\nFedrat/25\npaint/Mixed_Case\nfedrat/75\n"
        "goto/1,0,2\ngoto/1,0,1\ncircle/0,0,0,0,0,1,1\ngoto/0,-1,0\nend-of-path";
    NciOptions opts = {defaults, 0, NCI_SINGLE_FILE, 0, NULL};
    NciBuffers outputs = {0};
    CHECK(nci_scan(src, sizeof src - 1, &report, &error));
    CHECK(report.anonymous_operation && report.paint == 1 && report.operations == 2);
    CHECK(wcsstr(report.text, L"警告：工序 1 无 TOOL PATH 名称（匿名工序）"));
    CHECK(!wcsstr(report.text, L"工序 2 无 TOOL PATH"));
    CHECK(!strcmp(report.cls_feed_min, "75") && !strcmp(report.cls_feed_max, "100"));
    nci_free_report(&report);
    CHECK(nci_convert_v2(src, sizeof src - 1, &opts, &outputs, &report, &error));
    CHECK(report.anonymous_operation && wcsstr(report.text, L"v2.8.2") && wcsstr(report.text, L"匿名工序"));
    CHECK(strstr(outputs.items[0].data, "1\r\n0 0. 0. 1. 100. 3300\r\n1\r\n0 0. 0. 0. 100. 0\r\n"));
    CHECK(strstr(outputs.items[0].data, "0\r\n0 1. 0. 2. -2. 0\r\n1\r\n0 1. 0. 1. 75. 0\r\n"
                 "2\r\n0 0 0. -1. 0. 0. 0. -1. 75. 0\r\n"));
    nci_free_all(&outputs);
    nci_free_report(&report);
    puts("PASS v2.7 modal: first origin, pure Z, RAPID with new feed, anonymous warning, ASCII names");
}

static void geometry_test(void) {
    const char src[] =
        "FEDRAT/100\nGOTO/10,0,0\nCIRCLE/0,0,0,0,0,1,10\nGOTO/0,10,-9\n"
        "CIRCLE/0,0,0,0,0,-1,10\nGOTO/0.00,1e1,0\nEND-OF-PATH";
    CHECK(nci_convert(src, sizeof src-1, &defaults, &out, &report, &error));
    CHECK(report.arc == 4);
    CHECK(strstr(out.data,
        "2\r\n0 0 -10. 0. 0. 0. -6. -1. 250. 0\r\n2\r\n0 0 0. 10. 0. 0. -9. -1. 250. 0\r\n"
        "3\r\n0 0 0. -10. 0. 0. -4.5 -1. 250. 0\r\n3\r\n0 0 0. 10. 0. 0. 0. -1. 250. 0\r\n"));
    nci_free(&out);
    nci_free_report(&report);
    const char edge[] =
        "TLDATA/MILL,1e-4\nSPINDL/RPM,.0001,CLW\nFEDRAT/.0001\nGOTO/.0051,0,0\n"
        "CIRCLE/0,0,0,0,0,1,.005\nGOTO/0,-.0049,0\nGOTO/.101,0,0\n"
        "CIRCLE/0,0,0,0,0,1,.1\nGOTO/0,-.099,0\nEND-OF-PATH";
    const NciParams minimum = {"0.0001","0.0001","0.0001"};
    CHECK(nci_convert(edge, sizeof edge-1, &minimum, &out, &report, &error));
    CHECK(report.arc == 2 && !strcmp(report.rpm, "0.0001") && !strcmp(report.cls_rpm, report.rpm));
    CHECK(strstr(out.data, "0.0001 0.0001 0.0001 0.0001 1 2\r\n"));
    nci_free(&out);
    nci_free_report(&report);
    puts("PASS v2.7 geometry: 270 and 360 degree helices, inclusive radius and parameter bounds");
}

static void decimal_arc_test(void) {
    static const struct { const char *body, *first_arc; size_t arcs; } cases[] = {
        {"GOTO/.0001,0,0\nCIRCLE/0,0,0,0,0,1,.0001\nGOTO/0,.0001,-9",
         "2\r\n0 0 -0.0001 0. 0. 0. -6.", 2},
        {"GOTO/900001.00001,.0001,0\nCIRCLE/900000.00001,0,0,0,0,1,1.00005\n"
         "GOTO/900001.00011,.0001,0", "2\r\n0 0 900001.0001 0.0001 900000. 0. 0.", 1},
        {"GOTO/900001.01001,0,0\nCIRCLE/900000.00001,0,0,0,0,1,1\n"
         "GOTO/900000.00001,-1,0", "2\r\n0 0 900000. -1. 900000. 0. 0.", 1},
        {"GOTO/1,0,1\nCIRCLE/0,0,0,0,0,1,1\nGOTO/1,0,1.000099999999999999",
         "2\r\n0 0 -1. 0. 0. 0. 1.", 2},
        {"GOTO/10,0,10\nCIRCLE/0,0,0,0,0,1,10\nGOTO/0,10,10.000075",
         "2\r\n0 0 -10. 0. 0. 0. 10.0001", 2},
        {"GOTO/10,0,-10\nCIRCLE/0,0,0,0,0,-1,10\nGOTO/0,-10,-10.000075",
         "3\r\n0 0 -10. 0. 0. 0. -10.0001", 2},
        {"GOTO/5,0,1\nCIRCLE/0,0,0,0,0,1,5\nGOTO/3,4,1.00008524163823495667258",
         "2\r\n0 0 -5. 0. 0. 0. 1.", 2},
        {"GOTO/5,0,1\nCIRCLE/0,0,0,0,0,1,5\nGOTO/3,4,1.00008524163823495667259",
         "2\r\n0 0 -5. 0. 0. 0. 1.0001", 2},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
        char src[512], expected_arc[128];
        snprintf(src, sizeof src, "FEDRAT/250\n%s\nEND-OF-PATH", cases[i].body);
        snprintf(expected_arc, sizeof expected_arc, "%s -1. 250. 0\r\n", cases[i].first_arc);
        CHECK(nci_scan(src, strlen(src), &report, &error) && report.arc == cases[i].arcs);
        nci_free_report(&report);
        CHECK(nci_convert(src, strlen(src), &defaults, &out, &report, &error));
        const char *first = strstr(out.data, " 250. 3300\r\n");
        CHECK(first && report.arc == cases[i].arcs);
        CHECK(strstr(out.data, expected_arc) == first + strlen(" 250. 3300\r\n"));
        nci_free(&out);
        nci_free_report(&report);
    }
    puts("PASS H01 M02 L01: determinant -1, translated small arc, radius boundary, 360/270 and oblique Z rounding");
}

static void sweep_limit_test(void) {
    /* atan(.0001) / atan(y) crosses 1.01 and .99. The first four inputs
       straddle the limits by about 1e-25 in relative angle. */
    static const struct { const char *y; const wchar_t *failure; } cases[] = {
        {".00009900990098359605592339331468476199110744", L"超过 1%"},
        {".00009900990098359605592339333468476199110744", NULL},
        {".0001010101010169373907636773728107681242712", NULL},
        {".0001010101010169373907636773928107681242712", L"超过 1%"},
        {".00009901", NULL}, {".000099009", L"超过 1%"},
        {".00009900990098359605592339332468476199110743755334207740214709472458947471854",
         L"无法可靠判定"}
    };
    for (int split = 0; split <= 1; ++split) {
        for (size_t i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
            char src[256];
            snprintf(src, sizeof src, "FEDRAT/100\nGOTO/1,0,0\nCIRCLE/0,0,0,0,0,1,1\n"
                     "GOTO/%s%s,-2\nEND-OF-PATH", split ? "-1," : "1,-", cases[i].y);
            int ok = !cases[i].failure;
            CHECK(nci_scan(src, strlen(src), &report, &error) == ok);
            if (!ok) CHECK(error.line == 3 && wcsstr(error.message, cases[i].failure));
            nci_free_report(&report);
            CHECK(nci_convert(src, strlen(src), &defaults, &out, &report, &error) == ok);
            if (ok) CHECK(report.arc == 1u + split);
            else CHECK(!out.data && !out.size && error.line == 3 && wcsstr(error.message, cases[i].failure));
            nci_free(&out);
            nci_free_report(&report);
        }
    }
    puts("PASS L25-01: direct and split sweeps on both sides of 1%, uncertain angles rejected at CIRCLE");
}

static void tool_number_test(void) {
    const char src[] = "LOAD/TOOL,+002147483647.0,ADJUST,2.147483647e9\n"
                       "FEDRAT/50\nGOTO/1,0,0\nEND-OF-PATH";
    CHECK(nci_convert(src, sizeof src-1, &defaults, &out, &report, &error));
    CHECK(!report.load_adjust_mismatch && !strcmp(report.cls_tool, "2147483647"));
    CHECK(strstr(out.data, "1001\r\n0 100 2 2147483647 2147483647 2147483647 "));
    nci_free(&out);
    nci_free_report(&report);
    const char *bad[] = {"2147483648", "2.147483648e9", "9e308", "+90E+307", "1.5", "0", "-1"};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; ++i) {
        for (int adjust = 0; adjust <= 1; ++adjust) {
            char input[128];
            snprintf(input, sizeof input, "LOAD/TOOL,%s,ADJUST,%s\n%s",
                     adjust ? "1" : bad[i], adjust ? bad[i] : "1", minimal);
            CHECK(feclearexcept(FE_OVERFLOW) == 0);
            CHECK(!nci_scan(input, strlen(input), &report, &error));
            CHECK(error.line == 1 && !fetestexcept(FE_OVERFLOW));
            CHECK(!nci_convert(input, strlen(input), &defaults, &out, &report, &error));
            CHECK(!out.data && !out.size && error.line == 1 && !fetestexcept(FE_OVERFLOW));
        }
    }
    puts("PASS L25-02: TOOL and ADJUST canonical bounds, no FE_OVERFLOW in scan or conversion");
}

static void operation_state_test(void) {
    const char src[] =
        "MSYS/1e-6,0,0,1.000001,0,0,0,.999999,0\nFEDRAT/10\nGOTO/0,0,0\nEND-OF-PATH\n"
        "TOOL PATH/B\nMSYS/0,0,0,1,0,0,0,1,0\nFEDRAT/20\nGOTO/1,0,0,1e-6,0,1.000001\n"
        "CIRCLE/0,0,0,-1e-6,0,-.999999,1\nGOTO/0,1,0\nEND-OF-PATH";
    CHECK(nci_convert(src, sizeof src - 1, &defaults, &out, &report, &error));
    CHECK(report.operations == 2 && report.anonymous_operation && report.arc == 1);
    CHECK(wcsstr(report.text, L"警告：工序 1 无 TOOL PATH") && !wcsstr(report.text, L"工序 2 无 TOOL PATH"));
    CHECK(strstr(out.data, "3\r\n0 0 0. 1. 0. 0. 0. -1. 250. 0\r\n"));
    nci_free(&out);
    nci_free_report(&report);
    puts("PASS M03 L02: anonymous first path, fresh MSYS, inclusive decimal component limits");
}

static void format_test(void) {
    const char cls[] = "FEDRAT/MMPM,250\nGOTO/+100.00,-5.0000,-0.0000\n"
        "GOTO/10.5000,-0.000049,9.99995\nGOTO/-1.23455,.1234499,1.005e-2\n"
        "GOTO/-.00005,1e2,-99.99995\nEND-OF-PATH";
    const NciParams p = {" 2.5000005e2 ", "09000.000", "10.500049"};
    CHECK(nci_convert(cls, sizeof cls-1, &p, &out, &report, &error));
    CHECK(!strcmp(report.diameter, "10.5") && !strcmp(report.rpm, "9000"));
    CHECK(strstr(out.data,
        "1\r\n0 100. -5. 0. 250.0001 3300\r\n1\r\n0 10.5 0. 10. 250.0001 3300\r\n"
        "1\r\n0 -1.2346 0.1234 0.0101 250.0001 3300\r\n"
        "1\r\n0 -0.0001 100. -100. 250.0001 3300\r\n"));
    nci_free(&out);
    nci_free_report(&report);
    puts("PASS decimal rounding, carry, integer dot, trailing zeros and negative zero");
}

static void reject_test(void) {
    static const struct {const char *src; size_t line; const wchar_t *part;} bad[] = {
        {"\n$$ignore\nCIRCLE/1,2,3",3,L"CIRCLE"},
        {"FEDRAT/MMPM,100\nGOTO/1,2,3\nCOOLNT/ON",3,L"COOLNT"},
        {"YCLE/DRILL",1,L"YCLE"},{"CYCLE/DRILL",1,L"CYCLE"},
        {"SPINDL/9000",1,L"SPINDL"},{"LOAD/TOOL,4",1,L"LOAD"},
        {"FROM/0,0,0",1,L"FROM"},{"INDIRV/0,1,0",1,L"INDIRV"},
        {"TOOL PATH/A\nTOOL PATH/B",2,L"TOOL PATH"},
        {"TOOL PATH/ ,TOOL,10",1,L"TOOL PATH"},
        {"RAPID\nGOTO/1,2,3\nTOOL PATH/B",3,L"多刀"},
        {"TLDATA/MILL,0",1,L"TLDATA"},{"TLDATA/DRILL,5",1,L"TLDATA"},
        {"TLDATA/MILL,10\nTLDATA/MILL,10",2,L"TLDATA"},
        {"RAPID\nGOTO/1,2,3\nTLDATA/MILL,10",3,L"TLDATA"},
        {"MSYS/0,0,0,1,0,0,0,1,0\nMSYS/0,0,0,1,0,0,0,1,0",2,L"MSYS"},
        {"RAPID\nGOTO/1,2,3\nMSYS/0,0,0,1,0,0,0,1,0",3,L"MSYS"},
        {"$$\nMSYS/0,0,0,1,0,0,1,0,0",2,L"不支持坐标变换"},
        {"MSYS/0,0.00000101,0,1,0,0,0,1,0",1,L"MSYS"},
        {"MSYS/0,0,0,1,0,0,0,1,0,0",1,L"MSYS"},
        {"FEDRAT/IPM,10",1,L"IPM"},{"FEDRAT/IPM",1,L"IPM"},
        {"FEDRAT/0",1,L"FEDRAT"},{"FEDRAT/-5",1,L"FEDRAT"},{"FEDRAT/abc",1,L"FEDRAT"},
        {"FEDRAT/MMPM",1,L"FEDRAT"},{"FEDRAT/MMPM,",1,L"FEDRAT"},{"FEDRAT/MMPM,-2",1,L"FEDRAT"},
        {"FEDRAT/0.00001",1,L"FEDRAT"},{"FEDRAT/MMPM,0.00001",1,L"FEDRAT"},
        {"FEDRAT/100\nGOTO/1,2,3\nEND-OF-PATH\nTOOL PATH/B\nMSYS/1,0,0,1,0,0,0,1,0",5,L"MSYS"},
        {"FEDRAT/100\nGOTO/1,2,3\nEND-OF-PATH\nTOOL PATH/B\nGOTO/1,2,3",5,L"GOTO"},
        {"TLDATA/MILL,10,0,x",1,L"TLDATA"},
        {"SPINDL/RPM,1500,CW",1,L"SPINDL"},{"SPINDL/RPM,0,CLW",1,L"SPINDL"},
        {"FEDRAT/MMPM,0",1,L"FEDRAT"},{"FEDRAT/MMPM,2,3",1,L"FEDRAT"},
        {"GOTO/1,2,3",1,L"GOTO"},
        {"FEDRAT/MMPM,5\nRAPID\nGOTO/1,2,3\nGOTO/4,5,6",4,L"GOTO"},
        {"RAPID\nFEDRAT/MMPM,12\nRAPID\nGOTO/1,2,4",3,L"RAPID"},
        {"TOOL PATH/A\nSPINDL/RPM,1e-323,CLW",2,L"SPINDL"},
        {"TLDATA/MILL,.0000999999",1,L"TLDATA"},
        {"FEDRAT/.0000999999",1,L"FEDRAT"},
        {"fedrat/100\ngoto/0,0,1\ncoolnt/ON",3,L"coolnt"},
        {"spindl/RPM,10,clw",1,L"SPINDL"},
        {"FEDRAT/25\nGOTO/10,10.00004,0\nCIRCLE/0,0,0,0,0,1,14.1422\nGOTO/10.00004,10.000051,0",3,L"扫角"},
        {"FEDRAT/25\nGOTO/10,10.00004,0\nCIRCLE/0,0,0,0,0,1,14.1422\nGOTO/-10.00004,-10.000051,0",3,L"扫角"},
        {"FEDRAT/25\nGOTO/1,0,0\nCIRCLE/0,0,0,0,0,1,1\nGOTO/-1,.00001,0",3,L"退化"},
        {"FEDRAT/25\nGOTO/1,1,0\nCIRCLE/0,0,0,0,0,1,1.4142\nGOTO/1.00000000000000000001,1,0",3,L"零扫角"},
        {"FEDRAT/25\nGOTO/.0001,0,0\nCIRCLE/0,0,0,0,0,1,.0001\nGOTO/0,-.0101,0",3,L"半径"},
        {"FEDRAT/25\nGOTO/.00510001,0,0\nCIRCLE/0,0,0,0,0,1,.005\nGOTO/0,-.005,0",3,L"半径"},
        {"FEDRAT/25\nGOTO/.1,0,0\nCIRCLE/0,0,0,0,0,1,.1\nGOTO/0,-.09899999,0",3,L"半径"},
        {"RAPID\nFEDRAT/100001\nGOTO/1,2,3",2,L"FEDRAT"},
        {"PAINT\nFEDRAT/1\nGOTO/0,0,1\nEND-OF-PATH",1,L"PAINT"},
        {"SPINDL/RPM,1500,CLW\nSPINDL/RPM,1600,CLW",2,L"重复 SPINDL"},
        {"TOOL PATH/A\nSPINDL/RPM,1500,CCLW",2,L"CCLW"},
        {"FEDRAT/1\nGOTO/0,0,1\nGOTO/0,0,1",3,L"零长"},
        {"RAPID\nGOTO/0,0,1\nFEDRAT/1\nGOTO/0,0,1.00001",4,L"零长"},
        {"SPINDL/RPM,100000.00000001,CLW",1,L"SPINDL"},
        {"TLDATA/MILL,1000.00001",1,L"TLDATA"},
        {"TLDATA/MILL,0.00001",1,L"TLDATA"},
        {"TLDATA/MILL,10,1000001,75",1,L"TLDATA"},
        {"TLDATA/MILL,10,0,-1",1,L"TLDATA"},
        {"FEDRAT/100000.000001",1,L"FEDRAT"},
        {"RAPID\nGOTO/1,2,-1000000.000001",2,L"GOTO"},
        {"FEDRAT/25\nGOTO/1,0,1\nCIRCLE/0,0,-1000001,0,0,1,1",3,L"圆心"},
        {"FEDRAT/25\nGOTO/1,0,1\nCIRCLE/0,0,0,0,0,1,1000001",3,L"半径"},
        {"FEDRAT/25\nGOTO/1,0,1\nCIRCLE/0,0,0,0,0,1,1\nGOTO/1.001,0,1",3,L"零扫角"},
        {"FEDRAT/25\nGOTO/1,0,1\nCIRCLE/0,0,0,0,0,1,1\nGOTO/1,.00001,1",3,L"零扫角"},
        {"FEDRAT/25\nGOTO/.005,0,1\nCIRCLE/0,0,0,0,0,1,.005\nGOTO/0,0,1",3,L"圆心"},
        {"FEDRAT/25\nGOTO/600.01001,0,1\nCIRCLE/0,0,0,0,0,1,600\nGOTO/0,600,1",3,L"0.01"},
        {"FEDRAT/25\nGOTO/600,0,1\nCIRCLE/0,0,0,0,0,1,600\nGOTO/0,599.98999,1",3,L"0.01"},
        {"RAPID\nGOTO/1,2,3,0,1,0",2,L"五轴"},
        {"RAPID\nGOTO/1,2,3,0,0,1.0000011",2,L"五轴"},
        {"RAPID\nGOTO/1,2,3,0",2,L"GOTO"},
        {"RAPID\nGOTO/1,2,3,0,0,1,",2,L"GOTO"},
        {"RAPID\nGOTO/NaN,2,3",2,L"GOTO"},{"RAPID\nGOTO/1,2,inf",2,L"GOTO"},
        {"RAPID\nGOTO/1,,3",2,L"GOTO"},{"RAPID\nGOTO/1,2,3junk",2,L"GOTO"},
        {"RAPID\nGOTO/1,2,1e999",2,L"GOTO"},
        {"FEDRAT/25\nGOTO/900000.00005,1e-9,0\nCIRCLE/900000.0000499999,0,0,0,0,1,.0001\nGOTO/899999.9999,0,-1",3,L"径长"},
        {"FEDRAT/25\nGOTO/.00005,.0000499,0\nCIRCLE/.0000499,.0000499,0,0,0,-1,.0000001\nGOTO/.0000499,.00005,0",3,L"50%"},
        {"FEDRAT/25\nGOTO/1.010000000001,0,0\nCIRCLE/0,0,0,0,0,1,1\nGOTO/0,-1,0",3,L"半径"},
        {"FEDRAT/25\nGOTO/0,0,0,.0000010000009,0,1",2,L"五轴"},
        {"FEDRAT/25\nGOTO/1,0,0\nCIRCLE/0,0,0,0,0,-1.0000010000000000001,1",3,L"法向"},
        {"MSYS/0,0,0,1,0,0,0,.9999989999999999999,0",1,L"MSYS"},
        {"END-OF-PATH\nTOOL PATH/B\nFEDRAT/1\nGOTO/0,0,1\nEND-OF-PATH",1,L"END-OF-PATH"},
        {"MSYS/0,0,0,1,0,0,0,1,0\nEND-OF-PATH\nTOOL PATH/B\nMSYS/0,0,0,1,0,0,0,1,0",2,L"END-OF-PATH"},
        {"FEDRAT/1\nGOTO/0,0,0\nEND-OF-PATH\n$$\nPAINT/X",5,L"END-OF-PATH"},
        {"FEDRAT/1\nGOTO/0,0,0\nEND-OF-PATH\nEND-OF-PATH",4,L"END-OF-PATH"},
        {"FEDRAT/MMPM,1\nGOTO/1,2,3\n",3,L"END-OF-PATH"},
        {"END-OF-PATH",1,L"END-OF-PATH"},{"RAPID\nGOTO/1,2,3\nEND-OF-PATH",3,L"直线"},
        {"",1,L"END-OF-PATH"}
    };
    size_t cases = sizeof bad / sizeof bad[0];
    for (size_t i = 0; i < cases; ++i) {
        CHECK(!nci_convert(bad[i].src, strlen(bad[i].src), &defaults, &out, &report, &error));
        CHECK(!out.data && !out.size && error.line == bad[i].line);
        CHECK(wcsstr(error.message, bad[i].part));
        wchar_t line[32];
        swprintf(line, 32, L"第 %zu 行", bad[i].line);
        CHECK(wcsstr(error.message, line));
        CHECK(!nci_scan(bad[i].src, strlen(bad[i].src), &report, &error));
        CHECK(error.line == bad[i].line);
    }
    const char nul[] = "FEDRAT/MMPM,1\nGOTO/1,2,3\0X\nEND-OF-PATH";
    CHECK(!nci_convert(nul, sizeof nul-1, &defaults, &out, &report, &error));
    CHECK(!out.data && !out.size && error.line == 2);
    printf("PASS %zu invalid CLS cases: line numbers, names and no partial output\n", cases + 1);
}

static void param_test(void) {
    const char *bad[] = {NULL,"", " ", "-1", "-0.00", "0", "NaN", "+inf", "1e309", "100000.0000001", "1e-323", ".000099999999999999999999",
                         "1e", "10mm", "1,234", "0x20", ".","1.2.3"};
    size_t cases = 0;
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; ++i) {
        for (int j = 0; j < 3; ++j) {
            NciParams p = defaults;
            if (!j) p.feed = bad[i];
            if (j == 1) p.rpm = bad[i];
            if (j == 2) p.diameter = bad[i];
            CHECK(!nci_convert(minimal, strlen(minimal), &p, &out, &report, &error));
            CHECK(!out.data && !out.size && !error.line && *error.message);
            ++cases;
        }
    }
    NciParams tiny = {"0.00004999", "1", "1"};
    CHECK(!nci_convert(minimal, strlen(minimal), &tiny, &out, &report, &error));
    CHECK(!out.data && !out.size);
    printf("PASS %zu invalid parameter cases: no output\n", cases+1);
}

#ifdef TEST_ALLOC
/* Exercise each possible allocation failure with the linker's --wrap hooks. */
static size_t calls, live, fail_at;
void *__real_malloc(size_t n);
void *__real_realloc(void *p, size_t n);
void __real_free(void *p);
void *__wrap_malloc(size_t n) {
    if (++calls == fail_at) return NULL;
    void *p = __real_malloc(n);
    if (p) ++live;
    return p;
}
void *__wrap_realloc(void *p, size_t n) {
    if (++calls == fail_at) return NULL;
    int fresh = !p;
    void *result = __real_realloc(p, n);
    if (result && fresh) ++live;
    return result;
}
void __wrap_free(void *p) {
    if (p) { CHECK(live); --live; }
    __real_free(p);
}
static void allocation_test(int merge) {
    CHECK(!live);
    char many[8192] = "FEDRAT/MMPM,25\n";
    for (int i = 0; i < 600; ++i) strcat(many, i % 2 ? "GOTO/1,2,4\n" : "GOTO/1,2,3\n");
    strcat(many, "END-OF-PATH");
    if (merge) strcat(many, "\nTOOL PATH/B\nFEDRAT/25\nGOTO/0,0,1\nEND-OF-PATH");
    calls = 0;
    CHECK(nci_convert(many, strlen(many), &defaults, &out, &report, &error));
    CHECK(out.size > 8192 && report.linear == 600u + merge && live == 2);
    nci_free(&out);
    nci_free_report(&report);
    size_t total = calls;
    CHECK(total >= 5 && !live);
    for (fail_at = 1; fail_at <= total; ++fail_at) {
        calls = 0;
        CHECK(!nci_convert(many, strlen(many), &defaults, &out, &report, &error));
        CHECK(!out.data && !out.size && !live && *error.message);
    }
    fail_at = 0;
    printf("PASS %zu allocation failures (%s), 0 live core allocations\n",
           total, merge ? "merged" : "single operation");
}
#endif

int main(void) {
    straight_test();
    motion_test();
    format_test();
    v2_fedrat_form_test();
    nx_operations_test();
    tool_change_test();
    tool_override_test();
    v2_arc_operation_test();
    arc_direction_and_split_test();
    v2_arc_reject_test();
    motion_boundary_test();
    modal_test();
    geometry_test();
    decimal_arc_test();
    sweep_limit_test();
    tool_number_test();
    operation_state_test();
    reject_test();
    param_test();
#ifdef TEST_ALLOC
    allocation_test(0);
    allocation_test(1);
#endif
    puts("ALL CORE TESTS PASSED");
    return 0;
}
