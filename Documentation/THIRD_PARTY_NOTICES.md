# Third-party notices

This file and the project-root `third_party_licenses` directory identify
third-party material used by the project. They do not set a license for
Janus's own code or replace the original licenses.

The inventory below is based on `dependencies.lock`, ESP-IDF 5.5.2, and the
available ESP32-S3 application link map. It is not a complete audit of every
source file, precompiled library, toolchain runtime, bootloader, or build
configuration. Before distributing a release, review the actual application
and bootloader, SDK and toolchain versions, linked libraries, and their
individual copyright, license and NOTICE files. Update this inventory when
dependencies or build settings change.

Distribute this file, the project-root `third_party_licenses`, and `web/qrcode.LICENSE.txt` with
source and binary releases, including OTA firmware. Retain the original
copyright and license notices and any applicable NOTICE files in redistributed
sources. Mark modified third-party Apache-2.0 files as required by that license.
Distributing a bare `.bin` without the accompanying materials is not sufficient.

| Component | License and notices |
| --- | --- |
| ESP-IDF 5.5.2, ESP-Matter 1.6.1~1, ESP mDNS 1.16.1 and Espressif QR component 0.2.0 | Primarily Apache-2.0; see [Apache-2.0](../third_party_licenses/Apache-2.0.txt). Their bundled components may have additional terms. |
| Espressif delta OTA 1.1.4, encrypted image 2.7.0 and secure certificate manager 2.9.4 | [Apache-2.0](../third_party_licenses/Apache-2.0.txt). These are resolved dependencies; their presence in the build does not by itself establish that their code is linked. |
| SH1106 driver 1.0.0 | [BSD-3-Clause and copyright](../third_party_licenses/SH1106.txt). |
| cJSON, including Espressif component 1.7.19~2 | [MIT and copyright](../third_party_licenses/cJSON.txt). The link map identifies the ESP-IDF `json` component's copy; the resolved Espressif component has the same license text. |
| QR Code generator by Project Nayuki | [MIT and copyright](../third_party_licenses/QR-Code-generator.txt), from the QR component's `qrcodegen.c`. |
| QRCode.js, distributed as `web/qrcode.min.js` | [MIT and copyright notices](../web/qrcode.LICENSE.txt). Its contents match the upstream minified file; the precise version has not been established. |
| lwIP | [BSD-3-Clause and copyright](../third_party_licenses/lwIP.txt); individual files can have additional notices. |
| uriparser | [BSD-3-Clause and copyright](../third_party_licenses/uriparser.txt). Its objects appear in the ESP-Matter archive in the link map. |
| HTTP Parser | [MIT and copyright](../third_party_licenses/HTTP-Parser.txt). |
| FreeRTOS kernel | [MIT and copyright](../third_party_licenses/FreeRTOS-Kernel.txt); ESP-IDF modifications may have other applicable notices. |
| wpa_supplicant | [BSD-3-Clause and copyright](../third_party_licenses/wpa_supplicant.txt); individual files can have additional notices. |
| Mbed TLS | Dual Apache-2.0 OR GPL-2.0-or-later; the Apache-2.0 option is used for this inventory. See its [upstream license](../third_party_licenses/Mbed-TLS.txt) and individual file notices. |
| GCC runtime libraries | The link map includes toolchain runtime objects. See [GPL-3.0](../third_party_licenses/GCC-GPL-3.0.txt) and the [GCC Runtime Library Exception](../third_party_licenses/GCC-Runtime-Exception.txt); check the actual runtime files and their notices. |
| newlib | A collection of differently licensed files; see [newlib's license inventory](../third_party_licenses/newlib.txt) and the individual source notices. |

For the remaining resolved components and exact versions, see
[dependencies.lock](../dependencies.lock). A component being resolved or listed
in a build configuration does not by itself prove it is linked into the
application. Include other notices that apply to the actual distribution.
