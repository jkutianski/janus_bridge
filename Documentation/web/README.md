# Web example

Static, functional demo of the bridge web interface.
Interface labels and messages are in English; user-defined device names are
preserved as entered.

The bundled QRCode.js file is subject to its
[license and copyright notices](../../web/qrcode.LICENSE.txt). See the project-wide
[third-party notices](../THIRD_PARTY_NOTICES.md) when distributing the firmware.

## Open

Open it directly in VS Code or start a local server from the project root:

```powershell
cd web
python -m http.server 8080
```

Then open `http://localhost:8080`.

The [favicon](../../web/favicon.svg) uses the project's [logo](../../logo.svg).

When built as part of this ESP-IDF project, the files are embedded in the
firmware and use the bridge API. For switches, the displayed state comes from
the first configured DP and is only known after receiving it from the device.
The interface refreshes approximately every two seconds.
Alongside **Free PSRAM**, Overview displays **Free firmware flash** (unused bytes
in the running app partition) and **Available NVS** (available, used, and total
entries in the main NVS partition). `/api/status` supplies `flash.appFreeBytes`
and `nvs.availableEntries`, `nvs.usedEntries`, and `nvs.totalEntries`.
Unavailable values are `null` with an explanatory error field. Available NVS
entries exclude reserved entries and are not byte counts; fragmentation can
also limit individual writes. The removed `storage` partition has no card or
API flash metrics; web assets remain embedded in the firmware.
Overview shows **Last device error (15 min)** from `/api/status`'s `lastError`
field: the most recent Tuya device error event, or **none** once 15 minutes have
passed without a new device error. Global bridge ERROR logs do not appear in
Overview or replace a device error. The API also tracks the number of distinct
device/message pairs seen in the last 15 minutes.
Repeats count once and renew the pair's expiry; the count is available as
`deviceErrors15m` in `/api/status`. The tracker resets on
restart, not when diagnostic logs are cleared.
The sixth OLED status line shows uptime since boot as **Uptime: DDDD:HH:MM:SS**,
with zero-padded days and hours from 00 to 23. Beyond 9999 days, the label is
preserved and the end is clipped. The pairing/QR screen is unchanged.
Summary polling requests device and system status; the Matter page fetches its
own pairing status without a redundant summary request.
The bridge periodically queries each device. If it stops responding, the
bridge marks its state as unknown and its Matter endpoints as unavailable.
Detection normally takes up to about 50 seconds, plus network delays.
The endpoint table supports horizontal scrolling on narrow screens.
When deleting a device, the interface waits for confirmation from the bridge
before removing it from the list. The bridge removes its Matter endpoints and
reports the change; connected platforms may take time to update their lists.
When editing a name, the bridge updates each endpoint's Matter label.
Google Home may retain its own name rather than reflect the change
automatically; if so, also change the name in Google Home.

To pair the bridge again, open the window from the Matter page and check that
it is shown as open before starting discovery in the controller app.

