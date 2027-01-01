/**
 * @file Genome.cpp
 * @brief Genome::random, mutate and distance (contracts in Genome.h).
 *
 * In random() and mutate() the draws come in a fixed order that is part of the simulation [rng], so the code
 * runs in the order genes were ADDED, not in Genome.h's grouping. New genes go at the end of both.
 */
#include "Genome.h"
#include "Tuning.h"      // gene ranges (Tune::Range start / limit), MUTATION_*, DISTANCE_WEIGHT
#include <algorithm>
#include <cmath>
#include <limits>
#include <type_traits>

// ==================================================================== compile-time checks and scales

// Each integer gene's limits must fit its field, or mutation silently wraps the value.
template <class Field, class T> constexpr bool fits(const Tune::Range<T>& r) {
	return double(r[0]) >= double(std::numeric_limits<Field>::lowest()) && double(r[1]) <= double(std::numeric_limits<Field>::max());
}
static_assert(fits<decltype(Genome::targetLength)>(Tune::LENGTH.limit) && fits<decltype(Genome::matureLength)>(Tune::MATURE_LENGTH.limit)
	&& fits<decltype(Genome::growInterval)>(Tune::GROW_INTERVAL.limit) && fits<decltype(Genome::growThreshold)>(Tune::GROW_THRESHOLD.limit)
	&& fits<decltype(Genome::biteSize)>(Tune::BITE.limit) && fits<decltype(Genome::layThreshold)>(Tune::LAY_THRESHOLD.limit)
	&& fits<decltype(Genome::layInterval)>(Tune::LAY_INTERVAL.limit) && fits<decltype(Genome::eggEnergy)>(Tune::EGG_ENERGY.limit)
	&& fits<decltype(Genome::healThreshold)>(Tune::HEAL_THRESHOLD.limit) && fits<decltype(Genome::healRate)>(Tune::HEAL_RATE.limit),
	"every integer gene's limits must fit its Genome field");

// Mutation scale of each float gene: mutate() steps by up to MUTATION_STEP x this and distance() counts in
// the same unit, so the two cannot drift apart.
static constexpr float AGILITY_SCALE = Tune::AGILITY.start[1];
static constexpr float MOVE_WEIGHT_SCALE = Tune::MOVE_WEIGHT.start[1] + Tune::MOVE_WEIGHT_BONUS;
static constexpr float MAINTENANCE_SCALE = Tune::MAINTENANCE.start[1];

// diet steps by its whole limit range, not its start range: founders start near plants only, and a lineage must
// be able to cross to meat (one mutation moves it by up to MUTATION_STEP of the way).
static constexpr float DIET_SCALE = Tune::DIET.limit[1] - Tune::DIET.limit[0];
// ==================================================================== step helpers

namespace {
	/** Nonzero integer step of 1..max(1, MUTATION_STEP x value), either sign. Two draws: size, then sign. */
	int intStep(std::mt19937& rng, int value) {
		const int most = std::max(1, int(float(value) * Tune::MUTATION_STEP));
		const int size = 1 + int(rng() % uint32_t(most));
		return (rng() & 1u) ? size : -size;
	}

	/** Float step uniform in +-MUTATION_STEP x scale. One draw. */
	float floatStep(std::mt19937& rng, std::uniform_real_distribution<float>& u01, float scale) {
		return (2.0f * u01(rng) - 1.0f) * Tune::MUTATION_STEP * scale;
	}

	/** Steps from 0 to integer value v: v up to K = 1 / MUTATION_STEP, K + K ln(v / K) above (continuous at K). */
	double stepPosition(double v) {
		const double k = 1.0 / double(Tune::MUTATION_STEP);
		return v <= k ? v : k + k * std::log(v / k);
	}

	/** Steps between two integer gene values (exactly symmetric). */
	double intSteps(double a, double b) { return std::fabs(stepPosition(a) - stepPosition(b)); }

	/** Steps between two float gene values with mutation scale `scale` (0 if it cannot mutate). */
	double floatSteps(double a, double b, float scale) {
		const double step = double(Tune::MUTATION_STEP) * double(scale);
		return step > 0.0 ? std::fabs(a - b) / step : 0.0;
	}
}

// ==================================================================== random

