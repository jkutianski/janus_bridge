# Tuya / Smart Life to Matter bridge

ESP32-S3 N16R8 firmware that discovers and controls Tuya LAN devices and exposes
their configured data points (DPs) as bridged Matter endpoints. The embedded
Janus Bridge web interface manages devices over HTTPS; an optional SH1106 or SSD1306 OLED
shows connection status and commissioning information.

Visit the [Janus Bridge website](https://jkutianski.github.io/janus_bridge/) for
an overview, getting-started instructions, and browser-based USB installation.

## Current status

- Tuya LAN discovery, TCP communication, reconnection, and protocol 3.3/3.4/3.5
  framing, encryption, and session-key negotiation where required.
- Bidirectional routing between configured Tuya DPs and supported Matter
  attributes, with an ESP-Matter bridge aggregator.
- Persistent device configuration and DP-to-endpoint mapping in NVS. Endpoint
  identifiers are restored across restarts.
- HTTPS pages and API, HTTP-to-HTTPS redirection, and a persistent, device-specific
  self-signed certificate. Web access requires a local account.
- Device editing, discovery, deletion, and import/export of `devices.json`
  through the web interface.
- Incremental Matter status/QR updates, diagnostics with a live-log toggle, and
  runtime memory/status information.
- Optional SH1106 or SSD1306 128x64 I2C display and BOOT-button pairing/factory reset.
- Host C++ tests and Node.js web-interface tests.

The embedded web/OLED labels and documentation are in English; the project
website is available in English and Spanish. Saved device names are
preserved as entered. This is development firmware, not a claim of Matter
certification or compatibility with every Tuya product.

## Requirements

- ESP32-S3 N16R8 (16 MB flash, 8 MB octal PSRAM);
- ESP-IDF **5.5.2** to build the firmware or flash it from the command line;
- a 2.4 GHz Wi-Fi network with local connectivity to the Tuya devices;
- a Matter controller supporting bridges, such as Google Home or Apple Home;
- the device ID, current local key, protocol version, IP, and appropriate DP
  mapping for each Tuya device;
- optionally, a 3.3 V SH1106 or SSD1306 128x64 I2C OLED;
- optionally, Node.js for web tests and a host C/C++ toolchain for C++ tests.

Dependencies are declared in [main/idf_component.yml](main/idf_component.yml)
and resolved in [dependencies.lock](dependencies.lock). The ESP-Matter manifest
currently uses an unrestricted version constraint; preserve the lock file when
reproducing a build. Do not assume ESP-IDF 6.x compatibility without validation.

## Third-party licenses

Janus Bridge's own code is licensed under [Apache-2.0](LICENSE).
See [third-party notices](Documentation/THIRD_PARTY_NOTICES.md) and the accompanying license
texts. Include the notices with source and firmware distributions and review
the actual release configuration for additional applicable terms.

## Release firmware

Publishing a GitHub Release automatically builds the tagged commit using
ESP-IDF 5.5.2 and the checked-in `sdkconfig` and `dependencies.lock`. Once the
build succeeds, the workflow attaches these files to the
[release](https://github.com/jkutianski/janus_bridge/releases):

- `janus-bridge-esp32s3-flash.zip`: USB flash files, flash arguments and license notices;
- `janus-bridge-ota.bin`: application image for the web updater;
- `SHA256SUMS`: checksums for both downloads.

The firmware version comes from `CONFIG_APP_PROJECT_VER` in `sdkconfig`, not
from the release tag. Update it with menuconfig and commit it before tagging.
After publishing, check the Actions run: assets appear only after a successful
build. A failed or still-running build leaves a published release without all
assets. Uploads do not overwrite existing assets; remove conflicting assets
before rerunning a failed upload.

For a first USB installation on the specified ESP32-S3 N16R8, download and
extract the flash ZIP, open a terminal in the extracted directory, and use
esptool from the ESP-IDF 5.5.2 environment:

```powershell
python -m esptool --chip esp32s3 --port COM6 write_flash "@flash_args"
```

Replace `COM6` with the device's serial port. This writes the bootloader,
partition table, initial OTA metadata and factory application. It resets OTA
selection and is intended for initial installation, not routine updates.
Back up existing devices and review the partition migration notes below before
flashing them. For routine updates, upload `janus-bridge-ota.bin` in the web
interface and keep the flash ZIP with the firmware for its license notices.

## Build and flash

### Project website and browser installation

The [Janus Bridge website](https://jkutianski.github.io/janus_bridge/) is
separate from the bridge's embedded web interface. It provides an overview,
requirements, getting-started instructions, release downloads, and an ESP Web
Tools USB installer for ESP32-S3 N16R8. The website selects Spanish for Spanish
browser locales and English otherwise; use the language button to switch.

The browser installer requires desktop Chrome or Edge with Web Serial, a USB
data cable, and a USB serial/UART connection (not DFU). It runs over HTTPS or
localhost and does not require ESP-IDF. Loading ESP Web Tools 10.5.2 from unpkg
requires internet access; the installation dialog controls its own language.

**Initial installation erases all flash**, including Wi-Fi, devices, accounts,
TLS identity, and Matter fabrics. Back up existing configurations first and use
the bridge's OTA updater for routine updates.

1. Connect the ESP32-S3 by USB and open the
   [website installer](https://jkutianski.github.io/janus_bridge/#install).
2. Review the displayed release, its hardware requirements, and the erase
   warning. Check the README in the release ZIP for its OLED controller and pin
   settings; these may differ from the current source defaults.
3. Confirm the erase acknowledgement, select **Install firmware**, choose the
   serial port, and follow the installer prompts. Do not disconnect power or
   USB until installation completes.
4. Pair with a bridge-capable Matter controller and provision 2.4 GHz Wi-Fi.
   The browser installer does not configure Wi-Fi because Janus does not
   implement Improv Serial. A working OLED is required for web account
   creation and recovery. See [First use and commissioning](#first-use-and-commissioning).

The website source is in [site](site/index.html). To deploy it, select **GitHub Actions**
under repository **Settings > Pages > Build and deployment**, then run
**Deploy project website** or push a website change to `main`. The workflow also
runs after a successful **Build release firmware** workflow. It downloads the
latest stable release, verifies the flash ZIP against `SHA256SUMS`, merges its
images with the release's flash settings and offsets, and hosts the firmware and
license notices alongside the website. A missing or incomplete release fails
deployment rather than publishing a broken installer.

Run the focused website tests with `npm test --prefix site`. The firmware
preparation test requires `esptool==4.14.0` in the `python` environment and
is skipped when Python or esptool is unavailable. For a local preview,
serve the repository over localhost HTTP using a static server and open `/site/`;
the installation control remains unavailable without generated release firmware
in `site/firmware`. Do not commit generated firmware. USB flashing still requires
hardware validation; a successful Pages deployment is not a hardware test.

### Visual Studio Code

Install and configure the Espressif ESP-IDF extension, then use
**ESP-IDF: Build your Project** from the Command Palette (or `Ctrl+E`, `B`).
The extension uses its selected ESP-IDF setup.

The default VS Code build task (`Ctrl+Shift+B`) runs `idf.py build` in the
project directory. It requires VS Code itself to be started from an activated
ESP-IDF environment so that the task inherits `idf.py` and its tools. Use the
same ESP-IDF Python environment that configured the existing `build` directory;
activating a different Python environment causes an ESP-IDF configuration error.
For extension-managed environments, prefer the extension's build command above.

### Command line

Run commands from the project root in an ESP-IDF PowerShell environment.
For the standard Windows installation used by this project:

```powershell
. "$env:USERPROFILE\esp\v5.5.2\esp-idf\export.ps1"
idf.py build
```

Adjust the SDK path to your installation. The checked-in configuration already
targets `esp32s3`, 16 MB flash, and octal PSRAM. When creating a new configuration,
select `esp32s3` with `idf.py set-target esp32s3` and review
[sdkconfig.defaults](sdkconfig.defaults). Use `idf.py menuconfig` for changes.

### Build-time configuration

The project's custom options are declared in
[`main/Kconfig.projbuild`](main/Kconfig.projbuild). `sdkconfig.defaults` seeds
new configurations; an existing `sdkconfig` takes precedence. Change an
existing configuration with `idf.py menuconfig`, then rebuild and install the
firmware. Changing `sdkconfig.defaults` alone does not necessarily change an
existing `sdkconfig`. The **Settings** and **Diagnostics** web controls
described below are runtime settings, separate from build-time options.

Set the Janus Bridge firmware version under **Application manager > Project
version** in menuconfig. **Get the project version from Kconfig** must remain
enabled. The checked-in configuration uses `0.0.3`; use at most
31 ASCII characters. This version is embedded in the ESP-IDF application
description, reported as the Matter software version string, and displayed in
the web sidebar and OLED status screen. On the OLED, versions longer than
seven characters scroll; use letters, digits, `.`, `-`, `+`, or `_` for
display. The Matter numeric software version and bootloader version are
separate settings.

The maintained target, flash, partition, bootloader and main-task defaults are:

```ini
CONFIG_IDF_TARGET="esp32s3"
CONFIG_ESPTOOLPY_FLASHSIZE_16MB=y
CONFIG_PARTITION_TABLE_CUSTOM=y
CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="partitions.csv"
CONFIG_PARTITION_TABLE_FILENAME="partitions.csv"
CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y
CONFIG_BOOTLOADER_PROJECT_VER=2
CONFIG_ESP_MAIN_TASK_STACK_SIZE=32768
CONFIG_ESP_MAIN_TASK_AFFINITY_CPU1=n
```

`CONFIG_IDF_TARGET` and the flash-size choice select the chip and flash
capacity. The partition options select `partitions.csv`; the bootloader
options enable rollback and set its version. The main-task options set its
stack size and whether the CPU1 affinity choice is selected.
These settings target the listed ESP32-S3 board and partition layout; other
hardware requires review and testing. OTA requires rollback support and the
firmware checks the bootloader project version. Do not change the partition
layout or bootloader settings without the migration and recovery precautions
below.

The maintained PSRAM defaults for the N16R8 board are:

```ini
CONFIG_SPIRAM=y
CONFIG_SPIRAM_MODE_OCT=y
CONFIG_SPIRAM_SPEED_80M=y
CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY=y
CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=0
CONFIG_SPIRAM_TRY_ALLOCATE_WIFI_LWIP=y
```

These options enable octal PSRAM at 80 MHz, allow external BSS placement,
control the internal-allocation threshold, and allow Wi-Fi/lwIP allocations
to use PSRAM.
Use PSRAM settings appropriate for the actual module. The complete ESP-IDF and
ESP-Matter options remain available in `menuconfig`; not all combinations have
been tested by this project.

### Initial installation

```powershell
idf.py -p COM6 flash
idf.py -p COM6 monitor
```

Replace `COM6` with your board's port. Exit the monitor with `Ctrl+]`.
Initial installation writes the bootloader, partition table, and application.

### Application-only updates

```powershell
idf.py build
idf.py -p COM6 app-flash
```

Application-only flashing writes the `factory` app slot and preserves NVS,
configured devices, the TLS identity, and Matter fabrics when the partition
layout is unchanged. If an OTA slot is currently selected, writing `factory`
alone does not select or update the running OTA slot. It restarts the
bridge; controllers and Tuya devices may need time to reconnect.
Do not use `erase-flash` for routine updates. Back up configuration before
changing the partition layout or performing a factory reset.

If the main or factory NVS partition cannot be initialized, startup stops
without automatically erasing either partition. Check the serial log and
preserve the flash contents for recovery; do not factory-reset or erase flash
unless the resulting loss of configuration is acceptable. A pending OTA image
requests rollback on this failure. Older firmware may still erase NVS on
initialization errors, so take care when downgrading or rolling back.

[partitions.csv](partitions.csv) defines 196 KiB of NVS at `0x9000`, factory data,
and three equal 5.1875 MiB application partitions (`factory`, `ota_0`, `ota_1`).
Web assets remain embedded in the application; there is no storage filesystem.
The unused `phy_init` partition was removed and its 4 KiB reassigned to NVS;
PHY initialization data remains embedded in the firmware. This moves `otadata`
from `0x39000` to `0x3A000`. Expanding the three application partitions consumes
3.5625 MiB of previously unallocated flash while keeping their sizes equal.
The unused 3 MiB `storage` partition was also removed, adding another 1 MiB
to each application partition.
128 KiB remains at the end, plus a 56 KiB alignment gap before `factory`.

| Partition | Offset | Size |
| --- | --- | --- |
| `nvs` | `0x9000` | 196 KiB |
| `otadata` | `0x3A000` | 8 KiB |
| `fctry` | `0x3C000` | 24 KiB |
| `factory` | `0x50000` | 5.1875 MiB |
| `ota_0` | `0x580000` | 5.1875 MiB |
| `ota_1` | `0xAB0000` | 5.1875 MiB |

NVS, `fctry`, and the start of `factory` retain their offsets. `otadata` and
OTA slots move, while `storage` is removed. Updating an existing device requires
installing the new partition table and migrating or reinitializing OTA metadata, with a
backup of the existing configuration and any data in relocated partitions.
`app-flash` alone does not install this layout.

### Enable OTA on an existing factory-slot installation

The previously installed bootloader does not support rollback. With the layout
above already installed and the bridge running from `factory`, first build the
new firmware, then flash **both** the new bootloader and application over USB:

```powershell
idf.py build
idf.py -p COM6 bootloader-flash
idf.py -p COM6 app-flash
```

Replace `COM6` with the actual port. These commands do not erase NVS or rewrite
the partition table or OTA metadata. Keep power stable: an interrupted bootloader
write may require USB recovery. If an OTA slot is already selected, `app-flash`
only writes the factory slot and is not sufficient to install the running app.
The web updater refuses uploads until the compatible bootloader is installed.

### Updating through the web

Sign in and open **Firmware**. Select the app `.bin`
produced by this project, not the bootloader, partition table, or a merged
image, and confirm the upload. The browser streams the file to the inactive OTA
slot; keep the page open and do not remove power. The bridge validates the image
before selecting it and restarts after accepting it. The web interface blocks
interaction during the update and reloads the home page when the bridge returns;
sign in again after the restart. If reconnection cannot be confirmed within two
minutes, the result is unknown; check the bridge before retrying.

Uploads require the web session and CSRF header. The server checks the target
partition size, project name, and a rollback-compatible image marker, then uses
ESP-IDF image validation before changing the boot slot. Older images without the
marker are rejected. The marker is a compatibility check, **not a signature**:
secure boot is disabled, so use only firmware from a trusted source and verify
the HTTPS certificate. An authenticated administrator can install firmware.

The new app is marked valid only after NVS, Matter, the Tuya bridge, all saved
Matter endpoints, the BOOT task, and HTTPS server initialize successfully. If
initialization fails, times out, or the device resets before confirmation, the
rollback-capable bootloader returns to a previous bootable app, provided a valid
fallback exists. Without a valid fallback, USB recovery may be necessary. If the device hangs such that the watchdog
task cannot run, a power cycle may be needed. This is a startup check, not a
guarantee that every device or controller works. Rollback does not restore NVS
changes made by newer firmware; keep configuration backups for incompatible
schema changes.

## First use and commissioning

1. Power the bridge and use its configured Matter setup payload, or the OLED QR
   and manual code when no fabric is present, to add it in your controller app.
2. Complete Matter commissioning and Wi-Fi provisioning through the controller.
   The HTTPS interface requires a station IP; it is not a Wi-Fi setup portal.
3. Find the station IP on the OLED or in the serial log and open
   `https://<bridge-IP>/`.
4. Create the web account using BOOT and the OLED as described in
   [HTTPS and security](#https-and-security), then sign in.
5. In **Devices**, add devices manually or use **Import devices.json**.
   Enter a valid IPv4 address and check the protocol version, local key,
   device type, and DP IDs before saving. `0.0.0.0` and `255.255.255.255`
   are not accepted as device addresses.
6. Verify the device's reported state and its Matter endpoints.

The aggregator can be commissioned before any Tuya devices are configured.
If a device edit or deletion is saved but its Matter endpoint update fails,
the bridge attempts to restore the previous saved configuration and asks for a
restart. If storage or the restoration fails, the saved state is uncertain:
restart and check the device configuration before making further changes.
An interruption during a change is not an atomic rollback; keep a device
configuration backup.
Endpoints are published when devices are added. To open another pairing window,
use **Matter > Open pairing** and wait for the interface to confirm **Window
open**. The window lasts 15 minutes; **Close** closes it.
Bluetooth remains available for later commissioning windows.

The maintained Matter and Bluetooth build defaults are:

```ini
CONFIG_BT_ENABLED=y
CONFIG_ENABLE_CHIPOBLE=y
CONFIG_USE_BLE_ONLY_FOR_COMMISSIONING=n
CONFIG_BT_BLE_50_FEATURES_SUPPORTED=n
CONFIG_BT_BLE_42_FEATURES_SUPPORTED=y
CONFIG_BT_BLE_42_ADV_EN=y
CONFIG_DEVICE_VENDOR_ID=0xFFF1
CONFIG_DEVICE_PRODUCT_ID=0x8001
CONFIG_ESP_MATTER_MAX_DYNAMIC_ENDPOINT_COUNT=150
```

These enable Bluetooth and Matter BLE commissioning, select BLE 4.2
advertising rather than BLE 5 features, keep Bluetooth available after
commissioning, set the Matter vendor/product IDs, and set the dynamic-endpoint
budget.
The configured vendor and product IDs are development defaults, not a claim of
certification. Review identity, commissioning and endpoint-capacity settings
for the intended deployment and controller.

The optional ESP-Matter serial diagnostics/Wi-Fi/factory-reset shell is registered
only when `CONFIG_ENABLE_CHIP_SHELL` is enabled. It is disabled in the current
configuration; do not assume those console commands are available by default.

## Tuya devices and DP mapping

The default lwIP configuration permits up to 40 active TCP connections shared
by Tuya and other services. Actual capacity also depends on available memory;
this limit alone does not guarantee 30 simultaneous Tuya sessions.
The maintained lwIP limits are `CONFIG_LWIP_MAX_SOCKETS=58` and
`CONFIG_LWIP_MAX_ACTIVE_TCP=40`. Socket and endpoint limits share system
resources with other services; increasing them does not by itself guarantee
more usable devices.

Local Tuya keys must be obtained from your own account/device setup, for example
through TinyTuya. LAN discovery does **not** retrieve local keys.
Re-pairing a Tuya device can change its key; update the bridge configuration if
the existing key is no longer valid.

Manual configurations create one bridged endpoint per DP. Profile-based
configurations group the profile's DPs in one bridged endpoint. Device names, addresses, IDs,
keys, protocol versions, types, DP IDs, and endpoint IDs are stored in NVS.
Editing a name updates the bridge's Matter labels, but controllers may retain
their own names. Deleting a device removes its endpoints; going offline does
not, preserving endpoint identity and controller automations.

Device settings and saved endpoint IDs are written as one versioned NVS record.
Existing per-field records remain readable and are migrated when a device is
saved or an endpoint ID needs saving. Older firmware cannot read the new record:
after a downgrade or OTA rollback it may see an older legacy configuration, or
no configuration. Export a backup before updating and verify or restore devices
after a rollback. A failed NVS write can have an uncertain outcome; the bridge
disables the affected device until restart, when it reloads the durable record.

### Device types and compatibility

| Configured type | Matter endpoint | Current routing / limits |
| --- | --- | --- |
| `onoff` | On/Off light | Boolean on/off |
| `outlet` | On/Off plug-in unit | Boolean on/off |
| `dimmable` | Dimmable light | On/off and numeric level; reported levels are clamped to 0-254 |
| `rgb` | Extended color light (manual); dimmable light (profile) | On/off and level only; color-specific DP translation is not implemented |
| `cover` | Window covering | Experimental lift control; compatibility depends on the selected DP mapping |
| Contat sensor (`sensor`) | Contact sensor | Boolean-state reports; not a generic temperature/energy sensor mapping |

Tuya DP meanings and scales vary by product. Type selection alone does not
implement device-specific conversions or guarantee compatibility. In particular,
verify numeric scales and multi-function devices rather than assuming a generic
DP list is sufficient. Existing `onoff` devices remain lights; select `outlet`
for plug-in units.

### Compiled DP profiles

Profile mappings depend on the actual Tuya product. Not all profiles or Matter
controller interactions have been tested with physical devices.

The optional **DP profile** selector in the device editor lists definitions from
[`profiles/profiles.json`](profiles/profiles.json), embedded at build time.
Profiles are not downloaded or installed from the web. **Manual** retains the
original one-endpoint-per-DP behavior and existing configurations are not
migrated. Select a profile only when its DPs, ranges, and directions match the
actual device; the included examples are generic, not product identification.
For TinyTuya imports, [`profiles/categories.json`](profiles/categories.json)
maps category codes to candidate profile IDs. The build runs
[`profiles/generate_categories.py`](profiles/generate_categories.py) to validate
the references and generate `build/esp-idf/main/category_profiles_generated.h`.
Edit the JSON sources, not the generated header; changes take effect after
rebuilding and updating the bridge. A category's optional `janusProfiles` array
contains IDs from `profiles.json`; missing arrays mean no catalog match. Duplicate
category codes, duplicate profile IDs, and unknown references fail the build.
The firmware exposes the compiled mapping through `/api/categories`. Categories
`dsd` and `sxd`, absent from the catalog, retain their legacy light-profile
suggestions.
An existing device's profile cannot be changed: delete and re-add the device
if a different endpoint layout is needed. This changes Matter endpoint identity
and may require controller automations to be recreated.

The current file is an object containing `schemaVersion: 1` and a `profiles`
array; the original unversioned array is also accepted. Each profile has a
unique, stable `id`, display `name`, `type`, optional `supportLevel`
(`full`, `partial`, or `experimental`), and up to four `mappings`.
Each mapping has a `role` and numeric Tuya `dp`. Optional `direction` is
`report`, `command`, or `both`; legacy `report` and `command` booleans remain
supported. If both representations are supplied, they must agree. Two entries
may share a role only when their directions do not overlap and their DPs differ.
For example:

```json
[
  {"role":"onoff","dp":1,"direction":"report","dpType":"bool"},
  {"role":"onoff","dp":2,"direction":"command","dpType":"bool"}
]
```

Roles are `onoff`, `level`, `position`, `motion`, and `contact`. Optional `dpType`
must match the role: `bool` for `onoff`/`contact`, `value` for `level`/`position`,
and `enum` for `motion`. Other enum uses, `string`, and `raw` are rejected.
Numeric roles accept both `min` and `max` for the Tuya range (defaults 0–254
and 0–100); `invert` reverses the value. Contact is report-only and motion is
command-only.

The experimental `cover_123_open` and `cover_123_close` profiles use DP 1
(`open`, `stop`, `close`) for movement commands, DP 2 for target percentage,
and DP 3 for current percentage. Choose `cover_123_open` if Tuya reports 100
when fully open; choose `cover_123_close` if it reports 100 when fully closed.
Matter's internal lift percentage uses the opposite convention to many user
interfaces: 0 is open and 100 is closed. DP 7 movement reports are not mapped.
The older `cover_dp1` and manual mappings do not provide a Stop command.
These profiles and controller interactions have not been verified on hardware;
command acceptance does not confirm that the motor actually moved.

The `rgb_1_2` profile keeps its ID and stored mapping, but now exposes a Matter
dimmable light instead of advertising unsupported color control. Controllers may
cache the old device type; updating or re-pairing could be necessary and may
affect automations. Manual `rgb` endpoints retain their previous type.

Profile IDs and their mapping semantics are immutable after use. Metadata and
equivalent direction/type spellings do not change the stored fingerprint. A changed or
missing saved profile is rejected at startup rather than silently misrouting
commands; publish a new ID for changes. Profile state is persisted in NVS and
is not understood by older firmware, so a downgrade or OTA rollback to a version
predating profiles can misinterpret such devices. Back up configuration and
remove profile-based devices before downgrading. Device-specific configuration
is sensitive; do not include local keys or IDs in contributed profiles.

The web on/off control and displayed power state use the first configured DP
for manual devices, or the `onoff` mapping for profile-based devices.
State is **Unknown** until a response is received; sending a command is not proof
that the device applied it.
The bridge probes devices after 20 seconds without a response and allows
30 seconds for the probe response. Offline detection normally takes up to about
50 seconds after the last response, plus network/scheduling delays.
Offline endpoints report Matter `Reachable=false`, but controller apps may delay
or cache their own availability display.

### Import and export

**Export devices.json** downloads the configured Tuya devices, including their
local keys, network details, Matter types, DP IDs and selected profiles. The file
contains **unencrypted local keys**: store it securely and never publish it.
Import it using **Import devices.json** to review and restore the devices.
Saved profiles must exist unchanged in the destination firmware; incompatible
profiles are skipped and reported. This file does not restore Matter fabrics,
controller pairings or endpoint IDs. Export requires confirmation because it
includes local keys.

The same import button also reads a TinyTuya JSON file in the browser, proposes known
light/outlet mappings, and lets you select a DP profile or review the manual
type and DP IDs for each device. If a device has no Janus metadata and exactly one
profile matches its category, that profile is preselected for review. Category
alone does not establish DP compatibility; check the actual device's DP IDs,
ranges, directions and extra DPs before importing. Other possible profile
matches are marked using recognized DP codes and types.
If category mappings cannot be loaded, category-based preselection is disabled
and the review reports the error. If profiles cannot be loaded, supported
manual configurations remain available, but saved profiles cannot be restored.
Missing IP/version information can be completed by LAN discovery. Duplicate IDs,
subdevices, unsupported versions/categories, and incomplete entries are skipped
or reported; ambiguous mappings require manual review. The file limit is 5 MB.
See [Documentation/web/README.md](Documentation/web/README.md) for detailed import behavior.

Tuya control uses TCP port 6668; discovery listens on UDP ports 6666, 6667, and
7000. Allow local traffic between the bridge and devices. Guest-network isolation
or VLAN/firewall restrictions can prevent discovery and control.
If UDP discovery finds no devices, the bridge scans the local /24 in bounded
TCP batches; this fallback can take several seconds.
The 3.3/3.4 protocols use AES-ECB payload encryption; 3.4 also uses HMAC
authentication, and 3.5 uses AES-GCM. Raw frame payloads must not be treated as
plain JSON before protocol decoding.

## HTTPS and security

- HTTPS port **443** serves pages, assets, and the API, with up to eight open
  connections. TLS allocation can use PSRAM.
- HTTP port **80** redirects GET requests to the HTTPS home page with **308**.
  It does not preserve the requested path, serve API data, or accept mutations;
  POST/DELETE requests are rejected.
- A unique self-signed EC P-256 certificate/key pair is generated on first use
  and stored in the `web_tls` NVS namespace. Application updates preserve it;
  erasing NVS or factory-resetting the bridge removes it.
- Browsers warn about the self-signed certificate. Verify the bridge's identity
  before accepting it or trusting its certificate.
- The certificate includes `janus.local` and the station IP if available at
  generation time. An absent or changed IP can cause a name mismatch.
  This does not configure DNS/mDNS resolution for `janus.local`; use the known IP.

To create the first web account, press and release BOOT twice quickly (the two
releases must be within one second). Open `/recovery` using the link on the
sign-in page, enter the eight-digit code shown on the OLED, and choose a username
and password. After saving, the browser returns to the sign-in page. The code
expires after two minutes or five incorrect attempts; press BOOT twice again
for a new code. A working OLED is
required to create or recover the account, even though it remains optional for
other bridge functions. Do not share the code.

The username must contain 1–32 ASCII letters, digits, `_`, `-`, or `.`.
The password must contain 12–128 UTF-8 bytes; the browser form also requires at
least 12 characters. Use a unique password. The verifier is stored with a random
salt using PBKDF2-HMAC-SHA256 (100,000 iterations), not as plaintext.
To recover access, repeat the same BOOT/OLED procedure and save new credentials.
This replaces the web account and revokes existing sessions without erasing Tuya
devices or Matter fabrics. A factory reset removes the web account.

Login uses a Secure, HttpOnly, SameSite=Strict cookie. Up to four sessions are
valid for 12 hours; sessions and login rate limits are cleared on restart.
Five failed sign-ins in a minute temporarily block further attempts. Every
non-GET API request requires `X-Bridge-Request: 1`; login and setup also require
`Content-Type: application/json`.
Browsers may offer to save credentials after a successful sign-in or account
setup, depending on their password-manager settings and certificate trust.

Keep the bridge on a trusted LAN and do not expose it to the Internet. A
self-signed certificate accepted without verifying the device's identity can
allow an impersonator to steal credentials; the password does not prevent this.
NVS encryption is disabled: local keys, Wi-Fi credentials, the TLS private key,
and the password verifier must not be assumed protected against flash extraction.
Never commit local-key files, credentials, private keys, or real commissioning
codes to source control. Protect TinyTuya exports and do not publish photographs
of the commissioning QR/manual code.

The maintained storage and HTTPS-related build defaults are:

```ini
CONFIG_NVS_ENCRYPTION=n
CONFIG_CHIP_FACTORY_NAMESPACE_PARTITION_LABEL="fctry"
CONFIG_CHIP_CONFIG_NAMESPACE_PARTITION_LABEL="nvs"
CONFIG_ESP_HTTPS_SERVER_ENABLE=y
CONFIG_MBEDTLS_DEFAULT_MEM_ALLOC=y
CONFIG_MBEDTLS_CCM_C=y
CONFIG_MBEDTLS_GCM_C=y
CONFIG_MBEDTLS_HKDF_C=y
```

These select NVS encryption, Matter's factory/configuration partition labels,
HTTPS support, the default TLS allocator, and the listed mbedTLS features.
Partition labels must match the installed partition table. Changes to storage
encryption, partitions or TLS configuration require a deployment and migration
plan; changing a setting alone does not protect data already stored on a device.

## Web interface and diagnostics

The eight pages are **Overview**, **Devices**, **Endpoints**, **Network**,
**Matter**, **Diagnostics**, **Settings**, and **Firmware**. They use relative
API URLs over HTTPS. Device/system summaries refresh approximately every two
seconds while the browser tab is visible. The Matter
page refreshes its own pairing data without a redundant summary request and
regenerates the QR only when the payload changes.
Overview's **Last device error (15 min)** shows only the most recent Tuya device
`lastError` event, not global bridge ERROR logs. It shows **none** when no device
error was recorded in the last 15 minutes. The shared tracker uses monotonic
uptime, is kept in RAM, and resets on restart. Successful device responses and clearing the diagnostic
log do not erase a recent error; it expires 15 minutes after its occurrence.

Overview shows free PSRAM, remaining space in the running firmware partition,
and available NVS entries in the main `nvs` partition. The NVS card also shows
used and total entries; these are entry counts, not bytes, and available
entries exclude reserved entries. `/api/status` exposes the live NVS counts as
`nvs.availableEntries`, `nvs.usedEntries`, and `nvs.totalEntries`, and the
firmware space as `flash.appFreeBytes`. Unavailable measurements are `null`
with an explanatory error field. The API also retains `flash.unallocatedBytes`
for compatibility. The removed storage partition has no Overview card or API
flash metrics.

In **Diagnostics**, **Live: enabled/paused** controls log updates independently
of scrolling; runtime status continues updating while paused. Logs are a bounded
in-memory buffer, not persistent history. **Clear** removes displayed logs only
after a successful server response and ignores older in-flight responses.
Diagnostics polling runs while its page is visible; background tab polling
pauses and resumes with an immediate refresh when the tab becomes visible.
While Diagnostics is open, its runtime status refresh replaces the duplicate
summary status request.
Failed clears preserve the view and show an error; failed log/runtime refreshes
are reported in the browser console.
**Download log** saves the current complete bridge buffer, regardless of the
display filter or pause, as `Janus_YYYYMMDD_HHMMSS.log` using the browser's
local date and time.
**Hide** under **SSL errors** hides HTTPS `0x7780` messages and adjacent matching
follow-up lines by default; **Show all** restores them. This code can have causes
other than certificate rejection. API and serial logs are not filtered.

**Bridge Debug** and **Tuya Debug** independently control debug logging at
runtime. Both start off after reboot; disabling one restores its previous tag
levels. The **Reconnect policy** starts at **Baseline** after reboot.
**Jitter + limit 1** adds 0–2 seconds of jitter to the retry delay and limits
connection attempts to one at a time; retry a policy change if an attempt is
already in progress. Automatic reconnection runs in a separate task, so waiting
for an offline device does not block the receive task. Automatic attempts are
still made sequentially. The task requires an additional 8 KiB stack; actual
memory use and message latency depend on the workload. These controls are not
saved across reboots.

The maintained log lookup option is
`CONFIG_LOG_TAG_LEVEL_IMPL_LINKED_LIST=y`; dynamic tag-level control must also
be enabled (`CONFIG_LOG_DYNAMIC_LEVEL_CONTROL=y` in the current `sdkconfig`)
for the debug switches. A custom build that disables it reports the controls
as unavailable.

The **Reboot** button under **Firmware** asks for confirmation before restarting the
bridge. A progress dialog remains open until the bridge returns, then opens the
home page. Saved configuration is preserved, but web sessions end and you must
sign in again. If the bridge does not return within two minutes, check it before
retrying. A 10-second BOOT hold is a **factory reset**, not a normal reboot.
**Factory reset** under **Firmware** performs that same factory reset after confirmation.
It erases the main NVS and `fctry` partitions, including Wi-Fi, Matter fabrics,
Tuya devices, the web account and HTTPS identity. A progress dialog waits until the
bridge stops responding at its current address. A lost connection alone cannot
confirm that the reset completed; check the device and set it up again afterward.

For local UI development and web tests, see [Documentation/web/README.md](Documentation/web/README.md).
Serving the static files alone does not provide the firmware API.

### API overview

| Method | HTTPS route | Purpose |
| --- | --- | --- |
| GET | `/auth` | Sign-in page |
| GET | `/recovery` | Account creation/recovery page |
| GET | `/auth.js` | Script used by the sign-in and recovery pages |
| POST | `/api/auth/login` | Sign in with `username` and `password` |
| POST | `/api/auth/setup` | Create or replace the account with `username`, `password`, and OLED `code` |
| POST | `/api/auth/logout` | Revoke the current session |
| GET | `/api/devices` | Device list and reported state |
| GET | `/api/profiles` | Compiled, validated DP profiles |
| GET | `/api/categories` | Compiled Tuya category-to-profile mappings |
| POST | `/api/devices` | Add or update a device |
| POST | `/api/devices/export` | Export device configuration and local keys; requires authentication and CSRF header |
| DELETE | `/api/devices/{index}` | Delete a device and its endpoints |
| POST | `/api/devices/{index}/control` | Send on/off to the manual first DP or profile `onoff` DP, e.g. `{"on": true}` |
| GET | `/api/discovery` | Discover Tuya LAN devices |
| GET | `/api/matter` | QR payload, manual code, and window status |
| POST | `/api/matter` | Request `{"action": "open"}` or `{"action": "close"}` |
| GET | `/api/status` | Runtime, network, device count, and Matter status |
| POST | `/api/reboot` | Reboot the bridge after responding |
| POST | `/api/reset-nvs` | Request the same factory reset as a 10-second BOOT hold |
| GET | `/api/display` | OLED timeout in seconds |
| POST | `/api/display` | Save `{"timeoutSeconds": 300}` (`0` disables automatic power-off) |
| GET | `/api/led` | LED controller availability and eight saved state settings |
| POST | `/api/led` | Save the eight LED state settings |
| GET | `/api/logs` | Recent captured log lines |
| DELETE | `/api/logs` | Clear the captured log buffer |
| GET | `/api/debug` | Bridge and Tuya debug settings |
| POST | `/api/debug` | Set a debug component, e.g. `{"component": "tuya", "enabled": true}` |
| GET | `/api/reconnect-policy` | Current reconnect policy |
| POST | `/api/reconnect-policy` | Set `{"mode": "baseline"}` or `{"mode": "jitter_limited"}` |
| GET | `/api/ota` | Check OTA availability and maximum image size |
| POST | `/api/ota` | Upload a raw `application/octet-stream` firmware image |

Use the device `index` reported by the API, not its position in a displayed list.
Except for `/auth`, `/recovery`, `/auth.js`, login, and setup, routes require the session cookie; APIs
return HTTP 401 without it. Logout also requires a session.
Matter mutations are scheduled on the Matter thread; acceptance of the POST
does not prove completion. The web interface polls to confirm the window change.
Device, Matter, log, and system-status JSON responses share serialization cleanup;
serialization failures are logged and return HTTP 500.

## Status LED

The bridge drives a chain of WS2812 or SK6812 RGB LEDs using RMT. All LEDs
display the same status color and effect. The default is one LED in GRB order.
The defaults in [sdkconfig.defaults](sdkconfig.defaults) are:

```ini
CONFIG_BRIDGE_LED_TYPE_WS2812=y
# CONFIG_BRIDGE_LED_TYPE_SK6812 is not set
CONFIG_BRIDGE_LED_GPIO=48
CONFIG_BRIDGE_LED_COUNT=1
CONFIG_BRIDGE_LED_COLOR_ORDER_GRB=y
```

Select exactly one LED type. For SK6812 RGB, select
`CONFIG_BRIDGE_LED_TYPE_SK6812=y` instead of WS2812:

```ini
# CONFIG_BRIDGE_LED_TYPE_WS2812 is not set
CONFIG_BRIDGE_LED_TYPE_SK6812=y
CONFIG_BRIDGE_LED_GPIO=48
```

Change `CONFIG_BRIDGE_LED_GPIO` to the data pin when necessary. Set the LED
count from 1 to 1024 and select RGB, GRB, or BRG to match the chain. Longer
chains take more time to update, so short activity indications may be delayed;
ensure the power supply and wiring are rated for the connected LEDs. In an
existing configuration, use **Bridge status LED** in `idf.py menuconfig`, then
rebuild and install the firmware. The GPIO option accepts 0–48; verify the selected GPIO
supports output and is not used by flash, PSRAM, the OLED, BOOT or other
hardware. SK6812 RGBW is not supported. In the SDK Configuration editor or
`idf.py menuconfig`, **Bridge status LED > Default LED profiles** configures
each state's color (`0xRRGGBB`), brightness, and effect for new installations.
Rebuild after changing these options. Settings has independent color and
brightness (0-100%) for
each state. Booting, uncommissioned, commissioning window open, active
commissioning, OTA update, idle and web page open support off, solid, blink and breathe;
Tuya and Matter activity support only off and solid. Active commissioning is indicated while
the Matter fail-safe is armed; this can also include other fail-safe operations.
The LED checks Matter commissioning state at most five times per second while
the bridge is ready and not booting or updating.
Priority is OTA, boot, active commissioning, open window, uncommissioned,
web page open, activity and commissioned idle. The initial build defaults are:

| State | Color | Brightness | Effect |
| --- | --- | --- | --- |
| Booting | `#387BFF` | 50% | Breathe |
| Not commissioned | `#FAFF0C` | 50% | Breathe |
| Commissioning window open | `#387BFF` | 50% | Blink |
| Commissioning active | `#387BFF` | 50% | Breathe |
| Firmware update (OTA) | `#FB1910` | 50% | Breathe |
| Idle | `#FFFFFF` | 50% | Off |
| Tuya send / receive | `#387BFF` | 2% | Solid |
| Matter send / receive | `#00FF00` | 2% | Solid |
| Web page open | `#FF0000` | 50% | Blink |

Settings already saved in NVS take precedence over build defaults, including
after a firmware update. Existing installations get the configured web-page
default until the new profile is saved. Change settings in the web interface.
The web indication is active while at least one authenticated bridge page is
open, including background tabs. A closing page sends a best-effort notification;
if it is not delivered, the indication expires after 150 seconds without a
heartbeat. Browser suspension or a network interruption can also cause it to
expire while a page is open. Each session can track up to 16 pages, including
recently closed pages until their tracking records expire. The LED reveals that the web interface is in use;
set this profile to Off if that is undesirable.
Activity indications last approximately 30 ms and repeated events can be
coalesced; disabled activity profiles do not interrupt idle. Tuya activity covers
sent frames and successfully decoded received frames, including session and
polling traffic. Matter activity covers mapped bridge attribute updates and
successful local DP reports, not a guarantee of network delivery or all Matter traffic.
Settings are persisted in the main NVS
namespace `status_led` and reset with the rest of bridge NVS. Hardware and NVS
errors are logged. The settings page reports when the LED controller is
unavailable. The LED starts after NVS initialization and cannot indicate USB
flashing or bootloader execution. OTA indication covers upload and validation
until restart; the boot indication then takes over.

The LED API represents `states` as nine objects in the order listed above,
each with integer `color` (0xRRGGBB), `brightness` (0-100), and `effect`
(0 off, 1 solid, 2 blink, 3 breathe). GET also returns boolean `available`.
POST replaces all nine settings together. Existing eight-profile settings are
preserved and receive the configured web-page default. Existing five-profile
settings are loaded with idle and both activity profiles off. After saving, the
new firmware stores the complete configuration separately; older firmware uses
its earlier saved snapshot, if present, or its defaults. The versions do not
merge settings changed while another version was running.
Previously saved blink or breathe activity effects continue to load, but must be
changed to off or solid before LED settings can be saved.

## OLED I2C (SH1106 or SSD1306, 128x64)

With the bridge powered off, connect the 3.3 V OLED as follows:

| OLED | ESP32-S3 |
| --- | --- |
| VCC | 3V3 |
| GND | GND |
| SDA | GPIO4 |
| SCL | GPIO5 |

GPIO4 and GPIO5 are the default I2C pins. The following AI-generated
YD-ESP32-S3 pinout illustration is a reference; verify the pinout and available
GPIOs on your specific board.

![YD-ESP32-S3 board pinout](Documentation/ESP32%20S3-N16R8.webp)

Use a module compatible with 3.3 V power and logic. I2C pull-ups must go to
3.3 V, not 5 V; most OLED modules include them. Verify GPIO4 and GPIO5 are
exposed and free on your particular board.
The firmware probes addresses `0x3C` and `0x3D`.
Select the controller that matches your display under `idf.py menuconfig` >
**Bridge OLED** > **OLED controller**. The controller cannot be identified
from its I2C address; SH1106 and SSD1306 require different drivers. SH1106
remains the default. You can also disable the display or change its pins.
The project defaults are:

```ini
CONFIG_BRIDGE_OLED_ENABLE=y
CONFIG_BRIDGE_OLED_CONTROLLER_SH1106=y
# CONFIG_BRIDGE_OLED_ROTATE_180 is not set
CONFIG_BRIDGE_OLED_SDA=4
CONFIG_BRIDGE_OLED_SCL=5
```

Existing `sdkconfig` files retain their configured pins; update them with
`idf.py menuconfig` if needed. Previously published firmware is unchanged:
check the README in its release ZIP for its actual pin settings.

For SSD1306, select **SSD1306** instead (`CONFIG_BRIDGE_OLED_CONTROLLER_SSD1306=y`).
To mount either controller upside down, enable **Bridge OLED** >
**Rotate OLED display 180 degrees** (`CONFIG_BRIDGE_OLED_ROTATE_180=y`).
The default is off; rebuild and install the firmware after changing it.
Disable **Enable 128x64 I2C OLED display** to turn off OLED support. SDA
and SCL accept GPIO values 0–48 while the display is enabled; select pins
actually available and suitable for I2C on the board, without conflicts.
The disabled setting is written as `# CONFIG_BRIDGE_OLED_ENABLE is not set`.
Missing or failing displays are logged and do not stop the bridge.
However, web account creation and recovery require a functioning OLED. While an
account setup code is active, it temporarily replaces the normal OLED screen.

Once commissioned, the OLED shows the station IP, Wi-Fi connection,
Matter commissioning status, and reachable/total Tuya devices.
By default it turns off after 300 seconds; a short BOOT press wakes it and
restarts the timer. Set the timeout under **Settings** in seconds (0 disables
automatic power-off, maximum 86400). The value is persisted in the main NVS
namespace `oled`, key `timeout_s`, and survives restarts and firmware updates.
The timer starts when commissioning completes or the bridge starts already
commissioned. The display stays on while uncommissioned or while a web-account
setup code is active; the timeout restarts when that code is no longer active.
If settings cannot be loaded, the error is logged and the OLED stays on.
Web and OLED labels are in English; saved device names are not renamed.
Commissioned does not mean a controller is currently online.
With no Matter fabrics, it shows the commissioning QR, manual code, and whether
the commissioning window is open. This does not open a closed window.
The QR uses dark modules on a lit background with a four-module quiet zone;
a version 1 payload is drawn at two pixels per module (version 2 at one).
State is checked each second and the display is written only when it changes.
The six status lines use uniform 11-pixel spacing at rows 0, 11, 22, 33, 44,
and 55, keeping all 7-pixel-high text inside the 64-pixel display.
The sixth row of the commissioned status screen shows **Uptime: DDDD:HH:MM:SS**,
using monotonic time since boot, zero-padded days, and hours from 00 to 23.
It fits exactly on one row through 9999 days. Beyond that, the label is preserved
and the end is clipped to the OLED's 21-character width.
The device-error count in `/api/status`'s `deviceErrors15m` counts distinct device/message pairs with
an occurrence in the last 15 minutes; repeated errors for the same device and
message count once and renew that pair's expiry. The same message on different
devices counts separately. Identity uses the Tuya device ID, not a reusable
configuration slot. Global bridge errors are not counted. The count is
zero when no device errors remain in the window.
The uncommissioned pairing/QR screen is unchanged.
The manual code and QR are pairing credentials: do not publish photos of them.

## BOOT button

When the bridge has no Matter fabrics, press and release BOOT (GPIO0) once to
open a 15-minute pairing window. An already-open window is left unchanged.
The pairing action waits about one second to distinguish a double press.
A short press also wakes the OLED, including while commissioned. Two short presses with releases
within one second open the web account setup window instead, whether or not
the bridge is commissioned.
Hold BOOT for 10 seconds to perform the existing factory reset, which erases
the bridge's NVS configuration and Matter fabrics. A reset hold does not also
trigger pairing on release. Button transitions are debounced for 50 ms.

## Agent skills

The compact [Agent Skills](.agents/skills/) help explain code, optimize
performance, verify Tuya–Matter compatibility, protect persistence and OTA,
maintain code consistency, review concurrency, protect privacy, diagnose ESP-IDF
and reconnection, and validate hardware. They use the open Agent Skills format
and load on demand.
Discovery depends on the harness: Codex and compatible Copilot surfaces can
discover `.agents/skills/`; for other harnesses, copy the desired skill
directories to their supported project skills location (for example,
`.claude/skills/` for Claude Code). Start a new session if necessary.

### Manual AI analysis

The [AI skill analysis workflow](.github/workflows/ai-analysis.yml) runs a
read-only Copilot CLI analysis for every skill in `.agents/skills/`. To use it:

1. Make the workflow and skills available on GitHub. Give an account with Copilot
   access a fine-grained personal access token with the **Copilot Requests**
   permission, and add it as the Actions secret `COPILOT_GITHUB_TOKEN`.
2. Optionally set the Actions variable `AI_ANALYSIS_MODEL` to an available Copilot
   CLI model. If omitted, Copilot chooses its default model.
3. In **Actions → AI skill analysis → Run workflow**, select the branch and run it.
   Read the job summary or download `ai-skill-analysis` for `report.md` and
   `report.json`. The artifact is retained for 14 days.

Each skill starts a separate Copilot session and may consume multiple requests;
usage, model availability, cost, and rate limits depend on the account and
plan. Repository context is sent to Copilot and its model provider. Check the
repository's Actions and artifact
access settings and review the report for sensitive information before sharing.

The analysis is static and read-only: it does not run tests, builds, performance
measurements, or hardware checks. Failed or incomplete skill analyses are
identified in the report; a failure makes the job fail and preserves any partial
report. Verify findings manually. The report schema and ordering are consistent,
but AI findings can differ between executions.

## Code organization

| File / directory | Responsibility |
| --- | --- |
| [main/app_main.cpp](main/app_main.cpp) | Startup, Matter attribute/event callbacks, and BOOT task |
| [main/tuya_bridge.cpp](main/tuya_bridge.cpp) | LAN discovery/transport, NVS configuration, DP routing, and endpoint lifecycle |
| [main/tuya_protocol.cpp](main/tuya_protocol.cpp) | Wire framing, crypto, and session negotiation |
| [main/tuya_liveness.h](main/tuya_liveness.h) | Probe and response-timeout state |
| [main/matter_service.cpp](main/matter_service.cpp) | Shared, stack-locked status/code reads and scheduled window changes |
| [main/recent_error.h](main/recent_error.h) / [main/recent_error.cpp](main/recent_error.cpp) | Last device error and rolling distinct device/error counts with synchronized access |
| [main/web_server.cpp](main/web_server.cpp) | HTTPS routing, JSON responses, HTTP redirect, and log capture |
| [main/web_auth.cpp](main/web_auth.cpp) | Web account, setup code, sessions, and request authorization |
| [main/web_tls.cpp](main/web_tls.cpp) | Certificate generation and persistent TLS identity |
| [main/oled_display.cpp](main/oled_display.cpp) | OLED driver setup and display task |
| [main/oled_frame.h](main/oled_frame.h) | Monochrome text/QR framebuffer |
| [main/boot_button.h](main/boot_button.h) | Debounce, short-press, and reset-hold state |
| [web/](web/) | Framework-free HTML/CSS/JavaScript embedded in firmware |
| [profiles/](profiles/) | DP profiles, category mappings, and header generator |
| [tests/](tests/) | Host C++ tests, category-generator tests, and web regression tests |
| [Documentation/](Documentation/) | Web guide, third-party notices, and board pinout |
| [third_party_licenses/](third_party_licenses/) | License texts for third-party components |

Responsibilities are separated through small shared helpers rather than an
artificial class hierarchy. Web, OLED, and BOOT use the Matter service while
retaining distinct pairing policies. Routing tables use octal PSRAM and the
receive task runs on Core 0. Frame resynchronization scans a receive snapshot
without repeatedly shifting its contents, retaining partial frames for the
next receive. Per-device synchronization prevents receive, connection, command,
and edit/delete operations from using a codec concurrently. A busy device can
temporarily reject a command or edit; retry it. Socket generations discard
readiness notifications from connections replaced while `select` was waiting.
Managed dependencies are kept separate from application code.

## Host tests

First configure/build the firmware so managed dependencies are available.
With `IDF_PATH` set and a host C/C++ toolchain available, run from the project root:

```powershell
cmake -S tests -B build-tests
cmake --build build-tests
ctest --test-dir build-tests --output-on-failure
```

The test suite also checks OLED QR scaling, polarity and the quiet zone.
BOOT button tests cover short/double presses, contact bounce, and the reset
threshold. Web authentication host tests simulate HTTP, NVS, time, and the
RTOS; they do not replace testing on the ESP32.
Protocol tests cover session establishment, 3.3/3.4 payload/header placement,
and fragmented frames mixed with noise and oversized headers. Liveness tests
check probe/timeout transitions.
Recent-error tests check the exact 15-minute expiry boundary, distinct device/message
pairs, repeated-error renewal, ordering, message normalization, and bounds.
OLED tests also verify uptime formatting and that the uptime footer fits
without overwriting status lines.

On Windows, run the host commands in a Visual Studio Developer PowerShell or
another environment providing a host compiler, while retaining `IDF_PATH`.
Use a separate build directory from the ESP32 firmware build.

For the web regression suite and category-generator tests:

```powershell
node --test tests\web-status.test.cjs
python -m unittest discover -s tests -p test_generate_categories.py
```

Web tests cover reported power state, save/delete/import behavior, incremental
Matter refresh and request races, polling, and diagnostic toggle/clear/errors.
Host tests and successful builds do not replace physical controller, button,
display, and device interoperability checks.

## Troubleshooting and limitations

- **Session key rejected / device offline:** check the current local key,
  protocol version, IP, and LAN reachability. Discovery cannot repair a wrong key.
- **No web access:** confirm Wi-Fi provisioning and the station IP, then use
  HTTPS. Check the browser's certificate warning and local firewall/isolation.
- **Controller still shows an offline device as online:** allow for controller
  caching; compare the bridge's status. Do not delete/re-add devices merely to
  force an availability refresh.
- **New endpoints or names are delayed:** controllers may take time to process
  bridge changes or retain their own names.
- **OLED shows corrupt/shifted pixels:** verify the 128x64 module, selected
  controller, wiring, and power. SH1106 and SSD1306 drivers are not interchangeable.
- **Serial port unavailable:** close other monitors and confirm the board's
  current port before flashing.
- **Missing type-specific behavior:** numeric scales and RGB color mappings
  require device-specific support; advertised endpoint types are not evidence
  that every Tuya feature is implemented.

The firmware is intended for devices you own or are authorized to control.
It does not retrieve cloud credentials or bypass device ownership.
