# LibreThermal for scripts and AI agents

`librethermal-cli --report FILE...` analyses files without a window. The open window is driven with
`librethermal-cli --remote COMMAND [arguments]`.

The window listens on a local socket (same user, same computer only). What a command does is seen in the window. Answers are JSON:
`"ok":true` with the result, or `"ok":false` with `error` and, where there is a question, `choices`.
Exit code: 0 done, 1 refused, 2 no window. The window opened first has the socket. `LIBRETHERMAL_REMOTE` sets another socket name for both.

    librethermal-cli --remote help                 # all commands, arguments, examples
    librethermal-cli --remote open run.csv         # replaces the run shown
    librethermal-cli --remote state                # run, segments, settings, answers
    librethermal-cli --remote gas all inert        # atmosphere of all segments
    librethermal-cli --remote basis 120            # mass % of the mass at 120 °C
    librethermal-cli --remote page DSC
    librethermal-cli --remote mass 5.2             # sample mass in mg
    librethermal-cli --remote glass add 40 90 2    # glass-transition window, °C, segment 2
    librethermal-cli --remote table                # columns with their meaning, rows
    librethermal-cli --remote report report.txt    # an existing file is a question: add --replace
    librethermal-cli --remote simulate tga-air     # answers "busy"; then: wait 30
    librethermal-cli --remote picture window.png

- Read `answers` before using a number: "Do not report" and "Check first" say what to do.
- DTG is dm/dT: negative while mass is lost.
- The commands are listed once, in `src/gui/remote.cpp`. A new control needs its `commands` property; the test `window-remote` fails without it.
