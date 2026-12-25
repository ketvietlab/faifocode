// SPDX-License-Identifier: MPL-2.0
.pragma library
// Fixtures of the agent tool downloads mock (docs/decisions/2026-12-25-agent-tool-downloads.md).
// Versions, hosts and sizes are the ADR's macOS arm64 rows. Vendors and terms pages are named
// and linked only; the mock never states what the terms say.

var vendors = {
    claude: { name: "Claude", vendor: "Anthropic", host: "registry.npmjs.org", version: "2.1.354", size: "162 MB",
              terms: "https://code.claude.com/docs/en/legal-and-compliance" },
    codex: { name: "Codex", vendor: "OpenAI", host: "registry.npmjs.org", version: "0.154.0", size: "117 MB",
             terms: "https://openai.com/policies/terms-of-use/" },
    copilot: { name: "Copilot", vendor: "GitHub", host: "registry.npmjs.org", version: "1.0.110", size: "139 MB",
               terms: "https://github.com/github/copilot-cli/blob/main/LICENSE.md" },
    cursor: { name: "Cursor", vendor: "Anysphere", host: "downloads.cursor.com", version: "2026.12.23", size: "173 MB",
              terms: "https://cursor.com/terms-of-service" },
    antigravity: { name: "Antigravity", vendor: "Google", host: "storage.googleapis.com", version: "1.6.4",
                   size: "114 MB", terms: "https://antigravity.google/terms" }
}

var laterVersions = "Later tested versions that ship with FaifoCode then download on this Mac without asking again."

