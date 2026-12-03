// Dependency-free micro test framework.
#pragma once
#include <cstdio>
#include <iostream>

static int g_fail = 0, g_ok = 0;
#define CHECK(c) do { if (c) ++g_ok; else { ++g_fail; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
#define CHECK_EQ(a, b) do { auto _a = (a); auto _b = (b); if (_a == _b) ++g_ok; else { ++g_fail; \
    std::cout << "FAIL " << __FILE__ << ":" << __LINE__ << ": " #a " = " << +_a << ", expected " << +_b << "\n"; } } while (0)
static int report(const char *name)
{
    std::printf("%s: %d OK, %d failure(s)\n", name, g_ok, g_fail);
    return g_fail ? 1 : 0;
}
