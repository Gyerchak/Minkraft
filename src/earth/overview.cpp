#include <gdal_priv.h>

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <memory>
#include <vector>

namespace {

constexpr int columns = 720;
constexpr int rows = 360;

struct CloseDataset {
    void operator()(GDALDataset* dataset) const { GDALClose(dataset); }
};

} // namespace

int main(int argc, char** argv) {
    if (argc != 3) {
        std::cerr << "Usage: overview GEBCO_2024.nc output.txt\n";
        return 2;
    }

    GDALAllRegister();
    const char* const drivers[] = {"netCDF", nullptr};
    const std::unique_ptr<GDALDataset, CloseDataset> dataset(
        static_cast<GDALDataset*>(
            GDALOpenEx(argv[1], GDAL_OF_RASTER | GDAL_OF_READONLY, drivers, nullptr, nullptr)));
    if (!dataset || dataset->GetRasterCount() != 1) {
        std::cerr << "Cannot open single-band GEBCO NetCDF " << argv[1] << '\n';
        return 1;
    }

    auto* band = dataset->GetRasterBand(1);
    const int width = band->GetXSize();
    const int height = band->GetYSize();
    double geometry[6];
    if (width != 86400 || height != 43200 || band->GetRasterDataType() != GDT_Int16 ||
        dataset->GetGeoTransform(geometry) != CE_None ||
        geometry[0] != -180.0 || geometry[3] != 90.0 ||
        geometry[1] <= 0.0 || geometry[5] >= 0.0 ||
        geometry[2] != 0.0 || geometry[4] != 0.0) {
        std::cerr << "Expected the north-up global GEBCO elevation grid\n";
        return 1;
    }

    std::vector<std::int16_t> overview(columns * rows);
    GDALRasterIOExtraArg sampling;
    INIT_RASTERIO_EXTRA_ARG(sampling);
    sampling.eResampleAlg = GRIORA_NearestNeighbour;
    for (int row = 0; row < rows; ++row) {
        const int sourceRow = (2 * row + 1) * height / (2 * rows);
        if (band->RasterIO(GF_Read, 0, sourceRow, width, 1, overview.data() + row * columns,
                           columns, 1, GDT_Int16, 0, 0, &sampling) != CE_None) {
            std::cerr << "Cannot read GEBCO raster row " << sourceRow << '\n';
            return 1;
        }
    }

    int hasNoData = false;
    const double noData = band->GetNoDataValue(&hasNoData);
    if (hasNoData && std::find(overview.begin(), overview.end(), noData) != overview.end()) {
        std::cerr << "GEBCO overview contains missing elevation data\n";
        return 1;
    }

    std::ofstream output(argv[2]);
    for (const auto elevation : overview) {
        output << elevation << '\n';
    }
    output.close();
    if (!output) {
        std::cerr << "Cannot write GEBCO overview to " << argv[2] << '\n';
        return 1;
    }

    const auto [low, high] = std::minmax_element(overview.begin(), overview.end());
    const auto belowSea = std::count_if(overview.begin(), overview.end(),
                                       [](const auto elevation) { return elevation < 0; });
    std::cout << columns << " x " << rows << " cells, " << *low << " to " << *high
              << " m, " << belowSea << " cells below sea level\n";
}
