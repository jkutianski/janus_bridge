const typeNames = {
  onoff: "Light",
  outlet: "Outlet",
  dimmable: "Dimmable light",
  rgb: "RGB light",
  cover: "Cover",
  sensor: "Contat sensor"
};

const typeIcons = {
  onoff: "lightbulb",
  outlet: "outlet",
  dimmable: "brightness_6",
  rgb: "palette",
  cover: "roller_shades",
  sensor: "window_sensor"
};

function deviceTypeIcon(type) {
  const icon = typeIcons[type] || "devices_other";
  if (["onoff", "outlet", "dimmable", "rgb", "cover", "sensor"].includes(type)) {
    return `<span class="material-symbols-outlined" aria-hidden="true">${icon}</span>`;
  }
  return icon;
}

let devices = [];
let systemStatus = null;
let liveLogTimer = null;
let liveLogsEnabled = true;
let liveLogsGeneration = 0;
let liveLogFilter = "hide-peer-alerts";
let cachedLiveLogs = null;
let logDownloadPending = false;
let debugSettings = null;
let debugRequestPending = false;
let debugRefreshPending = false;
let debugSettingsGeneration = 0;
let reconnectMode = null;
let reconnectChangePending = false;
let reconnectRefreshPending = false;
let reconnectGeneration = 0;
let runtimeStatusTimer = null;
let summaryTimer = null;
let importSession = null;
let exportPending = false;
let commissioningChangePending = false;
let matterRequestId = 0;
let matterAppliedRequestId = 0;
let displayedMatterQr;
let maintenanceActive = false;
let bridgeActionPending = false;
let otaMaxBytes = 0;
let deviceLoadGeneration = 0;
let latestDeviceLoad = null;
const pendingDeviceSettings = new Map();

async function apiFetch(url, options = {}) {
  const response = await fetch(url, {
    ...options,
    headers: { ...options.headers, "X-Bridge-Request": "1" }
  });
  if (response.status === 401 && window.location && !maintenanceActive) window.location.assign("/auth");
  return response;
}

let presenceId = null;
let presenceSequence = 0;
let presenceTimer = null;

async function updatePagePresence(open, keepalive = false) {
  if (!presenceId) return;
  try {
    const response = await apiFetch("/api/auth/presence", {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ id: presenceId, open, sequence: ++presenceSequence }),
      keepalive
    });
    if (!response.ok) throw new Error(`Presence request failed (${response.status})`);
  } catch (error) {
    console.warn("Unable to update web page presence", error);
  }
}

function startPagePresence() {
  if (!presenceId) presenceId = window.crypto.randomUUID().replaceAll("-", "");
  if (presenceTimer !== null) window.clearInterval(presenceTimer);
  updatePagePresence(true);
  presenceTimer = window.setInterval(() => updatePagePresence(true), 20000);
}

window.addEventListener("pageshow", startPagePresence);
window.addEventListener("pagehide", () => {
  if (presenceTimer !== null) window.clearInterval(presenceTimer);
  presenceTimer = null;
  updatePagePresence(false, true);
});

function updateSystemStatus(status) {
  systemStatus = status;
  const version = status?.firmwareVersion;
  document.getElementById("firmware-version").textContent =
    typeof version === "string" && version ? ` v${version}` : "";
}

function invalidateDeviceLoads() {
  deviceLoadGeneration++;
  latestDeviceLoad = null;
}

function loadRealData({ skipStatus = false } = {}) {
  const generation = ++deviceLoadGeneration;
  const load = (async () => {
    try {
      const [devicesResponse, statusResponse] = await Promise.all([
        apiFetch("/api/devices", { cache: "no-store" }),
        skipStatus ? null : apiFetch("/api/status", { cache: "no-store" })
      ]);
      const status = statusResponse?.ok ? await statusResponse.json() : null;
      if (generation !== deviceLoadGeneration) return latestDeviceLoad ?? false;
      if (status) updateSystemStatus(status);
      if (!devicesResponse.ok) throw new Error("Unable to retrieve device status");
      const data = await devicesResponse.json();
      if (!Array.isArray(data.devices)) throw new Error("Invalid device list");
      if (generation !== deviceLoadGeneration) return latestDeviceLoad ?? false;
      devices = data.devices;
      return true;
    } catch (error) {
      if (generation !== deviceLoadGeneration) return latestDeviceLoad ?? false;
      console.warn("Unable to update bridge status", error);
      devices = devices.map(device => ({
        ...device, powerState: null,
        ...(device.relayStatus ? { relayStatus: { ...device.relayStatus, value: null, command: false } } : {}),
        ...(device.lightMode ? { lightMode: { ...device.lightMode, value: null, command: false } } : {})
      }));
      return false;
    }
  })();
  latestDeviceLoad = load;
  return load;
}

let summaryRefreshPending = false;
async function refreshSummary() {
  if (maintenanceActive || document.hidden || summaryRefreshPending) return;
  summaryRefreshPending = true;
  try {
    await loadRealData({ skipStatus: diagnosticsActive() });
    const activeNav = document.querySelector(".nav-item.active");
    const page = activeNav ? activeNav.dataset.page : "dashboard";
    if (!(page === "devices" && document.activeElement?.closest?.(".device-setting"))) {
      pageRenderers[page]();
    }
  } finally {
    summaryRefreshPending = false;
  }
}

function diagnosticsActive() {
  return !document.hidden &&
    document.querySelector(".nav-item.active")?.dataset?.page === "diagnostics";
}

function endpointCount() {
  return devices.reduce((total, device) => total + (device.mappings
    ? device.mappings.filter(mapping => mapping.role === "onoff").length : (Number(device.dpCount) || 0)), 0);
}

function escapeHtml(value) {
  return String(value)
    .replaceAll("&", "&amp;")
    .replaceAll("<", "&lt;")
    .replaceAll(">", "&gt;")
    .replaceAll('"', "&quot;");
}

function validImportIp(value) {
  if (typeof value !== "string") return false;
  const parts = value.split(".");
  return parts.length === 4 &&
    parts.every(part => /^(0|[1-9]\d{0,2})$/.test(part) && Number(part) <= 255) &&
    value !== "0.0.0.0" && value !== "255.255.255.255";
}

function importVersion(value) {
  const version = value === undefined || value === null ? "" : String(value).trim();
  return ["3.3", "3.4", "3.5"].includes(version) ? version : "";
}

function truncateImportName(value) {
  const encoder = new TextEncoder();
  let result = "";
  for (const character of value) {
    if (encoder.encode(result + character).length > 31) break;
    result += character;
  }
  return result;
}

function suggestTinyTuyaDevice(entry) {
  const category = typeof entry.category === "string" ? entry.category.trim().toLowerCase() : "";
  let type = "";
  if (["cz", "pc"].includes(category)) type = "outlet";
  else if (["kg", "dj", "dsd", "xdd", "fwd", "fwl", "dc", "dd", "sxd"].includes(category)) type = "onoff";
  const unsupported = [
    "kt", "cwysj", "qn", "sd", "fs", "cl", "kj", "cs", "clkg", "jdcljqr",
    "wk", "dlq", "ckmkzq", "wsdcg", "mcs", "ywbj", "rqbj", "pir", "sj",
    "pm25", "hps", "sos", "ldcg", "ms", "sp", "sgbj", "zd", "co2bj", "cobj",
    "jqbj", "jwbj", "voc", "ylcg", "fsd", "gyd", "jsq", "tgkg", "tgq",
    "tyndj", "ykq", "bh", "kfj", "zndb"
  ].includes(category);

  const mapping = entry.mapping;
  const dpIds = mapping && typeof mapping === "object" && !Array.isArray(mapping)
    ? Object.entries(mapping)
      .filter(([id, dp]) => /^[1-9]\d*$/.test(id) && Number(id) <= 65535 &&
        dp && typeof dp === "object" && !Array.isArray(dp) &&
        typeof dp.code === "string" && /^switch(?:_led|_[1-9]\d*)?$/.test(dp.code) &&
        typeof dp.type === "string" && dp.type.toLowerCase() === "boolean")
      .map(([id]) => Number(id)).sort((a, b) => a - b)
    : [];
  return { type, category, unsupported, dpIds: dpIds.length <= 4 ? dpIds : [], tooManyDps: dpIds.length > 4 };
}

function compileMappingRules(data) {
  if (!data || data.schemaVersion !== 1 || !Array.isArray(data.rules) || !data.rules.length)
    throw new Error("Invalid mapping rules");
  const ids = new Set();
  return data.rules.map(rule => {
    const match = rule?.match;
    const requiredValues = {
      onoff: ["on", "off"], level: ["min", "max", "scale", "step"],
      relay_status: ["off", "on", "previous"],
      light_mode: ["follows_relay", "inverse_relay", "always_off"]
    };
    if (!rule || typeof rule.id !== "string" || !/^[a-z0-9_]{1,48}$/.test(rule.id) ||
        ids.has(rule.id) || !match || typeof match !== "object" || Array.isArray(match) ||
        Object.keys(match).some(key => !["category", "product_id", "codePattern", "type"].includes(key)) ||
        Object.values(match).some(value => typeof value !== "string" || !value || value.length > 128) ||
        !["onoff", "level", "relay_status", "light_mode"].includes(rule.role) ||
        rule.target !== (["onoff", "level"].includes(rule.role) ? "matter" : "web") ||
        !rule.values || typeof rule.values !== "object" || Array.isArray(rule.values) ||
        !requiredValues[rule.role] ||
        Object.keys(rule.values).length !== requiredValues[rule.role].length ||
        requiredValues[rule.role].some(key => !Object.prototype.hasOwnProperty.call(rule.values, key)) ||
        (rule.role === "level"
          ? Object.keys(rule.values).some(key => !["min", "max", "scale", "step"].includes(key)) ||
            !["min", "max", "scale", "step"].every(key => Number.isSafeInteger(rule.values[key])) ||
            rule.values.min < -1000000 || rule.values.max > 1000000 ||
            rule.values.min >= rule.values.max || rule.values.step <= 0 ||
            rule.values.step > rule.values.max - rule.values.min ||
            rule.values.scale < -6 || rule.values.scale > 6
          : Object.values(rule.values).some(value => rule.role === "onoff"
              ? typeof value !== "boolean" : typeof value !== "string" || !value ||
                new TextEncoder().encode(value).length > 15 || value.includes("\0")) ||
            new Set(Object.values(rule.values)).size !== Object.values(rule.values).length))
      throw new Error("Invalid mapping rule");
    ids.add(rule.id);
    let pattern = null;
    if (Object.prototype.hasOwnProperty.call(match, "codePattern")) pattern = new RegExp(match.codePattern);
    return { ...rule, pattern };
  });
}

function previewMappingRules(entries, rules) {
  if (!Array.isArray(entries) || entries.length > 1000) throw new Error("Invalid device list");
  return entries.map((entry, index) => {
    const name = typeof entry?.name === "string" && entry.name.trim()
      ? Array.from(entry.name.trim()).slice(0, 100).join("") : `Entry ${index + 1}`;
    if (!entry || typeof entry !== "object" || Array.isArray(entry) ||
        !entry.mapping || typeof entry.mapping !== "object" || Array.isArray(entry.mapping))
      return { name, error: "No valid TinyTuya mapping", mappings: [] };
    if (entry.sub === true || Object.prototype.hasOwnProperty.call(entry, "parent"))
      return { name, error: "Subdevices are not supported", mappings: [] };
    const items = Object.entries(entry.mapping);
    if (items.length > 256) return { name, error: "Too many DPs to preview", mappings: [] };
    const mappings = items.map(([dp, info]) => {
      if (!/^[1-9]\d*$/.test(dp) || Number(dp) > 65535 ||
          !info || typeof info !== "object" || Array.isArray(info) ||
          typeof info.code !== "string" || !info.code || info.code.length > 128 ||
          typeof info.type !== "string" || !info.type || info.type.length > 128)
        return { dp: Array.from(dp).slice(0, 20).join(""), error: "Invalid DP metadata" };
      const candidates = rules.filter(rule => {
        const match = rule.match;
        return (!Object.prototype.hasOwnProperty.call(match, "category") || entry.category === match.category) &&
          (!Object.prototype.hasOwnProperty.call(match, "product_id") || entry.product_id === match.product_id) &&
          (!rule.pattern || rule.pattern.test(info.code)) &&
          (!Object.prototype.hasOwnProperty.call(match, "type") || match.type.toLowerCase() === info.type.toLowerCase());
      });
      if (!candidates.length) return { dp, code: info.code, error: "No matching rule" };
      const score = rule => ["product_id", "category", "codePattern", "type"]
        .reduce((total, key) => total * 2 + Number(Object.prototype.hasOwnProperty.call(rule.match, key)), 0);
      const best = Math.max(...candidates.map(score));
      const winners = candidates.filter(rule => score(rule) === best);
      const matches = candidates.map(rule => {
        const range = info.values?.range;
        const mismatch = info.type.toLowerCase() === "enum" && Array.isArray(range) &&
          Object.values(rule.values).some(value => !range.includes(value));
        let rangeWarning = "";
        if (info.type.toLowerCase() === "enum" &&
            (!Array.isArray(range) || range.some(value => typeof value !== "string"))) {
          rangeWarning = "Enum range metadata is unavailable; verify locally.";
        }
        if (rule.role === "level") {
          const values = info.values;
          const fields = ["min", "max", "scale", "step"];
          if (!values || typeof values !== "object" || Array.isArray(values) ||
              fields.some(field => !Number.isSafeInteger(values[field]))) {
            rangeWarning = "Brightness range metadata is incomplete; verify locally.";
          } else if (fields.some(field => values[field] !== rule.values[field])) {
            rangeWarning = "Brightness range differs from the rule; verify locally.";
          }
        }
        const priority = score(rule) !== best ? "Alternative" :
          winners.length === 1 ? "Preferred" : "Ambiguous";
        return { rule, mismatch, rangeWarning, priority };
      });
      if (winners.length !== 1)
        return { dp, code: info.code, error: "Ambiguous rules; review required", matches };
      return { dp, code: info.code, ...matches.find(match => match.rule === winners[0]), matches };
    });
    const matterCount = mappings.filter(item => item.rule?.role === "onoff").length;
    const levelCount = mappings.filter(item => item.rule?.role === "level").length;
    return { name, mappings, matterCount, levelCount };
  });
}

