#!/usr/bin/env python3
"""Turn the APP packages of a finished build into the app store repository.

The apps are listed in APPS_DIR (one JSON file per app). They are built as =m,
so they are not in the image. For each app this writes to the output directory:

  app-meta-<name>.apk   what the store installs; depends on the exact versions
                        built here, so a newer package of the same name in the
                        ImmortalWrt or iStore repositories cannot replace ours
  <package>.apk         the app itself and every dependency that the firmware
                        does not already contain
  packages.adb          signed index
  apps.json             list shown by the store

The files are published as assets of the release apps-<arch>, see is-opkg.
Asset names cannot contain "~", hence the names without a version.
"""
import argparse
import json
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
STORE = ROOT / "package/netrivo/store/luci/luci-app-store/root"
APPS_DIR = STORE / "usr/share/istore/apps"
SPEC = "${name}.apk"


def dep_name(dep):
    return re.split(r"[<>=~]", dep, maxsplit=1)[0]


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("--packages", type=Path, default=ROOT / "staging_dir/packages/airoha",
                   help="directory with all built packages and their packages.adb")
    p.add_argument("--manifest", type=Path, required=True, help="package manifest of the image")
    p.add_argument("--key", type=Path, required=True, help="private key of the app repository")
    p.add_argument("--output", type=Path, required=True, help="new directory")
    p.add_argument("--apk", default=str(ROOT / "staging_dir/host/bin/apk"))
    p.add_argument("--fakeroot", default=str(ROOT / "staging_dir/host/bin/fakeroot"),
                   help="command prefix that makes files in the packages belong to root")
    p.add_argument("--release", type=int, default=int(time.strftime("%Y%m%d", time.gmtime())),
                   help="increases with every publication")
    args = p.parse_args()

    def apk(*cmd, prefix=()):
        return subprocess.run([*prefix, args.apk, *map(str, cmd)], check=True,
                              stdout=subprocess.PIPE, text=True).stdout

    index = json.loads(apk("adbdump", "--format", "json", args.packages / "packages.adb"))
    built = {}
    providers = {}
    for pkg in index["packages"]:
        built[pkg["name"]] = pkg
        for prov in pkg.get("provides", []):
            providers.setdefault(dep_name(prov), []).append(pkg["name"])

    firmware = {line.split(" - ")[0].strip() for line in args.manifest.read_text().splitlines() if line.strip()}
    if not firmware:
        sys.exit("empty manifest")

    def satisfied(name):
        return name in firmware or any(x in firmware for x in providers.get(name, []))

    wanted = {}

    def add(name, why):
        if name in wanted or satisfied(name):
            return
        if name not in built:
            found = providers.get(name, [])
            if len(found) != 1:
                sys.exit(f"{why} needs {name}: {'several providers ' + str(found) if found else 'not built'}")
            return add(found[0], why)
        if name.startswith("kmod-"):
            sys.exit(f"{why} needs {name}: kernel modules must be part of the firmware")
        wanted[name] = built[name]
        for dep in built[name].get("depends", []):
            if not dep.startswith("!"):
                add(dep_name(dep), name)

    apps = [json.loads(f.read_text()) for f in sorted(APPS_DIR.glob("*.json"))]
    for app in apps:
        for name in app["depends"]:
            if name in firmware:
                sys.exit(f"{app['name']}: {name} is built into the firmware, it should be =m")
            if name not in built:
                sys.exit(f"{app['name']}: {name} was not built")
            add(name, app["name"])

    args.output.mkdir(parents=True)
    for name, pkg in sorted(wanted.items()):
        shutil.copyfile(args.packages / f"{name}-{pkg['version']}.apk", args.output / f"{name}.apk")

    for app in apps:
        core = app.pop("core")
        app["version"] = re.sub(r"-r\d+$", "", built[core]["version"])
        app["release"] = args.release
        app["time"] = int(time.time())
        with tempfile.TemporaryDirectory() as tmp:
            meta = Path(tmp) / "lib/apk/meta"
            meta.mkdir(parents=True)
            (meta / f"{app['name']}.json").write_text(json.dumps(app, ensure_ascii=False))
            for path in [Path(tmp), *Path(tmp).rglob("*")]:
                path.chmod(0o755 if path.is_dir() else 0o644)
            apk("mkpkg",
                "--info", f"name:app-meta-{app['name']}",
                "--info", f"version:{app['version']}-r{app['release']}",
                "--info", "arch:noarch",
                "--info", f"description:{app['title_en']}",
                "--info", f"url:{app['website']}",
                "--info", "depends:" + " ".join(f"{d}={built[d]['version']}" for d in app["depends"]),
                "--files", tmp, "--sign-key", args.key,
                "--output", args.output / f"app-meta-{app['name']}.apk",
                prefix=shlex.split(args.fakeroot))

    apk("mkndx", "--allow-untrusted", "--sign-key", args.key, "--pkgname-spec", SPEC,
        "--output", args.output / "packages.adb", *sorted(args.output.glob("*.apk")))
    (args.output / "apps.json").write_text(json.dumps(apps, ensure_ascii=False, indent=1) + "\n")
    for f in sorted(args.output.iterdir()):
        print(f"{f.stat().st_size:>10}  {f.name}")


main()
