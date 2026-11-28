#include "TestHarness.h"

#include <cstring>

int main (int argc, char** argv)
{
    auto& tests = vctest::registry();

    if (argc > 1 && std::strcmp (argv[1], "--list") == 0)
    {
        for (auto& t : tests)
            std::printf ("%s\n", t.name);
        return 0;
    }

    const char* filter = argc > 1 ? argv[1] : nullptr;
    int ran = 0;

    for (auto& t : tests)
    {
        if (filter != nullptr && std::strcmp (filter, t.name) != 0)
            continue;

        const int before = vctest::failureCount();
        std::printf ("[ RUN  ] %s\n", t.name);
        t.fn();
        std::printf ("%s %s\n", vctest::failureCount() == before ? "[  OK  ]" : "[ FAIL ]", t.name);
        ++ran;
    }

    if (ran == 0)
    {
        std::printf ("No test matched '%s'\n", filter != nullptr ? filter : "");
        return 2;
    }

    std::printf ("%d test(s), %d failure(s)\n", ran, vctest::failureCount());
    return vctest::failureCount() == 0 ? 0 : 1;
}
