#include "test_harness.h"

int main() {
    struct Case {
        const char* name;
        bool (*fn)();
    };
    const Case cases[] = {
        {"test_crypto", TestCrypto},
        {"test_protocol", TestProtocol},
        {"test_layout", TestLayout},
        {"test_file_transfer", TestFileTransfer},
        {"test_mesh_loopback", TestMeshLoopback},
    };

    int failed = 0;
    for (const auto& c : cases) {
        std::printf("Running %s...\n", c.name);
        if (c.fn()) {
            std::printf("  PASS: %s\n", c.name);
        } else {
            std::printf("  FAIL: %s\n", c.name);
            ++failed;
        }
    }

    if (failed > 0) {
        std::fprintf(stderr, "\n%d test suite(s) failed.\n", failed);
        return 1;
    }
    std::printf("\nAll %zu test suites passed.\n", sizeof(cases) / sizeof(cases[0]));
    return 0;
}
