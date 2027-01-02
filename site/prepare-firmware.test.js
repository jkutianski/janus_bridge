import { test } from "node:test";
import assert from "node:assert/strict";
import { mkdtempSync, writeFileSync, readFileSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { spawnSync } from "node:child_process";
import { fileURLToPath } from "node:url";
import { mergeArguments, firmwareManifest } from "./prepare-firmware.js";
import { languageForBrowser, messages } from "./messages.js";

test("initial install merges all release offsets with the actual flash settings", () => {
  const root = mkdtempSync(join(tmpdir(), "janus-site-"));
  try {
    for (const name of ["boot.bin", "partition.bin", "ota.bin", "app.bin"]) writeFileSync(join(root, name), "test");
    const config = {
      extra_esptool_args: { chip: "esp32s3" },
      flash_settings: { flash_size: "16MB", flash_mode: "dio", flash_freq: "80m" },
      flash_files: { "0x50000": "app.bin", "0x0": "boot.bin", "0x3a000": "ota.bin", "0x8000": "partition.bin" },
    };
    const args = mergeArguments(root, config);
    assert.deepEqual(args.slice(-8), [
      "0", join(root, "boot.bin"), "32768", join(root, "partition.bin"),
      "237568", join(root, "ota.bin"), "327680", join(root, "app.bin"),
    ]);
    assert.equal(args[args.indexOf("--flash_size") + 1], "16MB");
    assert.throws(() => mergeArguments(root, { ...config, extra_esptool_args: { chip: "esp32" } }), /ESP32-S3/);
    assert.throws(() => mergeArguments(root, { ...config, flash_files: { ...config.flash_files, "0x0": "../boot.bin" } }), /unsafe/);
    assert.throws(() => mergeArguments(root, { ...config, flash_files: { "0x0": "boot.bin" } }), /Incomplete/);
  } finally {
    rmSync(root, { recursive: true });
  }
});

test("firmware preparation invokes the installed esptool module", (t) => {
  const check = spawnSync("python", ["-m", "esptool", "version"], { encoding: "utf8" });
  if (check.error?.code === "ENOENT" || /No module named esptool/.test(check.stderr ?? "")) {
    t.skip("Python with esptool is not installed");
    return;
  }
  assert.ifError(check.error);
  assert.equal(check.status, 0, check.stderr);

  const root = mkdtempSync(join(tmpdir(), "janus-site-"));
  try {
    const files = { "0x0": "boot.bin", "0x8000": "partition.bin", "0x3a000": "ota.bin", "0x50000": "app.bin" };
    for (const [offset, name] of Object.entries(files)) writeFileSync(join(root, name), Buffer.from([Number(offset) >> 15 & 255]));
    writeFileSync(join(root, "flasher_args.json"), JSON.stringify({
      extra_esptool_args: { chip: "esp32s3" },
      flash_settings: { flash_size: "16MB", flash_mode: "dio", flash_freq: "80m" },
      flash_files: files,
    }));
    const result = spawnSync(process.execPath, [fileURLToPath(new URL("./prepare-firmware.js", import.meta.url)), root, "v-test"], { encoding: "utf8" });
    assert.ifError(result.error);
    assert.equal(result.status, 0, result.stderr);
    const merged = readFileSync(join(root, "merged-firmware.bin"));
    for (const offset of Object.keys(files)) assert.equal(merged[Number(offset)], Number(offset) >> 15 & 255);
    assert.deepEqual(JSON.parse(readFileSync(join(root, "manifest.json"), "utf8")), firmwareManifest("v-test"));
  } finally {
    rmSync(root, { recursive: true });
  }
});

test("manifest performs an initial erase without claiming Improv support", () => {
  const manifest = firmwareManifest("v0.0.1");
  assert.equal(manifest.new_install_prompt_erase, false);
  assert.equal(manifest.new_install_improv_wait_time, 0);
  assert.deepEqual(manifest.builds, [{ chipFamily: "ESP32-S3", parts: [{ path: "merged-firmware.bin", offset: 0 }] }]);
  assert.throws(() => firmwareManifest(""), /tag/);
});

test("both languages cover every visible translation", () => {
  assert.deepEqual(Object.keys(messages.es).sort(), Object.keys(messages.en).sort());
  const html = readFileSync(new URL("./index.html", import.meta.url), "utf8");
  for (const [, key] of html.matchAll(/data-i18n="([^"]+)"/g)) {
    assert.ok(messages.es[key], `Missing Spanish text: ${key}`);
    assert.ok(messages.en[key], `Missing English text: ${key}`);
  }
});

test("browser installer exposes serial output and clear control", () => {
  const html = readFileSync(new URL("./index.html", import.meta.url), "utf8");
  assert.match(html, /id="serial-output-panel"/);
  assert.match(html, /id="serial-output"/);
  assert.match(html, /id="serial-output-clear"/);
  const app = readFileSync(new URL("./app.js", import.meta.url), "utf8");
  assert.match(app, /state-changed/);
  assert.match(app, /ewt-install-dialog/);
  assert.match(app, /showLog\s*=|logConsole\s*=/);
  assert.match(app, /serialStatusKind/);
  assert.match(app, /serialWaiting|serialFinished|serialError/);
});

test("browser language selects Spanish only for Spanish locales", () => {
  for (const locale of ["es", "es-AR", "ES-es"]) assert.equal(languageForBrowser(locale), "es");
  for (const locale of ["en-US", "fr", "est", "", undefined]) assert.equal(languageForBrowser(locale), "en");
});
