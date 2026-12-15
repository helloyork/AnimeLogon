// The cheapest division of cells into an inside and an outside (paint_pick.cpp): each cell costs something on
// either side, and so does each pair of neighbours that is divided. It is found as the largest flow from one side to
// the other, after Boykov and Kolmogorov (2004): a tree grows from each side along pipes that are not full;
// where the two meet, the way between them is filled, and what hung on a pipe now full looks for another
// place in its tree. Trees are kept from one way to the next, which is what makes it quick on pictures.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace animelogon::paint {

class Flow {
public:
    // The eight neighbours, so numbered that d ^ 1 is opposite d.
    static constexpr int kWays = 8;
    static constexpr int kX[kWays] = {1, -1, 0, 0, 1, -1, -1, 1};
    static constexpr int kY[kWays] = {0, 0, 1, -1, 1, -1, 1, -1};

    explicit Flow(int cells) : cells_((size_t)cells) {}
    // What it costs more to have the cell outside than inside; negative for the other way round.
    void Prefer(int cell, int inside) { cells_[(size_t)cell].rest = inside; }
    // What it costs to divide the cell from its neighbour in direction `way`.
    void Link(int cell, int way, int other, int cost) {
        cells_[(size_t)cell].to[way] = other;
        cells_[(size_t)cell].room[way] = cost;
        cells_[(size_t)other].to[way ^ 1] = cell;
        cells_[(size_t)other].room[way ^ 1] = cost;
    }
    void Run();
    bool Inside(int cell) const { return cells_[(size_t)cell].tree == kSource; }

private:
    enum : uint8_t { kFree, kSource, kSink };
    static constexpr int8_t kNone = -1, kRoot = 8;  // a parent that is no neighbour
    struct Cell {
        int to[kWays] = {-1, -1, -1, -1, -1, -1, -1, -1};
        int room[kWays] = {};  // what still fits through the pipe to each neighbour
        int rest = 0;          // what still fits from the source, or to the sink when negative
        int stamp = 0, away = 0;  // when it was last known to hang on a root, and how many steps from it
        uint8_t tree = kFree;
        int8_t parent = kNone;
        bool active = false;
    };
    // From a cell towards its parent in the tree of the source flow comes from the parent; in the sink's it goes there.
    int RoomToChild(const Cell &c, int way) const { return c.tree == kSource ? cells_[(size_t)c.to[way]].room[way ^ 1] : c.room[way]; }
    void Activate(int cell);
    void Fill(int source, int way);
    void Adopt(int cell);
    int Origin(int cell);

    std::vector<Cell> cells_;
    std::vector<int> queue_, next_, orphans_;
    int time_ = 0;
};

}  // namespace animelogon::paint
