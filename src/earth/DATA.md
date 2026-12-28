# Earth elevation sources

The sampler reads local files in place. Pass the Copernicus mosaic VRT and the
GEBCO NetCDF height grid to `mk::Earth`. Keep the Copernicus tiles next to the VRT
in the relative paths recorded by the mosaic.

- COP30 DSM has a nominal density of 1 arc-second, approximately 31 m along
  latitude, with variable source spacing in longitude. It can include buildings,
  vegetation and ice. The local mosaic has no NoData marker and fills uncovered
  areas with zero. Zero or missing Copernicus elevation falls back to GEBCO.
- GEBCO 2024 has a 15 arc-second sampling interval, approximately 463 m along
  latitude. It supplies negative seafloor elevations and also covers land.
  GEBCO assumes mean sea level while COP30 uses the EGM2008 geoid. The sampler
  uses their published elevations directly and may show seams between sources.
- Bilinear interpolation fills the 1 m voxel grid between raster samples.
  This still preserves the source resolution and its accuracy limits.
  GDAL I/O failures and locations missing from both grids raise errors.

The `overview` command takes the GEBCO NetCDF path and an output path. It writes
the nearest GEBCO elevation at each cell center of a 720 × 360 grid, one signed
integer per line. Each row runs west to east, and the rows run north to south.

## Attribution

Produced using Copernicus WorldDEM-30 © DLR e.V. 2010-2014 and © Airbus Defence
and Space GmbH 2014-2018 provided under COPERNICUS by the European Union and
ESA; all rights reserved.

The organisations in charge of the Copernicus programme by law or by delegation
do not incur any liability for any use of the Copernicus WorldDEM-30.

GEBCO Compilation Group (2024) GEBCO 2024 Grid
([doi:10.5285/1c44ce99-0a0d-5f4f-e063-7086abc0ea0f](https://doi.org/10.5285/1c44ce99-0a0d-5f4f-e063-7086abc0ea0f)).
The GEBCO Grid is unsuitable for navigation or safety at sea.
