// Runs every registered test, or only those whose name contains the first argument.
#include <cstring>

#include "check.h"

namespace check {

namespace {
int g_failures = 0;
const char* g_current = "";
}  // namespace

std::vector<Test>& registry() {
    static std::vector<Test> r;
    return r;
}

void fail(const char* file, int line, const std::string& msg) {
    ++g_failures;
    const char* base = std::strrchr(file, '/');
    const char* base2 = std::strrchr(file, '\\');
    if (base2 > base) base = base2;
    std::printf("  FAIL %s (%s:%d): %s\n", g_current, base ? base + 1 : file, line, msg.c_str());
}

}  // namespace check

int main(int argc, char** argv) {
    int run = 0, failed_tests = 0;
    for (const auto& t : check::registry()) {
        if (argc > 1 && !std::strstr(t.name, argv[1])) continue;
        check::g_current = t.name;
        const int before = check::g_failures;
        t.fn();
        ++run;
        if (check::g_failures != before) ++failed_tests;
    }
    std::printf("%d tests, %d failed (%d checks failed)\n", run, failed_tests, check::g_failures);
    return failed_tests ? 1 : 0;
}
