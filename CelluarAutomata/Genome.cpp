/**
 * @file Genome.cpp
 * @brief Out-of-line members of Genome. The contract for each function is
 *        documented in Genome.h.
 */
#include "Genome.h"
#include "Tuning.h"      // the genome ranges: LENGTH_*, GROW_INTERVAL_*, AGILITY_MAX, MOVE_WEIGHT_*, BITE_*, GROW_THRESHOLD_*
#include <algorithm>
#include <type_traits>

namespace {
	/** A nonzero integer step of magnitude 1..max(1, MUTATION_STEP * value), either sign (two draws). */
	int intStep(std::mt19937& rng, int value) {
		const int most = std::max(1, int(float(value) * Tune::MUTATION_STEP));
		const int size = 1 + int(rng() % uint32_t(most));    // draw 1: how far
		return (rng() & 1u) ? size : -size;                  // draw 2: which way
	}

	/** A float step, uniform in [-MUTATION_STEP * scale, +MUTATION_STEP * scale] (one draw). */
	float floatStep(std::mt19937& rng, std::uniform_real_distribution<float>& u01, float scale) {
		return (2.0f * u01(rng) - 1.0f) * Tune::MUTATION_STEP * scale;
	}
}

Genome Genome::random(std::mt19937& rng) {
	// The ORDER of these draws is part of the simulation's behavior (I11): append new genes at the end.
	std::uniform_real_distribution<float> u01(0.0f, 1.0f);
	Genome g;
	g.period = uint8_t(1 + rng() % PATTERN_SLOTS);
	for (int i = 0; i < PATTERN_SLOTS; ++i) g.pattern[i] = uint8_t(T_MOVER + rng() % (T_OFFENSE - T_MOVER + 1));
	g.targetLength = uint8_t(Tune::LENGTH_MIN + rng() % uint32_t(Tune::LENGTH_MAX - Tune::LENGTH_MIN + 1));
	g.growInterval = uint8_t(Tune::GROW_INTERVAL_MIN + rng() % uint32_t(Tune::GROW_INTERVAL_MAX - Tune::GROW_INTERVAL_MIN + 1));
	g.agility = Tune::AGILITY_MIN + (Tune::AGILITY_MAX - Tune::AGILITY_MIN) * u01(rng);	const float weightRange = Tune::MOVE_WEIGHT_MAX - Tune::MOVE_WEIGHT_MIN;
	for (int i = 0; i < MOVE_OPTIONS; ++i) g.moveWeight[i] = Tune::MOVE_WEIGHT_MIN + weightRange * u01(rng);
	static const int dominant[6] = { 0, 1, 2, 4, 5 , 6};     // straight, 60L, 120L, 120R, 60R, stay: never backward (3)
	g.moveWeight[dominant[rng() % 6]] += Tune::MOVE_WEIGHT_BONUS;
	g.biteSize = uint16_t(Tune::BITE_MIN + rng() % uint32_t(Tune::BITE_MAX - Tune::BITE_MIN + 1));
	g.growThreshold = uint8_t(Tune::GROW_THRESHOLD_MIN + rng() % uint32_t(Tune::GROW_THRESHOLD_MAX - Tune::GROW_THRESHOLD_MIN + 1));
	// Reproduction genes (R1). matureLength depends on targetLength, so it is drawn after it.
	const int matureMin = std::min(Tune::MATURE_LENGTH_MIN, int(g.targetLength));
	g.matureLength = uint8_t(matureMin + rng() % uint32_t(g.targetLength - matureMin + 1));
	g.layThreshold = uint8_t(Tune::LAY_THRESHOLD_MIN + rng() % uint32_t(Tune::LAY_THRESHOLD_MAX - Tune::LAY_THRESHOLD_MIN + 1));
	g.layInterval = uint16_t(Tune::LAY_INTERVAL_MIN + rng() % uint32_t(Tune::LAY_INTERVAL_MAX - Tune::LAY_INTERVAL_MIN + 1));
	g.eggEnergy = uint16_t(Tune::EGG_ENERGY_MIN + rng() % uint32_t(Tune::EGG_ENERGY_MAX - Tune::EGG_ENERGY_MIN + 1));
	// Health genes (H1), appended last so the draws above keep their order (I11).
	g.healThreshold = uint8_t(Tune::HEAL_THRESHOLD_MIN + rng() % uint32_t(Tune::HEAL_THRESHOLD_MAX - Tune::HEAL_THRESHOLD_MIN + 1));
	g.healRate = uint8_t(Tune::HEAL_RATE_MIN + rng() % uint32_t(Tune::HEAL_RATE_MAX - Tune::HEAL_RATE_MIN + 1));
	g.maintenance = Tune::MAINTENANCE_MIN + (Tune::MAINTENANCE_MAX - Tune::MAINTENANCE_MIN) * u01(rng);   // HP3: appended last (I11)
	return g;
}

