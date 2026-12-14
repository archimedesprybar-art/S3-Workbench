
## Install the firmware kit

Use the USB connector marked **COM** on the **HW678 V0.0.0 ESP32-S3-N16R8**. Unplug external drivers and loads during setup. If upgrading a Workbench, download your current project from **Projects** first.

**Using Arduino IDE.** In **Preferences → Additional boards manager URLs**, add `https://espressif.github.io/arduino-esp32/package_esp32_index.json`. Install **esp32 by Espressif Systems 3.3.7** using Boards Manager. Select **ESP32S3 Dev Module**, **16 MB flash**, **QIO 80 MHz**, **OPI PSRAM**, **16M Flash (3MB APP/9.9MB FATFS)** and **USB CDC On Boot Disabled**. Open `S3Workbench_Standalone/S3Workbench_Standalone.ino`, select the port that appears when the board is plugged in, and upload. The sketch includes the browser UI.

**Prebuilt images:** install esptool 5.1.0 with `python -m pip install esptool==5.1.0`. Close the serial monitor and run the following from the extracted kit. Replace `PORT` with your actual port, such as `COM7` or `/dev/ttyACM0`. On systems with `python3`, use that command for both steps.

```text
python -m esptool --chip esp32s3 --port PORT --baud 460800 write-flash 0x0 firmware/bootloader.bin 0x8000 firmware/partitions.bin 0xe000 firmware/boot_app0.bin 0x10000 firmware/S3Workbench.ino.bin
```

The command installs the 16 MB partition layout and selects the first application slot. It leaves the Workbench NVS sector range intact on a board with this same layout. Installing this layout on a board running different firmware can replace data from that firmware.

Open the COM port at **115200 baud**, press **RST**, and read your board’s Wi-Fi password. Join **S3-Workbench** with that password. Tap the network sign-in prompt, or enter **http://192.168.4.1/** in your browser. Under **Projects**, try **Preview stepper ladder example** for counted moves, or open the included **Stepper-positioning.s3bench** for millimeters and ramps.

The kit’s `SHA256SUMS.txt` lists individual file hashes. The separate download checksum file identifies both release archives. See `firmware/manifest.json` for the images, offsets and board configuration.
