# Product and system architecture

## Product position

Ketsuite is the parent brand, identity plane, billing plane, and distribution
site. It is not synonymous with the ERP product. FaifoCode, Flow, KétRouter, and
ERP are independent products that share platform capabilities.

| Product | Position | Source model | Revenue role |
| --- | --- | --- | --- |
| FaifoText | Lightweight native editor with workspace, Git, terminal, and document preview; default editor on Lampion | Public `faifocode`, `FAIFOCODE_EDITION=lite`, MPL 2.0 | Free open-source distribution |
| FaifoTerm | Standalone native macOS terminal | Public `faifocode/core`, MPL 2.0 | Free open-source distribution |
| FaifoCode | Full productivity IDE with Agent Workspace, Atlas, daemon, and remote sessions | Public `faifocode`, `FAIFOCODE_EDITION=pro`, MPL 2.0 | Free desktop client that drives paid services |
| FaifoCode App | iOS/Android remote session client | Private the private mobile app, proprietary | App Store and Play Store subscription or purchase |
| FaifoCode Daemon | Local and headless Linux session/process control plane | Public `faifocode/apps/daemon`, MPL 2.0 | Host side of managed remote sessions |
| KétRouter | Multi-provider model gateway similar to OpenRouter | Private service | Usage-based credits and billing |
| Flow | Organization task and work management | Separate product outside ERP | Organization subscription |

FaifoCode is distributed from `ketsuite.com/products/faifocode`. The unavailable
`faifocode.com` domain does not require changing the product name.

## Repository boundary

```text
faifocode/                         public, MPL-2.0 (ADR 0029)
  core/                          editor, workspace, Git, terminal, preview; Lite app
  apps/{desktop,daemon,browser}/ Pro shell, daemon and faifoctl, browser runtime
  modules/{ai,atlas,browser,remote}/
  packaging/  docs/  tests/

Mobile clients and hosted services live in private repositories.
```

Until ADR 0029 the Pro desktop was a separate private repository,
which pinned the public editor as a Git submodule. That repository is archived;
its history is not published.

Pro code extends `core/` through its exported `FaifoCodeCM::*` CMake targets and
separate modules, not through edition compile flags inside `core/`, so the Lite
build stays the editor alone.

Contributions target `integration`; promotion to verified `develop` and releases
to production `main` follow [the release process](release-process.md).

## Identity and organizations

This phase authenticates native clients with the existing hosted username and
password flow and exchanges them for short-lived FaifoCode credentials. An external identity provider
is not a dependency of this phase. First use creates or attaches a personal
workspace; future organization membership adds roles to the same account
subject rather than creating a parallel FaifoCode identity.

Remote sessions record `owner_subject_id`, `workspace_id`, and an optional
`organization_id`. Product entitlements can belong to a subject or an
organization. Authorization is evaluated from membership and capability, not
from an assumption that a user belongs to exactly one tenant.

## Packaging and monetization

Both desktop editions are free and open source. Revenue comes from the mobile
app, the hosted service for remote sessions, and KétRouter usage. Paid features
are enforced by those services through account entitlements, never by a build
flag: anyone may build FaifoCode from source, and the hosted service trusts nothing a
client asserts about its build.
