#!/usr/bin/env python3
"""Check the packaged app through the same CLI used by release qualification."""

import plistlib
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path


root = Path(__file__).resolve().parent.parent
bundle = Path(sys.argv[1]).resolve()
checker = root / "tools/check_macos_bundle.py"
with (bundle / "Contents/Info.plist").open("rb") as stream:
    info = plistlib.load(stream)
if info.get("CFBundlePackageType") != "APPL":
    raise SystemExit("Packaged Viamiora must declare CFBundlePackageType APPL.")
if info.get("LSApplicationCategoryType") != "public.app-category.productivity":
    raise SystemExit("Packaged Viamiora is missing its macOS Productivity category.")
store = subprocess.run([sys.executable, str(checker), str(bundle), "--require-app-store"],
                       capture_output=True, text=True, check=False)
if store.returncode == 0 or "App Store provisioning profile is missing" not in store.stderr:
    raise SystemExit(f"A direct package was accepted as an App Store package: {store.stderr}")
with tempfile.TemporaryDirectory(prefix="viamiora-package-test-") as directory:
    broken = Path(directory) / "Viamiora.app"
    shutil.copytree(bundle, broken, symlinks=True)
    info_path = broken / "Contents/Info.plist"
    original = info_path.read_bytes()
    with info_path.open("wb") as stream:
        plistlib.dump({**info, "SUFeedURL": "https://example.invalid/appcast.xml"}, stream)
    result = subprocess.run([sys.executable, str(checker), str(broken)], capture_output=True, text=True)
    if result.returncode == 0 or "unexpected update channel" not in result.stderr:
        raise SystemExit("Package gate did not reject an untrusted update feed")
    info_path.write_bytes(original)
    with info_path.open("rb") as stream:
        info = plistlib.load(stream)
    info["CFBundleShortVersionString"] = f"{info['CFBundleVersion']}-SNAPSHOT"
    with info_path.open("wb") as stream:
        plistlib.dump(info, stream)
    result = subprocess.run([sys.executable, str(checker), str(broken)],
                            capture_output=True, text=True, check=False)
    if result.returncode:
        raise SystemExit(f"Snapshot package was rejected: {result.stderr}")
    info["CFBundleShortVersionString"] = info["CFBundleVersion"]
    info.pop("CFBundlePackageType")
    with info_path.open("wb") as stream:
        plistlib.dump(info, stream)
    result = subprocess.run([sys.executable, str(checker), str(broken)],
                            capture_output=True, text=True, check=False)
    if result.returncode == 0 or "CFBundlePackageType must be APPL" not in result.stderr:
        raise SystemExit(f"Missing application package type was accepted: {result.stderr}")
    info["CFBundlePackageType"] = "APPL"
    with info_path.open("wb") as stream:
        plistlib.dump(info, stream)
    notices = broken / "Contents/Resources/qt-sbom"
    qtbase = next(notices.glob("qtbase-*.source.spdx.gz"))
    qtbase.write_bytes(qtbase.read_bytes()[:16])
    result = subprocess.run([sys.executable, str(checker), str(broken)],
                            capture_output=True, text=True, check=False)
    if result.returncode == 0 or "invalid Qt source attribution: qtbase" not in result.stderr:
        raise SystemExit(f"Corrupt Qt notice was accepted: {result.stderr}")
    with info_path.open("rb") as stream:
        info = plistlib.load(stream)
    info["CFBundleIdentifier"] = "example.invalid.other"
    with info_path.open("wb") as stream:
        plistlib.dump(info, stream)
    result = subprocess.run([sys.executable, str(checker), str(broken)],
                            capture_output=True, text=True, check=False)
    if result.returncode == 0 or "bundle identifier is not berlin.yuna.viamiora" not in result.stderr:
        raise SystemExit(f"Wrong app identity was accepted: {result.stderr}")
    fake_qt = Path(directory) / "wrong-qt/bin"
    fake_qt.mkdir(parents=True)
    qtpaths = fake_qt / "qtpaths"
    qtpaths.write_text("#!/bin/sh\nprintf '6.12.99\\n'\n")
    qtpaths.chmod(0o755)
    result = subprocess.run([
        sys.executable, str(root / "tools/package_macos.py"),
        "--app", str(bundle), "--qt", str(fake_qt.parent),
        "--output", str(Path(directory) / "wrong-qt.app"), "--local-test",
    ], capture_output=True, text=True, check=False)
    if result.returncode == 0 or "different Qt version" not in result.stderr:
        raise SystemExit(f"Mismatched Qt build was accepted: {result.stderr}")
print("Snapshot packages are accepted. Invalid app metadata, corrupt attribution, and mismatched Qt are rejected.")