function renderMappingResults(preview) {
  if (preview.error) return `<p>${escapeHtml(preview.error)}</p>`;
  if (!preview.mappings.length) return "<p>No DPs in the TinyTuya mapping.</p>";
  return renderMappingTable(preview, []);
}

function mappingValuesText(values) {
  return Object.entries(values || {}).map(([name, value]) =>
    `${escapeHtml(name)}: ${escapeHtml(typeof value === "string" ? value : String(value))}`).join(", ");
}

function renderMappingTable(preview, resolvedMappings) {
  if (preview.error) return `<p>${escapeHtml(preview.error)}</p>`;
  if (!preview.mappings.length) return "<p>No DPs in the TinyTuya mapping.</p>";
  const warnings = [
    preview.matterCount > 4 ? "More than four Matter channels; review required." : "",
    preview.levelCount && (preview.matterCount !== 1 || preview.levelCount !== 1)
      ? "Brightness needs an unambiguous switch association; review required." : ""
  ].filter(Boolean);
  const rows = preview.mappings.map(item => {
    const resolvedIndex = resolvedMappings.findIndex(mapping =>
      String(mapping.dp) === String(item.dp));
    const enabled = resolvedIndex >= 0;
    const preferred = item.rule && !item.error;
    let target = "none";
    let values = "";
    if (preferred) {
      target = `${item.rule.target} (${item.rule.id})`;
      values = mappingValuesText(item.rule.values);
    } else if (item.error && item.error !== "No matching rule") {
      if (item.matches?.length) {
        values = item.matches.map(match =>
          `${escapeHtml(match.priority)}: ${escapeHtml(match.rule.role)} -> ` +
          `${escapeHtml(match.rule.target)} (${escapeHtml(match.rule.id)}); ` +
          mappingValuesText(match.rule.values)).join(" | ");
      }
    }
    if (item.mismatch) values += `${values ? " " : ""}${escapeHtml("Range differs; verify locally.")}`;
    if (item.rangeWarning) values += `${values ? " " : ""}${escapeHtml(item.rangeWarning)}`;
    return `
      <tr>
        <td><input type="checkbox" data-import-mapping="${resolvedIndex}"${enabled ? " checked" : " disabled"}></td>
        <td>${escapeHtml(item.dp)}</td>
        <td>${escapeHtml(item.code || "")}</td>
        <td>${escapeHtml(target)}</td>
        <td>${values}</td>
      </tr>`;
  }).join("");
  return `
    ${warnings.map(warning => `<p>${escapeHtml(warning)}</p>`).join("")}
    <div class="import-mapping-table-wrap">
      <table class="import-mapping-table">
        <thead><tr><th>Enable</th><th>DP</th><th>Device Code</th><th>Target</th><th>Values</th></tr></thead>
        <tbody>${rows}</tbody>
      </table>
    </div>`;
}

function renderDeviceMappingEditor(device) {
  const editor = document.getElementById("device-mapping-editor");
  if (!editor) return;
  if (!device?.mappings?.length) {
    editor.hidden = true;
    editor.replaceChildren();
    return;
  }
  editor.hidden = false;
  const roleOptions = [
    ["onoff", "onoff"],
    ["level", "level"],
    ["relay_status", "relay_status"],
    ["light_mode", "light_mode"]
  ];
  editor.innerHTML = `
    <strong>DP mappings</strong>
    <div class="import-mapping-table-wrap">
      <table class="import-mapping-table device-mapping-table">
        <thead><tr><th>Enable</th><th>DP</th><th>Device Code</th><th>Target</th><th>Values</th></tr></thead>
        <tbody>${device.mappings.map((mapping, index) => {
          const target = ["onoff", "level"].includes(mapping.role) ? "matter" : "web";
          const values = mapping.role === "onoff"
            ? {
                on: mapping.values?.on ?? (typeof mapping.invert === "boolean" ? !mapping.invert : true),
                off: mapping.values?.off ?? (typeof mapping.invert === "boolean" ? mapping.invert : false)
              }
            : mapping.role === "level"
              ? { min: mapping.min, max: mapping.max, scale: mapping.scale, step: mapping.step }
              : mapping.role === "relay_status"
                ? {
                    off: mapping.values?.off ?? mapping.values?.[0] ?? "",
                    on: mapping.values?.on ?? mapping.values?.[1] ?? "",
                    previous: mapping.values?.previous ?? mapping.values?.[2] ?? ""
                  }
                : {
                    follows_relay: mapping.values?.follows_relay ?? mapping.values?.[0] ?? "",
                    inverse_relay: mapping.values?.inverse_relay ?? mapping.values?.[1] ?? "",
                    always_off: mapping.values?.always_off ?? mapping.values?.[2] ?? ""
                  };
          const code = target === "matter" ? mapping.role : mapping.role;
          return `<tr data-edit-mapping="${index}">
            <td><input type="checkbox" data-edit-mapping-enabled checked></td>
            <td><input type="number" min="1" max="65535" data-edit-mapping-dp value="${mapping.dp}"></td>
            <td>${escapeHtml(code)}</td>
            <td>
              <select data-edit-mapping-role>
                ${roleOptions.map(([value, label]) =>
                  `<option value="${value}"${mapping.role === value ? " selected" : ""}>${label}</option>`).join("")}
              </select>
              <small data-edit-mapping-target>${target}</small>
            </td>
            <td><input type="text" data-edit-mapping-values value="${escapeHtml(JSON.stringify(values))}"></td>
          </tr>`;
        }).join("")}</tbody>
      </table>
    </div>
    <small>Changing mappings may change Matter endpoints. Confirm all values before saving.</small>`;

  editor.querySelectorAll("[data-edit-mapping-role]").forEach(select => {
    select.addEventListener("change", () => {
      const row = select.closest("[data-edit-mapping]");
      const target = ["onoff", "level"].includes(select.value) ? "matter" : "web";
      row.querySelector("[data-edit-mapping-target]").textContent = target;
      const values = row.querySelector("[data-edit-mapping-values]");
      if (select.value === "onoff") values.value = '{"on":true,"off":false}';
      else if (select.value === "level") values.value = '{"min":0,"max":254,"scale":0,"step":1}';
      else if (select.value === "relay_status") values.value = '{"off":"off","on":"on","previous":"memory"}';
      else values.value = '{"follows_relay":"relay","inverse_relay":"pos","always_off":"none"}';
    });
  });
}

function selectedRuleMappings(preview) {
  if (!preview || preview.error) return [];
  const matches = preview.mappings.filter(item => item.rule && !item.error);
  const switches = matches.filter(item => item.rule.role === "onoff");
  const levels = matches.filter(item => item.rule.role === "level");
  const roles = new Set();
  return matches.filter(item => {
    const role = item.rule.role;
    if (role === "level" && (switches.length !== 1 || levels.length !== 1)) return false;
    if (role !== "onoff") {
      if (roles.has(role)) return false;
      roles.add(role);
    }
    return true;
  }).slice(0, 4).map(item => ({ dp: Number(item.dp), role: item.rule.role, values: item.rule.values }));
}

function validSavedMappings(mappings, dpIds, type) {
  if (!Array.isArray(mappings) || mappings.length !== dpIds.length || !mappings.length || mappings.length > 4)
    return false;
  try {
    compileMappingRules({ schemaVersion: 1, rules: mappings.map((mapping, index) => ({
      id: `saved_${index}`, match: {}, role: mapping.role,
      target: ["onoff", "level"].includes(mapping.role) ? "matter" : "web",
      values: mapping.values
    })) });
  } catch {
    return false;
  }
  if (mappings.some((mapping, index) => mapping.dp !== dpIds[index])) return false;
  const switches = mappings.filter(mapping => mapping.role === "onoff").length;
  const levels = mappings.filter(mapping => mapping.role === "level").length;
  if (!switches || levels > 1 || (levels && switches !== 1)) return false;
  if (["relay_status", "light_mode"].some(role => mappings.filter(mapping => mapping.role === role).length > 1))
    return false;
  return levels ? type === "dimmable" : ["onoff", "outlet"].includes(type);
}

async function loadMappingRules() {
  const response = await apiFetch("/api/mapping-rules", { cache: "no-store" });
  if (!response.ok) throw new Error("Unable to retrieve mapping rules.");
  return compileMappingRules(await response.json());
}

function collectTinyTuyaDevices(entries, existing, mappingRules = null) {
  if (!Array.isArray(entries)) throw new Error("The file must contain a device list");
  const encoder = new TextEncoder();
  const seen = new Set(existing.map(device => device.id));
  const candidates = new Map();
  const items = [];
  const messages = [];
  let skipped = 0;
  entries.forEach((entry, index) => {
    const displayName = entry && typeof entry.name === "string" && entry.name.trim()
      ? entry.name.trim()
      : entry && typeof entry.id === "string" && entry.id.trim()
        ? entry.id.trim() : `Entry ${index + 1}`;
    const label = Array.from(displayName).slice(0, 100).join("");
    const skip = reason => { messages.push(`${label}: ${reason}`); skipped++; };
    if (!entry || typeof entry !== "object" || Array.isArray(entry)) {
      skip("invalid entry");
      return;
    }
    if (entry.sub === true || Object.prototype.hasOwnProperty.call(entry, "parent")) {
      skip("subdevices are not supported");
      return;
    }
    const id = typeof entry.id === "string" ? entry.id.trim() : "";
    if (!id || id.includes("\0") || encoder.encode(id).length > 31) {
      skip("missing or oversized ID");
      return;
    }
    if (seen.has(id) && !candidates.has(id)) {
      skip("duplicate ID");
      return;
    }
    const suggestion = suggestTinyTuyaDevice(entry);
    if (typeof entry.key !== "string" || entry.key.includes("\0") ||
        encoder.encode(entry.key).length !== 16) {
      skip("the local key must be 16 bytes");
      return;
    }
    let saved = null;
    if (Object.prototype.hasOwnProperty.call(entry, "janus")) {
      const metadata = entry.janus;
      if (!metadata || typeof metadata !== "object" || Array.isArray(metadata) ||
          metadata.schemaVersion !== 1 ||
          !Object.prototype.hasOwnProperty.call(typeNames, metadata.type) ||
          !Array.isArray(metadata.dpIds) || metadata.dpIds.length < 1 || metadata.dpIds.length > 4 ||
          metadata.dpIds.some(dp => !Number.isInteger(dp) || dp < 1 || dp > 65535) ||
          new Set(metadata.dpIds).size !== metadata.dpIds.length ||
          typeof entry.name !== "string" || !entry.name || entry.name.includes("\0") ||
          encoder.encode(entry.name).length > 31) {
        skip("invalid Janus device configuration");
        return;
      }
      if (metadata.profile) {
        skip("saved DP profiles are no longer supported");
        return;
      }
      if (metadata.mappings !== undefined &&
          !validSavedMappings(metadata.mappings, metadata.dpIds, metadata.type)) {
        skip("invalid saved DP mappings");
        return;
      }
      saved = metadata;
    }
    const suppliedVersion = entry.version === undefined || entry.version === null
      ? "" : String(entry.version).trim();
    const version = importVersion(entry.version);
    if (suppliedVersion && !version) {
      skip("unsupported Tuya version");
      return;
    }
    const ip = typeof entry.ip === "string" && validImportIp(entry.ip.trim()) ? entry.ip.trim() : "";
    const candidate = candidates.get(id);
    if (candidate) {
      if (candidate.key === entry.key) {
        if (!candidate.ip) candidate.ip = ip;
        if (!candidate.version) candidate.version = version;
      }
      skip("duplicate ID");
      return;
    }
    const name = saved ? entry.name : truncateImportName(label);
    seen.add(id);
    const rulePreview = mappingRules ? previewMappingRules([entry], mappingRules)[0] : null;
    const resolvedMappings = saved?.mappings || selectedRuleMappings(rulePreview);
    if (!saved && !resolvedMappings.some(mapping => mapping.role === "onoff")) {
      skip("no supported on/off mapping");
      return;
    }
    const item = {
      id, key: entry.key, name, shortened: saved ? false : name !== label,
      ip, version, ...suggestion, rulePreview, resolvedMappings,
      ...(saved ? { type: saved.type, dpIds: saved.dpIds.slice(), restored: true }
        : { type: resolvedMappings.some(mapping => mapping.role === "level") ? "dimmable"
          : suggestion.type === "outlet" ? "outlet" : "onoff",
          dpIds: resolvedMappings.map(mapping => mapping.dp) })
    };
    candidates.set(id, item);
    items.push(item);
  });
  return { items, messages, skipped };
}

function parseImportDps(value) {
  const parts = value.split(",").map(part => part.trim());
  if (parts.length < 1 || parts.length > 4 ||
      parts.some(part => !/^[1-9]\d*$/.test(part) || Number(part) > 65535)) return null;
  const ids = parts.map(Number);
  return new Set(ids).size === ids.length ? ids : null;
}

async function deviceChangeError(response) {
  if (response.status === 409 || response.status === 500) {
    try {
      const data = await response.json();
      if (["duplicate_device", "capacity", "device_change_restored",
        "device_change_uncertain", "device_restart_required"].includes(data.error)) {
        return data.error;
      }
    } catch (_) {
      return "server";
    }
  }
  return "server";
}

