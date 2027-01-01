const test = require("node:test");
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const vm = require("node:vm");
const categoryMappings = JSON.parse(fs.readFileSync(path.join(__dirname, "..", "profiles", "categories.json"), "utf8"))
  .map(({ categoryCode, janusProfiles = [] }) => ({ categoryCode, janusProfiles }));
const mappingRulesDocument = JSON.parse(fs.readFileSync(path.join(__dirname, "..", "profiles", "mapping_rules.json"), "utf8"));

function loadApp(documentOverrides = {}) {
  const element = { addEventListener() {}, classList: { add() {}, remove() {} } };
  const pageEvents = {};
  const context = vm.createContext({
    document: {
      querySelectorAll: () => [],
      getElementById: () => element,
      addEventListener() {},
      ...documentOverrides
    },
    window: { setTimeout() {}, addEventListener: (name, callback) => { pageEvents[name] = callback; } },
    TextEncoder,
    fetch: () => new Promise(() => {}),
    console
  });
  context.pageEvents = pageEvents;
  vm.runInContext(fs.readFileSync(path.join(__dirname, "..", "web", "app.js"), "utf8"), context);
  return context;
}

test("page presence uses separate ordered heartbeats and a close notification", () => {
  const context = loadApp();
  const requests = [];
  let interval;
  context.window.crypto = { randomUUID: () => "aaaaaaaa-aaaa-aaaa-aaaa-aaaaaaaaaaaa" };
  context.window.setInterval = callback => { interval = callback; return 1; };
  context.window.clearInterval = () => {};
  context.fetch = async (url, options) => {
    requests.push({ url, options });
    return { ok: true };
  };
  context.pageEvents.pageshow();
  interval();
  context.pageEvents.pagehide();
  context.pageEvents.pageshow();
  const bodies = requests.map(request => JSON.parse(request.options.body));
  assert.deepEqual(bodies.map(body => [body.open, body.sequence]),
    [[true, 1], [true, 2], [false, 3], [true, 4]]);
  assert.ok(bodies.every(body => body.id === "a".repeat(32)));
  assert.equal(requests[2].options.keepalive, true);
  assert.ok(requests.every(request => request.url === "/api/auth/presence" &&
    request.options.headers["X-Bridge-Request"] === "1"));
});

test("authenticated API requests include the CSRF header and redirect on expiration", async () => {
  const context = loadApp();
  let request;
  let redirect;
  context.window.location = { assign: url => { redirect = url; } };
  context.fetch = async (url, options) => {
    request = { url, options };
    return { status: 401, ok: false };
  };
  await vm.runInContext(`apiFetch("/api/devices", {
    method: "POST", headers: { "Content-Type": "application/json" }, body: "{}"
  })`, context);
  assert.equal(request.url, "/api/devices");
  assert.equal(request.options.headers["X-Bridge-Request"], "1");
  assert.equal(request.options.headers["Content-Type"], "application/json");
  assert.equal(redirect, "/auth");
});

test("profile settings display reported values and send explicit choices", async () => {
  let handler;
  const select = { value: "memory" };
  const button = {
    dataset: { applySetting: "relayStatus", settingDevice: "0", bridgeIndex: "4", deviceId: "switch" },
    addEventListener: (event, fn) => { handler = fn; }
  };
  const context = loadApp({
    querySelectorAll: selector => selector === "[data-apply-setting]" ? [button] : [],
    querySelector: () => select
  });
  context.device = { index: 4, name: "Switch", ip: "192.0.2.1", id: "switch",
    type: "onoff", connected: true, relayStatus: { command: true, value: "off" },
    lightMode: { command: true, value: null } };
  const html = vm.runInContext("deviceCard(device, 0)", context);
  assert.match(html, /Power restoration/);
  assert.match(html, /Reported: <strong>Off<\/strong>/);
  assert.match(html, /Indicator light/);
  assert.match(html, /Reported: <strong>Unknown<\/strong>/);
  assert.match(html, /<option value="pos">Inverse relay<\/option>/);
  vm.runInContext("devices = [device]; bindDeviceActions()", context);
  let request;
  context.fetch = async (url, options) => {
    request = { url, body: JSON.parse(options.body) };
    return { ok: true };
  };
  context.loadRealData = async () => true;
  context.renderAll = () => {};
  for (const [value, label] of [["off", "Off"], ["on", "On"], ["memory", "Previous state"]]) {
    context.device.relayStatus.value = value;
    const card = vm.runInContext("deviceCard(device, 0)", context);
    assert.ok(card.includes(`Reported: <strong>${label}</strong>`));
    assert.ok(card.includes(`<option value="${value}">${label}</option>`));
    select.value = value;
    await handler();
    assert.deepEqual(request, { url: "/api/devices/4/settings",
      body: { id: "switch", setting: "relayStatus", value } });
  }
});

test("pending profile setting survives a card refresh", () => {
  let onChange;
  const select = {
    dataset: { setting: "lightMode", settingDevice: "0", bridgeIndex: "3", deviceId: "switch" },
    value: "pos",
    addEventListener: (event, fn) => { onChange = fn; }
  };
  const context = loadApp({
    querySelectorAll: selector => selector === "[data-setting]" ? [select] : []
  });
  context.device = { index: 3, name: "Switch", ip: "192.0.2.1", id: "switch",
    type: "onoff", connected: true, lightMode: { command: true, value: "relay" } };
  vm.runInContext("devices = [device]; bindDeviceActions()", context);
  onChange();
  const html = vm.runInContext("deviceCard(device, 0)", context);
  assert.match(html, /value="pos" selected/);
  assert.match(html, /Reported: <strong>Follows relay<\/strong>/);
});

test("firmware version from status is displayed safely beside Janus", async () => {
  const version = { textContent: "" };
  const element = { addEventListener() {}, classList: { add() {}, remove() {} } };
  const context = loadApp({
    getElementById: id => id === "firmware-version" ? version : element
  });
  context.fetch = async url => url === "/api/status"
    ? { ok: true, json: async () => ({ firmwareVersion: "1.2.3<test>" }) }
    : { ok: true, json: async () => ({ devices: [] }) };
  assert.equal(await vm.runInContext("loadRealData()", context), true);
  assert.equal(version.textContent, " v1.2.3<test>");
  vm.runInContext("updateSystemStatus({})", context);
  assert.equal(version.textContent, "");
});

test("sign out posts to the protected endpoint and returns to sign in", async () => {
  let handler;
  const element = { addEventListener() {}, classList: { add() {}, remove() {} } };
  const context = loadApp({
    getElementById: id => id === "logout-button"
      ? { addEventListener: (_event, callback) => { handler = callback; } }
      : element
  });
  let request;
  let redirect;
  context.window.location = { assign: url => { redirect = url; } };
  context.fetch = async (url, options) => {
    request = { url, options };
    return { status: 200, ok: true };
  };
  await handler();
  assert.equal(request.url, "/api/auth/logout");
  assert.equal(request.options.method, "POST");
  assert.equal(request.options.headers["X-Bridge-Request"], "1");
  assert.equal(redirect, "/auth");
});

function loadReboot() {
  const button = { disabled: false };
  const reset = { disabled: false };
  const toast = { textContent: "", classList: { add() {}, remove() {} } };
  const overlay = { open: false, addEventListener() {},
    showModal() { this.open = true; }, close() { this.open = false; } };
  const title = { textContent: "" };
  const status = { textContent: "" };
  const spinner = { hidden: false };
  const hint = { hidden: false };
  const body = { classList: {
    busy: false, add() { this.busy = true; }, remove() { this.busy = false; }
  } };
  const element = { addEventListener() {}, classList: { add() {}, remove() {} } };
  const elements = { "restart-button": button, "reset-nvs-button": reset, toast,
    "ota-overlay": overlay, "ota-overlay-title": title, "ota-overlay-status": status,
    "ota-overlay-spinner": spinner, "ota-overlay-hint": hint };
  const context = loadApp({ getElementById: id => elements[id] || element, body });
  context.AbortController = AbortController;
  context.window.clearTimeout = () => {};
  return { context, button, reset, toast, overlay, title, status, spinner, hint, body };
}

test("reboot requires confirmation and waits with a spinner until the bridge returns", async () => {
  const { context, button, reset, overlay, title, status, body } = loadReboot();
  let confirmed = false;
  let message;
  let resolveResponse;
  let resolveRestart;
  let destination;
  context.window.location = { assign: url => { destination = url; } };
  const requests = [];
  context.window.confirm = text => { message = text; return confirmed; };
  context.waitForOtaRestart = () => new Promise(resolve => { resolveRestart = resolve; });
  context.fetch = (url, options) => {
    requests.push({ url, options });
    return new Promise(resolve => { resolveResponse = resolve; });
  };
  await vm.runInContext("rebootDevice()", context);
  assert.match(message, /sure.*reboot/i);
  assert.equal(requests.length, 0);
  assert.equal(button.disabled, false);

  confirmed = true;
  const pending = vm.runInContext("rebootDevice()", context);
  assert.equal(button.disabled, true);
  assert.equal(reset.disabled, true);
  assert.equal(overlay.open, true);
  assert.equal(body.classList.busy, true);
  assert.equal(title.textContent, "Rebooting bridge");
  assert.match(status.textContent, /waiting.*restart/i);
  await vm.runInContext("rebootDevice()", context);
  assert.equal(requests.length, 1);
  assert.equal(requests[0].url, "/api/reboot");
  assert.equal(requests[0].options.method, "POST");
  assert.equal(requests[0].options.headers["X-Bridge-Request"], "1");
  resolveResponse({ ok: true, json: async () => ({ ok: true }) });
  await new Promise(setImmediate);
  assert.equal(destination, undefined);
  resolveRestart(true);
  await pending;
  assert.equal(destination, "/");
  assert.equal(overlay.open, true);
  assert.equal(button.disabled, true);
});

test("reboot reports an unconfirmed request and allows retry", async () => {
  const { context, button, reset, toast, overlay, body } = loadReboot();
  context.window.confirm = () => true;
  context.fetch = async () => ({ ok: false });
  await vm.runInContext("rebootDevice()", context);
  assert.match(toast.textContent, /Unable to confirm reboot/);
  assert.equal(button.disabled, false);
  assert.equal(reset.disabled, false);
  assert.equal(overlay.open, false);
  assert.equal(body.classList.busy, false);
});

test("reboot checks for a restart after a lost response and reports a timeout", async () => {
  const { context, button, toast, overlay, status } = loadReboot();
  context.window.confirm = () => true;
  context.window.location = { assign: () => assert.fail("must not navigate") };
  let posts = 0;
  context.fetch = async () => { posts++; throw new Error("connection lost"); };
  context.waitForOtaRestart = async () => false;
  await vm.runInContext("rebootDevice()", context);
  assert.equal(posts, 1);
  assert.match(status.textContent, /could not be confirmed/i);
  assert.match(toast.textContent, /did not reconnect in time/i);
  assert.equal(overlay.open, false);
  assert.equal(button.disabled, false);
});

test("reboot checks for a restart if the request times out", async () => {
  const { context, overlay } = loadReboot();
  let expire;
  let destination;
  context.window.confirm = () => true;
  context.window.location = { assign: url => { destination = url; } };
  context.window.setTimeout = callback => { expire = callback; return 1; };
  context.waitForOtaRestart = async () => true;
  context.fetch = (_url, options) => new Promise((_resolve, reject) => {
    options.signal.addEventListener("abort", () => reject(new Error("request timed out")));
  });
  const pending = vm.runInContext("rebootDevice()", context);
  expire();
  await pending;
  assert.equal(destination, "/");
  assert.equal(overlay.open, true);
});

test("reboot does not send a request if the dialog cannot open", async () => {
  const { context, toast, overlay } = loadReboot();
  context.window.confirm = () => true;
  overlay.showModal = () => { throw new Error("dialog unavailable"); };
  context.fetch = () => assert.fail("must not send a reboot request");
  await vm.runInContext("rebootDevice()", context);
  assert.match(toast.textContent, /not restarted/i);
});

test("NVS reset warns of data loss and requires confirmation", async () => {
  const { context, reset, button: reboot, overlay, title, status, spinner, hint, body } = loadReboot();
  let confirmed = false;
  let message;
  let resolveResponse;
  let resolveDisconnect;
  const requests = [];
  context.window.confirm = text => { message = text; return confirmed; };
  context.waitForFactoryResetDisconnect = () => new Promise(resolve => { resolveDisconnect = resolve; });
  context.fetch = (url, options) => {
    requests.push({ url, options });
    return new Promise(resolve => { resolveResponse = resolve; });
  };
  await vm.runInContext("resetNvs()", context);
  assert.match(message, /erase NVS and factory data/i);
  assert.match(message, /Wi-Fi, Matter, Tuya devices, the web account and HTTPS certificate/i);
  assert.equal(requests.length, 0);
  assert.equal(reset.disabled, false);

  confirmed = true;
  const pending = vm.runInContext("resetNvs()", context);
  assert.equal(reset.disabled, true);
  assert.equal(reboot.disabled, true);
  assert.equal(overlay.open, true);
  assert.equal(body.classList.busy, true);
  assert.match(status.textContent, /waiting.*disconnect/i);
  await vm.runInContext("resetNvs(); rebootDevice()", context);
  await vm.runInContext("uploadFirmware({ preventDefault() {} })", context);
  assert.equal(requests.length, 1);
  assert.equal(requests[0].url, "/api/reset-nvs");
  assert.equal(requests[0].options.method, "POST");
  assert.equal(requests[0].options.headers["X-Bridge-Request"], "1");
  resolveResponse({ ok: true, json: async () => ({ ok: true }) });
  await new Promise(setImmediate);
  assert.equal(spinner.hidden, false);
  resolveDisconnect(true);
  await pending;
  assert.equal(overlay.open, true);
  assert.equal(spinner.hidden, true);
  assert.equal(hint.hidden, true);
  assert.match(title.textContent, /decommissioned/i);
  assert.match(status.textContent, /no longer responds.*cannot be verified/i);
});

test("an unconfirmed NVS reset reports the error and permits retry", async () => {
  const { context, reset, button: reboot, toast, overlay } = loadReboot();
  context.window.confirm = () => true;
  context.fetch = async () => ({ ok: false });
  await vm.runInContext("resetNvs()", context);
  assert.match(toast.textContent, /Unable to confirm factory reset/);
  assert.equal(reset.disabled, false);
  assert.equal(reboot.disabled, false);
  assert.equal(overlay.open, false);
});

test("factory reset reports an unconfirmed request when the bridge disconnects", async () => {
  const { context, status, spinner } = loadReboot();
  context.window.confirm = () => true;
  context.fetch = async () => { throw new Error("response lost"); };
  context.waitForFactoryResetDisconnect = async () => true;
  await vm.runInContext("resetNvs()", context);
  assert.equal(spinner.hidden, true);
  assert.match(status.textContent, /request was not confirmed/i);
});

test("factory reset reports when the bridge remains reachable", async () => {
  const { context, reset, toast, overlay } = loadReboot();
  context.window.confirm = () => true;
  context.fetch = async () => ({ ok: true, json: async () => ({ ok: true }) });
  context.waitForFactoryResetDisconnect = async () => false;
  await vm.runInContext("resetNvs()", context);
  assert.match(toast.textContent, /did not disconnect.*could not be verified/i);
  assert.equal(overlay.open, false);
  assert.equal(reset.disabled, false);
});

test("factory reset requires consecutive failed probes and treats HTTP errors as reachable", async () => {
  const { context } = loadReboot();
  let now = 0;
  context.performance = { now: () => now };
  context.otaDelay = async ms => { now += ms; };
  let calls = 0;
  context.fetch = async () => {
    calls++;
    if (calls === 2) return { status: 401 };
    throw new Error("unreachable");
  };
  assert.equal(await vm.runInContext("waitForFactoryResetDisconnect()", context), true);
  assert.equal(calls, 4);
  now = 0;
  context.fetch = async () => ({ status: 500 });
  assert.equal(await vm.runInContext("waitForFactoryResetDisconnect()", context), false);
  assert.equal(now, 120000);
});

test("sign-in and recovery have separate pages with navigation between them", () => {
  const login = fs.readFileSync(path.join(__dirname, "..", "web", "auth.html"), "utf8");
  const recovery = fs.readFileSync(path.join(__dirname, "..", "web", "recovery.html"), "utf8");
  assert.match(login, /<form id="login" method="post" action="\/api\/auth\/login">/);
  assert.doesNotMatch(login, /<form id="setup"/);
  assert.match(login, /href="\/recovery"/);
  assert.match(recovery, /<form id="setup" method="post" action="\/api\/auth\/setup">/);
  assert.doesNotMatch(recovery, /<form id="login"/);
  assert.match(recovery, /href="\/auth"/);
  for (const html of [login, recovery]) assert.match(html, /<script src="\/auth\.js"><\/script>/);
});

