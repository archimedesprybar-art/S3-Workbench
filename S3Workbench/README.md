# S3 Workbench

Use your phone to run an electronics bench. S3 Workbench turns an **HW678 V0.0.0 (ESP32-S3-N16R8)** into a local Wi-Fi controller. Drive a stepper through a STEP/DIR driver, set a PWM output, or watch a ladder rung react to a sensor. The same board can capture a waveform on a second pin, analyze it, and save the controls, axis setup and ladder together as a shareable project. The board hosts the page and works without a router, account or internet connection.

**For a stepper bench**, start with [the jumper-only Motion demo](examples/README.md#try-stepper-positioning) or go straight to [calibrating a real axis](#position-an-axis-in-millimeters). See the [release notes](RELEASE-NOTES.md) for the measured step rates and current limitations.

**Try it with one jumper.** After [building](#build) and [connecting](#connect), bridge GPIO4 to GPIO5 with the board free of other loads. In **Projects**, download any current bench you want to keep. Choose **Preview jumper example**, then **Replace bench and open in STOP**. In **PLC Mode**, press **RUN**, then **Pulse Start**. Watch **MeasuredHz** and **VerifiedCycles** to see whether the 1 kHz command came back. Press **STOP** when finished.

For another experiment, [run a saved Boolean control and verify its output with ladder logic](examples/README.md). The examples use the development board’s 3.3 V signal pins. Opening `index.html` on a computer gives you a read-only layout preview.

## Connect

1. Use the USB-C port labeled **COM** on the back for flashing and serial output. Select the serial port that appears when you plug in your board.
2. After flashing, open the serial monitor at **115200 baud** and press **RST**. The startup message gives the password for **S3-Workbench**. The device generates the password and saves it across restarts.
3. Scan the board’s Wi-Fi QR code or join **S3-Workbench** in Wi-Fi settings. The phone can open the workbench in its network welcome window. If it shows **Sign in to network** instead, tap the notification. Keep the Wi-Fi connection if asked about internet access. You can also open [the workbench](http://192.168.4.1/) in your browser while connected.
4. With the headers free of external loads, choose a color under **On the board**. GPIO48 is the initial LED data pin. If the LED stays dark, select GPIO38 under **LED pin assignment**, apply it, and choose a color again. Press and release **BOOT** after startup to check the input indicator and press count.

## Save and share a bench

Open **Projects**, enter a project name and choose **Download project**. Send the resulting `.s3bench` file from your downloads. Browsers with native file sharing also offer **Share downloaded file**. A project contains the ordered controls, GPIO modes, PWM frequencies, polarity, input pulls, disconnect settings, Boolean rules, RGB pin assignment and the saved ladder program. Save any PLC editor draft first. Wi-Fi credentials, live output levels, armed rules, counters and captures stay on the originating board.

On the receiving HW678, select **Projects → Project file → Preview file**. Review the control pins, PLC bindings and feedback probe. Download the receiving board’s current project first if you want to keep it. Stop the PLC and stop or disarm active controls, then choose **Replace bench and open in STOP**. Opening replaces the saved configuration in one commit. Every imported output starts inactive and every automatic rule starts disarmed. The project stays on the board across a power cycle.

For a first test, bridge **GPIO4 to GPIO5** with one jumper. Choose **Projects → Preview jumper example**, review the two controls, then open it. Under **PLC Mode**, choose **RUN → Pulse Start**. After half a second the board sends 1 kHz PWM, measures the feedback and increments **VerifiedCycles**. Choose **STOP** when finished.

The same example is included as [GPIO-loopback.s3bench](examples/GPIO-loopback.s3bench).

Bench projects are UTF-8 JSON for the HW678, up to 16 KiB per file. Custom axis calibration or ramps use version 3. The firmware also opens version 1 and 2 projects. A legacy Motion binding keeps its original constant speed until you save new ramp values. Use **Download project** to keep a portable copy.

## Use the workbench

**Add control** saves a named switch, momentary button, PWM slider, motor-driver PWM output, digital input, ADC1 voltage reading, or capacitive touch reading. **Pin Map** shows both headers with the antenna at the top. Select a free pin to add a control on it. Each control’s details include settings, order, and removal. You can change its name, PWM frequency, or disconnect policy in place. Stop the output before changing its frequency or policy. To change its wiring or operating mode, remove the control and create its replacement.

The board saves names, order, pin assignments, settings, and the RGB pin in NVS. It never saves live output levels. Each configured output starts at its inactive polarity after firmware initialization. During reset the pins can float. For a motor or actuator, use a driver with a hardware-defined inactive input, an appropriate load supply, and the driver’s specified logic interface. **Motor PWM** provides one control signal. Direction, braking, travel limits, and load current depend on the connected driver.

**Hold current output** leaves the command in effect until changed or reset. **Stop after 3 seconds** gives control to the browser that activated the output. The ESP32 checks the lease in a separate task. Other browsers can observe or stop the output, and their polling cannot renew its lease. Momentary buttons always use the stop policy and release when the browser reports the hold ended. Refreshing a page reads current state. Reconnection alone never restarts an output.

ADC measurements and touch trends are sampled while the page is connected. The analog picker offers ADC1 pins while Wi-Fi is running. PWM provides eight hardware channels and up to four simultaneous frequencies, from 50 Hz to 20 MHz. Controls at the same frequency share a timer. USB, serial, boot configuration, power, and PSRAM pins are labeled in the map. GPIO35–37 stay reserved for octal PSRAM.

For a PWM or motor control, press **Stop**, open **Settings**, and enter the desired frequency in Hz. The slider and its minus/plus buttons address individual timer ticks. The details show the configured timer frequency and duty increment. The ESP32-S3 uses its 80 MHz APB clock and selects a resolution from 2 to 13 bits. For example, 40,000 Hz gives 1,024 ticks per period (about 0.0977% per step), 1 MHz gives 64 (1.5625%), and 20 MHz gives four (25%). Zero and full duty are steady output levels. The timer divider can round the requested frequency. For a transducer, use its specified resonance, drive voltage and duty rating with a compatible driver.

### Add logic to a saved output

In **Saved Controls**, tap **Boolean logic**, choose a saved output, then tap **Edit logic**. You can also tap **Edit logic** directly on an output card. Use **Enable condition** to decide when the output may run. Use **Automatic command** to decide when the ESP32 should switch it on or apply a chosen PWM duty. You can use either condition alone or both together. After saving an automatic command, select **Arm automatic** on the output card. Momentary buttons support an enable condition and still require a held press.

With the GPIO4→GPIO5 jumper, try the onboard BOOT button first. Stop the GPIO4 PWM slider, set **Automatic command** to **Single source**, choose **Onboard BOOT button** and enter **25%**. Save and arm it. Hold BOOT after startup to run PWM and release it to turn PWM off. To observe it in **Scope Capture**, GPIO5 must be free or saved as an **Analog input**.

For example, configure a PWM slider with an enable switch as its enable condition and a voltage input above 1,500 mV as its automatic command, with duty set to 35%. Once armed, the board applies 35% when both conditions are true. While enabled, moving the slider to a positive value takes manual control. **Resume automatic** hands control back to the voltage input. Opening the enable switch turns the output off and clears any manual command. If automatic operation is still armed, it can run again when both conditions become true. **Stop** or **Off** clears the command and disarms automatic operation.

Each condition supports a single source or two joined by AND, OR, or XOR. Each source can be inverted. Sources include the onboard BOOT button, saved digital inputs, and the active state of other saved outputs. Analog inputs compare millivolts and touch inputs compare counts using **Above** or **At or below**. Outputs can feed other outputs in sequence. The editor rejects feedback cycles and prevents removal of a source that a rule still uses.

The ESP32 evaluates rules about every 20 ms, including when the page is closed. Use these rules for buttons, levels, and thresholds. Hardware PWM generates the individual pulses. **Hold current output** lets an armed rule keep running without a browser. **Stop after 3 seconds** disarms it if the controlling browser disconnects. Restarting the board restores the rules with every output inactive and automatic operation disarmed.

### Compare an input with a baseline

Open the details of an **Analog input** or **Touch input**. Let the circuit settle, then choose **Save baseline**. The browser stores the mean and RMS spread of the last 16 readings for that saved control. The reference survives a page reload in the same browser. **Replace baseline** captures a new reference.

After saving, the panel collects 16 fresh readings. **Mean shift** shows the signed change from the saved mean. **RMS spread** measures fluctuation around the current mean. **RMS deviation** measures the total departure from the saved mean, including both shift and fluctuation. All three use mV for analog inputs and counts for touch. For example, alternating between 999 and 1007 mV against a 1000 mV baseline gives a +3 mV shift, 4 mV spread, and 5 mV deviation.

The RMS calculation is the p = 2 power mean of the deviations, normalized by the window length. Each sample comes from a fresh board response. A disconnect, board restart, or polling gap over three seconds starts a fresh window. This comparison measures slow changes such as a DC bias shift. A transducer waveform or PWM timing measurement needs faster acquisition.

### Record and analyze on the ESP32

Join the board’s Wi-Fi and open **Scope Capture**. Choose a free ADC1 header pin or a saved analog input and press **Record and analyze**. The ESP32 records 1,024 raw 12-bit ADC samples per input using DMA. Its firmware removes the DC offset and computes the dominant frequency, spectral peak share, and time between the 10% and 90% AC energy crossings. The browser displays the board's results and the first 128 samples. ADC input signals must stay within the board’s 0–3.3 V logic supply range.

The selectable total ADC rates are 10,000, 50,000, and 83,333 conversions per second. A second input shares the conversion clock and halves the per-input rate. The paired samples are one conversion apart. The reported correlation uses these interleaved readings, so the sampling offset matters when comparing fast signals. Frequencies at or above half the per-input sample rate can alias. Times and frequencies use the nominal ADC clock rate.

The firmware uses a Hann-windowed FFT with log-peak interpolation for frequency, the 10–90% AC energy span for timing, and a normalized channel product for correlation. A broadband signal can also have a strongest bin. Peak share and the trace help interpret the reading. An interrupted acquisition is discarded. The last successful capture stays in board RAM until replaced or restarted. **View capture rows (CSV)** displays its raw counts and nominal sample times, formatted by the ESP32 on request.

For a loopback test, jumper **GPIO4 to GPIO5** with GPIO4 free of saved controls and GPIO5 available as an ADC input. **Send test pulse train** briefly generates a 1 kHz, 50% duty square wave on GPIO4, measures GPIO5, then releases the output. The same test is available at 115200 baud on the COM port with `SCOPE LOOPBACK 1000` or `SCOPE LOOPBACK 2000` followed by a newline. `SCOPE INPUT` captures GPIO5 with no generated signal. Each command prints the board's result and makes the capture available in the Wi-Fi panel.

To measure a **saved PWM slider** through the GPIO4 to GPIO5 jumper, set GPIO4 to 50% duty, choose GPIO5 with no reference, and press **Record and analyze**. The separate pulse-train button requires GPIO4 to be free. The slider sets duty independently of frequency. Both 0% and 100% give a steady output. The Scope page shows the live PWM commands alongside the capture controls. It marks captures pinned to an ADC rail and keeps acquisition errors visible with the number of any previous capture still displayed.

At 20 kHz, use 83,333 samples/s on one input (about 4.17 samples per cycle). At 50,000 there are 2.5 samples per cycle; at 10,000 the carrier aliases. A second input halves the per-input rate. These captures sample pin voltage. At 40 kHz even the fastest single input gets only 2.08 samples per cycle. Use an external scope to check pulse width and the transducer driver output. For input-only serial diagnostics on GPIO5, use `SCOPE INPUT 10000`, `SCOPE INPUT 50000`, or `SCOPE INPUT 83333`.

## Motion

Use **Motion → STEP / DIR driver** with a dedicated stepper driver whose logic inputs accept 3.3 V. With motor power off, connect two free GPIOs to the driver's STEP and DIR inputs. For a single-ended driver, connect its logic ground to ESP32 ground. Follow the driver instructions for motor power, coil pairs, current limit, microstepping and enable. Use appropriate interfacing for optoisolated or differential inputs. Keep motor current in the driver. Output pins can float during reset, so provide the inactive input levels your driver requires.

1. Select the STEP and DIR pins and **Save setup**. For an initial move, try **10 pulses at 50 pulses per second**. The default settings and wiring travel with the bench project.
2. **Forward** sets DIR low. **Reverse** sets DIR high. The board waits one step interval before the first rising STEP edge. Each edge commands one driver step at the selected microstep setting. Enter a new count or rate for the next move, or save those values as the project defaults.
3. **Stop** cancels the remaining increments. The board also cancels a manual move when the starting browser stops polling for three seconds. Completion, Stop and disconnect leave STEP low and preserve DIR. The driver controls enable and holding current. A reset or project import leaves the controller in STOP.

The rate field sets the speed ceiling from 1 to 1,000 increments/s. Each move can span up to 100,000 increments. The hardware timer schedules the rising and falling STEP edges with a nominal 32 µs high time. Interrupt latency can stretch intervals. The count reports generated increments. Measuring shaft travel requires separate feedback.

### Position an axis in millimeters

1. In **Motion**, set **Steps per mm** for your mechanics. For a leadscrew this is motor full steps per revolution × microsteps per full step × motor revolutions per screw revolution ÷ screw lead in mm. An example is a 200-step motor at 1/8 microstepping on a directly coupled 8 mm lead screw, giving 200 steps/mm. A/B mode uses transitions per mm.
2. Enter **Acceleration** and **Deceleration** in increments/s² and select **Save setup**. A value of zero disables that side of the ramp. Short moves can turn around at a lower peak speed. The saved ramps apply to counted, millimeter and ladder moves.
3. At a known starting point, select **Set current position to zero**. Enter `25` and select **Move to (absolute)** to travel to +25 mm at the saved speed ceiling. From there, entering `-5` and selecting **Move by (relative)** travels to +20 mm. Each destination rounds to the nearest whole increment. Positive travel uses Forward polarity.
4. **Commanded position** updates as pulses are issued. **Stop**, a manual connection timeout or a PLC halt cancels pending pulses immediately and preserves the emitted count. Set zero again after a reboot, project import, pin remap, calibration change, or if the mechanism has slipped or moved by hand. The zero and current position exist only in RAM. Relative moves are available before setting zero.

**A / B quadrature output** generates forward states `00 → 01 → 11 → 10 → 00` or the reverse sequence on two 3.3 V outputs. Each increment changes one line. Four increments make one electrical cycle. The last state is held between moves so a reversal continues from the current phase. This mode generates signals for a compatible receiver. A STEP/DIR driver uses the first mode. Disable external drivers before remapping or releasing pins. Motion reserves its pins from other controls, the PLC and scope capture until **Release pins**.

### Use the saved Motion setup in ladder logic

In **PLC Mode → Add rung**, choose **Move forward** or **Move reverse**, a triggering contact, and a Memory tag for the one-scan trigger indication. Each rising edge starts one move using the saved Motion pins, interface and rate. Set increments to zero to use the saved count or enter a count for that rung. A **Stop motion** rung halts the move and inhibits new moves while its contacts are true. The PLC continues scanning.

Add **Motion busy**, **Motion complete**, or **Motion increments sent** tags to watch the axis or use the values as rung inputs. Completion stays true after a full move until the next move or controller stop. Gate new requests with a normally closed busy contact when another move could still be running. Simultaneous or overlapping move requests fault the controller.

A program containing a Motion instruction takes control of the saved setup on **RUN**. It can finish a move after the browser disconnects. **PLC STOP**, **Stop PLC and motion**, and a PLC fault cancel any remaining increments. The setup and program travel together in a bench project.

For the built-in demo, download your current project, then use **Projects → Preview stepper ladder example → Replace bench and open in STOP**. In **PLC Mode**, select **RUN** and **Pulse Forward** or **Pulse Reverse**. Each sends 20 pulses at 100/s on GPIO4. GPIO16 selects direction. Pulse Halt to interrupt a move. With GPIO4 jumpered to GPIO5 and external drivers disconnected, the scope can sample STEP on GPIO5. A portable copy of the demo is included in [Stepper-ladder.s3bench](examples/Stepper-ladder.s3bench).

## PLC Mode

Open **PLC Mode** on the board’s Wi-Fi. The controller starts in **STOP** after every reset. Edit a draft on your phone and press **Save program** to store it on the board. **RUN** starts the saved program with memory, counters and outputs reset. It keeps scanning when the browser disconnects. **STOP / Reset fault** turns off the PLC outputs, releases its pins and restores any borrowed saved-control configuration. A saved output’s **Off** or **Stop** also stops the PLC when it owns that output.

### Verify a PWM command through GPIO5

1. With only a GPIO4→GPIO5 jumper connected, open **PLC Mode**. The initial program is the loopback example. If replacing a different program, choose **Load GPIO4 → GPIO5 example**, then **Save program**.
2. Press **RUN**, then **Pulse Start**. Start latches RunRequest. After the 500 ms on-delay, Drive commands 1 kHz PWM at 50% on GPIO4. The scope task samples GPIO5 at 50,000 samples/s and passes the frequency estimate back to the program.
3. A capture between 900 and 1,100 Hz with at least 256 ADC counts of range and 5% peak share sets Verified and increments VerifiedCycles once. The tag watch shows frequency in Hz, signal validity and capture completion time in milliseconds since boot. **Pulse Reset** releases the latch. Another Start begins a new cycle. If no qualifying capture arrives within one second, the controller enters **FAULT** and turns off its outputs. The last capture is available on **Scope Capture**.

### Build a program

Add named tags for digital or analog GPIO, PWM outputs, the BOOT button, dashboard pulses, internal memory and scope readings. A digital input can reuse a saved input’s pull setting. An unassigned digital input is floating and needs a defined external signal. Each rung has up to two parallel branches, each with one or two contacts in series. Select **NOT** for an inverted contact. Instructions include coils, reset-priority latches, on-delay and off-delay timers, rising edges, rising-edge counters, numeric comparisons, feedback verification and fault trips. A program supports 24 tags, 24 rungs and one feedback probe. Change rung order with **Up** and **Down**. A destination has one writer.

The board targets a 20 ms scan. It snapshots digital inputs and cached analog millivolt readings, evaluates rungs from top to bottom, then applies physical outputs. An earlier rung’s memory value is visible to later rungs in the same scan. Hardware PWM runs between scans. A feedback verification starts on a rising rung, retries in the main task, and holds success until its rung goes false. The watch table and rung highlights show board snapshots at browser refresh speed. The timing display reports the last and worst scan intervals, execution times and missed scan periods. A PLC analog input older than 250 ms causes a fault.

RUN can borrow inactive compatible saved GPIO outputs, including a PWM slider with a different frequency. Outputs participating in saved Boolean rules must be released from those rules or mapped to another pin. A feedback probe may use an unassigned ADC1 pin or an eligible saved analog or digital input. During RUN or FAULT the PLC reserves those pins. Stop it before changing the saved I/O configuration. The 115200-baud USB console also accepts `PLC STATUS`, `PLC RUN`, `PLC PULSE Start` (or another dashboard tag name) and `PLC STOP`.

## Wireless

Open **Wireless** and tap **Scan Wi-Fi** or **Scan Bluetooth LE**. Wi-Fi listens for 2.4 GHz access-point beacons and shows the network name, channel, and received signal level in dBm. The Bluetooth LE scan listens for legacy-format advertisements for four seconds on the 1M PHY. It shows the local name when an advertiser includes one. Devices that put their name only in a scan response will appear unnamed.

Only one scan runs at a time. Results stay in RAM and a new scan replaces the previous results for that radio. Each table has room for 32 entries. More negative dBm values indicate weaker received signals. The board continues serving its own Wi-Fi network during discovery, so the access point still transmits. The scans themselves send no Wi-Fi probes or BLE scan requests. Wi-Fi and BLE share the antenna and radio time; a scan can briefly slow the dashboard. The GPIO disconnect timer keeps running.

## Build

In Arduino IDE, open **Preferences → Additional boards manager URLs** and add `https://espressif.github.io/arduino-esp32/package_esp32_index.json`. In **Boards Manager**, install **esp32 by Espressif Systems 3.3.7**. This board package supplies the libraries used by the sketch.

Open `S3Workbench.ino`, select **ESP32S3 Dev Module**, and use 16 MB flash, QIO 80 MHz, OPI PSRAM, the 16 MB partition scheme with a 3 MB application, and USB CDC On Boot disabled for the COM serial bridge.

For Arduino CLI with the Espressif core installed, run this command from the sketch directory. The board options are in `sketch.yaml`.

```text
arduino-cli compile --output-dir build .
```

`index.html` is the UI source. After editing it, regenerate the embedded header before compiling. The included header makes the sketch usable directly in Arduino IDE.

```powershell
powershell -NoProfile -ExecutionPolicy RemoteSigned -File .\tools\Embed-Page.ps1
```

The page is gzip-compressed into the application image and served from flash. It needs no filesystem upload or external web assets.

## License

Copyright © 2026 Engineered Shielding Solutions LLC.

This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed with this file, you can obtain one at https://mozilla.org/MPL/2.0/.

The original Workbench firmware, web UI, project examples, analysis routines and build scripts are available under the Mozilla Public License 2.0. The included editable sources are the corresponding source for the Workbench portion of the firmware image. Third-party components carry their upstream terms. [MPL-2.0 license text](LICENSE) · [Third-party notices](THIRD-PARTY.md)