function deviceChangeRecoveryMessage(error) {
  if (error === "device_change_restored") {
    return "The change failed and the previous configuration was restored. Restart the bridge, then check the device.";
  }
  if (error === "device_change_uncertain") {
    return "The saved configuration is uncertain because storage failed. Restart the bridge and check the device before making changes.";
  }
  if (error === "device_restart_required") {
    return "This device requires a bridge restart. After restarting, check its configuration before making changes.";
  }
  return "";
}

async function postDevice(device) {
  let response;
  try {
    response = await apiFetch("/api/devices", {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify(device)
    });
  } finally {
    invalidateDeviceLoads();
  }
  if (response.ok) {
    const data = await response.json();
    if (data.ok !== true || typeof data.connected !== "boolean") {
      throw new Error("Invalid save response");
    }
    return { ok: true, connected: data.connected };
  }
  return { ok: false, error: await deviceChangeError(response) };
}

function showToast(message) {
  const toast = document.getElementById("toast");
  toast.textContent = message;
  toast.classList.add("show");
  window.setTimeout(() => toast.classList.remove("show"), 2400);
}

function statCard(title, value, detail, icon) {
  return `
    <article class="card stat-card">
      <div class="stat-card-header">
        <span>${title}</span><span class="stat-icon material-symbols-outlined" aria-hidden="true">${icon}</span>
      </div>
      <div class="stat-value">${value}</div>
      ${detail ? `<div class="stat-detail">${detail}</div>` : ""}
    </article>`;
}

function flashFreeText(bytes) {
  return Number.isFinite(bytes) && bytes >= 0
    ? `${(bytes / 1048576).toFixed(1)} MB`
    : "Unavailable";
}

function renderDashboard() {
  const connected = devices.filter(device => device.connected).length;
  const status = systemStatus || {};
  const flash = status.flash || {};
  const nvs = status.nvs || {};
  const validNvs = [nvs.usedEntries, nvs.availableEntries, nvs.totalEntries]
    .every(value => Number.isSafeInteger(value) && value >= 0);
  const freePsramMb = ((status.freePsram || 0) / 1048576).toFixed(1);
  const endpoints = endpointCount();
  const ip = status.ip || "No IP";
  const commissioned = (status.fabricCount || 0) > 0;
  document.getElementById("dashboard-page").innerHTML = `
    <div class="stats-grid">
      ${statCard("Tuya devices", devices.length, "", "home_iot_device")}
      ${statCard("Connected", connected, `${devices.length - connected} disconnected`, "wifi_tethering")}
      ${statCard("Matter endpoints", endpoints, "", "matter")}
      ${statCard("Free PSRAM", `${freePsramMb} MB`, "External memory", "memory_alt")}
      ${statCard("Free firmware flash", flashFreeText(flash.appFreeBytes), escapeHtml(flash.appError || "Running app partition"), "storage")}
      ${statCard("Available NVS", validNvs ? nvs.availableEntries : "Unavailable", validNvs ? `${nvs.usedEntries} used of ${nvs.totalEntries} entries` : escapeHtml(nvs.error || "NVS statistics unavailable"), "database")}
    </div>
    <div class="dashboard-grid">
      <article class="card">
        <div class="card-header">
          <h2>Recent devices</h2>
          <button class="secondary-button" data-go="devices">View all</button>
        </div>
        <div class="card-body">
          <div class="device-list">${devices.slice(0, 5).map(deviceRow).join("")}</div>
        </div>
      </article>
      <article class="card">
        <div class="card-header"><h2>System status</h2></div>
        <div class="card-body">
          <div class="info-list">
            ${infoRow("Mode", "Bridge")}
            ${infoRow("Manufacturer", "BaldPower")}
            ${infoRow("Product", "Janus Bridge")}
            ${infoRow("Wi-Fi", status.ssid || "Not connected")}
            ${infoRow("Local IP", ip)}
            ${infoRow("Matter", commissioned ? "Commissioned" : "Not commissioned")}
            ${infoRow("Fabrics", status.fabricCount || 0)}
            ${infoRow("Last device error (15 min)", escapeHtml(status.lastError || "none"))}
          </div>
        </div>
      </article>
    </div>`;
  bindGoButtons();
}

function deviceRow(device) {
  return `
    <div class="device-row">
      <span class="device-avatar">${deviceTypeIcon(device.type)}</span>
      <div class="device-name">
        <strong>${escapeHtml(device.name)}</strong>
        <small>${escapeHtml(device.ip)}${["onoff", "outlet"].includes(device.type) ? ` · ${powerStateText(device)}` : ""}</small>
      </div>
      <span>${typeNames[device.type] || "Device"}</span>
      <span class="badge ${device.connected ? "" : "offline"}">
        <span class="status-dot"></span>${device.connected ? "Online" : "Offline"}
      </span>
      <span>${device.dpCount || 0} DPs</span>
    </div>`;
}

function powerStateText(device) {
  if (!device.connected) return "Disconnected";
  if (device.sessionReady === false || typeof device.powerState !== "boolean") {
    return "Unknown";
  }
  return device.powerState ? "On" : "Off";
}

function infoRow(label, value) {
  return `<div class="info-row"><span>${label}</span><strong>${value}</strong></div>`;
}

function renderDevices() {
  document.getElementById("devices-page").innerHTML = `
    <div class="toolbar">
      <input id="device-search" class="search-input" type="search" placeholder="Search by name or IP">
      <div class="toolbar-actions">
        <button id="import-button" class="secondary-button" ${importSession || exportPending ? "disabled" : ""}>Import devices.json</button>
        <button id="export-button" class="secondary-button" ${exportPending || importSession ? "disabled" : ""}>Export devices.json</button>
        <button id="add-device-button" class="primary-button">Add device</button>
      </div>
    </div>
    <div id="devices-grid" class="devices-grid">
      ${devices.map((device, index) => deviceCard(device, index)).join("")}
    </div>`;

  document.getElementById("add-device-button").addEventListener("click", () => openDeviceModal());
  document.getElementById("import-button").addEventListener("click", () => {
    document.getElementById("import-file").click();
  });
  document.getElementById("export-button").addEventListener("click", exportDevices);

  document.getElementById("device-search").addEventListener("input", event => {
    const query = event.target.value.toLowerCase();
    document.getElementById("devices-grid").innerHTML = devices
      .map((device, index) => ({ device, index }))
      .filter(({ device }) =>
        device.name.toLowerCase().includes(query) ||
        device.ip.toLowerCase().includes(query))
      .map(({ device, index }) => deviceCard(device, index))
      .join("");
    bindDeviceActions();
  });

  bindDeviceActions();
}

function downloadFile(content, type, filename) {
  const blob = new Blob([content], { type });
  const url = URL.createObjectURL(blob);
  try {
    const link = document.createElement("a");
    link.href = url;
    link.download = filename;
    document.body.appendChild(link);
    try {
      link.click();
    } finally {
      link.remove();
    }
  } finally {
    window.setTimeout(() => URL.revokeObjectURL(url), 1000);
  }
}

async function exportDevices() {
  if (exportPending || importSession || maintenanceActive) return;
  if (!window.confirm("The exported file contains unencrypted Tuya local keys. Store it securely. Continue?")) return;
  exportPending = true;
  const exportButton = document.getElementById("export-button");
  const importButton = document.getElementById("import-button");
  if (exportButton) exportButton.disabled = true;
  if (importButton) importButton.disabled = true;
  try {
    const response = await apiFetch("/api/devices/export", { method: "POST", cache: "no-store" });
    if (!response.ok) throw new Error("Unable to retrieve device export");
    const entries = await response.json();
    const plan = collectTinyTuyaDevices(entries, []);
    if (plan.skipped || plan.items.length !== entries.length ||
        plan.items.some((item, index) => !item.restored ||
          !item.ip || !item.version ||
          item.id !== entries[index].id || item.name !== entries[index].name ||
          item.ip !== entries[index].ip || item.version !== entries[index].version)) {
      throw new Error("Device configuration cannot be restored from the export");
    }
    downloadFile(JSON.stringify(entries, null, 2), "application/json", "devices.json");
    showToast("Device export downloaded. Store it securely.");
  } catch (error) {
    console.warn("Unable to export devices", error);
    showToast("Unable to export devices. Check the bridge configuration and try again.");
  } finally {
    exportPending = false;
    const currentExport = document.getElementById("export-button");
    const currentImport = document.getElementById("import-button");
    if (currentExport) currentExport.disabled = Boolean(importSession);
    if (currentImport) currentImport.disabled = Boolean(importSession);
  }
}

function deviceCard(device, index) {
  const settings = [
    deviceSettingControl(device, index, "relayStatus", "Power restoration", [
      ["off", "Off"], ["on", "On"], ["memory", "Previous state"]
    ]),
    deviceSettingControl(device, index, "lightMode", "Indicator light", [
      ["relay", "Follows relay"], ["pos", "Inverse relay"], ["none", "Always off"]
    ])
  ].join("");
  return `
    <article class="card device-card">
      <div class="device-card-header">
        <span class="device-avatar">${deviceTypeIcon(device.type)}</span>
        <span class="badge ${device.connected ? "" : "offline"}">
          <span class="status-dot"></span>${device.connected ? "Online" : "Offline"}
        </span>
      </div>
      <h3>${escapeHtml(device.name)}</h3>
      <div class="device-card-address">${escapeHtml(device.ip)} · ${escapeHtml(device.id)}</div>
      ${["onoff", "outlet"].includes(device.type) ? `
      <div class="device-power-state">State: <strong>${powerStateText(device)}</strong></div>
      ` : ""}
      ${settings ? `<section class="device-settings" aria-label="Device settings">
        <div class="device-settings-title">Device settings</div>
        ${settings}
      </section>` : ""}
      <div class="device-card-meta">
        <div class="meta-box"><small>Type</small><strong>${typeNames[device.matterType || device.type]}</strong></div>
        <div class="meta-box"><small>Version</small><strong>${device.version}</strong></div>
        <div class="meta-box"><small>DPs</small><strong>${device.dpCount || 0}</strong></div>
      </div>
      <div class="device-card-actions">
        ${["onoff", "outlet"].includes(device.type) ? `
        <button class="primary-button" data-control-device="${index}" data-control-on="true">Turn on</button>
        <button class="secondary-button" data-control-device="${index}" data-control-on="false">Turn off</button>
        ` : ""}
        <button class="secondary-button" data-edit-device="${index}">Edit</button>
        <button class="danger-button" data-delete-device="${index}">Delete</button>
      </div>
    </article>`;
}

function deviceSettingControl(device, index, name, label, options) {
  const setting = device[name];
  if (!setting || !Number.isInteger(device.index) || typeof device.id !== "string") return "";
  if (Array.isArray(setting.options) && setting.options.length === options.length) {
    options = options.map(([, text], index) => [setting.options[index], text]);
  }
  const current = device.connected && device.sessionReady !== false
    ? options.find(([value]) => value === setting.value) : null;
  const pending = pendingDeviceSettings.get(JSON.stringify([device.index, device.id, name])) || "";
  const inputId = `device-setting-${index}-${name}`;
  return `<div class="device-setting">
    <div class="device-setting-info">
      <label for="${inputId}">${label}</label>
      <small>Reported: <strong>${current ? escapeHtml(current[1]) : "Unknown"}</strong></small>
    </div>
    <div class="device-setting-controls">
      <select id="${inputId}" data-setting="${name}" data-setting-device="${index}" data-bridge-index="${device.index}" data-device-id="${escapeHtml(device.id)}" ${setting.command && device.connected ? "" : "disabled"}>
        <option value="">Select value</option>
        ${options.map(([value, text]) => `<option value="${escapeHtml(value)}"${pending === value ? " selected" : ""}>${escapeHtml(text)}</option>`).join("")}
      </select>
      <button type="button" class="secondary-button" data-apply-setting="${name}" data-setting-device="${index}" data-bridge-index="${device.index}" data-device-id="${escapeHtml(device.id)}" ${setting.command && device.connected ? "" : "disabled"}>Apply</button>
    </div>
  </div>`;
}

