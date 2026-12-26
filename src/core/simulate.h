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
// Melting at 156.6 °C (indium, 28.6 J/g) and 231.9 °C (tin, 60.4 J/g) on heating, crystallisation on cooling.
Run simulateDsc(unsigned seed = 1);
struct SimPeak { double centre, enthalpy; };   // °C, J/g (endothermic positive)
QVector<SimPeak> simulatedDscHeatingPeaks();

}  // namespace thermal