// The card in a conversation, one per state (screen workspace/download-<key>).
//   facts: a download button follows, so vendor, host, size and terms show above it.
//   progress: megabytes received of `total`; `waiting` draws the bar while nothing moves.
//   actions: [label, action], the first is the one next step.
function claude(state) {
    return Object.assign({ download: true, provider: "claude", name: "Claude", model: "Opus 5.5", blocking: true,
                           tone: "warning" }, state)
}
var cards = {
    "dl-first": claude({
        badge: "Not downloaded", title: "Claude isn't on this Mac yet",
        reason: "FaifoCode downloads the tested Claude Code and Agent SDK from the official source. Nothing downloads until you choose Download.",
        facts: true, consent: true, actions: [["Download Claude", "download"], ["Use Codex instead", "switch:codex"]] }),
    "dl-upgrade": claude({
        badge: "Not downloaded", title: "Claude now downloads separately",
        reason: "This FaifoCode version no longer carries Claude inside the app. Your conversations are unchanged; Claude turns, schedules and teams wait until you download it.",
        facts: true, consent: true, actions: [["Download Claude", "download"], ["Not now", "hide"]] }),
    "dl-remote": claude({
        badge: "Not downloaded", title: "Claude isn't on kvdev yet",
        reason: "This conversation runs on kvdev, so Claude downloads there, not on this Mac.",
        facts: true, consent: true, where: "kvdev",
        actions: [["Download to kvdev", "download"], ["Use Codex instead", "switch:codex"]] }),
    "dl-progress": claude({
        badge: "Downloading", tone: "accent", title: "Downloading Claude 2.1.354",
        reason: "Your message stays in the composer. Other agents work as usual.",
        progress: 101, total: 162, actions: [["Use Codex meanwhile", "switch:codex"]] }),
    "dl-offline": claude({
        badge: "Waiting for network", tone: "accent", title: "Waiting for the network to download Claude",
        reason: "What arrived is kept. The download resumes by itself when the network is back.",
        progress: 64, total: 162, waiting: true,
        actions: [["Retry now", "download"], ["Use Codex meanwhile", "switch:codex"]] }),
    "dl-mismatch": claude({
        badge: "Download failed", tone: "danger", title: "The downloaded file didn't match",
        reason: "Its checksum differs from the tested version, so FaifoCode deleted it and did not try again.",
        error: "SHA-512 mismatch · claude-agent-sdk-darwin-arm64-0.3.354.tgz", facts: true,
        actions: [["Download again", "download"], ["Use Codex instead", "switch:codex"]] }),
    "dl-disk": claude({
        badge: "Disk full", tone: "danger", title: "Not enough disk space for Claude",
        reason: "Claude needs about 600 MB free while it installs; this disk has 210 MB. Nothing was changed.",
        facts: true,
        actions: [["Try again", "download"], ["Open Agent tools", "settings/agent-tools"], ["Use Codex instead", "switch:codex"]] }),
    "dl-ready": claude({
        badge: "Ready", tone: "success", blocking: false, title: "Claude 2.1.354 is ready",
        reason: "Downloaded and verified. Send the message waiting in the composer.",
        actions: [["Send message", "send"]] }),
    "dl-older": claude({
        badge: "Updating", tone: "accent", blocking: false, title: "Downloading Claude 2.1.354",
        reason: "FaifoCode was updated. Turns run on Claude 2.1.345 until the newer version is ready.",
        progress: 58, total: 162, actions: [["Keep working", "hide"]] }),
    "dl-rollback": claude({
        badge: "Previous version", tone: "neutral", blocking: false, title: "Using Claude 2.1.345",
        reason: "You chose the previous version. It stays until FaifoCode ships a different tested version.",
        actions: [["Use 2.1.354 again", "latest"], ["Hide", "hide"]] }),
    "dl-changed": claude({
        badge: "Reinstalling", tone: "accent", title: "Claude's files changed, downloading again",
        reason: "The copy on this Mac no longer matches the tested version, so it is not used.",
        progress: 23, total: 162, actions: [["Use Codex meanwhile", "switch:codex"]] }),
    "dl-removed": claude({
        badge: "Missing", tone: "danger", title: "Claude's files disappeared",
        reason: "Security software may have removed them. Check its history before downloading again.",
        facts: true, actions: [["Download again", "download"], ["Use Codex instead", "switch:codex"]] }),
    "dl-blocked": claude({
        badge: "Blocked", tone: "danger", title: "This computer blocked Claude from starting",
        reason: "The file is unchanged, but the system or security software did not let it run. Allow it there, then try again. FaifoCode won't download it again by itself.",
        error: "claude: Operation not permitted", still: "Still blocked: Claude did not start.",
        actions: [["Try again", "check"], ["Use Codex instead", "switch:codex"]] }),
    "dl-node": claude({
        badge: "Node needed", tone: "danger", title: "Claude needs Node 22 or later on kvdev",
        reason: "Nothing was downloaded. FaifoCode doesn't install Node. Install it on kvdev where a non-interactive SSH session finds it.",
        error: "node --version: v18.19.1", still: "Checked: kvdev still reports Node v18.19.1.",
        actions: [["Check again", "check"], ["Use Codex instead", "switch:codex"]] }),
    "dl-outdated": {
        download: true, provider: "codex", name: "Codex", model: "GPT-5.6 Luna", blocking: true, tone: "danger",
        badge: "Too old", title: "Your Codex CLI 0.139.0 is too old",
        reason: "FaifoCode needs 0.142.1 or newer. It can download its own tested copy; yours stays as it is.",
        facts: true, consent: true,
        actions: [["Download Codex", "download"], ["Check again", "check"], ["Use Claude instead", "switch:claude"]],
        still: "Checked: your Codex CLI is still 0.139.0." }
}

