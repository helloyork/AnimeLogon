// The test runner: every test in one process, or one part of them so that ctest can run the parts as
// processes side by side (tests/CMakeLists.txt).
//
//   animelogon_tests.exe [--part <i>/<n> | --part serial] [--list] [--times]
//
//   (no --part)      every test, one after another, as registered.
//   --part <i>/<n>   the i-th (1 to n) of n parts of the tests that may share the machine: the parts are
//                    made about as long as each other by what each test costs (kCosts below), not by how
//                    many tests each holds.
//   --part serial    the tests registered with SERIAL_TEST, which ctest runs with nothing beside them.
//   --list           the names of the tests chosen, without running them.
//   --times          each test's seconds after its line, and at the end the slow ones in kCosts' form.
//
// ANIMELOGON_TESTS=<text> further keeps only the tests whose names contain it.
#include "check.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <numeric>
#include <string>
#include <vector>

namespace {

// Seconds each of the slower tests took, every test run one after another on a 12-core desktop: the least
// of a few runs, as what else the machine was doing slowed some tests several times over in one run or
// another. Only the balance of the parts depends on these: a test missing here counts as kOtherSeconds, a
// name here that is no test's is passed over. To bring them up to date, run `animelogon_tests.exe --times`
// and paste what it prints at the end over this list.
struct Cost {
    const char *name;
    double seconds;
};
constexpr double kOtherSeconds = 0.04;
constexpr double kListedFrom = 0.5;  // a test that takes less is not worth a line here
constexpr Cost kCosts[] = {
    {"ProjectStandsAnyEditsOfBones", 36.91},
    {"LiveSceneSaysWhenItsRendererIsGone", 20.92},
    {"WebPageIsFrozenWhilePausedAndGoesOnFromWhereItStopped", 20.75},
    {"ComponentsLieBetweenTheLayersOfAScene", 17.61},
    {"SceneFrameFollowsItsEffects", 13.60},
    {"SceneEditStandsAnyEdits", 12.92},
    {"SceneFrameFollowsWhatItsNodesAreAttachedTo", 12.00},
    {"ClockLooksAsIn10", 10.75},
    {"ProjectStackStaysInStep", 10.53},
    {"alcmotion_what_moves_only_by_transform_and_opacity_is_moved_as_the_panel_is_put_together", 9.88},
    {"alcmotion_the_flip_clock_flips_as_the_panel_is_put_together", 9.16},
    {"WebImportStagesAThemeThatInstalls", 8.99},
    {"ScenePreviewGoesOnWhileASettingIsDragged", 7.74},
    {"DevSessionCountsCrashesAsAnimeLogonDoes", 7.67},
    {"WebWallpaperComesInOverItsStillAndTakesClicksAsItsThemeSays", 7.03},
    {"AStillOfAnotherTimeOfDayIsDrawnOverAsTheSceneLooksNow", 6.55},
    {"SceneFrameFollowsItsParticles", 6.49},
    {"ProjectWithoutMotionBuiltAsAPicture", 5.70},
    {"SceneFrameFollowsWhereItsNodesAre", 5.70},
    {"LiveSceneShowsWhatWasDraggedSinceTheFrameBefore", 5.48},
    {"ProjectWithASceneBuiltAndWritten", 5.41},
    {"SceneFrameFollowsWhatItsNodesShow", 5.37},
    {"BackendRunsSandboxedAndAnswersInOrder", 5.33},
    {"ManyStrokesAreTakenBack", 5.02},
    {"SceneFrameFollowsWhatItsShadersRead", 4.41},
    {"LiveSceneHasRoomToChangeEverythingAtItsLargest", 4.36},
    {"ProjectBuiltWithItsScenesLayers", 4.05},
    {"alcmotion_a_panel_is_drawn_from_its_image_as_afresh_wherever_its_shadows_fall", 4.05},
    {"ALayerIsTheWallpaperAgainThroughItsShape", 3.64},
    {"BuiltInsDrawInEveryLanguageAndState", 3.42},
    {"MediaLooksAsIn10", 3.39},
    {"CountdownLooksAsIn10", 3.28},
    {"LayersLieOverASceneAsOverItsPicture", 3.28},
    {"WebWallpaperStillBeingMadeHoldsNobody", 3.25},
    {"BuiltInsInOneLanguageDrawAsTheyDoInIt", 3.09},
    {"BatteryLooksAsIn10", 3.09},
    {"WebPageOpensTheFilesItIsHanded", 2.91},
    {"DevSessionRunsItsFetchesAndDrawsTheirPictures", 2.69},
    {"ProjectsKeepTheBonesOfTheirLayers", 2.59},
    {"SceneVideoIsImportedAsAnyVideo", 2.59},
    {"ProjectWithASceneIsPublishedOnceScenesAreTaken", 2.58},
    {"SystemControlReadsWithoutChangingAnything", 2.48},
    {"PaintFiveHundredStrokesAreTakenBackByteForByte", 2.42},
    {"ASandboxedBackendDecodesPicturesAndRunsItsFetches", 2.42},
    {"AProgramCallsTheServiceAndListensToItOverThePipe", 2.41},
    {"ProjectIsWholeWheneverItIsRead", 2.39},
    {"WebWallpaperPlaysOnNoOutputOfItsOwn", 2.33},
    {"PluginEngineWritesFreshStillsOnTheLockScreen", 2.27},
    {"WebWallpaperHearsSilenceWhenItsParentGivesNoLevels", 2.22},
    {"SceneOfTheLargestTexturesHasRoom", 2.20},
    {"VideoDecoderStillBeingMadeHoldsNobody", 2.20},
    {"SceneFrameFollowsPixelsThatAreEdited", 2.14},
    {"PreviewClipPlaysTheVideoWithItsSound", 2.11},
    {"NetworkThisComputerIsReachedByAProcessOfItsOwn", 2.11},
    {"SceneLayerWithARigAtRestLooksAsWithout", 2.05},
    {"SceneCornersAreWhereTheRendererDraws", 2.00},
    {"AnHdrVideoNotWaitedForIsThereOnceVideoExeHasOpenedIt", 2.00},
    {"SceneInPiecesIsTheSceneAgain", 1.94},
    {"WebPageKeepsItsLocalStorageBetweenRuns", 1.86},
    {"APictureMeetsTheBorderOfTheBoxItFills", 1.78},
    {"PluginEngineFailuresAreSeen", 1.72},
    {"WebPreviewShowsThePageWithTheThemesValuesAndPointer", 1.72},
    {"ProjectPublishedAsWhoeverGetsItHasIt", 1.59},
    {"AStackIsDrawnAlikeEverywhere", 1.55},
    {"han_characters_on_an_english_lock_screen_are_drawn_as_on_a_chinese_one", 1.48},
    {"TranscodedVideoPlaysInThePlayer", 1.48},
    {"SceneEffectsInATurnedGroupLeaveNoGapWhereThePictureEnds", 1.48},
    {"SteamHelperPublishesAndUpdatesAnItem", 1.45},
    {"WebPreviewPageHearsWhatItIsGiven", 1.38},
    {"PlayerHoldsItsPictureWhileItDecodesOn", 1.36},
    {"PaintStrokeIsTheSameHoweverItsPointsAreDivided", 1.36},
    {"LayersStayWhereTheyAreWhenTheyChangeGroups", 1.34},
    {"SceneImportKeepsNoMoreDetailThanAScreenShows", 1.33},
    {"AnUpdatedComponentKeepsItsData", 1.31},
    {"WebWallpaperDrawsHearsAndAnswersInTheSandbox", 1.30},
    {"FrontendRunsSandboxedForTheScreen", 1.30},
    {"SteamClientMatchesAnswersThatComeOutOfOrder", 1.26},
    {"ParserChecksListsAndPacksAPlugin", 1.17},
    {"ParserPacksTheSameFolderIntoTheSameBytes", 1.14},
    {"PaintPicksWhatTheClicksMean", 1.14},
    {"PaintChangesOnlyWhatOneClickMorePointsAt", 1.12},
    {"LiveStageShowsWhatIsEdited", 1.09},
    {"SceneFrameFollowsTheCanvasAndTheCamera", 1.08},
    {"alcmotion_a_panel_at_rest_is_drawn_from_its_image_as_it_was_drawn_afresh", 1.05},
    {"alcmotion_the_record_turns_as_the_panel_is_put_together", 1.05},
    {"WebPageIsToldWhatPlays", 1.00},
    {"CopiedVideoPlaysInThePlayer", 1.00},
    {"PlayerStillDecodesOnTheHardwarePath", 0.94},
    {"LiveSceneChangesWithoutAnotherRenderer", 0.89},
    {"AppSaysHowThePageBlendsAComponentWithAWallpaperItPlays", 0.89},
    {"WebPageIsToldWhatWallpaperEngineTellsIt", 0.89},
    {"LockPreviewLongPressDoesItsAction", 0.86},
    {"SceneFrameFollowsTheTime", 0.85},
    {"ProjectStatesWrittenAsideInOrder", 0.84},
    {"ProjectFolderHasOneWriter", 0.84},
    {"SceneLiesOnTheDisplayAsItsPictureDid", 0.83},
    {"PluginEngineTakesTheComponentsAtTheWake", 0.83},
    {"ImportPictureStagesATheme", 0.81},
    {"WebPageReadsAnyPartOfItsFiles", 0.81},
    {"SceneEffectsLeaveNoGapWhereThePictureEnds", 0.81},
    {"SceneGroupWithAttachedLayersKeepsItsPicture", 0.80},
    {"PluginEngineStoppedWhileItIsMadeNeverRuns", 0.78},
    {"TheRendererDrawsWithAFontFileTheLibraryKeeps", 0.77},
    {"RigBrushChangesOneBoneAndKeepsTheSum", 0.74},
    {"ProjectTakesNoMoreThanASceneMayHave", 0.70},
    {"PlayerDecodesOtherSizesInSoftware", 0.69},
    {"RigPaintOfHalfStrengthStaysHalf", 0.67},
    {"AlcGroupsAGradientFillsEveryLetter", 0.67},
    {"AppDrawsPanelsThatMoveOnTheirOwnFromFrames", 0.64},
    {"alcmotion_panels_turn", 0.62},
    {"SteamHelperReportsADownloadAsItGoes", 0.62},
    {"WornPicturesHaveNoRim", 0.59},
    {"FrontendStillBeingMadeDoesNotHoldTheScreensEnd", 0.59},
    {"CountdownStartsWithADayAhead", 0.59},
    {"RigPaintIsFoundAgainAndCarriedOver", 0.59},
    {"LiveSceneTakesAnotherRigWithoutStartingAgain", 0.56},
    {"ThemePackageCarriesFormat2Component", 0.53},
    {"AudioMusicIsReadAsItIsHoweverLoudItIsTurned", 0.53},
    {"ReadingsFeedReadsThisMachine", 0.53},
    {"ProjectCopiedLongAfterItWasOpened", 0.53},
    {"ImportFormat2Component", 0.53},
    {"SceneInWhichNothingMovesIsDrawnOnce", 0.52},
    {"PreviewClipOfAStillThemeIsSilentAt30Frames", 0.51},
    {"PlayerKnowsAFullRangeVideo", 0.50},
};

double CostOf(const char *name) {
    for (const Cost &c : kCosts)
        if (!std::strcmp(c.name, name)) return c.seconds;
    return kOtherSeconds;
}

// The part, 0 to parts - 1, each of `costs` goes into: the dearest first, each into the part that holds
// the least so far (ties to the lower part, so that every process works out the same parts). No part
// then holds more than an even share plus the dearest single cost.
std::vector<int> Parts(const std::vector<double> &costs, int parts) {
    std::vector<size_t> order(costs.size());
    std::iota(order.begin(), order.end(), size_t{0});
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return costs[a] > costs[b]; });
    std::vector<double> held(parts, 0.0);
    std::vector<int> part(costs.size(), 0);
    for (const size_t i : order) {
        const int least = (int)(std::min_element(held.begin(), held.end()) - held.begin());
        part[i] = least;
        held[least] += costs[i];
    }
    return part;
}