test("account setup submits the OLED code and matching password", async () => {
  const forms = {};
  const message = { textContent: "" };
  let handler;
  for (const id of ["setup"]) {
    forms[id] = {
      id, values: {}, button: { disabled: false },
      addEventListener: (_event, callback) => { handler = callback; },
      querySelector() { return this.button; },
      reset() { this.resetCalled = true; }
    };
  }
  const requests = [];
  let redirect;
  const context = vm.createContext({
    document: { getElementById: id => id === "message" ? message : forms[id] },
    FormData: class { constructor(form) { this.values = form.values; } get(name) { return this.values[name]; } },
    fetch: async (url, options) => {
      requests.push({ url, options });
      return { ok: true, json: async () => ({ ok: true }) };
    },
    window: { location: { assign: url => {
      assert.equal(forms.setup.resetCalled, undefined);
      assert.equal(forms.setup.values.password, "example-password-1");
      redirect = url;
    } } }
  });
  vm.runInContext(fs.readFileSync(path.join(__dirname, "..", "web", "auth.js"), "utf8"), context);
  forms.setup.values = { username: "admin", password: "example-password-1", confirm: "different", code: "12345678" };
  handler({ preventDefault() {} });
  assert.equal(requests.length, 0);
  assert.equal(message.textContent, "Passwords do not match.");
  forms.setup.values.confirm = forms.setup.values.password;
  handler({ preventDefault() {} });
  await new Promise(setImmediate);
  assert.equal(requests[0].url, "/api/auth/setup");
  assert.equal(requests[0].options.headers["X-Bridge-Request"], "1");
  assert.equal(requests[0].options.headers["Content-Type"], "application/json");
  assert.deepEqual(JSON.parse(requests[0].options.body), {
    username: "admin", password: "example-password-1", code: "12345678"
  });
  assert.equal(redirect, "/auth#account-created");
  assert.equal(forms.setup.resetCalled, undefined);
});

test("sign-in page submits credentials and redirects after success", async () => {
  let handler;
  const form = {
    id: "login", values: { username: "admin", password: "example-password-1" },
    button: { disabled: false }, addEventListener: (_event, callback) => { handler = callback; },
    querySelector() { return this.button; }, reset() { this.resetCalled = true; }
  };
  let request;
  let redirect;
  const context = vm.createContext({
    document: { getElementById: id => id === "login" ? form : id === "message" ? { textContent: "" } : null },
    FormData: class { constructor(f) { this.values = f.values; } get(name) { return this.values[name]; } },
    fetch: async (url, options) => {
      request = { url, options };
      return { ok: true, json: async () => ({ ok: true }) };
    },
    window: { location: { assign: url => {
      assert.equal(form.resetCalled, undefined);
      assert.equal(form.values.password, "example-password-1");
      redirect = url;
    } } }
  });
  vm.runInContext(fs.readFileSync(path.join(__dirname, "..", "web", "auth.js"), "utf8"), context);
  handler({ preventDefault() {} });
  await new Promise(setImmediate);
  assert.equal(request.url, "/api/auth/login");
  assert.equal(request.options.headers["X-Bridge-Request"], "1");
  assert.deepEqual(JSON.parse(request.options.body), form.values);
  assert.equal(redirect, "/");
});

test("sign-in page confirms successful account creation", () => {
  const form = { id: "login", addEventListener() {} };
  const message = { textContent: "" };
  const context = vm.createContext({
    document: { getElementById: id => id === "login" ? form : id === "message" ? message : null },
    window: { location: { hash: "#account-created" } }
  });
  vm.runInContext(fs.readFileSync(path.join(__dirname, "..", "web", "auth.js"), "utf8"), context);
  assert.equal(message.textContent, "Account saved. Sign in with your new credentials.");
});

test("failed sign-in keeps the form and does not navigate", async () => {
  let handler;
  const message = { textContent: "" };
  const form = {
    id: "login", values: { username: "admin", password: "example-password-1" },
    button: { disabled: false }, addEventListener: (_event, callback) => { handler = callback; },
    querySelector() { return this.button; }, reset() { this.resetCalled = true; }
  };
  let redirect;
  const context = vm.createContext({
    document: { getElementById: id => id === "login" ? form : id === "message" ? message : null },
    FormData: class { constructor(f) { this.values = f.values; } get(name) { return this.values[name]; } },
    fetch: async () => ({ ok: false, json: async () => ({ error: "invalid_credentials" }) }),
    window: { location: { assign: url => { redirect = url; } } }
  });
  vm.runInContext(fs.readFileSync(path.join(__dirname, "..", "web", "auth.js"), "utf8"), context);
  handler({ preventDefault() {} });
  await new Promise(setImmediate);
  assert.equal(redirect, undefined);
  assert.equal(form.resetCalled, undefined);
  assert.equal(form.button.disabled, false);
  assert.equal(message.textContent, "Invalid username or password.");
});

function loadOta() {
  const status = { textContent: "" };
  const input = { disabled: true, files: [] };
  const button = { disabled: true };
  const overlay = {
    open: false, addEventListener(event, handler) { if (event === "cancel") this.cancel = handler; },
    showModal() { this.open = true; }, close() { this.open = false; }
  };
  const overlayStatus = { textContent: "" };
  const body = { classList: {
    busy: false, add(name) { if (name === "ota-busy") this.busy = true; },
    remove(name) { if (name === "ota-busy") this.busy = false; }
  } };
  const element = { addEventListener() {}, classList: { add() {}, remove() {} } };
  const elements = { "ota-status": status, "ota-file": input, "ota-submit": button,
    "ota-overlay": overlay, "ota-overlay-status": overlayStatus };
  const context = loadApp({ getElementById: id => elements[id] || element, body });
  context.window.confirm = () => true;
  return { context, status, input, button, overlay, overlayStatus, body };
}

test("System navigation opens a separate page and preserves the OTA form on refresh", async () => {
  const html = fs.readFileSync(path.join(__dirname, "..", "web", "index.html"), "utf8");
  assert.match(html, /data-page="firmware"/);
  assert.match(html, /id="firmware-page" class="page"/);

  const classes = () => ({
    active: false,
    add(name) { if (name === "active") this.active = true; },
    remove(name) { if (name === "active") this.active = false; }
  });
  let navigate;
  const nav = {
    dataset: { page: "firmware" }, textContent: "system_update_alt System", classList: classes(),
    addEventListener: (_event, handler) => { navigate = handler; }
  };
  const firmwarePage = { innerHTML: "", classList: classes() };
  const diagnosticsPage = { innerHTML: "", classList: classes() };
  const title = { textContent: "" };
  const form = { addEventListener() {} };
  const input = { disabled: true, files: [], addEventListener() {} };
  const button = { disabled: true };
  const rebootButton = { addEventListener(event, handler) {
    if (event === "click") this.handler = handler;
  } };
  const resetButton = { addEventListener(event, handler) {
    if (event === "click") this.handler = handler;
  } };
  const status = { textContent: "" };
  const element = { addEventListener() {}, classList: classes() };
  const context = loadApp({
    querySelectorAll: selector => selector === ".nav-item" ? [nav]
      : selector === ".page" ? [diagnosticsPage, firmwarePage] : [],
    querySelector: () => element,
    getElementById: id => ({
      "firmware-page": firmwarePage, "diagnostics-page": diagnosticsPage,
      "page-title": title, "ota-form": firmwarePage.innerHTML ? form : null,
      "ota-file": input, "ota-submit": button, "ota-status": status, "restart-button": rebootButton,
      "reset-nvs-button": resetButton,
      "log-list": diagnosticsPage.innerHTML ? element : null
    })[id] ?? (id === "ota-form" || id === "log-list" ? null : element)
  });
  context.window.setInterval = () => 1;
  context.fetch = url => url === "/api/ota"
    ? Promise.resolve({ ok: true, json: async () => ({ maxBytes: 4096 }) })
    : new Promise(() => {});

  vm.runInContext("renderDiagnostics(); renderFirmware()", context);
  await new Promise(setImmediate);
  assert.doesNotMatch(diagnosticsPage.innerHTML, /Firmware update|ota-form/);
  assert.match(firmwarePage.innerHTML, /Firmware update/);
  assert.match(firmwarePage.innerHTML, /<h2>Bridge device<\/h2>[\s\S]*id="restart-button" class="primary-button"/);
  assert.match(firmwarePage.innerHTML, /id="reset-nvs-button" class="primary-button">Factory reset/);
  assert.equal(typeof rebootButton.handler, "function");
  assert.equal(typeof resetButton.handler, "function");
  assert.equal(input.disabled, false);
  navigate();
  assert.equal(firmwarePage.classList.active, true);
  assert.equal(diagnosticsPage.classList.active, false);
  assert.equal(title.textContent, "System");

  input.files = [{ name: "update.bin", size: 1024 }];
  status.textContent = "Upload in progress";
  vm.runInContext("renderFirmware()", context);
  assert.equal(input.files[0].name, "update.bin");
  assert.equal(status.textContent, "Upload in progress");
});

test("OTA upload sends the selected firmware with authorization headers", async () => {
  const { context, status, input, button, overlay, overlayStatus, body } = loadOta();
  let destination;
  context.window.location = { assign: url => { destination = url; } };
  context.waitForOtaRestart = async () => true;
  const requests = [];
  context.fetch = async (url, options) => {
    requests.push({ url, options });
    return url === "/api/ota" && options.method === "POST"
      ? { ok: true, json: async () => ({ ok: true, restarting: true }) }
      : { ok: true, json: async () => ({ maxBytes: 4096 }) };
  };
  await vm.runInContext("prepareOta()", context);
  assert.equal(input.disabled, false);
  const file = { name: "firmware.bin", size: 1024 };
  input.files = [file];
  let confirmation;
  context.window.confirm = message => { confirmation = message; return true; };
  await vm.runInContext("uploadFirmware({ preventDefault() {} })", context);
  assert.match(confirmation, /erase saved devices even after rollback/i);
  assert.equal(requests[1].url, "/api/ota");
  assert.equal(requests[1].options.method, "POST");
  assert.equal(requests[1].options.headers["Content-Type"], "application/octet-stream");
  assert.equal(requests[1].options.headers["X-Bridge-Request"], "1");
  assert.equal(requests[1].options.body, file);
  assert.match(status.textContent, /accepted.*restart/i);
  assert.equal(input.disabled, true);
  assert.equal(button.disabled, true);
  assert.equal(overlay.open, true);
  assert.equal(body.classList.busy, true);
  assert.match(overlayStatus.textContent, /restart/);
  assert.equal(destination, "/");
});

test("OTA modal blocks during upload and closes on rejection", async () => {
  const { context, status, input, button, overlay, body } = loadOta();
  const html = fs.readFileSync(path.join(__dirname, "..", "web", "index.html"), "utf8");
  assert.match(html, /<dialog id="ota-overlay"/);
  let cancelled = false;
  overlay.cancel({ preventDefault() { cancelled = true; } });
  assert.equal(cancelled, true);
  let finish;
  context.fetch = async (_url, options) => options.method === "POST"
    ? new Promise(resolve => { finish = resolve; })
    : { ok: true, json: async () => ({ maxBytes: 4096 }) };
  await vm.runInContext("prepareOta()", context);
  input.files = [{ name: "firmware.bin", size: 1024 }];
  const uploading = vm.runInContext("uploadFirmware({ preventDefault() {} })", context);
  assert.equal(overlay.open, true);
  assert.equal(body.classList.busy, true);
  assert.equal(input.disabled, true);
  finish({ ok: false, json: async () => ({ error: "invalid_image" }) });
  await uploading;
  assert.equal(overlay.open, false);
  assert.equal(body.classList.busy, false);
  assert.equal(button.disabled, false);
  assert.match(status.textContent, /validation failed/i);
});

test("OTA checks for a restart when the upload response is lost", async () => {
  const { context, input, overlay } = loadOta();
  let destination;
  let checks = 0;
  context.window.location = { assign: url => { destination = url; } };
  context.waitForOtaRestart = async () => { checks++; return true; };
  context.fetch = async (_url, options) => {
    if (options.method === "POST") throw new Error("response lost");
    return { ok: true, json: async () => ({ maxBytes: 4096 }) };
  };
  await vm.runInContext("prepareOta()", context);
  input.files = [{ name: "firmware.bin", size: 1024 }];
  await vm.runInContext("uploadFirmware({ preventDefault() {} })", context);
  assert.equal(checks, 1);
  assert.equal(destination, "/");
  assert.equal(overlay.open, true);
});

test("OTA waits for the restarted bridge and does not redirect on old responses", async () => {
  const { context } = loadOta();
  let now = 0;
  context.performance = { now: () => now };
  context.AbortController = AbortController;
  context.window.setTimeout = () => 1;
  context.window.clearTimeout = () => {};
  context.otaDelay = async ms => { now += ms; };
  let calls = 0;
  context.fetch = async () => {
    calls++;
    if (calls === 1) return { status: 200 };
    if (calls === 2) throw new Error("restarting");
    return { status: 401 };
  };
  assert.equal(await vm.runInContext("waitForOtaRestart()", context), true);
  assert.equal(calls, 3);
  now = 0;
  context.fetch = async () => ({ status: 200 });
  assert.equal(await vm.runInContext("waitForOtaRestart()", context), false);
  assert.equal(now, 120000);
});

test("OTA timeout releases the modal without retrying the upload", async () => {
  const { context, status, input, overlay, body } = loadOta();
  let posts = 0;
  context.window.location = { assign: () => assert.fail("must not navigate") };
  context.waitForOtaRestart = async () => false;
  context.fetch = async (_url, options) => {
    if (options.method === "POST") {
      posts++;
      return { ok: true, json: async () => ({ ok: true, restarting: true }) };
    }
    return { ok: true, json: async () => ({ maxBytes: 4096 }) };
  };
  await vm.runInContext("prepareOta()", context);
  input.files = [{ name: "firmware.bin", size: 1024 }];
  await vm.runInContext("uploadFirmware({ preventDefault() {} })", context);
  assert.equal(posts, 1);
  assert.equal(overlay.open, false);
  assert.equal(body.classList.busy, false);
  assert.match(status.textContent, /did not reconnect.*check it before retrying/i);
});

test("OTA reports missing rollback bootloader and does not enable upload", async () => {
  const { context, status, input, button } = loadOta();
  context.fetch = async () => ({ ok: false, json: async () => ({ error: "bootloader_update_required" }) });
  await vm.runInContext("prepareOta()", context);
  assert.match(status.textContent, /bootloader over USB/i);
  assert.equal(input.disabled, true);
  assert.equal(button.disabled, true);
});

test("OTA rejects oversized files and reports interrupted or rejected updates", async () => {
  const { context, status, input, button } = loadOta();
  let requests = 0;
  context.fetch = async (_url, options) => {
    ++requests;
    if (options.method !== "POST") return { ok: true, json: async () => ({ maxBytes: 4096 }) };
    return { ok: false, json: async () => ({ error: "invalid_image" }) };
  };
  await vm.runInContext("prepareOta()", context);
  input.files = [{ name: "large.bin", size: 4097 }];
  await vm.runInContext("uploadFirmware({ preventDefault() {} })", context);
  assert.equal(requests, 1);
  assert.match(status.textContent, /within the maximum size/);
  input.files = [{ name: "firmware.bin", size: 1024 }];
  await vm.runInContext("uploadFirmware({ preventDefault() {} })", context);
  assert.match(status.textContent, /validation failed/i);
  assert.equal(input.disabled, false);
  assert.equal(button.disabled, false);
  context.fetch = async () => { throw new Error("offline"); };
  context.waitForOtaRestart = async () => false;
  await vm.runInContext("uploadFirmware({ preventDefault() {} })", context);
  assert.match(status.textContent, /could not be confirmed/i);
  assert.equal(input.disabled, false);
});

test("power state distinguishes on, off, unknown and disconnected", () => {
  const context = loadApp();
  for (const [device, expected] of [
    [{ connected: 1, sessionReady: true, powerState: true }, "On"],
    [{ connected: 1, sessionReady: true, powerState: false }, "Off"],
    [{ connected: 1, sessionReady: true, powerState: null }, "Unknown"],
    [{ connected: 1, sessionReady: false, powerState: true }, "Unknown"],
    [{ connected: 0, powerState: true }, "Disconnected"]
  ]) {
    context.device = device;
    assert.equal(vm.runInContext("powerStateText(device)", context), expected);
  }
});

test("device card meta row stays above fixed-bottom actions", () => {
  const context = loadApp();
  context.device = {
    name: "IW100", ip: "192.0.2.1", id: "iw100", type: "onoff",
    connected: true, dpCount: 2, version: "3.5"
  };
  const card = vm.runInContext("deviceCard(device, 0)", context);
  assert.ok(card.indexOf("device-card-meta") < card.indexOf("device-card-actions"));
  const css = fs.readFileSync(path.join(__dirname, "..", "web", "styles.css"), "utf8");
  assert.match(css, /\.device-card\s*\{[^}]*display:\s*flex;[^}]*flex-direction:\s*column;/s);
  assert.match(css, /\.device-card-meta\s*\{[^}]*margin:\s*auto 0 16px;/s);
});

