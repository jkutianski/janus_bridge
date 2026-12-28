import { test } from "node:test";
import assert from "node:assert/strict";
import { mkdtempSync, writeFileSync, readFileSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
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

test("browser language selects Spanish only for Spanish locales", () => {
  for (const locale of ["es", "es-AR", "ES-es"]) assert.equal(languageForBrowser(locale), "es");
  for (const locale of ["en-US", "fr", "est", "", undefined]) assert.equal(languageForBrowser(locale), "en");
});