// The tests that may share the machine, in the order they were registered.
std::vector<const check::Case *> Shared() {
    std::vector<const check::Case *> shared;
    for (const check::Case &c : check::Cases())
        if (!c.serial) shared.push_back(&c);
    return shared;
}

int Usage(const char *wrong) {
    std::fprintf(stderr, "animelogon_tests: %s\n"
                         "usage: animelogon_tests [--part <i>/<n> | --part serial] [--list] [--times]\n", wrong);
    return 2;
}

}  // namespace

namespace check {

int RunAll(int argc, char **argv) {
    int index = 0, parts = 0;  // --part i/n
    bool serial = false, list = false, times = false;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--list")) {
            list = true;
        } else if (!std::strcmp(argv[i], "--times")) {
            times = true;
        } else if (!std::strcmp(argv[i], "--part") && i + 1 < argc) {
            const char *which = argv[++i];
            char end = 0;
            if (!std::strcmp(which, "serial")) serial = true;
            else if (std::sscanf(which, "%d/%d%c", &index, &parts, &end) != 2 || parts < 1 || index < 1 || index > parts)
                return Usage("--part takes <i>/<n>, with i from 1 to n, or serial");
        } else {
            return Usage((std::string("not an argument this takes: ") + argv[i]).c_str());
        }
    }

    // What this run takes, in the order the tests were registered.
    std::vector<const Case *> chosen;
    if (serial) {
        for (const Case &c : Cases())
            if (c.serial) chosen.push_back(&c);
    } else if (parts) {
        const std::vector<const Case *> shared = Shared();
        std::vector<double> costs;
        for (const Case *c : shared) costs.push_back(CostOf(c->name));
        const std::vector<int> part = Parts(costs, parts);
        double seconds = 0;
        for (size_t i = 0; i < shared.size(); ++i)
            if (part[i] == index - 1) chosen.push_back(shared[i]), seconds += costs[i];
        if (!list) std::printf("part %d of %d: %zu tests, about %.0f s\n", index, parts, chosen.size(), seconds);
    } else {
        for (const Case &c : Cases()) chosen.push_back(&c);
    }
    const char *only = std::getenv("ANIMELOGON_TESTS");
    if (only && *only) chosen.erase(std::remove_if(chosen.begin(), chosen.end(), [&](const Case *c) { return !std::strstr(c->name, only); }),
                                    chosen.end());
    if (list) {
        for (const Case *c : chosen) std::printf("%s\n", c->name);
        return 0;
    }

    LARGE_INTEGER frequency{};
    QueryPerformanceFrequency(&frequency);
    std::vector<std::pair<double, const char *>> slow;
    for (const Case *c : chosen) {
        const int before = Failures();
        LARGE_INTEGER start{}, end{};
        QueryPerformanceCounter(&start);
        c->run();
        QueryPerformanceCounter(&end);
        const double seconds = (double)(end.QuadPart - start.QuadPart) / (double)frequency.QuadPart;
        if (times) {
            std::printf("%s  %s  %.2f s\n", Failures() == before ? "ok  " : "FAIL", c->name, seconds);
            if (seconds >= kListedFrom) slow.push_back({seconds, c->name});
        } else {
            std::printf("%s  %s\n", Failures() == before ? "ok  " : "FAIL", c->name);
        }
        std::fflush(stdout);  // so that a test that crashes the run is the one after the last line
    }
    if (times) {
        std::stable_sort(slow.begin(), slow.end(), [](const auto &a, const auto &b) { return a.first > b.first; });
        std::printf("The tests that took %.1f s or more, as runner.cpp's kCosts lists them:\n", kListedFrom);
        for (const auto &[seconds, name] : slow) std::printf("    {\"%s\", %.2f},\n", name, seconds);
    }
    std::printf("%d failure(s)\n", Failures());
    return Failures() ? 1 : 0;
}

}  // namespace check

