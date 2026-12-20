#!/usr/bin/env python3
"""Build the G45 helper volume from an Ace 6 md1root and CI-built userland artifacts."""
from __future__ import annotations
import argparse
import hashlib
import json
import os
from pathlib import Path
import plistlib
import shutil
import subprocess
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(ROOT / "hackios-xnu-userland/tools/apfs"))
import apfs_reader
import ios_volumes as iv
import launchd_volumes as lv

STOCK_JOBS = {
    "com.apple.mobile.keybagd": {
        "Label": "com.apple.mobile.keybagd",
        "ProgramArguments": ["/usr/libexec/keybagd", "-t", "15"],
        "MachServices": {
            "com.apple.mobile.keybagd.mach": True,
            "com.apple.mobile.keybagd.xpc": True,
            "com.apple.mobile.keybagd.UserManager.xpc": True,
            "com.apple.system.libinfo.muser": True,
        },
        "RunAtLoad": True,
        "OnDemand": True,
        "EnablePressuredExit": True,
        "POSIXSpawnType": "Interactive",
    },
    "com.apple.mobile.lockdown": {
        "Label": "com.apple.mobile.lockdown",
        "ProgramArguments": ["/usr/libexec/lockdownd"],
        "Sockets": {
            "MyUnixSocket": {"SockFamily": "Unix", "SockPathName": "/var/run/lockdown.sock", "SockPathMode": 0o777},
            "MyIPv4Socket": {"SockFamily": "IPv4", "SockServiceName": "62078", "SockNodeName": "127.0.0.1"},
            "MyIPv6Socket": {"SockFamily": "IPv6", "SockServiceName": "62078", "SockNodeName": "::1"},
        },
        "EnableTransactions": True,
        "POSIXSpawnType": "Interactive",
    },
    "com.apple.accessoryd": {
        "Label": "com.apple.accessoryd",
        "ProgramArguments": ["/System/Library/PrivateFrameworks/CoreAccessories.framework/Support/accessoryd"],
        "MachServices": {
            "com.apple.accessories.externalaccessory-server": True,
            "com.apple.accessories.hid": True,
            "com.apple.accessories.now-playing": True,
            "com.apple.accessories.transport-server": True,
        },
        "EnablePressuredExit": True,
        "EnableTransactions": True,
        "POSIXSpawnType": "Interactive",
    },
    "com.apple.avconferenced": {
        "Label": "com.apple.avconferenced",
        "ProgramArguments": ["/usr/libexec/avconferenced"],
        "MachServices": {
            "com.apple.videoconference.camera": True,
            "com.apple.videoconference.avconference": True,
        },
        "KeepAlive": False,
        "EnablePressuredExit": True,
        "POSIXSpawnType": "Interactive",
    },
}

ARTIFACTS = {
    "input26-service": "bin/input26-service",
    "orientd": "bin/orientd",
    "bluetool": "bin/bluetool",
    "libannibale-sb26.dylib": "lib/libannibale-sb26.dylib",
    "libannibale-sbmetal-experiment.dylib": "lib/libannibale-sbmetal-experiment.dylib",
    "libannibale-media.dylib": "lib/libannibale-media.dylib",
    "libannibale-vt.dylib": "lib/libannibale-vt.dylib",
}

INJECT_CONF = """\
/annibale/lib/libannibale-camv57.dylib cameracaptured mediaserverd deferredmediad Camera camera_avtest audiomxd
/annibale/lib/libannibale-sbmetal-experiment.dylib SpringBoard backboardd iconservicesagent MercuryPosterExtension
/annibale/lib/libannibale-sb26.dylib SpringBoard PosterBoard MercuryPosterExtension WidgetRenderer_Default SharingUIService Preferences lsd wifid
/annibale/lib/libannibale-media.dylib cameracaptured mediaserverd deferredmediad
/annibale/lib/libannibale-vt.dylib videocodecd mediaserverd com.apple.WebKit.GPU video_decode_test video_player_test airplayd mediaplaybackd replayd
/annibale/lib/libannibale-app.dylib Calculator MobileNotes Reminders MobileCal Preferences MobileSMS systemstatusd Weather weatherd Maps geod MobileSafari com.apple.WebKit.Networking com.apple.WebKit.WebContent nsurlsessiond chronod
/annibale/lib/libannibale-statusbar.dylib SpringBoard Preferences MobileSafari Weather MobileSMS MobileNotes MobileMail MobileCal Files
"""


