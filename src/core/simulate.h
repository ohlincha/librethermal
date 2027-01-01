#pragma once
// The offline simulator: synthetic runs for trying the program without files. The step and peak positions, sizes
// and shapes are ILLUSTRATIVE VALUES chosen to look like the named materials, not literature data.
#include "core/run.h"

namespace thermal {

// TGA of calcium oxalate monohydrate: 5 min at 30 °C, then 10 K/min to 1000 °C; 10 mg; 1 point/s; blank subtracted.
// Steps: water, carbon monoxide, carbon dioxide; the losses follow from the formula, the temperatures are typical.
Run simulateTga(Atmosphere atmosphere = Atmosphere::Air, unsigned seed = 1);

// The simulated TGA steps (for the tests): centre (°C), mass loss (% of the initial mass)
struct SimStep { double centre, lossPct; };
QVector<SimStep> simulatedTgaSteps(Atmosphere atmosphere = Atmosphere::Air);

// DSC of indium and tin side by side, half of the mass each: 2 min at 25 °C, heating to 260 °C and cooling to 25 °C at 10 K/min; 5 mg; mW, exo up.
// Melting at 156.6 °C (indium, 28.6 J/g) and 231.93 °C (tin, 56.57 J/g, NBS SRM 2220) on heating, crystallisation on cooling.
Run simulateDsc(unsigned seed = 1);
struct SimPeak { double centre, enthalpy; };   // °C, J/g (endothermic positive)
QVector<SimPeak> simulatedDscHeatingPeaks();

// Polymers on silica (that loses nothing), in N2 without a blank run: one or two reactions of order n for each,
// illustrative kinetics. kind: 0 polystyrene (one step), 1 PVC (HCl, then the polyene), 2 EVA (acetic acid, then the
// backbone), 3 polycarbonate (one step, char).
struct SimReaction { double peakC, energyKJ, order, share; };   // peak at 10 K/min; share of the polymer's loss
struct SimPolymer { const char *name; int steps; SimReaction step[2]; double residuePct; };
SimPolymer simulatedPolymer(int kind);
struct SimMixture {
    double wt[4] = {0, 0, 0, 0};       // wt% of each
    double rate = 10;                  // K/min
    double driftPct = 0.15;            // buoyancy: seeming gain up to 700 °C, % of the sample
    double noisePct = 0.01;
    double waterPct = 0;               // leaves near 90 °C
    double extraPct = 0, extraC = 540, extraWidth = 14;   // a loss that is no polymer
    double matrixShiftK = 0;           // the polymer decomposes this much later than when pure
    double energyFactor = 1;           // of the activation energies: broader or narrower than the pure polymer
    double residueShiftPct = 0;        // more or less residue beside the filler, % of the polymer
    double fillerPct = 0;              // a slow loss of the filler from 200 to 700 °C
    double massMg = 15;
};
Run simulateMixture(const QString &name, const SimMixture &m, unsigned seed = 1);

}  // namespace thermal
