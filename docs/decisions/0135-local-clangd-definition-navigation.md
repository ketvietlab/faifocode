# 0135: Use local clangd for C/C++ definition navigation

Status: accepted
Date: 2026-12-04

## Context

The editor's declaration index matches names. It cannot identify which overload
or namespace a C/C++ reference resolves to, and its on-disk snapshot can lag an
unsaved edit. Both desktop editions need the same resolution behavior.

## Decision

The shared editor starts clangd from the app's PATH on demand when it finds a
compilation database. Each window keeps one language-server process and selects
the project from the source file's own checkout. The client uses LSP over local
stdio and sends the current source buffer and modified C/C++ buffers in that
project. The window uses the returned file and UTF-16 position for navigation.

Existing file links still open directly. The existing name-based navigation
handles other languages and cases where the server or compilation database is
unavailable. A successful server response with no locations reports that no
definition was found.

## Consequences

C/C++ navigation can resolve an overload using the actual compile flags and
unsaved code. Users supply clangd and a compilation database. Neither edition
bundles a language server or needs a network service for this feature.

## Alternatives considered

Extending the declaration patterns would keep the lookup simple but leave type
resolution and build flags unaccounted for. Bundling a language server would add
distribution and update requirements before validating the navigation workflow.
