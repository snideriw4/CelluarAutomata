/**
 * @file Genome.cpp
 * @brief Out-of-line members of Genome. The contract for each function is
 *        documented in Genome.h.
 */
#include "Genome.h"
#include "Tuning.h"      // the genome ranges: LENGTH_*, GROW_INTERVAL_*, AGILITY_MAX, MOVE_WEIGHT_*, BITE_*, GROW_THRESHOLD_*

Genome Genome::random(std::mt19937& rng) {
	// The ORDER of these draws is part of the simulation's behavior (I11): append new genes at the end.
	std::uniform_real_distribution<float> u01(0.0f, 1.0f);
	Genome g;
	g.period = uint8_t(1 + rng() % PATTERN_SLOTS);
	for (int i = 0; i < PATTERN_SLOTS; ++i) g.pattern[i] = uint8_t(T_MOVER + rng() % (T_OFFENSE - T_MOVER + 1));
	g.targetLength = uint8_t(Tune::LENGTH_MIN + rng() % uint32_t(Tune::LENGTH_MAX - Tune::LENGTH_MIN + 1));
	g.growInterval = uint8_t(Tune::GROW_INTERVAL_MIN + rng() % uint32_t(Tune::GROW_INTERVAL_MAX - Tune::GROW_INTERVAL_MIN + 1));
	g.agility = Tune::AGILITY_MAX * u01(rng);
	const float weightRange = Tune::MOVE_WEIGHT_MAX - Tune::MOVE_WEIGHT_MIN;
	for (int i = 0; i < MOVE_OPTIONS; ++i) g.moveWeight[i] = Tune::MOVE_WEIGHT_MIN + weightRange * u01(rng);
	static const int dominant[6] = { 0, 1, 2, 4, 5 , 6};     // straight, 60L, 120L, 120R, 60R, stay: never backward (3)
	g.moveWeight[dominant[rng() % 6]] += Tune::MOVE_WEIGHT_BONUS;
	g.biteSize = uint16_t(Tune::BITE_MIN + rng() % uint32_t(Tune::BITE_MAX - Tune::BITE_MIN + 1));
	g.growThreshold = uint8_t(Tune::GROW_THRESHOLD_MIN + rng() % uint32_t(Tune::GROW_THRESHOLD_MAX - Tune::GROW_THRESHOLD_MIN + 1));
	return g;
}
