# Changes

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
