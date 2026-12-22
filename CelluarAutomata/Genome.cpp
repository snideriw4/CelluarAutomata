/**
 * @file Genome.cpp
 * @brief Out-of-line members of Genome. The contract for each function is
 *        documented in Genome.h.
 */
#include "Genome.h"
#include "Tuning.h"      // the genome ranges: LENGTH_*, GROW_INTERVAL_*, AGILITY_MAX, MOVE_WEIGHT_*, BITE_*, GROW_THRESHOLD_*
#include <algorithm>
#include <cmath>
#include <limits>
#include <type_traits>

 // Each gene's limits must fit the type that stores it, or mutation silently wraps the value.
template <class Field, class T> constexpr bool fits(const Tune::Range<T>& r) {
	return double(r[0]) >= double(std::numeric_limits<Field>::lowest()) && double(r[1]) <= double(std::numeric_limits<Field>::max());
}
static_assert(fits<decltype(Genome::targetLength)>(Tune::LENGTH.limit) && fits<decltype(Genome::matureLength)>(Tune::MATURE_LENGTH.limit)
	&& fits<decltype(Genome::growInterval)>(Tune::GROW_INTERVAL.limit) && fits<decltype(Genome::growThreshold)>(Tune::GROW_THRESHOLD.limit)
	&& fits<decltype(Genome::biteSize)>(Tune::BITE.limit) && fits<decltype(Genome::layThreshold)>(Tune::LAY_THRESHOLD.limit)
	&& fits<decltype(Genome::layInterval)>(Tune::LAY_INTERVAL.limit) && fits<decltype(Genome::eggEnergy)>(Tune::EGG_ENERGY.limit)
	&& fits<decltype(Genome::healThreshold)>(Tune::HEAL_THRESHOLD.limit) && fits<decltype(Genome::healRate)>(Tune::HEAL_RATE.limit),
	"every integer gene's limits must fit its Genome field");

// The mutation scale of each float gene: mutate() steps it by up to MUTATION_STEP x this, and
// distance() counts its steps in the same unit, so the two cannot drift apart.
static constexpr float AGILITY_SCALE = Tune::AGILITY.start[1];
static constexpr float MOVE_WEIGHT_SCALE = Tune::MOVE_WEIGHT.start[1] + Tune::MOVE_WEIGHT_BONUS;
static constexpr float MAINTENANCE_SCALE = Tune::MAINTENANCE.start[1];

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

	/**
	 * Step position of an integer gene value: the number of largest-possible mutation steps from 0 to v.
	 * Steps are 1 while MUTATION_STEP x v < 1 (v below K = 1 / MUTATION_STEP) and about MUTATION_STEP x v
	 * above, so u(v) = v up to K and K + K ln(v / K) beyond. Continuous at K.
	 */
	double stepPosition(double v) {
		const double k = 1.0 / double(Tune::MUTATION_STEP);
		return v <= k ? v : k + k * std::log(v / k);
	}

	/** Steps between two integer gene values. Symmetric exactly: |x - y| == |y - x| in floating point. */
	double intSteps(double a, double b) { return std::fabs(stepPosition(a) - stepPosition(b)); }

	/** Steps between two float gene values whose mutation step is up to MUTATION_STEP x scale (0 if it cannot mutate). */
	double floatSteps(double a, double b, float scale) {
		const double step = double(Tune::MUTATION_STEP) * double(scale);
		return step > 0.0 ? std::fabs(a - b) / step : 0.0;
	}
}

