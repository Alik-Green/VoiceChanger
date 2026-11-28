#pragma once

// Minimal dependency-free test harness. Each TEST registers itself; the test
// executable runs one named test (CTest registers each separately) or all.

#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace vctest {

struct TestCase
{
    const char* name;
    std::function<void()> fn;
};

inline std::vector<TestCase>& registry()
{
    static std::vector<TestCase> tests;
    return tests;
}

inline int& failureCount()
{
    static int failures = 0;
    return failures;
}

struct Registrar
{
    Registrar (const char* name, std::function<void()> fn) { registry().push_back ({ name, std::move (fn) }); }
};

inline void reportFailure (const char* file, int line, const std::string& what)
{
    ++failureCount();
    std::printf ("    FAILED %s:%d: %s\n", file, line, what.c_str());
}

} // namespace vctest

#define VC_CONCAT_INNER(a, b) a##b
#define VC_CONCAT(a, b) VC_CONCAT_INNER (a, b)

#define TEST(name)                                                                    \
    static void VC_CONCAT (test_fn_, name)();                                         \
    static ::vctest::Registrar VC_CONCAT (test_reg_, name) (#name, &VC_CONCAT (test_fn_, name)); \
    static void VC_CONCAT (test_fn_, name)()

#define CHECK(cond)                                                                   \
    do { if (! (cond)) ::vctest::reportFailure (__FILE__, __LINE__, #cond); } while (0)

#define CHECK_EQ(a, b)                                                                \
    do {                                                                              \
        const auto vc_a_ = (a); const auto vc_b_ = (b);                               \
        if (! (vc_a_ == vc_b_))                                                       \
            ::vctest::reportFailure (__FILE__, __LINE__, std::string (#a " == " #b " (") \
                + std::to_string (vc_a_) + " vs " + std::to_string (vc_b_) + ")");     \
    } while (0)

#define CHECK_NEAR(a, b, tol)                                                         \
    do {                                                                              \
        const double vc_a_ = (double) (a); const double vc_b_ = (double) (b);         \
        if (! (std::abs (vc_a_ - vc_b_) <= (double) (tol)))                           \
            ::vctest::reportFailure (__FILE__, __LINE__, std::string (#a " ~= " #b " (") \
                + std::to_string (vc_a_) + " vs " + std::to_string (vc_b_) + ")");     \
    } while (0)