void Genome::mutate(std::mt19937& rng) {
	// The ORDER of these draws is part of the simulation's behavior (I11). Each gene costs one
	// "does it mutate?" draw, plus its step draws only when it does. Head and tail never mutate.
	std::uniform_real_distribution<float> u01(0.0f, 1.0f);

	auto stepInt = [&](auto& gene, int lo, int hi) {
		if (u01(rng) >= Tune::MUTATION_RATE) return;
		const int v = int(gene);
		gene = static_cast<std::remove_reference_t<decltype(gene)>>(std::clamp(v + intStep(rng, v), lo, hi));
		};
	auto stepFloat = [&](float& gene, float scale, float lo, float hi) {
		if (u01(rng) >= Tune::MUTATION_RATE) return;
		gene = std::clamp(gene + floatStep(rng, u01, scale), lo, hi);
		};

	stepInt(period, 1, PATTERN_SLOTS);
	for (int i = 0; i < PATTERN_SLOTS; ++i) {                // each slot switches to one of the OTHER middle types
		if (u01(rng) >= Tune::MUTATION_RATE) continue;
		const int pick = T_MOVER + int(rng() % uint32_t(T_OFFENSE - T_MOVER));   // one of the 3 other types...
		pattern[i] = uint8_t(pick >= pattern[i] ? pick + 1 : pick);          // ...by skipping the current one
	}
	stepInt(targetLength, Tune::LENGTH_LIMIT_MIN, Tune::LENGTH_LIMIT_MAX);
	stepInt(growInterval, Tune::GROW_INTERVAL_LIMIT_MIN, Tune::GROW_INTERVAL_LIMIT_MAX);
	stepInt(growThreshold, Tune::GROW_THRESHOLD_LIMIT_MIN, Tune::GROW_THRESHOLD_LIMIT_MAX);
	stepFloat(agility, Tune::AGILITY_MAX, Tune::AGILITY_LIMIT_MIN, Tune::AGILITY_LIMIT_MAX);
	stepInt(biteSize, Tune::BITE_LIMIT_MIN, Tune::BITE_LIMIT_MAX);
	// Upper bound never below the floor, so the range is never inverted even for a hand-made genome whose
	// targetLength is under LENGTH_LIMIT_MIN; the min() below then restores mature <= target (I10).
	stepInt(matureLength, Tune::MATURE_LENGTH_LIMIT_MIN, std::max(int(targetLength), Tune::MATURE_LENGTH_LIMIT_MIN));
	stepInt(layThreshold, Tune::LAY_THRESHOLD_LIMIT_MIN, Tune::LAY_THRESHOLD_LIMIT_MAX);
	stepInt(layInterval, Tune::LAY_INTERVAL_LIMIT_MIN, Tune::LAY_INTERVAL_LIMIT_MAX);
	stepInt(eggEnergy, Tune::EGG_ENERGY_LIMIT_MIN, Tune::EGG_ENERGY_LIMIT_MAX);
	for (float& w : moveWeight)
		stepFloat(w, Tune::MOVE_WEIGHT_MAX + Tune::MOVE_WEIGHT_BONUS, Tune::MOVE_WEIGHT_LIMIT_MIN, Tune::MOVE_WEIGHT_LIMIT_MAX);
	stepInt(healThreshold, Tune::HEAL_THRESHOLD_LIMIT_MIN, Tune::HEAL_THRESHOLD_LIMIT_MAX);   // H1: appended last (I11)
	stepInt(healRate, Tune::HEAL_RATE_LIMIT_MIN, Tune::HEAL_RATE_LIMIT_MAX);
	stepFloat(maintenance, Tune::MAINTENANCE_MAX, Tune::MAINTENANCE_LIMIT_MIN, Tune::MAINTENANCE_LIMIT_MAX);   // HP3: appended last (I11)
	matureLength = std::min(matureLength, targetLength);   // targetLength may have shrunk below it (I10)
}
