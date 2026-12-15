#include "paint_flow.h"

#include <algorithm>
#include <limits>

namespace animelogon::paint {

void Flow::Activate(int cell) {
    if (cells_[(size_t)cell].active) return;
    cells_[(size_t)cell].active = true;
    next_.push_back(cell);
}

// Fills the way through the pipe from `source`, in the source's tree, to its neighbour in the sink's.
void Flow::Fill(int source, int way) {
    const int sink = cells_[(size_t)source].to[way];
    int most = cells_[(size_t)source].room[way];
    int at = source;
    for (; cells_[(size_t)at].parent != kRoot; at = cells_[(size_t)at].to[cells_[(size_t)at].parent]) most = std::min(most, RoomToChild(cells_[(size_t)at], cells_[(size_t)at].parent));
    most = std::min(most, cells_[(size_t)at].rest);
    for (at = sink; cells_[(size_t)at].parent != kRoot; at = cells_[(size_t)at].to[cells_[(size_t)at].parent]) most = std::min(most, RoomToChild(cells_[(size_t)at], cells_[(size_t)at].parent));
    most = std::min(most, -cells_[(size_t)at].rest);

    cells_[(size_t)source].room[way] -= most;
    cells_[(size_t)sink].room[way ^ 1] += most;
    const auto orphan = [&](int cell) {
        cells_[(size_t)cell].parent = kNone;
        orphans_.push_back(cell);
    };
    for (at = source; cells_[(size_t)at].parent != kRoot;) {
        Cell &c = cells_[(size_t)at];
        const int up = c.parent, parent = c.to[up];
        c.room[up] += most;
        if (!(cells_[(size_t)parent].room[up ^ 1] -= most)) orphan(at);
        at = parent;
    }
    if (!(cells_[(size_t)at].rest -= most)) orphan(at);
    std::reverse(orphans_.begin(), orphans_.end());
    const size_t half = orphans_.size();
    for (at = sink; cells_[(size_t)at].parent != kRoot;) {
        Cell &c = cells_[(size_t)at];
        const int up = c.parent, parent = c.to[up];
        cells_[(size_t)parent].room[up ^ 1] += most;
        if (!(c.room[up] -= most)) orphan(at);
        at = parent;
    }
    if (!(cells_[(size_t)at].rest += most)) orphan(at);
    std::reverse(orphans_.begin() + (ptrdiff_t)half, orphans_.end());
}

// How many steps a cell is from its tree's root, or -1 when it hangs on an orphan. What was found is kept in
// the cells on the way for the rest of this round.
int Flow::Origin(int cell) {
    int steps = 0, at = cell;
    for (;;) {
        Cell &c = cells_[(size_t)at];
        if (c.stamp == time_) {
            steps += c.away;
            break;
        }
        if (c.parent == kNone) return -1;
        ++steps;
        if (c.parent == kRoot) {
            c.stamp = time_;
            c.away = 1;
            break;
        }
        at = c.to[c.parent];
    }
    int away = steps;
    for (at = cell; cells_[(size_t)at].stamp != time_; at = cells_[(size_t)at].to[cells_[(size_t)at].parent]) {
        cells_[(size_t)at].stamp = time_;
        cells_[(size_t)at].away = away--;
    }
    return steps;
}

// A new parent for an orphan, the one nearest to the root; without one the cell is free again, and what hung
// on it is orphaned in turn.
void Flow::Adopt(int cell) {
    Cell &c = cells_[(size_t)cell];
    int best = kNone, nearest = std::numeric_limits<int>::max();
    for (int way = 0; way < kWays; ++way) {
        const int other = c.to[way];
        if (other < 0 || cells_[(size_t)other].tree != c.tree || !RoomToChild(c, way)) continue;
        const int away = Origin(other);
        if (away >= 0 && away < nearest) nearest = away, best = way;
    }
    if (best != kNone) {
        c.parent = (int8_t)best;
        c.stamp = time_;
        c.away = nearest + 1;
        return;
    }
    for (int way = 0; way < kWays; ++way) {
        const int other = c.to[way];
        if (other < 0 || cells_[(size_t)other].tree != c.tree) continue;
        Cell &o = cells_[(size_t)other];
        if (RoomToChild(c, way)) Activate(other);
        if (o.parent >= 0 && o.parent < kRoot && o.to[o.parent] == cell) {
            o.parent = kNone;
            orphans_.push_back(other);
        }
    }
    c.tree = kFree;
}

void Flow::Run() {
    for (size_t i = 0; i < cells_.size(); ++i) {
        Cell &c = cells_[i];
        if (!c.rest) continue;
        c.tree = c.rest > 0 ? kSource : kSink;
        c.parent = kRoot;
        c.away = 1;
        Activate((int)i);
    }
    for (;;) {
        queue_.swap(next_);
        next_.clear();
        if (queue_.empty()) return;
        for (const int cell : queue_) {
            cells_[(size_t)cell].active = false;
            for (int way = 0; way < kWays; ++way) {
                Cell &c = cells_[(size_t)cell];
                if (c.tree == kFree) break;
                const int other = c.to[way];
                if (other < 0) continue;
                Cell &o = cells_[(size_t)other];
                const int room = c.tree == kSource ? c.room[way] : o.room[way ^ 1];
                if (!room) continue;
                if (o.tree == kFree) {
                    o.tree = c.tree;
                    o.parent = (int8_t)(way ^ 1);
                    o.stamp = c.stamp;
                    o.away = c.away + 1;
                    Activate(other);
                } else if (o.tree != c.tree) {
                    const bool from = c.tree == kSource;
                    Fill(from ? cell : other, from ? way : way ^ 1);
                    ++time_;
                    // The first orphaned first: those nearest to a root find a place before what hung on them looks for one.
                    for (size_t next = 0; next < orphans_.size(); ++next) Adopt(orphans_[next]);
                    orphans_.clear();
                    // The same pipe again, which may have room for another way.
                    --way;
                } else if (o.stamp <= c.stamp && o.away > c.away + 1) {
                    // A shorter way to the root.
                    o.parent = (int8_t)(way ^ 1);
                    o.stamp = c.stamp;
                    o.away = c.away + 1;
                }
            }
        }
    }
}

}  // namespace animelogon::paint