// Settings → Agent tools. One row per agent:
//   [agent, badge, tone, status, actions, options]
// options: facts (a download button follows: host, size and terms show), progress 0..1, waiting.
var pages = {
    "": {
        intro: "Downloaded tools use 1.3 GB.", cleanup: "Delete previous versions (540 MB)",
        rows: [
            ["claude", "Ready", "success", "Downloaded 2.1.354 · previous 2.1.345 kept",
             ["Use previous version", "Remove"]],
            ["codex", "Your install", "neutral", "Your 0.155.0 at ~/.local/bin/codex is in use · downloaded 0.154.0 kept",
             ["Remove download"]],
            ["copilot", "Not downloaded", "neutral", "139 MB from registry.npmjs.org", ["Download"], { facts: true }],
            ["cursor", "Downloading", "accent", "69 of 173 MB · from downloads.cursor.com", [], { facts: true, progress: 0.4 }],
            ["antigravity", "Not offered", "neutral",
             "FaifoCode doesn't download it on this system yet. It uses the one you install: none found.", ["Setup steps"]]
        ]
    },
    "first": {
        intro: "Nothing is downloaded yet. Each agent downloads only after you choose Download.",
        rows: ["claude", "codex", "copilot", "cursor", "antigravity"].map(function (id) {
            var v = vendors[id]
            return [id, "Not downloaded", "neutral", v.version + " · " + v.size + " from " + v.host, ["Download"],
                    { facts: true }]
        })
    },
    "errors": {
        intro: "Downloaded tools use 320 MB. Agents that are ready work as usual.",
        rows: [
            ["claude", "Download failed", "danger", "Checksum didn't match; the file was deleted.", ["Download again"], { facts: true }],
            ["codex", "Disk full", "danger", "Needs about 450 MB free; 210 MB is free.", ["Try again"], { facts: true }],
            ["copilot", "Waiting for network", "accent", "41 of 139 MB kept · resumes by itself", ["Retry now"],
             { facts: true, progress: 0.3, waiting: true }],
            ["cursor", "Blocked", "danger", "The system did not let it start. Allow it, then try again.", ["Try again"]],
            ["antigravity", "Ready", "success", "Downloaded 1.6.4", ["Remove"]]
        ]
    },
    "rollback": {
        intro: "Downloaded tools use 1.1 GB.",
        rows: [
            ["claude", "Previous version", "neutral", "Using 2.1.345 · 2.1.354 kept", ["Use 2.1.354", "Remove"]],
            ["codex", "Updating", "accent", "0.154.0 downloading: 51 of 117 MB · 0.150.0 runs meanwhile", [],
             { progress: 0.44 }],
            ["copilot", "Ready", "success", "Downloaded 1.0.110 · previous 1.0.102 kept", ["Use previous version", "Remove"]],
            ["cursor", "Ready", "success", "Downloaded 2026.12.23", ["Remove"]],
            ["antigravity", "Ready", "success", "Downloaded 1.6.4", ["Remove"]]
        ]
    },
    "outdated": {
        intro: "Downloaded tools use 340 MB.",
        rows: [
            ["claude", "Ready", "success", "Downloaded 2.1.354", ["Remove"]],
            ["codex", "Too old", "danger", "Your 0.139.0 is older than 0.142.1. Download 0.154.0 (117 MB); yours stays.",
             ["Download"], { facts: true }],
            ["copilot", "Your install", "neutral", "Your 1.0.114 is in use · newer than tested", []],
            ["cursor", "Too old", "danger", "Your 2026.3.11 is too old. Download 2026.12.23 (173 MB); yours stays.",
             ["Download"], { facts: true }],
            ["antigravity", "Your install", "neutral", "Your 1.6.4 is in use", []]
        ]
    },
    "none": {
        intro: "This build doesn't download agent tools on this system. It uses the ones you install; Claude comes inside FaifoCode.",
        rows: [
            ["claude", "Ready", "success", "Included with FaifoCode · 2.1.354", []],
            ["codex", "Your install", "neutral", "Your 0.155.0 at ~/.local/bin/codex is in use", ["Check again"]],
            ["copilot", "Not found", "warning", "Install it, then check again.", ["Setup steps"]],
            ["cursor", "Not found", "warning", "Install it, then check again.", ["Setup steps"]],
            ["antigravity", "Not found", "warning", "Install it, then check again.", ["Setup steps"]]
        ]
    }
}