function bindDeviceActions() {
  document.querySelectorAll("[data-setting]").forEach(select => {
    select.addEventListener("change", () => {
      const device = devices.find(item => item.index === Number(select.dataset.bridgeIndex) &&
        item.id === select.dataset.deviceId);
      if (device) pendingDeviceSettings.set(JSON.stringify([device.index, device.id, select.dataset.setting]), select.value);
    });
  });
  document.querySelectorAll("[data-apply-setting]").forEach(button => {
    button.addEventListener("click", async () => {
      const index = Number(button.dataset.settingDevice);
      const device = devices.find(item => item.index === Number(button.dataset.bridgeIndex) &&
        item.id === button.dataset.deviceId);
      const name = button.dataset.applySetting;
      const select = document.querySelector(`[data-setting="${name}"][data-setting-device="${index}"]`);
      if (!device || !Number.isInteger(device.index) || !select?.value) {
        showToast("Select a device setting");
        return;
      }
      button.disabled = true;
      try {
        const response = await apiFetch(`/api/devices/${device.index}/settings`, {
          method: "POST",
          headers: { "Content-Type": "application/json" },
          body: JSON.stringify({ id: device.id, setting: name, value: select.value })
        });
        if (!response.ok) throw new Error(`HTTP ${response.status}`);
        pendingDeviceSettings.delete(JSON.stringify([device.index, device.id, name]));
        showToast("Setting sent; waiting for the device report");
        await loadRealData();
        renderAll();
      } catch (error) {
        console.warn("Unable to send device setting", error);
        showToast("Unable to send device setting");
      } finally {
        button.disabled = false;
      }
    });
  });
  document.querySelectorAll("[data-control-device]").forEach(button => {
    button.addEventListener("click", async () => {
      const index = Number(button.dataset.controlDevice);
      const on = button.dataset.controlOn === "true";
      const device = devices[index];
      if (!device || !Number.isInteger(device.index)) {
        showToast("Device not found");
        return;
      }
      try {
        const response = await apiFetch(`/api/devices/${device.index}/control`, {
          method: "POST",
          headers: { "Content-Type": "application/json" },
          body: JSON.stringify({ on })
        });
        if (!response.ok) {
          showToast("Unable to send the control command");
          return;
        }
        showToast(on ? "Turn-on command sent" : "Turn-off command sent");
        window.setTimeout(() => loadRealData().finally(() => renderAll()), 600);
      } catch (_) {
        showToast("Unable to communicate with the bridge");
      }
    });
  });
  document.querySelectorAll("[data-edit-device]").forEach(button => {
    button.addEventListener("click", () => openDeviceModal(Number(button.dataset.editDevice)));
  });
  document.querySelectorAll("[data-delete-device]").forEach(button => {
    button.addEventListener("click", async () => {
      const index = Number(button.dataset.deleteDevice);
      const device = devices[index];
      if (!device || !Number.isInteger(device.index) || device.index < 0) {
        showToast("Device not found");
        return;
      }
      if (!confirm(`Delete ${device.name}?`)) return;

      button.disabled = true;
      let response;
      try {
        response = await apiFetch(`/api/devices/${device.index}`, { method: "DELETE" });
      } catch (_) {
        showToast("Unable to communicate with the bridge");
        return;
      } finally {
        invalidateDeviceLoads();
        button.disabled = false;
      }
      if (!response.ok) {
        const message = deviceChangeRecoveryMessage(await deviceChangeError(response));
        if (message) window.alert(message);
        else showToast("Unable to delete the device");
        return;
      }
      devices = devices.filter(item => item.index !== device.index);
      renderAll();
      showToast("Device deleted");
    });
  });
}

function bindGoButtons() {
  document.querySelectorAll("[data-go]").forEach(button => {
    button.addEventListener("click", () => {
      const navButton = document.querySelector(`.nav-item[data-page="${button.dataset.go}"]`);
      if (navButton) {
        navButton.click();
      }
    });
  });
}

function renderEndpoints() {
  const rows = [];
  let endpoint = 1;

  devices.forEach((device, deviceIndex) => {
    if (Array.isArray(device.mappings)) {
      for (const mapping of device.mappings.filter(item => item.role === "onoff")) {
        const related = device.mappings.filter(item => item.role === "level");
        rows.push(`
          <tr>
            <td><strong>${endpoint++}</strong></td>
            <td>${escapeHtml(device.name)}</td>
            <td>${[mapping, ...related].map(item => `DP ${escapeHtml(item.dp)}`).join(", ")}</td>
            <td>${typeNames[device.type]}</td>
            <td><span class="badge ${device.connected ? "" : "offline"}">${device.connected ? "Active" : "No data"}</span></td>
            <td>Device ${deviceIndex + 1}</td>
          </tr>`);
      }
      return;
    }
    for (let dp = 1; dp <= (device.dpCount || 0); dp++) {
      if (rows.length >= 120) break;
      const dpId = Array.isArray(device.dpIds) && device.dpIds[dp - 1]
        ? device.dpIds[dp - 1]
        : dp;
      rows.push(`
        <tr>
          <td><strong>${endpoint}</strong></td>
          <td>${escapeHtml(device.name)}</td>
          <td>DP ${dpId}</td>
          <td>${typeNames[device.type]}</td>
          <td><span class="badge ${device.connected ? "" : "offline"}">${device.connected ? "Active" : "No data"}</span></td>
          <td>Device ${deviceIndex + 1}</td>
        </tr>`);
      endpoint++;
    }
  });

  document.getElementById("endpoints-page").innerHTML = `
    <div class="card">
      <div class="card-header">
        <h2>Routing table</h2>
        <span class="badge">${endpointCount()} active endpoints</span>
      </div>
      <div class="table-wrap">
        <table>
          <thead><tr><th>Endpoint</th><th>Device</th><th>Tuya DP</th><th>Matter type</th><th>Status</th><th>Direct index</th></tr></thead>
          <tbody>${rows.join("")}</tbody>
        </table>
      </div>
    </div>`;
}

function renderNetwork() {
  const status = systemStatus || {};
  const freePsramMb = ((status.freePsram || 0) / 1048576).toFixed(1);
  document.getElementById("network-page").innerHTML = `
    <div class="network-grid">
      <article class="card">
        <div class="card-header"><h2>Wi-Fi settings</h2></div>
        <div class="card-body">
          <div class="form-grid">
            <label>SSID<input id="ssid" type="text" value="${escapeHtml(status.ssid || "")}" readonly></label>
            <label>Password<input type="password" value="" placeholder="Managed by Matter" readonly></label>
            <label>Current IP<input type="text" value="${escapeHtml(status.ip || "0.0.0.0")}" readonly></label>
            <label>Gateway<input type="text" value="${escapeHtml(status.gateway || "0.0.0.0")}" readonly></label>
          </div>
          <div style="margin-top:18px"><span class="badge"><span class="status-dot"></span>${status.ssid ? "Wi-Fi connected" : "Disconnected"}</span></div>
        </div>
      </article>
      <article class="card">
        <div class="card-header"><h2>Resources</h2></div>
        <div class="card-body">
          ${infoRow("Model", "ESP32-S3 N16R8")}
          ${infoRow("Flash", "16 MB")}
          ${infoRow("PSRAM", "8 MB octal")}
          ${infoRow("Free PSRAM", `${freePsramMb} MB`)}
        </div>
      </article>
    </div>`;
}

async function changeCommissioningWindow(open) {
  const response = await apiFetch("/api/matter", {
    method: "POST",
    headers: { "Content-Type": "application/json" },
    body: JSON.stringify({ action: open ? "open" : "close" })
  });
  if (!response.ok) throw new Error("Unable to request the change");
  for (let attempt = 0; attempt < 10; attempt++) {
    const statusResponse = await apiFetch("/api/matter", { cache: "no-store" });
    if (!statusResponse.ok) throw new Error("Unable to retrieve window status");
    const status = await statusResponse.json();
    if (typeof status.windowOpen !== "boolean") throw new Error("Invalid window status");
    if (status.windowOpen === open) return;
    await new Promise(resolve => window.setTimeout(resolve, 300));
  }
  throw new Error("Unable to confirm the window change");
}

async function refreshMatter() {
  const requestId = ++matterRequestId;
  try {
    const response = await apiFetch("/api/matter", { cache: "no-store" });
    if (!response.ok) throw new Error("Unable to retrieve Matter status");
    const data = await response.json();
    if (requestId <= matterAppliedRequestId) return;

    const pairing = document.getElementById("pairing-code");
    const payload = document.getElementById("matter-payload");
    const qrContainer = document.getElementById("matter-qr");
    const manual = data.manual || "Unavailable";
    const qr = data.qr || "";
    if (pairing.textContent !== manual) pairing.textContent = manual;
    if (payload.textContent !== (qr || "Unavailable")) {
      payload.textContent = qr || "Unavailable";
    }
    if (displayedMatterQr !== qr) {
      qrContainer.replaceChildren();
      if (qr && window.QRCode) {
        new QRCode(qrContainer, {
          text: qr,
          width: 210,
          height: 210,
          correctLevel: QRCode.CorrectLevel.M
        });
      } else {
        qrContainer.innerHTML =
          '<div class="qr-fallback"><strong>MATTER</strong><span>' +
          escapeHtml(qr || "Unavailable") +
          "</span></div>";
      }
      displayedMatterQr = qr;
    }
    if (!commissioningChangePending) {
      renderCommissioningBadge(data.windowOpen);
    }
    matterAppliedRequestId = requestId;
  } catch (error) {
    if (requestId <= matterAppliedRequestId) return;
    matterAppliedRequestId = requestId;
    console.warn("Unable to retrieve Matter status", error);
    const badge = document.getElementById("commissioning-badge");
    if (badge && !commissioningChangePending) {
      if (badge.className !== "badge offline") badge.className = "badge offline";
      if (badge.textContent !== "Status unavailable") badge.textContent = "Status unavailable";
    }
  }
}

function renderCommissioningBadge(open) {
  const badge = document.getElementById("commissioning-badge");
  if (!badge) return;
  const badgeClass = open ? "badge" : "badge offline";
  const badgeContent = open
    ? '<span class="status-dot"></span>Window open'
    : '<span class="status-dot"></span>Window closed';
  if (badge.className !== badgeClass) badge.className = badgeClass;
  if (badge.innerHTML !== badgeContent) badge.innerHTML = badgeContent;
}

function renderMatter() {
  if (document.getElementById("matter-qr")) {
    refreshMatter();
    return;
  }
  document.getElementById("matter-page").innerHTML = `
    <div class="matter-grid">
      <article class="card commissioning-card">
        <div class="card-header">
          <h2>Bridge commissioning</h2>
          <span id="commissioning-badge" class="badge offline"><span class="status-dot"></span>Checking status</span>
        </div>
        <div class="commissioning-content">
          <div class="qr-panel">
            <div id="matter-qr" class="qr-code" aria-label="Matter commissioning QR code"></div>
            <small>Matter commissioning QR</small>
          </div>
          <div class="commissioning-details">
            <p class="eyebrow">Manual Pairing Code</p>
            <div class="pairing-code">
              <strong id="pairing-code">Loading...</strong>
              <button id="copy-pairing" class="icon-button" title="Copy code">⧉</button>
            </div>

            <div class="info-list">
              ${infoRow("Setup payload", `<span id="matter-payload">Loading...</span>`)}
              ${infoRow("Device", "Janus Bridge")}
              ${infoRow("Vendor ID", "0xFFF1")}
              ${infoRow("Product ID", "0x8001")}
              ${infoRow("Window", "15 minutes")}
            </div>

            <div class="commissioning-actions">
              <button id="open-commissioning" class="primary-button">Open pairing</button>
              <button id="close-commissioning" class="secondary-button">Close</button>
            </div>
          </div>
        </div>
      </article>

      <article class="card">
        <div class="card-header"><h2>How to commission</h2></div>
        <div class="card-body">
          <p class="commissioning-note">You do not need to add DPs before commissioning the bridge. Matter creates the aggregator first; Tuya endpoints appear later when you configure devices.</p>
          <ol class="commissioning-steps">
            <li><strong>Open Google Home or Apple Home.</strong><span>Add a new Matter device.</span></li>
            <li><strong>Scan the QR code.</strong><span>You can also enter the manual code.</span></li>
            <li><strong>Authorize the network.</strong><span>The bridge will appear as a Matter Aggregator.</span></li>
            <li><strong>Check the endpoints.</strong><span>Devices will appear according to their DPs.</span></li>
          </ol>
        </div>
      </article>
    </div>`;

  refreshMatter();

  document.getElementById("copy-pairing").addEventListener("click", async () => {
    const pairing = document.getElementById("pairing-code").textContent;
    try {
      await navigator.clipboard.writeText(pairing);
      showToast("Manual code copied");
    } catch (_) {
      showToast("Code: " + pairing);
    }
  });

  const openButton = document.getElementById("open-commissioning");
  const closeButton = document.getElementById("close-commissioning");
  openButton.disabled = commissioningChangePending;
  closeButton.disabled = commissioningChangePending;
  async function setWindow(open) {
    if (commissioningChangePending) return;
    commissioningChangePending = true;
    openButton.disabled = true;
    closeButton.disabled = true;
    try {
      await changeCommissioningWindow(open);
      matterAppliedRequestId = matterRequestId;
      renderCommissioningBadge(open);
      showToast(open ? "Pairing window opened" : "Pairing window closed");
    } catch (error) {
      console.warn("Unable to change the pairing window", error);
      showToast("Unable to confirm pairing status");
    } finally {
      commissioningChangePending = false;
      const currentOpen = document.getElementById("open-commissioning");
      const currentClose = document.getElementById("close-commissioning");
      if (currentOpen) currentOpen.disabled = false;
      if (currentClose) currentClose.disabled = false;
      refreshMatter();
    }
  }
  openButton.addEventListener("click", () => setWindow(true));
  closeButton.addEventListener("click", () => setWindow(false));
}

