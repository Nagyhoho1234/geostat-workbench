#pragma once
// gwb data import-csv | import-vector | import-grid: point datasets from CSV / vector files, grids.
#include <string>
#include <vector>

namespace gwb {
int data_main(const std::vector<std::string>& args);
}  // namespace gwb
