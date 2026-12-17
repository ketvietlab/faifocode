# Desktop product names

Supersedes the desktop product names in [ADR 0141](0141-faifocode-rename.md).

FaifoText names the editor-only build, FaifoCode names the IDE, and FaifoTerm
names the standalone macOS terminal. The shared repository and internal
`lite`/`pro` build selectors remain. The visible words in app chrome,
accessibility, launchers and distribution materials follow the product name.

On macOS and Windows the editor now builds as FaifoText and the IDE builds as
FaifoCode. The same product name can refer to different installed binaries
across releases. The macOS staging guard checks the existing bundle identity
before the IDE installs. The release procedure moves Lite installations out
of the old filename first and uses separate directories for portable Windows
packages. Linux retains stable system-facing paths, while its launcher labels
and AppImage filename use the product names.

Keep the existing bundle and Store identities, settings identities, data
paths, credential names, Sparkle feed scopes, Linux package and desktop IDs,
and the daemon, MCP and wire contracts. The paid Relay plan keeps its hosted
identity. These choices preserve the two desktop products' installation and
data identities through the naming change.

See the [desktop upgrade procedure](../release-process.md#desktop-rename-and-upgrades)
for publishing order and native release acceptance.
