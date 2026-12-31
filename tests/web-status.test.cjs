const test = require("node:test");
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const vm = require("node:vm");
const categoryMappings = JSON.parse(fs.readFileSync(path.join(__dirname, "..", "profiles", "categories.json"), "utf8"))
  .map(({ categoryCode, janusProfiles = [] }) => ({ categoryCode, janusProfiles }));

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

test("Firmware navigation opens a separate page and preserves the OTA form on refresh", async () => {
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
    dataset: { page: "firmware" }, textContent: "⬆ Firmware", classList: classes(),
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
  assert.equal(title.textContent, "Firmware");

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
  await vm.runInContext("uploadFirmware({ preventDefault() {} })", context);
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

test("profiled devices group their DPs in one endpoint without changing manual devices", () => {
  const page = { innerHTML: "" };
  const context = loadApp({
    getElementById: id => id === "endpoints-page" ? page : { addEventListener() {} }
  });
  vm.runInContext(`devices = [
    { name: "Dimmer", profile: "dimmer_1_2", type: "dimmable", dpCount: 2, dpIds: [1, 2] },
    { name: "Legacy", type: "onoff", dpCount: 2, dpIds: [3, 4] }
  ]; renderEndpoints()`, context);
  assert.equal(vm.runInContext("endpointCount()", context), 3);
  assert.match(page.innerHTML, /3 active endpoints/);
  assert.match(page.innerHTML, /DP 1, DP 2/);
  assert.equal((page.innerHTML.match(/<tr>/g) || []).length, 4);
});

test("selecting a DP profile locks and fills its mapping", () => {
  const elements = {
    "device-profile": { value: "dimmer_1_2", addEventListener() {} },
    "device-type": {}, "device-dp-count": {}, "device-dp-ids": {}
  };
  const context = loadApp({
    getElementById: id => elements[id] || { addEventListener() {}, classList: { add() {}, remove() {} } }
  });
  vm.runInContext(`deviceProfiles = [{
    id: "dimmer_1_2", type: "dimmable", dpIds: [1, 2]
  }]; updateDeviceProfile()`, context);
  assert.equal(elements["device-type"].value, "dimmable");
  assert.equal(elements["device-dp-count"].value, "2");
  assert.equal(elements["device-dp-ids"].value, "1,2");
  assert.equal(elements["device-type"].disabled, true);
  elements["device-profile"].value = "";
  vm.runInContext("updateDeviceProfile()", context);
  assert.equal(elements["device-type"].disabled, false);
  assert.equal(elements["device-dp-ids"].disabled, false);
});

test("partial RGB profiles show their actual Matter type and color limitation", () => {
  const page = { innerHTML: "" };
  const elements = {
    "endpoints-page": page,
    "device-profile": { value: "rgb_1_2", addEventListener() {} },
    "device-profile-help": {}, "device-type": {}, "device-dp-count": {}, "device-dp-ids": {}
  };
  const context = loadApp({
    getElementById: id => elements[id] || { addEventListener() {}, classList: { add() {}, remove() {} } }
  });
  vm.runInContext(`devices = [{
    id: "rgb", name: "RGB", ip: "192.0.2.1", profile: "rgb_1_2",
    type: "rgb", matterType: "dimmable", supportLevel: "partial", dpCount: 2, dpIds: [1, 2]
  }];
  deviceProfiles = [{
    id: "rgb_1_2", type: "rgb", matterType: "dimmable",
    supportLevel: "partial", dpIds: [1, 2]
  }];
  renderEndpoints(); updateDeviceProfile()`, context);
  assert.match(page.innerHTML, /Dimmable light/);
  assert.match(page.innerHTML, /color is not translated/);
  assert.match(vm.runInContext("deviceCard(devices[0], 0)", context), /color is not translated/);
  assert.match(elements["device-profile-help"].textContent, /color is not translated/);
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
      : url === "/api/profiles" ? { profiles: [] } : url === "/api/categories" ? categoryMappings : {}
  });
  return { context, element };
}

test("device export downloads a restorable file with local keys after confirmation", async () => {
  const { context, element } = loadImport();
  const profiles = [{ id: "dimmer_1_2", name: "Dimmer", type: "dimmable",
    fingerprint: 12345, dpIds: [1, 2] }];
  const entries = [
    { id: "socket", key: "0123456789abcdef", name: "Socket", ip: "192.0.2.1",
      version: "3.4", janus: { schemaVersion: 1, type: "outlet", profile: "", dpIds: [1, 3] } },
    { id: "light", key: "fedcba9876543210", name: "Light", ip: "192.0.2.2",
      version: "3.5", janus: { schemaVersion: 1, type: "dimmable", profile: "dimmer_1_2",
        profileFingerprint: 12345, dpIds: [1, 2] } }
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
    return { ok: true, json: async () => url === "/api/profiles" ? { profiles } : entries };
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
    url === "/api/profiles" ? { profiles } : url === "/api/devices" ? { devices: [] }
      : url === "/api/categories" ? categoryMappings : {} });
  await vm.runInContext("startTinyTuyaImport(file)", context);
  const html = element("import-items").innerHTML;
  assert.match(html, /value="outlet" selected/);
  assert.match(html, /data-import-dps value="1,3"/);
  assert.match(html, /value="dimmer_1_2" selected/);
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
  assert.match(plan.messages[0], /profile is unavailable or has changed/);
});

