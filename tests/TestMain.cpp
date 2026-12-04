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

    // Arguments: test names to run (any number; none = all).
    const char* filter = argc > 1 ? argv[1] : nullptr;
    auto wanted = [argc, argv] (const char* name)
    {
        if (argc <= 1)
            return true;
        for (int a = 1; a < argc; ++a)
            if (std::strcmp (argv[a], name) == 0)
                return true;
        return false;
    };
    int ran = 0;

    for (auto& t : tests)
    {
        if (! wanted (t.name))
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
