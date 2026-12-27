const message = document.getElementById("message");
async function submit(form, endpoint) {
  const data = new FormData(form);
  if (endpoint === "setup" && data.get("password") !== data.get("confirm")) {
    message.textContent = "Passwords do not match.";
    return;
  }
  const body = { username: data.get("username"), password: data.get("password") };
  if (endpoint === "setup") body.code = data.get("code");
  const button = form.querySelector("button");
  button.disabled = true;
  message.textContent = "Please wait...";
  try {
    const response = await fetch(`/api/auth/${endpoint}`, {
      method: "POST",
      headers: { "Content-Type": "application/json", "X-Bridge-Request": "1" },
      body: JSON.stringify(body)
    });
    const result = await response.json();
    if (!response.ok) {
      const messages = {
        invalid_credentials: "Invalid username or password.",
        invalid_input: "Check the username, password and eight-digit code.",
        invalid_code: "Incorrect code. After five attempts, press BOOT twice for a new code.",
        setup_closed: "Setup is closed or expired. Press BOOT twice for a new code.",
        try_later: "Too many sign-in attempts. Wait a minute and try again."
      };
      message.textContent = messages[result.error] || "Request failed. Please try again.";
      return;
    }
    if (endpoint === "login") {
      window.location.assign("/");
    } else {
      window.location.assign("/auth#account-created");
    }
  } catch (error) {
    message.textContent = "Unable to contact the bridge.";
  } finally {
    button.disabled = false;
  }
}
const form = document.getElementById("login") || document.getElementById("setup");
if (form.id === "login" && window.location.hash === "#account-created") {
  message.textContent = "Account saved. Sign in with your new credentials.";
}
form.addEventListener("submit", event => { event.preventDefault(); submit(form, form.id); });