function filterPeerTlsAlerts(logs) {
  const parsed = logs.map(line => {
    const text = String(line).replace(/\x1b\[[0-9;]*m/g, "");
    const match = /^([EW]) \((\d+)\) ([^:]+): (.*)$/.exec(text);
    return match && { level: match[1], time: Number(match[2]), tag: match[3], message: match[4] };
  });
  const hidden = new Set();
  const near = (a, b) => a && b && b.time >= a.time && b.time - a.time <= 250;
  for (let i = 0; i < parsed.length; i++) {
    const server = parsed[i];
    if (!server || server.level !== "E" || server.tag !== "esp_https_server" ||
        server.message !== "esp_tls_create_server_session failed, 0x7780") continue;
    hidden.add(i);
    const handshake = parsed[i - 1];
    if (near(handshake, server) && handshake.level === "E" && handshake.tag === "esp-tls-mbedtls" &&
        handshake.message === "mbedtls_ssl_handshake returned -0x7780") hidden.add(i - 1);
    const session = parsed[i + 1];
    if (near(server, session) && session.level === "E" && session.tag === "httpd" &&
        session.message === "httpd_accept_conn: session creation failed") {
      hidden.add(i + 1);
      const accept = parsed[i + 2];
      if (near(session, accept) && accept.level === "W" && accept.tag === "httpd" &&
          accept.message === "httpd_server: error accepting new connection") hidden.add(i + 2);
    }
  }
  return logs.filter((_, i) => !hidden.has(i));
}

function renderLiveLogs(logList, logs) {
  const atBottom =
    logList.scrollHeight - logList.scrollTop - logList.clientHeight < 80;
  const visible = liveLogFilter === "hide-peer-alerts" ? filterPeerTlsAlerts(logs) : logs;
  logList.innerHTML = visible.map(line => {
    const level = /\bE \(/.test(line) || /\bE\)/.test(line)
      ? "error"
      : /\bW \(/.test(line) || /\bW\)/.test(line)
        ? "warn"
        : /\bD \(/.test(line) || /\bD\)/.test(line)
          ? "debug"
          : "info";
    return `<div class="log-row"><span class="log-level ${level}">${level.toUpperCase()}</span><span>${escapeHtml(line)}</span></div>`;
  }).join("");
  if (atBottom) logList.scrollTop = logList.scrollHeight;
}

function changeLiveLogFilter(event) {
  liveLogFilter = event.target.value;
  const logList = document.getElementById("log-list");
  if (logList && cachedLiveLogs) renderLiveLogs(logList, cachedLiveLogs);
}

async function refreshLiveLogs() {
  if (maintenanceActive) return;
  const logList = document.getElementById("log-list");
  if (!logList || !liveLogsEnabled) return;
  const generation = liveLogsGeneration;

  try {
    const response = await apiFetch("/api/logs", { cache: "no-store" });
    if (!response.ok) throw new Error("Unable to retrieve live logs");
    const logs = await response.json();
    if (!Array.isArray(logs)) throw new Error("Invalid live logs");
    if (document.getElementById("log-list") !== logList ||
        !liveLogsEnabled || generation !== liveLogsGeneration) return;

    cachedLiveLogs = logs;
    renderLiveLogs(logList, logs);
  } catch (error) {
    console.warn("Unable to update live logs", error);
  }
}

async function clearLiveLogs() {
  const logList = document.getElementById("log-list");
  try {
    const response = await apiFetch("/api/logs", { method: "DELETE" });
    if (!response.ok) throw new Error("Unable to clear live logs");
    ++liveLogsGeneration;
    cachedLiveLogs = [];
    if (logList && document.getElementById("log-list") === logList) logList.innerHTML = "";
  } catch (error) {
    console.warn("Unable to clear live logs", error);
    showToast("Unable to clear logs");
  }
}

async function downloadLiveLogs() {
  if (logDownloadPending || maintenanceActive) return;
  logDownloadPending = true;
  const button = document.getElementById("download-log");
  if (button) button.disabled = true;
  try {
    const response = await apiFetch("/api/logs", { cache: "no-store" });
    if (!response.ok) throw new Error("Unable to retrieve logs");
    const logs = await response.json();
    if (!Array.isArray(logs) || logs.some(line => typeof line !== "string")) {
      throw new Error("Invalid logs");
    }
    const date = new Date();
    const pad = value => String(value).padStart(2, "0");
    const filename = `Janus_${String(date.getFullYear()).padStart(4, "0")}${pad(date.getMonth() + 1)}${pad(date.getDate())}_${pad(date.getHours())}${pad(date.getMinutes())}${pad(date.getSeconds())}.log`;
    downloadFile(logs.length ? `${logs.join("\n")}\n` : "", "text/plain;charset=utf-8", filename);
  } catch (error) {
    console.warn("Unable to download logs", error);
    showToast("Unable to download logs");
  } finally {
    logDownloadPending = false;
    const currentButton = document.getElementById("download-log");
    if (currentButton) currentButton.disabled = false;
  }
}

function toggleLiveLogs() {
  liveLogsEnabled = !liveLogsEnabled;
  ++liveLogsGeneration;
  const toggle = document.getElementById("toggle-live-log");
  toggle.setAttribute("aria-checked", String(liveLogsEnabled));
  toggle.textContent = liveLogsEnabled ? "Live: enabled" : "Live: paused";
  if (liveLogsEnabled) refreshLiveLogs();
}

function updateDebugButtons() {
  for (const component of ["bridge", "tuya"]) {
    const button = document.getElementById(`debug-${component}`);
    if (!button) continue;
    const label = component === "bridge" ? "Bridge" : "Tuya";
    button.disabled = !debugSettings || debugRequestPending;
    button.setAttribute("aria-checked", String(debugSettings?.[component] === true));
    button.textContent = debugSettings
      ? `${label} Debug: ${debugSettings[component] ? "on" : "off"}`
      : `${label} Debug: unavailable`;
  }
}

function parseDebugSettings(data) {
  if (!data || typeof data.bridge !== "boolean" || typeof data.tuya !== "boolean") {
    throw new Error("Invalid debug settings");
  }
  return { bridge: data.bridge, tuya: data.tuya };
}

async function refreshDebugSettings() {
  if (maintenanceActive || debugRequestPending || debugRefreshPending) return;
  const generation = debugSettingsGeneration;
  debugRefreshPending = true;
  try {
    const response = await apiFetch("/api/debug", { cache: "no-store" });
    if (!response.ok) throw new Error("Unable to retrieve debug settings");
    const settings = parseDebugSettings(await response.json());
    if (generation !== debugSettingsGeneration) return;
    debugSettings = settings;
    updateDebugButtons();
  } catch (error) {
    console.warn("Unable to update debug settings", error);
    if (generation === debugSettingsGeneration) {
      debugSettings = null;
      updateDebugButtons();
    }
  } finally {
    debugRefreshPending = false;
  }
}

async function toggleDebug(component) {
  if (!debugSettings || debugRequestPending || !["bridge", "tuya"].includes(component)) return;
  const enabled = !debugSettings[component];
  debugRequestPending = true;
  ++debugSettingsGeneration;
  updateDebugButtons();
  try {
    const response = await apiFetch("/api/debug", {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ component, enabled })
    });
    if (!response.ok) throw new Error("Unable to change debug settings");
    debugSettings = parseDebugSettings(await response.json());
    if (debugSettings[component] !== enabled) throw new Error("Debug setting was not applied");
  } catch (error) {
    console.warn("Unable to change debug settings", error);
    debugSettings = null;
    showToast("Unable to change debug settings");
  } finally {
    debugRequestPending = false;
    updateDebugButtons();
    refreshDebugSettings();
  }
}

function updateReconnectControl() {
  const control = document.getElementById("reconnect-mode");
  if (!control) return;
  control.disabled = reconnectMode === null || reconnectChangePending;
  if (reconnectMode !== null) control.value = reconnectMode;
}

function parseReconnectMode(data) {
  if (!data || !["baseline", "jitter_limited"].includes(data.mode)) {
    throw new Error("Invalid reconnect policy");
  }
  return data.mode;
}

async function refreshReconnectMode() {
  if (maintenanceActive || reconnectChangePending || reconnectRefreshPending) return;
  const generation = reconnectGeneration;
  reconnectRefreshPending = true;
  try {
    const response = await apiFetch("/api/reconnect-policy", { cache: "no-store" });
    if (!response.ok) throw new Error("Unable to retrieve reconnect policy");
    const mode = parseReconnectMode(await response.json());
    if (generation !== reconnectGeneration) return;
    reconnectMode = mode;
    updateReconnectControl();
  } catch (error) {
    console.warn("Unable to update reconnect policy", error);
    if (generation === reconnectGeneration) {
      reconnectMode = null;
      updateReconnectControl();
    }
  } finally {
    reconnectRefreshPending = false;
  }
}

async function changeReconnectMode(mode) {
  if (reconnectMode === null || reconnectChangePending ||
      !["baseline", "jitter_limited"].includes(mode)) return;
  reconnectChangePending = true;
  ++reconnectGeneration;
  updateReconnectControl();
  try {
    const response = await apiFetch("/api/reconnect-policy", {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ mode })
    });
    if (response.status === 409) throw new Error("A connection attempt is in progress; retry shortly");
    if (!response.ok) throw new Error("Unable to change reconnect policy");
    reconnectMode = parseReconnectMode(await response.json());
    if (reconnectMode !== mode) throw new Error("Reconnect policy was not applied");
  } catch (error) {
    console.warn("Unable to change reconnect policy", error);
    reconnectMode = null;
    showToast(error.message);
  } finally {
    reconnectChangePending = false;
    updateReconnectControl();
    refreshReconnectMode();
  }
}

async function refreshRuntimeStatus() {
  if (maintenanceActive) return;
  try {
    const response = await apiFetch("/api/status", { cache: "no-store" });
    if (!response.ok) throw new Error("Unable to retrieve runtime status");
    updateSystemStatus(await response.json());

    const values = {
      "runtime-free-heap": `${Math.round((systemStatus.freeHeap || 0) / 1024)} KB`,
      "runtime-internal-heap": `${Math.round((systemStatus.freeInternal || 0) / 1024)} KB`,
      "runtime-psram": `${((systemStatus.freePsram || 0) / 1048576).toFixed(1)} MB`,
      "runtime-devices": String(systemStatus.devices || 0),
      "runtime-uptime": formatUptime(systemStatus.uptimeSeconds || 0)
    };
    Object.entries(values).forEach(([id, value]) => {
      const element = document.getElementById(id);
      if (element) element.textContent = value;
    });
  } catch (error) {
    console.warn("Unable to update runtime status", error);
  }
}

function formatUptime(seconds) {
  return `${Math.floor(seconds / 3600).toString().padStart(2, "0")}:` +
    `${Math.floor((seconds % 3600) / 60).toString().padStart(2, "0")}:` +
    `${(seconds % 60).toString().padStart(2, "0")}`;
}

function otaErrorMessage(error) {
  const messages = {
    bootloader_update_required: "Install the rollback-capable bootloader over USB before using OTA.",
    bootloader_unavailable: "Unable to verify the bootloader. OTA is unavailable.",
    validation_pending: "The running firmware is still being verified. Reload this page shortly.",
    no_update_partition: "No inactive OTA partition is available.",
    invalid_size_or_type: "The firmware file is empty, too large, or has an invalid type.",
    incompatible_image: "This is not a compatible Janus Bridge OTA firmware image.",
    invalid_image: "Firmware validation failed. The running firmware was not replaced.",
    upload_interrupted: "Upload interrupted. The running firmware was not replaced."
  };
  return messages[error] || "Firmware update failed. Check the bridge logs.";
}

async function prepareOta()
{
  const status = document.getElementById("ota-status");
  const input = document.getElementById("ota-file");
  const button = document.getElementById("ota-submit");
  try {
    const response = await apiFetch("/api/ota", { cache: "no-store" });
    const result = await response.json();
    if (!response.ok) {
      status.textContent = otaErrorMessage(result.error);
      return;
    }
    if (!Number.isSafeInteger(result.maxBytes) || result.maxBytes <= 0) {
      throw new Error("Invalid OTA capacity");
    }
    otaMaxBytes = result.maxBytes;
    input.disabled = false;
    status.textContent = `Select a .bin file (maximum ${(otaMaxBytes / 1048576).toFixed(2)} MiB).`;
  } catch (error) {
    console.warn("Unable to check OTA availability", error);
    status.textContent = "Unable to check firmware update availability. Reload this page to retry.";
  }
  button.disabled = !input.files.length;
}

function otaMessage(message) {
  document.getElementById("ota-status").textContent = message;
  document.getElementById("ota-overlay-status").textContent = message;
}

function otaDelay(milliseconds) {
  return new Promise(resolve => window.setTimeout(resolve, milliseconds));
}

async function waitForOtaRestart() {
  const deadline = performance.now() + 120000;
  let reportedDisconnect = false;
  while (performance.now() < deadline) {
    await otaDelay(2000);
    if (performance.now() >= deadline) break;
    const controller = new AbortController();
    const timer = window.setTimeout(() => controller.abort(), 5000);
    try {
      const response = await fetch("/api/status", {
        cache: "no-store",
        headers: { "X-Bridge-Request": "1" },
        signal: controller.signal
      });
      if (response.status === 401) return true;
    } catch (error) {
      if (!reportedDisconnect) {
        console.info("Bridge unavailable while waiting for restart", error);
        reportedDisconnect = true;
      }
    } finally {
      window.clearTimeout(timer);
    }
  }
  return false;
}

async function waitForFactoryResetDisconnect() {
  const deadline = performance.now() + 120000;
  let failures = 0;
  while (performance.now() < deadline) {
    await otaDelay(2000);
    if (performance.now() >= deadline) break;
    const controller = new AbortController();
    const timer = window.setTimeout(() => controller.abort(), 5000);
    try {
      await fetch("/api/status", {
        cache: "no-store",
        headers: { "X-Bridge-Request": "1" },
        signal: controller.signal
      });
      failures = 0;
    } catch (error) {
      if (++failures === 2) {
        console.info("Bridge no longer responds at this address", error);
        return true;
      }
    } finally {
      window.clearTimeout(timer);
    }
  }
  return false;
}

