import { readFileSync, existsSync, writeFileSync } from "node:fs";
import { resolve, relative, isAbsolute } from "node:path";
import { spawnSync } from "node:child_process";
import { pathToFileURL } from "node:url";

export function mergeArguments(root, config) {
  const settings = config.flash_settings;
  if (config.extra_esptool_args?.chip !== "esp32s3" || settings?.flash_size !== "16MB") {
    throw new Error("Release must target ESP32-S3 with 16 MB flash");
  }
  if (!["dio", "qio", "dout", "qout"].includes(settings.flash_mode)
      || !["40m", "80m", "120m"].includes(settings.flash_freq)) {
    throw new Error("Unsupported release flash settings");
  }
  const files = Object.entries(config.flash_files ?? {}).map(([offset, name]) => {
    if (!/^0x[0-9a-f]+$/i.test(offset) || typeof name !== "string") throw new Error("Invalid flash file");
    const path = resolve(root, name);
    const local = relative(root, path);
    if (isAbsolute(local) || local === ".." || local.startsWith("..\\") || local.startsWith("../")
        || !existsSync(path)) throw new Error(`Missing or unsafe flash file: ${name}`);
    return [Number(offset), path];
  }).sort((a, b) => a[0] - b[0]);
  if (files.length !== 4 || new Set(files.map(([offset]) => offset)).size !== 4 || files[0]?.[0] !== 0
      || !files.some(([offset]) => offset === 0x8000)) throw new Error("Incomplete initial-install firmware");
  return [
    "--chip", "esp32s3", "merge_bin", "--output", resolve(root, "merged-firmware.bin"),
    "--flash_mode", ["qio", "qout"].includes(settings.flash_mode) ? "dio" : settings.flash_mode,
    "--flash_freq", settings.flash_freq, "--flash_size", settings.flash_size,
    ...files.flatMap(([offset, path]) => [String(offset), path]),
  ];
}

export function firmwareManifest(version) {
  if (typeof version !== "string" || !version.trim()) throw new Error("Release tag is required");
  return {
    name: "Janus Bridge", version,
    new_install_prompt_erase: false,
    new_install_improv_wait_time: 0,
    builds: [{ chipFamily: "ESP32-S3", parts: [{ path: "merged-firmware.bin", offset: 0 }] }],
  };
}

if (process.argv[1] && import.meta.url === pathToFileURL(resolve(process.argv[1])).href) {
  const [, , rootArgument, version] = process.argv;
  if (!rootArgument) throw new Error("Usage: node site/prepare-firmware.js <extracted-flash-directory> <release-tag>");
  const root = resolve(rootArgument);
  const manifest = firmwareManifest(version);
  const config = JSON.parse(readFileSync(resolve(root, "flasher_args.json"), "utf8"));
  const result = spawnSync("python", ["-m", "esptool", ...mergeArguments(root, config)], { stdio: "inherit" });
  if (result.error) throw result.error;
  if (result.status !== 0) throw new Error(`esptool merge failed: ${result.status}`);
  if (!existsSync(resolve(root, "merged-firmware.bin"))) throw new Error("Merged firmware was not generated");
  writeFileSync(resolve(root, "manifest.json"), `${JSON.stringify(manifest, null, 2)}\n`);
}
