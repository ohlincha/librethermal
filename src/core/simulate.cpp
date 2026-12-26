#include "core/noise.h"
#include "core/simulate.h"

#include <random>

namespace thermal {

namespace {
constexpr double kPi = 3.14159265358979323846;
double logistic(double T, double c, double w) { return 1 / (1 + std::exp(-(T - c) / w)); }
double gauss(double T, double c, double s) { return std::exp(-0.5 * (T - c) * (T - c) / (s * s)) / (s * std::sqrt(2 * kPi)); }
}  // namespace

QVector<SimStep> simulatedTgaSteps(Atmosphere atm) {
    // CaC2O4·H2O (146.11 g/mol) loses H2O (18.015), CO (28.010) and CO2 (44.009); CaO stays (38.4 %)
    const bool air = atm == Atmosphere::Air;
    return {{165, 12.33}, {air ? 480. : 500., 19.17}, {air ? 740. : 760., 30.12}};
}

Run simulateTga(Atmosphere atm, unsigned seed) {
    Run r;
    r.name = QStringLiteral("Calcium oxalate, simulated");
    r.format = QStringLiteral("simulated");
    r.sampleMass = 10.0;
    r.blankCorrected = Stated::Yes;
    std::mt19937 rng(seed);
    const Normal mNoise{0, 0.0015}, tNoise{0, 0.02};
    const double widths[] = {8, 8, 14};   // logistic width (K) of each step
    const QVector<SimStep> steps = simulatedTgaSteps(atm);
    const double hold = 300, rate = 10.0 / 60, T0 = 30, T1 = 1000;
    const double total = hold + (T1 - T0) / rate;
    for (double t = 0; t <= total + 1e-9; t += 1) {
        const double T = t < hold ? T0 : T0 + (t - hold) * rate;
        double f = 1;
        for (int k = 0; k < steps.size(); ++k) f -= steps[k].lossPct / 100 * logistic(T, steps[k].centre, widths[k]);
        r.time << t;
        r.temp << T + tNoise(rng);
        r.mass << r.sampleMass * f + mNoise(rng);
    }
    r.notes << QStringLiteral("Simulated run: illustrative values, not measured data.");
    detectSegments(&r);
    for (Segment &g : r.segments) g.atmosphere = atm;
    return r;
}

QVector<SimPeak> simulatedDscHeatingPeaks() { return {{156.6, 14.3}, {231.9, 30.2}}; }

Run simulateDsc(unsigned seed) {
    Run r;
    r.name = QStringLiteral("Indium and tin, simulated");
    r.format = QStringLiteral("simulated");
    r.sampleMass = 5.0;
    r.exoUp = Stated::Yes;
    r.blankCorrected = Stated::Yes;
    std::mt19937 rng(seed);
    const Normal noise{0, 0.002}, tNoise{0, 0.01};
    const double beta = 10.0 / 60, hold = 120, T0 = 25, T1 = 260;
    const double ramp = (T1 - T0) / beta;
    const QVector<SimPeak> melt = simulatedDscHeatingPeaks();
    const double meltSigma[] = {1.2, 1.4};
    const SimPeak cryst[] = {{152, 14.3}, {203, 30.2}};   // on cooling, exothermic, below the melting points
    const double crystSigma[] = {1.0, 1.2};
    for (double t = 0; t <= hold + 2 * ramp + 1e-9; t += 0.5) {
        double T, b;   // temperature, signed rate (K/s)
        if (t < hold) T = T0, b = 0;
        else if (t < hold + ramp) T = T0 + (t - hold) * beta, b = beta;
        else T = T1 - (t - hold - ramp) * beta, b = -beta;
        const double cp = 0.23 + 0.0001 * (T - 25);   // J/(g K), smooth
        double endo = cp * b;                        // W/g, endothermic positive
        if (b > 0)
            for (int k = 0; k < 2; ++k) endo += melt[k].enthalpy * beta * gauss(T, melt[k].centre, meltSigma[k]);
        if (b < 0)
            for (int k = 0; k < 2; ++k) endo -= cryst[k].enthalpy * beta * gauss(T, cryst[k].centre, crystSigma[k]);
        r.time << t;
        r.temp << T + tNoise(rng);
        r.heatFlow << -endo * r.sampleMass + noise(rng);   // mW, exo up
    }
    r.notes << QStringLiteral("Simulated run: illustrative values, not measured data.");
    detectSegments(&r);
    for (Segment &g : r.segments) g.atmosphere = Atmosphere::Inert;
    return r;
}

}  // namespace thermal