// Every test is in exactly one part, however many there are, and no part holds much more than its share.
TEST(EveryTestIsInOnePartAndThePartsCostAlike) {
    const std::vector<const check::Case *> shared = Shared();
    std::vector<double> costs;
    for (const check::Case *c : shared) costs.push_back(CostOf(c->name));
    const double total = std::accumulate(costs.begin(), costs.end(), 0.0);
    const double dearest = costs.empty() ? 0.0 : *std::max_element(costs.begin(), costs.end());
    for (const int parts : {1, 2, 3, 8, 9, 64}) {
        const std::vector<int> part = Parts(costs, parts);
        CHECK(part.size() == shared.size());
        std::vector<double> held(parts, 0.0);
        for (size_t i = 0; i < part.size(); ++i) {
            CHECK(part[i] >= 0 && part[i] < parts);
            if (part[i] >= 0 && part[i] < parts) held[part[i]] += costs[i];
        }
        CHECK(*std::max_element(held.begin(), held.end()) <= total / parts + dearest + 1e-9);
        CHECK(Parts(costs, parts) == part);  // the same parts every time
    }
    // One test a part: each in a part of its own.
    std::vector<int> each = Parts(costs, (int)costs.size());
    std::sort(each.begin(), each.end());
    for (size_t i = 0; i < each.size(); ++i) CHECK(each[i] == (int)i);
    // The names kCosts gives are tests' (a stale one only puts the parts out of balance).
    for (const Cost &c : kCosts) {
        const bool there = std::any_of(check::Cases().begin(), check::Cases().end(), [&](const check::Case &t) { return !std::strcmp(t.name, c.name); });
        if (!there) std::printf("  kCosts names %s, which is no test here\n", c.name);
    }
}