test("import reads a selected device file and reaches the review", async () => {
  const { context, element } = loadImport();
  context.fetch = async url => ({
    ok: true, json: async () => url === "/api/devices" ? { devices: [] } :
      url === "/api/profiles" ? { profiles: [{
        id: "outlet_dp1", name: "Outlet DP 1", type: "outlet", dpIds: [1],
        mappings: [{ role: "onoff", dp: 1, report: true, command: true }]
      }] } : url === "/api/categories" ? categoryMappings : {}
  });
  context.file = {
    size: 100,
    text: async () => JSON.stringify([{
      id: "socket", name: "Socket", key: "0123456789abcdef",
      ip: "192.0.2.1", version: "3.4", category: "cz",
      mapping: { 1: { code: "switch", type: "Boolean" } }
    }])
  };
  await vm.runInContext("startTinyTuyaImport(file)", context);
  assert.match(element("import-status").textContent, /1 to review/);
  assert.match(element("import-items").innerHTML, /Socket/);
  assert.match(element("import-items").innerHTML, /Outlet DP 1 — possible match/);
  assert.match(element("import-items").innerHTML, /value="outlet_dp1" selected/);
  assert.equal(element("import-submit").disabled, false);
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
      { id: "complete", key: "0123456789abcdef", ip: "192.0.2.1", version: "3.5" },
      { id: "missing-ip", key: "0123456789abcdef", version: "3.5" },
      { id: "missing-version", key: "0123456789abcdef", ip: "192.0.2.2" }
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
  assert.ok(requests.every(url => ["/api/devices", "/api/status", "/api/profiles", "/api/categories"].includes(url)));
});

test("import validates and saves manually entered network data", async () => {
  const { context } = loadImport();
  const controls = {
    "[data-import-selected]": { checked: true },
    "[data-import-profile]": { value: "" },
    "[data-import-type]": { value: "onoff" },
    "[data-import-dps]": { value: "1" }
  };
  const row = { dataset: { importIndex: "0" }, querySelector: selector => controls[selector] };
  context.document.querySelectorAll = selector => selector === "#import-items .import-item" ? [row] : [];
  context.session = { items: [{ id: "device", name: "Device", key: "0123456789abcdef",
    ip: "", version: "" }], messages: [], skipped: 0, running: false };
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
  const key = "0123456789abcdef";
  context.entries = [
    { id: "existing", name: "Ya existe", key },
    { id: "new-1", name: "Lampara", key, ip: "192.168.1.30", version: 3.5 },
    { id: "new-1", name: "Duplicado", key, ip: "192.168.1.31", version: "3.4" },
    { id: "new-2", name: "Interruptor", key },
    { id: "missing", name: "Sin red", key },
    { id: "child", name: "Hijo", key, sub: true },
    { id: "old", name: "Antiguo", key, version: "3.2" },
    { id: "bad-key", name: "Sin clave", key: "short" }
  ];
  context.existing = [{ id: "existing" }];
  context.plan = vm.runInContext("collectTinyTuyaDevices(entries, existing)", context);
  assert.equal(context.plan.items.length, 3);
  assert.equal(context.plan.skipped, 5);
  assert.equal(context.plan.items[0].version, "3.5");
  assert.equal(context.plan.items[1].ip, "");
  assert.equal(context.plan.items[1].version, "");
  assert.doesNotMatch(context.plan.messages.join(" "), /0123456789abcdef/);
});

