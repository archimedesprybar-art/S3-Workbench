# S3 Workbench v0.1.0-rc.1

Use an HW678 ESP32-S3-N16R8 as a phone-operated bench. Drive a stepper, command GPIO and PWM, run ladder logic, and capture the result on a second pin. The board hosts the workbench over Wi-Fi.

For a first run, connect GPIO4 to GPIO5 and try an included bench project. For a motor, connect STEP and DIR to a compatible external driver that accepts 3.3 V signals. The driver supplies the motor current.

<p>
<img src="docs/ladder.jpg" width="24%" alt="Ladder program with a feedback-verify rung">
<img src="docs/motion.jpg" width="24%" alt="Motion setup with steps per mm and ramps">
<img src="docs/pin-map.jpg" width="24%" alt="Pin map of the HW678 headers">
<img src="docs/add-control.jpg" width="24%" alt="Adding a saved control">
</p>

[Build and board setup](S3Workbench/README.md#build) · [Connect](S3Workbench/README.md#connect) · [Try stepper positioning](S3Workbench/examples/README.md#try-stepper-positioning) · [Release notes](S3Workbench/RELEASE-NOTES.md) · [MPL-2.0](LICENSE)
