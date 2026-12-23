# TA Instruments TRIOS data files (.tri)

Our own description, worked out from **one file** of a TGA5500 (written by TRIOS 5.1.1). No other file, instrument or
TRIOS version has been tried. Reader: `src/core/ta_trios.cpp`. All numbers are little-endian; the names of the parts are ours.

## Chunks

Everything is a chunk inside another chunk: tag (uint16), version (1 byte), length of the content (uint32), the content,
then the two bytes 01 00 (not counted in the length). A text is a length in groups of 7 bits (low group first), then UTF-8.
An identifier is 16 bytes.

| Tag (version) | Content |
|---|---|
| 2500 (14) | the whole file; 16 more bytes follow it |
| 2508 (2) | 2014, then a preview picture (PNG) |
| 2014 (1) | number of header texts (uint32), then key and value for each |
| 35f1 (6) | (a byte 1 stands before it) 2102, then other settings (plot, calibration), not read |
| 2102 (3) | identifier, 21f2, 2011, 21f3, a byte 1, 3050, three zeros, 2108, three zeros |
| 2108 (1) | number of method steps (uint32), one 2103 for each |
| 2103 (6) | identifier, 16 zeros, 21f2, 2011, 21f3, 2104, three zeros, a byte (1: a second 2104 follows), two zeros |
| 2104 (4) | identifier, 16 bytes, number of signals (uint32), one 2100 for each, 2109, others |
| 2100 (6) | one signal, see below |
| 2011 (2) | 2010 (1): identifier, number (uint32), one 2002 (4) for each property |
| 2002 (4) | identifier of the property, 32 bytes, a byte 1, 2007 (1): a zero, 2006 (1): type, 1 (both uint32), the value |

Types of a property: 2 is a float64, 4 a text. Three are used: the text of the step ("Ramp ..."), its start time
and the sample mass.

A signal: identifier, 1 (uint32), 1 (byte), flags (uint32; not 0: only the place of a calculated signal), 21f2, number
of points n (uint32), a byte (1: values follow: 2110, n again, n float32), a byte (1: calculated from the others), two zeros.

Header texts used: `instrumenttype`, `samplename`, `rundate`, `proceduresegments` (the method), `procedurename`,
`proceduresignals` (names of the signals). The operator, project, company and serial number are not read.

## Established (in the one file)

- Every length ends exactly where the next part begins, in the header and in all parts listed above. The settings after
  2102 and the inside of 3050 were not worked out.
- The number of names in `proceduresignals` is the number of measured signals of every step, also where names repeat.
- **Time in s:** never goes back, constant sampling interval, begins at the stated start of each step; the ramp then has
  the method's rate and the hold the method's duration.
- **Temperature in °C:** follows the signal named Set Point Temperature and ends at the temperature of the method.
- **Weight:** the calculated derivative (the only signal that states a unit, % / min, in the plot settings) is the
  slope of the weight against the time, divided by the stated sample mass, to about 0.1 %.
- A step for which the method switches the storage off has all signals with no points.

## Inferred

- **The names belong to the arrays in the same order.** Supported by time, temperature, set point, weight and the
  purge flows; signals that are not used were not all checked.
- **Weight and sample mass in kg.** The arrays carry no unit. In g or mg the sample would be a few µg or less.
- The meaning of the property "sample mass": from its size, and from the calculated derivative.
- The meaning of the flags of a signal, and that the identifiers of the properties are the same in every file.
- The second 2104 of a step repeats the places of the signals and holds one array that was not needed; 2109 was all zeros.

## Checked in every file, and refused with the reason

Another version of any part, a length that does not fit, a file that is shorter or longer than its header says, a
number of names that differs from the number of signals, signals of different length, time that goes back or does not
begin at the start of the step, values that are not numbers, a ramp of up to 50 °C/min whose measured rate is more than 20 % off
(cooling may be slower), a ramp that ends more than 100 °C beyond its target and its start, a ramp that ends 273 ± 10 °C
above its target when no other ramp confirms °C, two signals named time, temperature or weight, a weight above 2 g, a first weight more than a factor 2 from the
stated sample mass, a file without weight. **DSC files are refused**: the unit and sign of their heat flow have not been
seen. A heat flow next to a weight is left out, with a note.

The unit °C counts as confirmed when a ramp ends within 20 °C of its target and the run begins below 250 °C; otherwise the
file is read with a note. Ramps stated in K or °F are converted for these checks (not seen in a file). A first weight above
200 mg is read with a note.

## Atmosphere

The method names the gas of each channel ("Blend Channel B (N2) at 50% with Channel A (N2)"). The atmosphere is set only when all
channels named have the same kind of gas (a mixture with a reactive gas, such as H2 in N2, is not taken as inert) and no step changes the gas in another way; otherwise it stays "not
stated" and the user enters it. Comments are not used. The balance flow is not named with a gas and is not considered.

# Excel exports of TRIOS (.xls)

Worked out from **five files** of one TGA5500 (TRIOS 5.1.1), all with the same method. Reader: `src/core/ta_trios_xls.cpp`;
the workbook itself (BIFF8 in an OLE compound file): `src/core/xls.cpp`. Only .xls: .xlsx is another container and is not read.

| Sheet | Content |
|---|---|
| Details | name in column A, value in column B, under headings in brackets (`[File Parameters]`, `[Procedure]`, `[Configuration]` ...) |
| one for each method step with data | row 1 the text of the step, row 2 names, row 3 units, then the numbers |
| Merged 1 | the same points once more in one table, with the derivative of the weight, and a chart |

Names and units seen: Time (min), Weight (mg), Weight (%), Temperature (°C), Ramp Rate (°C/min). The name of a sheet is cut
to 31 characters; the step is taken from row 1. s, h, g, µg, K and °F are converted (not seen in a file).

Used from Details: `Trios version` (its presence marks the export), `Sample name`, `Run date`, `Sample Mass`,
`Instrument Type`, `proceduresegments` (the method). Operator, project, serial number, address and paths are not read.
Excel stores a date as days and a sample name such as "12" as a number; both are turned back into text.

**Which tables:** those of the steps, in the order of time. The merged table is used only when there are no others, never added; a
different number of points is mentioned.

**Which mass is 100 %:** the weight % in the files is the weight in mg divided by the stated sample mass (established in all five). The program
takes the first weight, or the weight at the reference temperature. When these differ by more than 0.5 %, a note gives both and the factor.

**Atmosphere:** the title of each table is looked up in the method, in order, and the last step before it (or itself) that names a gas counts.
"Blend Channel B (Air) at 100% with Channel A (N2)" is air alone and at 0% nitrogen alone; in between both count, and
gases of different kinds leave the atmosphere "not stated". A method with a repeat, a table that is not in the method or fits two steps with different gases, or only a merged table:
the atmosphere is set only when the gas is the same throughout and named before the first measured step. The few points stored while the gas is switched are
counted to the following step. For .tri files the percentages are not used yet: a method with such a change leaves the atmosphere "not stated".

Inferred: that the percentage is the share of channel B (the experiment log in the files agrees: "primary gas 3, percent 0, secondary
gas 2" at the change to air), and that the gas in the furnace is that of the method; it follows with a delay that is not known.
The balance purge (N2 in the five files) goes on in air and is not considered.

**Refused with the reason:** an encrypted workbook, one older than Excel 97, a damaged or incomplete one, a workbook that is not
such an export, a table without time, temperature or weight in mg, an unknown unit, a name that occurs twice, a missing number, time that goes back, a first weight
more than a factor 2 from the stated sample mass. DSC exports have not been seen; a heat flow next to a weight is left out, with a note.
