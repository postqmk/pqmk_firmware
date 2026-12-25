# SH68F90 multiplexed RGB

Enable `SH68F90_PWM_MATRIX = yes` with a custom RGB Matrix driver for
shared switch and LED drives. The peripheral reserves PWM0 through PWM2
and the low six bits of P3, P2 and P1. Supply `sh68f90_pwm_config.h`
with the period, first edge and maximum pulse width in 32-clock ticks,
the source drive strength and the pixel table. Each entry is
`drive * 6 + GRB triple`. See the Sink87G for a generated table.

Implement the drive hooks in `pwm_matrix.h`. Call `sh68f90_pwm_task(enabled)`
before scanning. While it returns true only the interrupt may select
drives. Call `sh68f90_pwm_stop()` before shutdown and matrix wake setup.
The driver also blanks the outputs before EEPROM writes.

For up to seven sense inputs, define an inline `matrix_window_read_row`
that selects, samples and deselects a drive. Return 0xff for unstable
readings. Set `MATRIX_WINDOW_SAMPLES`, `MATRIX_WINDOW_SETTLE_NOPS` and
`MATRIX_WINDOW_DIRECT_DELAY()` before including `matrix_window.h` in
the scanner. Pass the ownership result to `matrix_window_scan`. Check
the worst-case time to select the LED drive against the first edge
and verify the full interrupt fits within one period on each layout.
