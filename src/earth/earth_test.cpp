#include "earth.hpp"

#include <chrono>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

void check(double value, double expected, double tolerance, const char* name) {
    std::cout << name << " = " << value << " m\n";
    if (!std::isfinite(value) || std::abs(value - expected) > tolerance) {
        throw std::runtime_error(std::string("Unexpected elevation for ") + name);
    }
}

void benchmark(mk::Earth& earth, const char* name, double lat, double lon,
               int side, double stepDegrees) {
    const auto start = std::chrono::steady_clock::now();
    double sum = 0.0;
    for (int row = 0; row < side; ++row) {
        for (int column = 0; column < side; ++column) {
            sum += earth.height(lat + row * stepDegrees, lon + column * stepDegrees);
        }
    }
    const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - start;
    std::cout << name << ": " << side * side << " samples in "
              << elapsed.count() << " s, checksum " << sum << '\n';
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 3) {
        std::cerr << "Usage: earth-test COP30_hh.vrt GEBCO_2024.nc\n";
        return 2;
    }
    try {
        const auto start = std::chrono::steady_clock::now();
        mk::Earth earth(argv[1], argv[2]);
        const std::chrono::duration<double> opened = std::chrono::steady_clock::now() - start;
        std::cout << "Opened in " << opened.count() << " s\n";

        // Baselines independently sampled with gdallocationinfo -r bilinear.
        check(earth.height(52.2297, 21.0122), 114.657313, 0.05, "Warsaw");
        check(earth.height(27.9881, 86.9250), 8720.443444, 5.0, "Mount Everest");
        check(earth.height(20.0, -158.0), -3019.5, 1.0, "Pacific Ocean");
        check(earth.height(89.9, 0.0), -4234.25, 1.0, "Polar fallback");
        check(earth.height(0.0, 180.0), earth.height(0.0, -180.0), 1e-8, "Antimeridian");
        check(earth.height(0.0, 180.0 - 1e-7), earth.height(0.0, -180.0 + 1e-7),
              0.05, "Antimeridian continuity");
        check(earth.height(52.2297, 381.0122), earth.height(52.2297, 21.0122),
              1e-8, "Longitude wrapping");

        bool rejected = false;
        try {
            earth.height(91.0, 0.0);
        } catch (const std::invalid_argument&) {
            rejected = true;
        }
        if (!rejected) {
            throw std::runtime_error("Expected invalid latitude to be rejected");
        }

        benchmark(earth, "Warsaw 1 m latitude step", 52.23, 21.01, 1024, 0.000009);
        benchmark(earth, "Pacific 1 m latitude step", 20.25, -158.5, 1024, 0.000009);
        benchmark(earth, "Warsaw ~11 km latitude span", 52.225, 21.005, 256, 0.0004);
        benchmark(earth, "Pacific ~11 km latitude span", 20.0, -158.0, 256, 0.0004);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
