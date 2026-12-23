#pragma once

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#define CHECK(cond)                                                                  \
    do {                                                                             \
        if (!(cond)) {                                                               \
            std::fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, #cond);   \
            return false;                                                            \
        }                                                                            \
    } while (0)

#define CHECK_EQ(a, b) CHECK((a) == (b))

bool TestCrypto();
bool TestProtocol();
bool TestLayout();
bool TestFileTransfer();
bool TestMeshLoopback();