async function uploadFirmware(event)
{
  event.preventDefault();
  if (maintenanceActive) return;
  if (bridgeActionPending) {
    document.getElementById("ota-status").textContent = "A bridge operation is already in progress.";
    return;
  }
  const input = document.getElementById("ota-file");
  const button = document.getElementById("ota-submit");
  const status = document.getElementById("ota-status");
  const file = input.files[0];
  if (!file || !/\.bin$/i.test(file.name) || file.size <= 0 ||
      !otaMaxBytes || file.size > otaMaxBytes) {
    status.textContent = "Select a nonempty .bin file within the maximum size.";
    return;
  }
  if (!window.confirm("Upload firmware and restart the bridge? Some versions erase saved devices even after rollback. Back up devices first and do not remove power during the update.")) return;
  const overlay = document.getElementById("ota-overlay");
  document.getElementById("ota-overlay-title").textContent = "Updating firmware";
  try {
    overlay.showModal();
  } catch (error) {
    console.warn("Unable to display firmware update dialog", error);
    status.textContent = "Unable to start the update dialog. No firmware was uploaded.";
    return;
  }
  document.body.classList.add("ota-busy");
  maintenanceActive = true;
  input.disabled = true;
  button.disabled = true;
  otaMessage("Uploading and validating firmware.");
  let navigating = false;
  let accepted = false;
  try {
    const response = await apiFetch("/api/ota", {
      method: "POST",
      headers: { "Content-Type": "application/octet-stream" },
      body: file
    });
    const result = await response.json();
    if (!response.ok) {
      status.textContent = response.status === 401
        ? "Session expired. Reload the page to sign in."
        : otaErrorMessage(result.error);
      return;
    }
    if (result.ok !== true || result.restarting !== true) throw new Error("Invalid OTA response");
    accepted = true;
    otaMessage("Firmware accepted. Waiting for the bridge to restart...");
    if (await waitForOtaRestart()) {
      window.location.assign("/");
      navigating = true;
    } else {
      status.textContent = "The bridge did not reconnect in time. Check it before retrying the update.";
    }
  } catch (error) {
    console.warn("Unable to confirm firmware update", error);
    if (accepted) {
      status.textContent = "Unable to check the bridge restart. Check it before retrying.";
      return;
    }
    otaMessage("Upload could not be confirmed. Checking whether the bridge restarted...");
    try {
      if (await waitForOtaRestart()) {
        window.location.assign("/");
        navigating = true;
      } else {
        status.textContent = "Update could not be confirmed. Check the bridge before retrying.";
      }
    } catch (restartError) {
      console.warn("Unable to check bridge restart", restartError);
      status.textContent = "Update could not be confirmed. Check the bridge before retrying.";
    }
  } finally {
    if (!navigating) {
      overlay.close();
      document.body.classList.remove("ota-busy");
      maintenanceActive = false;
      input.disabled = false;
      button.disabled = false;
    }
  }
}

function renderDiagnostics() {
  if (document.getElementById("log-list")) return;
  const status = systemStatus || {};
  const uptime = formatUptime(status.uptimeSeconds || 0);

  document.getElementById("diagnostics-page").innerHTML = `
    <div class="dashboard-grid">
      <article class="card">
        <div class="card-header log-header">
          <h2>Log</h2>
          <div class="log-header-actions">
            <button id="toggle-live-log" class="secondary-button live-log-toggle" role="switch"
              aria-checked="${liveLogsEnabled}" aria-label="Log">${liveLogsEnabled ? "Live: enabled" : "Live: paused"}</button>
            <button id="download-log" class="secondary-button" ${logDownloadPending ? "disabled" : ""}>Download log</button>
            <button id="clear-log" class="secondary-button">Clear</button>
          </div>
        </div>
        <div class="card-body">
          <div class="debug-controls">
            <button id="debug-bridge" class="secondary-button" role="switch" aria-checked="false" disabled>Bridge Debug: loading</button>
            <button id="debug-tuya" class="secondary-button" role="switch" aria-checked="false" disabled>Tuya Debug: loading</button>
            <label for="reconnect-mode">Reconnect policy:</label>
            <select id="reconnect-mode" disabled>
              <option value="baseline">Baseline</option>
              <option value="jitter_limited">Jitter + limit 1</option>
            </select>
            <label for="log-filter">SSL errors:</label>
            <select id="log-filter">
              <option value="hide-peer-alerts">Hide</option>
              <option value="all">Show all</option>
            </select>
          </div>
          <div id="log-list" class="log-list">
            <div class="log-row">
              <span class="log-level info">INFO</span>
              <span>Waiting for device logs...</span>
            </div>
          </div>
        </div>
      </article>
      <article class="card">
        <div class="card-header"><h2>Runtime status</h2></div>
        <div class="card-body">
          ${infoRow("Free heap", `<span id="runtime-free-heap">${Math.round((status.freeHeap || 0) / 1024)} KB</span>`)}
          ${infoRow("Internal heap", `<span id="runtime-internal-heap">${Math.round((status.freeInternal || 0) / 1024)} KB</span>`)}
          ${infoRow("Free PSRAM", `<span id="runtime-psram">${((status.freePsram || 0) / 1048576).toFixed(1)} MB</span>`)}
          ${infoRow("Devices", `<span id="runtime-devices">${status.devices || 0}</span>`)}
          ${infoRow("Uptime", `<span id="runtime-uptime">${uptime}</span>`)}
        </div>
      </article>
    </div>`;

  document.getElementById("toggle-live-log").addEventListener("click", toggleLiveLogs);
  document.getElementById("clear-log").addEventListener("click", clearLiveLogs);
  document.getElementById("download-log").addEventListener("click", downloadLiveLogs);
  document.getElementById("debug-bridge").addEventListener("click", () => toggleDebug("bridge"));
  document.getElementById("debug-tuya").addEventListener("click", () => toggleDebug("tuya"));
  document.getElementById("reconnect-mode").addEventListener("change", event => changeReconnectMode(event.target.value));
  document.getElementById("log-filter").addEventListener("change", changeLiveLogFilter);

  if (liveLogTimer) window.clearInterval(liveLogTimer);
  const refreshDiagnostics = () => {
    if (!diagnosticsActive()) return;
    refreshLiveLogs();
    refreshDebugSettings();
    refreshReconnectMode();
  };
  refreshDiagnostics();
  liveLogTimer = window.setInterval(refreshDiagnostics, 1500);

  if (runtimeStatusTimer) window.clearInterval(runtimeStatusTimer);
  if (diagnosticsActive()) refreshRuntimeStatus();
  runtimeStatusTimer = window.setInterval(() => {
    if (diagnosticsActive()) refreshRuntimeStatus();
  }, 2000);
}

function renderFirmware() {
  if (document.getElementById("ota-form")) return;
  document.getElementById("firmware-page").innerHTML = `
    <article class="card">
      <div class="card-header"><h2>Firmware update</h2></div>
      <div class="card-body">
        <p>Upload a Janus Bridge firmware .bin file. The bridge will restart. Some versions erase saved devices even after rollback; export a backup first.</p>
        <form id="ota-form">
          <label>Firmware <input id="ota-file" type="file" accept=".bin,application/octet-stream" disabled required></label>
          <button id="ota-submit" class="primary-button" type="submit" disabled>Upload firmware</button>
        </form>
        <p id="ota-status" role="status" aria-live="polite">Checking OTA availability...</p>
      </div>
    </article>
    <article class="card">
      <div class="card-header"><h2>Bridge device</h2></div>
      <div class="card-body">
        <button id="restart-button" class="primary-button">Reboot</button>
        <button id="reset-nvs-button" class="primary-button">Factory reset</button>
      </div>
    </article>`;

  document.getElementById("ota-form").addEventListener("submit", uploadFirmware);
  document.getElementById("ota-file").addEventListener("change", event => {
    document.getElementById("ota-submit").disabled = !event.target.files.length;
  });
  document.getElementById("restart-button").addEventListener("click", rebootDevice);
  document.getElementById("reset-nvs-button").addEventListener("click", resetNvs);
  prepareOta();
}

async function loadDisplaySettings() {
  const input = document.getElementById("display-timeout");
  const save = document.getElementById("display-save");
  const reload = document.getElementById("display-reload");
  const status = document.getElementById("display-status");
  input.disabled = save.disabled = reload.disabled = true;
  status.textContent = "Loading OLED settings...";
  try {
    const response = await apiFetch("/api/display", { cache: "no-store" });
    if (!response.ok) throw new Error("Unable to load OLED settings");
    const data = await response.json();
    if (!Number.isInteger(data.timeoutSeconds) ||
        data.timeoutSeconds < 0 || data.timeoutSeconds > 86400) {
      throw new Error("Invalid OLED settings");
    }
    input.value = String(data.timeoutSeconds);
    input.disabled = save.disabled = false;
    status.textContent = "OLED settings loaded.";
  } catch (error) {
    console.warn("Unable to load OLED settings", error);
    input.value = "";
    input.disabled = save.disabled = false;
    status.textContent = "Unable to load OLED settings. Retry or enter a value to replace them.";
  } finally {
    reload.disabled = false;
  }
}

async function saveDisplaySettings(event) {
  event.preventDefault();
  const input = document.getElementById("display-timeout");
  const save = document.getElementById("display-save");
  const reload = document.getElementById("display-reload");
  const status = document.getElementById("display-status");
  const value = input.value.trim();
  if (!/^(0|[1-9]\d*)$/.test(value) || Number(value) > 86400) {
    status.textContent = "Enter a whole number from 0 to 86400 seconds.";
    return;
  }
  input.disabled = save.disabled = reload.disabled = true;
  status.textContent = "Saving OLED settings...";
  try {
    const response = await apiFetch("/api/display", {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ timeoutSeconds: Number(value) })
    });
    if (!response.ok) throw new Error("Unable to save OLED settings");
    const result = await response.json();
    if (result.ok !== true) throw new Error("Invalid OLED save response");
    status.textContent = "OLED settings saved.";
  } catch (error) {
    console.warn("Unable to confirm OLED settings", error);
    status.textContent = "Unable to confirm the save. Reload the settings to check.";
  } finally {
    input.disabled = save.disabled = reload.disabled = false;
  }
}

const ledStates = ["Booting", "Not commissioned", "Commissioning window open",
  "Commissioning active", "Firmware update (OTA)", "Idle",
  "Tuya send / receive", "Matter send / receive", "Web page open"];
const ledActivityStart = 6;
const ledActivityEnd = 8;

function ledEffectOptions(index, currentEffect = 0) {
  const basic = '<option value="0">Off</option><option value="1">Solid</option>';
  if (index < ledActivityStart || index >= ledActivityEnd) {
    return basic + '<option value="2">Blink</option><option value="3">Breathe</option>';
  }
  if (currentEffect === 2 || currentEffect === 3) {
    const label = currentEffect === 2 ? "Blink" : "Breathe";
    return basic + `<option value="${currentEffect}" disabled>${label} (previous setting)</option>`;
  }
  return basic;
}

function ledFormDisabled(disabled) {
  document.querySelectorAll("#led-form input, #led-form select, #led-form button")
    .forEach(element => { element.disabled = disabled; });
}

async function loadLedSettings() {
  const status = document.getElementById("led-status");
  ledFormDisabled(true);
  status.textContent = "Loading LED settings...";
  try {
    const response = await apiFetch("/api/led", { cache: "no-store" });
    if (!response.ok) throw new Error("Unable to load LED settings");
    const data = await response.json();
    if (typeof data.available !== "boolean" || !Array.isArray(data.states) ||
        data.states.length !== ledStates.length ||
        data.states.some(s => !s || !Number.isInteger(s.color) || s.color < 0 ||
          s.color > 0xffffff || !Number.isInteger(s.brightness) || s.brightness < 0 ||
          s.brightness > 100 || !Number.isInteger(s.effect) || s.effect < 0 || s.effect > 3)) {
      throw new Error("Invalid LED settings");
    }
    data.states.forEach((s, i) => {
      document.getElementById(`led-color-${i}`).value = `#${s.color.toString(16).padStart(6, "0")}`;
      document.getElementById(`led-brightness-${i}`).value = String(s.brightness);
      const effect = document.getElementById(`led-effect-${i}`);
      effect.innerHTML = ledEffectOptions(i, s.effect);
      effect.value = String(s.effect);
    });
    ledFormDisabled(false);
    status.textContent = data.available ? "LED settings loaded." :
      "LED controller unavailable. Settings can be saved, but check bridge logs.";
    if (data.states.slice(ledActivityStart, ledActivityEnd).some(s => s.effect > 1)) {
      status.textContent += " Choose Off or Solid for each activity profile before saving.";
    }
  } catch (error) {
    console.warn("Unable to load LED settings", error);
    status.textContent = "Unable to load LED settings. Retry before saving.";
    document.getElementById("led-reload").disabled = false;
  }
}

async function saveLedSettings(event) {
  event.preventDefault();
  const status = document.getElementById("led-status");
  const states = ledStates.map((_, i) => ({
    color: Number.parseInt(document.getElementById(`led-color-${i}`).value.slice(1), 16),
    brightness: Number.parseFloat(document.getElementById(`led-brightness-${i}`).value),
    effect: Number.parseInt(document.getElementById(`led-effect-${i}`).value, 10)
  }));
  if (states.slice(ledActivityStart, ledActivityEnd).some(s => !Number.isInteger(s.effect) || s.effect < 0 || s.effect > 1)) {
    status.textContent = "Choose Off or Solid for each activity profile before saving.";
    return;
  }
  if (states.some(s => !Number.isInteger(s.color) || s.color < 0 || s.color > 0xffffff ||
      !Number.isInteger(s.brightness) || s.brightness < 0 || s.brightness > 100 ||
      !Number.isInteger(s.effect) || s.effect < 0 || s.effect > 3)) {
    status.textContent = "Enter a color and a whole-number brightness from 0 to 100 for each state.";
    return;
  }
  ledFormDisabled(true);
  status.textContent = "Saving LED settings...";
  try {
    const response = await apiFetch("/api/led", {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ states })
    });
    if (!response.ok || (await response.json()).ok !== true) throw new Error("Unable to save LED settings");
    status.textContent = "LED settings saved.";
  } catch (error) {
    console.warn("Unable to confirm LED settings", error);
    status.textContent = "Unable to confirm the save. Reload the settings to check.";
  } finally {
    ledFormDisabled(false);
  }
}

