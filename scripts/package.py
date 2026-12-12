"""Build the macOS or Windows release and copy its versioned artifact to dist/."""
import argparse
import json
import os
import sys
import plistlib
import shutil
import subprocess
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--target", help="optional Rust target triple for cross compilation")
    target = parser.parse_args().target
    command = ["cargo", "build", "--release", "--locked", "--bin", "seamless",
               "--message-format=json-render-diagnostics"]
    if target:
        command.extend(["--target", target])
    if sys.platform == "darwin" and (not target or "apple-darwin" in target):
        os.environ.setdefault("MACOSX_DEPLOYMENT_TARGET", "13.0")
    metadata = json.loads(subprocess.check_output(
        ["cargo", "metadata", "--locked", "--format-version", "1", "--no-deps"], cwd=ROOT))
    package = next(p for p in metadata["packages"] if Path(p["manifest_path"]) == ROOT / "Cargo.toml")
    version = package["version"]
    binary = None
    with subprocess.Popen(command, cwd=ROOT, stdout=subprocess.PIPE, text=True) as cargo:
        for line in cargo.stdout:
            event = json.loads(line)
            if (event["reason"] == "compiler-artifact" and event["package_id"] == package["id"]
                    and event.get("executable")):
                binary = Path(event["executable"])
        if cargo.wait():
            raise SystemExit(cargo.returncode)
    if binary is None:
        raise SystemExit("Cargo did not report the Seamless executable")

    dist = ROOT / "dist"
    dist.mkdir(exist_ok=True)
    name = f"Seamless-{version}"
    if binary.suffix.lower() == ".exe":
        artifact = dist / (name + ".exe")
        shutil.copy2(binary, artifact)
    else:
        artifact = dist / (name + ".app")
        contents = artifact / "Contents"
        (contents / "MacOS").mkdir(parents=True, exist_ok=True)
        shutil.copyfile(binary, contents / "MacOS" / "seamless")
        (contents / "MacOS" / "seamless").chmod(0o755)
        with (ROOT / "packaging" / "Info.plist").open("rb") as src:
            info = plistlib.load(src)
        info.update(CFBundleShortVersionString=version, CFBundleVersion=version)
        with (contents / "Info.plist").open("wb") as dest:
            plistlib.dump(info, dest)
        attrs = subprocess.check_output(["xattr", str(artifact)], text=True).splitlines()
        if "com.apple.FinderInfo" in attrs:
            subprocess.run(["xattr", "-d", "com.apple.FinderInfo", artifact], check=True)
        subprocess.run(["codesign", "--force", "--sign", "-", artifact], check=True)
        # A plain ZIP omits Finder metadata added by synced project folders.
        archive = dist / (name + "-macOS.zip")
        with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED) as bundle:
            for entry in sorted(contents.rglob("*")):
                if entry.is_file():
                    bundle.write(entry, entry.relative_to(dist))
        print(archive)
    print(artifact)


if __name__ == "__main__":
    main()
