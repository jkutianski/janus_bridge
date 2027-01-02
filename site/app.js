import { languageForBrowser, messages } from "./messages.js";

let language = languageForBrowser(navigator.language);
let manifest;
let firmwareError = false;
let toolError = false;
const consent = document.querySelector("#erase-consent");
const control = document.querySelector("#install-control");
const supported = window.isSecureContext && "serial" in navigator;
const serialPanel = document.querySelector("#serial-output-panel");
const serialOutput = document.querySelector("#serial-output");
const serialClear = document.querySelector("#serial-output-clear");
const serialStatus = document.querySelector("#serial-output-status");
const serialSeen = new Set();
let serialStatusKind = "waiting";

function renderSerialStatus() {
  if (!serialStatus) return;
  const text = messages[language];
  serialStatus.textContent = {
    waiting: text.serialWaiting,
    selected: text.serialSelected,
    progress: text.serialProgress,
    finished: text.serialFinished,
    error: text.serialError,
  }[serialStatusKind] || text.serialWaiting;
}

function appendSerialOutput(line) {
  const text = String(line || "").replace(/\r/g, "").trim();
  if (!text || text.length > 500 || serialSeen.has(text)) return;
  serialSeen.add(text);
  if (serialSeen.size > 300) {
    const oldest = serialSeen.values().next().value;
    serialSeen.delete(oldest);
  }
  serialOutput.textContent += `${serialOutput.textContent ? "\n" : ""}${text}`;
  serialOutput.scrollTop = serialOutput.scrollHeight;
}

function collectShadowText(root) {
  if (!root) return "";
  let text = root.textContent || "";
  root.querySelectorAll("*").forEach(element => {
    if (element.shadowRoot) text += `\n${collectShadowText(element.shadowRoot)}`;
  });
  return text;
}

function observeInstallerOutput() {
  if (!serialPanel || !serialOutput) return;
  serialPanel.hidden = false;
  serialStatusKind = "waiting";
  renderSerialStatus();
  const observed = new WeakSet();

  const observeRoot = root => {
    if (!root || observed.has(root)) return;
    observed.add(root);
    const update = () => {
      const text = collectShadowText(root);
      text.split(/\n+/).forEach(line => {
        const normalized = line.trim();
        if (/^(Initializing|Preparing|Erasing|Writing|Installation|Terminal|Connected|Chip|Connecting|Reset|Wrap ping|All done|Finished|Error|Failed|Device erased)/i.test(normalized) ||
            /(?:%|baud|bytes|erase|flash|serial)/i.test(normalized)) {
          appendSerialOutput(normalized);
        }
      });
    };
    new MutationObserver(update).observe(root, {
      childList: true,
      characterData: true,
      subtree: true
    });
    update();
  };

  const dialogObserver = new MutationObserver(() => {
    document.querySelectorAll("ewt-install-dialog").forEach(dialog => {
      serialStatusKind = "selected";
      renderSerialStatus();
      observeRoot(dialog.shadowRoot);
    });
  });
  dialogObserver.observe(document.body, { childList: true, subtree: true });
  document.querySelectorAll("ewt-install-dialog").forEach(dialog => {
    observeRoot(dialog.shadowRoot);
  });
}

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
  renderSerialStatus();
  const button = control.querySelector("button");
  if (button) button.textContent = text.installAction;
}

function updateInstallControl() {
  control.replaceChildren();
  if (!manifest || !supported || !consent.checked) return;
  const installer = document.createElement("esp-web-install-button");
  installer.setAttribute("manifest", "firmware/manifest.json");
  installer.hideProgress = false;
  installer.showLog = true;
  installer.logConsole = true;
  installer.addEventListener("state-changed", event => {
    const state = event.detail;
    if (state?.state === "erasing" || state?.state === "preparing" ||
        state?.state === "initializing" || state?.state === "writing") {
      serialStatusKind = "progress";
      renderSerialStatus();
    } else if (state?.state === "finished") {
      serialStatusKind = "finished";
      renderSerialStatus();
    } else if (state?.state === "error") {
      serialStatusKind = "error";
      renderSerialStatus();
    }
  });
  const button = document.createElement("button");
  button.type = "button";
  button.slot = "activate";
  button.className = "button primary";
  button.textContent = messages[language].installAction;
  button.disabled = !customElements.get("esp-web-install-button");
  installer.append(button);
  control.append(installer);
  observeInstallerOutput();
}

serialClear?.addEventListener("click", () => {
  serialSeen.clear();
  serialOutput.textContent = "";
  serialStatusKind = "waiting";
  renderSerialStatus();
});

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
