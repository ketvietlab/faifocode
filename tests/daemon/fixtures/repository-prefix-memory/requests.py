"""Synthetic request boundary, with no production imports or dispatch."""

from baseline import serialize

PROVIDERS = ("codex", "claude", "copilot", "antigravity", "grok")
# Representative existing role tools. These are fixture subsets, not a tool inventory.
TOOLS = {
    "chat": ["agents_whoami"],
    "leader": ["agents_whoami", "team_get", "team_task_create"],
    "developer": ["agents_whoami", "team_get", "team_task_update"],
    "reviewer": ["agents_whoami", "team_get", "team_tasks"],
}
USER = "  Check café.\nKeep the leading space. \n"
NATIVE = "Synthetic native instruction marker"
REFERENCE = "[reference data v1]\nmodule=relay\n[/reference data]"
DESTINATION = {"provider": "codex", "account": "fixture-owner", "endpoint": "fixture-local",
               "model": "fixture-model", "client": "fixture-client", "window": "window-a"}
SCOPE = {"owner": "owner-a", "machine": "machine-a", "repo": "repo-a", "worktree": "worktree-a",
         "context_revision": 1, "permission_revision": 1}


def text_item(text):
    return {"type": "text", "text": text}


def ordinary_request(provider, role):
    guidance = f"Existing synthetic {role} guidance"
    turn = [text_item(USER), text_item("Existing dynamic task note")]
    if provider == "codex":
        start = {"method": "thread/start", "developerInstructions": guidance}
        request = {"method": "turn/start", "input": turn}
    elif provider == "claude":
        start = {"queryGuidance": guidance}
        request = {"method": "query", "message": turn}
    else:
        start = {"method": "session/new"}
        request = {"method": "session/prompt", "prompt": [text_item(guidance), *turn]}
    return {
        "start": start, "request": request, "tools": TOOLS[role],
        "permissions": "read-only" if role == "reviewer" else "fixture-default",
    }


def encode(value):
    return serialize(value).encode("utf-8")


def request_cases():
    for provider in PROVIDERS:
        for role in TOOLS:
            yield {"case": f"{provider}/{role}", "adapter": provider, "role": role,
                   "native_discovery": "provider-owned", "disabled": ordinary_request(provider, role)}
    yield {"case": "cursor/retired", "adapter": "cursor", "error": "provider_retired",
           "lookup_count": 0, "dispatch_count": 0, "disabled": None}


def boundary_cases():
    """Inputs and expected local decisions for B, C and D, without a selector."""
    revision = {"approved": 2, "current": 2, "selection": "source-v1"}
    qualified = {"ordinary_channel": True, "local_peer": True, "count_known": True,
                 "destination": DESTINATION, "scope": SCOPE, "consent": revision, "exposure": None}
    # A byte is one synthetic unit, including each byte of UTF-8 and JSON framing.
    cost = len(encode(text_item(REFERENCE)))
    cases = [
        ("qualified", {}, "allow_optional", cost),
        ("feature-disabled", {"enabled": False}, "disabled", 0),
        ("legacy-peer", {"local_peer": False}, "unsupported_client", 0),
        ("unsupported-adapter", {"ordinary_channel": False}, "unsupported_channel", 0),
        ("missing-account", {"destination": {**DESTINATION, "account": None}}, "unknown_destination", 0),
        ("missing-start-usage", {"count_known": False}, "unknown_count", 0),
        ("denied-role", {"role_allowed": False}, "denied_scope", 0),
        ("denied-source", {"source_allowed": False}, "denied_source", 0),
        ("changed-worktree", {"scope": {**SCOPE, "worktree": "worktree-b", "context_revision": 2}},
         "stale_scope", 0),
        ("revoked-consent", {"consent": {**revision, "current": 3}}, "stale_consent", 0),
        ("clean-disabled", {"enabled": False, "exposure": None}, "disabled", 0),
        ("exposed-disabled", {"enabled": False, "consent": {**revision, "current": 3},
                              "exposure": {"state": "invalidated", "window": "window-a"}},
         "refuse_history", None),
        ("exposed-unknown-outcome", {"exposure": {"state": "uncertain", "window": "window-a",
                                                   "consent_revision": 2, "source": "source-v1"}},
         "skip_repeat", 0),
    ]
    for name, changes, decision, units in cases:
        yield {"case": name, "inputs": {**qualified, "enabled": True, "role_allowed": True,
                                         "source_allowed": True, **changes},
               "expected": {"decision": decision, "optional_units": units,
                            "dispatch": decision != "refuse_history"}}
