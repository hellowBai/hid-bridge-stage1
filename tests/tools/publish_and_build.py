#!/usr/bin/env python3
"""Sync 测试/firmware -> repo root (src/ + config), push, wait for the cloud build,
download the artifact into 测试/build/.

Usage:
    python3 测试/tools/publish_and_build.py            # sync + commit + push + wait
    python3 测试/tools/publish_and_build.py --no-push  # only sync, don't push
    python3 测试/tools/publish_and_build.py --msg "改了什么"

Everything lands under 鼠标模拟/测试/ — no artifacts scattered elsewhere.
"""
import json
import os
import shutil
import subprocess
import sys
import time
import zipfile

ROOT = "/Users/allen/Documents/project/鼠标模拟"
SRC_FW = os.path.join(ROOT, "测试", "firmware")
SRC_WF = os.path.join(ROOT, "测试", "tools", "build.yml")
REPO = os.path.join(ROOT, "中间产物", "cloud-build-repo")
REPO_FW = REPO  # project root: src/, lib/, boards/, platformio.ini
REPO_WF = os.path.join(REPO, ".github", "workflows", "build.yml")
OUT = os.path.join(ROOT, "测试", "build")
TOKEN_FILE = os.path.expanduser("~/.workbuddy/secrets/github-token.json")
OWNER_REPO = "hellowBai/hid-bridge-stage1"
ARTIFACT = "boardtest-firmware"


def sh(cmd, cwd=None, check=True):
    r = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True)
    if check and r.returncode != 0:
        raise SystemExit("FAILED: %s\n%s\n%s" % (" ".join(cmd), r.stdout, r.stderr))
    return r.stdout.strip()


def token():
    with open(TOKEN_FILE) as f:
        return json.load(f)["token"]


def api(path):
    out = sh(["curl", "-s", "-H", "Authorization: Bearer " + token(),
              "-H", "Accept: application/vnd.github+json",
              "https://api.github.com" + path])
    return json.loads(out)


def sync():
    # 把 测试/firmware 的内容铺到仓库根：src/*、platformio.ini、partitions_test.csv
    os.makedirs(os.path.join(REPO, "src"), exist_ok=True)
    for f in ("main.cpp", "console_html.h", "minboot.cpp", "probe.cpp"):
        shutil.copy2(os.path.join(SRC_FW, "src", f), os.path.join(REPO, "src", f))
    for f in ("platformio.ini", "partitions_test.csv"):
        shutil.copy2(os.path.join(SRC_FW, f), os.path.join(REPO, f))
    os.makedirs(os.path.dirname(REPO_WF), exist_ok=True)
    shutil.copy2(SRC_WF, REPO_WF)
    print("synced ->", os.path.relpath(REPO_FW, ROOT), "and", os.path.relpath(REPO_WF, ROOT))


def commit_push(msg):
    sh(["git", "add", "-A", "src", "platformio.ini", "partitions_test.csv", "tests", ".github"], cwd=REPO)
    diff = subprocess.run(["git", "diff", "--cached", "--quiet"], cwd=REPO)
    if diff.returncode == 0:
        print("no changes to commit (rebuilding existing HEAD)")
    else:
        sh(["git", "-c", "user.name=allen",
            "-c", "user.email=hellowBai@users.noreply.github.com",
            "commit", "-q", "-m", msg], cwd=REPO)
        print("committed:", sh(["git", "log", "--oneline", "-1"], cwd=REPO))
    print(sh(["git", "push", "origin", "main"], cwd=REPO))
    return sh(["git", "rev-parse", "HEAD"], cwd=REPO)


def wait_run(sha, timeout=600):
    print("waiting for Actions run on", sha[:8], "...")
    t0 = time.time()
    run_id = None
    while time.time() - t0 < timeout:
        runs = api("/repos/%s/actions/runs?per_page=10" % OWNER_REPO).get("workflow_runs", [])
        for r in runs:
            if r["head_sha"] == sha and r["path"].endswith("build.yml"):
                run_id = r["id"]
                if r["status"] == "completed":
                    print("run %s -> %s" % (run_id, r["conclusion"]))
                    return run_id, r["conclusion"]
        time.sleep(8)
    raise SystemExit("timed out waiting for build (run_id=%s)" % run_id)


def download(run_id):
    arts = api("/repos/%s/actions/runs/%s/artifacts" % (OWNER_REPO, run_id)).get("artifacts", [])
    art = next((a for a in arts if a["name"] == ARTIFACT), None)
    if not art:
        raise SystemExit("artifact %s not found in run %s" % (ARTIFACT, run_id))
    os.makedirs(OUT, exist_ok=True)
    zpath = os.path.join(OUT, "boardtest-firmware.zip")
    # curl -L is required: the artifact endpoint 302s to blob storage and drops
    # the Authorization header on redirect if you let Python follow it.
    sh(["curl", "-sSL", "-H", "Authorization: Bearer " + token(),
        "-H", "Accept: application/vnd.github+json",
        "-o", zpath,
        "https://api.github.com/repos/%s/actions/artifacts/%s/zip" % (OWNER_REPO, art["id"])])
    with zipfile.ZipFile(zpath) as z:
        z.extractall(OUT)
    os.remove(zpath)
    print("downloaded ->", OUT)
    for n in sorted(os.listdir(OUT)):
        p = os.path.join(OUT, n)
        if os.path.isfile(p):
            print("  %-18s %9d B" % (n, os.path.getsize(p)))


def main():
    args = sys.argv[1:]
    msg = "test: board test firmware"
    if "--msg" in args:
        msg = args[args.index("--msg") + 1]

    sync()
    if "--no-push" in args:
        print("--no-push: stopped after sync")
        return

    sha = commit_push(msg)
    run_id, conclusion = wait_run(sha)
    if conclusion != "success":
        raise SystemExit("build %s — see https://github.com/%s/actions/runs/%s"
                         % (conclusion, OWNER_REPO, run_id))
    download(run_id)


if __name__ == "__main__":
    main()
