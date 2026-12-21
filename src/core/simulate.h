#pragma once
// The offline simulator: synthetic runs for trying the program without files. The step and peak positions, sizes
// and shapes are ILLUSTRATIVE VALUES chosen to look like the named materials, not literature data.
#include "core/run.h"

namespace thermal {

// TGA of an LFP cathode coating: 5 min at 30 °C, then 10 K/min to 800 °C; 10 mg; 1 point/s; blank subtracted.
// Steps: adsorbed water near 100 °C, PVDF binder near 465 °C, carbon burn-off near 610 °C (air only).
Run simulateTga(Atmosphere atmosphere = Atmosphere::Air, unsigned seed = 1);

// The simulated TGA steps (for the tests): centre (°C), mass loss (% of the initial mass)
struct SimStep { double centre, lossPct; };
QVector<SimStep> simulatedTgaSteps(Atmosphere atmosphere = Atmosphere::Air);

// DSC of a PE/PP separator: 2 min at 25 °C, heating to 200 °C and cooling to 25 °C at 10 K/min; 5 mg; mW, exo up.
// Melting near 135 °C (PE) and 165 °C (PP) on heating, crystallisation on cooling.
Run simulateDsc(unsigned seed = 1);
struct SimPeak { double centre, enthalpy; };   // °C, J/g (endothermic positive)
QVector<SimPeak> simulatedDscHeatingPeaks();

}  // namespace thermal
