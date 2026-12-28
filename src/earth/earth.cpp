#include "earth.hpp"

#include <gdal_priv.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <mutex>
#include <stdexcept>

namespace mk {
namespace {

// Both rasters are accessed in small neighborhoods. Keep a fixed-size cache
// of read windows, with an extra row and column for bilinear interpolation.
constexpr int blockSize = 32;
constexpr std::size_t cacheSize = 256;
constexpr float missing = std::numeric_limits<float>::quiet_NaN();

struct Block {
    std::array<float, (blockSize + 1) * (blockSize + 1)> pixels;
    int x = -1;
    int y = -1;

    float at(int column, int row) const {
        return pixels[row * (blockSize + 1) + column];
    }
};

struct CloseDataset {
    void operator()(GDALDataset* dataset) const { GDALClose(dataset); }
};

GDALDataset* openRaster(const std::string& path, bool global) {
    const char* const vrtOptions[] = {"NUM_THREADS=1", nullptr};
    const char* const vrtDrivers[] = {"VRT", nullptr};
    const char* const netCdfDrivers[] = {"netCDF", nullptr};
    return static_cast<GDALDataset*>(
        GDALOpenEx(path.c_str(), GDAL_OF_RASTER | GDAL_OF_READONLY,
                   global ? netCdfDrivers : vrtDrivers,
                   global ? nullptr : vrtOptions, nullptr));
}

class Raster {
public:
    Raster(const std::string& path, bool global)
        : dataset_(openRaster(path, global)), path_(path), global_(global) {
        if (!dataset_ || dataset_->GetRasterCount() != 1) {
            throw std::runtime_error("Cannot open single-band Earth raster: " + path);
        }

        const auto* crs = dataset_->GetSpatialRef();
        if (!crs || !crs->IsGeographic() ||
            std::abs(crs->GetAngularUnits() - std::acos(-1.0) / 180.0) > 1e-10 ||
            dataset_->GetGeoTransform(transform_) != CE_None ||
            transform_[2] != 0.0 || transform_[4] != 0.0 ||
            transform_[1] <= 0.0 || transform_[5] >= 0.0) {
            throw std::runtime_error("Expected north-up geographic Earth raster in degrees: " +
                                     path);
        }

        band_ = dataset_->GetRasterBand(1);
        width_ = band_->GetXSize();
        height_ = band_->GetYSize();
        int hasNoData = false;
        const double noData = band_->GetNoDataValue(&hasNoData);
        noData_ = hasNoData ? static_cast<float>(noData) : missing;

        if (global_ &&
            (std::abs(transform_[0] + 180.0) > 1e-6 ||
             std::abs(transform_[3] - 90.0) > 1e-6 ||
             std::abs(transform_[1] * width_ - 360.0) > 1e-6 ||
             std::abs(transform_[5] * height_ + 180.0) > 1e-6)) {
            throw std::runtime_error("Expected global GEBCO raster: " + path);
        }
    }

    double sample(double latitude, double longitude) {
        const double pixelX = (longitude - transform_[0]) / transform_[1];
        const double pixelY = (latitude - transform_[3]) / transform_[5];
        if (!global_ &&
            (pixelX < 0.0 || pixelX > width_ || pixelY < 0.0 || pixelY > height_)) {
            return missing;
        }

        const double x = global_ ? pixelX - 0.5
                                 : std::clamp(pixelX - 0.5, 0.0, width_ - 1.0);
        const double y = std::clamp(pixelY - 0.5, 0.0, height_ - 1.0);
        const int west = x < 0.0 ? static_cast<int>(std::floor(x)) : static_cast<int>(x);
        const int north = static_cast<int>(y);
        const int x0 = west < 0 ? west + width_ : west;
        const auto& cell = getCell(x0, north);
        if (cell.valid == 0) {
            return missing;
        }
        if (cell.zero) {
            return 0.0;
        }

        const double dx = x - west;
        const double dy = y - north;
        const std::array weights{(1.0 - dx) * (1.0 - dy), dx * (1.0 - dy),
                                 (1.0 - dx) * dy, dx * dy};
        double sum = 0.0;
        double usedWeight = 0.0;
        for (std::size_t i = 0; i < cell.values.size(); ++i) {
            if (cell.valid & (1u << i)) {
                sum += cell.values[i] * weights[i];
                usedWeight += weights[i];
            }
        }
        return usedWeight > 0.0 ? sum / usedWeight : missing;
    }

private:
    struct Cell {
        std::array<float, 4> values;
        int x = -1;
        int y = -1;
        unsigned valid = 0;
        bool zero = false;
    };

