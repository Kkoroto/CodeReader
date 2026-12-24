#include "poc_core.h"

#include <iostream>

int main() {
    auto report = codereader::poc::RunAllPoc04Tests("/vol2/1000/code/Antigravity/CodeReader/poc/build_host/scratch_test");
    std::cout << report.report_text << std::endl;
    if (!report.all_passed) {
        std::cerr << "POC-04 Host Verification FAILED!" << std::endl;
        return 1;
    }
    std::cout << "ALL POC-04 HOST VERIFICATION TESTS PASSED (100%)!" << std::endl;
    return 0;
}
