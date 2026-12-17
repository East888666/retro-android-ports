#include "kmsg_parser.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string>

static bool parse(const std::string& s, jason_kmsg::Record* record, char* storage)
{
    assert(s.size() < 8192);
    memcpy(storage, s.data(), s.size());
    return jason_kmsg::parse(storage, s.size(), record);
}

int main()
{
    char storage[8193];
    jason_kmsg::Record r;
    assert(parse("14,52,123456,-;WifiHW[42]: loaded\n DEVICE=+wlan\n", &r, storage));
    assert(r.priority == 4 && r.pid == 42 && r.usec == 123456);
    assert(!strcmp(r.tag, "WifiHW") && !strcmp(r.message, "loaded"));
    assert(parse("11,0,0,-,future=value;wpa[2147483647]: a\\x0ab\\x5cc\n", &r, storage));
    assert(r.pid == 2147483647 && r.priority == 6 && !strcmp(r.message, "a\nb\\c"));
    assert(parse("15,18446744073709551615,9223372036854775807,-;T[1]: \n", &r, storage));
    assert(r.priority == 3 && !*r.message);
    assert(parse("10,1,0,-;T[1]: fatal", &r, storage) && r.priority == 7);
    const char* bad[] = {
        "", "14,1,3;T[1]: hi", "14,1,3,;T[1]: hi", "x,1,3,-;T[1]: hi",
        "14,x,3,-;T[1]: hi", "14,1,-3,-;T[1]: hi", "192,1,3,-;T[1]: hi",
        "6,1,3,-;T[1]: kernel", "22,1,3,-;T[1]: another facility",
        "14,18446744073709551616,3,-;T[1]: hi",
        "14,1,9223372036854775808,-;T[1]: hi", "14,1,3,-;T[2147483648]: hi",
        "14,1,3,-;T[-1]: hi", "14,1,3,-;T[0]: hi", "14,1,3,-;T[+1]: hi",
        "14,1,3,-;[1]: hi", "14,1,3,-;T[1] hi", "14,1,3,-;T[a]: hi",
        "14,1,3,-;T\\x0aX[1]: hi", "14,1,3,-;T[1]: a\\x00b"
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i)
        assert(!parse(bad[i], &r, storage));
    std::string nul("14,1,3,-;T[1]: a\0b", 18);
    assert(!parse(nul, &r, storage));
    assert(parse("14,1,3,-;T[1]: " + std::string(7000, 'x'), &r, storage));
    assert(strlen(r.message) == 7000);
    // Exercise bounds and malformed/escaped inputs under ASan/UBSan.
    srand(1);
    for (int i = 0; i < 20000; ++i) {
        std::string s;
        size_t len = rand() % 200;
        for (size_t j = 0; j < len; ++j) s += static_cast<char>(rand() % 128);
        parse(s, &r, storage);
    }
    puts("PASS parser fixtures + 20000 malformed records");
}
