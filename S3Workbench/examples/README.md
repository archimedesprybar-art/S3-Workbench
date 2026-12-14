# Bench projects for the HW678

These projects run on the HW678 ESP32-S3 board with **GPIO4 connected to GPIO5**. The stepper example can also run with no jumper attached. Use the board’s 3.3 V header pins for loopback. Keep external supplies disconnected from the jumper.

| Project | What commands GPIO4 | What the ladder checks |
| --- | --- | --- |
| [GPIO-loopback.s3bench](GPIO-loopback.s3bench) | The ladder starts 1 kHz PWM after a 500 ms delay. | A capture from GPIO5 qualifies the signal and advances the cycle counter. |
| [command-and-verify.s3bench](command-and-verify.s3bench) | A saved Boolean rule applies 50% PWM while armed and the BOOT button is released. | A separate ladder sequence checks what reached GPIO5. |
| [Stepper-ladder.s3bench](Stepper-ladder.s3bench) | A Forward or Reverse rung sends 20 STEP pulses on GPIO4 at 100/s, with DIR on GPIO16. | The ladder watches busy, completion and increments sent. A counter advances after each completed move. |
| [Stepper-positioning.s3bench](Stepper-positioning.s3bench) | Motion uses GPIO4 for STEP and GPIO16 for DIR. The example uses 80 steps/mm, a 600 steps/s ceiling and ramps of 300 steps/s². | The same Forward, Reverse and Halt rungs use the saved axis settings. |

## Try stepper positioning

1. Use only the development board and the GPIO4-to-GPIO5 jumper. Under **Projects**, download your active project if you want to restore it later. Choose **Stepper-positioning.s3bench** from this folder, **Preview file**, then **Replace bench and open in STOP**.
2. Open **Motion**, select **Set current position to zero**, enter `25`, then press **Move to (absolute)**. Keep the page connected. At 80 steps/mm the final commanded position is **25 mm (2,000 increments)**. Enter `-5` and press **Move by (relative)** to reach **20 mm (1,600 increments)**.
3. To test the ladder, open **PLC Mode**, press **RUN → Pulse Forward**, and watch **CompletedMoves** advance. Choose **STOP** to return the axis to manual control. To try different mechanics, set their actual calibration and driver timing before powering a driver.

## Run the saved control and ladder together

1. Download **command-and-verify.s3bench** to the phone or computer you use for the bench. Join the board’s Wi-Fi. In **Projects**, download your current project if you want to keep it. Stop the PLC and any active controls.
2. Under **Project file**, select the downloaded example, choose **Preview file**, then **Replace bench and open in STOP**. Its stored name is **GPIO4 to GPIO5 project round trip**. The imported output starts inactive.
3. With BOOT released, open **Saved Controls** and choose **Arm automatic** on **Test PWM**. The rule commands 1,000 Hz at 50% duty on GPIO4. Keep the workbench open on this device during the test.
4. In **PLC Mode**, press **RUN**, then **Pulse Start**. After the half-second delay, check **MeasuredHz**, **SignalValid** and **VerifiedCycles**. A qualifying measurement between 900 and 1,100 Hz increments the counter once. The **Scope Capture** page holds the most recent trace.
5. To repeat while the rule is armed, choose **Pulse Reset**, then **Pulse Start**. To finish, press **STOP** in PLC Mode, then **Stop** on **Test PWM**. The saved rule owns the output in this example, so stopping the ladder alone leaves the PWM rule armed.

The same project file was used in the hardware project-import test. The frequency shown on your board comes from the samples acquired on GPIO5. You can change the output in a copy of the project and keep the original as a reference.
