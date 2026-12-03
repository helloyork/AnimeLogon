// The logon screen's budget for its components (overlay/src/workbudget.h): how far a turn of the
// frame loop goes, and which components are hidden when they cannot keep up. Turns are played out on a
// clock of their own, each instance taking a set time to evaluate once a second.
#include "check.h"

#include <cmath>
#include <functional>
#include <vector>

#include "workbudget.h"

namespace {

// `n` instances, each evaluated again once a second (as one that shows the seconds is), taking
// `cost(i)` seconds to; turns follow one another 16 ms apart, as ComponentLayer::Tick plays them.
struct Screen {
    explicit Screen(size_t n, std::function<double(size_t)> cost) : cost(std::move(cost)), live(n, true), everySecond(n, true), second(n, -1) {
        for (size_t i = 0; i < n; ++i) budget.Add();
    }
    WorkBudget budget;
    std::function<double(size_t)> cost;
    std::vector<bool> live, everySecond;
    std::vector<bool> format1 = std::vector<bool>(live.size(), false);  // never says it evaluated
    std::vector<long long> second;  // the second each was last evaluated in
    double now = 0.0;
    double longest = 0.0;  // the longest turn so far

    // One turn; what it decided.
    WorkBudget::Shed Turn() {
        const size_t n = live.size();
        const double from = now;
        double spent = 0.0;
        size_t looked = 0;
        for (; looked < n && WorkBudget::More(spent); ++looked) {
            const size_t i = (budget.Start() + looked) % n;
            if (!live[i]) continue;
            const bool due = second[i] != (long long)std::floor(now);
            const double took = due ? cost(i) : 1e-6;
            if (due) second[i] = (long long)std::floor(now);
            now += took;
            spent += budget.Looked(i, took, due && !format1[i], false);
        }
        longest = std::max(longest, now - from);
        WorkBudget::Shed shed = budget.Ended(looked, now, live, everySecond);
        for (size_t i : shed.hide) live[i] = false;
        now += 0.016;
        return shed;
    }
    // Turns until one hides any, or `seconds` have gone by; what that one decided.
    WorkBudget::Shed RunFor(double seconds) {
        const double until = now + seconds;
        while (now < until) {
            WorkBudget::Shed shed = Turn();
            if (!shed.hide.empty()) return shed;
        }
        return {};
    }
};

}  // namespace

// Components that take little never fall behind: nothing is hidden, and every turn looks at them all.
TEST(WorkBudgetLeavesLightComponentsAlone) {
    Screen screen(64, [](size_t) { return 0.001; });
    CHECK(screen.RunFor(30.0).hide.empty());
    CHECK(screen.longest < WorkBudget::kTurnSeconds);
    for (bool l : screen.live) CHECK(l);
}

// A turn stops once its share is spent, and the next starts where it stopped.
TEST(WorkBudgetStopsATurnWhenItsShareIsSpent) {
    Screen screen(10, [](size_t) { return 0.1; });
    CHECK(screen.Turn().hide.empty());
    CHECK(screen.budget.Start() == 3);  // 0.1, 0.2, then 0.3: past the 0.25 s share
    CHECK(screen.Turn().hide.empty());
    CHECK(screen.budget.Start() == 6);
    CHECK(screen.longest < 0.35);
}

// 64 components that take 0.11 s each, every second, cannot keep up: no turn holds the loop much past
// its share, and once each has been weighed, the screen keeps what fits in half a second of every
// second -- the ones placed first.
TEST(WorkBudgetHidesWhatCannotKeepUp) {
    Screen screen(64, [](size_t) { return 0.11; });
    const WorkBudget::Shed shed = screen.RunFor(30.0);
    CHECK(shed.hide.size() == 60);
    CHECK(shed.behind >= WorkBudget::kBehindSeconds);
    CHECK(std::fabs(shed.needed - 7.04) < 0.01 && std::fabs(shed.left - 0.44) < 0.01);
    CHECK(screen.longest < 0.35);
    // Not before every one of them had been evaluated once: 64 of them at three a turn.
    CHECK(screen.now > 6.0);
    for (size_t i = 0; i < 4; ++i) CHECK(screen.live[i]);
    for (size_t i = 4; i < 64; ++i) CHECK(!screen.live[i]);
    // The four left keep up: nothing more goes.
    CHECK(screen.RunFor(30.0).hide.empty());
}

// The costliest go first, whatever their place; then, of those alike, the ones placed later.
TEST(WorkBudgetHidesTheCostliestFirst) {
    Screen screen(64, [](size_t i) { return i % 2 == 0 ? 0.2 : 0.03; });
    const WorkBudget::Shed shed = screen.RunFor(60.0);
    // 32 x 0.2 s and 32 x 0.03 s: all the heavy ones, then light ones until 0.96 s comes under 0.5 s.
    CHECK(shed.hide.size() == 48);
    for (size_t k = 0; k < 32 && k < shed.hide.size(); ++k) CHECK(shed.hide[k] % 2 == 0);
    size_t lightKept = 0;
    for (size_t i = 1; i < 64; i += 2)
        if (screen.live[i]) ++lightKept;
    CHECK(lightKept == 16);
    for (size_t i = 1; i < 32; i += 2) CHECK(screen.live[i]);
    CHECK(screen.longest < 0.5);
}

// Components held still, and those already hidden, are not weighed: a still one that never evaluates
// does not keep the rest from being weighed.
TEST(WorkBudgetWeighsOnlyLiveComponents) {
    Screen screen(64, [](size_t) { return 0.11; });
    screen.live[0] = false;
    const WorkBudget::Shed shed = screen.RunFor(30.0);
    CHECK(shed.hide.size() == 59);
    for (size_t i : shed.hide) CHECK(i != 0);
}

// A format 1 component, which never says it evaluated, is weighed from its first look and does not
// keep the rest from being weighed.
TEST(WorkBudgetWeighsFormat1ComponentsFromTheirFirstLook) {
    Screen screen(64, [](size_t i) { return i == 0 ? 0.001 : 0.11; });
    screen.format1[0] = true;
    const WorkBudget::Shed shed = screen.RunFor(30.0);
    CHECK(shed.hide.size() == 59);
    CHECK(screen.live[0]);
}

// What a change counts against a turn includes the laying out its draws last took; one that changes
// nothing counts its evaluation alone.
TEST(WorkBudgetCountsTheLayingOutAfterAChange) {
    WorkBudget budget;
    budget.Add();
    CHECK(std::fabs(budget.Looked(0, 0.01, true, true) - 0.01) < 1e-9);  // not laid out yet
    budget.Laid(0, 0.15);
    budget.Laid(0, 0.05);  // and on a second display
    CHECK(std::fabs(budget.Looked(0, 0.01, true, true) - 0.21) < 1e-9);
    CHECK(std::fabs(budget.Looked(0, 0.01, true, false) - 0.01) < 1e-9);
}

// Falling behind for a moment -- every component evaluating in the same second -- hides nothing: the
// turns catch up before kBehindSeconds.
TEST(WorkBudgetForgivesABriefBacklog) {
    // 64 x 12 ms: about three turns' worth once a second.
    Screen screen(64, [](size_t) { return 0.012; });
    CHECK(screen.RunFor(30.0).hide.empty());
    for (bool l : screen.live) CHECK(l);
}
