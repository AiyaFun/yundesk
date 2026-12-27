"""Clipboard sync: the rules, and the app's controller against a real computer.

The flow test connects over TLS on this Mac. It needs the packages that Xmake
has built for the desktop client and is skipped without them.
"""

from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
CLIP = ROOT / "apps/ios/ClipSync"
TESTS = Path(__file__).resolve().parent / "clipsync"


def host_packages():
    """OpenSSL for this Mac, and the header-only libraries."""
    packages = Path(os.environ.get("XMAKE_GLOBALDIR", Path.home())) / ".xmake/packages"
    for library in sorted(packages.glob("o/openssl3/3.3.2/*/lib/libssl.a")):
        json = next(packages.glob("n/nlohmann_json/v3.11.3/*/include"), None)
        asio = next(packages.glob("a/asio/1.32.0/*/include"), None)
        commands = subprocess.run(["xcrun", "otool", "-l", str(library)], capture_output=True, text=True).stdout
        if json and asio and " platform 1\n" in commands:  # PLATFORM_MACOS, not a phone
            return library.parents[1], json, asio
    return None


def run(*args):
    result = subprocess.run([str(arg) for arg in args], capture_output=True, text=True)
    if result.returncode:
        raise AssertionError(result.stdout + result.stderr)
    return result.stdout


@unittest.skipUnless(sys.platform == "darwin", "requires the Apple Swift runtime")
class ClipSyncTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="yundesk-clip-")
        self.addCleanup(temporary.cleanup)
        self.work = Path(temporary.name)

    def swift(self, output, *args):
        run("xcrun", "swiftc", "-swift-version", "5", "-module-cache-path", self.work / "modules", *args, "-o", output)

    def test_rules(self):
        self.swift(self.work / "core", CLIP / "ClipSyncCore.swift", TESTS / "CoreTests.swift")
        self.assertIn("passed", run(self.work / "core"))

    def test_app_and_computer(self):
        found = host_packages()
        if not found:
            self.skipTest("build the desktop client first")
        openssl, json, asio = found
        flags = ["-std=c++17", "-g", "-fobjc-arc", "-DASIO_STANDALONE", f"-I{openssl}/include", f"-I{json}", f"-I{asio}",
                 *(f"-I{ROOT / path}" for path in ["libs/clipsync/include", "libs/controller/include", "libs/wire/include", "apps/desktop/src/gui"])]
        engine = [*(ROOT / "libs/clipsync/src").glob("*.cpp"), ROOT / "libs/controller/src/mobile_device_trust.cpp"]
        bridge = [CLIP / "ClipSyncBridge.mm", TESTS / "test_identity.mm",
                  ROOT / "apps/desktop/src/platform/macos/clip_preview.mm"]
        sources = [*engine, *bridge, TESTS / "clip_peer.cpp"]
        with ThreadPoolExecutor(max_workers=6) as pool:
            list(pool.map(lambda source: run("xcrun", "clang++", *flags, "-c", source, "-o", self.work / (source.stem + ".o")), sources))
        objects = lambda files: [self.work / (file.stem + ".o") for file in files]
        libraries = [openssl / "lib/libssl.a", openssl / "lib/libcrypto.a", "-lc++"]
        run("xcrun", "clang++", *objects([*engine, TESTS / "clip_peer.cpp"]), *libraries, "-o", self.work / "clip_peer")
        frameworks = [part for name in ["AVFoundation", "CoreMedia", "ImageIO", "UniformTypeIdentifiers", "CoreGraphics"]
                      for part in ("-framework", name)]
        self.swift(self.work / "flow", "-import-objc-header", CLIP / "ClipSync-Bridging-Header.h",
                   *(CLIP / name for name in ["ClipSyncCore.swift", "ClipRecordItem.swift", "ClipSyncController.swift"]),
                   TESTS / "FlowTests.swift", *objects([*engine, *bridge]), *libraries, *frameworks)
        self.assertIn("passed", run(self.work / "flow", self.work / "clip_peer", self.work))


if __name__ == "__main__":
    unittest.main()