test("TinyTuya import suggests known categories and boolean switch DPs", () => {
  const context = loadApp();
  const key = "0123456789abcdef";
  context.entries = [
    { id: "switch", key, category: "tdq", mapping: {
      3: { code: "switch_2", type: "Boolean" },
      1: { code: "switch_1", type: "Boolean" },
      9: { code: "countdown_1", type: "Integer" },
      10: { code: "switch_type", type: "Enum" }
    } },
    { id: "socket", key, category: "cz", mapping: { 5: { code: "switch", type: "boolean" } } },
    { id: "light", key, category: "dj", mapping: { 20: { code: "switch_led", type: "Boolean" } } },
    { id: "unknown", key, category: "unknown", mapping: { 1: { code: "switch_1", type: "Integer" } } },
    { id: "wall-switch", key, category: "kg", mapping: { 1: { code: "switch_1", type: "Boolean" } } },
    { id: "ambient", key, category: "fwl", mapping: { 1: { code: "switch_led", type: "Boolean" } } }
  ];
  context.plan = vm.runInContext("collectTinyTuyaDevices(entries, [])", context);
  assert.equal(context.plan.items[0].type, "");
  assert.deepEqual(Array.from(context.plan.items[0].dpIds), [1, 3]);
  assert.equal(context.plan.items[1].type, "outlet");
  assert.deepEqual(Array.from(context.plan.items[1].dpIds), [5]);
  assert.equal(context.plan.items[2].type, "onoff");
  assert.deepEqual(Array.from(context.plan.items[2].dpIds), [20]);
  assert.equal(context.plan.items[3].type, "");
  assert.equal(context.plan.items[3].dpIds.length, 0);
  assert.equal(context.plan.items[4].type, "onoff");
  assert.deepEqual(Array.from(context.plan.items[4].dpIds), [1]);
  assert.equal(context.plan.items[5].type, "onoff");
});

test("TinyTuya profile suggestions require matching category, role, DP, type and direction", () => {
  const context = loadApp();
  context.profiles = [
    { id: "outlet", type: "outlet", mappings: [{ role: "onoff", dp: 1, report: true, command: true }] },
    { id: "light", type: "onoff", mappings: [{ role: "onoff", dp: 1, report: true, command: true }] },
    { id: "dimmer", type: "dimmable", mappings: [
      { role: "onoff", dp: 1, report: true, command: true },
      { role: "level", dp: 2, report: true, command: true }
    ] },
    { id: "cover", type: "cover", mappings: [
      { role: "position", dp: 1, report: false, command: true },
      { role: "position", dp: 2, report: true, command: false }
    ] },
    { id: "unknown", type: "outlet" }
  ];
  context.categories = [
    { categoryCode: "dj", janusProfiles: ["light", "dimmer"] },
    { categoryCode: "cl", janusProfiles: ["cover"] }
  ];
  context.entry = { category: "dj", mapping: {
    1: { code: "switch_led", type: "Boolean" },
    2: { code: "bright_value_v2", type: "Integer" }
  } };
  const match = () => Array.from(vm.runInContext(
    "matchingTinyTuyaProfiles(entry, profiles, entry.category, categories)", context));
  assert.deepEqual(match(), ["light", "dimmer"]);
  context.entry.mapping[2].type = "String";
  assert.deepEqual(match(), ["light"]);
  context.entry.mapping[1].code = "countdown";
  assert.deepEqual(match(), []);
  context.entry.category = "tdq";
  context.entry.mapping[1].code = "switch_1";
  assert.deepEqual(match(), ["outlet", "light"]);
  context.entry = { category: "cl", mapping: {
    1: { code: "percent_control", type: "Integer" },
    2: { code: "percent_state", type: "Integer" }
  } };
  assert.deepEqual(match(), ["cover"]);
  context.entry.mapping[2].code = "percent_control";
  assert.deepEqual(match(), []);
  delete context.entry.mapping;
  assert.deepEqual(match(), []);
});

