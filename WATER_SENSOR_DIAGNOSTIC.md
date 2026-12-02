# Water sensor diagnostic

Current dispenser source uses provisional endpoints 714 (dry) and 953 (full),
from the latest 10 ms captures. They correct the previous endpoint mismatch but
have not passed the intermediate-depth and repeatability criteria below.
Partial readings were higher than full, and a dry spike remains unexplained.
Do not treat these settings as verified bowl-volume calibration.

This program commands the servo closed at 0 degrees and does not run automatic
filling. It does not update the LCD; use Serial Monitor at 9600 baud. A command
does not confirm that the faucet physically closed. Keep the faucet's water
supply shut off during these measurements.

Upload: `pio run -e water_sensor_test -t upload`

Use `pio device monitor -b 9600`. Prepare each condition before sending its
command, then hold it steady until the 20-sample summary appears:

1. Completely dry sensing strips: send `d`.
2. Partly immersed sensing strips: send `p`.
3. Sensor mounted in the bowl at its full calibration mark: send `f`.

Keep the connector and electronics out of water. Send `x` to cancel; sending
another condition command restarts the capture. Opening Serial Monitor resets
the Uno and discards any capture in progress. Summaries are not saved in EEPROM;
copy the output before closing the monitor.

Each cycle powers the sensor once and takes a median of five ADC samples at
10, 50, and 100 ms after power-on, discarding one conversion before each group.
Power stays off between cycles. Each summary reports minimum, median, and maximum
for all three settling times. Repeat the three conditions once to check that the
result is repeatable.

Choose the shortest settling time with non-overlapping dry/full ranges in both
runs and partial readings consistently between them. If none qualifies, these
measurements do not support a code-only calibration fix. Do not substitute guessed
endpoints or automatically declare the startup reading empty.

For a qualifying timing, take 20 new readings with the sensor installed in the
empty bowl (`d`) and 20 at the full mark (`f`). Use the corresponding summary
medians for `LEVEL_RAW_EMPTY` and `LEVEL_RAW_FULL` in `src/main.cpp`, and set
`LEVEL_SETTLE_MS` to the selected timing. The existing signed formula supports
either increasing or decreasing readings. Identical endpoints are rejected at
compile time. The displayed percentage is a linear sensor scale, not a verified
measurement of water volume.

Restore the dispenser with `pio run -e uno -t upload`. Check empty, partial, and
full displayed readings before reconnecting the water supply. Verify low-water
opening, closing at 75%, hot refills, temperature-disconnection closure, and both
water timeouts under supervision. No changes to these control rules are part of
the diagnostic.
