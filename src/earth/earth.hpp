#pragma once

#include <memory>
#include <string>

namespace mk {

// Signed elevation in metres from the local Copernicus and GEBCO grids.
// Access each instance from one sampling thread at a time.
class Earth {
public:
    Earth(std::string copVrt, std::string gebcoNc);
    ~Earth();

    // Arguments are WGS 84 degrees. Longitude wraps around the antimeridian.
    // Throws if coordinates are invalid or the source data cannot be read.
    double height(double latDegrees, double lonDegrees);

private:
    struct Sources;
    std::unique_ptr<Sources> sources_;
};

} // namespace mk
