#pragma once

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

namespace test {

struct TestCase {
    std::string name;
    std::function<void()> fn;
};

inline std::vector<TestCase>& get_tests() {
    static std::vector<TestCase> tests;
    return tests;
}

inline int& fail_count() {
    static int c = 0;
    return c;
}

struct Registrator {
    Registrator(const char* name, std::function<void()> fn) {
        get_tests().push_back({std::string(name), std::move(fn)});
    }
};

#define TEST(name) \
    static void test_##name(); \
    static ::test::Registrator reg_##name(#name, test_##name); \
    static void test_##name()

#define ASSERT_TRUE(expr) \
    do { if (!(expr)) { \
        std::printf("  FAIL: %s:%d: %s\n", __FILE__, __LINE__, #expr); \
        ::test::fail_count()++; return; \
    } } while(0)

#define ASSERT_FALSE(expr) ASSERT_TRUE(!(expr))

#define ASSERT_EQ(a, b) \
    do { if ((a) != (b)) { \
        std::printf("  FAIL: %s:%d: %s != %s\n", __FILE__, __LINE__, #a, #b); \
        ::test::fail_count()++; return; \
    } } while(0)

#define ASSERT_NE(a, b) \
    do { if ((a) == (b)) { \
        std::printf("  FAIL: %s:%d: %s == %s (expected !=)\n", __FILE__, __LINE__, #a, #b); \
        ::test::fail_count()++; return; \
    } } while(0)

#define ASSERT_GT(a, b) \
    do { if (!((a) > (b))) { \
        std::printf("  FAIL: %s:%d: %s > %s\n", __FILE__, __LINE__, #a, #b); \
        ::test::fail_count()++; return; \
    } } while(0)

#define ASSERT_GE(a, b) \
    do { if (!((a) >= (b))) { \
        std::printf("  FAIL: %s:%d: %s >= %s\n", __FILE__, __LINE__, #a, #b); \
        ::test::fail_count()++; return; \
    } } while(0)

#define ASSERT_LT(a, b) \
    do { if (!((a) < (b))) { \
        std::printf("  FAIL: %s:%d: %s < %s\n", __FILE__, __LINE__, #a, #b); \
        ::test::fail_count()++; return; \
    } } while(0)

#define ASSERT_LE(a, b) \
    do { if (!((a) <= (b))) { \
        std::printf("  FAIL: %s:%d: %s <= %s\n", __FILE__, __LINE__, #a, #b); \
        ::test::fail_count()++; return; \
    } } while(0)

#define ASSERT_NEAR(a, b, eps) \
    do { if (std::fabs((a) - (b)) > (eps)) { \
        std::printf("  FAIL: %s:%d: |%s - %s| = %.6f > %.6f\n", \
            __FILE__, __LINE__, #a, #b, std::fabs(double(a)-(b)), double(eps)); \
        ::test::fail_count()++; return; \
    } } while(0)

inline int run_all() {
    int total = 0;
    for (auto& tc : get_tests()) {
        std::printf("[ RUN  ] %s\n", tc.name.c_str());
        int prev_fail = fail_count();
        try {
            tc.fn();
        } catch (const std::exception& e) {
            std::printf("  EXCEPTION: %s\n", e.what());
            fail_count()++;
        } catch (...) {
            std::printf("  UNKNOWN EXCEPTION\n");
            fail_count()++;
        }
        int local_fail = fail_count() - prev_fail;
        if (local_fail == 0) {
            std::printf("[ PASS ] %s\n", tc.name.c_str());
        } else {
            std::printf("[ FAIL ] %s (%d assertions failed)\n", tc.name.c_str(), local_fail);
        }
        total++;
    }
    std::printf("\n========== %d tests ran, %d passed, %d failed ==========\n",
        total, total - fail_count(), fail_count());
    return fail_count() > 0 ? 1 : 0;
}

}