function renderSettings() {
  if (document.getElementById("display-form")) return;
  document.getElementById("settings-page").innerHTML = `
    <article class="card">
      <div class="card-header"><h2>OLED display</h2></div>
      <div class="card-body">
        <p>After commissioning, turn off the display after this time. Press BOOT to wake it.</p>
        <form id="display-form">
          <label>Timeout in seconds (0 = always on)
            <input id="display-timeout" type="number" min="0" max="86400" step="1" required disabled>
          </label>
          <button id="display-save" class="primary-button" type="submit" disabled>Save</button>
          <button id="display-reload" class="secondary-button" type="button" disabled>Reload</button>
        </form>
        <p id="display-status" role="status" aria-live="polite">Loading OLED settings...</p>
      </div>
    </article>
    <article class="card">
      <div class="card-header"><h2>LED</h2></div>
      <div class="card-body">
        <p>Activity indications last approximately 30 ms. USB flashing cannot be indicated.</p>
        <form id="led-form">
          <div class="led-states">
            ${ledStates.map((label, i) => `<fieldset class="led-state">
              <legend>${label}</legend>
              <label>Color <input id="led-color-${i}" type="color" disabled required></label>
              <label>Brightness (%) <input id="led-brightness-${i}" type="number" min="0" max="100" step="1" disabled required></label>
              <label>Effect <select id="led-effect-${i}" disabled>
                ${ledEffectOptions(i)}
              </select></label>
            </fieldset>`).join("")}
          </div>
          <button id="led-save" class="primary-button" type="submit" disabled>Save</button>
          <button id="led-reload" class="secondary-button" type="button" disabled>Reload</button>
        </form>
        <p id="led-status" role="status" aria-live="polite">Loading LED settings...</p>
      </div>
    </article>`;
  document.getElementById("display-form").addEventListener("submit", saveDisplaySettings);
  document.getElementById("display-reload").addEventListener("click", loadDisplaySettings);
  document.getElementById("led-form").addEventListener("submit", saveLedSettings);
  document.getElementById("led-reload").addEventListener("click", loadLedSettings);
  loadDisplaySettings();
  loadLedSettings();
}

function showImportMessages(session) {
  const details = document.getElementById("import-details");
  details.hidden = session.messages.length === 0;
  document.getElementById("import-messages").innerHTML =
    session.messages.map(message => `<li>${escapeHtml(message)}</li>`).join("");
}

function closeImportModal() {
  if (importSession && importSession.running) return;
  if (importSession) importSession.items.forEach(item => { item.key = ""; });
  importSession = null;
  document.getElementById("import-modal").classList.remove("open");
  document.getElementById("import-modal").setAttribute("aria-hidden", "true");
  document.getElementById("import-items").replaceChildren();
  document.getElementById("import-messages").replaceChildren();
  document.body.classList.remove("modal-open");
  const button = document.getElementById("import-button");
  if (button) button.disabled = exportPending;
  const exportButton = document.getElementById("export-button");
  if (exportButton) exportButton.disabled = exportPending;
}

function renderImportReview(session) {
  const list = document.getElementById("import-items");
  list.innerHTML = session.items.map((device, index) => `
    <article class="import-item" data-import-index="${index}">
      <label class="import-item-title">
        <input type="checkbox" data-import-selected checked>
        <strong>${escapeHtml(device.name)}</strong>
      </label>
      <div class="import-meta">
        ID: ${escapeHtml(device.id)}
        ${device.shortened ? " · Name shortened" : ""}
      </div>
      <div class="form-grid">
        <label>IP address
          <input type="text" data-import-ip value="${escapeHtml(device.ip)}" required>
        </label>
        <label>Tuya version
          <select data-import-version required>
            <option value="">Select version</option>
            ${["3.3", "3.4", "3.5"].map(version =>
              `<option value="${version}"${device.version === version ? " selected" : ""}>${version}</option>`).join("")}
          </select>
        </label>
        <label>Matter type
          <select data-import-type required>
            ${Object.entries(typeNames).map(([value, label]) =>
              `<option value="${value}"${device.type === value ? " selected" : ""}>${label}</option>`).join("")}
          </select>
        </label>
      </div>
      <section class="import-rule-suggestions" aria-label="DP mappings">
        <strong>DP mappings</strong>
        ${device.rulePreview && !device.rulePreview.error
          ? renderMappingTable(device.rulePreview, device.resolvedMappings)
          : `<p>Manual configuration: ${escapeHtml(device.type)}, DPs ${escapeHtml(device.dpIds.join(", "))}</p>`}
        <small>Unmatched, ambiguous, or excess DPs are not configured. Confirm values before importing.</small>
      </section>
    </article>`).join("");
  list.querySelectorAll(".import-item").forEach(row => {
    const selected = row.querySelector("[data-import-selected]");
    const update = () => {
      row.querySelectorAll("[data-import-mapping]").forEach(input => { input.disabled = !selected.checked; });
      const ipInput = row.querySelector("[data-import-ip]");
      const versionInput = row.querySelector("[data-import-version]");
      const typeInput = row.querySelector("[data-import-type]");
      if (ipInput) ipInput.disabled = !selected.checked;
      if (versionInput) versionInput.disabled = !selected.checked;
      if (typeInput) typeInput.disabled = !selected.checked;
    };
    selected.addEventListener("change", () => {
      update();
      document.getElementById("import-submit").disabled =
        !list.querySelector("[data-import-selected]:checked");
    });
  });
  const submit = document.getElementById("import-submit");
  submit.disabled = session.items.length === 0;
  submit.hidden = session.items.length === 0;
  document.getElementById("import-status").textContent = session.items.length
    ? `${session.items.length} to review; ${session.skipped} skipped. Confirm IP, version and DP mappings.`
    : `No devices to import; ${session.skipped} skipped.`;
  if (!session.items.length) {
    document.querySelector("#import-modal .modal-footer [data-close-import]").textContent = "Close";
  }
  showImportMessages(session);
}

function updateImportNetworkField(event) {
  const row = event.target.closest(".import-item");
  const item = row && importSession?.items[Number(row.dataset.importIndex)];
  if (!item) return;
  if (event.target.matches("[data-import-ip]")) item.ip = event.target.value.trim();
  if (event.target.matches("[data-import-version]")) item.version = event.target.value;
  if (event.target.matches("[data-import-type]")) item.type = event.target.value;
}

async function startTinyTuyaImport(file) {
  if (importSession || exportPending) return;
  const session = { items: [], messages: [], skipped: 0, running: false };
  importSession = session;
  const modal = document.getElementById("import-modal");
  const status = document.getElementById("import-status");
  const submit = document.getElementById("import-submit");
  const trigger = document.getElementById("import-button");
  if (trigger) trigger.disabled = true;
  const exportButton = document.getElementById("export-button");
  if (exportButton) exportButton.disabled = true;
  document.getElementById("import-form").reset();
  document.getElementById("import-items").replaceChildren();
  document.getElementById("import-messages").replaceChildren();
  document.getElementById("import-details").hidden = true;
  modal.querySelectorAll("button").forEach(button => { button.disabled = false; });
  modal.querySelector(".modal-footer [data-close-import]").textContent = "Cancel";
  submit.hidden = false;
  submit.disabled = true;
  status.textContent = "Reading file...";
  modal.classList.add("open");
  modal.setAttribute("aria-hidden", "false");
  document.body.classList.add("modal-open");

  if (file.size > 5 * 1024 * 1024) {
    status.textContent = "The file exceeds the 5 MB limit.";
    return;
  }
  let entries;
  try {
    entries = JSON.parse(await file.text());
  } catch (_) {
    if (importSession === session) status.textContent = "Unable to read the JSON file.";
    return;
  }
  if (importSession !== session) return;
  if (!Array.isArray(entries)) {
    status.textContent = "The file must contain a device list.";
    return;
  }
  status.textContent = "Checking existing devices...";
  const loaded = await loadRealData();
  if (importSession !== session) return;
  if (!loaded) {
    status.textContent = "Unable to reach the bridge. No devices were imported.";
    return;
  }
  let mappingRules = null;
  try {
    mappingRules = await loadMappingRules();
  } catch (error) {
    if (importSession !== session) return;
    console.warn("Unable to load mapping rules", error);
    status.textContent = "Unable to load mapping rules. No devices were imported.";
    return;
  }
  if (importSession !== session) return;
  const plan = collectTinyTuyaDevices(entries, devices, mappingRules);
  plan.messages.unshift(...session.messages);
  session.items = plan.items;
  session.messages = plan.messages;
  session.skipped = plan.skipped;
  renderImportReview(session);
}

async function submitTinyTuyaImport(event) {
  event.preventDefault();
  const session = importSession;
  if (!session || session.running) return;
  const selected = [];
  for (const row of document.querySelectorAll("#import-items .import-item")) {
    if (!row.querySelector("[data-import-selected]").checked) continue;
    const item = session.items[Number(row.dataset.importIndex)];
    if (!item || !validImportIp(item.ip) || !importVersion(item.version)) {
      showToast("Enter a valid IP address and select the Tuya version for each device");
      return;
    }
    const mappings = Array.from(row.querySelectorAll("[data-import-mapping]"))
      .filter(input => input.checked)
      .map(input => item.resolvedMappings[Number(input.dataset.importMapping)]);
    if (item.resolvedMappings.length && (!mappings.some(mapping => mapping?.role === "onoff") ||
        mappings.some(mapping => !mapping) || mappings.length > 4 ||
        (mappings.some(mapping => mapping.role === "level") &&
         mappings.filter(mapping => mapping.role === "onoff").length !== 1))) {
      showToast("Select a switch for the mappings; brightness requires exactly one switch");
      return;
    }
    const typeInput = row.querySelector("[data-import-type]");
    const selectedType = typeInput?.value || item.type;
    const dpIds = item.resolvedMappings.length ? mappings.map(mapping => mapping.dp) : item.dpIds;
    let type = mappings.length
      ? mappings.some(mapping => mapping.role === "level")
        ? "dimmable"
        : selectedType
      : selectedType;
    if (mappings.length && !["onoff", "outlet", "dimmable"].includes(type)) {
      showToast("Mapped DPs support Light, Outlet, or Dimmable light");
      return;
    }
    if (mappings.length && mappings.some(mapping => mapping.role === "level") && type !== "dimmable") {
      showToast("Brightness mapping requires Dimmable light");
      return;
    }
    selected.push({ item, type, dpIds, mappings });
  }
  if (!selected.length) {
    showToast("Select at least one device");
    return;
  }
  session.running = true;
  const modal = document.getElementById("import-modal");
  modal.querySelectorAll("button, input, select").forEach(control => { control.disabled = true; });
  const status = document.getElementById("import-status");
  let imported = 0;
  let offline = 0;
  let skipped = session.skipped + session.items.length - selected.length;
  let failed = 0;
  for (let i = 0; i < selected.length; i++) {
    const { item, type, dpIds, mappings } = selected[i];
    status.textContent = `Importing ${i + 1} of ${selected.length}...`;
    let result;
    try {
      result = await postDevice({
        index: null, ip: item.ip, id: item.id, key: item.key, name: item.name,
        version: item.version, type, dpCount: dpIds.length, dpIds,
        ...(mappings.length ? { mappings } : {})
      });
    } catch (_) {
      failed++;
      session.messages.push(`${item.name}: unable to confirm the import; check the list.`);
      continue;
    }
    if (result.ok) {
      imported++;
      if (!result.connected) {
        offline++;
        session.messages.push(`${item.name}: saved offline; the bridge will retry the connection.`);
      }
    } else if (result.error === "duplicate_device") {
      skipped++;
      session.messages.push(`${item.name}: the ID already exists in the bridge.`);
    } else {
      failed++;
      const recoveryMessage = deviceChangeRecoveryMessage(result.error);
      if (recoveryMessage) {
        session.messages.push(`${item.name}: ${recoveryMessage}`);
        skipped += selected.length - i - 1;
        break;
      }
      session.messages.push(result.error === "capacity"
        ? `${item.name}: no space available in the bridge.`
        : `${item.name}: the bridge could not save the device.`);
    }
  }
  session.items.forEach(item => { item.key = ""; });
  session.items = [];
  document.getElementById("import-items").replaceChildren();
  const loaded = await loadRealData();
  if (!loaded) session.messages.push("Unable to update the bridge device list.");
  status.textContent = `Imported: ${imported} (${offline} offline). Skipped: ${skipped}. Unconfirmed or failed: ${failed}.`;
  showImportMessages(session);
  session.running = false;
  modal.querySelectorAll("[data-close-import]").forEach(button => { button.disabled = false; });
  modal.querySelector(".modal-footer [data-close-import]").textContent = "Close";
  document.getElementById("import-submit").hidden = true;
  if (loaded) renderAll();
}

async function openDeviceModal(index = null) {
  const device = index === null ? null : devices[index];
  if (index !== null && (!device || !Number.isInteger(device.index))) {
    showToast("Device not found");
    return;
  }
  const modal = document.getElementById("device-modal");
  const form = document.getElementById("device-form");
  form.reset();
  if (document.getElementById("device-dp-count")) {
    document.getElementById("device-dp-count").value = "1";
  }
  if (document.getElementById("device-dp-ids")) {
    document.getElementById("device-dp-ids").value = "";
  }
  document.getElementById("device-index").value = device ? String(device.index) : "";
  document.getElementById("modal-title").textContent = index === null ? "Add device" : "Edit device";

  if (index !== null) {
    document.getElementById("device-name").value = device.name;
    document.getElementById("device-ip").value = device.ip;
    document.getElementById("device-id").value = device.id;
    document.getElementById("device-key").value =
      device.key && device.key.startsWith("•") ? "" : (device.key || "");
    document.getElementById("device-version").value = device.version;
    document.getElementById("device-type").value = device.type;
    document.getElementById("device-dp-count").value =
      device.dpCount || 1;
    document.getElementById("device-dp-ids").value =
      Array.isArray(device.dpIds)
        ? device.dpIds.slice(0, device.dpCount || 1).join(",")
        : "";
  }

  for (const id of ["device-dp-count", "device-dp-ids"]) {
    document.getElementById(id).disabled = Boolean(device?.mappings);
  }
  renderDeviceMappingEditor(device);
  modal.classList.add("open");
  modal.setAttribute("aria-hidden", "false");
  document.body.classList.add("modal-open");
  return true;
}

