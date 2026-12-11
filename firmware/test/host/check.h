// A very small test framework for the host tests: TEST(name) { CHECK(x); CHECK_EQ(a, b); CHECK_NEAR(a, b, tol); }
// Each test file registers its tests; main.cpp runs them all (or those whose name contains argv[1]).
#pragma once

#include <cmath>
#include <cstdio>
#include <sstream>
#include <string>
#include <vector>

namespace check {

struct Test {
    const char* name;
    void (*fn)();
};

std::vector<Test>& registry();
void fail(const char* file, int line, const std::string& msg);

struct Reg {
    Reg(const char* n, void (*f)()) { registry().push_back({n, f}); }
};

template <typename T>
std::string show(const T& v) {
    std::ostringstream o;
    o << v;
    return o.str();
}
inline std::string show(const std::string& v) { return "\"" + v + "\""; }
inline std::string show(const char* v) { return v ? "\"" + std::string(v) + "\"" : "null"; }
inline std::string show(bool v) { return v ? "true" : "false"; }
inline std::string show(unsigned char v) { return std::to_string(static_cast<int>(v)); }

}  // namespace check

#define TEST(name)                                     \
    static void test_##name();                         \
    static check::Reg reg_##name(#name, test_##name);  \
    static void test_##name()

#define CHECK(x)                                                     \
    do {                                                             \
        if (!(x)) check::fail(__FILE__, __LINE__, "CHECK(" #x ")"); \
    } while (0)

#define CHECK_EQ(a, b)                                                                                       \
    do {                                                                                                     \
        const auto& va_ = (a);                                                                               \
        const auto& vb_ = (b);                                                                               \
        if (!(va_ == vb_))                                                                                   \
            check::fail(__FILE__, __LINE__,                                                                  \
                        std::string(#a " == " #b ": ") + check::show(va_) + " != " + check::show(vb_));      \
    } while (0)

#define CHECK_NEAR(a, b, tol)                                                                                \
    do {                                                                                                     \
        const double va_ = (a), vb_ = (b);                                                                   \
        if (!(std::fabs(va_ - vb_) <= (tol)))                                                                \
            check::fail(__FILE__, __LINE__,                                                                  \
                        std::string(#a " ~ " #b ": ") + std::to_string(va_) + " vs " + std::to_string(vb_)); \
    } while (0)