Genome Genome::random(std::mt19937& rng) {
	std::uniform_real_distribution<float> u01(0.0f, 1.0f);
	Genome g;
	// ---- original genes: body, growth, movement, eating
	g.period = uint8_t(1 + rng() % PATTERN_SLOTS);
	for (int i = 0; i < PATTERN_SLOTS; ++i) g.pattern[i] = uint8_t(T_MOVER + rng() % (T_OFFENSE - T_MOVER + 1));
	g.targetLength = uint8_t(Tune::LENGTH.start[0] + rng() % uint32_t(Tune::LENGTH.start[1] - Tune::LENGTH.start[0] + 1));
	g.growInterval = uint8_t(Tune::GROW_INTERVAL.start[0] + rng() % uint32_t(Tune::GROW_INTERVAL.start[1] - Tune::GROW_INTERVAL.start[0] + 1));
	g.agility = Tune::AGILITY.start[0] + (Tune::AGILITY.start[1] - Tune::AGILITY.start[0]) * u01(rng);
	const float weightRange = Tune::MOVE_WEIGHT.start[1] - Tune::MOVE_WEIGHT.start[0];
	for (int i = 0; i < MOVE_OPTIONS; ++i) g.moveWeight[i] = Tune::MOVE_WEIGHT.start[0] + weightRange * u01(rng);
	static const int dominant[6] = { 0, 1, 2, 4, 5, 6 };   // straight, 60L, 120L, 120R, 60R, stay: never backward (3)
	g.moveWeight[dominant[rng() % 6]] += Tune::MOVE_WEIGHT_BONUS;
	g.biteSize = uint16_t(Tune::BITE.start[0] + rng() % uint32_t(Tune::BITE.start[1] - Tune::BITE.start[0] + 1));
	g.growThreshold = uint8_t(Tune::GROW_THRESHOLD.start[0] + rng() % uint32_t(Tune::GROW_THRESHOLD.start[1] - Tune::GROW_THRESHOLD.start[0] + 1));
	// ---- reproduction (R1); matureLength after targetLength, which bounds it
	const int matureMin = std::min(Tune::MATURE_LENGTH.start[0], int(g.targetLength));
	g.matureLength = uint8_t(matureMin + rng() % uint32_t(g.targetLength - matureMin + 1));
	g.layThreshold = uint8_t(Tune::LAY_THRESHOLD.start[0] + rng() % uint32_t(Tune::LAY_THRESHOLD.start[1] - Tune::LAY_THRESHOLD.start[0] + 1));
	g.layInterval = uint16_t(Tune::LAY_INTERVAL.start[0] + rng() % uint32_t(Tune::LAY_INTERVAL.start[1] - Tune::LAY_INTERVAL.start[0] + 1));
	g.eggEnergy = uint16_t(Tune::EGG_ENERGY.start[0] + rng() % uint32_t(Tune::EGG_ENERGY.start[1] - Tune::EGG_ENERGY.start[0] + 1));
	// ---- health (H1)
	g.healThreshold = uint8_t(Tune::HEAL_THRESHOLD.start[0] + rng() % uint32_t(Tune::HEAL_THRESHOLD.start[1] - Tune::HEAL_THRESHOLD.start[0] + 1));
	g.healRate = uint16_t(Tune::HEAL_RATE.start[0] + rng() % uint32_t(Tune::HEAL_RATE.start[1] - Tune::HEAL_RATE.start[0] + 1));
	// ---- ageing (HP3)
	g.maintenance = Tune::MAINTENANCE.start[0] + (Tune::MAINTENANCE.start[1] - Tune::MAINTENANCE.start[0]) * u01(rng);
	// ---- diet (K2a)
	g.diet = Tune::DIET.start[0] + (Tune::DIET.start[1] - Tune::DIET.start[0]) * u01(rng);	
	// ---- new genes go here
	return g;
}

// ==================================================================== mutate