def sha(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def install_file(root: Path, rel: str, data: bytes, mode: int = 0o755) -> tuple[str, str]:
    dst = root / rel
    dst.parent.mkdir(parents=True, exist_ok=True)
    dst.write_bytes(data)
    os.chmod(dst, mode)
    return "/" + rel, sha(data)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--base-root", type=Path, default=Path("/home/user/ace6-work/md1root"))
    ap.add_argument("--artifacts", type=Path, required=True)
    ap.add_argument("--out-root", type=Path, default=Path("/home/user/ace6-work/md1root-g45"))
    ap.add_argument("--out-vol", type=Path, default=Path("/home/user/ace6-work/newvol-g45"))
    args = ap.parse_args()

    if args.out_root.exists():
        shutil.rmtree(args.out_root)
    shutil.copytree(args.base_root, args.out_root, symlinks=True)
    root = args.out_root
    files: dict[str, tuple[str, int]] = {}
    added: list[str] = []

    for name, rel in ARTIFACTS.items():
        src = args.artifacts / name
        if not src.is_file():
            raise SystemExit(f"missing artifact: {src}")
        path, digest = install_file(root, rel, src.read_bytes(), 0o755)
        files[path] = (digest, 0o755)
        added.append(f"{path}({name})")

    # orientd plist is tracked in the repo.
    orient_src = ROOT / "hackios-xnu-userland/userland/com.annibale.orientd.plist"
    orient_data = orient_src.read_bytes()
    (root / "LaunchDaemons/com.annibale.orientd.plist").write_bytes(orient_data)
    os.chmod(root / "LaunchDaemons/com.annibale.orientd.plist", 0o644)
    added.append("/LaunchDaemons/com.annibale.orientd.plist")

    # Add missing stock launchd jobs and patch lockdownd to loopback/unix only.
    cache_path = root / "xpc/launchd.plist"
    cache = plistlib.loads(cache_path.read_bytes())
    launchd = cache.setdefault("LaunchDaemons", {})
    jobs = dict(STOCK_JOBS)
    jobs["com.annibale.orientd"] = plistlib.loads(orient_data)
    for label, job in jobs.items():
        plist_path = root / "LaunchDaemons" / f"{label}.plist"
        if label != "com.annibale.orientd" and plist_path.exists():
            continue
        if label == "com.annibale.orientd":
            plist_path.write_bytes(orient_data)
        else:
            plist_path.write_bytes(plistlib.dumps(job))
            os.chmod(plist_path, 0o644)
        launchd[f"/System/Library/LaunchDaemons/{label}.plist"] = job
    cache_path.write_bytes(plistlib.dumps(cache, fmt=plistlib.FMT_BINARY))
    files["/xpc/launchd.plist"] = (sha(cache_path.read_bytes()), 0o644)

    # Enable AirPlay / wireless display discovery instead of suppressing it.
    pref = root / "var/mobile/Library/Preferences/com.apple.coremedia.plist"
    pref_data = b'<?xml version="1.0" encoding="UTF-8"?>\n<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">\n<plist version="1.0">\n<dict/>\n</plist>\n'
    pref.parent.mkdir(parents=True, exist_ok=True)
    pref.write_bytes(pref_data)
    os.chmod(pref, 0o644)
    files["/var/mobile/Library/Preferences/com.apple.coremedia.plist"] = (sha(pref_data), 0o644)

    inj = root / "etc/inject.conf"
    inj_data = INJECT_CONF.encode()
    inj.write_bytes(inj_data)
    os.chmod(inj, 0o644)
    files["/etc/inject.conf"] = (sha(inj_data), 0o644)

    args.out_vol.mkdir(parents=True, exist_ok=True)
    md0_src = Path("/home/user/ace6-work/newvol/ace6-ios-md0.apfs")
    shutil.copy2(md0_src, args.out_vol / "ace6-ios-md0.apfs")
    md1_img = args.out_vol / "ace6-ios-md1.apfs"
    blocks = max(iv.MD1_BLOCKS, 4608)
    mk_out = lv._run([
        sys.executable, str(iv.APFS_TOOLS / "mkapfs.py"),
        "-z", "--plain", "fw", "--blocks", str(blocks), "--time", str(iv.APFS_TIME),
        "-o", str(md1_img), f"PLQ110iOS={root}",
    ]).decode(errors="replace").strip()
    v = apfs_reader.Container(str(md1_img)).volumes()[0]
    for path, (digest, _) in files.items():
        hit = v.lookup(path)
        if hit is None:
            raise SystemExit(f"APFS lookup failed: {path}")
        got = sha(v.inode(hit[0]).contents())
        if got != digest:
            raise SystemExit(f"APFS sha mismatch: {path}")
    manifest = {
        "tag": "g45",
        "md0_path": str(args.out_vol / "ace6-ios-md0.apfs"),
        "md1_path": str(md1_img),
        "md1_sha256": sha(md1_img.read_bytes()),
        "md1_bytes": md1_img.stat().st_size,
        "md1_blocks": blocks,
        "apfs_time": iv.APFS_TIME,
        "mkapfs_output": mk_out.splitlines()[-1] if mk_out else "",
        "added_g45_files": added,
        "added_stock_jobs": sorted(k for k in STOCK_JOBS if k in jobs and (root / "LaunchDaemons" / f"{k}.plist").exists()),
    }
    (args.out_vol / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
    print(json.dumps(manifest, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
