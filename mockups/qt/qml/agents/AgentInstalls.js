// SPDX-License-Identifier: MPL-2.0
.pragma library

// Fixtures of the self-install card: the user installs an agent with its vendor's command,
// FaifoCode only types it into a terminal. Nothing here is downloaded or run.
var order = ["claude", "codex", "copilot", "antigravity", "grok"]

var agents = {
    claude: {
        // The version users know is Claude Code's; the SDK number is only in the command.
        name: "Claude Code", vendor: "Anthropic", tested: "2.1.354", minimum: "2.1.322", old: "2.1.300",
        newer: "2.1.360", node: true, readsFolder: true,
        size: "Downloads about 170 MB and takes about 345 MB on disk.", // Temporary: the Node minimum and the sign-in command are still to be confirmed.
        nodeVersion: "Node.js (minimum version to be confirmed)", signInTemporary: true,
        account: "Claude subscription or Anthropic API key",
        install: "npm install --prefix '/Users/alex/.faifocode/claude/0.3.354' --save-exact --ignore-scripts --omit=peer --legacy-peer-deps @anthropic-ai/claude-agent-sdk@0.3.354",
        repair: "npm ci --prefix '/Users/alex/.faifocode/claude/0.3.354' --ignore-scripts --omit=peer --legacy-peer-deps",
        signIn: "claude", location: "/Users/alex/.faifocode/claude/0.3.354",
        terms: [{ label: "Legal and compliance", url: "https://code.claude.com/docs/en/legal-and-compliance" }]
    },
    codex: {
        name: "Codex", vendor: "OpenAI", tested: "0.180.0", minimum: "0.142.1", old: "0.139.0",
        newer: "0.186.0", node: true, nodeVersion: "Node.js 16 or later",
        account: "ChatGPT account or OpenAI API key",
        install: "npm install -g @openai/codex@0.180.0",
        signIn: "codex login", location: "/usr/local/bin/codex",
        terms: [{ label: "License", url: "https://github.com/openai/codex/blob/main/LICENSE" },
                { label: "Terms of use", url: "https://openai.com/policies/terms-of-use/" }]
    },
    copilot: {
        name: "GitHub Copilot", vendor: "GitHub", tested: "1.0.112", minimum: "1.0.100", old: "1.0.90",
        newer: "1.0.120", node: true, nodeVersion: "Node.js 22 or later",
        account: "GitHub account with Copilot",
        install: "npm install -g @github/copilot@1.0.112",
        signIn: "copilot login", location: "/usr/local/bin/copilot",
        terms: [{ label: "License", url: "https://github.com/github/copilot-cli/blob/main/LICENSE.md" },
                { label: "Additional product terms", url: "https://docs.github.com/en/site-policy/github-terms/github-terms-for-additional-products-and-features" }]
    },
    antigravity: {
        name: "Antigravity", vendor: "Google", tested: "1.6.4", minimum: "1.5.30", old: "1.5.12",
        newer: "1.7.0", node: false, nodeVersion: "",
        account: "Google account",
        install: "curl -fsSL https://antigravity.google/cli/install.sh | bash",
        latestOnly: true, signIn: "agy", location: "~/.local/bin/agy",
        terms: [{ label: "Terms", url: "https://antigravity.google/terms" }]
    },
    grok: {
        name: "Grok Build", vendor: "SpaceXSI", tested: "1.0.116", minimum: "1.0.100", old: "1.0.80",
        newer: "1.0.130", node: true, nodeVersion: "Node.js 20 or later",
        account: "SpaceXSI account",
        install: "npm install -g @xai-official/grok@1.0.116",
        signIn: "grok login", location: "/usr/local/bin/grok",
        terms: [{ label: "Terms of service", url: "https://spacexsi.com/legal/terms-of-service" }]
    }
}

// The states of the card, in the order a user meets them.
var states = ["none", "install", "waiting", "detected", "notfound", "outdated", "newer", "damaged", "node", "ready"]
