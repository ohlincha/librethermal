#pragma once
// Noise for simulated data and tests that is the same on every compiler: std::mt19937 is, the standard library's distributions
// are not (a test passed on Linux and failed on Windows and macOS because of it).
#include <algorithm>
#include <cmath>
#include <random>

namespace thermal {

struct Normal {
    double mean = 0, sd = 1;
    double operator()(std::mt19937 &rng) const {   // Box-Muller
        const double u = (double(rng()) + 1) / 4294967297.0, v = double(rng()) / 4294967296.0;
        return mean + sd * std::sqrt(-2 * std::log(u)) * std::cos(2 * 3.14159265358979 * v);
    }
};
inline double countsOf(double expected, std::mt19937 &rng) {   // counting noise, for more than about ten counts
    return std::max(0.0, std::round(expected + std::sqrt(expected) * Normal()(rng)));
}

}  // namespace thermal
