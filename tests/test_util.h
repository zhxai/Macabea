#pragma once

#include <cstdio>
#include <string>

namespace testutil {
extern int g_checks;
extern int g_failures;
void fail(const char* file, int line, const std::string& what);
inline void check(bool ok, const char* file, int line, const char* expr) {
    ++g_checks;
    if (!ok) fail(file, line, expr);
}
}  // namespace testutil

#define T_CHECK(cond) ::testutil::check((cond), __FILE__, __LINE__, #cond)

#define T_EQ(a, b)                                                                    \
    do {                                                                              \
        ++::testutil::g_checks;                                                       \
        auto&& t_a = (a);                                                             \
        auto&& t_b = (b);                                                             \
        if (!(t_a == t_b)) {                                                          \
            ::testutil::fail(__FILE__, __LINE__, std::string(#a " == " #b));          \
        }                                                                             \
    } while (0)

#define T_NE(a, b)                                                                    \
    do {                                                                              \
        ++::testutil::g_checks;                                                       \
        auto&& t_a = (a);                                                             \
        auto&& t_b = (b);                                                             \
        if (t_a == t_b) {                                                             \
            ::testutil::fail(__FILE__, __LINE__, std::string(#a " != " #b));          \
        }                                                                             \
    } while (0)

#define T_TRUE(x) T_CHECK((x))
#define T_FALSE(x) T_CHECK(!(x))
