/**
 * @file main.cpp
 * @brief Entry point of the SimTests console project: runs every test group and reports a
 *        summary. Exit code 0 = all checks passed, 1 = a check failed. Pending checks (such as an
 *        unrecorded golden fingerprint) do not fail the run but are reported loudly.
 *
 * Groups, in order (each in its own file, all sharing the fixtures in TestHarness.h):
 *   world   WorldTests.cpp   geometry, genomes and mutation, spawning and clear, movement, contests
 *   ground  GroundTests.cpp  food production and seeding, diffusion, fertility, maps, terrain, food capacity, rough ground
 *   energy  EnergyTests.cpp  eating, growth, metabolism, starvation, death and overflow
 *   life    LifeTests.cpp    laying, lineage, census
 *   system  SystemTests.cpp  validator soak, corruption catalogue, regression goldens
 * Unit groups run first, so a broken rule is reported by the test that pins it down before the
 * long system runs report its side effects.
 * Dependencies: TestHarness.h. Builds and runs with no graphics library.
 */
#include <cstdio>
#include "TestHarness.h"

int main() {
    th::Stats stats;
    th::runWorldTests(stats);
    th::runGroundTests(stats);
    th::runEnergyTests(stats);
    th::runLifeTests(stats);
    th::runSystemTests(stats);

    std::printf("\n%d checks, %d failed, %d pending\n", stats.checks, stats.failures, stats.pending);
    std::printf("%s\n", stats.failures ? "RESULT: FAILED"
        : (stats.pending ? "RESULT: PASSED (with pending items)" : "RESULT: PASSED"));
    return stats.failures ? 1 : 0;
}
