/* Host-only tests for the real logdw and read-only MSM IPC parsers. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "logd_packet.h"

int jason_ipc_storage_table(FILE *table);

static int table_result(const char *text)
{
    FILE *f = tmpfile();
    int result;
    assert(f);
    assert(fwrite(text, 1, strlen(text), f) == strlen(text));
    rewind(f);
    result = jason_ipc_storage_table(f);
    fclose(f);
    return result;
}

int main(void)
{
    const unsigned char good[] = {
        0, 42, 0, 1, 0, 0, 0, 2, 0, 0, 0, 4,
        't', 'a', 'g', 0, 'm', 's', 'g', 0
    };
    unsigned char buffer[4096];
    struct jason_log_packet p;
    size_t i;
    uint32_t seed = 0x12345678;
    assert(!jason_log_parse(good, sizeof(good), &p));
    assert(p.tid == 42 && p.seconds == 1 && p.nanoseconds == 2);
    assert(p.priority == 4 && !strcmp(p.tag, "tag") && !strcmp(p.message, "msg"));
    for (i = 0; i < sizeof(good); ++i) assert(jason_log_parse(good, i, &p));
    memcpy(buffer, good, sizeof(good));
    for (i = 0; i < 8; ++i) {
        buffer[0] = i;
        assert((jason_log_parse(buffer, sizeof(good), &p) == 0)
                == (i == 0 || i == 1 || i == 3 || i == 4));
    }
    memcpy(buffer, good, sizeof(good)); buffer[11] = 1;
    assert(jason_log_parse(buffer, sizeof(good), &p));
    memcpy(buffer, good, sizeof(good)); memset(buffer + 7, 255, 4);
    assert(jason_log_parse(buffer, sizeof(good), &p));
    memcpy(buffer, good, sizeof(good)); buffer[17] = 0;
    assert(jason_log_parse(buffer, sizeof(good), &p));
    memcpy(buffer, good, sizeof(good)); buffer[12] = 0;
    assert(jason_log_parse(buffer, sizeof(good), &p));
    memcpy(buffer, good, sizeof(good)); memset(buffer + 12, 't', 128);
    buffer[140] = 0; buffer[141] = 'm'; buffer[142] = 0;
    assert(jason_log_parse(buffer, 143, &p));
    assert(jason_log_parse(buffer, 4080, &p));
    for (i = 0; i < 20000; ++i) {
        size_t n, j;
        seed = seed * 1664525U + 1013904223U;
        n = seed % sizeof(buffer);
        for (j = 0; j < n; ++j) {
            seed = seed * 1664525U + 1013904223U;
            buffer[j] = seed >> 24;
        }
        (void)jason_log_parse(buffer, n, &p);
    }
    assert(!table_result("Service    |Instance   |Node_id    |Port_id    |\n"
                         "------------------------------------------------------------\n"
                         "0x0000000e |0x00000001 |0x00000001 |0x00000021 |\n"
                         "0x00001000 |0x00000001 |0x00000001 |0x00000022 |\n"
                         "0x00000040 |0x00000101 |0x00000001 |0x00000023 |\n"));
    assert(table_result("0xe |0x1 |0x1 |0x21 |\n0x1000 |0x1 |0x1 |0x22 |\n"));
    assert(table_result("0xe |0x1 |0x0 |0x21 |\n0x1000 |0x1 |0x0 |0x22 |\n0x40 |0x101 |0x0 |0x23 |\n"));
    assert(table_result("0xe |0x1 |0x1 |0x0 |\n0x1000 |0x1 |0x1 |0x22 |\n0x40 |0x101 |0x1 |0x23 |\n"));
    assert(table_result("0xe |0x2 |0x1 |0x21 |\n0x1000 |0x1 |0x1 |0x22 |\n0x40 |0x101 |0x1 |0x23 |\n"));
    assert(table_result("0xe |0x1 |0x1 |0x21 |\n0x1000 |0x1 |0x1 |0x22 |\n0x40 |0x1 |0x1 |0x23 |\n"));
    assert(table_result("0xe |0x1 |0x1 |0x21 |\n0x1000 |0x1 |0x1 |0x22 |\n0x40 |0x101 |0x1 |0x23\n"));
    assert(table_result("0xe |0x1 |0x1 |0x21 |\n0x1000 |0x1 |0x1 |0x22 |\n0x40 |0x101 |0x1 |0x23 |garbage\n"));
    assert(table_result(""));
    puts("PASS real logdw parser and no-vote MSM IPC registry parser");
    return 0;
}