test("device cards use requested Material Symbols icons", () => {
  const context = loadApp();
  for (const [type, icon] of [
    ["onoff", "lightbulb"], ["outlet", "outlet"], ["dimmable", "brightness_6"],
    ["rgb", "palette"], ["cover", "roller_shades"], ["sensor", "window_sensor"]
  ]) {
    context.device = { name: "Device", ip: "192.0.2.1", id: "device",
      type, connected: true, dpCount: 1, version: "3.4" };
    assert.match(vm.runInContext("deviceCard(device, 0)", context),
      new RegExp(`material-symbols-outlined[^>]*>${icon}</span>`));
  }
});

test("light and outlet cards and dashboard show the reported state", () => {
  const context = loadApp();
  context.device = {
    name: "IW100", ip: "192.168.1.23", id: "device", type: "onoff",
    connected: 1, sessionReady: true, powerState: false
  };
  for (const [type, name] of [["onoff", "Light"], ["outlet", "Outlet"]]) {
    context.device.type = type;
    const card = vm.runInContext("deviceCard(device, 0)", context);
    assert.match(card, /State: <strong>Off<\/strong>/);
    assert.match(card, /data-control-on="true"/);
    assert.ok(card.includes(name));
    assert.match(vm.runInContext("deviceRow(device)", context), /Off/);
  }
  context.device.type = "sensor";
  assert.doesNotMatch(vm.runInContext("deviceCard(device, 0)", context), /device-power-state/);
});

test("Overview uses requested Material Symbols stat icons", () => {
  const dashboard = { innerHTML: "" };
  const context = loadApp({
    getElementById: id => id === "dashboard-page" ? dashboard : { addEventListener() {} }
  });
  context.devices = [{ index: 0, name: "Device", ip: "192.0.2.1", type: "onoff", dpCount: 1, connected: true }];
  vm.runInContext("renderDashboard()", context);
  for (const icon of ["home_iot_device", "wifi_tethering", "matter", "memory_alt", "storage", "database"]) {
    assert.match(dashboard.innerHTML, new RegExp(`stat-icon material-symbols-outlined[^>]*>${icon}</span>`));
  }
});

test("Overview shows device and endpoint counts without remaining capacity labels", () => {
  const dashboard = { innerHTML: "" };
  const context = loadApp({
    getElementById: id => id === "dashboard-page" ? dashboard : { addEventListener() {} }
  });
  for (const [count, dpCount, endpoints] of [
    [0, 0, 0],
    [2, 1, 2],
    [30, 4, 120]
  ]) {
    context.configuredDevices = Array.from({ length: count }, (_, index) => ({
      index, name: `Device ${index}`, ip: "192.0.2.1", type: "onoff", dpCount
    }));
    vm.runInContext("devices = configuredDevices; systemStatus = {}; renderDashboard()", context);
    assert.match(dashboard.innerHTML, new RegExp(`<span>Tuya devices</span>[\\s\\S]*?<div class="stat-value">${count}</div>`));
    assert.match(dashboard.innerHTML, new RegExp(`<span>Matter endpoints</span>[\\s\\S]*?<div class="stat-value">${endpoints}</div>`));
    assert.doesNotMatch(dashboard.innerHTML, /Unused slots|Remaining endpoints/);
  }
});

test("mapped devices group brightness with the switch without changing manual devices", () => {
  const page = { innerHTML: "" };
  const context = loadApp({
    getElementById: id => id === "endpoints-page" ? page : { addEventListener() {} }
  });
  vm.runInContext(`devices = [
    { name: "Dimmer", mappings: [{ dp: 1, role: "onoff" }, { dp: 2, role: "level" }],
      type: "dimmable", dpCount: 2, dpIds: [1, 2] },
    { name: "Legacy", type: "onoff", dpCount: 2, dpIds: [3, 4] }
  ]; renderEndpoints()`, context);
  assert.equal(vm.runInContext("endpointCount()", context), 3);
  assert.match(page.innerHTML, /3 active endpoints/);
  assert.match(page.innerHTML, /DP 1, DP 2/);
  assert.equal((page.innerHTML.match(/<tr>/g) || []).length, 4);
});

test("OLED settings load and save a validated timeout", async () => {
  const elements = {
    "display-timeout": { value: "" }, "display-save": {},
    "display-reload": {}, "display-status": {}
  };
  const context = loadApp({
    getElementById: id => elements[id] || { addEventListener() {}, classList: { add() {}, remove() {} } }
  });
  const requests = [];
  context.fetch = async (url, options) => {
    requests.push({ url, options });
    return { ok: true, json: async () => options.method === "POST" ? { ok: true } : { timeoutSeconds: 300 } };
  };
  await vm.runInContext("loadDisplaySettings()", context);
  assert.equal(elements["display-timeout"].value, "300");
  assert.equal(elements["display-save"].disabled, false);
  elements["display-timeout"].value = "0";
  await vm.runInContext("saveDisplaySettings({ preventDefault() {} })", context);
  assert.equal(requests[1].url, "/api/display");
  assert.equal(requests[1].options.headers["X-Bridge-Request"], "1");
  assert.deepEqual(JSON.parse(requests[1].options.body), { timeoutSeconds: 0 });
  assert.match(elements["display-status"].textContent, /saved/);
  for (const invalid of ["", "-1", "1.5", "86401"]) {
    elements["display-timeout"].value = invalid;
    await vm.runInContext("saveDisplaySettings({ preventDefault() {} })", context);
    assert.match(elements["display-status"].textContent, /whole number/);
  }
  assert.equal(requests.length, 2);
});

test("OLED settings expose load and save failures without assuming success", async () => {
  const elements = {
    "display-timeout": { value: "300" }, "display-save": {},
    "display-reload": {}, "display-status": {}
  };
  const context = loadApp({
    getElementById: id => elements[id] || { addEventListener() {}, classList: { add() {}, remove() {} } }
  });
  context.fetch = async () => ({ ok: false });
  await vm.runInContext("loadDisplaySettings()", context);
  assert.equal(elements["display-timeout"].value, "");
  assert.match(elements["display-status"].textContent, /Unable to load/);
  elements["display-timeout"].value = "30";
  await vm.runInContext("saveDisplaySettings({ preventDefault() {} })", context);
  assert.match(elements["display-status"].textContent, /Unable to confirm/);
  assert.equal(elements["display-save"].disabled, false);
});

test("settings renders LED controls without a fixed model or GPIO label", () => {
  const page = { innerHTML: "" };
  const input = { addEventListener() {} };
  const context = loadApp({
    getElementById: id => id === "settings-page" ? page : id === "display-form" && !page.innerHTML ? null : input
  });
  vm.runInContext("renderSettings()", context);
  assert.match(page.innerHTML, /<h2>LED<\/h2>/);
  assert.match(page.innerHTML, /<legend>Idle<\/legend>/);
  assert.match(page.innerHTML, /<legend>Tuya send \/ receive<\/legend>/);
  assert.match(page.innerHTML, /<legend>Matter send \/ receive<\/legend>/);
  assert.match(page.innerHTML, /<legend>Web page open<\/legend>/);
  const fields = [...page.innerHTML.matchAll(/<fieldset class="led-state">([\s\S]*?)<\/fieldset>/g)]
    .map(match => match[1]);
  assert.match(fields[5], /Blink/);
  for (const field of fields.slice(6, 8)) {
    assert.match(field, /Off/);
    assert.match(field, /Solid/);
    assert.doesNotMatch(field, /Blink|Breathe/);
  }
  assert.match(fields[8], /Blink/);
  assert.doesNotMatch(page.innerHTML, /WS2812|GPIO(?:38|48)/);
});

test("LED settings load and save nine independent profiles", async () => {
  const elements = { "led-status": {}, "led-reload": {}, "led-save": {} };
  for (let i = 0; i < 9; i++) {
    elements[`led-color-${i}`] = {};
    elements[`led-brightness-${i}`] = {};
    elements[`led-effect-${i}`] = {};
  }
  const context = loadApp({ getElementById: id => elements[id] || { addEventListener() {} } });
  const states = Array.from({ length: 9 }, (_, i) => ({
    color: i * 0x112233, brightness: 20 + i, effect: i < 6 || i === 8 ? i % 4 : i % 2
  }));
  const requests = [];
  context.fetch = async (url, options) => {
    requests.push({ url, options });
    return { ok: true, json: async () => options.method === "POST" ? { ok: true } : { available: true, states } };
  };
  await vm.runInContext("loadLedSettings()", context);
  assert.equal(elements["led-color-1"].value, "#112233");
  assert.equal(elements["led-brightness-3"].value, "23");
  elements["led-color-2"].value = "#abcdef";
  elements["led-brightness-2"].value = "99";
  elements["led-color-6"].value = "#123456";
  elements["led-effect-7"].value = "1";
  elements["led-effect-8"].value = "2";
  await vm.runInContext("saveLedSettings({ preventDefault() {} })", context);
  const sent = JSON.parse(requests[1].options.body);
  assert.equal(requests[1].url, "/api/led");
  assert.equal(requests[1].options.headers["X-Bridge-Request"], "1");
  assert.equal(sent.states.length, 9);
  assert.deepEqual(sent.states[2], { color: 0xabcdef, brightness: 99, effect: 2 });
  assert.deepEqual(sent.states[6], { color: 0x123456, brightness: 26, effect: 0 });
  assert.deepEqual(sent.states[7], { color: 7 * 0x112233, brightness: 27, effect: 1 });
  assert.deepEqual(sent.states[8], { color: 8 * 0x112233, brightness: 28, effect: 2 });
  assert.match(elements["led-status"].textContent, /saved/);
  elements["led-brightness-2"].value = "";
  await vm.runInContext("saveLedSettings({ preventDefault() {} })", context);
  assert.equal(requests.length, 2);
  assert.match(elements["led-status"].textContent, /whole-number/);
});

test("legacy activity effects remain visible but must be changed before saving", async () => {
  const elements = { "led-status": {}, "led-reload": {}, "led-save": {} };
  for (let i = 0; i < 9; i++) {
    elements[`led-color-${i}`] = {};
    elements[`led-brightness-${i}`] = {};
    elements[`led-effect-${i}`] = {};
  }
  const context = loadApp({ getElementById: id => elements[id] || { addEventListener() {} } });
  const states = Array.from({ length: 9 }, () => ({ color: 0, brightness: 30, effect: 0 }));
  states[6].effect = 2;
  states[7].effect = 3;
  let posts = 0;
  context.fetch = async (_url, options) => {
    if (options.method === "POST") {
      posts++;
      return { ok: true, json: async () => ({ ok: true }) };
    }
    return { ok: true, json: async () => ({ available: true, states }) };
  };
  await vm.runInContext("loadLedSettings()", context);
  assert.equal(elements["led-effect-6"].value, "2");
  assert.match(elements["led-effect-6"].innerHTML, /value="2" disabled>Blink/);
  assert.match(elements["led-effect-7"].innerHTML, /value="3" disabled>Breathe/);
  assert.match(elements["led-status"].textContent, /Choose Off or Solid/);
  await vm.runInContext("saveLedSettings({ preventDefault() {} })", context);
  assert.equal(posts, 0);
  elements["led-effect-6"].value = "";
  await vm.runInContext("saveLedSettings({ preventDefault() {} })", context);
  assert.equal(posts, 0);
  assert.match(elements["led-status"].textContent, /Choose Off or Solid/);
  elements["led-effect-6"].value = "0";
  elements["led-effect-7"].value = "1";
  await vm.runInContext("saveLedSettings({ preventDefault() {} })", context);
  assert.equal(posts, 1);
});

test("LED settings report invalid data and controller failure", async () => {
  const elements = { "led-status": {}, "led-reload": {} };
  for (let i = 0; i < 9; i++) {
    elements[`led-color-${i}`] = {};
    elements[`led-brightness-${i}`] = {};
    elements[`led-effect-${i}`] = {};
  }
  const context = loadApp({ getElementById: id => elements[id] || { addEventListener() {} } });
  context.fetch = async () => ({ ok: true, json: async () => ({ available: true, states: [] }) });
  await vm.runInContext("loadLedSettings()", context);
  assert.match(elements["led-status"].textContent, /Unable to load/);
  assert.equal(elements["led-reload"].disabled, false);
  context.fetch = async () => ({ ok: true, json: async () => ({
    available: false, states: Array.from({ length: 9 }, () => ({ color: 0, brightness: 0, effect: 0 }))
  }) });
  await vm.runInContext("loadLedSettings()", context);
  assert.match(elements["led-status"].textContent, /controller unavailable/);
});

