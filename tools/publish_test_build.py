#!/usr/bin/env python3
"""Puts a branch's firmware on the `test-builds` branch, where the web flasher finds it (CI: pages.yml).

  publish_test_build.py <branch> <commit> <usbgpib.bin> <langpib.dfu> [--remote URL]

test-builds holds index.json and one build per branch, as a single commit without history (force-pushed). Branches
that no longer exist are dropped. A push that loses a race against another branch's build is tried again.
"""
import argparse
import datetime
import json
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile

OUT = "test-builds"
TRIES = 5


def git(*args, cwd=None, check=True):
    return subprocess.run(["git", *args], cwd=cwd, check=check, timeout=120, text=True, stdout=subprocess.PIPE).stdout


def heads(remote):
    """branch -> commit on the remote"""
    lines = git("ls-remote", "--heads", remote).splitlines()
    return {ref.removeprefix("refs/heads/"): sha for sha, ref in (line.split("\t") for line in lines)}


def attempt(args, tmp):
    live = heads(args.remote)
    if live.get(args.branch) != args.commit:
        print(f"{args.branch} has moved on or is gone: nothing to publish")
        return True
    old = live.get(OUT)
    builds = []
    git("init", "-q", "-b", OUT, str(tmp))
    if old:
        git("fetch", "-q", "--depth=1", args.remote, old, cwd=tmp)
        git("checkout", "-q", "FETCH_HEAD", "--", ".", cwd=tmp)
        builds = json.loads((tmp / "index.json").read_text())["builds"]

    slug = re.sub(r"[^A-Za-z0-9.]+", "-", args.branch).strip("-.") or "branch"
    tag = f"{slug}-{args.commit[:7]}"
    files = {"stm32": f"USBGPIB-STM32-{tag}.bin", "wch": f"LANGPIB-WCH-{tag}.dfu"}
    builds = [b for b in builds if b["branch"] in live and b["branch"] != args.branch]
    builds.append({"branch": args.branch, "commit": args.commit, "files": files,
                   "date": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%d")})
    builds.sort(key=lambda b: b["branch"])
    shutil.copyfile(args.stm32, tmp / files["stm32"])
    shutil.copyfile(args.wch, tmp / files["wch"])
    (tmp / "index.json").write_text(json.dumps({"builds": builds}, indent=1) + "\n")
    (tmp / "README.md").write_text("Untested firmware builds of this repo's branches, for the web flasher. Written by CI "
                                   "(`tools/publish_test_build.py`); for releases see the Releases page.\n")
    keep = {"index.json", "README.md"} | {f for b in builds for f in b["files"].values()}
    for p in tmp.iterdir():
        if p.is_file() and p.name not in keep:
            p.unlink()

    git("add", "-A", cwd=tmp)
    git("-c", "user.name=github-actions[bot]", "-c", "user.email=41898282+github-actions[bot]@users.noreply.github.com",
        "commit", "-q", "-m", f"Test builds ({tag})", cwd=tmp)
    push = subprocess.run(["git", "push", "-q", f"--force-with-lease=refs/heads/{OUT}:{old or ''}", args.remote,
                           f"HEAD:refs/heads/{OUT}"], cwd=tmp, timeout=120)
    return push.returncode == 0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("branch")
    ap.add_argument("commit")
    ap.add_argument("stm32", type=pathlib.Path)
    ap.add_argument("wch", type=pathlib.Path)
    ap.add_argument("--remote", help="default: this checkout's origin")
    args = ap.parse_args()
    if args.branch == OUT:
        sys.exit(f"{OUT} itself has no firmware")
    args.remote = args.remote or git("remote", "get-url", "origin").strip()
    for n in range(TRIES):
        with tempfile.TemporaryDirectory() as d:
            if attempt(args, pathlib.Path(d)):
                return
        print(f"push refused (another build at the same time?), try {n + 2}", file=sys.stderr)
    sys.exit("could not push")


if __name__ == "__main__":
    main()