test("curtain imports suggest both percentage orientations without choosing one", () => {
  const context = loadApp();
  const compiled = JSON.parse(fs.readFileSync(
    path.join(__dirname, "..", "profiles", "profiles.json"), "utf8")).profiles;
  context.profiles = compiled.filter(profile => profile.type === "cover").map(profile => ({
    ...profile,
    dpIds: profile.mappings.map(mapping => mapping.dp),
    mappings: profile.mappings.map(mapping => ({
      ...mapping,
      report: mapping.direction !== "command",
      command: mapping.direction !== "report"
    }))
  }));
  context.categories = categoryMappings;
  context.entries = [{
    id: "cover", key: "0123456789abcdef", category: "cl",
    mapping: {
      1: { code: "control", type: "Enum" },
      2: { code: "percent_control", type: "Integer" },
      3: { code: "percent_state", type: "Integer" }
    }
  }];
  const plan = vm.runInContext("collectTinyTuyaDevices(entries, [], profiles, categories)", context);
  assert.equal(plan.items[0].automaticProfile, "");
  assert.deepEqual(Array.from(plan.items[0].suggestedProfiles),
    ["cover_123_open", "cover_123_close"]);
  context.entries[0].mapping[1].type = "Integer";
  const invalid = vm.runInContext("collectTinyTuyaDevices(entries, [], profiles, categories)", context);
  assert.deepEqual(Array.from(invalid.items[0].suggestedProfiles), []);
});

test("import selects a profile by category only when exactly one exists and Janus metadata is absent", () => {
  const context = loadApp();
  const key = "0123456789abcdef";
  context.profiles = [
    { id: "outlet", type: "outlet", dpIds: [1], fingerprint: 42 },
    { id: "light", type: "onoff", dpIds: [1] },
    { id: "dimmer", type: "dimmable", dpIds: [1, 2] }
  ];
  context.categories = [
    { categoryCode: "cz", janusProfiles: ["outlet"] },
    { categoryCode: "dj", janusProfiles: ["light", "dimmer"] },
    { categoryCode: "mcs", janusProfiles: [] }
  ];
  context.entries = [
    { id: "unique", key, category: " CZ ", mapping: { 5: { code: "switch", type: "Boolean" } } },
    { id: "multiple", key, category: "dj" },
    { id: "none", key, category: "mcs" },
    { id: "unknown", key, category: "unknown" },
    { id: "absent", key },
    { id: "manual", key, name: "Manual", category: "cz",
      janus: { schemaVersion: 1, type: "outlet", profile: "", dpIds: [5] } },
    { id: "saved", key, name: "Saved", category: "kg",
      janus: { schemaVersion: 1, type: "outlet", profile: "outlet", profileFingerprint: 42, dpIds: [1] } },
    { id: "invalid", key, category: "cz", janus: null }
  ];
  const plan = vm.runInContext("collectTinyTuyaDevices(entries, [], profiles, categories)", context);
  assert.deepEqual(Array.from(plan.items, item => item.automaticProfile),
    ["outlet", "", "", "", "", undefined, undefined]);
  assert.equal(plan.items[5].savedProfile, "");
  assert.deepEqual(Array.from(plan.items[5].dpIds), [5]);
  assert.equal(plan.items[6].savedProfile, "outlet");
  assert.match(plan.messages[0], /invalid Janus device configuration/);

  context.profiles.push({ id: "other-outlet", type: "outlet", dpIds: [2] });
  context.categories[0].janusProfiles.push("other-outlet");
  const ambiguous = vm.runInContext("collectTinyTuyaDevices([entries[0]], [], profiles, categories)", context);
  assert.equal(ambiguous.items[0].automaticProfile, "");
});

