# Source and component notices

The original Workbench software in this distribution, including its embedded browser UI and analysis routines, is copyright © 2026 Engineered Shielding Solutions LLC and licensed under MPL-2.0. The editable firmware, HTML, examples and build scripts are in the sketch directory. The generated standalone sketch combines those sources. The license applies to the Workbench files distributed in this release. [Full license](LICENSE)

The HW678 firmware uses **Arduino-ESP32 3.3.7** and its matching ESP32-S3 SDK. The firmware kit includes the Arduino core and library sources used by this board in `dependencies/Arduino-ESP32-sources.zip`. To rebuild or relink the firmware, install the matching board package, apply any desired library changes, and compile the included sketch with its settings. [Build instructions](README.md#build) · [Upstream Arduino release and package](https://github.com/espressif/arduino-esp32/releases/tag/3.3.7)

| Component | Source revision | Included notice |
| --- | --- | --- |
| Arduino core and bundled Arduino libraries | [Arduino-ESP32 3.3.7](https://github.com/espressif/arduino-esp32/tree/3.3.7) | [Arduino LGPL terms](licenses/Arduino-ESP32-LGPL-2.1.md) and component notices in the source files |
| Espressif SDK and build configuration | [ESP-IDF 87912cd291](https://github.com/espressif/esp-idf/tree/87912cd291) · [Arduino library builder 8cabf2c](https://github.com/espressif/esp32-arduino-lib-builder/tree/8cabf2c) | [Apache-2.0](licenses/ESP-IDF-Apache-2.0.txt) |
| ESP32 Wi-Fi, PHY and Bluetooth controller libraries | [Wi-Fi](https://github.com/espressif/esp32-wifi-lib/tree/66a31b2e1161e20fb3cede2255b7e84586f47f63) · [PHY](https://github.com/espressif/esp-phy-lib/tree/3d57415af6e4c92eff2c4c3463e20a51d7340aba) · [Bluetooth](https://github.com/espressif/esp32c3-bt-lib/tree/16cda80aab0a008093592b7e304c77dcb3ac9ea4) | [Wi-Fi](licenses/WiFi-LICENSE.txt) · [PHY](licenses/radio-phy-LICENSE.txt) · [Bluetooth](licenses/bt-controller-LICENSE.txt) |
| Apache Mynewt NimBLE | [Espressif revision 039d2d62](https://github.com/espressif/esp-nimble/tree/039d2d62ed97fed632827fd51294f04068b2ca60) | [License](licenses/NimBLE-LICENSE.txt) · [NOTICE](licenses/NimBLE-NOTICE.txt) |
| cJSON | [Revision c859b25d](https://github.com/DaveGamble/cJSON/tree/c859b25da02955fef659d658b8f324b5cde87be3) | [License](licenses/cJSON-LICENSE.txt) |
| lwIP | [Espressif revision fd432e4e](https://github.com/espressif/esp-lwip/tree/fd432e4ee2cfb7f7f1c7eb7227e0173412e7b84e) | [License](licenses/lwIP-COPYING.txt) |
| Mbed TLS | [Espressif revision ffb280bb](https://github.com/espressif/mbedtls/tree/ffb280bb63c78bfec1e1ab55040671768c85c923) | [License choices](licenses/Mbed-TLS-LICENSE.txt) |
| FreeRTOS kernel in ESP-IDF | [ESP-IDF kernel sources](https://github.com/espressif/esp-idf/tree/87912cd291/components/freertos) | [Kernel notice](licenses/FreeRTOS.txt) |
| C and compiler runtime | Espressif Xtensa GCC 14.2.0 package 2511 | [newlib notices](licenses/newlib.txt) · [GCC runtime exception](licenses/GCC-runtime-exception.txt) · [GPLv3](licenses/GCC-GPL-3.txt) |
