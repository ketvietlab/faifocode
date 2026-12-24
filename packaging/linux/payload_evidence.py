#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Collect final package payloads through offline extraction, never execution."""
import json
import stat
from artifact_inventory import digest, encoded


# In the order the loader needs them: libssl depends on libcrypto.
OPENSSL_LIBRARIES = ("libssl.so.3", "libcrypto.so.3")
OPENSSL_NOTICE = "share/licenses/faifocode/OpenSSL-Apache-2.0.txt"


def check_openssl(payload, prefix, kind):
    """The AppImage carries both libraries and their license; the deb depends on a package."""
    for name in OPENSSL_LIBRARIES:
        if (payload / prefix / "lib" / name).is_file() != (kind == "appimage"):
            raise ValueError(f"Final {kind} payload " + ("lacks " if kind == "appimage" else "must not carry ") + name)
    if kind == "appimage" and not (payload / prefix / OPENSSL_NOTICE).is_file():
        raise ValueError("Final AppImage payload lacks the OpenSSL license")
    if kind == "deb":
        control = (payload / "DEBIAN/control").read_text()
        depends = next((line for line in control.splitlines() if line.startswith("Depends: ")), "")
        if "libssl3t64" not in depends.removeprefix("Depends: ").split(", "):
            raise ValueError("Final deb does not depend on libssl3t64")


def reconcile_recipe_sources(payload, evidence, kind, source_commit, version, pin, openssl):
    """Attach exact recipe/runtime provenance without concluding transitive licenses."""
    path = evidence / "COMPONENT-REVIEW.template.json"
    review = json.loads(path.read_text())
    prefix = "opt/faifocode-pro" if kind == "deb" else "rootfs/usr"
    check_openssl(payload, prefix, kind)
    license_path = prefix + "/share/licenses/faifocode/LICENSE"
    wrappers = ({"usr/bin/faifocode-pro", "usr/lib/systemd/user/faifocode-pro-agent.service", "DEBIAN/control"}
                if kind == "deb" else {"rootfs/AppRun", "rootfs/faifocode-pro.desktop"})
    source = "https://github.com/ketvietlab/faifocode/blob/" + source_commit + "/packaging/linux/build-packages.py"
    for component in review["components"]:
        if component["id"] in {"file:" + name for name in wrappers}:
            if not (payload / license_path).is_file():
                raise ValueError("Final package lacks its wrapper license")
            component.update(version=version, source=source, license="MPL-2.0", notices=[license_path])
        elif kind == "appimage" and component["id"] in {
                "file:" + prefix + "/lib/" + name for name in OPENSSL_LIBRARIES}:
            component.update(version=openssl["version"], source=openssl["sourceUrl"],
                             license="Apache-2.0", notices=[prefix + "/" + OPENSSL_NOTICE])
        elif kind == "appimage" and component["id"] == "file:runtime-prefix":
            notice = prefix + "/share/licenses/faifocode/AppImage-runtime.txt"
            if not (payload / notice).is_file() or digest(payload / notice) != pin["licenseSha256"]:
                raise ValueError("Final AppImage runtime notice is absent or differs from its source pin")
            component.update(version=pin["sourceCommit"], source=pin["sourceUrl"], notices=[notice])
            # The runtime notice names static dependencies; it is not a license
            # conclusion/source offer for all of them. Keep those gates unresolved.
    path.write_bytes(encoded(review))


def extract_payload(artifact, destination, kind, run, runtime=None):
    if destination.exists():
        raise ValueError("Use a new payload extraction directory")
    if kind == "deb":
        # Includes control metadata and all data: /usr launchers, service, icons,
        # /opt product prefix, and any future maintainer scripts.
        run("dpkg-deb", "--raw-extract", artifact, destination)
        return {"format": "deb-raw-extract"}
    if kind != "appimage" or runtime is None:
        raise ValueError("Unknown final payload format")
    destination.mkdir(parents=True)
    size = runtime.stat().st_size
    prefix = destination / "runtime-prefix"
    with artifact.open("rb") as source, prefix.open("xb") as output:
        remaining = size
        while remaining:
            block = source.read(min(remaining, 1024 * 1024))
            if not block:
                raise ValueError("Truncated AppImage runtime prefix")
            output.write(block)
            remaining -= len(block)
    if digest(prefix) != digest(runtime):
        raise ValueError("AppImage prefix differs from the verified runtime")
    prefix.chmod(stat.S_IMODE(artifact.stat().st_mode))
    # Unlike invoking AppImage --appimage-extract, unsquashfs does not run bytes
    # from the package. AppRun/desktop entries/icons are part of this rootfs.
    # Non-root unsquashfs creates ordinary files through the caller's umask.
    # Preserve recorded permissions in this new private extraction directory;
    # this changes only the child, never the packaging process/user's umask.
    run("unsquashfs", "-o", str(size), "-no-progress", "-d", destination / "rootfs", artifact, umask=0)
    return {"format": "appimage-prefix-and-squashfs", "runtimePrefixBytes": size}
