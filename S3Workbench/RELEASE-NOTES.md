# S3 Workbench v0.1.0-rc.1

Control a bench from a phone over the HW678 board’s own Wi-Fi. This release candidate brings a single motor axis into the same project as GPIO, PWM, Boolean controls, ladder logic and on-device waveform capture.

### Motion

- Drive a 3.3 V-compatible external stepper driver with STEP and DIR, or generate A/B quadrature for a compatible receiver. A/B mode generates output transitions.
- Save steps per millimeter, acceleration, deceleration and a speed ceiling. Choose a counted move, a signed relative distance, or an absolute target measured from a zero you set.
- Start, reverse or halt a counted move from a ladder rung. Later rungs can watch busy, complete and increments sent. The timer generates the edges while the PLC continues scanning.
- Share the axis setup and ladder together in a bench project. Earlier v1 and v2 projects still open. A project with custom calibration or ramps uses v3. Download your existing bench before replacing it.

### Checked on hardware

With GPIO4 jumpered to GPIO5, the board sampled its own STEP output. In separate capture windows during a move with a 600 pulses/s ceiling, the measured rates were **306.0 pulses/s accelerating**, **598.8 at cruise** and **295.9 decelerating**. A short ladder move produced all six requested pulses in a single capture.

At 80 steps/mm, an absolute +25 mm command emitted 2,000 steps. Following it with a relative −5 mm command left the axis at 1,600 commanded steps. The board retained the partial count after Stop. A reboot preserved calibration and cleared the position reference.

For distribution, the firmware was rebuilt with neutral paths in three diagnostic strings. A byte comparison of every loadable application segment against the jumper-tested image found changes only in those strings, two pointers to them and the build identifier. The bootloader and partition table match the bench build. The public application image passed esptool checksum and hash validation.

### Current limits

Motion supports one axis, up to 1,000 increments/s and 100,000 increments per command. Position is calculated from emitted edges. The jumper tests verified electrical signals. Motor travel, load capacity and mechanical repeatability require a driver and a mechanism. The operator sets the origin manually. This build has no automatic homing or limit-switch motion instruction.

The Windows bench client intermittently timed out reading Wi-Fi status during longer combined tests. The cause remains open. A manual move stops if its controlling browser fails to renew its three-second lease. After reconnecting, read the commanded position before issuing another relative move. A ladder-owned move continues locally until its count completes, a halt rung fires, or the controller stops or faults.

### First run

Flash through the board’s **COM** connector, read the board-specific Wi-Fi password at **115200 baud**, and join **S3-Workbench**. The fallback address is **http://192.168.4.1/**. Try the [stepper positioning project](examples/README.md#try-stepper-positioning) with the driver disconnected, then set calibration for your own hardware.