test("import uses catalog profile IDs, including for previously unsupported categories", () => {
  const context = loadApp();
  context.profiles = [
    { id: "outlet", type: "outlet", dpIds: [1] },
    { id: "light", type: "onoff", dpIds: [2],
      mappings: [{ role: "onoff", dp: 2, report: true, command: true }] }
  ];
  context.categories = [
    { categoryCode: "cz", janusProfiles: ["light"] },
    { categoryCode: "fsd", janusProfiles: ["light"] },
    { categoryCode: "pc", janusProfiles: [] }
  ];
  context.entries = ["cz", "fsd", "pc", "dsd", "unknown"].map((category, i) => ({
    id: `device-${i}`, key: "0123456789abcdef", category,
    mapping: { 2: { code: "switch", type: "Boolean" } }
  }));
  const plan = vm.runInContext("collectTinyTuyaDevices(entries, [], profiles, categories)", context);
  assert.deepEqual(Array.from(plan.items, item => item.automaticProfile), ["light", "light", "", "light", ""]);
  assert.deepEqual(Array.from(plan.items[0].suggestedProfiles), ["light"]);
  assert.equal(plan.items[1].unsupported, true);
  assert.deepEqual(Array.from(plan.items[2].suggestedProfiles), []);
});

test("category mapping load failures are visible and do not auto-select profiles", async () => {
  const { context, element } = loadImport();
  context.fetch = async url => ({
    ok: url !== "/api/categories",
    json: async () => url === "/api/devices" ? { devices: [] } : { profiles: [{
      id: "outlet_dp1", name: "Outlet", type: "outlet", dpIds: [1]
    }] }
  });
  context.file = { size: 100, text: async () => JSON.stringify([{
    id: "socket", key: "0123456789abcdef", ip: "192.0.2.1", version: "3.4", category: "cz"
  }]) };
  await vm.runInContext("startTinyTuyaImport(file)", context);
  assert.match(element("import-messages").innerHTML, /Unable to load category mappings/);
  assert.doesNotMatch(element("import-items").innerHTML, /value="outlet_dp1" selected/);
  assert.equal(element("import-submit").disabled, false);
});

test("category mapping loader rejects malformed and duplicate entries", async () => {
  const { context } = loadImport();
  for (const data of [
    {},
    [{ categoryCode: "CZ", janusProfiles: [] }],
    [{ categoryCode: "cz", janusProfiles: ["x", "x"] }],
    [{ categoryCode: "cz", janusProfiles: [] }, { categoryCode: "cz", janusProfiles: [] }]
  ]) {
    context.fetch = async () => ({ ok: true, json: async () => data });
    await assert.rejects(vm.runInContext("loadCategoryProfiles()", context), /Invalid category profiles/);
  }
});

test("cover and contact categories can be reviewed without a match", () => {
  const context = loadApp();
  context.profiles = [{ id: "contact", type: "sensor", mappings: [
    { role: "contact", dp: 1, report: true, command: false }
  ] }];
  context.entries = [
    { id: "contact", key: "0123456789abcdef", category: "mcs",
      mapping: { 1: { code: "doorcontact_state", type: "Boolean" } } },
    { id: "other", key: "0123456789abcdef", category: "mcs",
      mapping: { 1: { code: "switch", type: "Boolean" } } }
  ];
  const plan = vm.runInContext("collectTinyTuyaDevices(entries, [], profiles)", context);
  assert.equal(plan.items.length, 2);
  assert.deepEqual(Array.from(plan.items[0].suggestedProfiles), ["contact"]);
  assert.deepEqual(Array.from(plan.items[1].suggestedProfiles), []);
  assert.equal(plan.items[1].unsupported, true);
  assert.equal(plan.skipped, 0);
});

