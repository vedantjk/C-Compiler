#pragma once

#include <cstdlib>
#include <iostream>

// Active in all build configurations (including Release / -DNDEBUG), unlike
// standard assert(). Fails immediately with file:line and expression text.
#define CC_CHECK(cond)                                                                             \
    do                                                                                             \
    {                                                                                              \
        if (!(cond))                                                                               \
        {                                                                                          \
            std::cerr << __FILE__ << ':' << __LINE__ << ": check failed: " << #cond << '\n';       \
            std::exit(1);                                                                          \
        }                                                                                          \
    } while (false)
