# Changes

## 0.1.6 (26 December 2026)

DSC only; TGA results are unchanged. Enthalpies with the linear baseline (the default) are unchanged.

- **Corrected: enthalpies with the sigmoidal baseline on a sloping heat flow.** Good lines beside the peak could be refused and replaced by level ones; ΔH was then up to about 25 % wrong. A line is now judged by whether it meets the signal, is straight, and fits the line on the other side.
- **Corrected: two or more overlapping peaks in one window.** Onset and endset were those of the steepest flank, often of the second peak. The onset is now that of the first peak, the endset that of the last, and the row says so.
- **Corrected: ΔCp of a glass transition on cooling had the wrong sign.** It is now positive when Cp is higher above the transition, on heating and on cooling.
- Onsets of narrow peaks (up to 0.2 °C too low) and of samples whose temperature stalls while they melt or crystallise (up to 0.6 °C off).
- Unevenly sampled runs: the 5 K beside a peak are 5 K, whatever the sampling.
- When the baseline leaves ΔH open by 5 % or more, the peak's row says by how much.

## 0.1.5 (26 December 2026)

- The simulated runs are standards: calcium oxalate monohydrate (TGA), indium and tin (DSC).

## 0.1.4 (26 December 2026)

- `librethermal-cli --remote COMMAND` drives the open window: files, pages, every setting, tables, reports, pictures. See AGENTS.md.
- Every number says what it is and of what: basis of the mass %, extrapolated onset and endset, ΔH per gram of sample, segment number of each DSC event. Column titles have tooltips.
- "Sign" is now "Exothermic direction"; "Clear" is "Close run".
- **Corrected: enthalpies with the sigmoidal baseline when two DSC peaks lie close together.** The tangent beside one peak could lie on the flank of the other; ΔH then came out far too large (in the simulated run 85 instead of 55 J/g). Such a tangent is no longer used, and the program says so. The linear baseline, which is the default, was right. All other calculations are unchanged.

## 0.1.3 (24 December 2026)

- The simulated DSC run has a new name; nothing else changed.

## 0.1.2 (23 December 2026)

- Opens TA Instruments files (Q series `.001`; TRIOS `.tri` and `.xls` exports of a TGA).
- A mass loss in air after an inert ramp has its own row, so carbon and ash are told apart.
- Warnings are shown at the number they concern, with two short answers per run.