test("known unsupported Tuya categories are skipped without being misrepresented", () => {
  const context = loadApp();
  const key = "0123456789abcdef";
  context.entries = ["kt", "fsd", "tgq", "sp"].map((category, index) => ({
    id: `device-${index}`, name: `Device ${index}`, key, category,
    mapping: { 1: { code: "switch_1", type: "Boolean" } }
  }));
  context.plan = vm.runInContext("collectTinyTuyaDevices(entries, [])", context);
  assert.equal(context.plan.items.length, 0);
  assert.equal(context.plan.skipped, 4);
  for (const category of ["kt", "fsd", "tgq", "sp"]) {
    assert.ok(context.plan.messages.some(message => message.includes(`category ${category} is not supported`)));
  }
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

test("TinyTuya import requires manual DPs when mapping is absent or has too many channels", () => {
  const context = loadApp();
  context.entries = [
    { id: "missing", key: "0123456789abcdef" },
    { id: "many", key: "0123456789abcdef", mapping: Object.fromEntries(
      [1, 2, 3, 4, 5].map(id => [id, { code: `switch_${id}`, type: "Boolean" }])
    ) }
  ];
  context.plan = vm.runInContext("collectTinyTuyaDevices(entries, [])", context);
  assert.equal(context.plan.items[0].dpIds.length, 0);
  assert.equal(context.plan.items[1].dpIds.length, 0);
  assert.equal(context.plan.items[1].tooManyDps, true);
});

test("import review displays suggested values and leaves ambiguous types unselected", () => {
  const elements = new Map();
  const element = id => {
    if (!elements.has(id)) elements.set(id, {
      innerHTML: "", addEventListener() {}, querySelectorAll: () => [],
      classList: { add() {}, remove() {} }
    });
    return elements.get(id);
  };
  const context = loadApp({ getElementById: element });
  context.session = {
    items: [
      { name: "Enchufe", id: "socket", ip: "192.0.2.1", version: "3.4",
        type: "outlet", category: "cz", dpIds: [1, 3], tooManyDps: false },
      { name: "Interruptor", id: "switch", ip: "192.0.2.2", version: "3.4",
        type: "", category: "tdq", dpIds: [1], tooManyDps: false }
    ],
    skipped: 0, messages: []
  };
  vm.runInContext("renderImportReview(session)", context);
  const html = element("import-items").innerHTML;
  assert.match(html, /value="outlet" selected>Outlet/);
  assert.match(html, /data-import-dps value="1,3"/);
  const second = html.slice(html.indexOf('data-import-index="1"'));
  assert.doesNotMatch(second.match(/<select data-import-type required>[\s\S]*?<\/select>/)[0],
    /<option value="[^"]+" selected>/);
  assert.match(second, /data-import-dps value="1"/);
  assert.match(second, /Category tdq has no suggested type/);
});

test("import review lets users choose profiles and submits the selected mapping", async () => {
  const { context, element } = loadImport();
  const listeners = {};
  const controls = {
    "[data-import-selected]": { checked: true },
    "[data-import-ip]": { value: "192.0.2.1" },
    "[data-import-version]": { value: "3.4" },
    "[data-import-profile]": { value: "", addEventListener: (event, fn) => { listeners.profile = fn; } },
    "[data-import-type]": { value: "" },
    "[data-import-dps]": { value: "" },
    "[data-import-profile-help]": {}
  };
  controls["[data-import-selected]"].addEventListener = (event, fn) => { listeners.selected = fn; };
  const row = { dataset: { importIndex: "0" }, querySelector: selector => controls[selector] };
  element("import-items").querySelectorAll = () => [row];
  context.document.querySelectorAll = selector => selector === "#import-items .import-item" ? [row] : [];
  context.document.querySelector = () => ({ textContent: "" });
  context.profiles = [{ id: "rgb_1_2", name: "RGB", type: "rgb", matterType: "dimmable",
    supportLevel: "partial", dpIds: [1, 2], mappings: [
      { role: "onoff", dp: 1, report: true, command: true },
      { role: "level", dp: 2, report: true, command: true }
    ] }];
  context.session = { items: [{ id: "bulb", name: "Bulb", key: "0123456789abcdef",
    ip: "192.0.2.1", version: "3.4", category: "dj", type: "onoff", dpIds: [1],
    suggestedProfiles: ["rgb_1_2"] }], messages: [], skipped: 0, running: false };
  vm.runInContext("deviceProfiles = profiles; importSession = session; renderImportReview(session)", context);
  assert.match(element("import-items").innerHTML, /RGB — possible match/);
  element("import-items").querySelector = () => null;
  controls["[data-import-selected]"].checked = false;
  listeners.selected();
  assert.equal(controls["[data-import-ip]"].disabled, true);
  assert.equal(controls["[data-import-version]"].disabled, true);
  controls["[data-import-selected]"].checked = true;
  listeners.selected();
  controls["[data-import-profile]"].value = "rgb_1_2";
  listeners.profile();
  assert.equal(controls["[data-import-type]"].disabled, true);
  assert.equal(controls["[data-import-dps]"].disabled, true);
  assert.match(controls["[data-import-profile-help]"].textContent, /color is not translated/);
  controls["[data-import-profile]"].value = "";
  listeners.profile();
  assert.equal(controls["[data-import-type]"].disabled, false);
  controls["[data-import-profile]"].value = "rgb_1_2";
  listeners.profile();
  let saved;
  context.postDevice = async device => { saved = device; return { ok: true, connected: true }; };
  context.loadRealData = async () => false;
  await vm.runInContext("submitTinyTuyaImport({ preventDefault() {} })", context);
  assert.equal(saved.profile, "rgb_1_2");
  assert.equal(saved.type, "rgb");
  assert.deepEqual(Array.from(saved.dpIds), [1, 2]);
  assert.equal(saved.dpCount, 2);
  assert.match(element("import-status").textContent, /Imported: 1/);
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
    })[selector]
  }));
  context.document.querySelectorAll = selector => selector === "#import-items .import-item" ? rows : [];
  context.session = { items: [
    { id: "first", name: "First", key: "0123456789abcdef", ip: "192.0.2.1", version: "3.4" },
    { id: "second", name: "Second", key: "0123456789abcdef", ip: "192.0.2.2", version: "3.4" }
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

test("category-selected profiles show their mapping, preserve manual values and submit the profile", async () => {
  const { context, element } = loadImport();
  const listeners = {};
  const controls = {
    "[data-import-selected]": { checked: true, addEventListener() {} },
    "[data-import-profile]": { value: "outlet", addEventListener: (event, fn) => { listeners.profile = fn; } },
    "[data-import-type]": { value: "outlet" },
    "[data-import-dps]": { value: "5,6" },
    "[data-import-profile-help]": {}
  };
  const row = { dataset: { importIndex: "0" }, querySelector: selector => controls[selector] };
  element("import-items").querySelectorAll = () => [row];
  context.document.querySelectorAll = selector => selector === "#import-items .import-item" ? [row] : [];
  context.document.querySelector = () => ({ textContent: "" });
  context.profiles = [{ id: "outlet", name: "Outlet", type: "outlet", dpIds: [1] }];
  context.session = { items: [{ id: "socket", name: "Socket", key: "0123456789abcdef",
    ip: "192.0.2.1", version: "3.4", category: "cz", type: "outlet", dpIds: [5, 6],
    automaticProfile: "outlet" }], messages: [], skipped: 0, running: false };
  vm.runInContext("deviceProfiles = profiles; importSession = session; renderImportReview(session)", context);
  assert.match(element("import-items").innerHTML, /value="outlet" selected>Outlet/);
  assert.equal(controls["[data-import-type]"].value, "outlet");
  assert.equal(controls["[data-import-dps]"].value, "1");
  assert.equal(controls["[data-import-dps]"].disabled, true);
  assert.match(controls["[data-import-profile-help]"].textContent, /category only.*extra DPs/);
  controls["[data-import-profile]"].value = "";
  listeners.profile();
  assert.equal(controls["[data-import-dps]"].value, "5,6");
  assert.equal(controls["[data-import-dps]"].disabled, false);
  controls["[data-import-profile]"].value = "outlet";
  listeners.profile();
  let saved;
  context.postDevice = async device => { saved = device; return { ok: true, connected: true }; };
  context.loadRealData = async () => false;
  await vm.runInContext("submitTinyTuyaImport({ preventDefault() {} })", context);
  assert.equal(saved.profile, "outlet");
  assert.equal(saved.type, "outlet");
  assert.deepEqual(Array.from(saved.dpIds), [1]);
});

test("profile loading failure is visible and manual import remains available", async () => {
  const { context, element } = loadImport();
  context.fetch = async url => ({
    ok: url !== "/api/profiles",
    json: async () => url === "/api/devices" ? { devices: [] }
      : url === "/api/categories" ? categoryMappings : {}
  });
  context.file = { size: 100, text: async () => JSON.stringify([{
    id: "socket", key: "0123456789abcdef", ip: "192.0.2.1", version: "3.4",
    category: "cz", mapping: { 1: { code: "switch", type: "Boolean" } }
  }]) };
  await vm.runInContext("startTinyTuyaImport(file)", context);
  assert.match(element("import-messages").innerHTML, /only manual configuration is available/);
  assert.match(element("import-items").innerHTML, /Manual/);
  assert.equal(element("import-submit").disabled, false);
});

test("manual imports retain their type and DP IDs and reviewed covers require a profile", async () => {
  const { context } = loadImport();
  const controls = {
    "[data-import-selected]": { checked: true },
    "[data-import-profile]": { value: "" },
    "[data-import-type]": { value: "outlet" },
    "[data-import-dps]": { value: "1,3", focus() {} }
  };
  const row = { dataset: { importIndex: "0" }, querySelector: selector => controls[selector] };
  context.document.querySelectorAll = () => [row];
  context.session = { items: [{ id: "device", name: "Device", key: "0123456789abcdef",
    ip: "192.0.2.1", version: "3.4", unsupported: true }], messages: [], skipped: 0 };
  vm.runInContext("importSession = session", context);
  const messages = [];
  context.showToast = message => messages.push(message);
  let saved;
  context.postDevice = async device => { saved = device; return { ok: true, connected: true }; };
  context.loadRealData = async () => false;
  await vm.runInContext("submitTinyTuyaImport({ preventDefault() {} })", context);
  assert.match(messages[0], /Select a compatible DP profile/);
  assert.equal(saved, undefined);
  context.session.items[0].unsupported = false;
  await vm.runInContext("submitTinyTuyaImport({ preventDefault() {} })", context);
  assert.equal(saved.profile, "");
  assert.equal(saved.type, "outlet");
  assert.deepEqual(Array.from(saved.dpIds), [1, 3]);
});

test("TinyTuya import validates input and safely shortens UTF-8 names", () => {
  const context = loadApp();
  assert.throws(() => vm.runInContext("collectTinyTuyaDevices({}, [])", context),
    /device list/);
  context.entries = [
    { id: "valid", name: "Luz " + "á".repeat(20), key: "0123456789abcdef", ip: "300.1.1.1", version: "3.3" },
    { id: "x".repeat(32), name: "ID largo", key: "0123456789abcdef" }
  ];
  context.plan = vm.runInContext("collectTinyTuyaDevices(entries, [])", context);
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
  context.entries = [
    { id: "same", key: "0123456789abcdef" },
    { id: "same", key: "0123456789abcdef", ip: "192.0.2.10" },
    { id: "same", key: "0123456789abcdef", version: "3.5" },
    { id: "different", key: "0123456789abcdef" },
    { id: "different", key: "fedcba9876543210", ip: "192.0.2.11", version: "3.4" }
  ];
  context.plan = vm.runInContext("collectTinyTuyaDevices(entries, [])", context);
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
