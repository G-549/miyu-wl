# Security Policy

miyu-wl runs on the same display server as the rest of your desktop and
connects to Waydroid's hwcomposer. Please report security-relevant issues
privately rather than in a public issue.

Open a [private advisory](https://github.com/G-549/miyu-wl/security/advisories/new)
with a description, reproduction steps and the affected version.

This project never captures input outside its own window, never creates a
virtual input device on the host, and never uses adb or scrcpy for touch
injection. Reports that show a way around those boundaries are especially
welcome.