void Genome::mutate(std::mt19937& rng) {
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

	// ---- original genes: body, growth, movement, eating
	stepInt(period, 1, PATTERN_SLOTS);
	for (int i = 0; i < PATTERN_SLOTS; ++i) {                // a slot switches to one of the OTHER middle types
		if (u01(rng) >= Tune::MUTATION_RATE) continue;
		const int pick = T_MOVER + int(rng() % uint32_t(T_OFFENSE - T_MOVER));   // one of the 3 others ...
		pattern[i] = uint8_t(pick >= pattern[i] ? pick + 1 : pick);          // ... by skipping the current one
	}
	stepInt(targetLength, Tune::LENGTH.limit[0], Tune::LENGTH.limit[1]);
	stepInt(growInterval, Tune::GROW_INTERVAL.limit[0], Tune::GROW_INTERVAL.limit[1]);
	stepInt(growThreshold, Tune::GROW_THRESHOLD.limit[0], Tune::GROW_THRESHOLD.limit[1]);
	stepFloat(agility, AGILITY_SCALE, Tune::AGILITY.limit[0], Tune::AGILITY.limit[1]);
	stepInt(biteSize, Tune::BITE.limit[0], Tune::BITE.limit[1]);
	// ---- reproduction (R1); the upper bound never drops below the floor, even for a hand-made worm shorter
	//      than LENGTH.limit[0], and the final min() restores matureLength <= targetLength [genome]
	stepInt(matureLength, Tune::MATURE_LENGTH.limit[0], std::max(int(targetLength), Tune::MATURE_LENGTH.limit[0]));
	stepInt(layThreshold, Tune::LAY_THRESHOLD.limit[0], Tune::LAY_THRESHOLD.limit[1]);
	stepInt(layInterval, Tune::LAY_INTERVAL.limit[0], Tune::LAY_INTERVAL.limit[1]);
	stepInt(eggEnergy, Tune::EGG_ENERGY.limit[0], Tune::EGG_ENERGY.limit[1]);
	for (float& w : moveWeight)                              // (an original gene, drawn here)
		stepFloat(w, MOVE_WEIGHT_SCALE, Tune::MOVE_WEIGHT.limit[0], Tune::MOVE_WEIGHT.limit[1]);
	// ---- health (H1)
	stepInt(healThreshold, Tune::HEAL_THRESHOLD.limit[0], Tune::HEAL_THRESHOLD.limit[1]);
	stepInt(healRate, Tune::HEAL_RATE.limit[0], Tune::HEAL_RATE.limit[1]);
	// ---- ageing (HP3)
	stepFloat(maintenance, MAINTENANCE_SCALE, Tune::MAINTENANCE.limit[0], Tune::MAINTENANCE.limit[1]);
	// ---- diet (K2a)
	stepFloat(diet, DIET_SCALE, Tune::DIET.limit[0], Tune::DIET.limit[1]);
	// ---- new genes go here
	matureLength = std::min(matureLength, targetLength);   // last: targetLength may have shrunk below it [genome]
}

// ==================================================================== distance

double Genome::distance(const Genome& a, const Genome& b) {
	const Tune::DistanceWeights& w = Tune::DISTANCE_WEIGHT;
	double sum = 0.0;
	auto add = [&](float weight, double steps) { sum += double(weight) * steps; };
	// body plan
	add(w.period, intSteps(a.period, b.period));
	for (int i = 0; i < PATTERN_SLOTS; ++i) add(w.pattern, a.pattern[i] != b.pattern[i] ? 1.0 : 0.0);   // every slot, used or not
	// growth and maturity
	add(w.targetLength, intSteps(a.targetLength, b.targetLength));
	add(w.matureLength, intSteps(a.matureLength, b.matureLength));
	add(w.growInterval, intSteps(a.growInterval, b.growInterval));
	add(w.growThreshold, intSteps(a.growThreshold, b.growThreshold));
	// movement and eating
	add(w.agility, floatSteps(a.agility, b.agility, AGILITY_SCALE));
	for (int i = 0; i < MOVE_OPTIONS; ++i) add(w.moveWeight, floatSteps(a.moveWeight[i], b.moveWeight[i], MOVE_WEIGHT_SCALE));
	add(w.biteSize, intSteps(a.biteSize, b.biteSize));
	// reproduction
	add(w.layThreshold, intSteps(a.layThreshold, b.layThreshold));
	add(w.layInterval, intSteps(a.layInterval, b.layInterval));
	add(w.eggEnergy, intSteps(a.eggEnergy, b.eggEnergy));
	// health and ageing
	add(w.healThreshold, intSteps(a.healThreshold, b.healThreshold));
	add(w.healRate, intSteps(a.healRate, b.healRate));
	add(w.maintenance, floatSteps(a.maintenance, b.maintenance, MAINTENANCE_SCALE));
	// diet
	add(w.diet, floatSteps(a.diet, b.diet, DIET_SCALE));
	return sum;
}
