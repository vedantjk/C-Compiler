#pragma once

namespace cc::tacky
{

// Which TACKY optimization passes are enabled. --optimize / -O turns on all
// four; each pass also has its own flag so they can be exercised in isolation.
//
// This is deliberately a tiny standalone header: both the TACKY pipeline
// (Pass.h) and the command-line driver (driver/DriverOptions.h) need it, and
// keeping it free of compiler internals lets the driver tests link the
// option parsing without pulling in any of TACKY.
struct OptimizationFlags
{
    bool foldConstants = false;
    bool eliminateUnreachableCode = false;
    bool propagateCopies = false;
    bool eliminateDeadStores = false;

    bool any() const
    {
        return foldConstants || eliminateUnreachableCode || propagateCopies || eliminateDeadStores;
    }
};

} // namespace cc::tacky