    // Meter-spaced world samples typically stay within the same pair of
    // source rows and columns. Keep the four values and their NoData mask.
    const Cell& getCell(int x, int y) {
        if (cell_.x == x && cell_.y == y) {
            return cell_;
        }
        const int x1 = x + 1 < width_ ? x + 1 : (global_ ? 0 : x);
        const int y1 = std::min(y + 1, height_ - 1);
        const int blockX = x / blockSize * blockSize;
        const int blockY = y / blockSize * blockSize;
        const int column = x - blockX;
        const int row = y - blockY;
        const auto& block = getBlock(blockX, blockY);

        Cell next;
        next.values[0] = block.at(column, row);
        next.values[2] = block.at(column, y1 - blockY);
        if (x1 == 0 && x != 0) {
            const auto& eastern = getBlock(0, blockY);
            next.values[1] = eastern.at(0, row);
            next.values[3] = eastern.at(0, y1 - blockY);
        } else {
            next.values[1] = block.at(x1 - blockX, row);
            next.values[3] = block.at(x1 - blockX, y1 - blockY);
        }
        for (std::size_t i = 0; i < next.values.size(); ++i) {
            if (std::isfinite(next.values[i]) && next.values[i] != noData_) {
                next.valid |= 1u << i;
            }
        }
        next.x = x;
        next.y = y;
        next.zero = next.valid == 15 &&
                    std::ranges::all_of(next.values, [](float value) { return value == 0.0f; });
        cell_ = next;
        return cell_;
    }

    const Block& getBlock(int x, int y) {
        const std::size_t slot = (static_cast<std::size_t>(x / blockSize) * 16777619u +
                                  static_cast<std::size_t>(y / blockSize) * 2166136261u) %
                                 cacheSize;
        auto& block = cache_[slot];
        if (block.x == x && block.y == y) {
            return block;
        }

        const int readWidth = std::min(blockSize + 1, width_ - x);
        const int readHeight = std::min(blockSize + 1, height_ - y);
        block.x = -1;
        if (band_->RasterIO(GF_Read, x, y, readWidth, readHeight, block.pixels.data(),
                            readWidth, readHeight, GDT_Float32, sizeof(float),
                            (blockSize + 1) * sizeof(float), nullptr) != CE_None) {
            throw std::runtime_error("Cannot read Earth raster: " + path_ +
                                     " (" + CPLGetLastErrorMsg() + ")");
        }
        block.x = x;
        block.y = y;
        return block;
    }

    std::unique_ptr<GDALDataset, CloseDataset> dataset_;
    GDALRasterBand* band_ = nullptr;
    std::string path_;
    bool global_;
    double transform_[6]{};
    int width_ = 0;
    int height_ = 0;
    float noData_ = missing;
    Cell cell_;
    std::array<Block, cacheSize> cache_;
};

} // namespace

struct Earth::Sources {
    Sources(const std::string& copVrt, const std::string& gebcoNc)
        : copernicus(copVrt, false), gebco(gebcoNc, true) {}

    Raster copernicus;
    Raster gebco;
};

Earth::Earth(std::string copVrt, std::string gebcoNc) {
    static std::once_flag registerDrivers;
    std::call_once(registerDrivers, GDALAllRegister);
    sources_ = std::make_unique<Sources>(copVrt, gebcoNc);
}

Earth::~Earth() = default;

double Earth::height(double latDegrees, double lonDegrees) {
    if (!std::isfinite(latDegrees) || std::abs(latDegrees) > 90.0 ||
        !std::isfinite(lonDegrees)) {
        throw std::invalid_argument("Invalid latitude or longitude for Earth elevation");
    }
    double longitude = lonDegrees;
    if (longitude < -180.0 || longitude > 180.0) {
        longitude = std::remainder(longitude, 360.0);
    }
    if (longitude == 180.0) {
        longitude = -180.0;
    }
    const double surface = sources_->copernicus.sample(latDegrees, longitude);
    // The local COP30 mosaic uses zero both for uncovered areas and sea.
    if (std::isfinite(surface) && surface != 0.0) {
        return surface;
    }
    const double global = sources_->gebco.sample(latDegrees, longitude);
    if (!std::isfinite(global)) {
        throw std::runtime_error("No Earth elevation data at latitude " +
                                 std::to_string(latDegrees) + ", longitude " +
                                 std::to_string(longitude));
    }
    return global;
}

} // namespace mk