Genome Genome::random(std::mt19937& rng) {
	// The ORDER of these draws is part of the simulation's behavior (I11): append new genes at the end.
	std::uniform_real_distribution<float> u01(0.0f, 1.0f);
	Genome g;
	g.period = uint8_t(1 + rng() % PATTERN_SLOTS);
	for (int i = 0; i < PATTERN_SLOTS; ++i) g.pattern[i] = uint8_t(T_MOVER + rng() % (T_OFFENSE - T_MOVER + 1));
	g.targetLength = uint8_t(Tune::LENGTH.start[0] + rng() % uint32_t(Tune::LENGTH.start[1] - Tune::LENGTH.start[0] + 1));
	g.growInterval = uint8_t(Tune::GROW_INTERVAL.start[0] + rng() % uint32_t(Tune::GROW_INTERVAL.start[1] - Tune::GROW_INTERVAL.start[0] + 1));
	g.agility = Tune::AGILITY.start[0] + (Tune::AGILITY.start[1] - Tune::AGILITY.start[0]) * u01(rng);	const float weightRange = Tune::MOVE_WEIGHT.start[1] - Tune::MOVE_WEIGHT.start[0];
	for (int i = 0; i < MOVE_OPTIONS; ++i) g.moveWeight[i] = Tune::MOVE_WEIGHT.start[0] + weightRange * u01(rng);
	static const int dominant[6] = { 0, 1, 2, 4, 5 , 6};     // straight, 60L, 120L, 120R, 60R, stay: never backward (3)
	g.moveWeight[dominant[rng() % 6]] += Tune::MOVE_WEIGHT_BONUS;
	g.biteSize = uint16_t(Tune::BITE.start[0] + rng() % uint32_t(Tune::BITE.start[1] - Tune::BITE.start[0] + 1));
	g.growThreshold = uint8_t(Tune::GROW_THRESHOLD.start[0] + rng() % uint32_t(Tune::GROW_THRESHOLD.start[1] - Tune::GROW_THRESHOLD.start[0] + 1));
	// Reproduction genes (R1). matureLength depends on targetLength, so it is drawn after it.
	const int matureMin = std::min(Tune::MATURE_LENGTH.start[0], int(g.targetLength));
	g.matureLength = uint8_t(matureMin + rng() % uint32_t(g.targetLength - matureMin + 1));
	g.layThreshold = uint8_t(Tune::LAY_THRESHOLD.start[0] + rng() % uint32_t(Tune::LAY_THRESHOLD.start[1] - Tune::LAY_THRESHOLD.start[0] + 1));
	g.layInterval = uint16_t(Tune::LAY_INTERVAL.start[0] + rng() % uint32_t(Tune::LAY_INTERVAL.start[1] - Tune::LAY_INTERVAL.start[0] + 1));
	g.eggEnergy = uint16_t(Tune::EGG_ENERGY.start[0] + rng() % uint32_t(Tune::EGG_ENERGY.start[1] - Tune::EGG_ENERGY.start[0] + 1));
	// Health genes (H1), appended last so the draws above keep their order (I11).
	g.healThreshold = uint8_t(Tune::HEAL_THRESHOLD.start[0] + rng() % uint32_t(Tune::HEAL_THRESHOLD.start[1] - Tune::HEAL_THRESHOLD.start[0] + 1));
	g.healRate = uint16_t(Tune::HEAL_RATE.start[0] + rng() % uint32_t(Tune::HEAL_RATE.start[1] - Tune::HEAL_RATE.start[0] + 1));
	g.maintenance = Tune::MAINTENANCE.start[0] + (Tune::MAINTENANCE.start[1] - Tune::MAINTENANCE.start[0]) * u01(rng);   // HP3: appended last (I11)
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
	stepInt(targetLength, Tune::LENGTH.limit[0], Tune::LENGTH.limit[1]);
	stepInt(growInterval, Tune::GROW_INTERVAL.limit[0], Tune::GROW_INTERVAL.limit[1]);
	stepInt(growThreshold, Tune::GROW_THRESHOLD.limit[0], Tune::GROW_THRESHOLD.limit[1]);
	stepFloat(agility, AGILITY_SCALE, Tune::AGILITY.limit[0], Tune::AGILITY.limit[1]);
	stepInt(biteSize, Tune::BITE.limit[0], Tune::BITE.limit[1]);
	// Upper bound never below the floor, so the range is never inverted even for a hand-made genome whose
	// targetLength is under Tune::LENGTH.limit[0]; the min() below then restores mature <= target (I10).
	stepInt(matureLength, Tune::MATURE_LENGTH.limit[0], std::max(int(targetLength), Tune::MATURE_LENGTH.limit[0]));
	stepInt(layThreshold, Tune::LAY_THRESHOLD.limit[0], Tune::LAY_THRESHOLD.limit[1]);
	stepInt(layInterval, Tune::LAY_INTERVAL.limit[0], Tune::LAY_INTERVAL.limit[1]);
	stepInt(eggEnergy, Tune::EGG_ENERGY.limit[0], Tune::EGG_ENERGY.limit[1]);
	for (float& w : moveWeight)
		stepFloat(w, MOVE_WEIGHT_SCALE, Tune::MOVE_WEIGHT.limit[0], Tune::MOVE_WEIGHT.limit[1]);
	stepInt(healThreshold, Tune::HEAL_THRESHOLD.limit[0], Tune::HEAL_THRESHOLD.limit[1]);   // H1: appended last (I11)
	stepInt(healRate, Tune::HEAL_RATE.limit[0], Tune::HEAL_RATE.limit[1]);
	stepFloat(maintenance, MAINTENANCE_SCALE, Tune::MAINTENANCE.limit[0], Tune::MAINTENANCE.limit[1]);   // HP3: appended last (I11)
	matureLength = std::min(matureLength, targetLength);   // targetLength may have shrunk below it (I10)
}

double Genome::distance(const Genome& a, const Genome& b) {
	const Tune::DistanceWeights& w = Tune::DISTANCE_WEIGHT;
	double sum = 0.0;
	auto add = [&](float weight, double steps) { sum += double(weight) * steps; };

	add(w.period, intSteps(a.period, b.period));
	for (int i = 0; i < PATTERN_SLOTS; ++i) add(w.pattern, a.pattern[i] != b.pattern[i] ? 1.0 : 0.0);   // every slot, used or not
	add(w.targetLength, intSteps(a.targetLength, b.targetLength));
	add(w.matureLength, intSteps(a.matureLength, b.matureLength));
	add(w.growInterval, intSteps(a.growInterval, b.growInterval));
	add(w.growThreshold, intSteps(a.growThreshold, b.growThreshold));
	add(w.agility, floatSteps(a.agility, b.agility, AGILITY_SCALE));
	for (int i = 0; i < MOVE_OPTIONS; ++i) add(w.moveWeight, floatSteps(a.moveWeight[i], b.moveWeight[i], MOVE_WEIGHT_SCALE));
	add(w.biteSize, intSteps(a.biteSize, b.biteSize));
	add(w.layThreshold, intSteps(a.layThreshold, b.layThreshold));
	add(w.layInterval, intSteps(a.layInterval, b.layInterval));
	add(w.eggEnergy, intSteps(a.eggEnergy, b.eggEnergy));
	add(w.healThreshold, intSteps(a.healThreshold, b.healThreshold));
	add(w.healRate, intSteps(a.healRate, b.healRate));
	add(w.maintenance, floatSteps(a.maintenance, b.maintenance, MAINTENANCE_SCALE));
	return sum;
}