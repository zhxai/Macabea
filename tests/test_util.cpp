#include "test_util.h"

#include <cstdlib>

namespace testutil {
int g_checks = 0;
int g_failures = 0;
void fail(const char* file, int line, const std::string& what) {
    ++g_failures;
    std::fprintf(stderr, "FAIL %s:%d: %s\n", file, line, what.c_str());
}
}  // namespace testutil
