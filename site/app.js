import { languageForBrowser, messages } from "./messages.js";

let language = languageForBrowser(navigator.language);
let manifest;
let firmwareError = false;
let toolError = false;
const consent = document.querySelector("#erase-consent");
const control = document.querySelector("#install-control");
const supported = window.isSecureContext && "serial" in navigator;

function render() {
  const text = messages[language];
  document.documentElement.lang = language;
  document.querySelectorAll("[data-i18n]").forEach((element) => {
    const value = text[element.dataset.i18n];
    if (element.dataset.i18n === "heroTitle") {
      element.replaceChildren(...value.split("\n").flatMap((line, index) =>
        index ? [document.createElement("br"), document.createTextNode(line)] : [document.createTextNode(line)]));
    } else {
      element.textContent = value;
    }
  });
  const switcher = document.querySelector("#language");
  switcher.textContent = language === "es" ? "EN" : "ES";
  switcher.setAttribute("aria-label", language === "es" ? "Switch to English" : "Cambiar a español");
  document.querySelector("#release-title").textContent = manifest
    ? `${text.releaseTitle}: ${manifest.version}` : text.releaseTitle;
  const releaseStatus = document.querySelector("#release-status");
  releaseStatus.hidden = Boolean(manifest);
  releaseStatus.textContent = manifest ? "" : firmwareError ? text.firmwareError : text.loading;
  document.querySelector("#browser-status").textContent = supported ? "" : text.unsupported;
  document.querySelector("#tool-status").textContent = toolError ? text.toolError : "";
  const button = control.querySelector("button");
  if (button) button.textContent = text.installAction;
}

function updateInstallControl() {
  control.replaceChildren();
  if (!manifest || !supported || !consent.checked) return;
  const installer = document.createElement("esp-web-install-button");
  installer.setAttribute("manifest", "firmware/manifest.json");
  const button = document.createElement("button");
  button.type = "button";
  button.slot = "activate";
  button.className = "button primary";
  button.textContent = messages[language].installAction;
  button.disabled = !customElements.get("esp-web-install-button");
  installer.append(button);
  control.append(installer);
}

document.querySelector("#language").addEventListener("click", () => {
  language = language === "es" ? "en" : "es";
  render();
});
consent.addEventListener("change", updateInstallControl);
render();

try {
  const response = await fetch("firmware/manifest.json", { cache: "no-cache" });
  if (!response.ok) throw new Error(`Firmware manifest: HTTP ${response.status}`);
  manifest = await response.json();
  if (manifest.name !== "Janus Bridge" || typeof manifest.version !== "string"
      || !manifest.builds?.some((build) => build.chipFamily === "ESP32-S3" && build.parts?.length)) {
    throw new Error("Invalid Janus Bridge firmware manifest");
  }
  document.querySelector("#release-link").href =
    `https://github.com/jkutianski/janus_bridge/releases/tag/${encodeURIComponent(manifest.version)}`;
  consent.disabled = !supported;
  if (supported) {
    const script = document.createElement("script");
    script.type = "module";
    script.src = "https://unpkg.com/esp-web-tools@10.5.2/dist/web/install-button.js?module";
    script.addEventListener("error", () => { toolError = true; render(); });
    document.head.append(script);
    customElements.whenDefined("esp-web-install-button").then(updateInstallControl);
  }
} catch (error) {
  console.error("Cannot load installation firmware", error);
  manifest = undefined;
  firmwareError = true;
}
render();