function closeDeviceModal() {
  const modal = document.getElementById("device-modal");
  modal.classList.remove("open");
  modal.setAttribute("aria-hidden", "true");
  document.body.classList.remove("modal-open");
}

const pageRenderers = {
  dashboard: renderDashboard,
  devices: renderDevices,
  endpoints: renderEndpoints,
  network: renderNetwork,
  matter: renderMatter,
  diagnostics: renderDiagnostics,
  settings: renderSettings,
  firmware: renderFirmware
};

function renderAll() {
  Object.values(pageRenderers).forEach(render => render());
}

function refreshVisibleDiagnostics() {
  if (!diagnosticsActive()) return;
  refreshLiveLogs();
  refreshDebugSettings();
  refreshReconnectMode();
  refreshRuntimeStatus();
}

document.addEventListener("visibilitychange", () => {
  if (document.hidden) return;
  refreshSummary();
  refreshVisibleDiagnostics();
});

document.querySelectorAll(".nav-item").forEach(button => {
  button.addEventListener("click", () => {
    document.querySelectorAll(".nav-item").forEach(item => item.classList.remove("active"));
    button.classList.add("active");
    document.querySelectorAll(".page").forEach(page => page.classList.remove("active"));
    document.getElementById(`${button.dataset.page}-page`).classList.add("active");
    const navLabels = {
      dashboard: "Overview", devices: "Devices", endpoints: "Endpoints",
      network: "Network", matter: "Matter", diagnostics: "Diagnostics",
      settings: "Settings", firmware: "System"
    };
    document.getElementById("page-title").textContent =
      navLabels[button.dataset.page] || button.dataset.page;
    document.querySelector(".sidebar").classList.remove("open");
    if (button.dataset.page === "diagnostics") refreshVisibleDiagnostics();
  });
});

document.querySelectorAll("[data-close-modal]").forEach(element => {
  element.addEventListener("click", closeDeviceModal);
});

document.querySelectorAll("[data-close-import]").forEach(element => {
  element.addEventListener("click", closeImportModal);
});
document.getElementById("import-file").addEventListener("change", event => {
  const file = event.target.files[0];
  event.target.value = "";
  if (file) startTinyTuyaImport(file);
});
document.getElementById("import-items").addEventListener("input", updateImportNetworkField);
document.getElementById("import-items").addEventListener("change", updateImportNetworkField);
document.getElementById("import-form").addEventListener("submit", submitTinyTuyaImport);
document.getElementById("ota-overlay").addEventListener("cancel", event => event.preventDefault());

function collectEditableDeviceMappings() {
  const editor = document.getElementById("device-mapping-editor");
  if (!editor || editor.hidden || typeof editor.querySelectorAll !== "function") return null;
  const mappings = [];
  const dpIds = [];
  for (const row of editor.querySelectorAll("[data-edit-mapping]")) {
    if (!row.querySelector("[data-edit-mapping-enabled]").checked) continue;
    const dp = Number(row.querySelector("[data-edit-mapping-dp]").value);
    const role = row.querySelector("[data-edit-mapping-role]").value;
    let values;
    try {
      values = JSON.parse(row.querySelector("[data-edit-mapping-values]").value);
    } catch (_) {
      showToast("Enter valid JSON values for every enabled mapping");
      return false;
    }
    if (!Number.isInteger(dp) || dp < 1 || dp > 65535 || dpIds.includes(dp) ||
        !values || typeof values !== "object" || Array.isArray(values)) {
      showToast("Use distinct DP IDs between 1 and 65535");
      return false;
    }
    dpIds.push(dp);
    mappings.push({ dp, role, values });
  }
  if (!mappings.length) {
    showToast("Enable at least one DP mapping");
    return false;
  }
  if (!mappings.some(mapping => mapping.role === "onoff")) {
    showToast("Enable one on/off mapping");
    return false;
  }
  try {
    compileMappingRules({ schemaVersion: 1, rules: mappings.map((mapping, index) => ({
      id: `edit_${index}`, match: {}, role: mapping.role,
      target: ["onoff", "level"].includes(mapping.role) ? "matter" : "web",
      values: mapping.values
    })) });
  } catch (_) {
    showToast("Invalid mapping values");
    return false;
  }
  const switches = mappings.filter(mapping => mapping.role === "onoff").length;
  const levels = mappings.filter(mapping => mapping.role === "level").length;
  if (levels && switches !== 1) {
    showToast("Brightness requires exactly one on/off mapping");
    return false;
  }
  return { mappings, dpIds };
}

document.getElementById("device-form").addEventListener("submit", async event => {
  event.preventDefault();

  const indexValue = document.getElementById("device-index").value;
  let dpCount = Math.max(
    1,
    Math.min(4, Number(document.getElementById("device-dp-count").value) || 1)
  );
  const dpText = (document.getElementById("device-dp-ids").value || "").trim();
  let dpIds = dpText ? parseImportDps(dpText) : [];
  let mappings = [];
  const editedMappings = collectEditableDeviceMappings();
  if (editedMappings === false) return;
  if (editedMappings) {
    mappings = editedMappings.mappings;
    dpIds = editedMappings.dpIds;
    dpCount = dpIds.length;
  }
  if (!dpIds || dpIds.length > dpCount) {
    showToast("Use distinct DP IDs between 1 and 65535, up to the DP count");
    return;
  }
  while (dpIds.length < dpCount) {
    let candidate = dpIds.length + 1;
    while (dpIds.includes(candidate)) candidate++;
    dpIds.push(candidate);
  }
  const device = {
    index: indexValue === "" ? null : Number(indexValue),
    name: document.getElementById("device-name").value.trim(),
    ip: document.getElementById("device-ip").value.trim(),
    id: document.getElementById("device-id").value.trim(),
    key: document.getElementById("device-key").value.trim(),
    version: document.getElementById("device-version").value,
    type: document.getElementById("device-type").value,
    dpCount,
    dpIds
  };
  if (mappings.length) {
    const selectedType = document.getElementById("device-type").value;
    device.type = mappings.some(mapping => mapping.role === "level")
      ? "dimmable"
      : ["onoff", "outlet"].includes(selectedType) ? selectedType : "onoff";
    device.mappings = mappings;
  }
  if (device.index !== null && (!Number.isInteger(device.index) || device.index < 0)) {
    showToast("Device not found");
    return;
  }
  if (!device.name || truncateImportName(device.name) !== device.name) {
    showToast("The name must be between 1 and 31 bytes");
    return;
  }
  if (!validImportIp(device.ip)) {
    showToast("Enter a valid IPv4 address");
    return;
  }
  if (!importVersion(device.version)) {
    showToast("Select the Tuya version");
    return;
  }
  if (device.key && (device.key.length !== 16 || device.key.includes("\0"))) {
    showToast("The local key must be 16 bytes");
    return;
  }
  if (device.index === null && !device.key) {
    showToast("Enter the 16-byte local key");
    return;
  }

  const button = document.querySelector("#device-form button[type=submit]");
  button.disabled = true;
  let result;
  try {
    result = await postDevice(device);
  } catch (_) {
    showToast("Unable to confirm the save; check the list");
    return;
  } finally {
    button.disabled = false;
  }
  if (!result.ok) {
    const recoveryMessage = deviceChangeRecoveryMessage(result.error);
    if (recoveryMessage) {
      window.alert(recoveryMessage);
      return;
    }
    showToast(result.error === "duplicate_device"
      ? "A device with that ID already exists"
      : result.error === "capacity"
        ? "No space available in the bridge"
        : "Unable to save the device");
    return;
  }
  closeDeviceModal();
  if (await loadRealData()) {
    renderAll();
    showToast(!result.connected
      ? "Saved; device offline"
      : indexValue === "" ? "Device added" : "Device updated");
  } else {
    showToast("Saved, but unable to update the list");
  }
});

document.getElementById("menu-button").addEventListener("click", () => {
  document.querySelector(".sidebar").classList.toggle("open");
});

document.getElementById("sidebar-backdrop").addEventListener("click", () => {
  document.querySelector(".sidebar").classList.remove("open");
});

async function rebootDevice() {
  const button = document.getElementById("restart-button");
  if (button.disabled || maintenanceActive || bridgeActionPending) return;
  if (!window.confirm("Are you sure you want to reboot the bridge?")) return;
  const overlay = document.getElementById("ota-overlay");
  document.getElementById("ota-overlay-title").textContent = "Rebooting bridge";
  document.getElementById("ota-overlay-status").textContent = "Waiting for the bridge to restart...";
  try {
    overlay.showModal();
  } catch (error) {
    console.warn("Unable to display reboot dialog", error);
    showToast("Unable to start the reboot dialog. The bridge was not restarted.");
    return;
  }
  document.body.classList.add("ota-busy");
  maintenanceActive = true;
  bridgeActionPending = true;
  button.disabled = true;
  document.getElementById("reset-nvs-button").disabled = true;
  let navigating = false;
  try {
    const controller = new AbortController();
    const timeout = window.setTimeout(() => controller.abort(), 10000);
    try {
      const response = await apiFetch("/api/reboot", { method: "POST", signal: controller.signal });
      if (!response.ok) {
        showToast(response.status === 401
          ? "Session expired. Reload the page to sign in."
          : "Unable to confirm reboot. Check the bridge before retrying.");
        return;
      }
      if ((await response.json()).ok !== true) throw new Error("Invalid reboot response");
    } catch (error) {
      console.warn("Unable to confirm reboot", error);
      document.getElementById("ota-overlay-status").textContent =
        "Reboot could not be confirmed. Checking whether the bridge restarted...";
    } finally {
      window.clearTimeout(timeout);
    }
    if (await waitForOtaRestart()) {
      window.location.assign("/");
      navigating = true;
    } else {
      showToast("The bridge did not reconnect in time. Check it before retrying.");
    }
  } catch (error) {
    console.warn("Unable to check bridge restart", error);
    showToast("Unable to check the bridge restart. Check it before retrying.");
  } finally {
    if (!navigating) {
      overlay.close();
      document.body.classList.remove("ota-busy");
      maintenanceActive = false;
      bridgeActionPending = false;
      button.disabled = false;
      document.getElementById("reset-nvs-button").disabled = false;
    }
  }
}

async function resetNvs() {
  const button = document.getElementById("reset-nvs-button");
  if (button.disabled || maintenanceActive || bridgeActionPending) return;
  if (!window.confirm("Factory reset will erase NVS and factory data, including Wi-Fi, Matter, Tuya devices, the web account and HTTPS certificate. The bridge must be set up again. Continue?")) return;
  const overlay = document.getElementById("ota-overlay");
  const title = document.getElementById("ota-overlay-title");
  const status = document.getElementById("ota-overlay-status");
  title.textContent = "Factory reset";
  status.textContent = "Waiting for the bridge to disconnect...";
  try {
    overlay.showModal();
  } catch (error) {
    console.warn("Unable to display factory reset dialog", error);
    showToast("Unable to start the factory reset dialog. The bridge was not reset.");
    return;
  }
  document.body.classList.add("ota-busy");
  maintenanceActive = true;
  bridgeActionPending = true;
  button.disabled = true;
  document.getElementById("restart-button").disabled = true;
  let disconnected = false;
  let confirmed = false;
  try {
    const controller = new AbortController();
    const timeout = window.setTimeout(() => controller.abort(), 10000);
    try {
      const response = await apiFetch("/api/reset-nvs", { method: "POST", signal: controller.signal });
      if (!response.ok) {
        showToast(response.status === 401
          ? "Session expired. Reload the page to sign in."
          : "Unable to confirm factory reset. Check the bridge before retrying.");
        return;
      }
      if ((await response.json()).ok !== true) throw new Error("Invalid factory reset response");
      confirmed = true;
    } catch (error) {
      console.warn("Unable to confirm factory reset request", error);
      status.textContent = "Factory reset request could not be confirmed. Checking the bridge...";
    } finally {
      window.clearTimeout(timeout);
    }
    if (await waitForFactoryResetDisconnect()) {
      disconnected = true;
      document.getElementById("ota-overlay-spinner").hidden = true;
      document.getElementById("ota-overlay-hint").hidden = true;
      title.textContent = "Device may be decommissioned";
      status.textContent = confirmed
        ? "Factory reset was requested and the bridge no longer responds at this address. Reset completion cannot be verified while it is unreachable. Set it up again."
        : "The bridge no longer responds at this address, but the factory reset request was not confirmed. Check the device before retrying.";
    } else {
      showToast("The bridge did not disconnect in time. Factory reset could not be verified; check it before retrying.");
    }
  } catch (error) {
    console.warn("Unable to check factory reset", error);
    showToast("Unable to check factory reset. Check the bridge before retrying.");
  } finally {
    if (!disconnected) {
      overlay.close();
      document.body.classList.remove("ota-busy");
      maintenanceActive = false;
      bridgeActionPending = false;
      button.disabled = false;
      document.getElementById("restart-button").disabled = false;
    }
  }
}

document.getElementById("logout-button").addEventListener("click", async () => {
  try {
    const response = await apiFetch("/api/auth/logout", { method: "POST" });
    if (!response.ok) throw new Error("Unable to sign out");
    window.location.assign("/auth");
  } catch (error) {
    console.warn("Unable to sign out", error);
    showToast("Unable to sign out");
  }
});

loadRealData().finally(() => {
  renderAll();
  if (summaryTimer) window.clearInterval(summaryTimer);
  summaryTimer = window.setInterval(refreshSummary, 2000);
});
