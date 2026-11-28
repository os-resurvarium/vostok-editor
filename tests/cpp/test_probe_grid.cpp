#include "project/project.h"
#include "test.h"

namespace {
// A probe whose box spans x and z from low to high.
Probe probe_box(float lowX, float lowZ, float highX, float highZ) {
    Probe probe{};
    probe.bmin = {lowX, 0, lowZ};
    probe.bmax = {highX, 10, highZ};
    return probe;
}
// The probe indices a cell lists.
std::vector<uint32_t> in_cell(const ProbeGrid& grid, int column, int row) {
    size_t cell = (size_t)row * grid.columns + column;
    uint32_t first = grid.cells[2 * cell], count = grid.cells[2 * cell + 1];
    return std::vector<uint32_t>(grid.list.begin() + first, grid.list.begin() + first + count);
}
}  // namespace

TEST(probe_grid_lists_every_probe_reaching_a_cell) {
    // A long probe across the map and two small ones at its ends: a big object over all three needs all three.
    ProbeGrid grid = probe_grid({probe_box(0, 0, 100, 4), probe_box(0, 0, 4, 4), probe_box(96, 0, 100, 4)});
    CHECK_EQ(grid.cellsPerMetre, 0.5f);  // 100 m / 128 cells is below the 2 m smallest cell
    CHECK_EQ(grid.columns, 51);
    CHECK_EQ(grid.rows, 3);
    CHECK_EQ(grid.cells.size(), (size_t)2 * 51 * 3);
    CHECK(in_cell(grid, 0, 0) == (std::vector<uint32_t>{0, 1}));
    CHECK(in_cell(grid, 25, 1) == (std::vector<uint32_t>{0}));
    CHECK(in_cell(grid, 50, 2) == (std::vector<uint32_t>{0, 2}));
}

TEST(probe_grid_without_probes_is_empty) {
    ProbeGrid grid = probe_grid({});
    CHECK_EQ(grid.columns, 0);
    CHECK_EQ(grid.rows, 0);
    CHECK(grid.cells.empty());
}
