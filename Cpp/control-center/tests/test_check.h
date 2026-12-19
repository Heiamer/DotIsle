#pragma once

#include <cstdlib>
#include <iostream>

#define CC_CHECK(expr)                                                                                                 \
    do {                                                                                                               \
        if (!(expr)) {                                                                                                 \
            std::cerr << "CHECK FAILED at " << __FILE__ << ":" << __LINE__ << ": " << #expr << "\n";                   \
            std::exit(1);                                                                                              \
        }                                                                                                              \
    } while (false)