test("Overview shows available and used NVS entries alongside firmware flash and PSRAM", () => {
  const dashboard = { innerHTML: "" };
  const context = loadApp({
    getElementById: id => id === "dashboard-page" ? dashboard : { addEventListener() {} }
  });
  vm.runInContext(`systemStatus = {
    freePsram: 6291456,
    flash: { appFreeBytes: 917504, unallocatedBytes: 188416 },
    nvs: { availableEntries: 1234, usedEntries: 456, totalEntries: 1800 }
  }; renderDashboard()`, context);
  const cards = Array.from(
    dashboard.innerHTML.matchAll(/<article class="card stat-card">([\s\S]*?)<\/article>/g),
    match => match[1]
  );
  for (const [label, value] of [
    ["Free PSRAM", "6.0 MB"],
    ["Free firmware flash", "0.9 MB"],
    ["Available NVS", "1234"]
  ]) {
    const card = cards.find(html => html.includes(`<span>${label}</span>`));
    assert.ok(card, `Missing ${label} card`);
    assert.ok(card.includes(`stat-value">${value}</div>`));
  }
  assert.equal(cards.length, 6);
  assert.match(dashboard.innerHTML, /456 used of 1800 entries/);
  assert.doesNotMatch(dashboard.innerHTML, /Unallocated flash|Free storage flash/);
  vm.runInContext(`systemStatus.flash = {
    appFreeBytes: null, appError: '<read failed>', unallocatedBytes: 0
  }; systemStatus.nvs = { usedEntries: null, availableEntries: null,
    totalEntries: null, error: '<nvs failed>' }; renderDashboard()`, context);
  assert.match(dashboard.innerHTML, /&lt;read failed&gt;/);
  assert.doesNotMatch(dashboard.innerHTML, /<read failed>/);
  assert.match(dashboard.innerHTML, /&lt;nvs failed&gt;/);
  assert.doesNotMatch(dashboard.innerHTML, /<nvs failed>|Unallocated flash/);
  assert.equal((dashboard.innerHTML.match(/stat-value">Unavailable/g) || []).length, 2);
  vm.runInContext(`systemStatus.nvs = {
    usedEntries: 100, availableEntries: 0, totalEntries: 200
  }; renderDashboard()`, context);
  assert.match(dashboard.innerHTML, /stat-value">0<\/div>/);
  assert.match(dashboard.innerHTML, /100 used of 200 entries/);
  vm.runInContext("systemStatus = {}; renderDashboard()", context);
  assert.equal((dashboard.innerHTML.match(/stat-value">Unavailable/g) || []).length, 2);
});

test("Overview displays the recent error safely and clears it when the API reports none", () => {
  const dashboard = { innerHTML: "" };
  const context = loadApp({
    getElementById: id => id === "dashboard-page" ? dashboard : { addEventListener() {} }
  });
  vm.runInContext("systemStatus = { lastError: 'Device 7: <img src=x onerror=alert(1)>' }; renderDashboard()", context);
  assert.match(dashboard.innerHTML, /Last device error \(15 min\)/);
  assert.match(dashboard.innerHTML, /Device 7: &lt;img src=x onerror=alert\(1\)&gt;/);
  assert.doesNotMatch(dashboard.innerHTML, /<img/);
  vm.runInContext("systemStatus.lastError = 'none'; renderDashboard()", context);
  assert.match(dashboard.innerHTML, /Last device error \(15 min\)<\/span><strong>none<\/strong>/);
  assert.doesNotMatch(dashboard.innerHTML, /Device 7:/);
});

test("control sends on and off to the index reported by the bridge", async () => {
  for (const [index, on] of [[0, true], [7, false]]) {
    const context = loadApp();
    const button = {
      dataset: { controlDevice: "0", controlOn: String(on) },
      addEventListener: (_, callback) => { button.click = callback; }
    };
    context.document.querySelectorAll = selector =>
      selector === "[data-control-device]" ? [button] : [];
    let request;
    context.fetch = async (url, options) => {
      request = { url, method: options.method, body: JSON.parse(options.body) };
      return { ok: true };
    };
    context.index = index;
    vm.runInContext("devices = [{ index }]; bindDeviceActions()", context);
    await button.click();
    assert.equal(request.url, `/api/devices/${index}/control`);
    assert.equal(request.method, "POST");
    assert.equal(request.body.on, on);
  }
});

function bindDeleteButton(context) {
  const button = {
    dataset: { deleteDevice: "0" },
    disabled: false,
    addEventListener: (_, callback) => { button.click = callback; }
  };
  context.document.querySelectorAll = selector =>
    selector === "[data-delete-device]" ? [button] : [];
  context.renderAll = () => {};
  context.confirm = () => true;
  const messages = [];
  context.showToast = message => messages.push(message);
  vm.runInContext("devices = [{ index: 7, name: 'Primero' }, { index: 9, name: 'Segundo' }]; bindDeviceActions()", context);
  return { button, messages };
}

test("delete uses the bridge index and waits for confirmation from the server", async () => {
  const context = loadApp();
  const { button, messages } = bindDeleteButton(context);
  let resolveDelete;
  let request;
  context.fetch = (url, options) => {
    request = { url, method: options.method };
    return new Promise(resolve => { resolveDelete = resolve; });
  };

  const pending = button.click();
  assert.deepEqual(request, { url: "/api/devices/7", method: "DELETE" });
  assert.equal(button.disabled, true);
  assert.equal(vm.runInContext("devices.length", context), 2);

  vm.runInContext("devices.reverse()", context);
  resolveDelete({ ok: true });
  await pending;
  assert.equal(vm.runInContext("devices.length", context), 1);
  assert.equal(vm.runInContext("devices[0].index", context), 9);
  assert.equal(button.disabled, false);
  assert.equal(messages.at(-1), "Device deleted");
});

test("failed deletion leaves the device visible and reports the error", async () => {
  for (const failure of ["http", "network"]) {
    const context = loadApp();
    const { button, messages } = bindDeleteButton(context);
    context.fetch = async () => {
      if (failure === "network") throw new Error("offline");
      return { ok: false };
    };

    await button.click();
    assert.equal(vm.runInContext("devices.length", context), 2);
    assert.equal(vm.runInContext("devices[0].index", context), 7);
    assert.equal(button.disabled, false);
    assert.equal(messages.at(-1), failure === "http"
      ? "Unable to delete the device"
      : "Unable to communicate with the bridge");
  }
});

test("deletion reports rollback and uncertain storage without hiding the device", async () => {
  for (const error of ["device_change_restored", "device_change_uncertain", "device_restart_required"]) {
    const context = loadApp();
    const { button } = bindDeleteButton(context);
    let message = "";
    context.window.alert = text => { message = text; };
    context.fetch = async () => ({ ok: false, status: 500, json: async () => ({ error }) });
    await button.click();
    assert.equal(vm.runInContext("devices.length", context), 2);
    assert.match(message, /restart/i);
    if (error === "device_change_restored") assert.match(message, /previous configuration was restored/i);
    if (error === "device_change_uncertain") assert.match(message, /uncertain/i);
  }
});

test("delete does not send a request when cancelled or missing the bridge index", async () => {
  for (const scenario of ["cancelled", "missing index"]) {
    const context = loadApp();
    const { button, messages } = bindDeleteButton(context);
    let requested = false;
    context.fetch = async () => { requested = true; return { ok: true }; };
    if (scenario === "cancelled") context.confirm = () => false;
    else vm.runInContext("delete devices[0].index", context);

    await button.click();
    assert.equal(requested, false);
    assert.equal(vm.runInContext("devices.length", context), 2);
    if (scenario === "missing index") {
      assert.equal(messages.at(-1), "Device not found");
    }
  }
});

test("a failed refresh clears the last reported power state", async () => {
  const context = loadApp();
  context.console = { warn() {} };
  context.fetch = async () => { throw new Error("offline"); };
  vm.runInContext("devices = [{ connected: 1, powerState: true }]", context);
  await vm.runInContext("loadRealData()", context);
  assert.equal(vm.runInContext("devices[0].powerState", context), null);
});

test("older device responses and failures cannot overwrite a newer refresh", async () => {
  for (const oldFails of [false, true]) {
    const context = loadApp();
    const requests = [];
    context.fetch = () => new Promise((resolve, reject) => requests.push({ resolve, reject }));
    const old = vm.runInContext("loadRealData({ skipStatus: true })", context);
    const latest = vm.runInContext("loadRealData({ skipStatus: true })", context);
    requests[1].resolve({ ok: true, json: async () => ({ devices: [{ index: 2, powerState: true }] }) });
    assert.equal(await latest, true);
    if (oldFails) requests[0].reject(new Error("old request failed"));
    else requests[0].resolve({ ok: true, json: async () => ({ devices: [{ index: 1 }] }) });
    assert.equal(await old, true);
    assert.equal(vm.runInContext("devices[0].index", context), 2);
    assert.equal(vm.runInContext("devices[0].powerState", context), true);
  }
});

test("an older refresh waits for a newer in-flight result", async () => {
  const context = loadApp();
  const requests = [];
  context.fetch = () => new Promise(resolve => requests.push(resolve));
  const old = vm.runInContext("loadRealData({ skipStatus: true })", context);
  const latest = vm.runInContext("loadRealData({ skipStatus: true })", context);
  let oldFinished = false;
  old.then(() => { oldFinished = true; });
  requests[0]({ ok: true, json: async () => ({ devices: [{ index: 1 }] }) });
  await new Promise(setImmediate);
  assert.equal(oldFinished, false);
  requests[1]({ ok: true, json: async () => ({ devices: [{ index: 2 }] }) });
  assert.equal(await latest, true);
  assert.equal(await old, true);
  assert.equal(vm.runInContext("devices[0].index", context), 2);
});

test("deletion invalidates a device response already in flight", async () => {
  const context = loadApp();
  const { button } = bindDeleteButton(context);
  let resolveDevices;
  context.fetch = (url, options) => options.method === "DELETE"
    ? Promise.resolve({ ok: true })
    : new Promise(resolve => { resolveDevices = resolve; });
  const old = vm.runInContext("loadRealData({ skipStatus: true })", context);
  await button.click();
  resolveDevices({ ok: true, json: async () => ({ devices: [{ index: 7 }, { index: 9 }] }) });
  assert.equal(await old, false);
  assert.equal(vm.runInContext("devices.length", context), 1);
  assert.equal(vm.runInContext("devices[0].index", context), 9);
});

test("saving invalidates a device response already in flight", async () => {
  const context = loadApp();
  vm.runInContext("devices = [{ index: 1, name: 'current' }]", context);
  let resolveDevices;
  context.fetch = (_url, options) => options.method === "POST"
    ? Promise.resolve({ ok: true, json: async () => ({ ok: true, connected: true }) })
    : new Promise(resolve => { resolveDevices = resolve; });
  const old = vm.runInContext("loadRealData({ skipStatus: true })", context);
  await vm.runInContext("postDevice({})", context);
  resolveDevices({ ok: true, json: async () => ({ devices: [{ index: 1, name: 'old' }] }) });
  assert.equal(await old, false);
  assert.equal(vm.runInContext("devices[0].name", context), "current");
});

test("summary polling does not start another refresh while one is pending", async () => {
  const context = loadApp();
  context.document.querySelector = () => ({ dataset: { page: "dashboard" } });
  vm.runInContext("pageRenderers.dashboard = () => {}", context);
  const requests = [];
  context.fetch = url => new Promise(resolve => requests.push({ url, resolve }));
  const first = vm.runInContext("refreshSummary()", context);
  await vm.runInContext("refreshSummary()", context);
  assert.equal(requests.length, 2);
  for (const request of requests) {
    request.resolve({ ok: true, json: async () => request.url === "/api/devices" ? { devices: [] } : {} });
  }
  await first;
});

test("summary polling fetches Matter only through the Matter page refresh", async () => {
  for (const page of ["dashboard", "matter"]) {
    const { context } = matterPageContext();
    context.document.querySelector = () => ({ dataset: { page } });
    context.rendered = 0;
    vm.runInContext("pageRenderers.dashboard = () => ++rendered", context);
    const requests = [];
    context.fetch = async (url, options) => {
      requests.push(url);
      assert.equal(options.cache, "no-store");
      return { ok: true, json: async () => url === "/api/devices"
        ? { devices: [{ index: 1 }] }
        : url === "/api/status"
          ? { uptimeSeconds: 42 }
          : { qr: "", manual: "", windowOpen: false } };
    };
    await vm.runInContext("refreshSummary()", context);
    await new Promise(resolve => setImmediate(resolve));
    assert.deepEqual(requests, page === "matter"
      ? ["/api/devices", "/api/status", "/api/matter"]
      : ["/api/devices", "/api/status"]);
    assert.equal(vm.runInContext("devices[0].index", context), 1);
    assert.equal(vm.runInContext("systemStatus.uptimeSeconds", context), 42);
    assert.equal(context.rendered, page === "dashboard" ? 1 : 0);
  }
});

test("diagnostics uses its runtime poll instead of a duplicate summary status request", async () => {
  const context = loadApp();
  context.document.querySelector = () => ({ dataset: { page: "diagnostics" } });
  vm.runInContext("pageRenderers.diagnostics = () => {}", context);
  const requests = [];
  context.fetch = async url => {
    requests.push(url);
    return { ok: true, json: async () => url === "/api/devices"
      ? { devices: [] } : { uptimeSeconds: 42 } };
  };
  await vm.runInContext("refreshSummary()", context);
  assert.deepEqual(requests, ["/api/devices"]);
  await vm.runInContext("refreshRuntimeStatus()", context);
  assert.deepEqual(requests, ["/api/devices", "/api/status"]);
});

test("diagnostics polling skips hidden pages and resumes normal updates when visible", async () => {
  const context = loadApp();
  let page = "dashboard";
  context.document.querySelector = () => ({ dataset: { page } });
  const elements = new Map();
  let initialized = false;
  const element = id => {
    if (id === "log-list" && !initialized) return null;
    if (!elements.has(id)) elements.set(id, {
      addEventListener() {}, setAttribute() {}, classList: { add() {}, remove() {} },
      scrollHeight: 0, scrollTop: 0, clientHeight: 0, innerHTML: "", textContent: ""
    });
    return elements.get(id);
  };
  const diagnostics = element("diagnostics-page");
  Object.defineProperty(diagnostics, "innerHTML", {
    set() { initialized = true; }
  });
  context.document.getElementById = element;
  const timers = [];
  context.window.setInterval = fn => { timers.push(fn); return timers.length; };
  context.window.clearInterval = () => {};
  const requests = [];
  context.fetch = async url => {
    requests.push(url);
    return { ok: true, json: async () => url === "/api/logs" ? []
      : url === "/api/debug" ? { bridge: false, tuya: false }
        : url === "/api/reconnect-policy" ? { mode: "baseline" } : {} };
  };
  vm.runInContext("renderDiagnostics()", context);
  assert.equal(timers.length, 2);
  for (let i = 0; i < 10; i++) timers.forEach(fn => fn());
  await new Promise(resolve => setImmediate(resolve));
  assert.deepEqual(requests, []);

  page = "diagnostics";
  timers.forEach(fn => fn());
  await new Promise(resolve => setImmediate(resolve));
  assert.deepEqual(requests, ["/api/logs", "/api/debug", "/api/reconnect-policy", "/api/status"]);
});

test("opening diagnostics immediately refreshes its controls and runtime data", () => {
  let click;
  const button = {
    dataset: { page: "diagnostics" }, textContent: "Diagnostics",
    classList: { add() {}, remove() {} },
    addEventListener(event, callback) { if (event === "click") click = callback; }
  };
  const element = { addEventListener() {}, classList: { add() {}, remove() {} } };
  const context = loadApp({
    querySelectorAll: selector => selector === ".nav-item" ? [button] : [],
    querySelector: selector => selector === ".nav-item.active" ? button : element,
    getElementById: () => element
  });
  context.calls = [];
  vm.runInContext(`
    refreshLiveLogs = () => calls.push("logs");
    refreshDebugSettings = () => calls.push("debug");
    refreshReconnectMode = () => calls.push("reconnect");
    refreshRuntimeStatus = () => calls.push("status");
  `, context);
  click();
  assert.deepEqual(context.calls, ["logs", "debug", "reconnect", "status"]);
});

test("hidden browser tabs stop background polling and refresh immediately when visible", async () => {
  let visibilityChange;
  const context = loadApp({
    hidden: true,
    addEventListener(event, callback) {
      if (event === "visibilitychange") visibilityChange = callback;
    },
    querySelector: () => ({ dataset: { page: "diagnostics" } })
  });
  let requests = 0;
  context.fetch = async () => { requests++; return { ok: true, json: async () => ({ devices: [] }) }; };
  await vm.runInContext("refreshSummary()", context);
  assert.equal(vm.runInContext("diagnosticsActive()", context), false);
  assert.equal(requests, 0);

  context.calls = [];
  vm.runInContext(`
    refreshSummary = () => calls.push("summary");
    refreshLiveLogs = () => calls.push("logs");
    refreshDebugSettings = () => calls.push("debug");
    refreshReconnectMode = () => calls.push("reconnect");
    refreshRuntimeStatus = () => calls.push("status");
  `, context);
  visibilityChange();
  assert.deepEqual(context.calls, []);
  context.document.hidden = false;
  visibilityChange();
  assert.deepEqual(context.calls, ["summary", "logs", "debug", "reconnect", "status"]);
});

test("diagnostics rendering preserves an existing log view and its scroll position", () => {
  const context = loadApp();
  const logList = { scrollTop: 100 };
  let pageWrites = 0;
  context.document.getElementById = id => id === "log-list" ? logList : {
    set innerHTML(_) { pageWrites++; }
  };
  vm.runInContext("renderDiagnostics()", context);
  assert.equal(pageWrites, 0);
  assert.equal(logList.scrollTop, 100);
});

test("debug switches load device state and change bridge and Tuya independently", async () => {
  const buttons = Object.fromEntries(["bridge", "tuya"].map(name => [name, {
    setAttribute(key, value) { this[key] = value; }
  }]));
  const context = loadApp();
  context.document.getElementById = id => buttons[id.replace("debug-", "")] || null;
  const state = { bridge: false, tuya: false };
  const requests = [];
  context.fetch = async (url, options) => {
    requests.push({ url, options });
    if (options.method === "POST") {
      const { component, enabled } = JSON.parse(options.body);
      state[component] = enabled;
    }
    return { ok: true, json: async () => ({ ...state }) };
  };
  await vm.runInContext("refreshDebugSettings()", context);
  assert.equal(buttons.bridge.textContent, "Bridge Debug: off");
  assert.equal(buttons.tuya.textContent, "Tuya Debug: off");
  await vm.runInContext('toggleDebug("bridge")', context);
  assert.equal(buttons.bridge.textContent, "Bridge Debug: on");
  assert.equal(buttons.tuya.textContent, "Tuya Debug: off");
  await vm.runInContext('toggleDebug("tuya")', context);
  assert.equal(buttons.bridge.textContent, "Bridge Debug: on");
  assert.equal(buttons.tuya.textContent, "Tuya Debug: on");
  await vm.runInContext('toggleDebug("bridge")', context);
  assert.equal(buttons.bridge["aria-checked"], "false");
  assert.equal(buttons.tuya["aria-checked"], "true");
  const posts = requests.filter(request => request.options.method === "POST");
  assert.deepEqual(posts.map(request => JSON.parse(request.options.body)), [
    { component: "bridge", enabled: true },
    { component: "tuya", enabled: true },
    { component: "bridge", enabled: false }
  ]);
  assert.ok(posts.every(request => request.url === "/api/debug" &&
    request.options.headers["X-Bridge-Request"] === "1"));
});

test("debug controls reject stale reads and report failed updates", async () => {
  const context = loadApp();
  const buttons = Object.fromEntries(["bridge", "tuya"].map(name => [name, {
    setAttribute(key, value) { this[key] = value; }
  }]));
  context.document.getElementById = id => buttons[id.replace("debug-", "")] || null;
  const messages = [];
  context.showToast = message => messages.push(message);
  context.console = { warn() {} };
  vm.runInContext("debugSettings = { bridge: false, tuya: false }", context);
  let resolveRead;
  context.fetch = (url, options) => options.method === "POST"
    ? Promise.resolve({ ok: true, json: async () => ({ bridge: true, tuya: false }) })
    : new Promise(resolve => { resolveRead = resolve; });
  const read = vm.runInContext("refreshDebugSettings()", context);
  await vm.runInContext('toggleDebug("bridge")', context);
  resolveRead({ ok: true, json: async () => ({ bridge: false, tuya: false }) });
  await read;
  assert.equal(buttons.bridge.textContent, "Bridge Debug: on");

  context.fetch = async () => ({ ok: false });
  await vm.runInContext('toggleDebug("tuya")', context);
  assert.deepEqual(messages, ["Unable to change debug settings"]);
  assert.equal(buttons.bridge.disabled, true);
  assert.equal(buttons.tuya.textContent, "Tuya Debug: unavailable");
});

test("reconnect policy loads and changes only after device confirmation", async () => {
  const context = loadApp();
  const control = { value: "", disabled: true };
  context.document.getElementById = id => id === "reconnect-mode" ? control : null;
  const requests = [];
  let state = "baseline";
  context.fetch = async (url, options) => {
    requests.push({ url, options });
    if (options.method === "POST") state = JSON.parse(options.body).mode;
    return { ok: true, json: async () => ({ mode: state }) };
  };
  await vm.runInContext("refreshReconnectMode()", context);
  assert.equal(control.value, "baseline");
  assert.equal(control.disabled, false);
  await vm.runInContext('changeReconnectMode("jitter_limited")', context);
  assert.equal(control.value, "jitter_limited");
  const post = requests.find(request => request.options.method === "POST");
  assert.equal(post.url, "/api/reconnect-policy");
  assert.equal(post.options.headers["X-Bridge-Request"], "1");
  assert.deepEqual(JSON.parse(post.options.body), { mode: "jitter_limited" });
});

test("reconnect policy rejects stale reads and reports an in-flight attempt", async () => {
  const context = loadApp();
  const control = { value: "", disabled: true };
  context.document.getElementById = id => id === "reconnect-mode" ? control : null;
  context.console = { warn() {} };
  const messages = [];
  context.showToast = message => messages.push(message);
  vm.runInContext('reconnectMode = "baseline"', context);
  let resolveRead;
  context.fetch = (url, options) => options.method === "POST"
    ? Promise.resolve({ ok: true, json: async () => ({ mode: "jitter_limited" }) })
    : new Promise(resolve => { resolveRead = resolve; });
  const stale = vm.runInContext("refreshReconnectMode()", context);
  await vm.runInContext('changeReconnectMode("jitter_limited")', context);
  resolveRead({ ok: true, json: async () => ({ mode: "baseline" }) });
  await stale;
  assert.equal(control.value, "jitter_limited");

  context.fetch = async () => ({ ok: false, status: 409 });
  await vm.runInContext('changeReconnectMode("baseline")', context);
  assert.match(messages[0], /connection attempt is in progress/);
  assert.equal(control.disabled, true);
});

test("live logs distinguish debug entries", async () => {
  const logList = { scrollHeight: 0, scrollTop: 0, clientHeight: 0, innerHTML: "" };
  const context = loadApp();
  context.document.getElementById = id => id === "log-list" ? logList : null;
  context.fetch = async () => ({ ok: true, json: async () => ["D (123) tuya-bridge: details"] });
  await vm.runInContext("refreshLiveLogs()", context);
  assert.match(logList.innerHTML, /class="log-level debug">DEBUG/);
});

test("TLS alert filter hides the matching server sequence without hiding other errors", async () => {
  const context = loadApp();
  const logList = { scrollHeight: 0, scrollTop: 0, clientHeight: 0, innerHTML: "" };
  context.document.getElementById = id => id === "log-list" ? logList : null;
  const lines = [
    "E (1896190) esp-tls-mbedtls: mbedtls_ssl_handshake returned -0x7780",
    "E (1896190) esp_https_server: esp_tls_create_server_session failed, 0x7780",
    "E (1896191) httpd: httpd_accept_conn: session creation failed",
    "W (1896191) httpd: httpd_server: error accepting new connection",
    "E (1900000) httpd: httpd_accept_conn: session creation failed",
    "W (1900000) httpd: httpd_server: error accepting new connection",
    "E (1900001) esp_https_server: esp_tls_create_server_session failed, 0x7f00",
    "E (1900002) esp-tls-mbedtls: mbedtls_ssl_handshake returned -0x7780",
    "E (1900003) other: still visible"
  ];
  context.fetch = async () => ({ ok: true, json: async () => lines });
  await vm.runInContext("refreshLiveLogs()", context);
  assert.doesNotMatch(logList.innerHTML, /189619/);
  for (const line of lines.slice(4)) assert.ok(logList.innerHTML.includes(line), line);

  vm.runInContext("liveLogsEnabled = false", context);
  vm.runInContext('changeLiveLogFilter({ target: { value: "all" } })', context);
  for (const line of lines) assert.ok(logList.innerHTML.includes(line), line);
  vm.runInContext('changeLiveLogFilter({ target: { value: "hide-peer-alerts" } })', context);
  assert.doesNotMatch(logList.innerHTML, /189619/);
});

test("TLS alert filter leaves uncorrelated HTTP errors visible", () => {
  const context = loadApp();
  context.lines = [
    "E (1) esp_https_server: esp_tls_create_server_session failed, 0x7780",
    "I (2) bridge: unrelated",
    "E (3) httpd: httpd_accept_conn: session creation failed",
    "W (3) httpd: httpd_server: error accepting new connection",
    "E (4) esp_https_server: esp_tls_create_server_session failed, 0x7780",
    "E (300) httpd: httpd_accept_conn: session creation failed"
  ];
  const filtered = vm.runInContext("filterPeerTlsAlerts(lines)", context);
  assert.deepEqual(Array.from(filtered), [context.lines[1], context.lines[2], context.lines[3], context.lines[5]]);
});

test("clearing logs also clears the filter's cached snapshot", async () => {
  const context = loadApp();
  const logList = { scrollHeight: 0, scrollTop: 0, clientHeight: 0, innerHTML: "" };
  context.document.getElementById = id => id === "log-list" ? logList : null;
  context.fetch = async (_, options) => options.method === "DELETE"
    ? { ok: true }
    : { ok: true, json: async () => ["E (1) esp_https_server: esp_tls_create_server_session failed, 0x7780"] };
  await vm.runInContext("refreshLiveLogs()", context);
  await vm.runInContext("clearLiveLogs()", context);
  vm.runInContext('changeLiveLogFilter({ target: { value: "all" } })', context);
  assert.equal(logList.innerHTML, "");
});

test("log download fetches the complete current buffer even when paused and filtered", async () => {
  const button = { disabled: false };
  const context = loadApp({ body: { appendChild() {} } });
  context.document.getElementById = id => id === "download-log" ? button : null;
  let blob;
  let filename;
  let resolveResponse;
  let requests = 0;
  context.Blob = Blob;
  context.Date = class extends Date { constructor() { super(2026, 0, 2, 3, 4, 5); } };
  context.URL = { createObjectURL: value => { blob = value; return "blob:test"; }, revokeObjectURL() {} };
  context.document.createElement = () => ({
    click() { filename = this.download; }, remove() {}
  });
  context.fetch = (url, options) => {
    requests++;
    assert.equal(url, "/api/logs");
    assert.equal(options.cache, "no-store");
    assert.equal(options.headers["X-Bridge-Request"], "1");
    return new Promise(resolve => { resolveResponse = resolve; });
  };
  vm.runInContext('liveLogsEnabled = false; liveLogFilter = "hide-peer-alerts"; cachedLiveLogs = ["old log"]', context);
  const pending = vm.runInContext("downloadLiveLogs()", context);
  assert.equal(button.disabled, true);
  await vm.runInContext("downloadLiveLogs()", context);
  assert.equal(requests, 1);
  resolveResponse({ ok: true, json: async () => [
    "E (1) esp_https_server: esp_tls_create_server_session failed, 0x7780",
    "\x1b[31mE (2) bridge: latest\x1b[0m"
  ] });
  await pending;
  assert.equal(filename, "Janus_20260102_030405.log");
  assert.equal(await blob.text(), "E (1) esp_https_server: esp_tls_create_server_session failed, 0x7780\n\x1b[31mE (2) bridge: latest\x1b[0m\n");
  assert.equal(button.disabled, false);
  assert.deepEqual(Array.from(vm.runInContext("cachedLiveLogs", context)), ["old log"]);
});

test("log download reports failed or invalid responses without downloading", async () => {
  for (const response of [
    { ok: false },
    { ok: true, json: async () => ["valid", null] }
  ]) {
    const button = { disabled: false };
    const context = loadApp();
    context.document.getElementById = id => id === "download-log" ? button : null;
    const messages = [];
    context.console = { warn() {} };
    context.showToast = message => messages.push(message);
    context.downloadFile = () => assert.fail("must not download");
    context.fetch = async () => response;
    await vm.runInContext("downloadLiveLogs()", context);
    assert.deepEqual(messages, ["Unable to download logs"]);
    assert.equal(button.disabled, false);
  }
});

test("live log toggle pauses and resumes updates independently of scroll", async () => {
  const context = loadApp();
  const logList = {
    scrollHeight: 1000, clientHeight: 400, scrollTop: 400, innerHTML: "existing"
  };
  const toggle = {
    setAttribute(name, value) { this[name] = value; }
  };
  context.document.getElementById = id => id === "log-list" ? logList : toggle;
  let calls = 0;
  context.fetch = async () => {
    calls++;
    return { ok: true, json: async () => ["new <log>"] };
  };

  vm.runInContext("toggleLiveLogs()", context);
  assert.equal(toggle["aria-checked"], "false");
  assert.equal(toggle.textContent, "Live: paused");
  await vm.runInContext("refreshLiveLogs()", context);
  assert.equal(calls, 0);
  assert.equal(logList.innerHTML, "existing");
  assert.equal(logList.scrollTop, 400);

  vm.runInContext("toggleLiveLogs()", context);
  await new Promise(resolve => setImmediate(resolve));
  assert.equal(toggle["aria-checked"], "true");
  assert.equal(toggle.textContent, "Live: enabled");
  assert.equal(calls, 1);
  assert.match(logList.innerHTML, /new &lt;log&gt;/);
  assert.equal(logList.scrollTop, 400);

  logList.scrollTop = 600;
  await vm.runInContext("refreshLiveLogs()", context);
  assert.equal(calls, 2);
  assert.match(logList.innerHTML, /new &lt;log&gt;/);
  assert.equal(logList.scrollTop, logList.scrollHeight);
});

test("live logs discard pending responses when paused even after resuming", async () => {
  const context = loadApp();
  const logList = {
    scrollHeight: 1000, clientHeight: 400, scrollTop: 600, innerHTML: "existing"
  };
  context.document.getElementById = id => id === "log-list" ? logList : null;
  let resolveResponse;
  context.fetch = () => new Promise(resolve => { resolveResponse = resolve; });
  const refresh = vm.runInContext("refreshLiveLogs()", context);
  vm.runInContext("liveLogsEnabled = false; ++liveLogsGeneration", context);
  resolveResponse({ ok: true, json: async () => ["new log"] });
  await refresh;
  assert.equal(logList.innerHTML, "existing");
  assert.equal(logList.scrollTop, 600);

  vm.runInContext("liveLogsEnabled = true", context);
  const stale = vm.runInContext("refreshLiveLogs()", context);
  vm.runInContext("liveLogsEnabled = false; ++liveLogsGeneration; liveLogsEnabled = true", context);
  resolveResponse({ ok: true, json: async () => ["stale log"] });
  await stale;
  assert.equal(logList.innerHTML, "existing");
});

test("failed log clearing preserves displayed logs and reports the error", async () => {
  for (const failure of ["http", "network"]) {
    const context = loadApp();
    const logList = { innerHTML: "existing", scrollTop: 123 };
    context.document.getElementById = id => id === "log-list" ? logList : null;
    const warnings = [];
    const messages = [];
    context.console = { warn: (...args) => warnings.push(args) };
    context.showToast = message => messages.push(message);
    context.fetch = async (url, options) => {
      assert.equal(url, "/api/logs");
      assert.equal(options.method, "DELETE");
      if (failure === "network") throw new Error("offline");
      return { ok: false };
    };
    await vm.runInContext("clearLiveLogs()", context);
    assert.equal(logList.innerHTML, "existing");
    assert.equal(logList.scrollTop, 123);
    assert.deepEqual(messages, ["Unable to clear logs"]);
    assert.equal(warnings.length, 1);
    assert.equal(vm.runInContext("liveLogsEnabled", context), true);
  }
});

test("log clearing waits for confirmation and discards pre-clear responses", async () => {
  const context = loadApp();
  const logList = {
    innerHTML: "existing", scrollHeight: 1000, scrollTop: 600, clientHeight: 400
  };
  context.document.getElementById = id => id === "log-list" ? logList : null;
  let resolveRead;
  let resolveDelete;
  context.fetch = (_, options) => new Promise(resolve => {
    if (options.method === "DELETE") resolveDelete = resolve;
    else resolveRead = resolve;
  });
  const pendingRead = vm.runInContext("refreshLiveLogs()", context);
  const pendingClear = vm.runInContext("clearLiveLogs()", context);
  assert.equal(logList.innerHTML, "existing");
  resolveDelete({ ok: true });
  await pendingClear;
  assert.equal(logList.innerHTML, "");
  resolveRead({ ok: true, json: async () => ["stale log"] });
  await pendingRead;
  assert.equal(logList.innerHTML, "");
  assert.equal(vm.runInContext("liveLogsEnabled", context), true);

  context.fetch = async () => ({ ok: true, json: async () => ["fresh log"] });
  await vm.runInContext("refreshLiveLogs()", context);
  assert.match(logList.innerHTML, /fresh log/);
});

test("diagnostic refresh failures are reported without replacing displayed data", async () => {
  for (const functionName of ["refreshLiveLogs", "refreshRuntimeStatus"]) {
    for (const failure of ["http", "network", "json"]) {
      const context = loadApp();
      const element = { innerHTML: "existing", textContent: "existing" };
      context.document.getElementById = () => element;
      const warnings = [];
      context.console = { warn: (...args) => warnings.push(args) };
      context.fetch = async () => {
        if (failure === "network") throw new Error("offline");
        return {
          ok: failure !== "http",
          json: async () => { throw new SyntaxError("Invalid JSON"); }
        };
      };
      await vm.runInContext(`${functionName}()`, context);
      assert.equal(warnings.length, 1);
      assert.match(warnings[0][0], /Unable to update/);
      assert.equal(element.innerHTML, "existing");
      assert.equal(element.textContent, "existing");
    }
  }
  const context = loadApp();
  const logList = { innerHTML: "existing" };
  context.document.getElementById = () => logList;
  const warnings = [];
  context.console = { warn: (...args) => warnings.push(args) };
  context.fetch = async () => ({ ok: true, json: async () => ({ logs: [] }) });
  await vm.runInContext("refreshLiveLogs()", context);
  assert.equal(logList.innerHTML, "existing");
  assert.equal(warnings.length, 1);
  assert.match(warnings[0][1].message, /Invalid live logs/);
});

function loadImport() {
  const elements = new Map();
  const element = id => {
    if (!elements.has(id)) elements.set(id, {
      innerHTML: "", textContent: "", addEventListener() {}, reset() {}, replaceChildren() {},
      setAttribute() {}, querySelectorAll: () => [], querySelector: () => ({ textContent: "" }),
      classList: { add() {}, remove() {} }
    });
    return elements.get(id);
  };
  const context = loadApp({ getElementById: element, body: element("body") });
  context.fetch = async url => ({
    ok: true, json: async () => url === "/api/devices" ? { devices: [] }
      : url === "/api/profiles" ? { profiles: [] } : url === "/api/categories" ? categoryMappings
        : url === "/api/mapping-rules" ? mappingRulesDocument : {}
  });
  return { context, element };
}

test("mapping preview resolves Sica rules, multiple channels, and metadata mismatches", () => {
  const context = loadApp();
  context.ruleDocument = JSON.parse(fs.readFileSync(
    path.join(__dirname, "..", "profiles", "mapping_rules.json"), "utf8"));
  context.entries = [{
    name: "Sica", category: "kg", product_id: "zrzxqyrpiatlbu56",
    mapping: {
      1: { code: "switch_1", type: "Boolean", values: {} },
      2: { code: "switch_2", type: "Boolean", values: {} },
      7: { code: "countdown_1", type: "Integer", values: {} },
      14: { code: "relay_status", type: "Enum", values: { range: ["power_off", "power_on", "last"] } },
      15: { code: "light_mode", type: "Enum", values: { range: ["relay", "pos", "none"] } }
    }
  }];
  const [device] = vm.runInContext("previewMappingRules(entries, compileMappingRules(ruleDocument))", context);
  assert.equal(device.matterCount, 2);
  assert.equal(device.mappings[0].rule.id, "switch_onoff");
  assert.equal(device.mappings[1].rule.id, "switch_onoff");
  assert.equal(device.mappings[2].error, "No matching rule");
  assert.equal(device.mappings[3].rule.values.previous, "memory");
  assert.equal(device.mappings[3].mismatch, true);
  assert.equal(device.mappings[4].rule.values.inverse_relay, "pos");
  assert.equal(device.mappings[4].mismatch, false);
  delete context.entries[0].mapping[15].values.range;
  const [withoutRange] = vm.runInContext("previewMappingRules(entries, compileMappingRules(ruleDocument))", context);
  assert.match(withoutRange.mappings[4].rangeWarning, /unavailable/);
  delete context.entries[0].product_id;
  const [withoutProduct] = vm.runInContext("previewMappingRules(entries, compileMappingRules(ruleDocument))", context);
  assert.equal(withoutProduct.mappings[3].rule.id, "relay_status_onoff");
});

test("mapping preview recognizes a light switch and brightness range", () => {
  const context = loadApp();
  context.ruleDocument = JSON.parse(fs.readFileSync(
    path.join(__dirname, "..", "profiles", "mapping_rules.json"), "utf8"));
  context.entries = [{
    category: "dj", product_id: "wnqaw70uBCsDqgZT",
    mapping: {
      1: { code: "switch_led", type: "Boolean", values: {} },
      3: { code: "bright_value", type: "Integer", values: { min: 25, max: 255, scale: 0, step: 1 } }
    }
  }];
  let [device] = vm.runInContext("previewMappingRules(entries, compileMappingRules(ruleDocument))", context);
  assert.equal(device.mappings[0].rule.id, "light_switch");
  assert.equal(device.mappings[1].rule.role, "level");
  assert.equal(device.mappings[1].rule.values.min, 25);
  assert.equal(device.mappings[1].rule.values.max, 255);
  assert.equal(device.mappings[1].rangeWarning, "");
  assert.equal(device.matterCount, 1);
  assert.equal(device.levelCount, 1);
  context.entries[0].mapping[3].values.max = 1000;
  [device] = vm.runInContext("previewMappingRules(entries, compileMappingRules(ruleDocument))", context);
  assert.match(device.mappings[1].rangeWarning, /differs/);
  delete context.entries[0].mapping[3].values.step;
  [device] = vm.runInContext("previewMappingRules(entries, compileMappingRules(ruleDocument))", context);
  assert.match(device.mappings[1].rangeWarning, /incomplete/);
  context.entries[0].product_id = "another-product";
  [device] = vm.runInContext("previewMappingRules(entries, compileMappingRules(ruleDocument))", context);
  assert.equal(device.mappings[1].rule.id, "dimmer");
});

test("mapping preview prioritizes specific rules and reports equal priority conflicts", () => {
  const context = loadApp();
  context.data = { schemaVersion: 1, rules: [
    { id: "general", match: { codePattern: "^switch_[0-9]+$", type: "Boolean" },
      role: "onoff", target: "matter", values: { on: true, off: false } },
    { id: "specific", match: { product_id: "product", codePattern: "^switch_1$", type: "Boolean" },
      role: "onoff", target: "matter", values: { on: false, off: true } }
  ] };
  context.entries = [{ product_id: "product", mapping: { 1: { code: "switch_1", type: "Boolean" } } }];
  let [device] = vm.runInContext("previewMappingRules(entries, compileMappingRules(data))", context);
  assert.equal(device.mappings[0].rule.id, "specific");
  assert.deepEqual(Array.from(device.mappings[0].matches, match => [match.rule.id, match.priority]),
    [["general", "Alternative"], ["specific", "Preferred"]]);
  context.data.rules.push({ ...context.data.rules[1], id: "tie" });
  [device] = vm.runInContext("previewMappingRules(entries, compileMappingRules(data))", context);
  assert.equal(device.mappings[0].error, "Ambiguous rules; review required");
  assert.deepEqual(Array.from(device.mappings[0].matches, match => match.priority),
    ["Alternative", "Ambiguous", "Ambiguous"]);
  context.device = device;
  const html = vm.runInContext("renderMappingResults(device)", context);
  assert.match(html, /Alternative: onoff -> matter \(general\)/);
  assert.match(html, /Ambiguous: onoff -> matter \(specific\)/);
  assert.match(html, /Ambiguous: onoff -> matter \(tie\)/);
  context.data.rules[0].match.typo = "unexpected";
  assert.throws(() => vm.runInContext("compileMappingRules(data)", context), /Invalid mapping rule/);
});

test("mapping preview rejects invalid brightness ranges", () => {
  const context = loadApp();
  context.data = { schemaVersion: 1, rules: [{
    id: "level", match: { type: "Integer" }, role: "level", target: "matter",
    values: { min: 25, max: 25, scale: 0, step: 1 }
  }] };
  assert.throws(() => vm.runInContext("compileMappingRules(data)", context), /Invalid mapping rule/);
  context.data.rules[0].values.max = 255;
  context.data.rules[0].values.step = 0;
  assert.throws(() => vm.runInContext("compileMappingRules(data)", context), /Invalid mapping rule/);
});

test("import and edit expose configurable Matter types", async () => {
  const { context, element } = loadImport();
  context.file = { size: 100, text: async () => JSON.stringify([{
    id: "socket", name: "Socket", key: "0123456789abcdef",
    ip: "192.0.2.1", version: "3.4", category: "cz",
    mapping: { 1: { code: "switch_1", type: "Boolean" } }
  }]) };
  await vm.runInContext("startTinyTuyaImport(file)", context);
  const html = element("import-items").innerHTML;
  assert.match(html, /Matter type/);
  assert.match(html, /data-import-type/);

  const editHtml = fs.readFileSync(path.join(__dirname, "..", "web", "index.html"), "utf8");
  assert.match(editHtml, /id="device-type"/);
});

test("static web assets use revalidation and HTML stays uncached", () => {
  const server = fs.readFileSync(path.join(__dirname, "..", "main", "web_server.cpp"), "utf8");
  const auth = fs.readFileSync(path.join(__dirname, "..", "main", "web_auth.cpp"), "utf8");
  const assets = fs.readFileSync(path.join(__dirname, "..", "main", "web_assets.cpp"), "utf8");
  const cmake = fs.readFileSync(path.join(__dirname, "..", "main", "CMakeLists.txt"), "utf8");
  assert.match(server, /send_embedded_asset/);
  assert.match(auth, /send_embedded_asset/);
  assert.doesNotMatch(server, /uint32_t hash = 2166136261/);
  assert.doesNotMatch(auth, /static esp_err_t send_asset/);
  assert.match(assets, /public, max-age=86400, must-revalidate/);
  assert.match(assets, /304 Not Modified/);
  assert.match(assets, /Cache-Control", "no-cache/);
  assert.match(assets, /Accept-Encoding/);
  assert.match(assets, /Content-Encoding", "gzip/);
  assert.match(assets, /body_end - body_start/);
  assert.match(cmake, /WEB_GZIP_ASSETS/);
  assert.match(cmake, /gzip_web_asset\.py/);
});

test("navigation uses requested Material Symbols icons", () => {
  const html = fs.readFileSync(path.join(__dirname, "..", "web", "index.html"), "utf8");
  for (const icon of [
    "dashboard", "devices_other", "account_tree", "wifi", "matter",
    "troubleshoot", "settings", "system_update_alt"
  ]) {
    assert.match(html, new RegExp(`class="nav-icon material-symbols-outlined"[^>]*>${icon}</span>`));
  }
  assert.match(html, /fonts\.googleapis\.com\/css2\?family=Material\+Symbols\+Outlined/);
  assert.match(html, /<span class="nav-label">Overview<\/span>/);
  assert.match(html, /<span class="nav-label">Devices<\/span>/);
  assert.match(html, /<span class="nav-label">System<\/span>/);
  assert.doesNotMatch(html, /<span class="nav-label">Firmware<\/span>/);
});

test("device toolbar keeps import and export without a mapping preview button", () => {
  const { context, element } = loadImport();
  vm.runInContext("renderDevices()", context);
  const html = element("devices-page").innerHTML;
  assert.match(html, /Import devices\.json/);
  assert.match(html, /Export devices\.json/);
  assert.doesNotMatch(html, /Preview mapping rules/i);
});

test("import selects mapping rules by DP and omits unmatched mappings", async () => {
  const { context, element } = loadImport();
  context.file = { size: 100, text: async () => JSON.stringify([{
    id: "sica", name: "Sica", key: "0123456789abcdef", ip: "192.0.2.1",
    version: "3.5", category: "kg", product_id: "zrzxqyrpiatlbu56",
    mapping: {
      1: { code: "switch_1", type: "Boolean", values: {} },
      7: { code: "countdown_1", type: "Integer", values: {} },
      14: { code: "relay_status", type: "Enum", values: { range: ["power_off", "power_on", "last"] } },
      15: { code: "light_mode", type: "Enum", values: { range: ["relay", "pos", "none"] } }
    }
  }]) };
  await vm.runInContext("startTinyTuyaImport(file)", context);
  const html = element("import-items").innerHTML;
  assert.match(html, /class="import-mapping-table"/);
  assert.match(html, /<th>Enable<\/th><th>DP<\/th><th>Device Code<\/th><th>Target<\/th><th>Values<\/th>/);
  assert.match(html, /<td>1<\/td>\s*<td>switch_1<\/td>\s*<td>matter \(switch_onoff\)<\/td>/);
  assert.match(html, /<td>14<\/td>\s*<td>relay_status<\/td>\s*<td>web \(relay_status[^)]*\)<\/td>/);
  assert.match(html, /<td>15<\/td>\s*<td>light_mode<\/td>\s*<td>web \(light_mode\)<\/td>/);
  assert.match(html, /<td>7<\/td>\s*<td>countdown_1<\/td>\s*<td>none<\/td>\s*<td><\/td>/);
  assert.doesNotMatch(html, /DP profile/);
  const controls = [0, 1, 2].map(index => ({ checked: true, dataset: { importMapping: String(index) } }));
  const row = {
    dataset: { importIndex: "0" },
    querySelector: selector => selector === "[data-import-selected]" ? { checked: true } : null,
    querySelectorAll: selector => selector === "[data-import-mapping]" ? controls : []
  };
  context.document.querySelectorAll = selector => selector === "#import-items .import-item" ? [row] : [];
  let saved;
  context.postDevice = async device => { saved = device; return { ok: true, connected: true }; };
  context.loadRealData = async () => true;
  context.renderAll = () => {};
  await vm.runInContext("submitTinyTuyaImport({ preventDefault() {} })", context);
  assert.deepEqual(Array.from(saved.dpIds), [1, 14, 15]);
  assert.equal(saved.mappings[1].values.previous, "memory");
  assert.equal(Object.hasOwn(saved, "profile"), false);
});

test("import submits only checked DPs and requires the switch", async () => {
  const { context } = loadImport();
  const controls = [
    { checked: false, dataset: { importMapping: "0" } },
    { checked: true, dataset: { importMapping: "1" } },
    { checked: false, dataset: { importMapping: "2" } }
  ];
  const row = {
    dataset: { importIndex: "0" },
    querySelector: () => ({ checked: true }),
    querySelectorAll: () => controls
  };
  context.document.querySelectorAll = () => [row];
  context.session = { items: [{
    id: "device", name: "Device", key: "0123456789abcdef", ip: "192.0.2.1", version: "3.4",
    resolvedMappings: [
      { dp: 1, role: "onoff", values: { on: true, off: false } },
      { dp: 2, role: "level", values: { min: 25, max: 255, scale: 0, step: 1 } },
      { dp: 14, role: "relay_status", values: { off: "off", on: "on", previous: "memory" } }
    ]
  }], messages: [], skipped: 0, running: false };
  vm.runInContext("importSession = session", context);
  const saved = [];
  context.postDevice = async device => { saved.push(device); return { ok: true, connected: true }; };
  context.loadRealData = async () => true;
  context.renderAll = () => {};
  await vm.runInContext("submitTinyTuyaImport({ preventDefault() {} })", context);
  assert.equal(saved.length, 0);
  controls[0].checked = true;
  await vm.runInContext("submitTinyTuyaImport({ preventDefault() {} })", context);
  assert.deepEqual(Array.from(saved[0].dpIds), [1, 2]);
  assert.deepEqual(Array.from(saved[0].mappings, mapping => mapping.role), ["onoff", "level"]);
});

test("restoring a manual device preserves its type and DPs without adding mappings", async () => {
  const { context } = loadImport();
  const row = {
    dataset: { importIndex: "0" },
    querySelector: () => ({ checked: true }),
    querySelectorAll: () => []
  };
  context.document.querySelectorAll = () => [row];
  context.session = { items: [{
    id: "device", name: "Device", key: "0123456789abcdef", ip: "192.0.2.1", version: "3.4",
    type: "outlet", dpIds: [1, 3], resolvedMappings: []
  }], messages: [], skipped: 0, running: false };
  vm.runInContext("importSession = session", context);
  let saved;
  context.postDevice = async device => { saved = device; return { ok: true, connected: true }; };
  context.loadRealData = async () => true;
  context.renderAll = () => {};
  await vm.runInContext("submitTinyTuyaImport({ preventDefault() {} })", context);
  assert.equal(saved.type, "outlet");
  assert.deepEqual(Array.from(saved.dpIds), [1, 3]);
  assert.equal(Object.hasOwn(saved, "mappings"), false);
});

test("edit mapping table restores complete onoff values", () => {
  const editor = {
    hidden: true,
    innerHTML: "",
    replaceChildren() { this.innerHTML = ""; },
    querySelectorAll: () => []
  };
  const context = loadApp();
  const getElementById = context.document.getElementById;
  context.document.getElementById = id => id === "device-mapping-editor"
    ? editor : getElementById(id);
  context.device = {
    mappings: [{ dp: 1, role: "onoff", values: { on: true, off: false } }]
  };
  vm.runInContext("renderDeviceMappingEditor(device)", context);
  assert.match(editor.innerHTML, /&quot;on&quot;:true,&quot;off&quot;:false/);
});

test("edit mapping table restores complete relay enum values", () => {
  const editor = {
    hidden: true,
    innerHTML: "",
    replaceChildren() { this.innerHTML = ""; },
    querySelectorAll: () => []
  };
  const context = loadApp();
  const getElementById = context.document.getElementById;
  context.document.getElementById = id => id === "device-mapping-editor"
    ? editor : getElementById(id);
  context.device = {
    mappings: [{
      dp: 38,
      role: "relay_status",
      values: { off: "0", on: "1", previous: "2" }
    }]
  };
  vm.runInContext("renderDeviceMappingEditor(device)", context);
  assert.equal(editor.hidden, false);
  assert.match(editor.innerHTML, /data-edit-mapping-values value="\{&quot;off&quot;:&quot;0&quot;,&quot;on&quot;:&quot;1&quot;,&quot;previous&quot;:&quot;2&quot;\}"/);
});

test("editable device mapping table collects DP, role and values", () => {
  const relayRow = {
    closest: () => relayRow,
    querySelector: selector => ({
      "[data-edit-mapping-enabled]": { checked: true },
      "[data-edit-mapping-dp]": { value: "38" },
      "[data-edit-mapping-role]": { value: "relay_status" },
      "[data-edit-mapping-values]": { value: '{"off":"0","on":"1","previous":"2"}' }
    })[selector]
  };
  const onoffRow = {
    closest: () => onoffRow,
    querySelector: selector => ({
      "[data-edit-mapping-enabled]": { checked: true },
      "[data-edit-mapping-dp]": { value: "1" },
      "[data-edit-mapping-role]": { value: "onoff" },
      "[data-edit-mapping-values]": { value: '{"on":true,"off":false}' }
    })[selector]
  };
  const editor = { hidden: false, querySelectorAll: () => [onoffRow, relayRow] };
  const context = loadApp();
  const getElementById = context.document.getElementById;
  context.document.getElementById = id => id === "device-mapping-editor"
    ? editor : getElementById(id);
  const result = vm.runInContext("collectEditableDeviceMappings()", context);
  assert.deepEqual(Array.from(result.dpIds), [1, 38]);
  const relay = Array.from(result.mappings).find(mapping => mapping.role === "relay_status");
  assert.equal(relay.values.on, "1");
});

test("brightness associates only with an unambiguous switch", () => {
  const context = loadApp();
  context.rules = mappingRulesDocument;
  context.entries = [{
    category: "dj", product_id: "wnqaw70uBCsDqgZT",
    mapping: {
      1: { code: "switch_led", type: "Boolean" },
      3: { code: "bright_value", type: "Integer", values: { min: 25, max: 255, scale: 0, step: 1 } }
    }
  }];
  const result = vm.runInContext("selectedRuleMappings(previewMappingRules(entries, compileMappingRules(rules))[0])", context);
  assert.deepEqual(Array.from(result, item => item.role), ["onoff", "level"]);
  context.entries[0].mapping[2] = { code: "switch_1", type: "Boolean" };
  const ambiguous = vm.runInContext("selectedRuleMappings(previewMappingRules(entries, compileMappingRules(rules))[0])", context);
  assert.deepEqual(Array.from(ambiguous, item => item.role), ["onoff", "onoff"]);
});

test("device export downloads a restorable file with local keys after confirmation", async () => {
  const { context, element } = loadImport();
  const entries = [
    { id: "socket", key: "0123456789abcdef", name: "Socket", ip: "192.0.2.1",
      version: "3.4", janus: { schemaVersion: 1, type: "outlet", dpIds: [1, 3] } },
    { id: "light", key: "fedcba9876543210", name: "Light", ip: "192.0.2.2",
      version: "3.5", janus: { schemaVersion: 1, type: "dimmable", dpIds: [1, 2],
        mappings: [{ dp: 1, role: "onoff", values: { on: true, off: false } },
          { dp: 2, role: "level", values: { min: 25, max: 255, scale: 0, step: 1 } }] } }
  ];
  let confirmed = false;
  let confirmation;
  let blob;
  let downloaded;
  const requests = [];
  context.window.confirm = text => { confirmation = text; return confirmed; };
  context.Blob = Blob;
  context.URL = { createObjectURL: value => { blob = value; return "blob:test"; }, revokeObjectURL() {} };
  context.document.body.appendChild = () => {};
  context.document.createElement = () => ({
    click() { downloaded = { href: this.href, name: this.download }; }, remove() {}
  });
  context.fetch = async (url, options) => {
    requests.push({ url, options });
    return { ok: true, json: async () => entries };
  };
  await vm.runInContext("exportDevices()", context);
  assert.match(confirmation, /unencrypted.*local keys/i);
  assert.equal(requests.length, 0);
  confirmed = true;
  await vm.runInContext("exportDevices()", context);
  const request = requests.find(item => item.url === "/api/devices/export");
  assert.equal(request.options.method, "POST");
  assert.equal(request.options.headers["X-Bridge-Request"], "1");
  assert.equal(request.options.cache, "no-store");
  assert.deepEqual(downloaded, { href: "blob:test", name: "devices.json" });
  const exported = JSON.parse(await blob.text());
  assert.deepEqual(exported, entries);

  context.file = { size: blob.size, text: () => blob.text() };
  context.fetch = async url => ({ ok: true, json: async () =>
    url === "/api/devices" ? { devices: [] }
      : url === "/api/mapping-rules" ? mappingRulesDocument : {} });
  await vm.runInContext("startTinyTuyaImport(file)", context);
  const html = element("import-items").innerHTML;
  assert.match(html, /Manual configuration: outlet, DPs 1, 3/);
  assert.match(html, /Manual configuration: dimmable, DPs 1, 2/);
  const imported = vm.runInContext("importSession.items", context);
  assert.equal(imported[0].key, entries[0].key);
  assert.equal(imported[1].key, entries[1].key);
  assert.deepEqual(Array.from(imported[1].dpIds), [1, 2]);
});

test("device export fails instead of downloading an incomplete or unconfirmed backup", async () => {
  const { context, element } = loadImport();
  let downloads = 0;
  context.window.confirm = () => true;
  context.console = { warn() {} };
  context.Blob = Blob;
  context.URL = { createObjectURL: () => { downloads++; } };
  context.fetch = async url => ({ ok: true, json: async () =>
    url === "/api/profiles" ? { profiles: [] } : [
      { id: "broken", key: "0123456789abcdef", name: "Broken", ip: "192.0.2.1", version: "3.4" }
    ] });
  await vm.runInContext("exportDevices()", context);
  assert.equal(downloads, 0);
  assert.match(element("toast").textContent, /Unable to export/i);
  assert.equal(element("export-button").disabled, false);
});

test("Janus import rejects unavailable or changed profiles instead of altering mappings", () => {
  const context = loadApp();
  context.entries = [{ id: "light", key: "0123456789abcdef", name: "Light",
    ip: "192.0.2.1", version: "3.5", janus: {
      schemaVersion: 1, type: "dimmable", profile: "dimmer", profileFingerprint: 10, dpIds: [1, 2]
    } }];
  context.profiles = [{ id: "dimmer", type: "dimmable", fingerprint: 11, dpIds: [1, 2] }];
  const plan = vm.runInContext("collectTinyTuyaDevices(entries, [], profiles)", context);
  assert.equal(plan.items.length, 0);
  assert.match(plan.messages[0], /profiles are no longer supported/);
});

test("import reads a selected device file and reaches the review", async () => {
  const { context, element } = loadImport();
  context.fetch = async url => ({
    ok: true, json: async () => url === "/api/devices" ? { devices: [] } :
      url === "/api/profiles" ? { profiles: [{
        id: "outlet_dp1", name: "Outlet DP 1", type: "outlet", dpIds: [1],
        mappings: [{ role: "onoff", dp: 1, report: true, command: true }]
      }] } : url === "/api/categories" ? categoryMappings : url === "/api/mapping-rules" ? mappingRulesDocument : {}
  });
  context.file = {
    size: 100,
    text: async () => JSON.stringify([{
      id: "socket", name: "Socket", key: "0123456789abcdef",
      ip: "192.0.2.1", version: "3.4", category: "cz",
      mapping: { 1: { code: "switch_1", type: "Boolean" } }
    }])
  };
  await vm.runInContext("startTinyTuyaImport(file)", context);
  assert.match(element("import-status").textContent, /1 to review/);
  assert.match(element("import-items").innerHTML, /Socket/);
  assert.match(element("import-items").innerHTML, /<th>Enable<\/th>/);
  assert.match(element("import-items").innerHTML, /<td>1<\/td>\s*<td>switch_1<\/td>/);
  assert.equal(element("import-submit").disabled, false);
});

test("import reviews matching rules and applies the preferred mappings", async () => {
  const { context, element } = loadImport();
  const defaultFetch = context.fetch;
  const rules = JSON.parse(fs.readFileSync(path.join(__dirname, "..", "profiles", "mapping_rules.json"), "utf8"));
  rules.rules.push({
    id: "specific_switch", match: { product_id: "zrzxqyrpiatlbu56",
      codePattern: "^switch_1$", type: "Boolean" },
    role: "onoff", target: "matter", values: { on: true, off: false }
  });
  context.fetch = async (url, options) => url === "/api/mapping-rules"
    ? { ok: true, json: async () => rules } : defaultFetch(url, options);
  context.file = { size: 100, text: async () => JSON.stringify([{
    id: "switch", name: "<Sica>", key: "0123456789abcdef",
    ip: "192.0.2.1", version: "3.5", category: "kg", product_id: "zrzxqyrpiatlbu56",
    mapping: {
      1: { code: "switch_1", type: "Boolean" },
      14: { code: "relay_status", type: "Enum", values: { range: ["power_off", "power_on", "last"] } },
      15: { code: "light_mode", type: "Enum", values: { range: ["relay", "pos", "none"] } }
    }
  }]) };
  await vm.runInContext("startTinyTuyaImport(file)", context);
  const html = element("import-items").innerHTML;
  assert.match(html, /&lt;Sica&gt;/);
  assert.match(html, /<td>matter \(specific_switch\)<\/td>/);
  assert.match(html, /<td>matter \(specific_switch\)<\/td>/);
  assert.match(html, /<td>web \(relay_status[^)]*\)<\/td>/);
  assert.match(html, /<td>web \(light_mode\)<\/td>/);
  assert.match(html, /Range differs; verify locally/);
  assert.doesNotMatch(html, /0123456789abcdef/);

  const row = { dataset: { importIndex: "0" },
    querySelector: selector => selector === "[data-import-selected]" ? { checked: true } : null,
    querySelectorAll: () => [0, 1, 2].map(index => ({ checked: true, dataset: { importMapping: String(index) } })) };
  context.document.querySelectorAll = selector => selector === "#import-items .import-item" ? [row] : [];
  let saved;
  context.postDevice = async device => { saved = device; return { ok: true, connected: true }; };
  context.loadRealData = async () => true;
  context.renderAll = () => {};
  await vm.runInContext("submitTinyTuyaImport({ preventDefault() {} })", context);
  assert.equal(Object.hasOwn(saved, "profile"), false);
  assert.deepEqual(Array.from(saved.dpIds), [1, 14, 15]);
  assert.equal(saved.mappings[1].values.previous, "memory");
  assert.equal(Object.prototype.hasOwnProperty.call(saved, "rulePreview"), false);
  assert.equal(Object.prototype.hasOwnProperty.call(saved, "mapping"), false);
});

test("import stops when mapping rules are unavailable", async () => {
  const { context, element } = loadImport();
  const defaultFetch = context.fetch;
  context.console = { warn() {} };
  context.fetch = async (url, options) => url === "/api/mapping-rules"
    ? { ok: false, status: 503 } : defaultFetch(url, options);
  context.file = { size: 100, text: async () => JSON.stringify([{
    id: "switch", name: "Switch", key: "0123456789abcdef",
    ip: "192.0.2.1", version: "3.5", mapping: { 1: { code: "switch_1", type: "Boolean" } }
  }]) };
  await vm.runInContext("startTinyTuyaImport(file)", context);
  assert.match(element("import-status").textContent, /Unable to load mapping rules/);
  assert.equal(element("import-submit").disabled, true);
});

test("import retains missing network data for review without starting LAN discovery", async () => {
  const { context, element } = loadImport();
  const fetch = context.fetch;
  const requests = [];
  context.fetch = async (...args) => {
    requests.push(args[0]);
    return fetch(...args);
  };
  context.file = {
    size: 200,
    text: async () => JSON.stringify([
      { id: "complete", key: "0123456789abcdef", ip: "192.0.2.1", version: "3.5",
        mapping: { 1: { code: "switch_1", type: "Boolean" } } },
      { id: "missing-ip", key: "0123456789abcdef", version: "3.5",
        mapping: { 1: { code: "switch_1", type: "Boolean" } } },
      { id: "missing-version", key: "0123456789abcdef", ip: "192.0.2.2",
        mapping: { 1: { code: "switch_1", type: "Boolean" } } }
    ])
  };
  await vm.runInContext("startTinyTuyaImport(file)", context);
  assert.match(element("import-status").textContent, /3 to review; 0 skipped/);
  assert.match(element("import-items").innerHTML, /complete/);
  assert.match(element("import-items").innerHTML, /missing-ip/);
  assert.match(element("import-items").innerHTML, /missing-version/);
  assert.match(element("import-items").innerHTML, /data-import-ip/);
  assert.match(element("import-items").innerHTML, /data-import-version/);
  assert.doesNotMatch(element("import-items").innerHTML, /data-import-inspect/);
  assert.ok(requests.every(url => ["/api/devices", "/api/status", "/api/profiles", "/api/categories",
    "/api/mapping-rules"].includes(url)));
});

test("import validates and saves manually entered network data", async () => {
  const { context } = loadImport();
  const controls = {
    "[data-import-selected]": { checked: true },
    "[data-import-profile]": { value: "" },
    "[data-import-type]": { value: "onoff" },
    "[data-import-dps]": { value: "1" }
  };
  const row = { dataset: { importIndex: "0" }, querySelector: selector => controls[selector],
    querySelectorAll: () => [{ checked: true, dataset: { importMapping: "0" } }] };
  context.document.querySelectorAll = selector => selector === "#import-items .import-item" ? [row] : [];
  context.session = { items: [{ id: "device", name: "Device", key: "0123456789abcdef",
    ip: "", version: "", resolvedMappings: [{ dp: 1, role: "onoff", values: { on: true, off: false } }] }],
    messages: [], skipped: 0, running: false };
  context.row = row;
  vm.runInContext("importSession = session", context);
  const saved = [];
  context.postDevice = async device => { saved.push(device); return { ok: true, connected: true }; };
  context.loadRealData = async () => true;
  await vm.runInContext("submitTinyTuyaImport({ preventDefault() {} })", context);
  assert.equal(saved.length, 0);
  assert.match(context.document.getElementById("toast").textContent, /valid IP address/);
  context.edit = (selector, value) => ({ target: {
    value, closest: () => row, matches: candidate => candidate === selector
  } });
  vm.runInContext('updateImportNetworkField(edit("[data-import-ip]", " 192.0.2.10 "))', context);
  vm.runInContext('updateImportNetworkField(edit("[data-import-version]", "3.5"))', context);
  await vm.runInContext("submitTinyTuyaImport({ preventDefault() {} })", context);
  assert.equal(saved.length, 1);
  assert.equal(saved[0].ip, "192.0.2.10");
  assert.equal(saved[0].version, "3.5");
});

test("import reports invalid and oversized files", async () => {
  for (const [file, expected] of [
    [{ size: 1, text: async () => "{" }, /Unable to read the JSON file/],
    [{ size: 5 * 1024 * 1024 + 1, text: async () => { throw new Error("should not read"); } }, /5 MB limit/]
  ]) {
    const { context, element } = loadImport();
    context.file = file;
    await vm.runInContext("startTinyTuyaImport(file)", context);
    assert.match(element("import-status").textContent, expected);
    assert.equal(element("import-submit").disabled, true);
  }
});

test("TinyTuya import skips duplicates and unsupported entries but retains missing network data", () => {
  const context = loadApp();
  context.rules = mappingRulesDocument;
  const key = "0123456789abcdef";
  const mapping = { 1: { code: "switch_1", type: "Boolean" } };
  context.entries = [
    { id: "existing", name: "Ya existe", key },
    { id: "new-1", name: "Lampara", key, mapping, ip: "192.168.1.30", version: 3.5 },
    { id: "new-1", name: "Duplicado", key, ip: "192.168.1.31", version: "3.4" },
    { id: "new-2", name: "Interruptor", key, mapping },
    { id: "missing", name: "Sin red", key, mapping },
    { id: "child", name: "Hijo", key, sub: true },
    { id: "old", name: "Antiguo", key, version: "3.2" },
    { id: "bad-key", name: "Sin clave", key: "short" }
  ];
  context.existing = [{ id: "existing" }];
  context.plan = vm.runInContext("collectTinyTuyaDevices(entries, existing, compileMappingRules(rules))", context);
  assert.equal(context.plan.items.length, 3);
  assert.equal(context.plan.skipped, 5);
  assert.equal(context.plan.items[0].version, "3.5");
  assert.equal(context.plan.items[1].ip, "");
  assert.equal(context.plan.items[1].version, "");
  assert.doesNotMatch(context.plan.messages.join(" "), /0123456789abcdef/);
});

test("TinyTuya import suggests known categories and boolean switch DPs", () => {
  const context = loadApp();
  context.rules = mappingRulesDocument;
  const key = "0123456789abcdef";
  context.entries = [
    { id: "switch", key, category: "tdq", mapping: {
      3: { code: "switch_2", type: "Boolean" },
      1: { code: "switch_1", type: "Boolean" },
      9: { code: "countdown_1", type: "Integer" },
      10: { code: "switch_type", type: "Enum" }
    } },
    { id: "socket", key, category: "cz", mapping: { 5: { code: "switch_1", type: "boolean" } } },
    { id: "light", key, category: "dj", mapping: { 20: { code: "switch_led", type: "Boolean" } } },
    { id: "unknown", key, category: "unknown", mapping: { 1: { code: "switch_1", type: "Integer" } } },
    { id: "wall-switch", key, category: "kg", mapping: { 1: { code: "switch_1", type: "Boolean" } } },
    { id: "ambient", key, category: "fwl", mapping: { 1: { code: "switch_led", type: "Boolean" } } }
  ];
  context.plan = vm.runInContext("collectTinyTuyaDevices(entries, [], compileMappingRules(rules))", context);
  assert.equal(context.plan.items[0].type, "onoff");
  assert.deepEqual(Array.from(context.plan.items[0].dpIds), [1, 3]);
  assert.equal(context.plan.items[1].type, "outlet");
  assert.deepEqual(Array.from(context.plan.items[1].dpIds), [5]);
  assert.equal(context.plan.items[2].type, "onoff");
  assert.deepEqual(Array.from(context.plan.items[2].dpIds), [20]);
  assert.equal(context.plan.items[3].type, "onoff");
  assert.deepEqual(Array.from(context.plan.items[3].dpIds), [1]);
  assert.equal(context.plan.items[4].type, "onoff");
  assert.equal(context.plan.skipped, 1);
});

test("generic rules apply regardless of category", () => {
  const context = loadApp();
  context.rules = mappingRulesDocument;
  const key = "0123456789abcdef";
  context.entries = ["kt", "fsd", "tgq", "sp"].map((category, index) => ({
    id: `device-${index}`, name: `Device ${index}`, key, category,
    mapping: { 1: { code: "switch_1", type: "Boolean" } }
  }));
  context.plan = vm.runInContext("collectTinyTuyaDevices(entries, [], compileMappingRules(rules))", context);
  assert.equal(context.plan.items.length, 4);
  assert.equal(context.plan.skipped, 0);
  assert.doesNotMatch(context.plan.messages.join(" "), /0123456789abcdef/);
});

test("all categories in the referenced Tuya list have an explicit compatibility classification", () => {
  const context = loadApp();
  for (const [type, categories] of [
    ["onoff", "kg dj dd fwl dc xdd fwd"],
    ["outlet", "cz pc"],
    ["unsupported", "kt cwysj qn sd fs cl kj cs clkg jdcljqr wk dlq ckmkzq wsdcg mcs ywbj rqbj pir sj pm25 hps sos ldcg ms sp sgbj zd co2bj cobj jqbj jwbj voc ylcg fsd gyd jsq tgkg tgq tyndj ykq bh kfj zndb"]
  ]) {
    for (const category of categories.split(" ")) {
      context.entry = { category };
      const suggestion = vm.runInContext("suggestTinyTuyaDevice(entry)", context);
      assert.equal(suggestion.unsupported, type === "unsupported", category);
      assert.equal(suggestion.type, type === "unsupported" ? "" : type, category);
    }
  }
});

test("TinyTuya import skips missing mappings and limits configured DPs", () => {
  const context = loadApp();
  context.rules = mappingRulesDocument;
  context.entries = [
    { id: "missing", key: "0123456789abcdef" },
    { id: "many", key: "0123456789abcdef", mapping: Object.fromEntries(
      [1, 2, 3, 4, 5].map(id => [id, { code: `switch_${id}`, type: "Boolean" }])
    ) }
  ];
  context.plan = vm.runInContext("collectTinyTuyaDevices(entries, [], compileMappingRules(rules))", context);
  assert.equal(context.plan.skipped, 1);
  assert.deepEqual(Array.from(context.plan.items[0].dpIds), [1, 2, 3, 4]);
});

test("import stops and reports when a device change requires recovery", async () => {
  const { context, element } = loadImport();
  const rows = [0, 1].map(index => ({
    dataset: { importIndex: String(index) },
    querySelector: selector => ({
      "[data-import-selected]": { checked: true },
      "[data-import-profile]": { value: "" },
      "[data-import-type]": { value: "onoff" },
      "[data-import-dps]": { value: "1" }
    })[selector],
    querySelectorAll: () => [{ checked: true, dataset: { importMapping: "0" } }]
  }));
  context.document.querySelectorAll = selector => selector === "#import-items .import-item" ? rows : [];
  context.session = { items: [
    { id: "first", name: "First", key: "0123456789abcdef", ip: "192.0.2.1", version: "3.4",
      resolvedMappings: [{ dp: 1, role: "onoff", values: { on: true, off: false } }] },
    { id: "second", name: "Second", key: "0123456789abcdef", ip: "192.0.2.2", version: "3.4",
      resolvedMappings: [{ dp: 1, role: "onoff", values: { on: true, off: false } }] }
  ], messages: [], skipped: 0, running: false };
  vm.runInContext("importSession = session", context);
  let attempts = 0;
  context.postDevice = async () => { attempts++; return { ok: false, error: "device_change_uncertain" }; };
  context.loadRealData = async () => false;
  await vm.runInContext("submitTinyTuyaImport({ preventDefault() {} })", context);
  assert.equal(attempts, 1);
  assert.match(context.session.messages.join(" "), /uncertain.*restart/i);
  assert.match(element("import-status").textContent, /Skipped: 1/);
});

test("TinyTuya import validates input and safely shortens UTF-8 names", () => {
  const context = loadApp();
  context.rules = mappingRulesDocument;
  assert.throws(() => vm.runInContext("collectTinyTuyaDevices({}, [])", context),
    /device list/);
  context.entries = [
    { id: "valid", name: "Luz " + "á".repeat(20), key: "0123456789abcdef", ip: "300.1.1.1", version: "3.3",
      mapping: { 1: { code: "switch_1", type: "Boolean" } } },
    { id: "x".repeat(32), name: "ID largo", key: "0123456789abcdef" }
  ];
  context.plan = vm.runInContext("collectTinyTuyaDevices(entries, [], compileMappingRules(rules))", context);
  assert.equal(context.plan.items.length, 1);
  assert.equal(context.plan.items[0].ip, "");
  assert.equal(context.plan.items[0].shortened, true);
  assert.ok(new TextEncoder().encode(context.plan.items[0].name).length <= 31);
  assert.equal(context.plan.skipped, 1);
});

test("manual device names must fit in 31 UTF-8 bytes", async () => {
  let submit;
  const elements = new Map();
  const element = id => {
    if (!elements.has(id)) {
      elements.set(id, {
        value: "",
        classList: { add() {}, remove() {} },
        addEventListener(event, callback) {
          if (id === "device-form" && event === "submit") submit = callback;
        }
      });
    }
    return elements.get(id);
  };
  const button = { disabled: false };
  const context = loadApp({
    getElementById: element,
    querySelector: () => button
  });
  let requests = 0;
  const messages = [];
  context.fetch = async () => { requests++; throw new Error("offline"); };
  context.showToast = message => messages.push(message);
  element("device-ip").value = "192.0.2.1";
  element("device-key").value = "0123456789abcdef";

  element("device-name").value = "á".repeat(16);
  await submit({ preventDefault() {} });
  assert.equal(requests, 0);
  assert.match(messages.at(-1), /31 bytes/);

  element("device-name").value = "á".repeat(15) + "x";
  await submit({ preventDefault() {} });
  assert.equal(requests, 0);
  assert.match(messages.at(-1), /Select the Tuya version/);
  element("device-version").value = "3.3";
  await submit({ preventDefault() {} });
  assert.equal(requests, 1);
});

test("manual device DP IDs are validated before saving", async () => {
  let submit;
  const elements = new Map();
  const element = id => {
    if (!elements.has(id)) elements.set(id, {
      value: "",
      classList: { add() {}, remove() {} },
      addEventListener(event, callback) {
        if (id === "device-form" && event === "submit") submit = callback;
      }
    });
    return elements.get(id);
  };
  const context = loadApp({ getElementById: element, querySelector: () => ({ disabled: false }) });
  const messages = [];
  const saved = [];
  context.showToast = message => messages.push(message);
  context.postDevice = async device => { saved.push(device); return { ok: true, connected: true }; };
  context.closeDeviceModal = () => {};
  context.loadRealData = async () => false;
  element("device-name").value = "Test";
  element("device-ip").value = "192.0.2.1";
  element("device-key").value = "0123456789abcdef";
  element("device-version").value = "3.3";
  element("device-dp-count").value = "2";
  for (const value of ["65536", "65537", "1,1", "1,2,3", "1,"]) {
    element("device-dp-ids").value = value;
    await submit({ preventDefault() {} });
    assert.equal(saved.length, 0);
    assert.match(messages.at(-1), /DP IDs/);
  }
  element("device-dp-ids").value = "2";
  await submit({ preventDefault() {} });
  assert.deepEqual(Array.from(saved[0].dpIds), [2, 3]);
});

test("editing a device keeps the existing key when the key field is blank", async () => {
  let submit;
  const elements = new Map();
  const element = id => {
    if (!elements.has(id)) elements.set(id, {
      value: "",
      hidden: id === "device-mapping-editor",
      classList: { add() {}, remove() {} },
      addEventListener(event, callback) {
        if (id === "device-form" && event === "submit") submit = callback;
      }
    });
    return elements.get(id);
  };
  const context = loadApp({ getElementById: element, querySelector: () => ({ disabled: false }) });
  const saved = [];
  context.showToast = () => {};
  context.postDevice = async device => { saved.push(device); return { ok: true, connected: true }; };
  context.closeDeviceModal = () => {};
  context.loadRealData = async () => false;
  element("device-index").value = "0";
  element("device-name").value = "Existing";
  element("device-ip").value = "192.0.2.1";
  element("device-id").value = "device";
  element("device-key").value = "";
  element("device-version").value = "3.5";
  element("device-type").value = "onoff";
  element("device-dp-count").value = "1";
  element("device-dp-ids").value = "1";
  await submit({ preventDefault() {} });
  assert.equal(saved.length, 1);
  assert.equal(saved[0].key, "");
  assert.equal(saved[0].index, 0);
});

test("manual device save rejects invalid IPv4 addresses before sending", async () => {
  let submit;
  const elements = new Map();
  const element = id => {
    if (!elements.has(id)) elements.set(id, {
      value: "",
      classList: { add() {}, remove() {} },
      addEventListener(event, callback) {
        if (id === "device-form" && event === "submit") submit = callback;
      }
    });
    return elements.get(id);
  };
  const context = loadApp({ getElementById: element, querySelector: () => ({ disabled: false }) });
  const messages = [];
  let sent = 0;
  context.showToast = message => messages.push(message);
  context.postDevice = async () => { sent++; return { ok: false }; };
  element("device-name").value = "Test";
  element("device-key").value = "0123456789abcdef";
  element("device-version").value = "3.3";
  for (const ip of ["999.999.999.999", "0.0.0.0", "255.255.255.255", "192.168.100.123extra"]) {
    element("device-ip").value = ip;
    await submit({ preventDefault() {} });
    assert.equal(sent, 0);
    assert.match(messages.at(-1), /valid IPv4/);
  }
  element("device-ip").value = "192.0.2.1";
  await submit({ preventDefault() {} });
  assert.equal(sent, 1);
});

test("duplicate TinyTuya entries complement network data only with matching keys", () => {
  const context = loadApp();
  context.rules = mappingRulesDocument;
  const mapping = { 1: { code: "switch_1", type: "Boolean" } };
  context.entries = [
    { id: "same", key: "0123456789abcdef", mapping },
    { id: "same", key: "0123456789abcdef", ip: "192.0.2.10" },
    { id: "same", key: "0123456789abcdef", version: "3.5" },
    { id: "different", key: "0123456789abcdef", mapping },
    { id: "different", key: "fedcba9876543210", ip: "192.0.2.11", version: "3.4" }
  ];
  context.plan = vm.runInContext("collectTinyTuyaDevices(entries, [], compileMappingRules(rules))", context);
  assert.equal(context.plan.items.length, 2);
  assert.equal(context.plan.skipped, 3);
  assert.equal(context.plan.items[0].ip, "192.0.2.10");
  assert.equal(context.plan.items[0].version, "3.5");
  assert.equal(context.plan.items[1].ip, "");
  assert.equal(context.plan.items[1].version, "");
});

test("import DP IDs must be distinct and within the supported range", () => {
  const context = loadApp();
  for (const [value, valid] of [
    ["1, 2, 65535", true], ["0", false], ["1,1", false],
    ["65536", false], ["1,2,3,4,5", false], ["1,", false]
  ]) {
    context.value = value;
    assert.equal(vm.runInContext("parseImportDps(value) !== null", context), valid);
  }
});

test("device save reports duplicate and capacity conflicts", async () => {
  const context = loadApp();
  context.device = { id: "sample", key: "0123456789abcdef" };
  for (const error of ["duplicate_device", "capacity"]) {
    context.fetch = async (url, options) => {
      assert.equal(url, "/api/devices");
      assert.equal(options.method, "POST");
      assert.equal(JSON.parse(options.body).id, "sample");
      return { ok: false, status: 409, json: async () => ({ error }) };
    };
    const result = await vm.runInContext("postDevice(device)", context);
    assert.equal(result.ok, false);
    assert.equal(result.error, error);
  }
});

test("device save exposes recovery errors for edits and imports", async () => {
  const context = loadApp();
  for (const error of ["device_change_restored", "device_change_uncertain", "device_restart_required"]) {
    context.fetch = async () => ({ ok: false, status: 500, json: async () => ({ error }) });
    const result = await vm.runInContext("postDevice({})", context);
    assert.equal(result.error, error);
    context.error = error;
    const message = vm.runInContext("deviceChangeRecoveryMessage(error)", context);
    assert.match(message, /restart/i);
    if (error === "device_change_restored") assert.match(message, /previous configuration was restored/i);
    if (error === "device_change_uncertain") assert.match(message, /uncertain/i);
  }
});

test("device save reports offline devices and rejects unconfirmed success responses", async () => {
  const context = loadApp();
  context.device = { id: "sample", key: "0123456789abcdef" };
  context.fetch = async () => ({
    ok: true, json: async () => ({ ok: true, connected: false })
  });
  const result = await vm.runInContext("postDevice(device)", context);
  assert.equal(result.ok, true);
  assert.equal(result.connected, false);

  context.fetch = async () => ({ ok: true, json: async () => ({}) });
  await assert.rejects(vm.runInContext("postDevice(device)", context), /Invalid save response/);
});

function matterPageContext() {
  const context = loadApp();
  function element(initial = "") {
    let text = initial;
    let html = "";
    return {
      className: "",
      textWrites: 0,
      htmlWrites: 0,
      replacements: 0,
      get textContent() { return text; },
      set textContent(value) { text = value; html = value; this.textWrites++; },
      get innerHTML() { return html; },
      set innerHTML(value) { html = value; this.htmlWrites++; },
      replaceChildren() { this.replacements++; }
    };
  }
  const elements = {
    "firmware-version": element(),
    "matter-page": element(),
    "matter-qr": element(),
    "matter-payload": element("Loading..."),
    "pairing-code": element("Loading..."),
    "commissioning-badge": element()
  };
  context.document.getElementById = id => elements[id] || null;
  const generated = [];
  context.QRCode = function(container, options) { generated.push({ container, text: options.text }); };
  context.QRCode.CorrectLevel = { M: 0 };
  context.window.QRCode = context.QRCode;
  return { context, elements, generated };
}

test("Matter refresh preserves the page and QR until their data changes", async () => {
  const { context, elements, generated } = matterPageContext();
  let data = { manual: "123", qr: "MT:TEST", windowOpen: false };
  context.fetch = async () => ({ ok: true, json: async () => data });

  await vm.runInContext("refreshMatter()", context);
  const badgeWrites = elements["commissioning-badge"].htmlWrites;
  const manualWrites = elements["pairing-code"].textWrites;
  vm.runInContext("renderMatter()", context);
  await new Promise(resolve => setImmediate(resolve));
  assert.equal(elements["matter-page"].htmlWrites, 0);
  assert.equal(elements["matter-qr"].replacements, 1);
  assert.equal(generated.length, 1);
  assert.equal(elements["pairing-code"].textWrites, manualWrites);
  assert.equal(elements["commissioning-badge"].htmlWrites, badgeWrites);

  data = { ...data, windowOpen: true };
  await vm.runInContext("refreshMatter()", context);
  assert.match(elements["commissioning-badge"].innerHTML, /Window open/);
  assert.equal(generated.length, 1);

  data = { ...data, manual: "456", qr: "MT:NEW" };
  await vm.runInContext("refreshMatter()", context);
  assert.equal(elements["pairing-code"].textContent, "456");
  assert.equal(elements["matter-qr"].replacements, 2);
  assert.equal(generated.length, 2);
});

test("Matter refresh ignores older responses and recovers after a failed request", async () => {
  const { context, elements, generated } = matterPageContext();
  const requests = [];
  context.console = { warn() {} };
  context.fetch = () => new Promise(resolve => requests.push(resolve));
  const first = vm.runInContext("refreshMatter()", context);
  const second = vm.runInContext("refreshMatter()", context);
  requests[1]({ ok: true, json: async () => ({ manual: "new", qr: "MT:NEW", windowOpen: true }) });
  await second;
  requests[0]({ ok: true, json: async () => ({ manual: "old", qr: "MT:OLD", windowOpen: false }) });
  await first;
  assert.equal(elements["pairing-code"].textContent, "new");
  assert.equal(generated.length, 1);

  context.fetch = async () => ({ ok: false });
  await vm.runInContext("refreshMatter()", context);
  assert.equal(elements["commissioning-badge"].textContent, "Status unavailable");
  context.fetch = async () => ({
    ok: true, json: async () => ({ manual: "new", qr: "MT:NEW", windowOpen: true })
  });
  await vm.runInContext("refreshMatter()", context);
  assert.match(elements["commissioning-badge"].innerHTML, /Window open/);
  assert.equal(generated.length, 1);
});

test("commissioning changes are confirmed against the bridge status", async () => {
  for (const open of [true, false]) {
    const context = loadApp();
    context.window.setTimeout = callback => callback();
    const actions = [];
    let reads = 0;
    context.fetch = async (url, options) => {
      assert.equal(url, "/api/matter");
      if (options.method === "POST") {
        actions.push(JSON.parse(options.body).action);
        return { ok: true };
      }
      reads++;
      return { ok: true, json: async () => ({ windowOpen: reads > 1 ? open : !open }) };
    };
    context.open = open;
    await vm.runInContext("changeCommissioningWindow(open)", context);
    assert.deepEqual(actions, [open ? "open" : "close"]);
    assert.equal(reads, 2);
  }
});

test("commissioning reports rejected or unconfirmed requests", async () => {
  const context = loadApp();
  context.window.setTimeout = callback => callback();
  context.fetch = async () => ({ ok: false });
  await assert.rejects(vm.runInContext("changeCommissioningWindow(true)", context), /request/);

  context.fetch = async (_, options) => options.method === "POST"
    ? { ok: true }
    : { ok: true, json: async () => ({ windowOpen: false }) };
  await assert.rejects(vm.runInContext("changeCommissioningWindow(true)", context), /confirm/);
});