The device editor offers compiled **DP profiles** as an alternative to manual
DP IDs. A profile groups its mapped DPs into one Matter endpoint. Existing
devices retain their manual mappings; changing an existing device's profile
requires deleting and re-adding it. Profiles are defined in the project and
cannot be uploaded through the web interface. Partial and experimental
profiles display a warning in the editor and endpoint/device lists. The RGB
profile exposes a dimmable Matter light because color translation is unavailable;
controllers may need to refresh or re-pair after this type changes. See the
[profile documentation](../../README.md#compiled-dp-profiles) for limits and
downgrade precautions.
In **Settings**, set the commissioned OLED timeout in seconds from 0 to 86400
(default 300; 0 keeps it on). The setting is saved in NVS. A short BOOT press
wakes the screen and restarts the timeout. The OLED stays on while
uncommissioned or while an account setup code is active. If settings cannot be
loaded, the screen stays on and the error is reported.
The same page configures the status LED's color, brightness and
effect separately for boot, uncommissioned, open commissioning window,
commissioning with Matter fail-safe armed, OTA upload, idle, Tuya activity and
Matter activity, and web page open. OTA takes priority, followed by boot, active
commissioning, open window, uncommissioned, web page open, activity and commissioned idle. New configurations
default to idle off and Tuya/Matter activity solid at 2% brightness. Build-time
defaults can be configured under **Bridge status LED > Default LED profiles**
in the SDK Configuration editor; existing saved settings take precedence. The
web-page profile defaults to red at 50% brightness with Blink; older saved
profiles retain their values. An authenticated page sends heartbeats while
open, including in the background. Closing it sends a best-effort notification;
otherwise its indication expires after 150 seconds. Browser suspension or network
interruptions can cause an open page's indication to expire. Set the profile to
Off if revealing web-interface use via the LED is undesirable. Each session can
track up to 16 open or recently closed pages.
Tuya send/receive and mapped Matter updates produce
approximately 30 ms indications; bursts of the same type can be coalesced.
The activity profiles accept only Off or Solid; previously saved Blink or
Breathe settings must be changed before saving.
USB flashing cannot be indicated by the running firmware.
The LED type (WS2812 or SK6812 RGB), GPIO, count, and color order are build settings; see the
[status LED instructions](../../README.md#status-led).
Bluetooth remains initialized after the first pairing to allow new pairing
windows.
If the bridge has no Matter fabrics, pressing and releasing BOOT once also opens
a 15-minute pairing window after a short delay. Two quick presses instead open
the web-account setup window; an isolated short press wakes the OLED while commissioned.
Holding BOOT for 10 seconds still performs a factory reset.
The Matter page updates the window status without regenerating the QR unless
the code changes.

## HTTPS on the bridge

Open `https://<bridge-IP>/`. Port 443 serves the pages and API;
HTTP on port 80 only redirects GET requests to the HTTPS home page and
does not accept device changes or serve API data.
Interface requests use relative paths and remain on HTTPS.
TLS uses the system memory allocator, which can use the ESP32-S3 PSRAM for
concurrent connections without exhausting internal memory.
The server supports up to eight open HTTPS connections.

A self-signed certificate with a unique key is generated on first boot and
stored in the NVS namespace `web_tls`. The identity survives restarts and
application flashes; erasing NVS removes it.
The browser displays a warning until you accept the certificate or install
it as trusted. The certificate includes `janus.local` and the IP if available
at generation time; a different IP may cause a name mismatch warning.
This does not configure mDNS resolution for `janus.local`.

The interface and API require a web account. To create or recover it, press and
release BOOT twice within one second, open `/recovery` from the sign-in page,
then enter the eight-digit code displayed on the OLED within two minutes. Five incorrect
codes close the setup window. Recovery replaces the account and invalidates
sessions, but does not erase devices or Matter fabrics; after saving, the
browser returns to sign in. A functioning OLED is
required for this procedure. See the [security instructions](../../README.md#https-and-security)
for credential rules and API headers.

Sign-in uses a secure session cookie; sessions expire after 12 hours and are
cleared on restart. The private key and password verifier are stored in
unencrypted NVS. Accepting a self-signed certificate without verifying its
identity can allow credential theft. Do not expose the bridge to the Internet;
keep it on a trusted network.

## Firmware update

In **Firmware**, select a compatible Janus Bridge app
`.bin` and confirm. Keep the page open and power connected until the bridge
accepts it and restarts. A blocking spinner remains visible until the bridge
returns, then the home page reloads and prompts for sign-in. If the upload
response is lost, the page also checks for a restart without retrying the
upload. If the bridge does not return within two minutes, the result remains
unconfirmed; check the bridge before retrying.
The **Bridge device** card asks for confirmation before restarting the bridge.
A progress dialog waits for the bridge to return and opens the home page.
Saved configuration is preserved; sign in again after it returns. If the bridge
does not return within two minutes, check it before retrying.
**Factory reset** performs the BOOT-button factory reset after confirmation, erasing
NVS and factory data including Wi-Fi, Matter, Tuya devices, the web account and
HTTPS identity. The progress dialog reports when the bridge stops responding at its
current address; this alone cannot confirm that the reset completed. Check the
device and set it up again afterward.

OTA requires the rollback-capable bootloader and matching application to be
installed over USB first. The update is written to an inactive slot and is
confirmed only after startup checks; an unsuccessful first boot rolls back.
The compatibility marker is not a signature and secure boot is disabled.
See the [OTA instructions](../../README.md#updating-through-the-web) for setup,
security and limitations.

In Diagnostics, the live log toggle pauses and resumes updates independently
of scrolling. It starts enabled; pausing preserves the displayed logs while
runtime status continues updating. Only recent logs available on the bridge
are retained.
**Download log** requests the current complete bridge buffer, including filtered
lines even when live updates are paused. The filename is
`Janus_YYYYMMDD_HHMMSS.log` using the browser's local date and time.
**Hide** under **SSL errors** hides HTTPS `0x7780` errors and their adjacent
matching handshake and HTTP follow-up lines by default. Choose **Show all**
to see them, including while live updates are paused. `0x7780` may have causes
other than certificate rejection. Filtering affects only the displayed log;
the API and serial console retain the original messages.
The Bridge Debug and Tuya Debug switches independently enable DEBUG-level logs
for the project's bridge and Tuya components. Both start off after a device
restart; turning one off restores its components' previous log levels. Debug
logging applies to future events and also appears on the serial console. The
firmware contains only a small number of other DEBUG messages.
The default configuration uses ESP-IDF's linked-list tag lookup without the tag
cache to prevent stale levels for identical tag names at different addresses.
This can increase log-level lookup time when many tag overrides are present.
With Bridge Debug enabled, `bridge-diagnostics` logs a complete window roughly
every 10 seconds: policy, actual window duration, currently active Tuya TCP
connections, connection attempts, reconnect attempts (all attempts after a
device's first since boot or deletion), successful attempts, and ENOMEM errors
observed in Tuya TCP socket operations. `sram_min` is the minimum sampled free
8-bit-capable internal memory in bytes; `sram_max_block` is the minimum sampled
largest free block in that memory. Samples are taken roughly every 100 ms, so
shorter-lived memory minima may be missed; the fields are not lifetime minima.

The Diagnostics reconnect policy selector starts at Baseline after reboot.
Baseline uses the existing retry cadence; Jitter + limit 1 adds 0–2 seconds of
random delay to the 2-second retry delay and permits at most one connection
attempt in flight, including attempts initiated by device saves. A save is
still retained if its immediate attempt is deferred. Switching policies does
not disconnect devices; if an attempt is in progress, retry the switch. Any
partial metrics window is discarded when switching modes. To compare, enable
Bridge Debug, select each mode in turn, and collect multiple complete windows
under comparable device and network conditions. No comparison is implied without
measurements on the device.
Clear removes displayed logs only after the bridge confirms success and
discards older in-flight log responses. A failed clear preserves the displayed
logs and shows an error. Failed log and runtime refreshes are reported in the
browser console without replacing the displayed data.
JSON serialization failures in the bridge's GET API return HTTP 500.

## Device import and export

**Export devices.json** downloads the configured devices and their local keys,
network details, types, DP IDs and profiles. The file contains unencrypted keys;
store it securely and do not publish it. Import it with **Import devices.json**
to review and restore the saved mappings. A saved profile must exist unchanged
in the destination firmware or that device is skipped and reported. Matter
fabrics, controller pairings and endpoint IDs are not included.

In Devices, select **Import devices.json** and open the TinyTuya JSON file
(usually `devices.json`). Choose a compiled DP profile or review each device's
manual Matter type and DP IDs before importing it. Profiles whose mapped DP
numbers, recognized codes, types and known category are compatible are labeled
as possible matches. For entries without Janus metadata, a profile is selected
automatically only if it is the sole profile for the category; ambiguous or
unknown categories remain manual. This category-only selection does not verify
DP IDs, ranges, directions, extra DPs, or device behavior; check them before
importing. Profile support warnings are shown when selected. If
profiles cannot be loaded, the review reports the error and manual import
remains available. Category-to-profile mappings come from the firmware's
compiled `profiles/categories.json`; if they cannot be loaded, profiles are
not preselected and the review reports the error.

The bridge suggests manual types for known light and outlet categories and
boolean `switch` DPs from `mapping`.
Category `kg` is suggested as a light; `tdq` requires selecting a type.
Suggested lights expose only on/off control. Categories in the
[Tuya list](https://github.com/tuya/tuya-home-assistant/wiki/Supported-Device-Category)
without functional support are skipped and reported in the results. Covers
(`cl`) and contact sensors (`mcs`) can be reviewed even without DP metadata,
but require a profile;
other unrecognized categories require checking compatibility.
If no DPs are recognized or there are more than four, enter them manually.
Suggestions do not guarantee compatibility. Existing IDs, duplicate entries
in the file, and subdevices are skipped.
When duplicate entries have the same key, missing IP and version values are
completed using the data available in both entries.

Enter missing IP addresses and versions manually in the review. The bridge does
not discover devices or inspect their DPs. Select a profile or mapping only after
checking the actual device. A valid IP and supported version (3.3, 3.4, or 3.5)
are required before import. Unsupported versions are skipped. Results report
skipped entries, errors, and devices saved offline. The file can be up to 5 MB.

Devices are published as Matter endpoints of the bridge and retain their
identifiers across restarts. Google Home may take time to show changes.
Existing On/Off devices remain published as lights. New outlets are published
as Matter On/Off plug-in units.

The file contains local keys. It is read in the browser, and keys for selected
devices are sent to the bridge over HTTPS. Use a trusted network, verify the
certificate, and protect the file.

To run the interface status tests from the project root:

```powershell
node --test tests\web-status.test.cjs
```
