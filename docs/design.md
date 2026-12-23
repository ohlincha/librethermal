# LibreThermal: design (draft, 2026-12-21)

Analysis only (no instrument control) of thermogravimetry (TGA/TG, with DTG) and differential scanning
calorimetry (DSC), for battery materials first: binder burn-off (PVDF, CMC), carbon content, residual solvent and
water, lithium salts, separator melting and shrinkage. One program for every thermal instrument (lab rule: one
program per kind of instrument), with one reader per vendor's files. C++17/Qt6 like the others; the analysis in
`src/core` so that other programs can link it.

## Files
- **First:** text/CSV exports (columns found by header words and units: time, temperature, mass mg or %,
  heat flow mW or W/g; comma or decimal comma; several segments). Every vendor's software exports text.
- **Then:** the lab's vendor files, once a real file is in hand (which instrument? see Questions). Readers are
  written from files only, never from vendor code.
- Our own files: a run as JSON (data + method + results), opened like a fresh measurement (File ▸ Open).

## TGA
- Mass in % of the initial (or of the mass at a chosen temperature, e.g. after drying at 120 °C), DTG
  (Savitzky–Golay derivative, smoothing shown), steps found from DTG peaks; per step: onset and endset (tangent
  construction), peak temperature, mass loss %, residue at the end.
- Atmosphere per segment (inert / air) from the file or entered: a step's meaning depends on it (carbon burns
  only in air).
- A hold after the ramp with a mass loss has its own row (carbon burnt in air after an inert ramp).
- Assignment helpers for battery materials: known steps with their temperature windows (each from a verified
  literature source before it ships), shown as suggestions, never as facts.
- Compare runs (overlay, aligned on temperature); a method is a saved set of step windows.

## DSC
- Baseline (linear or sigmoidal under a peak), peak onset, peak, end, enthalpy (J/g) from the peak area, glass
  transition (midpoint, ΔCp); heating/cooling segments separate.
- Separator checks: melting onset and peak (PE ~ 130 °C, PP ~ 160 °C; references verified before use).

## Checks and answers
- src/core/checks: the findings (Note / Warning / Stop; a Stop blocks the result), kept in the run file.
- src/core/assess: what is shown. At most three answers per analysis, marks at the numbers, tables for Details; the same
  words in the window, report, CLI and run file (`results.assessment`). A fault marks a number from 10 % of its value on
  (`kMatters`); the answer and each number tell only the fault with the largest effect (`Mark::effect`), Details all. A
  glass-transition window without a result fails only its own row. The effect of a missing blank is estimated for the run (`blankShiftMg`).

## Standards (general principles; the programme follows their definitions)
- ISO 11358-1:2022, Plastics — Thermogravimetry (TG) of polymers — Part 1: General principles.
- ISO 11357-1:2023, Plastics — Differential scanning calorimetry (DSC) — Part 1: General principles.
- ASTM E2550-26, Thermal stability by thermogravimetry (onset as a screening value only).

## Offline simulator
Simulated TGA of an LFP cathode (water, PVDF, carbon in air) and a DSC of a PE/PP separator, accelerated, so the
whole program can be tried without files.

## Questions
1. Which TGA and DSC instruments does the lab use (make/model), and can someone send one exported file and one
   native file of each? (The readers wait for real files.)
2. Are TGA runs on electrode material done in air, nitrogen/argon, or both?
